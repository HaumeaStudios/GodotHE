/**************************************************************************/
/*  he_native_compiler.cpp                                                */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "he_native_compiler.h"

#include "../gdscript.h"
#include "../gdscript_function.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/io/config_file.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/os/os.h"
#include "core/string/string_builder.h"
#include "core/string/translation_server.h"
#include "core/variant/variant_internal.h"

using F = GDScriptFunction;

static constexpr int FUNCTIONS_PER_FILE = 400;

static String _pointer(int p_address) {
	const int index = p_address & F::ADDR_MASK;
	switch ((p_address & F::ADDR_TYPE_MASK) >> F::ADDR_BITS) {
		case F::ADDR_TYPE_STACK:
			return vformat("(s+%d*VS)", index);
		case F::ADDR_TYPE_CONSTANT:
			return vformat("(k+%d*VS)", index);
		default:
			return vformat("(m+%d*VS)", index);
	}
}

// The value of an operand whose type is known.
static String _value(const Vector<Variant> &p_constants, int p_address, int p_type) {
	if ((p_address & F::ADDR_TYPE_MASK) >> F::ADDR_BITS == F::ADDR_TYPE_CONSTANT) {
		const Variant &constant = p_constants[p_address & F::ADDR_MASK];
		if (constant.get_type() == p_type) {
			if (p_type == Variant::BOOL) {
				return bool(constant) ? "1" : "0";
			}
			if (p_type == Variant::INT) {
				return vformat("((int64_t)0x%sULL)", String::num_uint64(uint64_t(int64_t(constant)), 16));
			}
			const double value = constant;
			if (p_type == Variant::FLOAT && Math::is_finite(value)) {
				char text[64];
				snprintf(text, sizeof(text), "(%a)", value);
				return text;
			}
		}
	}
	return vformat("%s%s", p_type == Variant::BOOL ? "B" : (p_type == Variant::INT ? "I" : "D"), _pointer(p_address));
}

static bool _is_number(int p_type) {
	return p_type == Variant::INT || p_type == Variant::FLOAT;
}

static bool _is_scalar(int p_type) {
	return p_type == Variant::BOOL || _is_number(p_type);
}

// Same results as the evaluators in `variant_op.h`.
static String _inline_operator(const Vector<Variant> &p_constants, const HEGDScriptNative::Operator &p_op, int p_left, int p_right, int p_target) {
	const int left_type = p_op.left;
	const int right_type = p_op.right;
	const String target = _pointer(p_target);

	const bool unary = p_op.op == Variant::OP_NEGATE || p_op.op == Variant::OP_POSITIVE || p_op.op == Variant::OP_NOT || p_op.op == Variant::OP_BIT_NEGATE;
	if (_is_scalar(left_type) && (unary || _is_scalar(right_type))) {
		const String a = _value(p_constants, p_left, left_type);
		const String b = unary ? String() : _value(p_constants, p_right, right_type);
		const bool ints = left_type == Variant::INT && (unary || right_type == Variant::INT);
		const bool numbers = _is_number(left_type) && (unary || _is_number(right_type));
		const bool same = left_type == right_type;

		switch (p_op.op) {
			case Variant::OP_EQUAL:
			case Variant::OP_NOT_EQUAL:
			case Variant::OP_LESS:
			case Variant::OP_LESS_EQUAL:
			case Variant::OP_GREATER:
			case Variant::OP_GREATER_EQUAL: {
				static const char *symbols[] = { "==", "!=", "<", "<=", ">", ">=" };
				if (same || numbers) {
					return vformat("B%s=(uint8_t)(%s %s %s);", target, a, symbols[p_op.op - Variant::OP_EQUAL], b);
				}
			} break;
			case Variant::OP_ADD:
			case Variant::OP_SUBTRACT:
			case Variant::OP_MULTIPLY: {
				const char *symbol = p_op.op == Variant::OP_ADD ? "+" : (p_op.op == Variant::OP_SUBTRACT ? "-" : "*");
				if (ints) {
					return vformat("I%s=(int64_t)((uint64_t)%s %s (uint64_t)%s);", target, a, symbol, b);
				}
				if (numbers) {
					return vformat("D%s=(double)%s %s (double)%s;", target, a, symbol, b);
				}
			} break;
			case Variant::OP_DIVIDE:
				if (numbers && !ints) {
					return vformat("D%s=(double)%s / (double)%s;", target, a, b);
				}
				[[fallthrough]];
			case Variant::OP_MODULE:
				if (ints && (p_right & F::ADDR_TYPE_MASK) >> F::ADDR_BITS == F::ADDR_TYPE_CONSTANT) {
					const Variant &divisor = p_constants[p_right & F::ADDR_MASK];
					if (divisor.get_type() == Variant::INT && int64_t(divisor) != 0 && int64_t(divisor) != -1) {
						return vformat("I%s=%s %s %s;", target, a, p_op.op == Variant::OP_DIVIDE ? "/" : "%", b);
					}
				}
				break;
			case Variant::OP_NEGATE:
				if (ints) {
					return vformat("I%s=(int64_t)(0-(uint64_t)%s);", target, a);
				}
				if (numbers) {
					return vformat("D%s=-%s;", target, a);
				}
				break;
			case Variant::OP_SHIFT_LEFT:
				if (ints) {
					return vformat("I%s=(int64_t)((uint64_t)%s << (%s & 63));", target, a, b);
				}
				break;
			case Variant::OP_SHIFT_RIGHT:
				if (ints) {
					return vformat("I%s=%s >> (%s & 63);", target, a, b);
				}
				break;
			case Variant::OP_BIT_AND:
			case Variant::OP_BIT_OR:
			case Variant::OP_BIT_XOR:
				if (ints) {
					return vformat("I%s=%s %s %s;", target, a, p_op.op == Variant::OP_BIT_AND ? "&" : (p_op.op == Variant::OP_BIT_OR ? "|" : "^"), b);
				}
				break;
			case Variant::OP_BIT_NEGATE:
				if (ints) {
					return vformat("I%s=~%s;", target, a);
				}
				break;
			case Variant::OP_AND:
				return vformat("B%s=(uint8_t)((%s != 0) & (%s != 0));", target, a, b);
			case Variant::OP_OR:
				return vformat("B%s=(uint8_t)((%s != 0) | (%s != 0));", target, a, b);
			case Variant::OP_NOT:
				return vformat("B%s=(uint8_t)(%s == 0);", target, a);
			default:
				break;
		}
		return String();
	}

	const int vector_type = left_type == Variant::FLOAT ? right_type : left_type;
	const int components = vector_type == Variant::VECTOR2 ? 2 : (vector_type == Variant::VECTOR3 ? 3 : 0);
	if (components == 0) {
		return String();
	}
	String symbol;
	if (left_type == right_type) {
		symbol = p_op.op == Variant::OP_ADD ? "+" : (p_op.op == Variant::OP_SUBTRACT ? "-" : (p_op.op == Variant::OP_MULTIPLY ? "*" : ""));
	} else if (p_op.op == Variant::OP_MULTIPLY && (left_type == Variant::FLOAT || right_type == Variant::FLOAT)) {
		symbol = "*";
	}
	if (symbol.is_empty()) {
		return String();
	}
	String code = "{";
	String store;
	for (int i = 0; i < components; i++) {
		const String a = left_type == Variant::FLOAT ? "(real_t)" + _value(p_constants, p_left, left_type) : vformat("R(%s,%d)", _pointer(p_left), i);
		const String b = right_type == Variant::FLOAT ? "(real_t)" + _value(p_constants, p_right, right_type) : vformat("R(%s,%d)", _pointer(p_right), i);
		code += vformat("real_t r%d=(real_t)(%s %s %s);", i, a, symbol, b);
		store += vformat("R(%s,%d)=r%d;", target, i, i);
	}
	return code + store + "}";
}

