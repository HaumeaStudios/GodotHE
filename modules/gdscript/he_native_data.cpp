/**************************************************************************/
/*  he_native_data.cpp                                                    */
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

#include "he_native_data.h"

#include "gdscript.h"
#include "gdscript_cache.h"
#include "gdscript_function.h"
#include "gdscript_utility_callable.h"
#include "gdscript_utility_functions.h"

#include "core/io/marshalls.h"
#include "core/io/resource_loader.h"
#include "core/object/class_db.h"
#include "core/object/method_bind.h"

class HEGDScriptData::Reader {
	const uint8_t *data = nullptr;
	uint32_t size = 0;
	uint32_t at = 0;
	bool failed = false;

public:
	bool has_failed() const { return failed; }
	uint32_t get_position() const { return at; }

	bool has(uint32_t p_bytes) {
		if (failed || at > size || p_bytes > size - at) {
			failed = true;
		}
		return !failed;
	}

	uint32_t get_u32() {
		if (!has(4)) {
			return 0;
		}
		const uint32_t value = decode_uint32(data + at);
		at += 4;
		return value;
	}

	int get_int() { return int(get_u32()); }

	// For lists, whose elements have at least 4 bytes.
	uint32_t get_count() {
		const uint32_t count = get_u32();
		if (failed || count > (size - at) / 4) {
			failed = true;
			return 0;
		}
		return count;
	}

	String get_string() {
		const uint32_t length = get_u32();
		if (!has(length)) {
			return String();
		}
		const String value = String::utf8(reinterpret_cast<const char *>(data + at), length);
		at += length;
		return value;
	}

	Variant get_plain() {
		const uint32_t length = get_u32();
		Variant value;
		if (has(length)) {
			failed = decode_variant(value, data + at, length) != OK;
			at += length;
		}
		return value;
	}

	Reader(const Vector<uint8_t> &p_data, uint32_t p_position) :
			data(p_data.ptr()), size(p_data.size()), at(p_position) {}
};

String HEGDScriptData::get_script_key(const GDScript *p_script) {
	const GDScript *root = p_script;
	while (root->_owner) {
		root = root->_owner;
	}
	const int mark = root->source.rfind(BUILT_IN_MARK);
	return mark >= 0 ? root->source.substr(mark).strip_edges() : root->path;
}

String HEGDScriptData::get_class_key(const GDScript *p_script) {
	String key;
	while (p_script->_owner) {
		key = "::" + String(p_script->local_name) + key;
		p_script = p_script->_owner;
	}
	return key;
}

Error HEGDScriptData::load(const Vector<uint8_t> &p_data) {
	const CharString magic = String(MAGIC).utf8();
	ERR_FAIL_COND_V(p_data.size() < magic.length() || memcmp(p_data.ptr(), magic.get_data(), magic.length()) != 0, ERR_FILE_UNRECOGNIZED);
	Reader reader(p_data, magic.length());
	const uint32_t script_count = reader.get_count();
	for (uint32_t i = 0; i < script_count; i++) {
		const String script = reader.get_string();
		scripts[script].hash = reader.get_u32();
	}
	const uint32_t count = reader.get_count();
	for (uint32_t i = 0; i < count; i++) {
		const String script = reader.get_string();
		const String class_name = reader.get_string();
		const String function = reader.get_string();
		const uint32_t position = reader.get_u32();
		if (position >= uint32_t(p_data.size())) {
			clear();
			return ERR_FILE_CORRUPT;
		}
		functions[get_key(script, class_name, function)] = position;
	}
	if (reader.has_failed()) {
		clear();
		return ERR_FILE_CORRUPT;
	}
	data = p_data;
	return OK;
}

void HEGDScriptData::clear() {
	data.clear();
	functions.clear();
	scripts.clear();
}

