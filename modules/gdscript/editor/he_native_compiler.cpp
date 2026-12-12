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
#define IS_SIMPLE(t) ((SIMPLE >> (t)) & 1)
typedef uint8_t *P;
typedef struct {
	P memory[3];
	const int *code;
	void (*const *operators)(const void *, const void *, void *);
	void (*const *setters)(void *, const void *);
	void (*const *getters)(const void *, void *);
	void (*const *indexed_setters)(void *, int64_t, const void *, uint8_t *);
	void (*const *indexed_getters)(const void *, int64_t, void *, uint8_t *);
	void (*const *methods)(void *, const void **, int, void *);
	void (*const *constructors)(void *, const void **);
	void (*const *utilities)(void *, const void **, int);
	int *line;
} Context;
typedef struct {
	uint32_t abi_version;
	uint32_t variant_size;
	uint32_t variant_data_offset;
	uint32_t real_size;
	uint8_t (*truth)(const void *);
	void (*assign)(void *, const void *);
	void (*clear)(void *);
	void (*adjust_type)(void *, int32_t);
} Host;
typedef int32_t (*Function)(const Context *, int32_t);
typedef struct {
	uint64_t hash[2];
	Function function;
	const int32_t *entries;
	int32_t entry_count;
} LibraryFunction;
typedef struct {
	uint32_t abi_version;
	uint32_t function_count;
	const LibraryFunction *functions;
} Library;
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

