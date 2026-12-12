/**************************************************************************/
/*  he_native.cpp                                                         */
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

#include "he_native.h"

#include "gdscript.h"
#include "gdscript_function.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/crypto/crypto_core.h"
#include "core/debugger/engine_debugger.h"
#include "core/io/config_file.h"
#include "core/io/file_access.h"
#include "core/os/mutex.h"
#include "core/os/os.h"
#include "core/variant/variant_internal.h"

static Mutex native_mutex;

static uint8_t _host_truth(const void *p_variant) {
	return static_cast<const Variant *>(p_variant)->booleanize();
}

static void _host_assign(void *r_target, const void *p_source) {
	*static_cast<Variant *>(r_target) = *static_cast<const Variant *>(p_source);
}

static void _host_clear(void *r_target) {
	*static_cast<Variant *>(r_target) = Variant();
}

static void _host_adjust_type(void *r_target, int32_t p_type) {
	Variant *target = static_cast<Variant *>(r_target);
	switch (p_type) {
#define ADJUST(m_type, m_class) \
	case Variant::m_type: \
		VariantTypeAdjust<m_class>::adjust(target); \
		break
		ADJUST(BOOL, bool);
		ADJUST(INT, int64_t);
		ADJUST(FLOAT, double);
		ADJUST(STRING, String);
		ADJUST(VECTOR2, Vector2);
		ADJUST(VECTOR2I, Vector2i);
		ADJUST(RECT2, Rect2);
		ADJUST(RECT2I, Rect2i);
		ADJUST(VECTOR3, Vector3);
		ADJUST(VECTOR3I, Vector3i);
		ADJUST(TRANSFORM2D, Transform2D);
		ADJUST(VECTOR4, Vector4);
		ADJUST(VECTOR4I, Vector4i);
		ADJUST(PLANE, Plane);
		ADJUST(QUATERNION, Quaternion);
		ADJUST(AABB, ::AABB);
		ADJUST(BASIS, Basis);
		ADJUST(TRANSFORM3D, Transform3D);
		ADJUST(PROJECTION, Projection);
		ADJUST(COLOR, Color);
		ADJUST(STRING_NAME, StringName);
		ADJUST(NODE_PATH, NodePath);
		ADJUST(RID, ::RID);
		ADJUST(OBJECT, Object *);
		ADJUST(CALLABLE, Callable);
		ADJUST(SIGNAL, Signal);
		ADJUST(DICTIONARY, Dictionary);
		ADJUST(ARRAY, Array);
		ADJUST(PACKED_BYTE_ARRAY, PackedByteArray);
		ADJUST(PACKED_INT32_ARRAY, PackedInt32Array);
		ADJUST(PACKED_INT64_ARRAY, PackedInt64Array);
		ADJUST(PACKED_FLOAT32_ARRAY, PackedFloat32Array);
		ADJUST(PACKED_FLOAT64_ARRAY, PackedFloat64Array);
		ADJUST(PACKED_STRING_ARRAY, PackedStringArray);
		ADJUST(PACKED_VECTOR2_ARRAY, PackedVector2Array);
		ADJUST(PACKED_VECTOR3_ARRAY, PackedVector3Array);
		ADJUST(PACKED_COLOR_ARRAY, PackedColorArray);
		ADJUST(PACKED_VECTOR4_ARRAY, PackedVector4Array);
#undef ADJUST
		default:
			break;
	}
}

HEGDScriptNative::Host HEGDScriptNative::_get_host() {
	Variant probe;
	Host host;
	host.abi_version = ABI_VERSION;
	host.variant_size = sizeof(Variant);
	host.variant_data_offset = uint32_t(reinterpret_cast<const uint8_t *>(VariantInternal::get_int(&probe)) - reinterpret_cast<const uint8_t *>(&probe));
	host.real_size = sizeof(real_t);
	host.truth = _host_truth;
	host.assign = _host_assign;
	host.clear = _host_clear;
	host.adjust_type = _host_adjust_type;
	return host;
}

