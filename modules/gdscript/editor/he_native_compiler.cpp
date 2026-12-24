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

#include "../gdscript_analyzer.h"
#include "../gdscript_cache.h"
#include "../gdscript_compiler.h"
#include "../gdscript_function.h"
#include "../gdscript_tokenizer_buffer.h"
#include "../he_native_data.h"
#include "he_native_toolchain.h"
#include "he_script_outline.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/io/config_file.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/he_pack_protection.h"
#include "core/io/marshalls.h"
#include "core/io/resource_loader.h"
#include "core/object/worker_thread_pool.h"
#include "core/os/os.h"
#include "core/os/thread.h"
#include "core/string/string_builder.h"
#include "core/string/translation_server.h"
#include "core/variant/variant_internal.h"
#include "core/variant/variant_parser.h"
#include "editor/editor_node.h"
#include "editor/gui/progress_dialog.h"
#include "editor/settings/editor_settings.h"

#include <cstdio>

using F = GDScriptFunction;

static constexpr int MAX_FILE_SIZE = 400000; // Characters.
// Compilers need too long for the ones over this size, or crashes, if the functions of the prelude are inlined in them.
static constexpr int LARGE_FUNCTION_SIZE = 30000;
static constexpr int LARGE_FUNCTION_SIZE_MSVC = 5000; // To run the project, since exports can take longer to get faster code.
static constexpr int BLOCK_SIZE = 150000; // Of scripts that are built again together when one changes.
static const char *PROGRESS_PREFIX = "HE_NATIVE_PROGRESS ";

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
#ifdef LARGE
#define INLINE static __declspec(noinline)
#else
#define INLINE static __forceinline
#endif
#define EXPORT __declspec(dllexport)
#pragma warning(disable: 4102 4146)
#else
#ifdef LARGE
#define INLINE static __attribute__((noinline, unused))
#else
#define INLINE static inline __attribute__((always_inline, unused))
#endif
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
	uint64_t id[2];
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

