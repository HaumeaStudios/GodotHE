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

class GDScript;
class GDScriptFunction;
class GDScriptInstance;

// Native code for GDScript functions.
//
// A native function does what the byte-code it was generated from does, on a stack with the same layout
// and with the same tables. The simple instructions are written in the generated code and the rest are
// calls to the operations of the engine (`he_native_ops.cpp`), so a whole call never needs the VM.
//
// When an instruction can't be done, which means an error in the script, the function stops with the operands
// as they were. In debug builds the VM takes the same stack from there and does the instruction again to
// report the error, so the code of the user that failed inside of it (like `_set()`) runs twice. In release
// builds the function ends.
//
// Functions are matched by a hash of their byte-code: code which is not exactly the same stays in the VM.
class HEGDScriptNative {
public:
	static constexpr uint32_t ABI_VERSION = 4;
	static constexpr const char *LIBRARY_SYMBOL = "he_gdscript_native";
	static constexpr const char *MANIFEST_PATH = "res://.godot/he_native.cfg";
	static constexpr const char *DATA_PATH = "res://.godot/he_native.bin";

	static constexpr const char *ENV_LIBRARY = "GODOT_HE_NATIVE_LIBRARY"; // Set by the editor for the game it runs.
	static constexpr const char *ENV_TEST_LIBRARY = "GODOT_HE_NATIVE_TEST_LIBRARY"; // Only in builds with tests.
	static constexpr const char *ENV_TEST_DATA = "GODOT_HE_NATIVE_TEST_DATA";

	// What native functions and operations return.
	enum Result {
		RESULT_NEXT = 0, // Only operations.
		RESULT_JUMP = 1, // Only operations.
		RESULT_FINISHED = -1,
		RESULT_ERROR = -2, // Already done, so the VM can't repeat it. The error is in the context.
		RESULT_VM = -3, // The VM has to go on from `Context::ip`.
	};

	// The structs below are also declared in the generated code, see `HENativeCompiler`.
	struct Pools {
		const int *code;
		const void *operators;
		const void *setters;
		const void *getters;
		const void *indexed_setters;
		const void *indexed_getters;
		const void *builtin_methods;
		const void *constructors;
		const void *utilities;
	};

	struct Context {
		uint8_t *memory[3];
		const Pools *pools;
		void *result;
		int32_t ip;
		int32_t line;
		int32_t default_argument;

		// Only for the engine.
		GDScriptFunction *function;
		GDScriptInstance *instance;
		GDScript *script;
		void *state; // `GDScriptFunction::CallState`.
		bool awaited;
#ifdef DEBUG_ENABLED
		const char *error;
		uint64_t call_time;
#endif
	};

	typedef int32_t (*Function)(Context *p_context, int32_t p_ip);
	typedef int32_t (*Operation)(Context *p_context, int32_t p_ip, uint8_t **p_operands);

	struct Host {
		uint32_t abi_version;
		uint32_t variant_size;
		uint32_t variant_data_offset;
		uint32_t real_size;
		uint32_t operation_count;
		uint8_t (*truth)(const void *p_variant);
		void (*assign)(void *r_target, const void *p_source);
		void (*clear)(void *r_target);
		void (*adjust_type)(void *r_target, int32_t p_type);
		const Operation *operations; // By opcode.
	};

	struct LibraryFunction {
		uint64_t hash[2];
		Function function;
	};

	struct Library {
		uint32_t abi_version;
		uint32_t function_count;
		const LibraryFunction *functions;
		uint64_t id[2]; // Tells apart the libraries of different exports.
	};

	typedef const Library *(*LibraryEntry)(const Host *p_host);

	// What `GDScriptFunction` keeps when it has native code.
	struct Bound {
		static constexpr int8_t ARGUMENT_ANY = -1;
		static constexpr int8_t ARGUMENT_CHECK = -2;

		Function function = nullptr;
		Pools pools = {};
		LocalVector<int8_t> arguments; // A built-in type or one of the constants above.
		LocalVector<Variant> stack; // As it is when the function starts, empty if it can't be copied as it is.
	};

