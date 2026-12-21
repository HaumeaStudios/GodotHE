/**************************************************************************/
/*  he_native_data_writer.cpp                                             */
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

#include "../gdscript.h"
#include "../gdscript_function.h"
#include "../gdscript_utility_callable.h"
#include "../he_native_data.h"
#include "he_native_compiler.h"

#include "core/io/marshalls.h"
#include "core/object/class_db.h"
#include "core/object/method_bind.h"

using F = GDScriptFunction;

class HENativeCompiler::DataWriter {
	const HENativeCompiler &compiler;
	const bool with_byte_code;
	const GDScript *root = nullptr;

	// Tables of functions only keep pointers.
	struct Member {
		int type = 0;
		StringName name;
	};
	HashMap<uint64_t, Member> setters;
	HashMap<uint64_t, Member> getters;
	HashMap<uint64_t, Member> builtin_methods;
	HashMap<uint64_t, Member> utilities;
	HashMap<uint64_t, Member> gds_utilities;
	HashMap<uint64_t, Pair<int, int>> constructors;
	HashMap<uint64_t, int> keyed_setters;
	HashMap<uint64_t, int> keyed_getters;
	HashMap<uint64_t, int> indexed_setters;
	HashMap<uint64_t, int> indexed_getters;
	HashMap<int, StringName> globals;

	template <typename T>
	static uint64_t _id(T p_pointer) { return reinterpret_cast<uint64_t>(p_pointer); }

	template <typename T, typename V>
	static void _add(HashMap<uint64_t, V> &r_map, T p_pointer, const V &p_value) {
		if (p_pointer && !r_map.has(_id(p_pointer))) {
			r_map.insert(_id(p_pointer), p_value);
		}
	}

	bool _fail(const String &p_error) {
		if (error.is_empty()) {
			error = p_error;
		}
		return false;
	}

public:
	Vector<uint8_t> data;
	String error;

	void put_u32(uint32_t p_value) {
		const int at = data.size();
		data.resize(at + 4);
		encode_uint32(p_value, data.ptrw() + at);
	}

	void put_string(const String &p_string) {
		const CharString utf8 = p_string.utf8();
		put_u32(utf8.length());
		const int at = data.size();
		data.resize(at + utf8.length());
		memcpy(data.ptrw() + at, utf8.get_data(), utf8.length());
	}

private:
	bool _put_plain(const Variant &p_value) {
		int length = 0;
		if (encode_variant(p_value, nullptr, length) != OK) {
			return _fail("a constant can't be saved");
		}
		put_u32(HEGDScriptData::VALUE_PLAIN);
		put_u32(length);
		const int at = data.size();
		data.resize(at + length);
		encode_variant(p_value, data.ptrw() + at, length);
		return true;
	}

	bool _put_value(const Variant &p_value) {
		switch (p_value.get_type()) {
			case Variant::ARRAY: {
				const Array array = p_value;
				put_u32(HEGDScriptData::VALUE_ARRAY);
				put_u32(array.is_read_only());
				put_u32(array.get_typed_builtin());
				put_string(array.get_typed_class_name());
				if (!_put_value(array.get_typed_script())) {
					return false;
				}
				put_u32(array.size());
				for (const Variant &E : array) {
					if (!_put_value(E)) {
						return false;
					}
				}
				return true;
			}
			case Variant::DICTIONARY: {
				const Dictionary dictionary = p_value;
				put_u32(HEGDScriptData::VALUE_DICTIONARY);
				put_u32(dictionary.is_read_only());
				put_u32(dictionary.get_typed_key_builtin());
				put_string(dictionary.get_typed_key_class_name());
				if (!_put_value(dictionary.get_typed_key_script())) {
					return false;
				}
				put_u32(dictionary.get_typed_value_builtin());
				put_string(dictionary.get_typed_value_class_name());
				if (!_put_value(dictionary.get_typed_value_script())) {
					return false;
				}
				put_u32(dictionary.size());
				for (const KeyValue<Variant, Variant> &E : dictionary) {
					if (!_put_value(E.key) || !_put_value(E.value)) {
						return false;
					}
				}
				return true;
			}
			case Variant::OBJECT:
				return _put_object(p_value);
			case Variant::CALLABLE: {
				const Callable callable = p_value;
				if (callable.is_null()) {
					break;
				}
				const StringName name = callable.get_method();
				if ((Variant::has_utility_function(name) || GDScriptUtilityFunctions::function_exists(name)) && callable == Callable(memnew(GDScriptUtilityCallable(name)))) {
					put_u32(HEGDScriptData::VALUE_UTILITY_FUNCTION);
					put_string(name);
					return true;
				}
				if (callable.is_standard()) {
					put_u32(HEGDScriptData::VALUE_METHOD);
					if (!_put_object(callable.get_object())) {
						return false;
					}
					put_string(name);
					return true;
				}
				return _fail("a constant is a function that can't be saved");
			}
			case Variant::SIGNAL:
			case Variant::RID:
				if (p_value.booleanize()) {
					return _fail("a constant can't be saved");
				}
				break;
			default:
				break;
		}
		return _put_plain(p_value);
	}

