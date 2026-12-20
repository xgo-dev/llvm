//go:build !llvm14 && !llvm15 && !llvm16 && !llvm17 && !llvm18

package llvm

/*
#include "llvm-c/Core.h"
*/
import "C"

// SetInsertPointBeforeInstrAndDbgRecords positions the builder before instr
// and its attached debug records. Available with LLVM 19 and later.
func (b Builder) SetInsertPointBeforeInstrAndDbgRecords(instr Value) {
	C.LLVMPositionBuilderBeforeInstrAndDbgRecords(b.C, instr.C)
}