bool HEGDScriptData::_read_value(Reader &r_reader, GDScript *p_root, Variant &r_value) {
	switch (r_reader.get_u32()) {
		case VALUE_PLAIN: {
			r_value = r_reader.get_plain();
		} break;
		case VALUE_ARRAY: {
			const bool read_only = r_reader.get_u32();
			const int type = r_reader.get_int();
			const StringName native = r_reader.get_string();
			Variant script;
			if (!_read_value(r_reader, p_root, script)) {
				return false;
			}
			Array array;
			if (type != Variant::NIL) {
				array.set_typed(type, native, script);
			}
			const uint32_t count = r_reader.get_count();
			for (uint32_t i = 0; i < count; i++) {
				Variant element;
				if (!_read_value(r_reader, p_root, element)) {
					return false;
				}
				array.push_back(element);
			}
			if (read_only) {
				array.make_read_only();
			}
			r_value = array;
		} break;
		case VALUE_DICTIONARY: {
			const bool read_only = r_reader.get_u32();
			int types[2];
			StringName natives[2];
			Variant type_scripts[2];
			for (int i = 0; i < 2; i++) {
				types[i] = r_reader.get_int();
				natives[i] = r_reader.get_string();
				if (!_read_value(r_reader, p_root, type_scripts[i])) {
					return false;
				}
			}
			Dictionary dictionary;
			if (types[0] != Variant::NIL || types[1] != Variant::NIL) {
				dictionary.set_typed(types[0], natives[0], type_scripts[0], types[1], natives[1], type_scripts[1]);
			}
			const uint32_t count = r_reader.get_count();
			for (uint32_t i = 0; i < count; i++) {
				Variant key;
				Variant value;
				if (!_read_value(r_reader, p_root, key) || !_read_value(r_reader, p_root, value)) {
					return false;
				}
				dictionary[key] = value;
			}
			if (read_only) {
				dictionary.make_read_only();
			}
			r_value = dictionary;
		} break;
		case VALUE_NATIVE_CLASS:
		case VALUE_GLOBAL: {
			const StringName name = r_reader.get_string();
			const int *index = GDScriptLanguage::get_singleton()->get_global_map().getptr(name);
			ERR_FAIL_NULL_V_MSG(index, false, vformat("The class or singleton \"%s\" doesn't exist in this build of the engine.", name));
			r_value = GDScriptLanguage::get_singleton()->get_global_array()[*index];
		} break;
		case VALUE_SCRIPT: {
			const String path = r_reader.get_string();
			const String class_name = r_reader.get_string();
			Ref<GDScript> script;
			if (path.is_empty()) {
				script = Ref<GDScript>(p_root);
			} else {
				Error err = OK;
				script = GDScriptCache::get_shallow_script(path, err, p_root->path);
				ERR_FAIL_COND_V_MSG(err != OK || script.is_null(), false, vformat("Can't load the script \"%s\".", path));
			}
			for (const String &name : class_name.split("::", false)) {
				const Ref<GDScript> *subclass = script->subclasses.getptr(name);
				ERR_FAIL_NULL_V_MSG(subclass, false, vformat("Can't find the class \"%s\" in \"%s\".", name, path));
				script = *subclass;
			}
			r_value = script;
		} break;
		case VALUE_RESOURCE: {
			const String path = r_reader.get_string();
			Error err = OK;
			Ref<Resource> resource = ResourceLoader::load(path, String(), ResourceFormatLoader::CACHE_MODE_REUSE, &err);
			if (err == ERR_BUSY) {
				resource = ResourceLoader::ensure_resource_ref_override_for_outer_load(path, ResourceLoader::get_resource_type(path));
			}
			ERR_FAIL_COND_V_MSG(resource.is_null(), false, vformat("Can't load \"%s\".", path));
			r_value = resource;
		} break;
		case VALUE_UTILITY_FUNCTION: {
			r_value = Callable(memnew(GDScriptUtilityCallable(r_reader.get_string())));
		} break;
		case VALUE_METHOD: {
			Variant object;
			if (!_read_value(r_reader, p_root, object)) {
				return false;
			}
			r_value = Callable(object.operator Object *(), r_reader.get_string());
		} break;
		case VALUE_NULL_OBJECT: {
			r_value = Variant(static_cast<Object *>(nullptr));
		} break;
		default:
			return false;
	}
	return !r_reader.has_failed();
}

bool HEGDScriptData::_read_type(Reader &r_reader, GDScript *p_root, GDScriptDataType &r_type) {
	r_type.kind = GDScriptDataType::Kind(r_reader.get_u32());
	r_type.builtin_type = Variant::Type(r_reader.get_u32());
	r_type.native_type = r_reader.get_string();
	const bool is_reference = r_reader.get_u32();
	Variant script;
	if (r_type.kind > GDScriptDataType::GDSCRIPT || r_type.builtin_type >= Variant::VARIANT_MAX || !_read_value(r_reader, p_root, script)) {
		return false;
	}
	r_type.script_type = Object::cast_to<Script>(script.operator Object *());
	if (is_reference) {
		r_type.script_type_ref = Ref<Script>(r_type.script_type);
	}
	const uint32_t count = r_reader.get_count();
	for (uint32_t i = 0; i < count; i++) {
		GDScriptDataType element;
		if (!_read_type(r_reader, p_root, element)) {
			return false;
		}
		r_type.set_container_element_type(i, element);
	}
	return !r_reader.has_failed();
}