bool HENativeCompiler::_write_instruction(const GDScriptFunction *p_function, const HEGDScriptNative::Code &p_code, const HEGDScriptNative::Instruction &p_instruction, String &r_source) {
	const int *code = p_function->_code_ptr + p_instruction.ip;
	const int ip = p_instruction.ip;
	const auto pointer = [&](int p_operand) { return _pointer(code[p_operand]); };
	const String jump = vformat("goto L%d;", p_instruction.jump);
	const String fallback = vformat("return %d;", ip);

	switch (p_instruction.opcode) {
		case F::OPCODE_OPERATOR: {
			const String name = _dynamic_operator(code[4]);
			if (name.is_empty()) {
				return false;
			}
			r_source += vformat("if(!dynamic_%s(%s,%s,%s)) %s", name, pointer(3), pointer(1), pointer(2), fallback);
		} break;
		case F::OPCODE_OPERATOR_VALIDATED: {
			String inlined;
			if (p_instruction.op >= 0) {
				inlined = _inline_operator(p_function->constants, p_code.operators[p_instruction.op], code[1], code[2], code[3]);
			}
			if (inlined.is_empty()) {
				inlined = vformat("c->operators[c->code[%d]](%s,%s,%s);", ip + 4, pointer(1), pointer(2), pointer(3));
			}
			r_source += inlined;
		} break;
		case F::OPCODE_SET_INDEXED_VALIDATED:
			r_source += vformat("{uint8_t oob=0;c->indexed_setters[c->code[%d]](%s,I%s,%s,&oob);if(oob) %s}", ip + 4, pointer(1), pointer(2), pointer(3), fallback);
			break;
		case F::OPCODE_GET_INDEXED_VALIDATED:
			r_source += vformat("{uint8_t oob=0;c->indexed_getters[c->code[%d]](%s,I%s,%s,&oob);if(oob) %s}", ip + 4, pointer(1), pointer(2), pointer(3), fallback);
			break;
		case F::OPCODE_SET_NAMED_VALIDATED:
			r_source += vformat("c->setters[c->code[%d]](%s,%s);", ip + 3, pointer(1), pointer(2));
			break;
		case F::OPCODE_GET_NAMED_VALIDATED:
			r_source += vformat("c->getters[c->code[%d]](%s,%s);", ip + 3, pointer(1), pointer(2));
			break;
		case F::OPCODE_ASSIGN:
			r_source += vformat("assign(%s,%s);", pointer(1), pointer(2));
			break;
		case F::OPCODE_ASSIGN_NULL:
			r_source += vformat("set_null(%s);", pointer(1));
			break;
		case F::OPCODE_ASSIGN_TRUE:
			r_source += vformat("set_bool(%s,1);", pointer(1));
			break;
		case F::OPCODE_ASSIGN_FALSE:
			r_source += vformat("set_bool(%s,0);", pointer(1));
			break;
		case F::OPCODE_ASSIGN_TYPED_BUILTIN:
			r_source += vformat("if(T%s!=%d) %s assign(%s,%s);", pointer(2), code[3], fallback, pointer(1), pointer(2));
			break;
		case F::OPCODE_CONSTRUCT_VALIDATED:
		case F::OPCODE_CALL_BUILTIN_TYPE_VALIDATED:
		case F::OPCODE_CALL_UTILITY_VALIDATED: {
			const int operand_count = code[1];
			const int argc = code[2 + operand_count];
			const int index = ip + 3 + operand_count;
			String arguments;
			for (int i = 0; i < argc; i++) {
				arguments += _pointer(code[2 + i]) + ",";
			}
			r_source += vformat("{const void *a[]={%s0};", arguments);
			if (p_instruction.opcode == F::OPCODE_CONSTRUCT_VALIDATED) {
				r_source += vformat("c->constructors[c->code[%d]](%s,a);}", index, _pointer(code[2 + argc]));
			} else if (p_instruction.opcode == F::OPCODE_CALL_UTILITY_VALIDATED) {
				r_source += vformat("c->utilities[c->code[%d]](%s,a,%d);}", index, _pointer(code[2 + argc]), argc);
			} else {
				r_source += vformat("c->methods[c->code[%d]](%s,a,%d,%s);}", index, _pointer(code[2 + argc]), argc, _pointer(code[3 + argc]));
			}
		} break;
		case F::OPCODE_JUMP:
			r_source += jump;
			break;
		case F::OPCODE_JUMP_IF:
			r_source += vformat("if(truth(%s)) %s", pointer(1), jump);
			break;
		case F::OPCODE_JUMP_IF_NOT:
			r_source += vformat("if(!truth(%s)) %s", pointer(1), jump);
			break;
		case F::OPCODE_ITERATE_BEGIN_INT:
			r_source += vformat("{int64_t n=I%s;set_int(%s,0);if(n<=0) %s set_int(%s,0);}", pointer(2), pointer(1), jump, pointer(3));
			break;
		case F::OPCODE_ITERATE_INT:
			r_source += vformat("{int64_t n=I%s,i=++I%s;if(i>=n) %s I%s=i;}", pointer(2), pointer(1), jump, pointer(3));
			break;
		case F::OPCODE_ITERATE_BEGIN_RANGE:
			r_source += vformat("{int64_t f=I%s,t=I%s,p=I%s;set_int(%s,f);", pointer(2), pointer(3), pointer(4), pointer(1));
			r_source += vformat("if(!(f==t?0:(f<t?p>0:p<0))) %s set_int(%s,f);}", jump, pointer(5));
			break;
		case F::OPCODE_ITERATE_RANGE:
			r_source += vformat("{int64_t t=I%s,p=I%s,i=(int64_t)((uint64_t)I%s+(uint64_t)p);I%s=i;", pointer(2), pointer(3), pointer(1), pointer(1));
			r_source += vformat("if((p<0&&i<=t)||(p>0&&i>=t)) %s I%s=i;}", jump, pointer(4));
			break;
		case F::OPCODE_LINE:
			r_source += vformat("*c->line=c->code[%d];", ip + 1);
			break;
		default: {
			if (p_instruction.opcode < F::OPCODE_TYPE_ADJUST_BOOL || p_instruction.opcode > F::OPCODE_TYPE_ADJUST_PACKED_VECTOR4_ARRAY) {
				return false;
			}
			// The opcodes follow the order of the types.
			static_assert(F::OPCODE_TYPE_ADJUST_PACKED_VECTOR4_ARRAY - F::OPCODE_TYPE_ADJUST_BOOL == Variant::PACKED_VECTOR4_ARRAY - Variant::BOOL);
			static_assert(F::OPCODE_TYPE_ADJUST_ARRAY - F::OPCODE_TYPE_ADJUST_BOOL == Variant::ARRAY - Variant::BOOL);
			static_assert(F::OPCODE_TYPE_ADJUST_COLOR - F::OPCODE_TYPE_ADJUST_BOOL == Variant::COLOR - Variant::BOOL);
			const int type = p_instruction.opcode - F::OPCODE_TYPE_ADJUST_BOOL + Variant::BOOL;
			if (type == Variant::OBJECT || type >= Variant::PACKED_BYTE_ARRAY) {
				r_source += vformat("host.adjust_type(%s,%d);", pointer(1), type);
			} else {
				r_source += vformat("adjust(%s,%d);", pointer(1), type);
			}
		} break;
	}
	return true;
}

