// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include "PGOBindings.h"
#include "llvm/Config/llvm-config.h"

#if LLVM_VERSION_MAJOR < 23 || defined(_WIN32)
// The supported Windows import libraries do not guarantee these C++ exports.
LLVMErrorRef LLVMGoCheckIRPGOAvailable() {
  return LLVMCreateStringError("IR PGO bindings require a Unix LLVM 23 or later"
                               " (built with LLVM " LLVM_VERSION_STRING ")");
}
LLVMErrorRef LLVMGoValidateIRPGOProfile(const char *) {
  return LLVMGoCheckIRPGOAvailable();
}
LLVMErrorRef LLVMGoRunPassesWithPGO(LLVMModuleRef, LLVMTargetMachineRef,
                                    const char *, const char *, LLVMBool,
                                    LLVMBool, size_t *) {
  return LLVMGoCheckIRPGOAvailable();
}
#else
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/IR/Module.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/StandardInstrumentations.h"
#include "llvm/ProfileData/InstrProfReader.h"
#include "llvm/Support/CBindingWrapping.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Target/TargetMachine.h"
#include "llvm/Transforms/Instrumentation/PGOInstrumentation.h"

using namespace llvm;

DEFINE_SIMPLE_CONVERSION_FUNCTIONS(TargetMachine, LLVMTargetMachineRef)

LLVMErrorRef LLVMGoCheckIRPGOAvailable() { return LLVMErrorSuccess; }

LLVMErrorRef LLVMGoValidateIRPGOProfile(const char *Path) {
  auto Buffer = MemoryBuffer::getFile(Path, /*IsText=*/false,
                                      /*RequiresNullTerminator=*/false);
  if (!Buffer)
    return wrap(errorCodeToError(Buffer.getError()));
  if (!IndexedInstrProfReader::hasFormat(**Buffer)) {
    if (RawInstrProfReader32::hasFormat(**Buffer) ||
        RawInstrProfReader64::hasFormat(**Buffer))
      return LLVMCreateStringError(
          "raw instrumentation profile: use llvm-profdata merge first");
    return LLVMCreateStringError(
        "expected an indexed LLVM IR instrumentation profile (.profdata)");
  }
  auto Reader = IndexedInstrProfReader::create(std::move(*Buffer));
  if (!Reader)
    return wrap(Reader.takeError());
  if (!(*Reader)->isIRLevelProfile())
    return LLVMCreateStringError(
        "expected an IR instrumentation profile from -fprofile-generate");
  if ((*Reader)->functionEntryOnly())
    return LLVMCreateStringError(
        "LLVM cannot optimize with a function-entry-only IR profile");
  // Traverse every record so errors in lazily decoded data reach getError().
  for (const auto &Record : **Reader)
    (void)Record;
  return wrap((*Reader)->getError());
}

LLVMErrorRef LLVMGoRunPassesWithPGO(LLVMModuleRef M, LLVMTargetMachineRef TM,
                                    const char *Pipeline, const char *Profile,
                                    LLVMBool Generate, LLVMBool AtomicCounters,
                                    size_t *Matched) {
  *Matched = 0;
  // LLVM 23 terminates the process when its pipeline parser sees these
  // removed size levels. Size pipelines use O2 plus function attributes.
  if (StringRef(Pipeline).contains("<Os>") ||
      StringRef(Pipeline).contains("<Oz>"))
    return LLVMCreateStringError(
        "LLVM 23 size pipelines require O2 with optsize or minsize attributes");
  Module &Mod = *unwrap(M);
  PGOOptions PGO(Profile, "", "", "",
                 Generate ? PGOOptions::IRInstr : PGOOptions::IRUse);
  PGO.AtomicCounterUpdate = AtomicCounters;
  PassInstrumentationCallbacks PIC;
  if (!Generate)
    PIC.registerAfterPassCallback(
        [&](StringRef Pass, Any, const PreservedAnalyses &) {
          if (Pass == PGOInstrumentationUse::name())
            *Matched = llvm::count_if(Mod, [](const Function &F) {
              return !F.isDeclaration() && F.getEntryCount().has_value();
            });
        });

  PassBuilder PB(unwrap(TM), PipelineTuningOptions(), PGO, &PIC);
  LoopAnalysisManager LAM;
  FunctionAnalysisManager FAM;
  CGSCCAnalysisManager CGAM;
  ModuleAnalysisManager MAM;
  PB.registerLoopAnalyses(LAM);
  PB.registerFunctionAnalyses(FAM);
  PB.registerCGSCCAnalyses(CGAM);
  PB.registerModuleAnalyses(MAM);
  PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);
  StandardInstrumentations SI(Mod.getContext(), false);
  SI.registerCallbacks(PIC, &MAM);

  ModulePassManager MPM;
  if (Error E = PB.parsePassPipeline(MPM, Pipeline))
    return wrap(std::move(E));
  // LLVMContext sets HasErrors before delivering a diagnostic to its handler.
  // Leave the handler and its filter policy in place, and distinguish errors
  // from this pipeline even when the context has already reported an error.
  auto *Handler =
      const_cast<DiagnosticHandler *>(Mod.getContext().getDiagHandlerPtr());
  if (!Handler)
    return LLVMCreateStringError(
        "RunPassesWithPGO requires a context diagnostic handler");
  bool HadErrors = std::exchange(Handler->HasErrors, false);
  scope_exit RestoreErrors([&] { Handler->HasErrors |= HadErrors; });
  MPM.run(Mod, MAM);
  if (!Handler->HasErrors)
    return LLVMErrorSuccess;
  if (!Generate) {
    // Surface file and format errors to the Go caller as well as the context.
    if (Error E = unwrap(LLVMGoValidateIRPGOProfile(Profile)))
      return wrap(createFileError(Profile, std::move(E)));
  }
  return wrap(
      createStringError(Twine("LLVM reported an error in PGO pipeline ") +
                        Pipeline + " (see the context diagnostics)"));
}
#endif