	static bool _is_file(const String &p_path) { return !p_path.is_empty() && !p_path.contains("::"); }

	bool _put_object(Object *p_object) {
		if (!p_object) {
			put_u32(HEGDScriptData::VALUE_NULL_OBJECT);
			return true;
		}
		const GDScriptNativeClass *native = Object::cast_to<GDScriptNativeClass>(p_object);
		if (native) {
			put_u32(HEGDScriptData::VALUE_NATIVE_CLASS);
			put_string(native->get_name());
			return true;
		}
		const GDScript *script = Object::cast_to<GDScript>(p_object);
		if (script) {
			const GDScript *script_root = script;
			while (script_root->_owner) {
				script_root = script_root->_owner;
			}
			const bool is_local = script_root == root || (!script_root->path.is_empty() && script_root->path == root->path);
			if (!is_local && !_is_file(script_root->path)) {
				return _fail("a constant is a script without a file");
			}
			put_u32(HEGDScriptData::VALUE_SCRIPT);
			put_string(is_local ? String() : script_root->path);
			put_string(HEGDScriptData::get_class_key(script));
			return true;
		}
		for (const KeyValue<int, StringName> &E : globals) {
			if (GDScriptLanguage::get_singleton()->get_global_array()[E.key].operator Object *() == p_object) {
				put_u32(HEGDScriptData::VALUE_GLOBAL);
				put_string(E.value);
				return true;
			}
		}
		const Resource *resource = Object::cast_to<Resource>(p_object);
		if (resource && _is_file(resource->get_path())) {
			put_u32(HEGDScriptData::VALUE_RESOURCE);
			put_string(resource->get_path());
			return true;
		}
		return _fail(vformat("a constant is an object without a file (%s)", p_object->get_class()));
	}

	bool _put_type(const GDScriptDataType &p_type) {
		put_u32(p_type.kind);
		put_u32(p_type.builtin_type);
		put_string(p_type.native_type);
		put_u32(p_type.script_type_ref.is_valid());
		if (!_put_object(p_type.script_type)) {
			return false;
		}
		put_u32(p_type.container_element_types.size());
		for (const GDScriptDataType &element : p_type.container_element_types) {
			if (!_put_type(element)) {
				return false;
			}
		}
		return true;
	}

	template <typename T>
	bool _put_members(const Vector<T> &p_table, const HashMap<uint64_t, Member> &p_names, bool p_with_type) {
		put_u32(p_table.size());
		for (const T &E : p_table) {
			const Member *member = p_names.getptr(_id(E));
			if (!member) {
				return _fail("a function of the engine has no name");
			}
			if (p_with_type) {
				put_u32(member->type);
			}
			put_string(member->name);
		}
		return true;
	}

	template <typename T>
	bool _put_types(const Vector<T> &p_table, const HashMap<uint64_t, int> &p_types) {
		put_u32(p_table.size());
		for (const T &E : p_table) {
			const int *type = p_types.getptr(_id(E));
			if (!type) {
				return _fail("a function of the engine has no name");
			}
			put_u32(*type);
		}
		return true;
	}