void HENativeCompiler::_add_function(const GDScriptFunction *p_function, const HEGDScriptNative::Code &p_code) {
	if (!sources.is_empty() && !sources.has(p_function->get_source())) {
		return;
	}
	HEGDScriptNative::Key key;
	memcpy(key.hash, p_code.hash, sizeof(key.hash));
	if (known.has(key)) {
		return;
	}
	known.insert(key);
	statistics.functions++;

	const LocalVector<HEGDScriptNative::Instruction> &instructions = p_code.instructions;
	const uint32_t count = instructions.size();
	LocalVector<String> written;
	LocalVector<bool> native;
	written.resize(count);
	native.resize(count);
	HashMap<int, uint32_t> index_of;
	for (uint32_t i = 0; i < count; i++) {
		native[i] = instructions[i].support != HEGDScriptNative::SUPPORT_NONE && _write_instruction(p_function, p_code, instructions[i], written[i]);
		index_of[instructions[i].ip] = i;
	}

	// The VM can go on from here: the start of the function, what follows an instruction it can run and where they jump to.
	HashSet<int> resume_points;
	resume_points.insert(0);
	for (int i = 0; i < p_function->default_arguments.size(); i++) {
		resume_points.insert(p_function->default_arguments[i]);
	}
	HashSet<int> targets;
	for (uint32_t i = 0; i < count; i++) {
		const HEGDScriptNative::Instruction &instruction = instructions[i];
		if (instruction.jump >= 0) {
			if (!index_of.has(instruction.jump)) {
				return;
			}
			targets.insert(instruction.jump);
		}
		if (!native[i] || instruction.support == HEGDScriptNative::SUPPORT_PARTIAL) {
			resume_points.insert(instruction.ip + instruction.size);
			if (instruction.jump >= 0) {
				resume_points.insert(instruction.jump);
			}
		}
	}

	Compiled result;
	for (uint32_t i = 0; i < count; i++) {
		const HEGDScriptNative::Instruction &instruction = instructions[i];
		if (!native[i] || instruction.support != HEGDScriptNative::SUPPORT_FULL || !resume_points.has(instruction.ip)) {
			continue;
		}
		// Following the jumps, since a short run can be the way into a loop.
		int run = 0;
		uint32_t at = i;
		while (at < count && native[at] && run < min_run) {
			if (instructions[at].opcode != F::OPCODE_LINE) {
				run++;
			}
			at = instructions[at].opcode == F::OPCODE_JUMP ? index_of[instructions[at].jump] : at + 1;
		}
		if (run >= min_run) {
			result.entries.push_back(instruction.ip);
		}
	}
	if (result.entries.is_empty()) {
		return;
	}

	// Only what can be reached from the entries.
	LocalVector<bool> reached;
	reached.resize(count);
	for (uint32_t i = 0; i < count; i++) {
		reached[i] = false;
	}
	LocalVector<uint32_t> pending;
	for (const int entry : result.entries) {
		pending.push_back(index_of[entry]);
	}
	while (!pending.is_empty()) {
		const uint32_t i = pending[pending.size() - 1];
		pending.resize(pending.size() - 1);
		if (i >= count || reached[i]) {
			continue;
		}
		reached[i] = true;
		if (!native[i]) {
			continue;
		}
		if (instructions[i].jump >= 0) {
			pending.push_back(index_of[instructions[i].jump]);
		}
		if (instructions[i].opcode != F::OPCODE_JUMP) {
			pending.push_back(i + 1);
		}
	}

	StringBuilder source;
	source += "(const Context *c, int32_t ip) {\n\tP s=c->memory[0],k=c->memory[1],m=c->memory[2];(void)s;(void)k;(void)m;\n\tswitch(ip){";
	for (const int entry : result.entries) {
		source += vformat("case %d:goto L%d;", entry, entry);
		targets.insert(entry);
	}
	source += "default:return ip;}\n";
	statistics.native_functions++;
	statistics.instructions += count;
	for (uint32_t i = 0; i < count; i++) {
		if (!reached[i]) {
			continue;
		}
		const int ip = instructions[i].ip;
		if (targets.has(ip)) {
			source += vformat("L%d:;", ip);
		}
		source += "\t";
		if (native[i]) {
			source += written[i];
			statistics.native_instructions++;
		} else {
			source += vformat("return %d;", ip);
		}
		source += "\n";
	}
	source += "}\n";

	result.name = vformat("f%d", compiled.size());
	memcpy(result.hash, p_code.hash, sizeof(result.hash));
	result.source = source.as_string();
	compiled.push_back(result);
}