static String _dynamic_operator(int p_op) {
	switch (p_op) {
		case Variant::OP_EQUAL:
			return "equal";
		case Variant::OP_NOT_EQUAL:
			return "not_equal";
		case Variant::OP_LESS:
			return "less";
		case Variant::OP_LESS_EQUAL:
			return "less_equal";
		case Variant::OP_GREATER:
			return "greater";
		case Variant::OP_GREATER_EQUAL:
			return "greater_equal";
		case Variant::OP_ADD:
			return "add";
		case Variant::OP_SUBTRACT:
			return "subtract";
		case Variant::OP_MULTIPLY:
			return "multiply";
		case Variant::OP_DIVIDE:
			return "divide";
		case Variant::OP_MODULE:
			return "module";
		case Variant::OP_NEGATE:
			return "negate";
		case Variant::OP_BIT_AND:
			return "bit_and";
		case Variant::OP_BIT_OR:
			return "bit_or";
		case Variant::OP_BIT_XOR:
			return "bit_xor";
		case Variant::OP_NOT:
			return "not";
		default:
			return String();
	}
}

String HENativeCompiler::_get_prelude() {
	Variant probe;
	const int data_offset = int(reinterpret_cast<const uint8_t *>(VariantInternal::get_int(&probe)) - reinterpret_cast<const uint8_t *>(&probe));

	uint64_t simple = 0;
	for (int i = 0; i < Variant::VARIANT_MAX; i++) {
		switch (i) {
			case Variant::NIL:
			case Variant::BOOL:
			case Variant::INT:
			case Variant::FLOAT:
			case Variant::VECTOR2:
			case Variant::VECTOR2I:
			case Variant::RECT2:
			case Variant::RECT2I:
			case Variant::VECTOR3:
			case Variant::VECTOR3I:
			case Variant::VECTOR4:
			case Variant::VECTOR4I:
			case Variant::PLANE:
			case Variant::QUATERNION:
			case Variant::COLOR:
				simple |= uint64_t(1) << i;
				break;
			default:
				break;
		}
	}

	String code;
	code += "#include <stdint.h>\n";
	code += vformat("#define VS %d\n#define DATA %d\n#define ABI %d\n#define SIMPLE 0x%sULL\n", int(sizeof(Variant)), data_offset, HEGDScriptNative::ABI_VERSION, String::num_uint64(simple, 16));
	code += vformat("#define OPERATIONS %d\n", F::OPCODE_END + 1);
	code += sizeof(real_t) == 8 ? "typedef double real_t;\n" : "typedef float real_t;\n";
	code += R"C(
#ifdef _MSC_VER
#define INLINE static __forceinline
#define EXPORT __declspec(dllexport)
#pragma warning(disable: 4102 4146)
#else
#define INLINE static inline __attribute__((always_inline, unused))
#ifdef _WIN32
#define EXPORT __declspec(dllexport)
#else
#define EXPORT __attribute__((visibility("default")))
#endif
#endif
#ifdef _WIN32
#define HIDDEN
#else
#define HIDDEN __attribute__((visibility("hidden")))
#endif
#define T(p) (*(int32_t *)(p))
#define B(p) (*(uint8_t *)((p) + DATA))
#define I(p) (*(int64_t *)((p) + DATA))
#define D(p) (*(double *)((p) + DATA))
#define R(p, i) (((real_t *)((p) + DATA))[i])
#define G(p, i) (((float *)((p) + DATA))[i])
#define Z(p, i) (((int32_t *)((p) + DATA))[i])
#define IS_SIMPLE(t) ((SIMPLE >> (t)) & 1)
typedef uint8_t *P;
typedef struct {
	const int *code;
	void (*const *operators)(const void *, const void *, void *);
	void (*const *setters)(void *, const void *);
	void (*const *getters)(const void *, void *);
	void (*const *indexed_setters)(void *, int64_t, const void *, uint8_t *);
	void (*const *indexed_getters)(const void *, int64_t, void *, uint8_t *);
	void (*const *methods)(void *, const void **, int, void *);
	void (*const *constructors)(void *, const void **);
	void (*const *utilities)(void *, const void **, int);
} Pools;
typedef struct {
	P memory[3];
	const Pools *pools;
	P result;
	int32_t ip;
	int32_t line;
	int32_t default_argument;
} Context;
typedef int32_t (*Operation)(Context *, int32_t, P *);
typedef struct {
	uint32_t abi_version;
	uint32_t variant_size;
	uint32_t variant_data_offset;
	uint32_t real_size;
	uint32_t operation_count;
	uint8_t (*truth)(const void *);
	void (*assign)(void *, const void *);
	void (*clear)(void *);
	void (*adjust_type)(void *, int32_t);
	const Operation *operations;
} Host;
typedef int32_t (*Function)(Context *, int32_t);
typedef struct {
	uint64_t hash[2];
	Function function;
} LibraryFunction;
typedef struct {
	uint32_t abi_version;
	uint32_t function_count;
	const LibraryFunction *functions;
} Library;
#define A ((const void **)a)
#define VM(at) { c->ip = at; return -3; }
HIDDEN extern Host host;
INLINE void assign(P d, P s) {
	const int32_t t = T(s);
	if (d == s) {
		return;
	}
	if (IS_SIMPLE(t) && IS_SIMPLE(T(d))) {
		T(d) = t;
		if (t == 2 || t == 3) {
			I(d) = I(s);
		} else if (t == 1) {
			B(d) = B(s);
		} else {
			int i;
			for (i = 0; i < (VS - DATA) / 8; i++) {
				((uint64_t *)(d + DATA))[i] = ((uint64_t *)(s + DATA))[i];
			}
		}
	} else {
		host.assign(d, s);
	}
}
INLINE void prepare(P d) {
	if (!IS_SIMPLE(T(d))) {
		host.clear(d);
	}
}
INLINE void set_null(P d) {
	prepare(d);
	T(d) = 0;
}
INLINE void set_bool(P d, uint8_t v) {
	prepare(d);
	T(d) = 1;
	B(d) = v;
}
INLINE void set_int(P d, int64_t v) {
	prepare(d);
	T(d) = 2;
	I(d) = v;
}
INLINE void adjust(P d, int32_t t) {
	if (T(d) == t) {
		return;
	}
	if ((t == 2 || t == 3) && IS_SIMPLE(T(d))) {
		T(d) = t;
		I(d) = 0;
	} else {
		host.adjust_type(d, t);
	}
}
INLINE int truth(P v) {
	switch (T(v)) {
		case 0:
			return 0;
		case 1:
			return B(v) != 0;
		case 2:
			return I(v) != 0;
		case 3:
			return D(v) != 0;
		default:
			return host.truth(v) != 0;
	}
}
#define NUMBER(p) (T(p) == 2 ? (double)I(p) : D(p))
#define IS_NUMBER(p) (T(p) == 2 || T(p) == 3)
#define ARITHMETIC(name, op) \
	INLINE int dynamic_##name(P d, P a, P b) { \
		if (!IS_SIMPLE(T(d))) return 0; \
		if (T(a) == 2 && T(b) == 2) { \
			const int64_t r = (int64_t)((uint64_t)I(a) op (uint64_t)I(b)); \
			T(d) = 2; \
			I(d) = r; \
			return 1; \
		} \
		if (IS_NUMBER(a) && IS_NUMBER(b)) { \
			const double r = NUMBER(a) op NUMBER(b); \
			T(d) = 3; \
			D(d) = r; \
			return 1; \
		} \
		return 0; \
	}