	bool _put_operators(const F *p_function, const HEGDScriptNative::Code &p_code) {
		LocalVector<const HEGDScriptNative::Operator *> operators;
		operators.resize(p_function->operator_funcs.size());
		for (const HEGDScriptNative::Operator *&E : operators) {
			E = nullptr;
		}
		for (const HEGDScriptNative::Operator &E : p_code.operators) {
			operators[p_function->code[E.ip + 4]] = &E;
		}
		put_u32(operators.size());
		for (const HEGDScriptNative::Operator *E : operators) {
			if (!E) {
				return _fail("an operator has no types");
			}
			put_u32(E->op);
			put_u32(E->left);
			put_u32(E->right);
		}
		return true;
	}

	// The instructions are in the native code, only what the operations of the engine read is kept.
	static bool _reads_opcode(int p_opcode) {
		switch (p_opcode) {
			case F::OPCODE_CAST_TO_NATIVE:
			case F::OPCODE_CAST_TO_SCRIPT:
			case F::OPCODE_CALL:
			case F::OPCODE_CALL_RETURN:
			case F::OPCODE_CALL_ASYNC:
			case F::OPCODE_CALL_METHOD_BIND:
			case F::OPCODE_CALL_METHOD_BIND_RET:
			case F::OPCODE_CALL_METHOD_BIND_VALIDATED_RETURN:
			case F::OPCODE_CALL_METHOD_BIND_VALIDATED_NO_RETURN:
			case F::OPCODE_CALL_NATIVE_STATIC_VALIDATED_RETURN:
			case F::OPCODE_CALL_NATIVE_STATIC_VALIDATED_NO_RETURN:
			case F::OPCODE_CREATE_LAMBDA:
			case F::OPCODE_CREATE_SELF_LAMBDA:
			case F::OPCODE_RETURN_TYPED_NATIVE:
			case F::OPCODE_RETURN_TYPED_SCRIPT:
				return true;
			default:
				return false;
		}
	}

	bool _put_code(const F *p_function, const HEGDScriptNative::Code &p_code) {
		Vector<int> code = p_function->code;
		if (!with_byte_code) {
			for (const HEGDScriptNative::Instruction &instruction : p_code.instructions) {
				if (!_reads_opcode(instruction.opcode)) {
					code.write[instruction.ip] = 0;
				}
				if (instruction.opcode == F::OPCODE_LINE) {
					code.write[instruction.ip + 1] = 0;
				}
			}
		}
		LocalVector<Pair<int, StringName>> patches;
		for (int i = 0; i < code.size(); i++) {
			switch (p_code.operands[i]) {
				case HEGDScriptNative::OPERAND_ADDRESS:
				case HEGDScriptNative::OPERAND_JUMP:
					if (!with_byte_code) {
						code.write[i] = 0;
					}
					break;
				case HEGDScriptNative::OPERAND_CACHE:
					code.write[i] = 0;
					break;
				case HEGDScriptNative::OPERAND_GLOBAL: {
					const StringName *name = globals.getptr(code[i]);
					if (!name) {
						return _fail("a global has no name");
					}
					patches.push_back(Pair<int, StringName>(i, *name));
					code.write[i] = 0;
				} break;
				default:
					break;
			}
		}
		put_u32(code.size());
		for (const int E : code) {
			put_u32(E);
		}
		put_u32(patches.size());
		for (const Pair<int, StringName> &E : patches) {
			put_u32(E.first);
			put_string(E.second);
		}
		return true;
	}

