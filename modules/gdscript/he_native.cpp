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
#include "he_native_data.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/crypto/crypto_core.h"
#include "core/debugger/engine_debugger.h"
#include "core/debugger/script_debugger.h"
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
	host.operations = _get_operations(host.operation_count);
	return host;
}

static LocalVector<Pair<const void *, HEGDScriptNative::Component>> _get_components(bool p_setters) {
	using Component = HEGDScriptNative::Component;
	struct Type {
		Variant::Type type;
		const char *members;
		uint8_t kind;
	};
	const Type types[] = {
		{ Variant::VECTOR2, "xy", Component::KIND_REAL },
		{ Variant::VECTOR3, "xyz", Component::KIND_REAL },
		{ Variant::VECTOR4, "xyzw", Component::KIND_REAL },
		{ Variant::QUATERNION, "xyzw", Component::KIND_REAL },
		// The linker can give the same function to identical types.
		{ Variant::COLOR, "rgba", uint8_t(sizeof(real_t) == sizeof(float) ? Component::KIND_REAL : Component::KIND_FLOAT) },
		{ Variant::VECTOR2I, "xy", Component::KIND_INT32 },
		{ Variant::VECTOR3I, "xyz", Component::KIND_INT32 },
		{ Variant::VECTOR4I, "xyzw", Component::KIND_INT32 },
	};
	LocalVector<Pair<const void *, Component>> result;
	for (const Type &type : types) {
		for (uint8_t i = 0; type.members[i]; i++) {
			const StringName member = String::chr(type.members[i]);
			const void *function = p_setters ? reinterpret_cast<const void *>(Variant::get_member_validated_setter(type.type, member)) : reinterpret_cast<const void *>(Variant::get_member_validated_getter(type.type, member));
			Component component;
			component.kind = type.kind;
			component.index = i;
			result.push_back(Pair<const void *, Component>(function, component));
		}
	}
	return result;
}

HEGDScriptNative::Component HEGDScriptNative::get_component(const GDScriptFunction *p_function, int p_operand, int p_index) {
	// Found by its function, since that is all that the byte-code keeps.
	static const LocalVector<Pair<const void *, Component>> setters = _get_components(true);
	static const LocalVector<Pair<const void *, Component>> getters = _get_components(false);
	const bool is_setter = p_operand == OPERAND_SETTER;
	const void *function = is_setter ? reinterpret_cast<const void *>(p_function->_setters_ptr[p_index]) : reinterpret_cast<const void *>(p_function->_getters_ptr[p_index]);
	for (const Pair<const void *, Component> &E : is_setter ? setters : getters) {
		if (E.first == function) {
			return E.second;
		}
	}
	return Component();
}