ARITHMETIC(add, +)
ARITHMETIC(subtract, -)
ARITHMETIC(multiply, *)
#define COMPARISON(name, op) \
	INLINE int dynamic_##name(P d, P a, P b) { \
		uint8_t r; \
		if (!IS_SIMPLE(T(d))) return 0; \
		if (T(a) == 2 && T(b) == 2) r = I(a) op I(b); \
		else if (IS_NUMBER(a) && IS_NUMBER(b)) r = NUMBER(a) op NUMBER(b); \
		else if (T(a) == 1 && T(b) == 1) r = B(a) op B(b); \
		else return 0; \
		T(d) = 1; \
		B(d) = r; \
		return 1; \
	}
COMPARISON(equal, ==)
COMPARISON(not_equal, !=)
COMPARISON(less, <)
COMPARISON(less_equal, <=)
COMPARISON(greater, >)
COMPARISON(greater_equal, >=)
#define BITWISE(name, op) \
	INLINE int dynamic_##name(P d, P a, P b) { \
		int64_t r; \
		if (!IS_SIMPLE(T(d)) || T(a) != 2 || T(b) != 2) return 0; \
		r = I(a) op I(b); \
		T(d) = 2; \
		I(d) = r; \
		return 1; \
	}
BITWISE(bit_and, &)
BITWISE(bit_or, |)
BITWISE(bit_xor, ^)
INLINE int dynamic_divide(P d, P a, P b) {
	if (!IS_SIMPLE(T(d)) || !IS_NUMBER(a) || !IS_NUMBER(b)) {
		return 0;
	}
	if (T(a) == 2 && T(b) == 2) {
		int64_t r;
		if (I(b) == 0 || I(b) == -1) {
			return 0;
		}
		r = I(a) / I(b);
		T(d) = 2;
		I(d) = r;
	} else {
		double r;
		if (NUMBER(b) == 0) {
			return 0;
		}
		r = NUMBER(a) / NUMBER(b);
		T(d) = 3;
		D(d) = r;
	}
	return 1;
}
INLINE int dynamic_module(P d, P a, P b) {
	int64_t r;
	if (!IS_SIMPLE(T(d)) || T(a) != 2 || T(b) != 2 || I(b) == 0 || I(b) == -1) {
		return 0;
	}
	r = I(a) % I(b);
	T(d) = 2;
	I(d) = r;
	return 1;
}
INLINE int dynamic_negate(P d, P a, P b) {
	(void)b;
	if (!IS_SIMPLE(T(d)) || !IS_NUMBER(a)) {
		return 0;
	}
	if (T(a) == 2) {
		const int64_t r = (int64_t)(0 - (uint64_t)I(a));
		T(d) = 2;
		I(d) = r;
	} else {
		const double r = -D(a);
		T(d) = 3;
		D(d) = r;
	}
	return 1;
}
INLINE int dynamic_not(P d, P a, P b) {
	uint8_t r;
	(void)b;
	if (!IS_SIMPLE(T(d)) || T(a) < 1 || T(a) > 3) {
		return 0;
	}
	r = !truth(a);
	T(d) = 1;
	B(d) = r;
	return 1;
}
)C";
	return code;
}