	// See `HEGDScriptData::_read_tables`.
	bool _put_tables(const F *p_function) {
		const HEGDScriptNative::Code *code = compiler.codes.getptr(p_function);
		if (!code) {
			return _fail("a function was not compiled");
		}
		for (const uint64_t hash : code->hash) {
			put_u32(uint32_t(hash));
			put_u32(uint32_t(hash >> 32));
		}
		put_u32(p_function->_initial_line);
		put_u32(p_function->_stack_size);
		put_u32(p_function->_instruction_args_size);
		put_u32(p_function->temporary_slots.size());
		for (const Pair<int, Variant::Type> &E : p_function->temporary_slots) {
			put_u32(E.first);
			put_u32(E.second);
		}
		put_u32(p_function->default_arguments.size());
		for (const int E : p_function->default_arguments) {
			put_u32(E);
		}
		if (!_put_code(p_function, *code)) {
			return false;
		}
		put_u32(p_function->constants.size());
		for (const Variant &E : p_function->constants) {
			if (!_put_value(E)) {
				return false;
			}
		}
		put_u32(p_function->global_names.size());
		for (const StringName &E : p_function->global_names) {
			put_string(E);
		}
		if (!_put_operators(p_function, *code) ||
				!_put_members(p_function->setters, setters, true) ||
				!_put_members(p_function->getters, getters, true) ||
				!_put_types(p_function->keyed_setters, keyed_setters) ||
				!_put_types(p_function->keyed_getters, keyed_getters) ||
				!_put_types(p_function->indexed_setters, indexed_setters) ||
				!_put_types(p_function->indexed_getters, indexed_getters) ||
				!_put_members(p_function->builtin_methods, builtin_methods, true)) {
			return false;
		}
		put_u32(p_function->constructors.size());
		for (const Variant::ValidatedConstructor &E : p_function->constructors) {
			const Pair<int, int> *constructor = constructors.getptr(_id(E));
			if (!constructor) {
				return _fail("a constructor has no type");
			}
			put_u32(constructor->first);
			put_u32(constructor->second);
		}
		if (!_put_members(p_function->utilities, utilities, false) || !_put_members(p_function->gds_utilities, gds_utilities, false)) {
			return false;
		}
		put_u32(p_function->methods.size());
		for (const MethodBind *E : p_function->methods) {
			if (ClassDB::get_method(E->get_instance_class(), E->get_name()) != E) {
				return _fail(vformat("the method \"%s.%s\" can't be found by its name", E->get_instance_class(), E->get_name()));
			}
			put_string(E->get_instance_class());
			put_string(E->get_name());
		}

		put_u32(p_function->lambdas.size());
		for (F *lambda : p_function->lambdas) {
			const GDScript::LambdaInfo *info = p_function->_script->lambda_info.getptr(lambda);
			if (!info) {
				return _fail("a lambda has no information");
			}
			put_string(lambda->name);
			put_u32(info->capture_count);
			put_u32(info->use_self);
			put_u32(lambda->_static);
			put_u32(lambda->_vararg_index);
			put_u32(lambda->_argument_count);
			for (int i = 0; i < lambda->_argument_count; i++) {
				if (!_put_type(lambda->argument_types[i])) {
					return false;
				}
			}
			if (!_put_type(lambda->return_type) || !_put_value(Dictionary(lambda->method_info)) || !_put_tables(lambda)) {
				return false;
			}
		}
		return true;
	}

	bool _add_function(const F *p_function, DataWriter &r_index, uint32_t &r_count) {
		if (!p_function) {
			return true;
		}
		r_count++;
		r_index.put_string(HEGDScriptData::get_script_key(p_function->_script));
		r_index.put_string(HEGDScriptData::get_class_key(p_function->_script));
		r_index.put_string(p_function->name);
		r_index.put_u32(data.size());
		if (!_put_tables(p_function)) {
			error = vformat("%s:%d: In \"%s\", %s.", p_function->_script->path, p_function->_initial_line, p_function->name, error);
			return false;
		}
		return true;
	}

	bool _add_class(const GDScript *p_script, DataWriter &r_index, uint32_t &r_count) {
		for (const KeyValue<StringName, F *> &E : p_script->member_functions) {
			if (!_add_function(E.value, r_index, r_count)) {
				return false;
			}
		}
		if (!_add_function(p_script->implicit_initializer, r_index, r_count) || !_add_function(p_script->implicit_ready, r_index, r_count) || !_add_function(p_script->static_initializer, r_index, r_count)) {
			return false;
		}
		for (const KeyValue<StringName, Ref<GDScript>> &E : p_script->subclasses) {
			if (!_add_class(E.value.ptr(), r_index, r_count)) {
				return false;
			}
		}
		return true;
	}

public:
	bool add_script(const GDScript *p_script, DataWriter &r_index, uint32_t &r_count) {
		root = p_script;
		return _add_class(p_script, r_index, r_count);
	}