bool HEGDScriptNative::decode(const GDScriptFunction *p_function, const LocalVector<Operator> &p_operators, Code &r_code) {
	using F = GDScriptFunction;
	constexpr int POINTER_SIZE = sizeof(void *) / sizeof(int);

	const int *code = p_function->_code_ptr;
	const int size = p_function->_code_size;
	r_code.operators = p_operators;

	LocalVector<uint32_t> canonical;
	canonical.push_back(sizeof(Variant));
	canonical.push_back(size);

	const auto add_address = [&](int p_address) {
		canonical.push_back(p_address);
		if ((p_address & F::ADDR_TYPE_MASK) >> F::ADDR_BITS != F::ADDR_TYPE_CONSTANT) {
			return;
		}
		// Generated code depends on the value of simple constants.
		const Variant &constant = p_function->_constants_ptr[p_address & F::ADDR_MASK];
		uint64_t bits = 0;
		switch (constant.get_type()) {
			case Variant::BOOL:
				bits = *VariantInternal::get_bool(&constant) ? 1 : 0;
				break;
			case Variant::INT:
				bits = *VariantInternal::get_int(&constant);
				break;
			case Variant::FLOAT:
				memcpy(&bits, VariantInternal::get_float(&constant), sizeof(bits));
				break;
			default:
				break;
		}
		canonical.push_back(constant.get_type());
		canonical.push_back(uint32_t(bits));
		canonical.push_back(uint32_t(bits >> 32));
	};

	uint32_t next_operator = 0;
	int ip = 0;
	while (ip < size) {
		Instruction instruction;
		instruction.ip = ip;
		instruction.opcode = code[ip];
		const int opcode = code[ip];
		const int left = size - ip;
		const int arg_count = left > 1 ? code[ip + 1] : 0;
		int addresses = 0; // Operands right after the opcode which are addresses.
		int address_offset = 1;

		canonical.push_back(opcode);

		switch (opcode) {
			case F::OPCODE_OPERATOR:
				instruction.size = 7 + POINTER_SIZE;
				instruction.support = SUPPORT_PARTIAL;
				addresses = 3;
				break;
			case F::OPCODE_OPERATOR_VALIDATED:
				instruction.size = 5;
				instruction.support = SUPPORT_FULL;
				addresses = 3;
				while (next_operator < p_operators.size() && p_operators[next_operator].ip < ip) {
					next_operator++;
				}
				if (next_operator < p_operators.size() && p_operators[next_operator].ip == ip) {
					instruction.op = next_operator;
				}
				break;
			case F::OPCODE_TYPE_TEST_ARRAY:
				instruction.size = 6;
				break;
			case F::OPCODE_TYPE_TEST_DICTIONARY:
				instruction.size = 9;
				break;
			case F::OPCODE_TYPE_TEST_BUILTIN:
			case F::OPCODE_TYPE_TEST_NATIVE:
			case F::OPCODE_TYPE_TEST_SCRIPT:
			case F::OPCODE_SET_KEYED:
			case F::OPCODE_GET_KEYED:
			case F::OPCODE_SET_NAMED:
			case F::OPCODE_GET_NAMED:
			case F::OPCODE_SET_STATIC_VARIABLE:
			case F::OPCODE_GET_STATIC_VARIABLE:
			case F::OPCODE_ASSIGN_TYPED_NATIVE:
			case F::OPCODE_ASSIGN_TYPED_SCRIPT:
			case F::OPCODE_CAST_TO_BUILTIN:
			case F::OPCODE_CAST_TO_NATIVE:
			case F::OPCODE_CAST_TO_SCRIPT:
				instruction.size = 4;
				break;
			case F::OPCODE_SET_KEYED_VALIDATED:
			case F::OPCODE_GET_KEYED_VALIDATED:
				instruction.size = 5;
				break;
			case F::OPCODE_SET_INDEXED_VALIDATED:
			case F::OPCODE_GET_INDEXED_VALIDATED:
				instruction.size = 5;
				instruction.support = SUPPORT_PARTIAL;
				addresses = 3;
				break;
			case F::OPCODE_SET_NAMED_VALIDATED:
			case F::OPCODE_GET_NAMED_VALIDATED:
				instruction.size = 4;
				instruction.support = SUPPORT_FULL;
				addresses = 2;
				break;
			case F::OPCODE_SET_MEMBER:
			case F::OPCODE_GET_MEMBER:
			case F::OPCODE_STORE_GLOBAL:
			case F::OPCODE_STORE_NAMED_GLOBAL:
			case F::OPCODE_ASSERT:
				instruction.size = 3;
				break;
			case F::OPCODE_ASSIGN:
				instruction.size = 3;
				instruction.support = SUPPORT_FULL;
				addresses = 2;
				break;
			case F::OPCODE_ASSIGN_NULL:
			case F::OPCODE_ASSIGN_TRUE:
			case F::OPCODE_ASSIGN_FALSE:
				instruction.size = 2;
				instruction.support = SUPPORT_FULL;
				addresses = 1;
				break;
			case F::OPCODE_ASSIGN_TYPED_BUILTIN:
				instruction.size = 4;
				instruction.support = SUPPORT_PARTIAL;
				addresses = 2;
				break;
			case F::OPCODE_ASSIGN_TYPED_ARRAY:
				instruction.size = 6;
				break;
			case F::OPCODE_ASSIGN_TYPED_DICTIONARY:
				instruction.size = 9;
				break;
			case F::OPCODE_CONSTRUCT_VALIDATED:
			case F::OPCODE_CALL_BUILTIN_TYPE_VALIDATED:
			case F::OPCODE_CALL_UTILITY_VALIDATED:
				instruction.size = 4 + arg_count;
				instruction.support = SUPPORT_FULL;
				addresses = arg_count;
				address_offset = 2;
				break;
			case F::OPCODE_CONSTRUCT:
			case F::OPCODE_CALL:
			case F::OPCODE_CALL_RETURN:
			case F::OPCODE_CALL_ASYNC:
			case F::OPCODE_CALL_UTILITY:
			case F::OPCODE_CALL_GDSCRIPT_UTILITY:
			case F::OPCODE_CALL_SELF_BASE:
			case F::OPCODE_CALL_METHOD_BIND:
			case F::OPCODE_CALL_METHOD_BIND_RET:
			case F::OPCODE_CALL_NATIVE_STATIC:
			case F::OPCODE_CALL_NATIVE_STATIC_VALIDATED_RETURN:
			case F::OPCODE_CALL_NATIVE_STATIC_VALIDATED_NO_RETURN:
			case F::OPCODE_CALL_METHOD_BIND_VALIDATED_RETURN:
			case F::OPCODE_CALL_METHOD_BIND_VALIDATED_NO_RETURN:
			case F::OPCODE_CREATE_LAMBDA:
			case F::OPCODE_CREATE_SELF_LAMBDA:
				instruction.size = 4 + arg_count;
				break;
			case F::OPCODE_CONSTRUCT_ARRAY:
			case F::OPCODE_CONSTRUCT_DICTIONARY:
				instruction.size = 3 + arg_count;
				break;
			case F::OPCODE_CONSTRUCT_TYPED_ARRAY:
				instruction.size = 5 + arg_count;
				break;
			case F::OPCODE_CONSTRUCT_TYPED_DICTIONARY:
				instruction.size = 7 + arg_count;
				break;
			case F::OPCODE_CALL_BUILTIN_STATIC:
				instruction.size = 5 + arg_count;
				break;
			case F::OPCODE_AWAIT:
			case F::OPCODE_AWAIT_RESUME:
			case F::OPCODE_RETURN:
				instruction.size = 2;
				break;
			case F::OPCODE_JUMP:
				instruction.size = 2;
				instruction.support = SUPPORT_FULL;
				instruction.jump = left > 1 ? code[ip + 1] : -1;
				break;
			case F::OPCODE_JUMP_IF:
			case F::OPCODE_JUMP_IF_NOT:
				instruction.support = SUPPORT_FULL;
				addresses = 1;
				[[fallthrough]];
			case F::OPCODE_JUMP_IF_SHARED:
				instruction.size = 3;
				instruction.jump = left > 2 ? code[ip + 2] : -1;
				break;
			case F::OPCODE_JUMP_TO_DEF_ARGUMENT:
			case F::OPCODE_BREAKPOINT:
			case F::OPCODE_END:
				instruction.size = 1;
				break;
			case F::OPCODE_RETURN_TYPED_BUILTIN:
			case F::OPCODE_RETURN_TYPED_NATIVE:
			case F::OPCODE_RETURN_TYPED_SCRIPT:
				instruction.size = 3;
				break;
			case F::OPCODE_RETURN_TYPED_ARRAY:
				instruction.size = 5;
				break;
			case F::OPCODE_RETURN_TYPED_DICTIONARY:
				instruction.size = 8;
				break;
			case F::OPCODE_ITERATE_BEGIN_RANGE:
				instruction.size = 7;
				instruction.support = SUPPORT_FULL;
				instruction.jump = left > 6 ? code[ip + 6] : -1;
				addresses = 5;
				break;
			case F::OPCODE_ITERATE_RANGE:
				instruction.size = 6;
				instruction.support = SUPPORT_FULL;
				instruction.jump = left > 5 ? code[ip + 5] : -1;
				addresses = 4;
				break;
			case F::OPCODE_ITERATE_BEGIN_INT:
			case F::OPCODE_ITERATE_INT:
				instruction.support = SUPPORT_FULL;
				addresses = 3;
				instruction.size = 5;
				instruction.jump = left > 4 ? code[ip + 4] : -1;
				break;
			case F::OPCODE_LINE:
				instruction.size = 2;
				instruction.support = SUPPORT_FULL;
				break;
			default:
				if (opcode >= F::OPCODE_ITERATE_BEGIN && opcode <= F::OPCODE_ITERATE_OBJECT) {
					instruction.size = 5;
					instruction.jump = left > 4 ? code[ip + 4] : -1;
				} else if (opcode >= F::OPCODE_TYPE_ADJUST_BOOL && opcode <= F::OPCODE_TYPE_ADJUST_PACKED_VECTOR4_ARRAY) {
					instruction.size = 2;
					instruction.support = SUPPORT_FULL;
					addresses = 1;
				} else {
					return false;
				}
				break;
		}

		if (instruction.size <= 0 || instruction.size > left || instruction.jump > size || addresses < 0) {
			return false;
		}

		canonical.push_back(instruction.size);
		canonical.push_back(instruction.jump);
		for (int i = 0; i < addresses; i++) {
			add_address(code[ip + address_offset + i]);
		}
		if (opcode == F::OPCODE_OPERATOR) {
			canonical.push_back(code[ip + 4]);
		} else if (opcode == F::OPCODE_ASSIGN_TYPED_BUILTIN) {
			canonical.push_back(code[ip + 3]);
		} else if (instruction.op >= 0) {
			const Operator &op = p_operators[instruction.op];
			canonical.push_back(op.op | (op.left << 8) | (op.right << 16));
		}

		r_code.instructions.push_back(instruction);
		ip += instruction.size;
	}

	for (int i = 0; i < p_function->default_arguments.size(); i++) {
		canonical.push_back(p_function->default_arguments[i]);
	}

	uint8_t digest[32];
	if (CryptoCore::sha256(reinterpret_cast<const uint8_t *>(canonical.ptr()), canonical.size() * sizeof(uint32_t), digest) != OK) {
		return false;
	}
	memcpy(r_code.hash, digest, sizeof(r_code.hash));
	return true;
}

