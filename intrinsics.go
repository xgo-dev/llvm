// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

package llvm

/*
#include "IntrinsicBindings.h"
*/
import "C"

import "unsafe"

type intrinsicIndex = C.unsigned
type intrinsicDescriptor = C.LLVMGoIITDescriptor

func llvmTypeRefs(types []Type) (*C.LLVMTypeRef, int) {
	if len(types) == 0 {
		return nil, 0
	}
	return llvmTypeRefPtr(&types[0]), len(types)
}

// IntrinsicCount is the exclusive upper bound of the linked LLVM's intrinsic
// IDs. Zero is not an intrinsic. IDs are local to the linked LLVM version.
func IntrinsicCount() int { return int(C.LLVMGoIntrinsicCount()) }

func validIntrinsicID(id int) bool { return id > 0 && id < IntrinsicCount() }

// IntrinsicIsTarget reports whether id names a target-specific intrinsic.
func IntrinsicIsTarget(id int) bool {
	return validIntrinsicID(id) && C.LLVMGoIsTargetIntrinsic(C.unsigned(id)) != 0
}

// IntrinsicName returns the base name, without an overload suffix, or "" for
// an invalid ID. It also works for overloaded intrinsics.
func IntrinsicName(id int) string {
	if !validIntrinsicID(id) {
		return ""
	}
	var n C.size_t
	p := C.LLVMIntrinsicGetName(C.unsigned(id), &n)
	return C.GoStringN(p, C.int(n))
}

func IntrinsicIsOverloaded(id int) bool {
	return validIntrinsicID(id) && C.LLVMIntrinsicIsOverloaded(C.unsigned(id)) != 0
}

// MatchIntrinsicSignature validates the complete function type, including its
// vararg flag, and infers its overload types. It creates no module, declaration
// or call. This checks LLVM's type metadata, not semantic operand constraints
// or target features; verify the completed IR separately.
func MatchIntrinsicSignature(id int, signature Type) (overloads []Type, ok bool) {
	if !validIntrinsicID(id) {
		return nil, false
	}
	r := C.LLVMGoMatchIntrinsicSignature(C.unsigned(id), signature.C)
	defer C.LLVMGoDisposeIntrinsicSignature(r)
	if r.matched == 0 {
		return nil, false
	}
	if r.count == 0 {
		return nil, true
	}
	overloads = make([]Type, int(r.count))
	for i, typ := range (*[1 << 28]C.LLVMTypeRef)(unsafe.Pointer(r.types))[:int(r.count):int(r.count)] {
		overloads[i].C = typ
	}
	return overloads, true
}

// IntrinsicType obtains a canonical function type from valid overload types.
// The overload list must satisfy LLVM's metadata and belong to c; use
// MatchIntrinsicSignature to infer it from a candidate function type.
func (c Context) IntrinsicType(id int, overloads []Type) (t Type) {
	if c.IsNil() || !validIntrinsicID(id) {
		return
	}
	p, n := llvmTypeRefs(overloads)
	t.C = C.LLVMIntrinsicGetType(c.C, C.unsigned(id), p, C.size_t(n))
	return
}

// IntrinsicName obtains the overload name in m. In particular, unnamed
// identified structs receive a module-local suffix. Overloads must be valid
// and belong to m's context. This does not insert a declaration.
func (m Module) IntrinsicName(id int, overloads []Type) string {
	if m.IsNil() || !validIntrinsicID(id) {
		return ""
	}
	if !IntrinsicIsOverloaded(id) {
		return IntrinsicName(id)
	}
	p, n := llvmTypeRefs(overloads)
	var size C.size_t
	name := C.LLVMIntrinsicCopyOverloadedName2(m.C, C.unsigned(id), p, C.size_t(n), &size)
	defer C.LLVMDisposeMessage(name)
	return C.GoStringN(name, C.int(size))
}

// IntrinsicDeclaration gets or inserts LLVM's intrinsic declaration, including
// its attributes. Overloads must be valid and belong to m's context. As with
// LLVMGetIntrinsicDeclaration, an existing symbol must have the canonical
// function type; callers can check NamedValue before requesting insertion.
func (m Module) IntrinsicDeclaration(id int, overloads []Type) (v Value) {
	if m.IsNil() || !validIntrinsicID(id) {
		return
	}
	p, n := llvmTypeRefs(overloads)
	v.C = C.LLVMGetIntrinsicDeclaration(m.C, C.unsigned(id), p, C.size_t(n))
	return
}

