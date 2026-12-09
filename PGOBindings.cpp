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
#include "llvm/IR/DiagnosticInfo.h"
#include "llvm/IR/DiagnosticPrinter.h"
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

namespace {
// LLVM's default error diagnostic terminates the process. Capture pass errors
// for the caller and preserve the context's ordinary handling of warnings.
class PGODiagnostics final : public DiagnosticHandler {
  DiagnosticHandler *Previous;
  std::string &Message;

public:
  PGODiagnostics(DiagnosticHandler *Previous, std::string &Message)
      : Previous(Previous), Message(Message) {}

  bool handleDiagnostics(const DiagnosticInfo &Info) override {
    if (Info.getSeverity() != DS_Error)
      return Previous && Previous->handleDiagnostics(Info);
    raw_string_ostream OS(Message);
    if (!Message.empty())
      OS << '\n';
    DiagnosticPrinterRawOStream Printer(OS);
    Info.print(Printer);
    return true;
  }
};
} // namespace

LLVMErrorRef LLVMGoCheckIRPGOAvailable() { return LLVMErrorSuccess; }

LLVMErrorRef LLVMGoValidateIRPGOProfile(const char *Path) {
  auto Buffer = MemoryBuffer::getFile(Path);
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
  for (const auto &Record : **Reader)
    (void)Record;
  return wrap((*Reader)->getError());
}

LLVMErrorRef LLVMGoRunPassesWithPGO(LLVMModuleRef M, LLVMTargetMachineRef TM,
                                    const char *Pipeline, const char *Profile,
                                    LLVMBool Generate, LLVMBool AtomicCounters,
                                    size_t *Matched) {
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
  LLVMContext &Context = Mod.getContext();
  auto Previous = Context.getDiagnosticHandler();
  std::string Message;
  Context.setDiagnosticHandler(
      std::make_unique<PGODiagnostics>(Previous.get(), Message));
  MPM.run(Mod, MAM);
  Context.setDiagnosticHandler(std::move(Previous));
  return Message.empty() ? LLVMErrorSuccess
                         : LLVMCreateStringError(Message.c_str());
}
#endif