bool HEGDScriptData::_read_tables(Reader &r_reader, GDScript *p_root, GDScriptFunction *p_function, LocalVector<Restored> &r_restored) {
	const auto is_type = [](int p_type) { return p_type >= 0 && p_type < Variant::VARIANT_MAX; };

	Restored self;
	self.function = p_function;
	for (uint64_t &hash : self.key.hash) {
		hash = r_reader.get_u32();
		hash |= uint64_t(r_reader.get_u32()) << 32;
	}
	r_restored.push_back(self);

	p_function->_initial_line = r_reader.get_int();
	p_function->_stack_size = r_reader.get_int();
	p_function->_instruction_args_size = r_reader.get_int();

	p_function->temporary_slots.clear();
	for (uint32_t i = r_reader.get_count(); i > 0; i--) {
		const int slot = r_reader.get_int();
		const int type = r_reader.get_int();
		if (!is_type(type) || slot < 0 || slot >= p_function->_stack_size) {
			return false;
		}
		p_function->temporary_slots.push_back(Pair<int, Variant::Type>(slot, Variant::Type(type)));
	}

	p_function->default_arguments.clear();
	for (uint32_t i = r_reader.get_count(); i > 0; i--) {
		p_function->default_arguments.push_back(r_reader.get_int());
	}
	p_function->_default_arg_count = MAX(0, p_function->default_arguments.size() - 1);
	p_function->_default_arg_ptr = p_function->default_arguments.ptr();

	p_function->code.clear();
	p_function->code.resize(r_reader.get_count());
	p_function->_code_ptr = p_function->code.ptrw();
	p_function->_code_size = p_function->code.size();
	for (int i = 0; i < p_function->_code_size; i++) {
		p_function->_code_ptr[i] = r_reader.get_int();
	}

	// The position of the globals depends on the classes of the engine.
	for (uint32_t i = r_reader.get_count(); i > 0; i--) {
		const int position = r_reader.get_int();
		const StringName name = r_reader.get_string();
		const int *index = GDScriptLanguage::get_singleton()->get_global_map().getptr(name);
		if (position < 0 || position >= p_function->_code_size) {
			return false;
		}
		ERR_FAIL_NULL_V_MSG(index, false, vformat("The global \"%s\" doesn't exist.", name));
		p_function->_code_ptr[position] = *index;
	}

	p_function->constants.clear();
	p_function->constant_map.clear();
	for (uint32_t i = r_reader.get_count(); i > 0; i--) {
		Variant value;
		if (!_read_value(r_reader, p_root, value)) {
			return false;
		}
		p_function->constants.push_back(value);
	}
	p_function->_constant_count = p_function->constants.size();
	p_function->_constants_ptr = p_function->constants.ptrw();

	p_function->global_names.clear();
	for (uint32_t i = r_reader.get_count(); i > 0; i--) {
		p_function->global_names.push_back(r_reader.get_string());
	}
	p_function->_global_names_count = p_function->global_names.size();
	p_function->_global_names_ptr = p_function->global_names.ptr();

#define READ_TABLE(m_table, m_value) \
	p_function->m_table.clear(); \
	for (uint32_t i = r_reader.get_count(); i > 0; i--) { \
		const auto value = m_value; \
		if (!value) { \
			return false; \
		} \
		p_function->m_table.push_back(value); \
	} \
	p_function->_##m_table##_count = p_function->m_table.size(); \
	p_function->_##m_table##_ptr = p_function->m_table.ptr()

	const auto read_operator = [&]() -> Variant::ValidatedOperatorEvaluator {
		const int op = r_reader.get_int();
		const int left = r_reader.get_int();
		const int right = r_reader.get_int();
		return op >= 0 && op < Variant::OP_MAX && is_type(left) && is_type(right) ? Variant::get_validated_operator_evaluator(Variant::Operator(op), Variant::Type(left), Variant::Type(right)) : nullptr;
	};
	READ_TABLE(operator_funcs, read_operator());

	int type = 0;
	StringName name;
	const auto read_type = [&]() {
		type = r_reader.get_int();
		return is_type(type);
	};
	const auto read_type_and_name = [&]() {
		type = r_reader.get_int();
		name = r_reader.get_string();
		return is_type(type);
	};
	READ_TABLE(setters, (read_type_and_name() ? Variant::get_member_validated_setter(Variant::Type(type), name) : nullptr));
	READ_TABLE(getters, (read_type_and_name() ? Variant::get_member_validated_getter(Variant::Type(type), name) : nullptr));
	READ_TABLE(keyed_setters, (read_type() ? Variant::get_member_validated_keyed_setter(Variant::Type(type)) : nullptr));
	READ_TABLE(keyed_getters, (read_type() ? Variant::get_member_validated_keyed_getter(Variant::Type(type)) : nullptr));
	READ_TABLE(indexed_setters, (read_type() ? Variant::get_member_validated_indexed_setter(Variant::Type(type)) : nullptr));
	READ_TABLE(indexed_getters, (read_type() ? Variant::get_member_validated_indexed_getter(Variant::Type(type)) : nullptr));
	READ_TABLE(builtin_methods, (read_type_and_name() && Variant::has_builtin_method(Variant::Type(type), name) ? Variant::get_validated_builtin_method(Variant::Type(type), name) : nullptr));
	const auto read_constructor = [&]() -> Variant::ValidatedConstructor {
		const bool valid = read_type();
		const int index = r_reader.get_int();
		return valid && index >= 0 && index < Variant::get_constructor_count(Variant::Type(type)) ? Variant::get_validated_constructor(Variant::Type(type), index) : nullptr;
	};
	READ_TABLE(constructors, read_constructor());
	READ_TABLE(utilities, Variant::get_validated_utility_function(r_reader.get_string()));
	READ_TABLE(gds_utilities, GDScriptUtilityFunctions::get_function(r_reader.get_string()));
	const auto read_method = [&]() -> const MethodBind * {
		const StringName class_name = r_reader.get_string();
		const StringName method_name = r_reader.get_string();
		const MethodBind *method = ClassDB::get_method(class_name, method_name);
		ERR_FAIL_NULL_V_MSG(method, nullptr, vformat("The method \"%s.%s\" doesn't exist in this build of the engine.", class_name, method_name));
		return method;
	};
	READ_TABLE(methods, read_method());
#undef READ_TABLE

	for (GDScriptFunction *lambda : p_function->lambdas) {
		p_function->_script->lambda_info.erase(lambda);
		lambda->name = StringName(); // Functions remove the method with their name from the script.
		memdelete(lambda);
	}
	p_function->lambdas.clear();
	for (uint32_t i = r_reader.get_count(); i > 0; i--) {
		GDScriptFunction *lambda = memnew(GDScriptFunction);
		lambda->_script = p_function->_script;
		lambda->source = p_function->source;
		p_function->lambdas.push_back(lambda);
		lambda->name = r_reader.get_string();
#ifdef DEBUG_ENABLED
		lambda->func_cname = (String(lambda->source) + " - " + String(lambda->name)).utf8();
		lambda->_func_cname = lambda->func_cname.get_data();
#endif
		GDScript::LambdaInfo info;
		info.capture_count = r_reader.get_int();
		info.use_self = r_reader.get_u32();
		lambda->_static = r_reader.get_u32();
		lambda->_vararg_index = r_reader.get_int();
		lambda->_argument_count = r_reader.get_count();
		for (int j = 0; j < lambda->_argument_count; j++) {
			GDScriptDataType argument;
			if (!_read_type(r_reader, p_root, argument)) {
				return false;
			}
			lambda->argument_types.push_back(argument);
		}
		Variant method;
		if (!_read_type(r_reader, p_root, lambda->return_type) || !_read_value(r_reader, p_root, method)) {
			return false;
		}
		lambda->method_info = MethodInfo::from_dict(method);
		p_function->_script->lambda_info.insert(lambda, info);
		if (!_read_tables(r_reader, p_root, lambda, r_restored)) {
			return false;
		}
	}
	p_function->_lambdas_count = p_function->lambdas.size();
	p_function->_lambdas_ptr = p_function->lambdas.ptrw();
	return !r_reader.has_failed();
}