// IntrinsicImmediateArguments returns zero-based parameter indices carrying
// LLVM's immarg attribute. Signature must be the matched canonical function
// type. Additional constraints absent from LLVM's metadata are not inferred.
func IntrinsicImmediateArguments(id int, signature Type) []int {
	if !validIntrinsicID(id) || signature.IsNil() || signature.TypeKind() != FunctionTypeKind {
		return nil
	}
	// At most one immarg attribute per fixed parameter. Fill once, avoiding
	// rebuilding LLVM's AttributeList in separate probe and fill calls.
	capacity := signature.ParamTypesCount()
	if capacity == 0 {
		return nil
	}
	raw := make([]intrinsicIndex, capacity)
	n := intrinsicImmediateArgumentsInto(id, signature, raw)
	if n == 0 {
		return nil
	}
	out := make([]int, n)
	for i, value := range raw[:n] {
		out[i] = int(value)
	}
	return out
}

func intrinsicImmediateArgumentsInto(id int, signature Type, out []intrinsicIndex) int {
	var p *C.unsigned
	if len(out) != 0 {
		p = &out[0]
	}
	return int(C.LLVMGoIntrinsicImmArgs(C.unsigned(id), signature.C, p, C.size_t(len(out))))
}

// IITDescriptor is one record in LLVM's intrinsic type metadata. Kind uses
// LLVM's descriptor names, with HalfVecArgument normalized to
// OneNthEltsVecArgument (Value=2) on older LLVM versions.
//
// Value is an integer bit width, vector minimum lane count, pointer address
// space, struct field count or vector divisor, according to Kind. Argument is
// an overload index; ArgumentKind is LLVM's overload domain (0=any, 1=integer,
// 2=float, 3=vector, 4=pointer, 7=match) on LLVM 14-22. LLVM 23 uses Kind
// "Overloaded" and "Match" instead of "Argument". For "Overloaded",
// VectorConstraint is 0=unconstrained, 1=vector, 2=scalar, and ElementConstraint
// is 0=unconstrained, 1=integer, 2=float, 3=pointer. Both constraints apply;
// ArgumentKind is unused. Dependent kinds drop the "Argument" suffix in LLVM 23.
// Reference is the source overload index for OneNthEltsVecArgument (LLVM 23:
// OneNthEltsVec) and VecOfAnyPtrsToElt. Scalable applies to Vector.
// Fields without a meaning for Kind are zero. The result descriptor precedes
// the parameter descriptors; composite types are encoded recursively.
// An unrecognized LLVM descriptor has Kind="Unknown" and its raw kind in Value.
type IITDescriptor struct {
	Kind              string
	Value             uint32
	Argument          uint32
	ArgumentKind      uint32
	Reference         uint32
	VectorConstraint  uint32
	ElementConstraint uint32
	Scalable          bool
}

// IntrinsicDescriptors reads the linked LLVM's IIT table. No instruction list
// or signature table is maintained by this binding. Returns nil for invalid IDs.
func IntrinsicDescriptors(id int) []IITDescriptor {
	if !validIntrinsicID(id) {
		return nil
	}
	n := intrinsicDescriptorsInto(id, nil)
	if n == 0 {
		return nil
	}
	raw := make([]intrinsicDescriptor, n)
	for {
		n = intrinsicDescriptorsInto(id, raw)
		if n <= len(raw) {
			break
		}
		raw = make([]intrinsicDescriptor, n)
	}
	out := make([]IITDescriptor, n)
	for i, d := range raw[:n] {
		out[i] = IITDescriptor{Kind: C.GoString(d.kind), Value: uint32(d.value),
			Argument: uint32(d.argument), ArgumentKind: uint32(d.argument_kind),
			Reference:        uint32(d.reference),
			VectorConstraint: uint32(d.vector_constraint), ElementConstraint: uint32(d.element_constraint),
			Scalable: d.scalable != 0}
	}
	return out
}

func intrinsicDescriptorsInto(id int, out []intrinsicDescriptor) int {
	var p *C.LLVMGoIITDescriptor
	if len(out) != 0 {
		p = &out[0]
	}
	return int(C.LLVMGoIntrinsicDescriptors(C.unsigned(id), p, C.size_t(len(out))))
}
