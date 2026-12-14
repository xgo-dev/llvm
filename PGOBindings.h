// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#ifndef LLVM_BINDINGS_GO_LLVM_PGOBINDINGS_H
#define LLVM_BINDINGS_GO_LLVM_PGOBINDINGS_H

#include "llvm-c/Core.h"
#include "llvm-c/Error.h"
#include "llvm-c/TargetMachine.h"

#ifdef __cplusplus
extern "C" {
#endif

LLVMErrorRef LLVMGoCheckIRPGOAvailable(void);
LLVMErrorRef LLVMGoValidateIRPGOProfile(const char *Path);
// On success, Matched receives the number of annotated definitions for profile
// use, or zero for generation. The caller must supply a non-null pointer.
LLVMErrorRef LLVMGoRunPassesWithPGO(LLVMModuleRef M, LLVMTargetMachineRef TM,
                                    const char *Pipeline, const char *Profile,
                                    LLVMBool Generate, LLVMBool AtomicCounters,
                                    size_t *Matched);

#ifdef __cplusplus
}
#endif
#endif
