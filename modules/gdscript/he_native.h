/**************************************************************************/
/*  he_native.h                                                           */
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

#pragma once

#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "core/variant/variant.h"

class GDScriptFunction;

// Native code for GDScript functions.
//
// A native function runs the instructions of the byte-code it was generated from, on the same stack
// and with the same tables, starting at the instruction it is asked to. When it reaches one it doesn't
// support, it returns its position and the VM goes on from there. `OPCODE_HE_NATIVE` replaces the
// instructions where the VM can enter native code, so functions without it don't pay anything.
//
// Functions are matched by a hash of their byte-code: code which is not exactly the same stays in the VM.
class HEGDScriptNative {
public:
	static constexpr uint32_t ABI_VERSION = 1;
	static constexpr const char *LIBRARY_SYMBOL = "he_gdscript_native";
	static constexpr const char *MANIFEST_PATH = "res://.godot/he_native.cfg";

	static constexpr const char *ENV_TEST_LIBRARY = "GODOT_HE_NATIVE_TEST_LIBRARY"; // Only in builds with tests.

	// The structs below are also declared in the generated code, see `HENativeCompiler`.
	struct Context {
		uint8_t *memory[3];
		const int *code;
		const void *operators;
		const void *setters;
		const void *getters;
		const void *indexed_setters;
		const void *indexed_getters;
		const void *builtin_methods;
		const void *constructors;
		const void *utilities;
		int *line;
	};

	typedef int32_t (*Function)(const Context *p_context, int32_t p_ip);

	struct Host {
		uint32_t abi_version;
		uint32_t variant_size;
		uint32_t variant_data_offset;
		uint32_t real_size;
		uint8_t (*truth)(const void *p_variant);
		void (*assign)(void *r_target, const void *p_source);
		void (*clear)(void *r_target);
		void (*adjust_type)(void *r_target, int32_t p_type);
	};

	struct LibraryFunction {
		uint64_t hash[2];
		Function function;
		const int32_t *entries;
		int32_t entry_count;
	};

	struct Library {
		uint32_t abi_version;
		uint32_t function_count;
		const LibraryFunction *functions;
	};

	typedef const Library *(*LibraryEntry)(const Host *p_host);

	// Types of the operands of `OPCODE_OPERATOR_VALIDATED`, which only keeps a function pointer.
	struct Operator {
		int ip = 0;
		uint8_t op = 0;
		uint8_t left = 0;
		uint8_t right = 0;
	};

	enum Support {
		SUPPORT_NONE, // Always runs in the VM.
		SUPPORT_PARTIAL, // Can fall back to the VM, before having any effect.
		SUPPORT_FULL,
	};

	struct Instruction {
		int ip = 0;
		int size = 0;
		int opcode = 0;
		Support support = SUPPORT_NONE;
		int jump = -1;
		int op = -1; // Index of the operator.
	};

	struct Code {
		LocalVector<Instruction> instructions;
		LocalVector<Operator> operators;
		uint64_t hash[2] = {};
	};

	struct Key {
		uint64_t hash[2] = {};
		bool operator==(const Key &p_other) const { return hash[0] == p_other.hash[0] && hash[1] == p_other.hash[1]; }
		uint32_t hash32() const { return uint32_t(hash[0]); }
	};
	struct KeyHasher {
		static uint32_t hash(const Key &p_key) { return p_key.hash32(); }
	};

	typedef void (*Collector)(const GDScriptFunction *p_function, const Code &p_code);

private:
	static inline Collector collector = nullptr;
	static inline bool release_codegen = false;
	static inline bool manifest_checked = false;
	static inline HashMap<Key, const LibraryFunction *, KeyHasher> functions;
	static inline uint32_t bound_count = 0;

	static Host _get_host();
	static void _check_manifest();

public:
	static bool decode(const GDScriptFunction *p_function, const LocalVector<Operator> &p_operators, Code &r_code);

	// Called for every function when its byte-code is ready.
	static void function_compiled(GDScriptFunction *p_function, const LocalVector<Operator> &p_operators);

	static Error load_library(const String &p_path);
	static void finish();
	static uint32_t get_bound_count() { return bound_count; }

	// While there is a collector scripts are only compiled, never run.
	static void set_collector(Collector p_collector, bool p_release_codegen);
	static bool is_collecting() { return collector != nullptr; }
	static bool is_release_codegen() { return release_codegen; }

	static void fill_context(Context &r_context, const GDScriptFunction *p_function, Variant **p_addresses, int *p_line);
};