String HENativeCompiler::_write_instruction(const GDScriptFunction *p_function, const HEGDScriptNative::Code &p_code, const HEGDScriptNative::Instruction &p_instruction) const {
	const int *code = p_function->_code_ptr + p_instruction.ip;
	const int ip = p_instruction.ip;
	const auto pointer = [&](int p_operand) { return _pointer(code[p_operand]); };
	const String jump = vformat("goto L%d;", p_instruction.jump);
	// Only an error in debug builds.
	const String check = release ? String("(void)oob;}") : vformat("if(oob) VM(%d)}", ip);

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
			return vformat("{uint8_t oob=0;p->indexed_setters[p->code[%d]](%s,I%s,%s,&oob);", ip + 4, pointer(1), pointer(2), pointer(3)) + check;
		case F::OPCODE_GET_INDEXED_VALIDATED:
			return vformat("{uint8_t oob=0;p->indexed_getters[p->code[%d]](%s,I%s,%s,&oob);", ip + 4, pointer(1), pointer(2), pointer(3)) + check;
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
			return vformat("VM(%d)", ip);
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
	int line = p_function->_initial_line;
	uint32_t next_line = 0;
	const uint32_t first = slow_lines.size();
	for (const HEGDScriptNative::Instruction &instruction : p_code.instructions) {
		while (next_line < p_code.lines.size() && p_code.lines[next_line].ip <= instruction.ip) {
			line = p_code.lines[next_line++].line;
		}
		switch (instruction.opcode) {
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
	const String symbol_file = ProjectSettings::get_singleton()->globalize_path(String(p_function->get_source()).get_slice("::", 0)).c_escape();
	int symbol_line = MAX(p_function->_initial_line, 1);
	uint32_t next_line = 0;
	const String location = vformat("#line %d \"%s\"\n", symbol_line, symbol_file);
	for (const HEGDScriptNative::Instruction &instruction : p_code.instructions) {
		if (symbols) {
			while (next_line < p_code.lines.size() && p_code.lines[next_line].ip <= instruction.ip) {
				symbol_line = MAX(p_code.lines[next_line++].line, 1);
			}
			source += vformat("#line %d \"%s\"\n", symbol_line, symbol_file);
		}
		if (targets.has(instruction.ip)) {
			source += vformat("L%d:;", instruction.ip);
		}
		source += "\t";
		source += _write_instruction(p_function, p_code, instruction);
		source += "\n";
	}
	source += "}\n";

	Compiled result;
	result.name = "f" + HEGDScriptNative::get_id_text(p_code.hash);
	result.path = p_function->get_source();
	if (symbols) {
		result.location = location;
		const String name = "_" + String(p_function->get_source()).get_file().get_basename() + "_" + String(p_function->get_name());
		for (int i = 0; i < name.length(); i++) {
			result.name += is_ascii_identifier_char(name[i]) ? String::chr(name[i]) : String("_");
		}
	}
	memcpy(result.hash, p_code.hash, sizeof(result.hash));
	result.source = source.as_string();
	compiled.push_back(result);
	statistics.instructions += p_code.instructions.size();
}

void HENativeCompiler::_collect(const GDScriptFunction *p_function, const HEGDScriptNative::Code &p_code) {
	if (singleton) {
		singleton->_add_function(p_function, p_code);
		if (singleton->keep_codes) {
			singleton->codes[p_function] = p_code;
		}
	}
}

void HENativeCompiler::begin(const HashSet<String> &p_sources, bool p_release, bool p_keep_codes, bool p_lines) {
	ERR_FAIL_COND(singleton);
	singleton = this;
	release = p_release;
	keep_codes = p_keep_codes;
	sources = p_sources;
	HEGDScriptNative::set_collector(_collect, p_release, p_lines);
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

String HENativeCompiler::_get_id() const {
	String text = vformat("%d %d ", HEGDScriptNative::ABI_VERSION, release);
	for (const Compiled &E : compiled) {
		text += HEGDScriptNative::get_id_text(E.hash);
	}
	return text.md5_text();
}

Error HENativeCompiler::_write_sources(const String &p_dir, const String &p_tool_id, bool p_incremental, int p_large_size, LocalVector<Unit> &r_units) const {
	const String prelude = _get_prelude();
	Error err = _write_text(p_dir.path_join("prelude.h"), prelude);
	if (err != OK) {
		return err;
	}

	// To use the other files again when a script changes, the file of each one can't depend on the rest.
	int64_t total_size = 0;
	for (const Compiled &function : compiled) {
		total_size += function.source.length();
	}
	const uint32_t blocks = Math::next_power_of_2(uint32_t(total_size / BLOCK_SIZE + 1));
	HashMap<String, LocalVector<uint32_t>> groups;
	for (uint32_t i = 0; i < compiled.size(); i++) {
		const bool large = compiled[i].source.length() > p_large_size;
		groups[String(large ? "large " : "small ") + (p_incremental ? itos(compiled[i].path.hash() & (blocks - 1)) : String())].push_back(i);
	}

	// The slowest ones first, so that none of them is left alone at the end.
	for (const char *prefix : { "large ", "small " }) {
		for (const KeyValue<String, LocalVector<uint32_t>> &E : groups) {
			if (!E.key.begins_with(prefix)) {
				continue;
			}
			uint32_t next = 0;
			while (next < E.value.size()) {
				Unit unit;
				StringBuilder source;
				if (E.key.begins_with("large ")) {
					source += "#define LARGE\n";
				}
				source += "#include \"prelude.h\"\n";
				while (next < E.value.size() && unit.size < MAX_FILE_SIZE) {
					const Compiled &function = compiled[E.value[next]];
					source += function.location + "HIDDEN int32_t " + function.name + function.source;
					unit.size += function.source.length();
					unit.functions.push_back(E.value[next]);
					next++;
				}
				const String text = source.as_string();
				unit.name = p_incremental ? (p_tool_id + prelude + text).md5_text() : vformat("scripts_%d", r_units.size());
				err = _write_text(p_dir.path_join(unit.name + ".c"), text);
				if (err != OK) {
					return err;
				}
				r_units.push_back(unit);
			}
		}
	}
	return _write_library(p_dir, r_units);
}

Error HENativeCompiler::_write_library(const String &p_dir, const LocalVector<Unit> &p_units) const {
	StringBuilder declarations;
	StringBuilder functions;
	int count = 0;
	for (const Unit &unit : p_units) {
		if (unit.failed) {
			continue;
		}
		for (const uint32_t index : unit.functions) {
			const Compiled &E = compiled[index];
			declarations += vformat("HIDDEN int32_t %s(Context *, int32_t);\n", E.name);
			functions += vformat("{{0x%sULL,0x%sULL},%s},\n", String::num_uint64(E.hash[0], 16), String::num_uint64(E.hash[1], 16), E.name);
			count++;
		}
	}

	StringBuilder library;
	library += "#include \"prelude.h\"\n#ifdef _MSC_VER\nint _fltused=0;\n#endif\nHIDDEN Host host;\n";
	library += "#ifdef NO_RUNTIME\nint __stdcall DllMainCRTStartup(void *a,uint32_t b,void *c){(void)a;(void)b;(void)c;return 1;}\n#endif\n";
	library += declarations.as_string();
	library += "static const LibraryFunction functions[]={\n";
	library += functions.as_string();
	const String id = _get_id();
	library += vformat("};\nstatic const Library library={ABI,%d,functions,{0x%sULL,0x%sULL}};\n", count, id.left(16), id.substr(16));
	// Empty share slot. The exporter fills it when the pack key is split between the game and this library.
	uint8_t marker[HEPackProtection::KEY_SIZE];
	HEPackProtection::get_library_share_marker(marker);
	library += "static volatile unsigned char he_library_share[128]={";
	for (int i = 0; i < HEPackProtection::KEY_SIZE; i++) {
		library += vformat("%d,", int(marker[i]));
	}
	library += "};\n";
	library += vformat("EXPORT const Library *%s(const Host *h){\n", HEGDScriptNative::LIBRARY_SYMBOL);
	library += "if(h->abi_version!=ABI||h->variant_size!=VS||h->variant_data_offset!=DATA||h->real_size!=sizeof(real_t)||h->operation_count!=OPERATIONS) return 0;\n";
	// The volatile read keeps the share slot in the binary, where the exporter can fill it.
	library += "host=*h;\n(void)he_library_share[0];\nreturn &library;\n}\n";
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

static bool _is_in_path(const String &p_program) {
#ifdef WINDOWS_ENABLED
	const PackedStringArray dirs = OS::get_singleton()->get_environment("PATH").split(";", false);
	const String file = p_program + ".exe";
#else
	const PackedStringArray dirs = OS::get_singleton()->get_environment("PATH").split(":", false);
	const String file = p_program;
#endif
	for (const String &dir : dirs) {
		if (FileAccess::exists(dir.path_join(file))) {
			return true;
		}
	}
	return false;
}

// The target of Zig, empty if it isn't supported.
static String _get_zig_target(const String &p_platform, const String &p_architecture) {
	struct Target {
		const char *platform;
		const char *architecture;
		const char *target;
	};
	static constexpr Target TARGETS[] = {
		{ "windows", "x86_64", "x86_64-windows-gnu" },
		{ "windows", "x86_32", "x86-windows-gnu" },
		{ "windows", "arm64", "aarch64-windows-gnu" },
		{ "linux", "x86_64", "x86_64-linux-gnu.2.28" },
		{ "linux", "x86_32", "x86-linux-gnu.2.28" },
		{ "linux", "arm64", "aarch64-linux-gnu.2.28" },
		{ "linux", "arm32", "arm-linux-gnueabihf.2.28" },
		{ "macos", "x86_64", "x86_64-macos.11.0" },
		{ "macos", "arm64", "aarch64-macos.11.0" },
		{ "android", "x86_64", "x86_64-linux-android" },
		{ "android", "x86_32", "x86-linux-android" },
		{ "android", "arm64", "aarch64-linux-android" },
		{ "android", "arm32", "arm-linux-androideabi" },
		{ "ios", "arm64", "aarch64-ios.15.0" },
		{ "ios", "arm64_simulator", "aarch64-ios.15.0-simulator" },
		{ "ios", "x86_64_simulator", "x86_64-ios.15.0-simulator" },
		{ "visionos", "arm64", "aarch64-visionos.26.0" },
		{ "visionos", "arm64_simulator", "aarch64-visionos.26.0-simulator" },
		{ "web", "wasm32", "wasm32-freestanding" },
		{ "web", "wasm32_threads", "wasm32-freestanding" },
	};
	for (const Target &E : TARGETS) {
		if (p_platform == E.platform && p_architecture == E.architecture) {
			return E.target;
		}
	}
	return String();
}

bool HENativeCompiler::is_target_supported(const String &p_platform, const String &p_architecture) {
	return !_get_zig_target(p_platform, p_architecture).is_empty();
}

String HENativeCompiler::get_library_path(const Options &p_options, const String &p_architecture) {
	return p_options.architecture.contains_char(',') ? p_options.output.get_base_dir().path_join(p_architecture).path_join(p_options.output.get_file()) : p_options.output;
}

static bool _can_build(const String &p_compiler, const String &p_platform, const String &p_architecture) {
	const String name = p_compiler.get_file();
	if (name == "vcvarsall.bat") {
		return p_platform == "windows" && p_architecture != "x86_32";
	}
	if (name.get_basename() == "zig") {
		return true;
	}
	if (p_platform == HENativeCompiler::get_host_platform() && (p_architecture == HENativeCompiler::get_host_architecture() || p_platform == "macos")) {
		return true;
	}
	// Cross compilers have the target in their names, like `x86_64-w64-mingw32-gcc`.
	const String cpu = p_architecture == "arm64" ? "aarch64" : (p_architecture == "arm32" ? "arm" : (p_architecture == "x86_32" ? "i686" : p_architecture));
	const bool is_system = p_platform == "windows" ? name.contains("mingw") : (p_platform == "android" ? name.contains("android") : (p_platform == "linux" && name.contains("linux") && !name.contains("android")));
	return is_system && name.begins_with(cpu);
}

Error HENativeCompiler::require_compiler(const String &p_platform, const String &p_architectures, bool p_to_run, String &r_compiler, String &r_error) {
	r_compiler = EDITOR_GET("export/he_native/compiler");
	const String zig = _find_zig();
	const String first = p_architectures.get_slicec(',', 0);
	const String installed = _find_installed_compiler(p_platform, first);
	bool can_use_installed = true;
	bool can_use_chosen = !r_compiler.is_empty();
	for (const String &architecture : p_architectures.split(",")) {
		can_use_installed = can_use_installed && !_find_installed_compiler(p_platform, architecture).is_empty();
		can_use_chosen = can_use_chosen && _can_build(r_compiler, p_platform, architecture);
	}
	if (can_use_chosen) {
		return OK;
	}
	if (can_use_installed && EDITOR_GET("export/he_native/use_installed_compiler")) {
		r_compiler = installed;
		return OK;
	}
	if (zig.is_empty()) {
		const Error err = HENativeToolchain::request(p_to_run, can_use_installed, r_error);
		if (err != OK) {
			return err;
		}
	}
	r_compiler = zig.is_empty() ? HENativeToolchain::get_path() : zig;
	if (r_compiler.is_empty()) {
		r_compiler = installed;
	}
	return OK;
}

String HENativeCompiler::find_compiler(const String &p_platform, const String &p_architecture) {
	const String zig = _find_zig();
	return zig.is_empty() ? _find_installed_compiler(p_platform, p_architecture) : zig;
}

String HENativeCompiler::_find_zig() {
	const String path = HENativeToolchain::get_path();
	return path.is_empty() && _is_in_path("zig") ? String("zig") : path;
}

String HENativeCompiler::_find_installed_compiler(const String &p_platform, const String &p_architecture) {
#ifdef WINDOWS_ENABLED
	if (p_platform == "windows" && p_architecture != "x86_32") {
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
	if (p_platform == get_host_platform() && (p_architecture == get_host_architecture() || p_platform == "macos")) {
		for (const char *name : { "clang", "gcc", "cc" }) {
			if (_is_in_path(name)) {
				return name;
			}
		}
	}
	return String();
}

// The generated code is not needed anymore and it says a lot about the scripts.
static void _remove_build_dir(const String &p_dir) {
	Ref<DirAccess> build_dir = DirAccess::open(p_dir);
	if (build_dir.is_valid()) {
		build_dir->erase_contents_recursive();
		DirAccess::remove_absolute(p_dir);
	}
}

static Error _finish_build(const String &p_dir, const String &p_output, String &r_error, const String &p_symbols = String()) {
	DirAccess::make_dir_recursive_absolute(p_output.get_base_dir());
	Error err = DirAccess::copy_absolute(p_dir.path_join("library.dll"), p_output);
	if (err == OK && !p_symbols.is_empty()) {
		DirAccess::make_dir_recursive_absolute(p_symbols.get_base_dir());
		const String built = p_dir.path_join("library.symbols");
		if (DirAccess::dir_exists_absolute(built)) {
			_remove_build_dir(p_symbols); // Of the same scripts, exported before.
			err = DirAccess::rename_absolute(built, p_symbols);
		} else {
			err = DirAccess::copy_absolute(built, p_symbols);
		}
	}

	_remove_build_dir(p_dir);
	if (err != OK) {
		r_error = "Can't write the native scripts library.";
	}
	return err;
}

struct HEBuildProcess {
	String program;
	List<String> arguments;
	String object; // Removed if it fails.
	String log;
	bool failed = false;

	void run() {
		int exit_code = -1;
		failed = OS::get_singleton()->execute(program, arguments, &log, &exit_code, true) != OK || exit_code != 0;
		if (failed && !object.is_empty() && FileAccess::exists(object)) {
			DirAccess::remove_absolute(object);
		}
	}

	static void run_one(void *p_processes, uint32_t p_index) {
		static_cast<HEBuildProcess *>(p_processes)[p_index].run();
	}
};

// Turns the generated files into objects with the same name, and those into `library.dll`.
struct HEBuildTool {
	String dir;
	bool symbols = false;
	String log; // Of what failed.

	virtual String get_id() const = 0; // Objects are only used again with the same one.
	virtual Error prepare() { return OK; }
	// The last one is without optimizations.
	virtual int get_variant_count() const = 0;
	// Files without an object at the end are the ones that failed.
	virtual void compile(const Vector<String> &p_files, int p_variant) = 0;
	// Also compiles `library.c`.
	virtual bool link(const Vector<String> &p_files) = 0;
	virtual ~HEBuildTool() {}
};

struct HEToolMSVC : public HEBuildTool {
	static constexpr const char *FLAGS[] = {
		"/nologo /c /MP /O2 /Oi /GS- /Gy /fp:precise /W1 /TC",
		"/nologo /c /MP /O2 /Ob0 /Oi /GS- /Gy /fp:precise /W1 /TC",
		"/nologo /c /MP /Od /GS- /Gy /fp:precise /W1 /TC",
	};

	String environment_script;
	String target;
	String symbols_name;

	bool run_script(const String &p_name, const String &p_text, bool p_unicode = false) {
		const String path = dir.path_join(p_name);
		if (_write_text(path, "@echo off\r\ncd /d \"%~dp0\"\r\n" + p_text) != OK) {
			return false;
		}
		HEBuildProcess process;
		process.program = "cmd.exe";
		process.arguments.push_back("/d");
		if (p_unicode) {
			process.arguments.push_back("/u");
		}
		process.arguments.push_back("/c");
		process.arguments.push_back("call"); // Without it the quotes are lost if the path has some characters, like "&".
		process.arguments.push_back(path.replace_char('/', '\\'));
		process.run();
		if (process.failed) {
			log += process.log;
		}
		return !process.failed;
	}

	virtual String get_id() const override { return environment_script + target + FLAGS[0]; }

	virtual Error prepare() override {
		// It is slow, so only once.
		if (!run_script("environment.bat", vformat("set VSCMD_SKIP_SENDTELEMETRY=1\r\ncall \"%s\" %s >nul\r\nif errorlevel 1 exit /b 1\r\nset >environment.txt\r\n", environment_script.replace_char('/', '\\'), target), true)) {
			return ERR_CANT_OPEN;
		}
		const Vector<uint8_t> data = FileAccess::get_file_as_bytes(dir.path_join("environment.txt"));
		const String text = String::utf16(reinterpret_cast<const char16_t *>(data.ptr()), data.size() / 2);
		for (const String &line : text.split("\n", false)) {
			const int separator = line.find_char('=');
			if (separator > 0) {
				OS::get_singleton()->set_environment(line.left(separator), line.substr(separator + 1).trim_suffix("\r"));
			}
		}
		return OK;
	}

	virtual int get_variant_count() const override { return std_size(FLAGS); }

	virtual void compile(const Vector<String> &p_files, int p_variant) override {
		// Command lines have a limit of characters.
		if (_write_text(dir.path_join("files.rsp"), String(".c\r\n").join(p_files) + ".c\r\n") == OK) {
			run_script("compile.bat", vformat("cl %s %s @files.rsp\r\n", FLAGS[p_variant], symbols ? "/Z7" : ""));
		}
	}

	virtual bool link(const Vector<String> &p_files) override {
		String script = vformat("cl %s library.c\r\nif errorlevel 1 exit /b 1\r\n", FLAGS[0]);
		script += "link /nologo /DLL /NOENTRY /NODEFAULTLIB /OPT:REF /OPT:ICF /Brepro /OUT:library.dll library.obj chkstk.obj @objects.rsp";
		if (symbols) {
			script += vformat(" /DEBUG:FULL /PDB:library.symbols /PDBALTPATH:%s.pdb", symbols_name);
		}
		return _write_text(dir.path_join("objects.rsp"), String(".obj\r\n").join(p_files) + ".obj\r\n") == OK && run_script("link.bat", script + "\r\n");
	}
};

// Zig, Clang and GCC.
struct HEToolClang : public HEBuildTool {
	static constexpr const char *FLAGS[] = { "-O2", "-O0" };

	String program;
	List<String> target_arguments;
	List<String> compile_arguments;
	List<String> link_arguments;
	String built; // The linker chooses the name of the symbols with the one of the library.
	bool windows = false;
	bool apple = false;
	bool web = false;
	bool web_threads = false;

	static void _append(List<String> &r_list, const List<String> &p_arguments) {
		for (const String &argument : p_arguments) {
			r_list.push_back(argument);
		}
	}

	virtual String get_id() const override {
		String id = program + FLAGS[0];
		List<String> arguments(target_arguments);
		_append(arguments, compile_arguments);
		for (const String &argument : arguments) {
			id += " " + argument;
		}
		return id;
	}

	virtual Error prepare() override {
		// Zig keeps a copy of everything that it builds.
		OS::get_singleton()->set_environment("ZIG_LOCAL_CACHE_DIR", dir.path_join("cache"));
		return OK;
	}

	virtual int get_variant_count() const override { return std_size(FLAGS); }

	virtual void compile(const Vector<String> &p_files, int p_variant) override {
		LocalVector<HEBuildProcess> processes;
		for (const String &file : p_files) {
			HEBuildProcess process;
			process.program = program;
			process.object = dir.path_join(file + ".obj");
			process.arguments = target_arguments;
			_append(process.arguments, compile_arguments);
			process.arguments.push_back(FLAGS[p_variant]);
			if (symbols) {
				process.arguments.push_back("-g");
			}
			process.arguments.push_back("-c");
			process.arguments.push_back(dir.path_join(file + ".c"));
			process.arguments.push_back("-o");
			process.arguments.push_back(process.object);
			processes.push_back(process);
		}
		const WorkerThreadPool::GroupID group = WorkerThreadPool::get_singleton()->add_native_group_task(&HEBuildProcess::run_one, processes.ptr(), processes.size(), -1, true, "HENativeCompiler");
		WorkerThreadPool::get_singleton()->wait_for_group_task_completion(group);
		for (const HEBuildProcess &process : processes) {
			if (process.failed) {
				log += process.log;
			}
		}
	}

	bool link_objects(const String &p_output, const List<String> &p_arguments) {
		HEBuildProcess process;
		process.program = program;
		if (!web) {
			process.arguments = target_arguments;
		}
		_append(process.arguments, link_arguments);
		_append(process.arguments, p_arguments);
		process.arguments.push_back("-o");
		process.arguments.push_back(dir.path_join(p_output));
		process.arguments.push_back("@" + dir.path_join("objects.rsp"));
		process.run();
		if (process.failed) {
			log += process.log;
		}
		return !process.failed;
	}

	bool run_program(const String &p_program, const List<String> &p_arguments) {
		HEBuildProcess process;
		process.program = p_program;
		process.arguments = p_arguments;
		process.run();
		if (process.failed) {
			log += process.log + "\n" + vformat("\"%s\" failed. The symbols need the Command Line Tools of Xcode.", p_program);
		}
		return !process.failed;
	}

	virtual bool link(const Vector<String> &p_files) override {
		Vector<String> own_files = { "library" };
		if (web_threads) {
			// Emscripten calls it in every thread. Zero means that the module has no data of its own for each one.
			if (_write_text(dir.path_join("threads.c"), "__attribute__((visibility(\"default\"))) void *_emscripten_tls_init(void) {\n\treturn 0;\n}\n") != OK) {
				return false;
			}
			own_files.push_back("threads");
		}
		compile(own_files, 0);

		// Command lines have a limit of characters.
		String objects;
		for (const Vector<String> &files : { own_files, p_files }) {
			for (const String &file : files) {
				objects += "\"" + dir.path_join(file + ".obj") + "\"\n";
			}
		}
		if (_write_text(dir.path_join("objects.rsp"), objects) != OK) {
			return false;
		}

		if (symbols && windows) {
			return link_objects(built + ".dll", { "-g" }) &&
					DirAccess::rename_absolute(dir.path_join(built + ".dll"), dir.path_join("library.dll")) == OK &&
					DirAccess::rename_absolute(dir.path_join(built + ".pdb"), dir.path_join("library.symbols")) == OK;
		}
		if (symbols && apple) {
			// Debuggers match both files by the UUID of the library, so it can't be linked twice. The symbols are read from the objects.
			const String library = dir.path_join(built);
			return link_objects(built, { "-g" }) &&
					run_program("/usr/bin/dsymutil", { library, "-o", dir.path_join("library.symbols") }) &&
					run_program("/usr/bin/strip", { "-S", "-x", library }) &&
					DirAccess::rename_absolute(library, dir.path_join("library.dll")) == OK;
		}
		// Twice, since not every compiler comes with a tool to take the symbols out.
		return link_objects("library.dll", { "-s" }) && (!symbols || link_objects("library.symbols", { "-g" }));
	}
};

static bool _has_object(const String &p_dir, const String &p_name) {
	// MSVC leaves an empty one when it crashes.
	Ref<FileAccess> file = FileAccess::open(p_dir.path_join(p_name + ".obj"), FileAccess::READ);
	return file.is_valid() && file->get_length() > 0;
}

struct HECompileThread {
	HEBuildTool *tool = nullptr;
	Vector<String> files;
	int variant = 0;
	SafeFlag finished;

	static void run(void *p_data) {
		HECompileThread &data = *static_cast<HECompileThread *>(p_data);
		data.tool->compile(data.files, data.variant);
		data.finished.set();
	}
};

Error HENativeCompiler::_build_units(HEBuildTool &p_tool, const String &p_objects_dir, bool p_only_native, LocalVector<Unit> &p_units, String &r_error) {
	const String &dir = p_tool.dir;
	int64_t total_size = 0;
	int64_t ready_size = 0;
	LocalVector<Unit *> pending;
	for (Unit &unit : p_units) {
		total_size += unit.size;
		if (!p_objects_dir.is_empty() && _has_object(p_objects_dir, unit.name) && DirAccess::copy_absolute(p_objects_dir.path_join(unit.name + ".obj"), dir.path_join(unit.name + ".obj")) == OK) {
			ready_size += unit.size;
		} else {
			pending.push_back(&unit);
		}
	}

	const auto fail = [&]() -> Error {
		r_error = "The C compiler failed.\n" + p_tool.log.strip_edges().left(4000);
		return ERR_COMPILATION_FAILED;
	};
	if (p_tool.prepare() != OK) {
		return fail();
	}

	// The compiler can crash while it optimizes some functions.
	for (int variant = 0; variant < p_tool.get_variant_count() && !pending.is_empty(); variant++) {
		HECompileThread data;
		data.tool = &p_tool;
		data.variant = variant;
		for (const Unit *unit : pending) {
			data.files.push_back(unit->name);
		}
		Thread thread;
		thread.start(&HECompileThread::run, &data);
		HashSet<const Unit *> done;
		int64_t done_size = ready_size;
		_print_progress(done_size, total_size);
		while (!data.finished.is_set()) {
			OS::get_singleton()->delay_usec(100000);
			const int64_t last_size = done_size;
			for (const Unit *unit : pending) {
				if (!done.has(unit) && _has_object(dir, unit->name)) {
					done.insert(unit);
					done_size += unit->size;
				}
			}
			if (done_size != last_size) {
				_print_progress(done_size, total_size);
			}
		}
		thread.wait_to_finish();

		const bool optimized = variant + 1 < p_tool.get_variant_count();
		LocalVector<Unit *> missing;
		for (Unit *unit : pending) {
			if (!_has_object(dir, unit->name)) {
				missing.push_back(unit);
				continue;
			}
			ready_size += unit->size;
			if (!optimized) {
				statistics.unoptimized_functions += unit->functions.size();
			}
			if (!p_objects_dir.is_empty() && optimized) {
				// The process can be stopped at any time, and an incomplete object would be used the next time.
				const String object = p_objects_dir.path_join(unit->name + ".obj");
				if (DirAccess::copy_absolute(dir.path_join(unit->name + ".obj"), object + ".tmp") == OK) {
					DirAccess::rename_absolute(object + ".tmp", object);
				}
			}
		}
		pending = missing;
	}

	if (!pending.is_empty()) {
		if (p_only_native || pending.size() == p_units.size()) {
			return fail();
		}
		for (Unit *unit : pending) {
			unit->failed = true;
			statistics.failed_functions += unit->functions.size();
		}
		print_line(p_tool.log);
		if (_write_library(dir, p_units) != OK) {
			r_error = "Can't write the generated code.";
			return ERR_FILE_CANT_WRITE;
		}
	}

	Vector<String> objects;
	HashSet<String> used;
	for (const Unit &unit : p_units) {
		if (!unit.failed) {
			objects.push_back(unit.name);
			used.insert(unit.name + ".obj");
		}
	}
	if (!p_tool.link(objects) || !FileAccess::exists(dir.path_join("library.dll"))) {
		if (!p_objects_dir.is_empty()) {
			// In case that one of the objects is damaged.
			for (const String &file : DirAccess::get_files_at(p_objects_dir)) {
				DirAccess::remove_absolute(p_objects_dir.path_join(file));
			}
		}
		return fail();
	}
	if (!p_objects_dir.is_empty()) {
		for (const String &file : DirAccess::get_files_at(p_objects_dir)) {
			if (!used.has(file)) {
				DirAccess::remove_absolute(p_objects_dir.path_join(file));
			}
		}
	}
	return OK;
}

void HENativeCompiler::_print_progress(int64_t p_done, int64_t p_total) const {
	if (print_progress) {
		print_line(vformat("%s%d", PROGRESS_PREFIX, p_total > 0 ? p_done * 100 / p_total : 0));
	}
}

Error HENativeCompiler::build(const Options &p_options, String &r_error) {
	const String compiler = p_options.compiler.is_empty() ? find_compiler(p_options.platform, p_options.architecture) : p_options.compiler;
	if (compiler.is_empty()) {
		r_error = "No C compiler was found for this platform.";
		return ERR_UNCONFIGURED;
	}

	const String output = ProjectSettings::get_singleton()->globalize_path(p_options.output);
	const String dir = output.get_basename() + "_build";
	const bool with_symbols = p_options.symbols && has_symbols(p_options.platform);
	const bool windows = p_options.platform == "windows";
	const bool apple = p_options.platform == "macos" || p_options.platform == "ios" || p_options.platform == "visionos";
	const String id = _get_id();
	const String symbols_name = "he_scripts_" + id.left(8);

	HEToolMSVC msvc;
	HEToolClang clang;
	const bool is_msvc = compiler.get_file() == "vcvarsall.bat";
	if (is_msvc) {
		const String target = p_options.architecture == "arm64" ? "arm64" : "x64";
		const String host = get_host_architecture() == "arm64" ? "arm64" : "x64";
		msvc.environment_script = compiler;
		msvc.target = target == host ? target : host + "_" + target;
		msvc.symbols_name = symbols_name;
	} else {
		const bool zig = compiler.get_file().get_basename() == "zig";
		clang.program = compiler;
		clang.built = apple ? output.get_file() : symbols_name;
		clang.windows = windows;
		clang.apple = apple;
		clang.web = p_options.platform == "web";
		clang.web_threads = clang.web && p_options.architecture == "wasm32_threads";
		if (clang.web && !zig) {
			r_error = "Only Zig can build native scripts for the web.";
			return ERR_UNAVAILABLE;
		}
		if (zig) {
			clang.target_arguments = { "cc", "-target", _get_zig_target(p_options.platform, p_options.architecture) };
		} else if (p_options.platform == "macos") {
			clang.target_arguments = { "-arch", p_options.architecture };
		}
		clang.compile_arguments = { "-fPIC", "-fno-strict-aliasing", "-fwrapv", "-ffp-contract=off", "-fvisibility=hidden", "-w" };
		if (zig) {
			// It adds these checks to code without optimizations.
			clang.compile_arguments.push_back("-fno-sanitize=all");
			clang.compile_arguments.push_back("-fno-stack-protector");
		}
		if (clang.web) {
			if (clang.web_threads) {
				clang.compile_arguments.push_back("-matomics");
				clang.compile_arguments.push_back("-mbulk-memory");
			}
			// A side module of Emscripten, which is what its linker makes too.
			clang.link_arguments = { "wasm-ld", "-shared", "--experimental-pic", String("--export=") + HEGDScriptNative::LIBRARY_SYMBOL };
			if (clang.web_threads) {
				clang.link_arguments.push_back("--shared-memory");
				clang.link_arguments.push_back("--export=_emscripten_tls_init");
			}
		} else {
			clang.link_arguments.push_back("-shared");
		}
		if (zig && (windows || p_options.platform == "linux" || p_options.platform == "android")) {
			// The library needs nothing from the system, only what the processor doesn't have. The first time that
			// Zig builds the libraries of Windows it needs more than a minute.
			if (windows) {
				clang.compile_arguments.push_back("-DNO_RUNTIME");
			}
			clang.link_arguments.push_back("-nostdlib");
			clang.link_arguments.push_back("-lcompiler_rt");
		}
		if (apple) {
			// The default one has the folder where it was built.
			String install_name = output.get_file();
			if (p_options.platform != "macos") {
				const String framework = install_name.get_basename();
				install_name = framework + ".framework/" + framework;
			}
			// Not with "-Wl", since the name can have commas.
			clang.link_arguments.push_back("-install_name");
			clang.link_arguments.push_back("@rpath/" + install_name);
		}
		if (p_options.platform == "android") {
			clang.link_arguments.push_back("-Wl,-soname," + output.get_file());
			clang.link_arguments.push_back("-Wl,-z,max-page-size=16384");
		}
		if (with_symbols && !windows && !apple) {
			clang.link_arguments.push_back("-Wl,--build-id=0x" + id);
		}
	}
	HEBuildTool &tool = is_msvc ? static_cast<HEBuildTool &>(msvc) : clang;
	tool.dir = dir;
	tool.symbols = with_symbols;

	_remove_build_dir(dir); // Of a process that was stopped.
	Error err = DirAccess::make_dir_recursive_absolute(dir);
	String objects_dir;
	if (err == OK && !p_options.objects_dir.is_empty()) {
		objects_dir = ProjectSettings::get_singleton()->globalize_path(p_options.objects_dir);
		err = DirAccess::make_dir_recursive_absolute(objects_dir);
	}
	LocalVector<Unit> units;
	if (err == OK) {
		const bool incremental = !objects_dir.is_empty();
		err = _write_sources(dir, tool.get_id(), incremental, is_msvc && incremental ? LARGE_FUNCTION_SIZE_MSVC : LARGE_FUNCTION_SIZE, units);
	}
	if (err != OK) {
		r_error = "Can't write the generated code.";
		return err;
	}
	if (FileAccess::exists(output)) {
		DirAccess::remove_absolute(output);
	}

	err = _build_units(tool, objects_dir, p_options.only_native, units, r_error);
	if (err != OK) {
		r_error = vformat("%s\n%s", compiler, r_error);
		_remove_build_dir(dir);
		return err;
	}

	String symbols_path;
	if (with_symbols) {
		// Debuggers look for the files by these names.
		const String symbols_dir = p_options.symbols_dir.is_empty() ? get_symbols_path(p_options, id) : p_options.symbols_dir;
		symbols_path = ProjectSettings::get_singleton()->globalize_path(symbols_dir).path_join(p_options.architecture);
		if (apple) {
			symbols_path = symbols_path.path_join(output.get_file() + ".dSYM");
		} else {
			symbols_path = symbols_path.path_join(windows ? symbols_name + ".pdb" : ".build-id/" + id.left(2) + "/" + id.substr(2) + ".debug");
		}
	}
	return _finish_build(dir, output, r_error, symbols_path);
}

static Error _run_with_progress(const List<String> &p_arguments, int p_scripts, String &r_log) {
	const Dictionary process = OS::get_singleton()->execute_with_pipe(OS::get_singleton()->get_executable_path(), p_arguments, false);
	if (process.is_empty()) {
		return ERR_CANT_FORK;
	}
	const Ref<FileAccess> pipes[2] = { process["stdio"], process["stderr"] };
	const ProcessID pid = process["pid"];
	Vector<uint8_t> output[2];

	EditorProgress progress("he_native_compile", TTR("Compiling Scripts to Native Code"), 100, true);
	const uint64_t start = OS::get_singleton()->get_ticks_msec();
	int percent = -1;
	int parsed = 0;
	bool running = true;
	bool canceled = false;
	while (running) {
		running = OS::get_singleton()->is_process_running(pid);
		for (int i = 0; i < 2; i++) {
			uint8_t buffer[4096];
			while (true) {
				const uint64_t read = pipes[i]->get_buffer(buffer, sizeof(buffer));
				if (read == 0 || read > sizeof(buffer)) {
					break;
				}
				const int size = output[i].size();
				output[i].resize(size + read);
				memcpy(output[i].ptrw() + size, buffer, read);
			}
		}
		for (int i = parsed; i < output[0].size(); i++) {
			if (output[0][i] == '\n') {
				const String line = String::utf8(reinterpret_cast<const char *>(output[0].ptr()) + parsed, i - parsed);
				if (line.begins_with(PROGRESS_PREFIX)) {
					percent = line.trim_prefix(PROGRESS_PREFIX).to_int();
				}
				parsed = i + 1;
			}
		}
		if (!running) {
			break;
		}

		if (ProgressDialog::get_singleton() && !EditorNode::is_cmdline_mode()) {
			ProgressDialog::get_singleton()->set_task_indeterminate("he_native_compile", percent < 0 || percent >= 100);
		}
		String state = percent < 0 ? vformat(TTR("Reading %d scripts..."), p_scripts) : (percent < 100 ? vformat(TTR("Building the native code... %d%%"), percent) : TTR("Putting the library together..."));
		if (!EditorNode::is_cmdline_mode()) {
			const int seconds = (OS::get_singleton()->get_ticks_msec() - start) / 1000;
			state += vformat(" (%d:%02d)", seconds / 60, seconds % 60);
		}
		if (progress.step(state, MAX(percent, 0))) {
			canceled = true;
#ifdef WINDOWS_ENABLED
			// Also the C compiler.
			OS::get_singleton()->execute("taskkill", { "/T", "/F", "/PID", itos(pid) });
#else
			OS::get_singleton()->kill(pid);
#endif
			break;
		}
		OS::get_singleton()->delay_usec(15000);
	}
	for (const Vector<uint8_t> &E : output) {
		r_log += String::utf8(reinterpret_cast<const char *>(E.ptr()), E.size());
	}
	return canceled ? ERR_SKIP : OK;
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
	request->set_value("request", "only_native", p_options.only_native);
	request->set_value("request", "objects_dir", p_options.objects_dir);
	request->set_value("request", "lines", p_options.lines);
	request->set_value("request", "symbols", p_options.symbols);
	request->set_value("request", "built_in_scripts", p_options.built_in_scripts);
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
	const Error err = _run_with_progress(arguments, p_scripts.size(), log);
	print_verbose(log);
	const auto remove_build_dirs = [&]() {
		for (const String &architecture : p_options.architecture.split(",")) {
			_remove_build_dir(ProjectSettings::get_singleton()->globalize_path(get_library_path(p_options, architecture)).get_basename() + "_build");
		}
	};
	if (err == ERR_SKIP) {
		DirAccess::remove_absolute(request_path);
		remove_build_dirs();
		r_error = TTR("The compilation of the scripts was canceled.");
		return ERR_SKIP;
	}

	Ref<ConfigFile> result;
	result.instantiate();
	const bool finished = err == OK && result->load(request_path) == OK && result->has_section("result");
	DirAccess::remove_absolute(request_path);
	if (!finished) {
		remove_build_dirs();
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

String HENativeCompiler::get_built_in_key(const String &p_path) {
	return HEGDScriptData::BUILT_IN_MARK + p_path.md5_text();
}

static void _find_built_in_scripts(const Variant &p_value, HashSet<const Object *> &r_visited, PackedStringArray &r_scripts) {
	switch (p_value.get_type()) {
		case Variant::ARRAY: {
			for (const Variant &value : Array(p_value)) {
				_find_built_in_scripts(value, r_visited, r_scripts);
			}
		} break;
		case Variant::DICTIONARY: {
			for (const KeyValue<Variant, Variant> &E : Dictionary(p_value)) {
				_find_built_in_scripts(E.key, r_visited, r_scripts);
				_find_built_in_scripts(E.value, r_visited, r_scripts);
			}
		} break;
		case Variant::OBJECT: {
			const Resource *resource = Object::cast_to<Resource>(p_value.operator Object *());
			if (!resource || (!r_visited.is_empty() && !resource->is_built_in()) || r_visited.has(resource)) {
				return;
			}
			r_visited.insert(resource);
			if (Object::cast_to<GDScript>(resource)) {
				r_scripts.push_back(resource->get_path());
				return;
			}
			List<PropertyInfo> properties;
			resource->get_property_list(&properties);
			for (const PropertyInfo &E : properties) {
				if (E.type == Variant::OBJECT || E.type == Variant::ARRAY || E.type == Variant::DICTIONARY) {
					_find_built_in_scripts(resource->get(E.name), r_visited, r_scripts);
				}
			}
		} break;
		default:
			break;
	}
}

PackedStringArray HENativeCompiler::find_built_in_scripts(const String &p_path) {
	PackedStringArray scripts;
	const String type = ResourceLoader::get_resource_type(p_path);
	if (type.is_empty() || (FileAccess::exists(p_path + ".import") && type != "PackedScene")) {
		return scripts;
	}
	HashSet<StringName> classes;
	ResourceLoader::get_classes_used(p_path, &classes);
	if (classes.has("GDScript")) {
		HashSet<const Object *> visited;
		_find_built_in_scripts(ResourceLoader::load(p_path, String(), ResourceFormatLoader::CACHE_MODE_IGNORE), visited, scripts);
	}
	return scripts;
}

static bool _is_same_type(const GDScriptDataType &p_left, const GDScriptDataType &p_right) {
	if (p_left.kind != p_right.kind || p_left.builtin_type != p_right.builtin_type || p_left.native_type != p_right.native_type || p_left.container_element_types.size() != p_right.container_element_types.size()) {
		return false;
	}
	const GDScript *left = Object::cast_to<GDScript>(p_left.script_type);
	const GDScript *right = Object::cast_to<GDScript>(p_right.script_type);
	if (left && right) {
		if (left->get_fully_qualified_name() != right->get_fully_qualified_name()) {
			return false;
		}
	} else if (p_left.script_type != p_right.script_type) {
		return false;
	}
	for (int i = 0; i < p_left.container_element_types.size(); i++) {
		if (!_is_same_type(p_left.container_element_types[i], p_right.container_element_types[i])) {
			return false;
		}
	}
	return true;
}

// As text, since NAN is never equal to itself.
static bool _is_same_value(const Variant &p_left, const Variant &p_right) {
	String left;
	String right;
	VariantWriter::write_to_string(p_left, left);
	VariantWriter::write_to_string(p_right, right);
	return left == right;
}

// Returns the name of what is different.
String HENativeCompiler::_find_difference(const GDScript *p_script, const GDScript *p_outline) {
	const auto are_same_members = [](const HashMap<StringName, GDScript::MemberInfo> &p_left, const HashMap<StringName, GDScript::MemberInfo> &p_right, String &r_name) {
		for (const KeyValue<StringName, GDScript::MemberInfo> &E : p_left) {
			const GDScript::MemberInfo *other = p_right.getptr(E.key);
			r_name = E.key;
			if (!other || other->index != E.value.index || other->getter != E.value.getter || other->setter != E.value.setter ||
					!_is_same_type(other->data_type, E.value.data_type) || !_is_same_value(Dictionary(other->property_info), Dictionary(E.value.property_info))) {
				return false;
			}
		}
		return p_left.size() == p_right.size();
	};
	String name;
	if (!are_same_members(p_script->member_indices, p_outline->member_indices, name) || !are_same_members(p_script->static_variables_indices, p_outline->static_variables_indices, name)) {
		return name;
	}
	for (const KeyValue<StringName, GDScriptFunction *> &E : p_script->member_functions) {
		const GDScriptFunction *const *found = p_outline->member_functions.getptr(E.key);
		if (!found) {
			return E.key;
		}
		const GDScriptFunction *left = E.value;
		const GDScriptFunction *right = *found;
		if (left->_argument_count != right->_argument_count || left->_default_arg_count != right->_default_arg_count || left->_vararg_index != right->_vararg_index || left->_static != right->_static ||
				!_is_same_value(left->rpc_config, right->rpc_config) || !_is_same_value(Dictionary(left->method_info), Dictionary(right->method_info)) || !_is_same_type(left->return_type, right->return_type) || !right->lambdas.is_empty()) {
			return E.key;
		}
		for (int i = 0; i < left->_argument_count; i++) {
			if (!_is_same_type(left->argument_types[i], right->argument_types[i])) {
				return E.key;
			}
		}
	}
	if (p_script->member_functions.size() != p_outline->member_functions.size() || (p_script->static_initializer == nullptr) != (p_outline->static_initializer == nullptr) || (p_script->implicit_ready == nullptr) != (p_outline->implicit_ready == nullptr)) {
		return "functions";
	}
	for (const GDScriptFunction *function : { p_outline->implicit_initializer, p_outline->implicit_ready, p_outline->static_initializer }) {
		if (function && !function->lambdas.is_empty()) {
			return "lambda";
		}
	}
	for (const KeyValue<StringName, Variant> &E : p_script->constants) {
		const Variant *other = p_outline->constants.getptr(E.key);
		if (!other || other->get_type() != E.value.get_type()) {
			return E.key;
		}
	}
	for (const KeyValue<StringName, MethodInfo> &E : p_script->_signals) {
		const MethodInfo *other = p_outline->_signals.getptr(E.key);
		if (!other || !_is_same_value(Dictionary(*other), Dictionary(E.value))) {
			return E.key;
		}
	}
	if (p_script->constants.size() != p_outline->constants.size() || p_script->_signals.size() != p_outline->_signals.size() || p_script->subclasses.size() != p_outline->subclasses.size() || p_script->tool != p_outline->tool || p_script->_is_abstract != p_outline->_is_abstract) {
		return "class";
	}
	for (const KeyValue<StringName, Ref<GDScript>> &E : p_script->subclasses) {
		const Ref<GDScript> *other = p_outline->subclasses.getptr(E.key);
		const String difference = other ? _find_difference(E.value.ptr(), other->ptr()) : String(E.key);
		if (!difference.is_empty()) {
			return difference;
		}
	}
	return String();
}

String HENativeCompiler::make_outline(const Ref<GDScript> &p_script, String &r_error) {
	const String path = p_script->get_script_path();
	String text;
	{
		GDScriptParser parser;
		if (parser.parse(p_script->get_source_code(), path, false) != OK || GDScriptAnalyzer(&parser).analyze() != OK) {
			r_error = "Can't be parsed again.";
			return String();
		}
		text = HEScriptOutline::make(p_script->get_source_code(), parser.get_tree());
	}

	Ref<GDScript> outline;
	outline.instantiate();
	outline->set_path_cache(path);
	outline->set_source_code(text);
	GDScriptParser parser;
	Error err = parser.parse(text, path, false);
	GDScriptAnalyzer analyzer(&parser);
	if (err == OK) {
		err = analyzer.analyze();
	}
	if (err != OK) {
		const List<GDScriptParser::ParserError> &errors = parser.get_errors();
		r_error = errors.is_empty() ? String("The outline is not valid.") : errors.front()->get().message;
		return String();
	}
	GDScriptCompiler script_compiler;
	if (script_compiler.compile(&parser, outline.ptr(), false) != OK) {
		r_error = script_compiler.get_error();
		return String();
	}
	const String difference = _find_difference(p_script.ptr(), outline.ptr());
	if (!difference.is_empty()) {
		r_error = vformat("\"%s\" can't be separated from its code.", difference);
		return String();
	}
	return text;
}

Error HENativeCompiler::_write_only_native(const LocalVector<Ref<GDScript>> &p_scripts, const String &p_output, String &r_error) const {
	Vector<uint8_t> tables;
	HashMap<String, uint32_t> hash_positions;
	Error err = write_data(p_scripts, false, tables, r_error, &hash_positions);
	if (err != OK) {
		return err;
	}

	// Only once the tables are saved, since it makes other scripts for the same paths.
	Dictionary outlines;
	HEGDScriptNative::set_collector([](const GDScriptFunction *, const HEGDScriptNative::Code &) {}, release);
	for (const Ref<GDScript> &script : p_scripts) {
		const String path = script->get_script_path();
		const String outline = make_outline(script, r_error);
		if (outline.is_empty()) {
			err = ERR_UNAVAILABLE;
			r_error = path + ": " + r_error;
			break;
		}
		if (path.contains("::")) {
			outlines[path] = outline + "\n" + get_built_in_key(path) + "\n";
			continue;
		}
		const Vector<uint8_t> tokens = GDScriptTokenizerBuffer::parse_code_string(outline, GDScriptTokenizerBuffer::COMPRESS_ZSTD);
		const uint32_t *hash_position = hash_positions.getptr(path);
		if (hash_position) {
			encode_uint32(HEGDScriptData::get_tokens_hash(tokens), tables.ptrw() + *hash_position);
		}
		outlines[path] = tokens;
	}
	HEGDScriptNative::set_collector(nullptr, false);
	if (err != OK) {
		return err;
	}

	Ref<FileAccess> file = FileAccess::open(get_data_path(p_output), FileAccess::WRITE, &err);
	if (file.is_valid()) {
		file->store_buffer(tables);
		file = FileAccess::open(get_outlines_path(p_output), FileAccess::WRITE, &err);
		if (file.is_valid()) {
			file->store_var(outlines);
		}
	}
	if (err != OK) {
		r_error = "Can't write the native scripts data.";
	}
	return err;
}

static String _get_script_error(const String &p_path, const Ref<GDScript> &p_script) {
	const String source = p_script.is_valid() && p_script->has_source_code() ? p_script->get_source_code() : FileAccess::get_file_as_string(p_path);
	GDScriptParser parser;
	if (parser.parse(source, p_path, false) == OK) {
		GDScriptAnalyzer(&parser).analyze();
	}
	const List<GDScriptParser::ParserError> &errors = parser.get_errors();
	return errors.is_empty() ? vformat("%s: Can't be compiled.", p_path) : vformat("%s:%d: %s", p_path, errors.front()->get().start_line, errors.front()->get().message);
}

int HENativeCompiler::run_request(const String &p_path) {
	Ref<ConfigFile> request;
	request.instantiate();
	ERR_FAIL_COND_V_MSG(request->load(p_path) != OK, EXIT_FAILURE, "Can't read the native compilation request.");

#ifdef DEBUG_ENABLED
	// Warnings can be errors in the editor, but never in exported games.
	ProjectSettings::get_singleton()->set_setting("debug/gdscript/warnings/enable", false);
	GDScriptParser::update_project_settings();
#endif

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

	const bool only_native = request->get_value("request", "only_native", false);
	const PackedStringArray built_in_scripts = request->get_value("request", "built_in_scripts", PackedStringArray());
	for (const String &script : built_in_scripts) {
		sources.insert(script);
	}

	HENativeCompiler compiler;
	compiler.print_progress = true;
	int failed = 0;
	LocalVector<Ref<Resource>> containers;
	LocalVector<Ref<GDScript>> loaded;
	PackedStringArray script_errors;
	if (!sources.is_empty()) {
		compiler.symbols = request->get_value("request", "symbols", false);
		compiler.begin(sources, request->get_value("request", "release", true), only_native, request->get_value("request", "lines", false));
		for (const String &script : scripts) {
			Ref<GDScript> resource = ResourceLoader::load(script);
			if (resource.is_null() || !resource->is_script_valid()) {
				failed++;
				script_errors.push_back(_get_script_error(script, resource));
			}
			loaded.push_back(resource);
		}
		for (const String &script : built_in_scripts) {
			containers.push_back(ResourceLoader::load(script.get_slice("::", 0)));
			Ref<GDScript> resource = ResourceCache::get_ref(script);
			if (resource.is_null() || !resource->is_script_valid()) {
				failed++;
				script_errors.push_back(_get_script_error(script, resource));
			} else {
				resource->set_source_code(resource->get_source_code() + "\n" + get_built_in_key(script) + "\n");
			}
			loaded.push_back(resource);
		}
		compiler.end();
	}

	Options options;
	options.platform = request->get_value("request", "platform", String());
	options.architecture = request->get_value("request", "architecture", String());
	options.output = request->get_value("request", "output", String());

	String error;
	Error err = OK;
	if (only_native && !script_errors.is_empty()) {
		err = ERR_COMPILATION_FAILED;
		error = String("\n").join(script_errors);
	}
	if (err == OK && only_native) {
		err = compiler._write_only_native(loaded, options.output, error);
	}
	if (compiler.has_functions()) {
		for (const String &architecture : options.architecture.split(",")) {
			if (err != OK) {
				break;
			}
			Options target;
			target.compiler = request->get_value("request", "compiler", String());
			target.platform = options.platform;
			target.architecture = architecture;
			target.symbols = compiler.symbols;
			// All the architectures together, although each library has its own folder.
			target.symbols_dir = get_symbols_path(options, compiler._get_id());
			target.only_native = only_native;
			target.objects_dir = request->get_value("request", "objects_dir", String());
			target.output = get_library_path(options, architecture);
			err = compiler.build(target, error);
		}
	}

	Ref<ConfigFile> result;
	result.instantiate();
	result->set_value("result", "error", err == OK ? String() : error);
	result->set_value("result", "id", compiler._get_id());
	result->set_value("result", "failed_scripts", failed);
	result->set_value("result", "functions", compiler.statistics.functions);
	result->set_value("result", "instructions", compiler.statistics.instructions);
	result->set_value("result", "failed_functions", compiler.statistics.failed_functions);
	result->set_value("result", "unoptimized_functions", compiler.statistics.unoptimized_functions);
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