String HENativeCompiler::_write_instruction(const GDScriptFunction *p_function, const HEGDScriptNative::Code &p_code, const HEGDScriptNative::Instruction &p_instruction) {
	const int *code = p_function->_code_ptr + p_instruction.ip;
	const int ip = p_instruction.ip;
	const auto pointer = [&](int p_operand) { return _pointer(code[p_operand]); };
	const String jump = vformat("goto L%d;", p_instruction.jump);

	// Everything that is not written here is done by the engine.
	String operation = "{int32_t r;";
	int operand_count = 0;
	for (int i = 1; i < p_instruction.size; i++) {
		if (p_code.operands[ip + i] == HEGDScriptNative::OPERAND_ADDRESS) {
			operation += vformat("a[%d]=%s;", operand_count++, pointer(i));
		}
	}
	if (p_instruction.opcode == F::OPCODE_AWAIT) {
		operation += vformat("a[%d]=%s;", operand_count++, pointer(3)); // Where the next instruction puts the result.
	}
	operation += vformat("r=host.operations[%d](c,%d,a);if(r<0) return r;", p_instruction.opcode, ip);
	if (p_instruction.jump >= 0) {
		operation += "if(r) " + jump;
	}
	operation += "}";

	switch (p_instruction.opcode) {
		case F::OPCODE_OPERATOR: {
			const String name = _dynamic_operator(code[4]);
			if (!name.is_empty()) {
				return vformat("if(!dynamic_%s(%s,%s,%s)) ", name, pointer(3), pointer(1), pointer(2)) + operation;
			}
		} break;
		case F::OPCODE_OPERATOR_VALIDATED: {
			if (p_instruction.op >= 0) {
				const String inlined = _inline_operator(p_function->constants, p_code.operators[p_instruction.op], code[1], code[2], code[3]);
				if (!inlined.is_empty()) {
					return inlined;
				}
			}
			return vformat("p->operators[p->code[%d]](%s,%s,%s);", ip + 4, pointer(1), pointer(2), pointer(3));
		}
		case F::OPCODE_TYPE_TEST_BUILTIN:
			return vformat("set_bool(%s,T%s==%d);", pointer(1), pointer(2), code[3]);
		case F::OPCODE_SET_INDEXED_VALIDATED:
			return vformat("{uint8_t oob=0;p->indexed_setters[p->code[%d]](%s,I%s,%s,&oob);if(oob) VM(%d)}", ip + 4, pointer(1), pointer(2), pointer(3), ip);
		case F::OPCODE_GET_INDEXED_VALIDATED:
			return vformat("{uint8_t oob=0;p->indexed_getters[p->code[%d]](%s,I%s,%s,&oob);if(oob) VM(%d)}", ip + 4, pointer(1), pointer(2), pointer(3), ip);
		case F::OPCODE_SET_NAMED_VALIDATED: {
			const HEGDScriptNative::Component component = HEGDScriptNative::get_component(p_function, HEGDScriptNative::OPERAND_SETTER, code[3]);
			if (component.kind == HEGDScriptNative::Component::KIND_INT32) {
				return vformat("Z(%s,%d)=(int32_t)I%s;", pointer(1), component.index, pointer(2));
			}
			if (component.kind != HEGDScriptNative::Component::KIND_NONE) {
				const bool real = component.kind == HEGDScriptNative::Component::KIND_REAL;
				return vformat("%s(%s,%d)=(%s)D%s;", real ? "R" : "G", pointer(1), component.index, real ? "real_t" : "float", pointer(2));
			}
			return vformat("p->setters[p->code[%d]](%s,%s);", ip + 3, pointer(1), pointer(2));
		}
		case F::OPCODE_GET_NAMED_VALIDATED: {
			const HEGDScriptNative::Component component = HEGDScriptNative::get_component(p_function, HEGDScriptNative::OPERAND_GETTER, code[3]);
			if (component.kind == HEGDScriptNative::Component::KIND_INT32) {
				return vformat("I%s=Z(%s,%d);", pointer(2), pointer(1), component.index);
			}
			if (component.kind != HEGDScriptNative::Component::KIND_NONE) {
				return vformat("D%s=(double)%s(%s,%d);", pointer(2), component.kind == HEGDScriptNative::Component::KIND_REAL ? "R" : "G", pointer(1), component.index);
			}
			return vformat("p->getters[p->code[%d]](%s,%s);", ip + 3, pointer(1), pointer(2));
		}
		case F::OPCODE_ASSIGN:
			return vformat("assign(%s,%s);", pointer(1), pointer(2));
		case F::OPCODE_ASSIGN_NULL:
			return vformat("set_null(%s);", pointer(1));
		case F::OPCODE_ASSIGN_TRUE:
			return vformat("set_bool(%s,1);", pointer(1));
		case F::OPCODE_ASSIGN_FALSE:
			return vformat("set_bool(%s,0);", pointer(1));
		case F::OPCODE_ASSIGN_TYPED_BUILTIN:
			return vformat("if(T%s==%d) assign(%s,%s); else ", pointer(2), code[3], pointer(1), pointer(2)) + operation;
		case F::OPCODE_CONSTRUCT_VALIDATED:
		case F::OPCODE_CALL_BUILTIN_TYPE_VALIDATED:
		case F::OPCODE_CALL_UTILITY_VALIDATED: {
			const int argc = code[2 + code[1]];
			const int index = ip + 3 + code[1];
			String source;
			for (int i = 0; i < argc; i++) {
				source += vformat("a[%d]=%s;", i, _pointer(code[2 + i]));
			}
			if (p_instruction.opcode == F::OPCODE_CONSTRUCT_VALIDATED) {
				source += vformat("p->constructors[p->code[%d]](%s,A);", index, _pointer(code[2 + argc]));
			} else if (p_instruction.opcode == F::OPCODE_CALL_UTILITY_VALIDATED) {
				source += vformat("p->utilities[p->code[%d]](%s,A,%d);", index, _pointer(code[2 + argc]), argc);
			} else {
				source += vformat("p->methods[p->code[%d]](%s,A,%d,%s);", index, _pointer(code[2 + argc]), argc, _pointer(code[3 + argc]));
			}
			return source;
		}
		case F::OPCODE_JUMP:
			return jump;
		case F::OPCODE_JUMP_IF:
			return vformat("if(truth(%s)) %s", pointer(1), jump);
		case F::OPCODE_JUMP_IF_NOT:
			return vformat("if(!truth(%s)) %s", pointer(1), jump);
		case F::OPCODE_JUMP_TO_DEF_ARGUMENT: {
			String source = "switch(c->default_argument){";
			for (int i = 0; i < p_function->default_arguments.size(); i++) {
				source += vformat("case %d:goto L%d;", i, p_function->default_arguments[i]);
			}
			return source + "}";
		}
		case F::OPCODE_ITERATE_BEGIN_INT:
			return vformat("{int64_t n=I%s;set_int(%s,0);if(n<=0) %s set_int(%s,0);}", pointer(2), pointer(1), jump, pointer(3));
		case F::OPCODE_ITERATE_INT:
			return vformat("{int64_t n=I%s,i=++I%s;if(i>=n) %s I%s=i;}", pointer(2), pointer(1), jump, pointer(3));
		case F::OPCODE_ITERATE_BEGIN_RANGE:
			return vformat("{int64_t f=I%s,t=I%s,q=I%s;set_int(%s,f);", pointer(2), pointer(3), pointer(4), pointer(1)) +
					vformat("if(!(f==t?0:(f<t?q>0:q<0))) %s set_int(%s,f);}", jump, pointer(5));
		case F::OPCODE_ITERATE_RANGE:
			return vformat("{int64_t t=I%s,q=I%s,i=(int64_t)((uint64_t)I%s+(uint64_t)q);I%s=i;", pointer(2), pointer(3), pointer(1), pointer(1)) +
					vformat("if((q<0&&i<=t)||(q>0&&i>=t)) %s I%s=i;}", jump, pointer(4));
		case F::OPCODE_RETURN:
			return vformat("assign(c->result,%s);return -1;", pointer(1));
		case F::OPCODE_RETURN_TYPED_BUILTIN:
			return vformat("if(T%s==%d){assign(c->result,%s);return -1;}", pointer(1), code[2], pointer(1)) + operation;
		case F::OPCODE_ASSERT:
			return vformat("if(!truth(%s)) VM(%d)", pointer(1), ip);
		case F::OPCODE_BREAKPOINT:
			return String();
		case F::OPCODE_LINE:
			return vformat("c->line=%d;", code[1]);
		case F::OPCODE_END:
			return "return -1;";
		default: {
			if (p_instruction.opcode < F::OPCODE_TYPE_ADJUST_BOOL || p_instruction.opcode > F::OPCODE_TYPE_ADJUST_PACKED_VECTOR4_ARRAY) {
				break;
			}
			// The opcodes follow the order of the types.
			static_assert(F::OPCODE_TYPE_ADJUST_PACKED_VECTOR4_ARRAY - F::OPCODE_TYPE_ADJUST_BOOL == Variant::PACKED_VECTOR4_ARRAY - Variant::BOOL);
			static_assert(F::OPCODE_TYPE_ADJUST_ARRAY - F::OPCODE_TYPE_ADJUST_BOOL == Variant::ARRAY - Variant::BOOL);
			static_assert(F::OPCODE_TYPE_ADJUST_COLOR - F::OPCODE_TYPE_ADJUST_BOOL == Variant::COLOR - Variant::BOOL);
			const int type = p_instruction.opcode - F::OPCODE_TYPE_ADJUST_BOOL + Variant::BOOL;
			return vformat(type == Variant::OBJECT || type >= Variant::PACKED_BYTE_ARRAY ? "host.adjust_type(%s,%d);" : "adjust(%s,%d);", pointer(1), type);
		}
	}
	return operation;
}