void HEGDScriptNative::fill_context(Context &r_context, const GDScriptFunction *p_function, Variant **p_addresses, int *p_line) {
	for (int i = 0; i < GDScriptFunction::ADDR_TYPE_MAX; i++) {
		r_context.memory[i] = reinterpret_cast<uint8_t *>(p_addresses[i]);
	}
	r_context.code = p_function->_code_ptr;
	r_context.operators = p_function->_operator_funcs_ptr;
	r_context.setters = p_function->_setters_ptr;
	r_context.getters = p_function->_getters_ptr;
	r_context.indexed_setters = p_function->_indexed_setters_ptr;
	r_context.indexed_getters = p_function->_indexed_getters_ptr;
	r_context.builtin_methods = p_function->_builtin_methods_ptr;
	r_context.constructors = p_function->_constructors_ptr;
	r_context.utilities = p_function->_utilities_ptr;
	r_context.line = p_line;
}

void HEGDScriptNative::function_compiled(GDScriptFunction *p_function, const LocalVector<Operator> &p_operators) {
	if (collector) {
		Code code;
		if (decode(p_function, p_operators, code)) {
			collector(p_function, code);
		} else {
			ERR_PRINT(vformat("Can't decode the byte-code of \"%s\" in \"%s\".", p_function->get_name(), p_function->get_source()));
		}
		return;
	}

	MutexLock lock(native_mutex);
	_check_manifest();
	if (functions.is_empty() || EngineDebugger::is_active()) {
		return;
	}
	Code code;
	if (!decode(p_function, p_operators, code)) {
		return;
	}
	Key key;
	memcpy(key.hash, code.hash, sizeof(key.hash));
	const LibraryFunction *const *found = functions.getptr(key);
	if (!found) {
		return;
	}
	const LibraryFunction *native = *found;
	for (int i = 0; i < native->entry_count; i++) {
		ERR_FAIL_INDEX(native->entries[i], p_function->_code_size);
	}
	for (int i = 0; i < native->entry_count; i++) {
		p_function->_code_ptr[native->entries[i]] = GDScriptFunction::OPCODE_HE_NATIVE;
	}
	p_function->_he_native = native->function;
	bound_count++;
}

