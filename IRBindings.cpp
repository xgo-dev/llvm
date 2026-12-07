//===- IRBindings.cpp - Additional bindings for ir ------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// This file defines additional C bindings for the ir component.
//
//===----------------------------------------------------------------------===//

#include "IRBindings.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Config/llvm-config.h"
#include "llvm/IR/Attributes.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/DebugLoc.h"
#include "llvm/IR/DebugInfoMetadata.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Intrinsics.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include <algorithm>
#include <tuple>

using namespace llvm;

LLVMValueRef LLVMGoConstInt(LLVMTypeRef Ty, uint64_t Value,
                            LLVMBool SignExtend) {
#if LLVM_VERSION_MAJOR >= 23
  // LLVM 23's APInt constructor no longer truncates by default. Preserve the
  // binding's modulo-2^width behavior, including uint64 encodings of negative
  // narrow integers, and retain sign extension for types wider than 64 bits.
  return wrap(ConstantInt::get(unwrap<IntegerType>(Ty), Value,
                               SignExtend != 0, /*ImplicitTrunc=*/true));
#else
  return LLVMConstInt(Ty, Value, SignExtend);
#endif
}

LLVMBool LLVMGoCopyFunctionProperties(LLVMValueRef To, LLVMValueRef From) {
  auto *Dst = dyn_cast_or_null<Function>(unwrap(To));
  auto *Src = dyn_cast_or_null<Function>(unwrap(From));
  if (!Dst || !Src || !Dst->getParent() || Dst->getParent() != Src->getParent())
    return 0;
  // ABI rewriting owns the destination's signature-dependent attribute list.
  auto Attributes = Dst->getAttributes();
  // Visibility and DLL storage setters require non-local linkage first.
  Dst->setLinkage(Src->getLinkage());
  Dst->copyAttributesFrom(Src);
  Dst->setAttributes(Attributes);
  Dst->setComdat(Src->getComdat());
  // copyAttributesFrom only assigns these when they exist on the source.
  Dst->setPersonalityFn(Src->hasPersonalityFn() ? Src->getPersonalityFn() : nullptr);
  Dst->setPrefixData(Src->hasPrefixData() ? Src->getPrefixData() : nullptr);
  Dst->setPrologueData(Src->hasPrologueData() ? Src->getPrologueData() : nullptr);
  return 1;
}

LLVMValueRef LLVMGoConstFPFromBits(LLVMTypeRef Ty, const uint64_t *Words,
                                 unsigned NumWords) {
  if (!Ty || !unwrap(Ty)->isFloatingPointTy())
    return nullptr;
  auto *T = unwrap(Ty);
  unsigned BitWidth = T->getScalarSizeInBits();
  if (NumWords != (BitWidth + 63) / 64 || !Words)
    return nullptr;
  if (BitWidth % 64 && (Words[NumWords - 1] >> (BitWidth % 64)))
    return nullptr;
#if LLVM_VERSION_MAJOR >= 22
  return LLVMConstFPFromBits(Ty, Words);
#else
  return wrap(ConstantFP::get(
      T->getContext(), APFloat(T->getFltSemantics(),
                              APInt(BitWidth, ArrayRef<uint64_t>(Words, NumWords)))));
#endif
}

unsigned LLVMGoConstFPGetBits(LLVMValueRef Val, uint64_t *Words) {
  if (!Val)
    return 0;
  auto *FP = dyn_cast<ConstantFP>(unwrap(Val));
  if (!FP)
    return 0;
  APInt Bits = FP->getValueAPF().bitcastToAPInt();
  unsigned NumWords = Bits.getNumWords();
  if (Words)
    std::copy_n(Bits.getRawData(), NumWords, Words);
  return NumWords;
}

LLVMAttributeRef LLVMGoCreateConstantRangeAttribute(
    LLVMContextRef C, unsigned KindID, unsigned NumBits,
    const uint64_t *LowerWords, const uint64_t *UpperWords) {
#if LLVM_VERSION_MAJOR >= 19
  return LLVMCreateConstantRangeAttribute(C, KindID, NumBits, LowerWords,
                                          UpperWords);
#else
  return nullptr;
#endif
}

LLVMMetadataRef LLVMConstantAsMetadata(LLVMValueRef C) {
  return wrap(ConstantAsMetadata::get(unwrap<Constant>(C)));
}

LLVMMetadataRef LLVMMDString2(LLVMContextRef C, const char *Str, unsigned SLen) {
  return wrap(MDString::get(*unwrap(C), StringRef(Str, SLen)));
}