void HENativeCompiler::_find_slow_lines(const GDScriptFunction *p_function, const HEGDScriptNative::Code &p_code) {
	int line = 0;
	const uint32_t first = slow_lines.size();
	for (const HEGDScriptNative::Instruction &instruction : p_code.instructions) {
		switch (instruction.opcode) {
			case F::OPCODE_LINE:
				line = p_function->_code_ptr[instruction.ip + 1];
				break;
			case F::OPCODE_OPERATOR:
			case F::OPCODE_GET_KEYED:
			case F::OPCODE_SET_KEYED:
			case F::OPCODE_ITERATE: {
				bool in_loop = instruction.opcode == F::OPCODE_ITERATE;
				for (const HEGDScriptNative::Instruction &jump : p_code.instructions) {
					if (jump.ip > instruction.ip && jump.jump >= 0 && jump.jump <= instruction.ip) {
						in_loop = true;
						break;
					}
				}
				SlowLine *slow = nullptr;
				for (uint32_t i = first; i < slow_lines.size(); i++) {
					if (slow_lines[i].line == line) {
						slow = &slow_lines[i];
						break;
					}
				}
				if (!slow) {
					SlowLine added;
					added.path = p_function->get_source();
					added.function = p_function->get_name();
					added.line = line;
					slow_lines.push_back(added);
					slow = &slow_lines[slow_lines.size() - 1];
				}
				slow->operations++;
				slow->in_loop = slow->in_loop || in_loop;
			} break;
			default:
				break;
		}
	}
}

