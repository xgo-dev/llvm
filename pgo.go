// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

package llvm

/*
// LLVM's pass headers instantiate ErrorInfo templates that can reference RTTI
// for llvm::ErrorInfoBase in unoptimized builds. LLVM built without RTTI does
// not export that symbol. cgo applies this option to the package's C++ files.
#cgo !windows CXXFLAGS: -fno-rtti
#include <stdlib.h>
#include "PGOBindings.h"
*/
import "C"

import (
	"errors"
	"strings"
	"unsafe"
)

// PGOAction selects LLVM's IR instrumentation or profile annotation passes.
type PGOAction uint8

const (
	PGOGenerate PGOAction = iota + 1
	PGOUse
)

// PGOOptions configures instrumentation-based profiling for one module pipeline.
type PGOOptions struct {
	Action         PGOAction
	ProfileFile    string // Indexed IR profile to read for PGOUse.
	AtomicCounters bool   // Update counters atomically during PGOGenerate.
}

// CheckIRPGOAvailable reports whether this build provides the native PGO API.
// The native implementation requires a non-Windows build using LLVM 23 or newer.
func CheckIRPGOAvailable() error {
	return pgoError(C.LLVMGoCheckIRPGOAvailable())
}

// ValidateIRPGOProfile checks the format and reads every record of an indexed IR
// profile. Callers applying the same file to many modules can validate it once.
func ValidateIRPGOProfile(path string) error {
	if strings.IndexByte(path, 0) >= 0 {
		return errors.New("profile path contains a NUL byte")
	}
	cpath := C.CString(path)
	defer C.free(unsafe.Pointer(cpath))
	return pgoError(C.LLVMGoValidateIRPGOProfile(cpath))
}

// RunPassesWithPGO configures LLVM's PassBuilder for the specified pipeline.
// Standard optimization and ThinLTO/Full LTO pre-link pipelines insert the PGO
// passes at LLVM's chosen point. A zero TargetMachine selects target-independent
// optimization. On profile use, the result counts defined functions with entry
// counts immediately after LLVM's profile annotation pass, including zero-count
// functions. For fresh IR these are the matched functions. Subsequent inlining
// or dead code elimination does not change this count. Generation returns zero.
//
// RunPassesWithPGO requires LLVM 23 or newer on non-Windows builds. It returns
// an error for the removed Os and Oz pipeline levels. Use O2 with the optsize
// or minsize function attributes for size optimization.
//
// Pass diagnostics go to the module context's existing handler. The context
// must have a handler (as NewContext and GlobalContext do). A diagnostic of
// error severity makes this method return an error. The caller must provide
// exclusive access to the context and its modules while the pipeline runs.
func (mod Module) RunPassesWithPGO(pipeline string, tm TargetMachine, opts PGOOptions) (int, error) {
	if mod.IsNil() {
		return 0, errors.New("llvm: RunPassesWithPGO requires a module")
	}
	switch opts.Action {
	case PGOGenerate:
		if opts.ProfileFile != "" {
			return 0, errors.New("PGOGenerate does not take an input profile")
		}
	case PGOUse:
		if opts.ProfileFile == "" {
			return 0, errors.New("PGOUse requires an input profile")
		}
		if opts.AtomicCounters {
			return 0, errors.New("AtomicCounters requires PGOGenerate")
		}
	default:
		return 0, errors.New("unknown PGO action")
	}
	if strings.IndexByte(pipeline, 0) >= 0 || strings.IndexByte(opts.ProfileFile, 0) >= 0 {
		return 0, errors.New("PGO pipeline or profile path contains a NUL byte")
	}
	cpasses, cpath := C.CString(pipeline), C.CString(opts.ProfileFile)
	defer C.free(unsafe.Pointer(cpasses))
	defer C.free(unsafe.Pointer(cpath))
	var count C.size_t
	err := C.LLVMGoRunPassesWithPGO(mod.C, tm.C, cpasses, cpath,
		boolToLLVMBool(opts.Action == PGOGenerate), boolToLLVMBool(opts.AtomicCounters), &count)
	return int(count), pgoError(err)
}

func pgoError(err C.LLVMErrorRef) error {
	if err == nil {
		return nil
	}
	message := C.LLVMGetErrorMessage(err)
	defer C.LLVMDisposeErrorMessage(message)
	return errors.New(C.GoString(message))
}