bool HEGDScriptNative::decode(const GDScriptFunction *p_function, const LocalVector<Operator> &p_operators, Code &r_code) {
	using F = GDScriptFunction;

	const int *code = p_function->_code_ptr;
	const int size = p_function->_code_size;
	r_code.operators = p_operators;
	r_code.operands.resize(size);
	for (uint8_t &operand : r_code.operands) {
		operand = OPERAND_LITERAL;
	}

	uint32_t next_operator = 0;
	int ip = 0;
	while (ip < size) {
		Instruction instruction;
		instruction.ip = ip;
		instruction.opcode = code[ip];
		const int opcode = code[ip];
		const int left = size - ip;

		// Kind of the operands in order. An `*` is the list of addresses that starts with its size.
		// a: address, j: jump, l: literal, c: cache, n: name.
		const char *layout = nullptr;
		Operand pool = OPERAND_LITERAL; // For `p`.

		switch (opcode) {
			case F::OPCODE_OPERATOR:
				layout = "aaalcccc";
				break;
			case F::OPCODE_OPERATOR_VALIDATED:
				layout = "aaap";
				pool = OPERAND_OPERATOR;
				while (next_operator < p_operators.size() && p_operators[next_operator].ip < ip) {
					next_operator++;
				}
				if (next_operator < p_operators.size() && p_operators[next_operator].ip == ip) {
					instruction.op = next_operator;
				}
				break;
			case F::OPCODE_TYPE_TEST_ARRAY:
			case F::OPCODE_ASSIGN_TYPED_ARRAY:
				layout = "aaaln";
				break;
			case F::OPCODE_TYPE_TEST_DICTIONARY:
			case F::OPCODE_ASSIGN_TYPED_DICTIONARY:
				layout = "aaaalnln";
				break;
			case F::OPCODE_TYPE_TEST_BUILTIN:
			case F::OPCODE_SET_STATIC_VARIABLE:
			case F::OPCODE_GET_STATIC_VARIABLE:
			case F::OPCODE_ASSIGN_TYPED_BUILTIN:
			case F::OPCODE_CAST_TO_BUILTIN:
				layout = "aal";
				break;
			case F::OPCODE_TYPE_TEST_NATIVE:
			case F::OPCODE_SET_NAMED:
			case F::OPCODE_GET_NAMED:
				layout = "aan";
				break;
			case F::OPCODE_TYPE_TEST_SCRIPT:
			case F::OPCODE_SET_KEYED:
			case F::OPCODE_GET_KEYED:
			case F::OPCODE_ASSIGN_TYPED_NATIVE:
			case F::OPCODE_ASSIGN_TYPED_SCRIPT:
			case F::OPCODE_CAST_TO_NATIVE:
			case F::OPCODE_CAST_TO_SCRIPT:
				layout = "aaa";
				break;
			case F::OPCODE_SET_KEYED_VALIDATED:
				layout = "aaap";
				pool = OPERAND_KEYED_SETTER;
				break;
			case F::OPCODE_GET_KEYED_VALIDATED:
				layout = "aaap";
				pool = OPERAND_KEYED_GETTER;
				break;
			case F::OPCODE_SET_INDEXED_VALIDATED:
				layout = "aaap";
				pool = OPERAND_INDEXED_SETTER;
				break;
			case F::OPCODE_GET_INDEXED_VALIDATED:
				layout = "aaap";
				pool = OPERAND_INDEXED_GETTER;
				break;
			case F::OPCODE_SET_NAMED_VALIDATED:
				layout = "aap";
				pool = OPERAND_SETTER;
				break;
			case F::OPCODE_GET_NAMED_VALIDATED:
				layout = "aap";
				pool = OPERAND_GETTER;
				break;
			case F::OPCODE_SET_MEMBER:
			case F::OPCODE_GET_MEMBER:
			case F::OPCODE_STORE_NAMED_GLOBAL:
				layout = "an";
				break;
			case F::OPCODE_STORE_GLOBAL:
				layout = "ap";
				pool = OPERAND_GLOBAL;
				break;
			case F::OPCODE_ASSIGN:
			case F::OPCODE_ASSERT:
			case F::OPCODE_RETURN_TYPED_NATIVE:
			case F::OPCODE_RETURN_TYPED_SCRIPT:
				layout = "aa";
				break;
			case F::OPCODE_ASSIGN_NULL:
			case F::OPCODE_ASSIGN_TRUE:
			case F::OPCODE_ASSIGN_FALSE:
			case F::OPCODE_AWAIT_RESUME:
			case F::OPCODE_RETURN:
				layout = "a";
				break;
			case F::OPCODE_AWAIT:
				// If there is nothing to wait for, the instruction to resume is skipped.
				layout = "a";
				instruction.jump = ip + 4;
				break;
			case F::OPCODE_CONSTRUCT:
			case F::OPCODE_CREATE_LAMBDA:
			case F::OPCODE_CREATE_SELF_LAMBDA:
				layout = "*ll";
				break;
			case F::OPCODE_CONSTRUCT_VALIDATED:
				layout = "*lp";
				pool = OPERAND_CONSTRUCTOR;
				break;
			case F::OPCODE_CALL_BUILTIN_TYPE_VALIDATED:
				layout = "*lp";
				pool = OPERAND_BUILTIN_METHOD;
				break;
			case F::OPCODE_CALL_UTILITY_VALIDATED:
				layout = "*lp";
				pool = OPERAND_UTILITY;
				break;
			case F::OPCODE_CALL_GDSCRIPT_UTILITY:
				layout = "*lp";
				pool = OPERAND_GDSCRIPT_UTILITY;
				break;
			case F::OPCODE_CALL:
			case F::OPCODE_CALL_RETURN:
			case F::OPCODE_CALL_ASYNC:
			case F::OPCODE_CALL_UTILITY:
			case F::OPCODE_CALL_SELF_BASE:
				layout = "*ln";
				break;
			case F::OPCODE_CALL_METHOD_BIND:
			case F::OPCODE_CALL_METHOD_BIND_RET:
			case F::OPCODE_CALL_NATIVE_STATIC_VALIDATED_RETURN:
			case F::OPCODE_CALL_NATIVE_STATIC_VALIDATED_NO_RETURN:
			case F::OPCODE_CALL_METHOD_BIND_VALIDATED_RETURN:
			case F::OPCODE_CALL_METHOD_BIND_VALIDATED_NO_RETURN:
				layout = "*lp";
				pool = OPERAND_METHOD;
				break;
			case F::OPCODE_CALL_NATIVE_STATIC:
				layout = "*pl";
				pool = OPERAND_METHOD;
				break;
			case F::OPCODE_CALL_BUILTIN_STATIC:
				layout = "*lnl";
				break;
			case F::OPCODE_CONSTRUCT_ARRAY:
			case F::OPCODE_CONSTRUCT_DICTIONARY:
				layout = "*l";
				break;
			case F::OPCODE_CONSTRUCT_TYPED_ARRAY:
				layout = "*lln";
				break;
			case F::OPCODE_CONSTRUCT_TYPED_DICTIONARY:
				layout = "*llnln";
				break;
			case F::OPCODE_JUMP:
				layout = "j";
				break;
			case F::OPCODE_JUMP_IF:
			case F::OPCODE_JUMP_IF_NOT:
			case F::OPCODE_JUMP_IF_SHARED:
				layout = "aj";
				break;
			case F::OPCODE_JUMP_TO_DEF_ARGUMENT:
			case F::OPCODE_BREAKPOINT:
			case F::OPCODE_END:
				layout = "";
				break;
			case F::OPCODE_RETURN_TYPED_BUILTIN:
				layout = "al";
				break;
			case F::OPCODE_RETURN_TYPED_ARRAY:
				layout = "aaln";
				break;
			case F::OPCODE_RETURN_TYPED_DICTIONARY:
				layout = "aaalnln";
				break;
			case F::OPCODE_ITERATE_BEGIN_RANGE:
				layout = "aaaaaj";
				break;
			case F::OPCODE_ITERATE_RANGE:
				layout = "aaaaj";
				break;
			case F::OPCODE_LINE:
				layout = "l";
				break;
			default:
				if (opcode >= F::OPCODE_ITERATE_BEGIN && opcode <= F::OPCODE_ITERATE_OBJECT) {
					layout = "aaaj";
				} else if (opcode >= F::OPCODE_TYPE_ADJUST_BOOL && opcode <= F::OPCODE_TYPE_ADJUST_PACKED_VECTOR4_ARRAY) {
					layout = "a";
				} else {
					return false;
				}
				break;
		}

		int at = ip + 1;
		for (; *layout; layout++) {
			if (at >= size) {
				return false;
			}
			switch (*layout) {
				case '*':
					if (code[at] < 0 || code[at] >= size - at) {
						return false;
					}
					for (int i = 0; i < code[at]; i++) {
						r_code.operands[at + 1 + i] = OPERAND_ADDRESS;
					}
					at += code[at];
					break;
				case 'a':
					r_code.operands[at] = OPERAND_ADDRESS;
					break;
				case 'j':
					r_code.operands[at] = OPERAND_JUMP;
					instruction.jump = code[at];
					break;
				case 'c':
					r_code.operands[at] = OPERAND_CACHE;
					break;
				case 'n':
					r_code.operands[at] = OPERAND_NAME;
					break;
				case 'p':
					r_code.operands[at] = pool;
					break;
				default:
					break;
			}
			at++;
		}
		instruction.size = at - ip;
		if (instruction.size > left || instruction.jump > size) {
			return false;
		}
		r_code.instructions.push_back(instruction);
		ip += instruction.size;
	}

	LocalVector<uint32_t> canonical;
	canonical.reserve(size + 16);
	canonical.push_back(sizeof(Variant));
	canonical.push_back(size);
	for (int i = 0; i < size; i++) {
		const int operand = r_code.operands[i];
		if (operand == OPERAND_CACHE || operand >= OPERAND_OPERATOR) {
			canonical.push_back(operand);
			if (operand == OPERAND_SETTER || operand == OPERAND_GETTER) {
				const Component component = get_component(p_function, operand, code[i]);
				canonical.push_back(component.kind | (component.index << 8));
			}
			continue;
		}
		canonical.push_back(code[i]);
		if (operand != OPERAND_ADDRESS || (code[i] & F::ADDR_TYPE_MASK) >> F::ADDR_BITS != F::ADDR_TYPE_CONSTANT) {
			continue;
		}
		// Generated code depends on the value of simple constants.
		const Variant &constant = p_function->_constants_ptr[code[i] & F::ADDR_MASK];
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
	}
	for (const Operator &op : p_operators) {
		canonical.push_back(op.op | (op.left << 8) | (op.right << 16));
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

void HEGDScriptNative::function_compiled(GDScriptFunction *p_function, const LocalVector<Operator> &p_operators, const LocalVector<Line> &p_lines) {
	if (collector) {
		Code code;
		if (decode(p_function, p_operators, code)) {
			code.lines = p_lines;
			collector(p_function, code);
		} else {
			ERR_PRINT(vformat("Can't decode the byte-code of \"%s\" in \"%s\".", p_function->get_name(), p_function->get_source()));
		}
		return;
	}

	{
		MutexLock lock(native_mutex);
		_check_manifest();
		if (functions.is_empty()) {
			return;
		}
	}
	if (HEGDScriptData::is_loaded()) {
		LocalVector<HEGDScriptData::Restored> restored;
		if (HEGDScriptData::restore(p_function, restored)) {
			bool complete = !restored.is_empty();
			for (const HEGDScriptData::Restored &E : restored) {
				complete = _bind(E.function, E.key) && complete;
			}
			if (!complete) {
				_restore_failed(vformat("The native code of \"%s\" is missing.", p_function->get_source()));
			}
			return;
		}
	}
	Code code;
	if (!decode(p_function, p_operators, code)) {
		return;
	}
	Key key;
	memcpy(key.hash, code.hash, sizeof(key.hash));
	_bind(p_function, key);
}

void HEGDScriptNative::_restore_failed(const String &p_message) {
#ifndef TOOLS_ENABLED
	// The game can't work without its code.
	OS::get_singleton()->alert(p_message + "\nPlease install the game again.");
	CRASH_NOW_MSG(p_message);
#else
	ERR_PRINT(p_message);
#endif
}

bool HEGDScriptNative::_bind(GDScriptFunction *p_function, const Key &p_key) {
	MutexLock lock(native_mutex);
	const LibraryFunction *const *found = functions.getptr(p_key);
	if (!found) {
		return false;
	}

	Bound *bound = memnew(Bound);
	bound->function = (*found)->function;
	bound->pools.code = p_function->_code_ptr;
	bound->pools.operators = p_function->_operator_funcs_ptr;
	bound->pools.setters = p_function->_setters_ptr;
	bound->pools.getters = p_function->_getters_ptr;
	bound->pools.indexed_setters = p_function->_indexed_setters_ptr;
	bound->pools.indexed_getters = p_function->_indexed_getters_ptr;
	bound->pools.builtin_methods = p_function->_builtin_methods_ptr;
	bound->pools.constructors = p_function->_constructors_ptr;
	bound->pools.utilities = p_function->_utilities_ptr;
	for (int i = 0; i < p_function->_argument_count; i++) {
		const GDScriptDataType &type = p_function->argument_types[i];
		if (!type.has_type()) {
			bound->arguments.push_back(Bound::ARGUMENT_ANY);
		} else if (type.kind == GDScriptDataType::BUILTIN && !type.has_container_element_types()) {
			bound->arguments.push_back(type.builtin_type);
		} else {
			bound->arguments.push_back(Bound::ARGUMENT_CHECK);
		}
	}
	bound->stack.resize(p_function->_stack_size);
	for (const Pair<int, Variant::Type> &E : p_function->temporary_slots) {
		if (E.second >= Variant::STRING_NAME || E.second == Variant::STRING || E.second == Variant::TRANSFORM2D || E.second == Variant::AABB || E.second == Variant::BASIS || E.second == Variant::TRANSFORM3D || E.second == Variant::PROJECTION) {
			bound->stack.clear();
			break;
		}
		VariantInternal::initialize(&bound->stack[E.first], E.second);
	}
	if (p_function->_he_native) {
		memdelete(p_function->_he_native);
	}
	p_function->_he_native = bound;
	bound_count++;
	return true;
}

bool HEGDScriptNative::is_usable() {
#ifdef DEBUG_ENABLED
	if (likely(!EngineDebugger::is_active())) {
		return true;
	}
	ScriptDebugger *debugger = EngineDebugger::get_script_debugger();
	return !debugger || (debugger->get_lines_left() <= 0 && (debugger->get_breakpoints().is_empty() || debugger->is_skipping_breakpoints()));
#else
	return true;
#endif
}

Error HEGDScriptNative::load_library(const String &p_path, const String &p_id) {
	void *handle = nullptr;
	Error err = OS::get_singleton()->open_dynamic_library(p_path, handle);
	ERR_FAIL_COND_V_MSG(err != OK, err, "Can't open the native scripts library.");
	void *symbol = nullptr;
	err = OS::get_singleton()->get_dynamic_library_symbol_handle(handle, LIBRARY_SYMBOL, symbol);
	ERR_FAIL_COND_V_MSG(err != OK || !symbol, ERR_INVALID_DATA, "The native scripts library is not valid.");

	const Host host = _get_host();
	const Library *library = reinterpret_cast<LibraryEntry>(symbol)(&host);
	ERR_FAIL_COND_V_MSG(!library || library->abi_version != ABI_VERSION, ERR_INVALID_DATA, "The native scripts library was built for another version of the engine.");
	ERR_FAIL_COND_V_MSG(!p_id.is_empty() && get_id_text(library->id) != p_id, ERR_INVALID_DATA, "The native scripts library doesn't belong to this game.");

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
	HEGDScriptData::clear();
}

void HEGDScriptNative::_check_manifest() {
	if (manifest_checked) {
		return;
	}
	manifest_checked = true;
#ifdef TESTS_ENABLED
	if (OS::get_singleton()->has_environment(ENV_TEST_LIBRARY)) {
		load_library(OS::get_singleton()->get_environment(ENV_TEST_LIBRARY));
		if (OS::get_singleton()->has_environment(ENV_TEST_DATA)) {
			HEGDScriptData::load(FileAccess::get_file_as_bytes(OS::get_singleton()->get_environment(ENV_TEST_DATA)));
		}
	}
#endif
#ifdef TOOLS_ENABLED
	if (!Engine::get_singleton()->is_editor_hint() && OS::get_singleton()->has_environment(ENV_LIBRARY)) {
		if (load_library(OS::get_singleton()->get_environment(ENV_LIBRARY)) == OK) {
			print_verbose(vformat("GDScript: %d native functions available.", functions.size()));
		}
	}
#else
	if (FileAccess::exists(DATA_PATH)) {
#ifdef DEBUG_ENABLED
		_restore_failed("This game needs a release build of the engine.");
#endif
		if (HEGDScriptData::load(FileAccess::get_file_as_bytes(DATA_PATH)) != OK) {
			_restore_failed("The data of the native scripts is damaged.");
		}
	}
#ifndef WEB_ENABLED
	load_exported_library();
#endif
	if (HEGDScriptData::is_loaded() && functions.is_empty()) {
		_restore_failed("The native scripts library is missing or doesn't belong to this game.");
	}
#endif
}

#ifndef TOOLS_ENABLED
void HEGDScriptNative::load_exported_library() {
	Ref<ConfigFile> manifest;
	manifest.instantiate();
	if (!FileAccess::exists(MANIFEST_PATH) || manifest->load(MANIFEST_PATH) != OK) {
		return;
	}
	const String file_name = String(manifest->get_value("library", "file", String())).get_file();
	const String id = manifest->get_value("library", "id", String());
#if defined(ANDROID_ENABLED) || defined(WEB_ENABLED) || defined(APPLE_EMBEDDED_ENABLED)
	const String path = file_name; // The system knows where it is.
#else
	const String base = OS::get_singleton()->get_executable_path().get_base_dir();
	String path = base.path_join(file_name);
	if (!FileAccess::exists(path)) {
		path = base.path_join("../Frameworks").path_join(file_name).simplify_path();
	}
	if (file_name.is_empty() || !FileAccess::exists(path)) {
		WARN_PRINT("The native scripts library is missing.");
		return;
	}
	// It isn't there if the library is signed after the export.
#ifndef MACOS_ENABLED
	const String sha256 = manifest->get_value("library", "sha256", String());
	ERR_FAIL_COND_MSG(!sha256.is_empty() && FileAccess::get_sha256(path) != sha256, "The native scripts library doesn't belong to this game.");
#endif
#endif
	if (load_library(path, id) == OK) {
		print_verbose(vformat("GDScript: %d native functions available.", functions.size()));
	}
}
#endif

bool HEGDScriptNative::is_tracking_lines() {
#ifndef TOOLS_ENABLED
	Ref<ConfigFile> manifest;
	manifest.instantiate();
	return FileAccess::exists(MANIFEST_PATH) && manifest->load(MANIFEST_PATH) == OK && bool(manifest->get_value("library", "lines", false));
#else
	return track_lines;
#endif
}

void HEGDScriptNative::set_collector(Collector p_collector, bool p_release_codegen, bool p_track_lines) {
	track_lines = p_track_lines;
	collector = p_collector;
	release_codegen = p_collector && p_release_codegen;
}