void HENativeCompiler::_add_function(const GDScriptFunction *p_function, const HEGDScriptNative::Code &p_code) {
	if (!sources.is_empty() && !sources.has(p_function->get_source())) {
		return;
	}
	statistics.functions++;
	_find_slow_lines(p_function, p_code);
	HEGDScriptNative::Key key;
	memcpy(key.hash, p_code.hash, sizeof(key.hash));
	if (known.has(key)) {
		return;
	}
	known.insert(key);

	HashSet<int> targets;
	StringBuilder entries;
	int max_operands = 4;
	for (const HEGDScriptNative::Instruction &instruction : p_code.instructions) {
		if (instruction.jump >= 0) {
			targets.insert(instruction.jump);
		}
		int operand_count = 0;
		for (int i = 0; i < instruction.size; i++) {
			operand_count += p_code.operands[instruction.ip + i] == HEGDScriptNative::OPERAND_ADDRESS;
		}
		max_operands = MAX(max_operands, operand_count);
		if (instruction.opcode == F::OPCODE_AWAIT_RESUME) {
			targets.insert(instruction.ip);
			entries += vformat("case %d:goto L%d;", instruction.ip, instruction.ip);
		}
	}
	for (const int target : p_function->default_arguments) {
		targets.insert(target);
	}

	StringBuilder source;
	source += "(Context *c, int32_t ip) {\n\tP s=c->memory[0],k=c->memory[1],m=c->memory[2];const Pools *p=c->pools;(void)s;(void)k;(void)m;(void)p;(void)ip;";
	source += vformat("P a[%d];(void)a;\n", max_operands);
	if (entries.num_strings_appended() > 0) {
		source += "\tswitch(ip){";
		source += entries.as_string();
		source += "}\n";
	}
	for (const HEGDScriptNative::Instruction &instruction : p_code.instructions) {
		if (targets.has(instruction.ip)) {
			source += vformat("L%d:;", instruction.ip);
		}
		source += "\t";
		source += _write_instruction(p_function, p_code, instruction);
		source += "\n";
	}
	source += "}\n";

	Compiled result;
	result.name = vformat("f%d", compiled.size());
	memcpy(result.hash, p_code.hash, sizeof(result.hash));
	result.source = source.as_string();
	compiled.push_back(result);
	statistics.instructions += p_code.instructions.size();
}

void HENativeCompiler::_collect(const GDScriptFunction *p_function, const HEGDScriptNative::Code &p_code) {
	if (singleton) {
		singleton->_add_function(p_function, p_code);
	}
}

void HENativeCompiler::begin(const HashSet<String> &p_sources, bool p_release) {
	ERR_FAIL_COND(singleton);
	singleton = this;
	sources = p_sources;
	HEGDScriptNative::set_collector(_collect, p_release);
}

void HENativeCompiler::end() {
	if (singleton == this) {
		singleton = nullptr;
		HEGDScriptNative::set_collector(nullptr, false);
	}
}

HENativeCompiler::~HENativeCompiler() {
	end();
}

static Error _write_text(const String &p_path, const String &p_text) {
	Error err;
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::WRITE, &err);
	if (file.is_null()) {
		return err;
	}
	file->store_string(p_text);
	return file->get_error() == ERR_FILE_CANT_WRITE ? ERR_FILE_CANT_WRITE : OK;
}

Error HENativeCompiler::_write_sources(const String &p_dir, Vector<String> &r_files) const {
	Error err = _write_text(p_dir.path_join("prelude.h"), _get_prelude());
	if (err != OK) {
		return err;
	}

	const uint32_t count = compiled.size();
	for (uint32_t from = 0; from < count; from += FUNCTIONS_PER_FILE) {
		StringBuilder source;
		source += "#include \"prelude.h\"\n";
		for (uint32_t i = from; i < MIN(count, from + FUNCTIONS_PER_FILE); i++) {
			source += "HIDDEN int32_t " + compiled[i].name + compiled[i].source;
		}
		const String file = vformat("scripts_%d.c", from / FUNCTIONS_PER_FILE);
		err = _write_text(p_dir.path_join(file), source.as_string());
		if (err != OK) {
			return err;
		}
		r_files.push_back(file);
	}

	StringBuilder library;
	library += "#include \"prelude.h\"\n#ifdef _MSC_VER\nint _fltused=0;\n#endif\nHIDDEN Host host;\n";
	for (const Compiled &E : compiled) {
		library += vformat("HIDDEN int32_t %s(Context *, int32_t);\n", E.name);
	}
	library += "static const LibraryFunction functions[]={\n";
	for (const Compiled &E : compiled) {
		library += vformat("{{0x%sULL,0x%sULL},%s},\n", String::num_uint64(E.hash[0], 16), String::num_uint64(E.hash[1], 16), E.name);
	}
	library += vformat("};\nstatic const Library library={ABI,%d,functions};\n", count);
	library += vformat("EXPORT const Library *%s(const Host *h){\n", HEGDScriptNative::LIBRARY_SYMBOL);
	library += "if(h->abi_version!=ABI||h->variant_size!=VS||h->variant_data_offset!=DATA||h->real_size!=sizeof(real_t)||h->operation_count!=OPERATIONS) return 0;\n";
	library += "host=*h;\nreturn &library;\n}\n";
	r_files.push_back("library.c");
	return _write_text(p_dir.path_join("library.c"), library.as_string());
}

