//go:build !llvm14 && !llvm15 && !llvm16 && !llvm17

package llvm

/*
#include "llvm-c/Core.h"
#include <stdlib.h>
*/
import "C"

import "unsafe"

// CreateSideEffect inserts a call to llvm.sideeffect with one operand bundle
// at the current insertion point and returns the call. For example, tag "keep"
// and inputs [x, y] produce call void @llvm.sideeffect() [ "keep"(x, y) ].
func (b Builder) CreateSideEffect(tag string, inputs []Value) Value {
	mod := b.GetInsertBlock().Parent().GlobalParent()
	fn := mod.IntrinsicDeclaration(LookupIntrinsicID("llvm.sideeffect"), nil)
	ctag := C.CString(tag)
	defer C.free(unsafe.Pointer(ctag))
	args, count := llvmValueRefs(inputs)
	bundle := C.LLVMCreateOperandBundle(ctag, C.size_t(len(tag)), args, count)
	defer C.LLVMDisposeOperandBundle(bundle)
	var emptyName C.char
	return Value{C: C.LLVMBuildCallWithOperandBundles(b.C, fn.GlobalValueType().C, fn.C, nil, 0, &bundle, 1, &emptyName)}
}