Error HEGDScriptNative::load_library(const String &p_path) {
	void *handle = nullptr;
	Error err = OS::get_singleton()->open_dynamic_library(p_path, handle);
	ERR_FAIL_COND_V_MSG(err != OK, err, "Can't open the native scripts library.");
	void *symbol = nullptr;
	err = OS::get_singleton()->get_dynamic_library_symbol_handle(handle, LIBRARY_SYMBOL, symbol);
	ERR_FAIL_COND_V_MSG(err != OK || !symbol, ERR_INVALID_DATA, "The native scripts library is not valid.");

	const Host host = _get_host();
	const Library *library = reinterpret_cast<LibraryEntry>(symbol)(&host);
	ERR_FAIL_COND_V_MSG(!library || library->abi_version != ABI_VERSION, ERR_INVALID_DATA, "The native scripts library was built for another version of the engine.");

	// The library stays open until the process ends: functions can point to it at any time.
	for (uint32_t i = 0; i < library->function_count; i++) {
		Key key;
		memcpy(key.hash, library->functions[i].hash, sizeof(key.hash));
		functions[key] = &library->functions[i];
	}
	return OK;
}

void HEGDScriptNative::finish() {
	MutexLock lock(native_mutex);
#ifdef TESTS_ENABLED
	if (OS::get_singleton()->has_environment(ENV_TEST_LIBRARY)) {
		print_line(vformat("Native functions used: %d", bound_count));
	}
#endif
	functions.clear();
}