String HENativeCompiler::get_host_platform() {
#if defined(WINDOWS_ENABLED)
	return "windows";
#elif defined(MACOS_ENABLED)
	return "macos";
#else
	return "linux";
#endif
}

String HENativeCompiler::get_host_architecture() {
	return Engine::get_singleton()->get_architecture_name();
}

static bool _runs(const String &p_program, const String &p_argument) {
	List<String> arguments;
	arguments.push_back(p_argument);
	String output;
	int exit_code = -1;
	return OS::get_singleton()->execute(p_program, arguments, &output, &exit_code, true) == OK && exit_code == 0;
}

bool HENativeCompiler::is_target_supported(const String &p_platform, const String &p_architecture) {
	return (p_platform == "windows" || p_platform == "linux" || p_platform == "macos") && (p_architecture == "x86_64" || p_architecture == "arm64");
}

String HENativeCompiler::find_compiler(const String &p_platform, const String &p_architecture) {
#ifdef WINDOWS_ENABLED
	if (p_platform == "windows") {
		const String vswhere = OS::get_singleton()->get_environment("ProgramFiles(x86)").replace_char('\\', '/').path_join("Microsoft Visual Studio/Installer/vswhere.exe");
		if (FileAccess::exists(vswhere)) {
			const String component = p_architecture == "arm64" ? "Microsoft.VisualStudio.Component.VC.Tools.ARM64" : "Microsoft.VisualStudio.Component.VC.Tools.x86.x64";
			List<String> arguments;
			for (const String argument : { "-latest", "-products", "*", "-requires", component.utf8().get_data(), "-property", "installationPath", "-utf8" }) {
				arguments.push_back(argument);
			}
			String output;
			int exit_code = -1;
			if (OS::get_singleton()->execute(vswhere, arguments, &output, &exit_code) == OK && exit_code == 0) {
				const String vcvars = output.strip_edges().replace_char('\\', '/').path_join("VC/Auxiliary/Build/vcvarsall.bat");
				if (FileAccess::exists(vcvars)) {
					return vcvars;
				}
			}
		}
	}
#endif
	if (_runs("zig", "version")) {
		return "zig";
	}
	if (p_platform == get_host_platform() && (p_architecture == get_host_architecture() || p_platform == "macos")) {
		for (const char *name : { "clang", "gcc", "cc" }) {
			if (_runs(name, "--version")) {
				return name;
			}
		}
	}
	return String();
}

Error HENativeCompiler::build(const Options &p_options, String &r_error) const {
	const String compiler = p_options.compiler.is_empty() ? find_compiler(p_options.platform, p_options.architecture) : p_options.compiler;
	if (compiler.is_empty()) {
		r_error = "No C compiler was found for this platform.";
		return ERR_UNCONFIGURED;
	}

	const String output = ProjectSettings::get_singleton()->globalize_path(p_options.output);
	const String dir = output.get_basename() + "_build";
	Error err = DirAccess::make_dir_recursive_absolute(dir);
	Vector<String> files;
	if (err == OK) {
		err = _write_sources(dir, files);
	}
	if (err != OK) {
		r_error = "Can't write the generated code.";
		return err;
	}
	if (FileAccess::exists(output)) {
		DirAccess::remove_absolute(output);
	}

	String log;
	int exit_code = -1;
	List<String> arguments;
	String program;
	if (compiler.get_file() == "vcvarsall.bat") {
		const String target = p_options.architecture == "arm64" ? "arm64" : "x64";
		const String host = get_host_architecture() == "arm64" ? "arm64" : "x64";
		String script = "@echo off\r\nset VSCMD_SKIP_SENDTELEMETRY=1\r\ncd /d \"%~dp0\"\r\n";
		script += vformat("call \"%s\" %s >nul\r\nif errorlevel 1 exit /b 1\r\n", compiler.replace_char('/', '\\'), target == host ? target : host + "_" + target);
		script += "cl /nologo /c /MP /O2 /Oi /GS- /Gy /fp:precise /W1 /TC";
		for (const String &file : files) {
			script += " " + file;
		}
		script += "\r\nif errorlevel 1 exit /b 1\r\nlink /nologo /DLL /NOENTRY /NODEFAULTLIB /OPT:REF /OPT:ICF /Brepro /OUT:library.dll *.obj chkstk.obj\r\n";
		if (_write_text(dir.path_join("build.bat"), script) != OK) {
			r_error = "Can't write the generated code.";
			return ERR_FILE_CANT_WRITE;
		}
		program = "cmd.exe";
		arguments.push_back("/d");
		arguments.push_back("/c");
		arguments.push_back(dir.path_join("build.bat").replace_char('/', '\\'));
	} else {
		program = compiler;
		const bool zig = compiler.get_file().get_basename() == "zig";
		if (zig) {
			arguments.push_back("cc");
			arguments.push_back("-target");
			const String cpu = p_options.architecture == "arm64" ? "aarch64" : "x86_64";
			arguments.push_back(cpu + (p_options.platform == "windows" ? "-windows-gnu" : (p_options.platform == "macos" ? "-macos" : "-linux-gnu.2.28")));
		} else if (p_options.platform == "macos") {
			arguments.push_back("-arch");
			arguments.push_back(p_options.architecture);
		}
		for (const char *flag : { "-shared", "-O2", "-fPIC", "-fno-strict-aliasing", "-fwrapv", "-ffp-contract=off", "-fvisibility=hidden", "-w", "-s" }) {
			arguments.push_back(flag);
		}
		arguments.push_back("-o");
		arguments.push_back(dir.path_join("library.dll"));
		for (const String &file : files) {
			arguments.push_back(dir.path_join(file));
		}
	}
	err = OS::get_singleton()->execute(program, arguments, &log, &exit_code, true);
	if (err != OK || exit_code != 0 || !FileAccess::exists(dir.path_join("library.dll"))) {
		r_error = vformat("The C compiler failed (%s).\n%s", compiler, log.strip_edges().left(4000));
		return ERR_COMPILATION_FAILED;
	}
	err = DirAccess::copy_absolute(dir.path_join("library.dll"), output);

	// The generated code is not needed anymore and it says a lot about the scripts.
	Ref<DirAccess> build_dir = DirAccess::open(dir);
	if (build_dir.is_valid()) {
		build_dir->erase_contents_recursive();
		DirAccess::remove_absolute(dir);
	}
	if (err != OK) {
		r_error = "Can't write the native scripts library.";
	}
	return err;
}