LLVMMetadataRef LLVMMDNode2(LLVMContextRef C, LLVMMetadataRef *MDs,
                            unsigned Count) {
  return wrap(
      MDNode::get(*unwrap(C), ArrayRef<Metadata *>(unwrap(MDs), Count)));
}

void LLVMAddNamedMetadataOperand2(LLVMModuleRef M, const char *name,
                                  LLVMMetadataRef Val) {
  NamedMDNode *N = unwrap(M)->getOrInsertNamedMetadata(name);
  if (!N)
    return;
  if (!Val)
    return;
  N->addOperand(unwrap<MDNode>(Val));
}

void LLVMSetMetadata2(LLVMValueRef Inst, unsigned KindID, LLVMMetadataRef MD) {
  MDNode *N = MD ? unwrap<MDNode>(MD) : nullptr;
  unwrap<Instruction>(Inst)->setMetadata(KindID, N);
}

void LLVMGoSetCurrentDebugLocation(LLVMBuilderRef Bref, unsigned Line,
                                  unsigned Col, LLVMMetadataRef Scope,
                                  LLVMMetadataRef InlinedAt) {
  if (!Scope)
    unwrap(Bref)->SetCurrentDebugLocation(DebugLoc());
  else
    unwrap(Bref)->SetCurrentDebugLocation(DILocation::get(
        unwrap<MDNode>(Scope)->getContext(), Line, Col, unwrap<MDNode>(Scope),
        InlinedAt ? unwrap<MDNode>(InlinedAt) : nullptr));
}

LLVMDebugLocMetadata LLVMGoGetCurrentDebugLocation(LLVMBuilderRef Bref) {
  const auto& Loc = unwrap(Bref)->getCurrentDebugLocation();
  const auto* InlinedAt = Loc.getInlinedAt();
  const LLVMDebugLocMetadata md{
    Loc.getLine(),
    Loc.getCol(),
    wrap(Loc.getScope()),
    InlinedAt == nullptr ? nullptr : wrap(InlinedAt->getRawInlinedAt()),
  };
  return md;
}

LLVMValueRef LLVMGoGetInlineAsm(LLVMTypeRef Ty, char *AsmString,
                                size_t AsmStringSize, char *Constraints,
                                size_t ConstraintsSize, LLVMBool HasSideEffects,
                                LLVMBool IsAlignStack,
                                LLVMInlineAsmDialect Dialect, LLVMBool CanThrow)
{
  return LLVMGetInlineAsm(Ty, AsmString,
                          AsmStringSize, Constraints,
                          ConstraintsSize, HasSideEffects,
                          IsAlignStack,
                          Dialect, CanThrow);
}

LLVMValueRef LLVMGoBuildIntrinsicCall(LLVMBuilderRef B, LLVMTypeRef RetTy,
                                      unsigned ID, LLVMValueRef *Args,
                                      unsigned Count, const char *Name) {
  if (!ID || ID >= Intrinsic::num_intrinsics)
    return nullptr;
  Intrinsic::ID IntrinsicID = static_cast<Intrinsic::ID>(ID);
  ArrayRef<Value *> UnwrappedArgs(unwrap(Args), Count);
  SmallVector<Type *, 8> ParamTys;
  SmallVector<Type *, 8> OverloadTys;
  SmallVector<Intrinsic::IITDescriptor, 8> Infos;
  unsigned FixedCount = Count;
  bool IsVarArg = false;
#if LLVM_VERSION_MAJOR >= 23
  std::tie(std::ignore, FixedCount, IsVarArg) =
      Intrinsic::getIntrinsicInfoTableEntries(IntrinsicID, Infos);
  if (Count < FixedCount || (!IsVarArg && Count != FixedCount))
    return nullptr;
#endif

  ParamTys.reserve(FixedCount);
  for (Value *Arg : UnwrappedArgs.take_front(FixedCount))
    ParamTys.push_back(Arg->getType());

  FunctionType *FTy = FunctionType::get(unwrap(RetTy), ParamTys, IsVarArg);
#if LLVM_VERSION_MAJOR >= 23
  if (!Intrinsic::isSignatureValid(IntrinsicID, FTy, OverloadTys))
    return nullptr;
#else
  Intrinsic::getIntrinsicInfoTableEntries(IntrinsicID, Infos);
  ArrayRef<Intrinsic::IITDescriptor> InfoRef(Infos);
  if (Intrinsic::matchIntrinsicSignature(FTy, InfoRef, OverloadTys) !=
      Intrinsic::MatchIntrinsicTypes_Match)
    return nullptr;
#endif

  return wrap(unwrap(B)->CreateIntrinsic(IntrinsicID, OverloadTys,
                                         UnwrappedArgs, nullptr, Name));
}