void HEGDScriptNative::_check_manifest() {
	if (manifest_checked) {
		return;
	}
	manifest_checked = true;
#ifdef TESTS_ENABLED
	if (OS::get_singleton()->has_environment(ENV_TEST_LIBRARY)) {
		load_library(OS::get_singleton()->get_environment(ENV_TEST_LIBRARY));
	}
#endif
#ifndef TOOLS_ENABLED
	if (!FileAccess::exists(MANIFEST_PATH)) {
		return;
	}
	Ref<ConfigFile> manifest;
	manifest.instantiate();
	if (manifest->load(MANIFEST_PATH) != OK) {
		return;
	}
	const String file_name = String(manifest->get_value("library", "file", String())).get_file();
	const String expected = manifest->get_value("library", "sha256", String());
	const String base = OS::get_singleton()->get_executable_path().get_base_dir();
	String path = base.path_join(file_name);
	if (!FileAccess::exists(path)) {
		path = base.path_join("../Frameworks").path_join(file_name).simplify_path();
	}
	if (file_name.is_empty() || !FileAccess::exists(path)) {
		WARN_PRINT("The native scripts library is missing, scripts will run in the virtual machine.");
		return;
	}
	ERR_FAIL_COND_MSG(FileAccess::get_sha256(path) != expected, "The native scripts library doesn't belong to this game, scripts will run in the virtual machine.");
	if (load_library(path) == OK) {
		print_verbose(vformat("GDScript: %d native functions available.", functions.size()));
	}
#endif
}

void HEGDScriptNative::set_collector(Collector p_collector, bool p_release_codegen) {
	collector = p_collector;
	release_codegen = p_collector && p_release_codegen;
}