Error HENativeCompiler::compile_scripts(const PackedStringArray &p_scripts, bool p_release, const Options &p_options, Dictionary &r_result, String &r_error) {
	const String request_path = p_options.output.get_base_dir().path_join("request.cfg");
	Ref<ConfigFile> request;
	request.instantiate();
	request->set_value("request", "scripts", p_scripts);
	request->set_value("request", "release", p_release);
	request->set_value("request", "platform", p_options.platform);
	request->set_value("request", "architecture", p_options.architecture);
	request->set_value("request", "output", p_options.output);
	request->set_value("request", "compiler", p_options.compiler);
	if (request->save(request_path) != OK) {
		r_error = TTR("Can't write the compilation request.");
		return ERR_FILE_CANT_WRITE;
	}

	// In another process, since the scripts are compiled as the game will do it.
	List<String> arguments;
	arguments.push_back("--headless");
	arguments.push_back("--path");
	arguments.push_back(ProjectSettings::get_singleton()->globalize_path("res://"));
	arguments.push_back("--he-compile-gdscript");
	arguments.push_back(ProjectSettings::get_singleton()->globalize_path(request_path));
	String log;
	int exit_code = -1;
	const Error err = OS::get_singleton()->execute(OS::get_singleton()->get_executable_path(), arguments, &log, &exit_code, true);
	print_verbose(log);

	Ref<ConfigFile> result;
	result.instantiate();
	const bool finished = err == OK && result->load(request_path) == OK && result->has_section("result");
	DirAccess::remove_absolute(request_path);
	if (!finished) {
		r_error = TTR("The compilation of the scripts didn't finish.") + "\n" + log.right(2000);
		return FAILED;
	}
	r_result.clear();
	for (const String &key : result->get_section_keys("result")) {
		r_result[key] = result->get_value("result", key);
	}
	r_error = r_result.get("error", String());
	return r_error.is_empty() ? OK : ERR_COMPILATION_FAILED;
}

int HENativeCompiler::run_request(const String &p_path) {
	Ref<ConfigFile> request;
	request.instantiate();
	ERR_FAIL_COND_V_MSG(request->load(p_path) != OK, EXIT_FAILURE, "Can't read the native compilation request.");

	// Autoloads are only names here, nothing is run.
	ScriptServer::set_scripting_enabled(false);
	for (const KeyValue<StringName, ProjectSettings::AutoloadInfo> &E : ProjectSettings::get_singleton()->get_autoload_list()) {
		if (E.value.is_singleton) {
			for (int i = 0; i < ScriptServer::get_language_count(); i++) {
				ScriptServer::get_language(i)->add_global_constant(E.value.name, Variant());
			}
		}
	}

	const PackedStringArray scripts = request->get_value("request", "scripts", PackedStringArray());
	HashSet<String> sources;
	for (const String &script : scripts) {
		sources.insert(script);
	}

	HENativeCompiler compiler;
	int failed = 0;
	if (!sources.is_empty()) {
		compiler.begin(sources, request->get_value("request", "release", true));
		LocalVector<Ref<Resource>> loaded;
		for (const String &script : scripts) {
			Ref<GDScript> resource = ResourceLoader::load(script);
			if (resource.is_null() || !resource->is_script_valid()) {
				failed++;
			}
			loaded.push_back(resource);
		}
		compiler.end();
	}

	Options options;
	options.compiler = request->get_value("request", "compiler", String());
	options.platform = request->get_value("request", "platform", String());
	options.architecture = request->get_value("request", "architecture", String());
	options.output = request->get_value("request", "output", String());

	String error;
	Error err = OK;
	if (compiler.has_functions()) {
		err = compiler.build(options, error);
	}

	Ref<ConfigFile> result;
	result.instantiate();
	result->set_value("result", "error", err == OK ? String() : error);
	result->set_value("result", "failed_scripts", failed);
	result->set_value("result", "functions", compiler.statistics.functions);
	result->set_value("result", "instructions", compiler.statistics.instructions);
	PackedStringArray slow_in_loops;
	PackedStringArray slow;
	for (const SlowLine &E : compiler.slow_lines) {
		const String text = vformat("%s:%d in %s(): %d", E.path, E.line, E.function, E.operations);
		(E.in_loop ? slow_in_loops : slow).push_back(text);
	}
	result->set_value("result", "slow_in_loops", slow_in_loops);
	result->set_value("result", "slow", slow);
	result->save(p_path);
	return err == OK ? EXIT_SUCCESS : EXIT_FAILURE;
}