void HENativeCompiler::_collect(const GDScriptFunction *p_function, const HEGDScriptNative::Code &p_code) {
	if (singleton) {
		singleton->_add_function(p_function, p_code);
	}
}

void HENativeCompiler::begin(const HashSet<String> &p_sources, bool p_release, int p_min_run) {
	ERR_FAIL_COND(singleton);
	singleton = this;
	sources = p_sources;
	min_run = MAX(1, p_min_run);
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
		library += vformat("HIDDEN int32_t %s(const Context *, int32_t);\n", E.name);
	}
	for (const Compiled &E : compiled) {
		library += vformat("static const int32_t e_%s[]={", E.name);
		for (const int entry : E.entries) {
			library += itos(entry) + ",";
		}
		library += "};\n";
	}
	library += "static const LibraryFunction functions[]={\n";
	for (const Compiled &E : compiled) {
		library += vformat("{{0x%sULL,0x%sULL},%s,e_%s,%d},\n", String::num_uint64(E.hash[0], 16), String::num_uint64(E.hash[1], 16), E.name, E.name, E.entries.size());
	}
	library += vformat("};\nstatic const Library library={ABI,%d,functions};\n", count);
	library += vformat("EXPORT const Library *%s(const Host *h){\n", HEGDScriptNative::LIBRARY_SYMBOL);
	library += "if(h->abi_version!=ABI||h->variant_size!=VS||h->variant_data_offset!=DATA||h->real_size!=sizeof(real_t)) return 0;\n";
	library += "host.abi_version=h->abi_version;host.variant_size=h->variant_size;host.variant_data_offset=h->variant_data_offset;host.real_size=h->real_size;\n";
	library += "host.truth=h->truth;host.assign=h->assign;host.clear=h->clear;host.adjust_type=h->adjust_type;\nreturn &library;\n}\n";
	r_files.push_back("library.c");
	return _write_text(p_dir.path_join("library.c"), library.as_string());
}

static String _get_host_platform() {
#if defined(WINDOWS_ENABLED)
	return "windows";
#elif defined(MACOS_ENABLED)
	return "macos";
#else
	return "linux";
#endif
}

static String _get_host_architecture() {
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
	if (p_platform == _get_host_platform() && (p_architecture == _get_host_architecture() || p_platform == "macos")) {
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
		const String host = _get_host_architecture() == "arm64" ? "arm64" : "x64";
		String script = "@echo off\r\nset VSCMD_SKIP_SENDTELEMETRY=1\r\ncd /d \"%~dp0\"\r\n";
		script += vformat("call \"%s\" %s >nul\r\nif errorlevel 1 exit /b 1\r\n", compiler.replace_char('/', '\\'), target == host ? target : host + "_" + target);
		script += "cl /nologo /c /MP /O2 /Oi /GS- /Gy /fp:precise /W1 /TC";
		for (const String &file : files) {
			script += " " + file;
		}
		script += "\r\nif errorlevel 1 exit /b 1\r\nlink /nologo /DLL /NOENTRY /NODEFAULTLIB /OPT:REF /OPT:ICF /Brepro /OUT:library.dll *.obj\r\n";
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
	result->set_value("result", "native_functions", compiler.statistics.native_functions);
	result->set_value("result", "instructions", compiler.statistics.instructions);
	result->set_value("result", "native_instructions", compiler.statistics.native_instructions);
	result->save(p_path);
	return err == OK ? EXIT_SUCCESS : EXIT_FAILURE;
}