	void find_names() {
		for (int i = 0; i < Variant::VARIANT_MAX; i++) {
			const Variant::Type type = Variant::Type(i);
			List<StringName> names;
			Variant::get_member_list(type, &names);
			for (const StringName &name : names) {
				_add(setters, Variant::get_member_validated_setter(type, name), Member{ i, name });
				_add(getters, Variant::get_member_validated_getter(type, name), Member{ i, name });
			}
			names.clear();
			Variant::get_builtin_method_list(type, &names);
			for (const StringName &name : names) {
				_add(builtin_methods, Variant::get_validated_builtin_method(type, name), Member{ i, name });
			}
			for (int j = 0; j < Variant::get_constructor_count(type); j++) {
				_add(constructors, Variant::get_validated_constructor(type, j), Pair<int, int>(i, j));
			}
			_add(keyed_setters, Variant::get_member_validated_keyed_setter(type), i);
			_add(keyed_getters, Variant::get_member_validated_keyed_getter(type), i);
			_add(indexed_setters, Variant::get_member_validated_indexed_setter(type), i);
			_add(indexed_getters, Variant::get_member_validated_indexed_getter(type), i);
		}
		List<StringName> names;
		Variant::get_utility_function_list(&names);
		for (const StringName &name : names) {
			_add(utilities, Variant::get_validated_utility_function(name), Member{ 0, name });
		}
		names.clear();
		GDScriptUtilityFunctions::get_function_list(&names);
		for (const StringName &name : names) {
			_add(gds_utilities, GDScriptUtilityFunctions::get_function(name), Member{ 0, name });
		}
		for (const KeyValue<StringName, int> &E : GDScriptLanguage::get_singleton()->get_global_map()) {
			globals.insert(E.value, E.key);
		}
	}

	DataWriter(const HENativeCompiler &p_compiler, bool p_with_byte_code) :
			compiler(p_compiler), with_byte_code(p_with_byte_code) {}
};

Error HENativeCompiler::write_data(const LocalVector<Ref<GDScript>> &p_scripts, bool p_with_byte_code, Vector<uint8_t> &r_data, String &r_error, HashMap<String, uint32_t> *r_hash_positions) const {
	DataWriter writer(*this, p_with_byte_code);
	writer.find_names();
	DataWriter index(*this, false);
	uint32_t count = 0;
	LocalVector<String> keys;
	for (const Ref<GDScript> &script : p_scripts) {
		const uint32_t previous_count = count;
		if (!writer.add_script(script.ptr(), index, count)) {
			r_error = writer.error;
			return ERR_UNAVAILABLE;
		}
		if (count > previous_count) {
			keys.push_back(HEGDScriptData::get_script_key(script.ptr()));
		}
	}

	// The positions are relative to the tables until the size of the index is known.
	DataWriter result(*this, false);
	const CharString magic = String(HEGDScriptData::MAGIC).utf8();
	for (int i = 0; i < magic.length(); i++) {
		result.data.push_back(magic[i]);
	}
	result.put_u32(keys.size());
	for (const String &key : keys) {
		result.put_string(key);
		if (r_hash_positions) {
			r_hash_positions->insert(key, result.data.size());
		}
		result.put_u32(0);
	}
	result.put_u32(count);
	const uint32_t start = result.data.size() + index.data.size();
	uint32_t at = 0;
	for (uint32_t i = 0; i < count; i++) {
		for (int j = 0; j < 3; j++) {
			at += 4 + decode_uint32(index.data.ptr() + at);
		}
		encode_uint32(decode_uint32(index.data.ptr() + at) + start, index.data.ptrw() + at);
		at += 4;
	}
	result.data.append_array(index.data);
	result.data.append_array(writer.data);
	r_data = result.data;
	return OK;
}