bool HEGDScriptData::_is_exported_script(Source &r_source, const GDScript *p_root) {
	if (r_source.hash == 0) {
		return true;
	}
	MutexLock lock(mutex);
	const Vector<uint8_t> &tokens = p_root->binary_tokens;
	if (r_source.checked_script != p_root->get_instance_id() || r_source.checked_tokens != tokens.ptr()) {
		r_source.checked_script = p_root->get_instance_id();
		r_source.checked_tokens = tokens.ptr();
		r_source.matches = get_tokens_hash(tokens) == r_source.hash;
	}
	return r_source.matches;
}

bool HEGDScriptData::restore(GDScriptFunction *p_function, LocalVector<Restored> &r_restored) {
	const String script = get_script_key(p_function->_script);
	Source *source = scripts.getptr(script);
	if (!source || !_is_exported_script(*source, p_function->_script->get_root_script())) {
		return false;
	}
	const uint32_t *position = functions.getptr(get_key(script, get_class_key(p_function->_script), p_function->name));
#ifdef TESTS_ENABLED
	if (!position) {
		return false; // Tests use the whole scripts, so their lambdas are compiled too.
	}
#endif
	ERR_FAIL_NULL_V_MSG(position, true, vformat("There is no native code for \"%s\" in \"%s\".", p_function->name, script));
	Reader reader(data, *position);
	LocalVector<Restored> restored;
	ERR_FAIL_COND_V_MSG(!_read_tables(reader, p_function->_script->get_root_script(), p_function, restored), true, vformat("Can't load the native code for \"%s\" in \"%s\".", p_function->name, script));
	r_restored = restored;
	return true;
}