	// A call that goes on in the VM.
	struct Frame {
		Variant *stack = nullptr;
		int ip = 0;
		int line = 0;
		int default_argument = 0;
	};

	// Types of the operands of `OPCODE_OPERATOR_VALIDATED`, which only keeps a function pointer.
	struct Operator {
		int ip = 0;
		uint8_t op = 0;
		uint8_t left = 0;
		uint8_t right = 0;
	};

	// Release byte-code doesn't have them.
	struct Line {
		int ip = 0;
		int line = 0;
	};

	enum Operand {
		OPERAND_LITERAL,
		OPERAND_ADDRESS,
		OPERAND_JUMP,
		OPERAND_CACHE, // Written by the VM.
		OPERAND_NAME,
		// The indices of the next ones depend on addresses of functions or on the order of the globals.
		OPERAND_OPERATOR,
		OPERAND_SETTER,
		OPERAND_GETTER,
		OPERAND_KEYED_SETTER,
		OPERAND_KEYED_GETTER,
		OPERAND_INDEXED_SETTER,
		OPERAND_INDEXED_GETTER,
		OPERAND_BUILTIN_METHOD,
		OPERAND_CONSTRUCTOR,
		OPERAND_UTILITY,
		OPERAND_GDSCRIPT_UTILITY,
		OPERAND_METHOD,
		OPERAND_GLOBAL,
	};

	// A number inside of a vector or a color, which generated code can use directly.
	struct Component {
		enum Kind {
			KIND_NONE,
			KIND_REAL,
			KIND_FLOAT,
			KIND_INT32,
		};
		uint8_t kind = KIND_NONE;
		uint8_t index = 0;
	};

	struct Instruction {
		int ip = 0;
		int size = 0;
		int opcode = 0;
		int jump = -1;
		int op = -1; // Index of the operator.
	};

	struct Code {
		LocalVector<Instruction> instructions;
		LocalVector<uint8_t> operands; // An `Operand` for every position of the byte-code.
		LocalVector<Operator> operators;
		LocalVector<Line> lines;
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

	static inline thread_local int call_depth = 0; // Shared with the VM.

private:
	static inline Collector collector = nullptr;
	static inline bool release_codegen = false;
	static inline bool manifest_checked = false;
	static inline HashMap<Key, const LibraryFunction *, KeyHasher> functions;
	static inline uint32_t bound_count = 0;
	static inline bool track_lines = false;

	static Host _get_host();
	static const Operation *_get_operations(uint32_t &r_count);
	static void _check_manifest();
	static bool _bind(GDScriptFunction *p_function, const Key &p_key);
	static void _restore_failed(const String &p_message);

	friend struct HEGDScriptNativeOperations;

public:
	// For the operands of the validated instructions to set and get.
	static Component get_component(const GDScriptFunction *p_function, int p_operand, int p_index);
	static bool decode(const GDScriptFunction *p_function, const LocalVector<Operator> &p_operators, Code &r_code);

	// Called for every function when its byte-code is ready.
	static void function_compiled(GDScriptFunction *p_function, const LocalVector<Operator> &p_operators, const LocalVector<Line> &p_lines);

#ifndef TOOLS_ENABLED
	static void load_exported_library();
#endif
	static Error load_library(const String &p_path, const String &p_id = String());
	static String get_id_text(const uint64_t p_id[2]) { return String::num_uint64(p_id[0], 16).lpad(16, "0") + String::num_uint64(p_id[1], 16).lpad(16, "0"); }
	static void finish();
	static uint32_t get_bound_count() { return bound_count; }

	// While there is a collector scripts are only compiled, never run.
	static void set_collector(Collector p_collector, bool p_release_codegen, bool p_track_lines = false);
	static bool is_collecting() { return collector != nullptr; }
	static bool is_release_codegen() { return release_codegen; }

	// Whether release code has to know its line, because of the collector or the options of the export.
	static bool is_tracking_lines();

	// The VM is used while there are breakpoints or the debugger goes line by line.
	static bool is_usable();
};
