/**************************************************************************/
/*  he_native_ops.cpp                                                     */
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

#include "gdscript.h"
#include "gdscript_function.h"
#include "gdscript_helper.h"
#include "gdscript_lambda_callable.h"
#include "he_native.h"

#include "core/object/class_db.h"
#include "core/os/os.h"
#include "core/variant/variant_internal.h"
#include "scene/scene_string_names.h"

// What the instructions do outside of the VM. They have to be kept like the ones in `gdscript_vm.cpp`, but
// instead of making errors they use `VM_GOES_ON`, with the operands as they were, so that the VM can do them
// again. If the error comes from code of the user, like a `_set()` that returns `false`, that code runs twice.

#define OPERATION(m_name) static int32_t m_name(Context *c, int32_t p_ip, uint8_t **p_operands)
#define VALUE(m_index) (reinterpret_cast<Variant *>(p_operands[m_index]))
#define ARGUMENTS (const_cast<const Variant **>(reinterpret_cast<Variant **>(p_operands)))
#define CODE(m_offset) (c->pools->code[p_ip + (m_offset)])
#define EXTRA(m_offset) CODE(1 + CODE(1) + (m_offset)) // After a list of addresses.
#define NAME(m_index) (c->function->_global_names_ptr[m_index])
#define VM_GOES_ON \
	{ \
		c->ip = p_ip; \
		return HEGDScriptNative::RESULT_VM; \
	}
#define NEXT return HEGDScriptNative::RESULT_NEXT
#define JUMP return HEGDScriptNative::RESULT_JUMP
#define FINISHED return HEGDScriptNative::RESULT_FINISHED

#ifdef DEBUG_ENABLED
#define DONE_WITH_ERROR(m_text) \
	{ \
		c->error = m_text; \
		return HEGDScriptNative::RESULT_ERROR; \
	}

#define METHOD_CALL_STARTS const uint64_t start_time = start_method_call()
#define METHOD_CALL_ENDS end_method_call(c, start_time, method)
#else
#define METHOD_CALL_STARTS
#define METHOD_CALL_ENDS
#endif

struct HEGDScriptNativeOperations {
	using Context = HEGDScriptNative::Context;
	using F = GDScriptFunction;

#ifdef DEBUG_ENABLED
	// Zero if native calls are not profiled.
	static _FORCE_INLINE_ uint64_t start_method_call() {
		const GDScriptLanguage *language = GDScriptLanguage::get_singleton();
		return unlikely(language->profiling && language->profile_native_calls) ? OS::get_singleton()->get_ticks_usec() : 0;
	}

	static void end_method_call(Context *c, uint64_t p_start, const MethodBind *p_method) {
		if (likely(p_start == 0)) {
			return;
		}
		const uint64_t time = OS::get_singleton()->get_ticks_usec() - p_start;
		c->function->_profile_native_call(time, p_method->get_name(), p_method->get_instance_class());
		c->call_time += time;
	}

	static void end_call(Context *c, uint64_t p_start, const Variant *p_base, const StringName &p_name) {
		const uint64_t time = OS::get_singleton()->get_ticks_usec() - p_start;
		c->call_time += time;
		const Object *object = GDScriptLanguage::get_singleton()->profile_native_calls ? p_base->get_validated_object() : nullptr;
		if (!object || p_name == CoreStringName(call)) {
			return;
		}
		const StringName &class_name = object->get_class_name();
		if (!(p_name == SNAME("new") && class_name == GDScript::get_class_static()) && ClassDB::has_method(class_name, p_name, false)) {
			c->function->_profile_native_call(time, p_name, class_name);
		}
	}
#endif

	// The VM checks if the object was freed to use its properties, but in release builds not to call its methods.
	template <bool VALIDATED>
	static _FORCE_INLINE_ GDScriptInstance *get_instance(const Context *c, const Variant *p_value) {
		if (p_value == reinterpret_cast<const Variant *>(c->memory[0]) + F::ADDR_STACK_SELF) {
			return c->instance;
		}
		if (p_value->get_type() != Variant::OBJECT) {
			return nullptr;
		}
		Object *object = VALIDATED ? p_value->get_validated_object() : const_cast<Object *>(*VariantInternal::get_object(p_value));
		ScriptInstance *instance = object ? object->get_script_instance() : nullptr;
		if (!instance || instance->get_language() != GDScriptLanguage::get_singleton() || instance->is_placeholder()) {
			return nullptr;
		}
		return static_cast<GDScriptInstance *>(instance);
	}

	static bool is_script(Object *p_object, const Script *p_script) {
		ScriptInstance *instance = p_object->get_script_instance();
		if (!instance) {
			return false;
		}
		Script *script = instance->get_script();
		while (script) {
			if (script == p_script) {
				return true;
			}
			script = script->get_base_script().ptr();
		}
		return false;
	}

	static bool is_array(const Array &p_array, int p_type, const StringName &p_native, const Variant &p_script) {
		return p_array.get_typed_builtin() == uint32_t(p_type) && p_array.get_typed_class_name() == p_native && p_array.get_typed_script() == p_script;
	}

	static bool is_dictionary(const Dictionary &p_dictionary, int p_key_type, const StringName &p_key_native, const Variant &p_key_script, int p_value_type, const StringName &p_value_native, const Variant &p_value_script) {
		return p_dictionary.get_typed_key_builtin() == uint32_t(p_key_type) && p_dictionary.get_typed_key_class_name() == p_key_native && p_dictionary.get_typed_key_script() == p_key_script &&
				p_dictionary.get_typed_value_builtin() == uint32_t(p_value_type) && p_dictionary.get_typed_value_class_name() == p_value_native && p_dictionary.get_typed_value_script() == p_value_script;
	}

	OPERATION(evaluate) {
		bool valid = false;
		Variant result;
		const Variant::Operator op = Variant::Operator(CODE(4));
		Variant::evaluate(op, *VALUE(0), *VALUE(1), result, valid);
#ifdef DEBUG_ENABLED
		if (!valid) {
			VM_GOES_ON;
		}
#else
		// Types without the operator give null, like in the VM once it has cached other types.
		const Variant::Type left = VALUE(0)->get_type();
		const Variant::Type right = VALUE(1)->get_type();
		const Variant::ValidatedOperatorEvaluator evaluator = valid ? nullptr : Variant::get_validated_operator_evaluator(op, left, right);
		if (evaluator) {
			if (op == Variant::OP_DIVIDE || (op == Variant::OP_MODULE && left != Variant::STRING && left != Variant::STRING_NAME)) {
				VM_GOES_ON; // By zero, which would crash.
			}
			// The VM ignores the error, for example in the format of a string.
			VariantInternal::initialize(&result, Variant::get_operator_return_type(op, left, right));
			evaluator(VALUE(0), VALUE(1), &result);
		}
#endif
		*VALUE(2) = std::move(result);
		NEXT;
	}

	OPERATION(type_test_array) {
		const Variant *value = VALUE(1);
		*VALUE(0) = value->get_type() == Variant::ARRAY && is_array(*VariantInternal::get_array(value), CODE(4), NAME(CODE(5)), *VALUE(2));
		NEXT;
	}

	OPERATION(type_test_dictionary) {
		const Variant *value = VALUE(1);
		*VALUE(0) = value->get_type() == Variant::DICTIONARY &&
				is_dictionary(*VariantInternal::get_dictionary(value), CODE(5), NAME(CODE(6)), *VALUE(2), CODE(7), NAME(CODE(8)), *VALUE(3));
		NEXT;
	}

	OPERATION(type_test_native) {
		bool freed = false;
		Object *object = VALUE(1)->get_validated_object_with_check(freed);
		if (freed) {
			VM_GOES_ON;
		}
		*VALUE(0) = object && object->is_class(NAME(CODE(3)));
		NEXT;
	}

	OPERATION(type_test_script) {
		Script *script = Object::cast_to<Script>(VALUE(2)->operator Object *());
		bool freed = false;
		Object *object = VALUE(1)->get_validated_object_with_check(freed);
		if (freed || !script) {
			VM_GOES_ON;
		}
		*VALUE(0) = object && is_script(object, script);
		NEXT;
	}

	OPERATION(set_keyed) {
		bool valid = false;
		VALUE(0)->set(*VALUE(1), *VALUE(2), &valid);
#ifdef DEBUG_ENABLED
		if (!valid) {
			VM_GOES_ON;
		}
#endif
		NEXT;
	}

	OPERATION(get_keyed) {
		bool valid = false;
		Variant result = VALUE(0)->get(*VALUE(1), &valid);
#ifdef DEBUG_ENABLED
		if (!valid) {
			VM_GOES_ON;
		}
#endif
		*VALUE(2) = std::move(result);
		NEXT;
	}

	OPERATION(set_keyed_validated) {
		bool valid = false;
		c->function->_keyed_setters_ptr[CODE(4)](VALUE(0), VALUE(1), VALUE(2), &valid);
#ifdef DEBUG_ENABLED
		if (!valid) {
			VM_GOES_ON;
		}
#endif
		NEXT;
	}

	OPERATION(get_keyed_validated) {
		bool valid = false;
#ifdef DEBUG_ENABLED
		Variant result;
		c->function->_keyed_getters_ptr[CODE(4)](VALUE(0), VALUE(1), &result, &valid);
		if (!valid) {
			VM_GOES_ON;
		}
		*VALUE(2) = std::move(result);
#else
		c->function->_keyed_getters_ptr[CODE(4)](VALUE(0), VALUE(1), VALUE(2), &valid);
#endif
		NEXT;
	}

	OPERATION(set_named) {
		const StringName &name = NAME(CODE(3));
		const Variant *value = VALUE(1);
		GDScriptInstance *instance = get_instance<true>(c, VALUE(0));
		if (instance) {
			const GDScript::MemberInfo *member = instance->script->member_indices.getptr(name);
			if (member && !member->setter) {
				const GDScriptDataType &type = member->data_type;
				if (!type.has_type() || (type.kind == GDScriptDataType::BUILTIN && !type.has_container_element_types() && type.builtin_type == value->get_type())) {
					instance->members[member->index] = *value;
					NEXT;
				}
			}
		}
		bool valid = false;
		VALUE(0)->set_named(name, *value, valid);
#ifdef DEBUG_ENABLED
		if (!valid) {
			VM_GOES_ON;
		}
#endif
		NEXT;
	}

	OPERATION(get_named) {
		const StringName &name = NAME(CODE(3));
		const GDScriptInstance *instance = get_instance<true>(c, VALUE(0));
		if (instance) {
			const GDScript::MemberInfo *member = instance->script->member_indices.getptr(name);
			if (member && !member->getter) {
				// A copy, since the instance can go away with the value that is replaced.
				Variant result = instance->members[member->index];
				*VALUE(1) = std::move(result);
				NEXT;
			}
		}
		bool valid = false;
		Variant result = VALUE(0)->get_named(name, valid);
#ifdef DEBUG_ENABLED
		if (!valid) {
			VM_GOES_ON;
		}
#endif
		*VALUE(1) = std::move(result);
		NEXT;
	}

	OPERATION(set_member) {
		bool valid = false;
		const bool ok = ClassDB::set_property(c->instance->owner, NAME(CODE(2)), *VALUE(0), &valid);
#ifdef DEBUG_ENABLED
		if (!ok || !valid) {
			VM_GOES_ON;
		}
#else
		(void)ok;
#endif
		NEXT;
	}

	OPERATION(get_member) {
		const bool ok = ClassDB::get_property(c->instance->owner, NAME(CODE(2)), *VALUE(0));
#ifdef DEBUG_ENABLED
		if (!ok) {
			VM_GOES_ON;
		}
#else
		(void)ok;
#endif
		NEXT;
	}

	OPERATION(set_static_variable) {
		GDScript *script = Object::cast_to<GDScript>(VALUE(1)->operator Object *());
		const int index = CODE(3);
		if (!script || index < 0 || index >= script->static_variables.size()) {
			VM_GOES_ON;
		}
		script->static_variables.write[index] = *VALUE(0);
		NEXT;
	}

	OPERATION(get_static_variable) {
		GDScript *script = Object::cast_to<GDScript>(VALUE(1)->operator Object *());
		const int index = CODE(3);
		if (!script || index < 0 || index >= script->static_variables.size()) {
			VM_GOES_ON;
		}
		*VALUE(0) = script->static_variables[index];
		NEXT;
	}

	OPERATION(assign_typed_builtin) {
		const Variant::Type type = Variant::Type(CODE(3));
		const Variant *source = VALUE(1);
		if (source->get_type() == type) {
			*VALUE(0) = *source;
			NEXT;
		}
#ifdef DEBUG_ENABLED
		if (!Variant::can_convert_strict(source->get_type(), type)) {
			VM_GOES_ON;
		}
#endif
		Callable::CallError error;
		Variant::construct(type, *VALUE(0), &source, 1, error);
		NEXT;
	}

	OPERATION(assign_typed_array) {
		const Variant *source = VALUE(1);
		if (source->get_type() != Variant::ARRAY || !is_array(*VariantInternal::get_array(source), CODE(4), NAME(CODE(5)), *VALUE(2))) {
			VM_GOES_ON;
		}
		*VALUE(0) = *source;
		NEXT;
	}

	OPERATION(assign_typed_dictionary) {
		const Variant *source = VALUE(1);
		if (source->get_type() != Variant::DICTIONARY ||
				!is_dictionary(*VariantInternal::get_dictionary(source), CODE(5), NAME(CODE(6)), *VALUE(2), CODE(7), NAME(CODE(8)), *VALUE(3))) {
			VM_GOES_ON;
		}
		*VALUE(0) = *source;
		NEXT;
	}

#ifdef DEBUG_ENABLED
	static bool can_assign_object(const Variant *p_value, const Variant *p_type) {
		if (p_value->get_type() == Variant::NIL) {
			return true;
		}
		if (p_value->get_type() != Variant::OBJECT) {
			return false;
		}
		bool freed = false;
		Object *object = p_value->get_validated_object_with_check(freed);
		if (!object) {
			return !freed;
		}
		Object *type = p_type->operator Object *();
		const GDScriptNativeClass *native = Object::cast_to<GDScriptNativeClass>(type);
		if (native) {
			return object->is_class(native->get_name());
		}
		const Script *script = Object::cast_to<Script>(type);
		return script && is_script(object, script);
	}
#endif

	OPERATION(assign_typed_object) {
#ifdef DEBUG_ENABLED
		if (!can_assign_object(VALUE(1), VALUE(2))) {
			VM_GOES_ON;
		}
#endif
		*VALUE(0) = *VALUE(1);
		NEXT;
	}

	OPERATION(cast_to_builtin) {
		const Variant *source = VALUE(0);
#ifdef DEBUG_ENABLED
		if (source->operator Object *() && !source->get_validated_object()) {
			VM_GOES_ON;
		}
		Callable::CallError error;
		Variant result;
		Variant::construct(Variant::Type(CODE(3)), result, &source, 1, error);
		if (error.error != Callable::CallError::CALL_OK) {
			VM_GOES_ON;
		}
		*VALUE(1) = std::move(result);
#else
		// If it fails the target has to keep its type, since it can be a typed temporary.
		Callable::CallError error;
		Variant::construct(Variant::Type(CODE(3)), *VALUE(1), &source, 1, error);
#endif
		NEXT;
	}

	OPERATION(cast_to_object) {
		const Variant *source = VALUE(0);
#ifdef DEBUG_ENABLED
		if (source->get_type() != Variant::OBJECT && source->get_type() != Variant::NIL) {
			VM_GOES_ON;
		}
		if (source->operator Object *() && !source->get_validated_object()) {
			VM_GOES_ON;
		}
#endif
		Object *object = source->operator Object *();
		Object *type = VALUE(2)->operator Object *();
		bool valid = false;
		if (CODE(0) == F::OPCODE_CAST_TO_NATIVE) {
			const GDScriptNativeClass *native = Object::cast_to<GDScriptNativeClass>(type);
			if (!native) {
				VM_GOES_ON;
			}
			valid = !object || object->is_class(native->get_name());
		} else {
			const Script *script = Object::cast_to<Script>(type);
			if (!script) {
				VM_GOES_ON;
			}
			valid = object && is_script(object, script);
		}
		if (valid) {
			*VALUE(1) = *source;
		} else {
			*VALUE(1) = Variant();
		}
		NEXT;
	}

	OPERATION(construct) {
		const int count = EXTRA(1);
		Callable::CallError error;
#ifdef DEBUG_ENABLED
		Variant result;
		Variant::construct(Variant::Type(EXTRA(2)), result, ARGUMENTS, count, error);
		if (error.error != Callable::CallError::CALL_OK) {
			VM_GOES_ON;
		}
		*VALUE(count) = std::move(result);
#else
		// See `cast_to_builtin`.
		Variant::construct(Variant::Type(EXTRA(2)), *VALUE(count), ARGUMENTS, count, error);
#endif
		NEXT;
	}

	static _FORCE_INLINE_ void replace(Variant *r_target, const Variant &p_value) {
		*r_target = Variant(); // Clears the type of a previous container.
		*r_target = p_value;
	}

	OPERATION(construct_array) {
		const int count = EXTRA(1);
		Array array;
		array.resize(count);
		for (int i = 0; i < count; i++) {
			array[i] = *VALUE(i);
		}
		replace(VALUE(count), array);
		NEXT;
	}

	OPERATION(construct_typed_array) {
		const int count = EXTRA(1);
		Array array;
		array.set_typed(EXTRA(2), NAME(EXTRA(3)), *VALUE(count + 1));
		array.resize(count);
		for (int i = 0; i < count; i++) {
			array.set(i, *VALUE(i));
		}
		replace(VALUE(count), array);
		NEXT;
	}

	OPERATION(construct_dictionary) {
		const int count = EXTRA(1);
		Dictionary dictionary;
		dictionary.reserve(count);
		for (int i = 0; i < count; i++) {
			dictionary[*VALUE(i * 2)] = *VALUE(i * 2 + 1);
		}
		replace(VALUE(count * 2), dictionary);
		NEXT;
	}

	OPERATION(construct_typed_dictionary) {
		const int count = EXTRA(1);
		Dictionary dictionary;
		dictionary.set_typed(EXTRA(2), NAME(EXTRA(3)), *VALUE(count * 2 + 1), EXTRA(4), NAME(EXTRA(5)), *VALUE(count * 2 + 2));
		dictionary.reserve(count);
		for (int i = 0; i < count; i++) {
			dictionary.set(*VALUE(i * 2), *VALUE(i * 2 + 1));
		}
		replace(VALUE(count * 2), dictionary);
		NEXT;
	}

	OPERATION(call) {
		const int opcode = CODE(0);
		const int count = EXTRA(1);
		const StringName &name = NAME(EXTRA(2));
		Variant *base = VALUE(count);

		Callable::CallError error;
#ifndef DEBUG_ENABLED
		GDScriptInstance *instance = get_instance<false>(c, base);
		if (instance && name != SceneStringName(_ready) && name != CoreStringName(free_)) {
			const GDScript *script = instance->script.ptr();
			while (script) {
				if (likely(script->valid)) {
					GDScriptFunction *const *function = script->member_functions.getptr(name);
					if (function) {
						if (opcode == F::OPCODE_CALL) {
							(*function)->call(instance, ARGUMENTS, count, error);
						} else {
							Variant result = (*function)->call(instance, ARGUMENTS, count, error);
							*VALUE(count + 1) = std::move(result);
						}
						NEXT;
					}
				}
				script = script->base.ptr();
			}
		}
#endif

		Variant result;
#ifdef DEBUG_ENABLED
		const Variant::Type base_type = base->get_type();
		const bool profiling = GDScriptLanguage::get_singleton()->profiling;
		const uint64_t start_time = profiling ? OS::get_singleton()->get_ticks_usec() : 0;
#endif
		base->callp(name, ARGUMENTS, count, result, error);
#ifdef DEBUG_ENABLED
		if (unlikely(error.error != Callable::CallError::CALL_OK)) {
			VM_GOES_ON;
		}
		if (unlikely(profiling)) {
			end_call(c, start_time, base, name);
		}
#endif
		if (opcode == F::OPCODE_CALL) {
			NEXT;
		}
		Variant *target = VALUE(count + 1);
		*target = std::move(result);
#ifdef DEBUG_ENABLED
		if (target->get_type() == Variant::NIL) {
			bool returns = true;
			if (base_type != Variant::OBJECT) {
				returns = !Variant::has_builtin_method(base_type, name) || Variant::has_builtin_method_return_value(base_type, name);
			} else if (name == CoreStringName(free_)) {
				returns = false;
			} else {
				Object *object = base->get_validated_object();
				const MethodBind *method = object ? ClassDB::get_method(object->get_class_name(), name) : nullptr;
				returns = !method || method->has_return();
			}
			if (!returns) {
				DONE_WITH_ERROR(R"(Trying to get a return value of a method that returns "void")");
			}
		} else if (opcode != F::OPCODE_CALL_ASYNC && target->get_type() == Variant::OBJECT) {
			Object *object = target->get_validated_object();
			if (object && object->is_class_ptr(GDScriptFunctionState::get_class_ptr_static())) {
				DONE_WITH_ERROR(R"(Trying to call an async function without "await".)");
			}
		}
#endif
		NEXT;
	}

#ifdef DEBUG_ENABLED
#define GET_CALL_OBJECT(m_value) \
	Object *object = m_value->get_validated_object(); \
	if (!object) { \
		VM_GOES_ON; \
	}
#else
#define GET_CALL_OBJECT(m_value) Object *object = m_value->operator Object *();
#endif

	OPERATION(call_method_bind) {
		const int count = EXTRA(1);
		const MethodBind *method = c->function->_methods_ptr[EXTRA(2)];
		GET_CALL_OBJECT(VALUE(count));
		METHOD_CALL_STARTS;
		Callable::CallError error;
		Variant result = method->call(object, ARGUMENTS, count, error);
#ifdef DEBUG_ENABLED
		if (error.error != Callable::CallError::CALL_OK) {
			VM_GOES_ON;
		}
#endif
		METHOD_CALL_ENDS;
		if (CODE(0) == F::OPCODE_CALL_METHOD_BIND_RET) {
			*VALUE(count + 1) = std::move(result);
		}
		NEXT;
	}

	OPERATION(call_method_bind_validated) {
		const int count = EXTRA(1);
		const MethodBind *method = c->function->_methods_ptr[EXTRA(2)];
		GET_CALL_OBJECT(VALUE(count));
		METHOD_CALL_STARTS;
		Variant *result = VALUE(count + 1);
		if (CODE(0) == F::OPCODE_CALL_METHOD_BIND_VALIDATED_NO_RETURN) {
			VariantInternal::initialize(result, Variant::NIL);
			result = nullptr;
		}
		method->validated_call(object, ARGUMENTS, result);
		METHOD_CALL_ENDS;
		NEXT;
	}

	OPERATION(call_builtin_static) {
		const int count = EXTRA(3);
		Callable::CallError error;
		Variant::call_static(Variant::Type(EXTRA(1)), NAME(EXTRA(2)), ARGUMENTS, count, *VALUE(count), error);
#ifdef DEBUG_ENABLED
		if (error.error != Callable::CallError::CALL_OK) {
			VM_GOES_ON;
		}
#endif
		NEXT;
	}

	OPERATION(call_native_static) {
		const int count = EXTRA(2);
		const MethodBind *method = c->function->_methods_ptr[EXTRA(1)];
		METHOD_CALL_STARTS;
		Callable::CallError error;
		Variant result = method->call(nullptr, ARGUMENTS, count, error);
		if (error.error != Callable::CallError::CALL_OK) {
			VM_GOES_ON;
		}
		METHOD_CALL_ENDS;
		*VALUE(count) = std::move(result);
		NEXT;
	}

	OPERATION(call_native_static_validated) {
		const int count = EXTRA(1);
		const MethodBind *method = c->function->_methods_ptr[EXTRA(2)];
		METHOD_CALL_STARTS;
		Variant *result = VALUE(count);
		if (CODE(0) == F::OPCODE_CALL_NATIVE_STATIC_VALIDATED_NO_RETURN) {
			VariantInternal::initialize(result, Variant::NIL);
			result = nullptr;
		}
		method->validated_call(nullptr, ARGUMENTS, result);
		METHOD_CALL_ENDS;
		NEXT;
	}

	OPERATION(call_utility) {
		const int count = EXTRA(1);
		Callable::CallError error;
		Variant::call_utility_function(NAME(EXTRA(2)), VALUE(count), ARGUMENTS, count, error);
#ifdef DEBUG_ENABLED
		if (error.error != Callable::CallError::CALL_OK) {
			VM_GOES_ON;
		}
#endif
		NEXT;
	}

	OPERATION(call_gdscript_utility) {
		const int count = EXTRA(1);
		Callable::CallError error;
		c->function->_gds_utilities_ptr[EXTRA(2)](VALUE(count), ARGUMENTS, count, error);
#ifdef DEBUG_ENABLED
		if (error.error != Callable::CallError::CALL_OK) {
			VM_GOES_ON;
		}
#endif
		NEXT;
	}

	OPERATION(call_self_base) {
		const int count = EXTRA(1);
		const StringName &name = NAME(EXTRA(2));
		Callable::CallError error;
		error.error = Callable::CallError::CALL_OK;

		const GDScript *script = c->function->_script;
		while (script->base.ptr()) {
			script = script->base.ptr();
			GDScriptFunction *const *function = script->member_functions.getptr(name);
			if (function) {
				Variant result = (*function)->call(c->instance, ARGUMENTS, count, error);
				if (error.error != Callable::CallError::CALL_OK) {
					VM_GOES_ON;
				}
				*VALUE(count) = std::move(result);
				NEXT;
			}
		}
		if (name == GDScriptLanguage::get_singleton()->strings._init) {
			NEXT;
		}
		const MethodBind *method = script->native.is_valid() ? ClassDB::get_method(script->native->get_name(), name) : nullptr;
		if (!method) {
			VM_GOES_ON;
		}
		Variant result = method->call(c->instance->owner, ARGUMENTS, count, error);
		if (error.error != Callable::CallError::CALL_OK) {
			VM_GOES_ON;
		}
		*VALUE(count) = std::move(result);
		NEXT;
	}

	static uint32_t get_stack_bytes(const GDScriptFunction *p_function) {
		return sizeof(Variant *) * F::FIXED_ADDRESSES_MAX + sizeof(Variant *) * p_function->_instruction_args_size + sizeof(Variant) * p_function->_stack_size;
	}

	OPERATION(await) {
		GDScriptFunction *function = c->function;
		Variant awaited = *VALUE(0);
		if (awaited.get_type() == Variant::OBJECT) {
			bool freed = false;
			Object *object = awaited.get_validated_object_with_check(freed);
			if (freed) {
				VM_GOES_ON;
			}
			if (object && object->is_class_ptr(GDScriptFunctionState::get_class_ptr_static())) {
				awaited = Signal(object, SNAME("completed"));
			}
		}
		if (awaited.get_type() != Variant::SIGNAL) {
			*VALUE(1) = std::move(awaited);
			JUMP;
		}
		Signal signal = awaited;

		Ref<GDScriptFunctionState> state = memnew(GDScriptFunctionState);
		state->function = function;
		state->state.stack.resize(get_stack_bytes(function));
		const Variant *stack = reinterpret_cast<const Variant *>(c->memory[0]);
		uint8_t *copy = state->state.stack.ptrw();
		// The first ones are special and are set again when it goes on.
		for (int i = F::FIXED_ADDRESSES_MAX; i < function->_stack_size; i++) {
			memnew_placement(copy + sizeof(Variant) * i, Variant(stack[i]));
		}
		state->state.stack_size = function->_stack_size;
		state->state.ip = p_ip + 2;
		state->state.line = c->line;
		state->state.script = function->_script;
		{
			MutexLock lock(GDScriptLanguage::get_singleton()->mutex);
			function->_script->pending_func_states.add(&state->scripts_list);
			state->state.instance = c->instance;
			if (c->instance) {
				c->instance->pending_func_states.add(&state->instances_list);
			}
		}
#ifdef DEBUG_ENABLED
		state->state.function_name = function->name;
		state->state.script_path = function->_script->get_script_path();
#endif
		state->state.defarg = c->default_argument;
		if (c->state) {
			state->state.completed = static_cast<F::CallState *>(c->state)->completed;
		} else {
			state->state.completed = Signal(state.ptr(), SNAME("completed"));
		}

		*static_cast<Variant *>(c->result) = state;
		const Error error = signal.connect(Callable(state.ptr(), "_signal_callback").bind(*static_cast<Variant *>(c->result)), Object::CONNECT_ONE_SHOT);
		if (error != OK) {
			VM_GOES_ON;
		}
		c->awaited = true;
		FINISHED;
	}

	OPERATION(await_resume) {
		*VALUE(0) = static_cast<F::CallState *>(c->state)->result;
		NEXT;
	}

	OPERATION(create_lambda) {
		const int count = EXTRA(1);
		GDScriptFunction *lambda = c->function->_lambdas_ptr[EXTRA(2)];
		Vector<Variant> captures;
		captures.resize(count);
		for (int i = 0; i < count; i++) {
			captures.write[i] = *VALUE(i);
		}
		CallableCustom *callable = nullptr;
		if (CODE(0) == F::OPCODE_CREATE_LAMBDA) {
			callable = memnew(GDScriptLambdaCallable(Ref<GDScript>(c->script), lambda, captures));
		} else if (!c->instance) {
			VM_GOES_ON;
		} else if (c->instance->owner->is_ref_counted()) {
			callable = memnew(GDScriptLambdaSelfCallable(Ref<RefCounted>(static_cast<RefCounted *>(c->instance->owner)), lambda, captures));
		} else {
			callable = memnew(GDScriptLambdaSelfCallable(c->instance->owner, lambda, captures));
		}
		*VALUE(count) = Callable(callable);
		NEXT;
	}

	OPERATION(jump_if_shared) {
		if (VALUE(0)->is_shared()) {
			JUMP;
		}
		NEXT;
	}

	OPERATION(return_typed_builtin) {
		const Variant *value = VALUE(0);
		const Variant::Type type = Variant::Type(CODE(2));
		Variant *result = static_cast<Variant *>(c->result);
		if (value->get_type() == type) {
			*result = *value;
			FINISHED;
		}
		Callable::CallError error;
		if (Variant::can_convert_strict(value->get_type(), type)) {
			Variant::construct(type, *result, &value, 1, error);
			FINISHED;
		}
#ifdef DEBUG_ENABLED
		VM_GOES_ON;
#else
		Variant::construct(type, *result, nullptr, 0, error);
		FINISHED;
#endif
	}

	OPERATION(return_typed_array) {
		const Variant *value = VALUE(0);
		if (value->get_type() != Variant::ARRAY || !is_array(*VariantInternal::get_array(value), CODE(3), NAME(CODE(4)), *VALUE(1))) {
			VM_GOES_ON;
		}
		*static_cast<Variant *>(c->result) = *value;
		FINISHED;
	}

	OPERATION(return_typed_dictionary) {
		const Variant *value = VALUE(0);
		if (value->get_type() != Variant::DICTIONARY ||
				!is_dictionary(*VariantInternal::get_dictionary(value), CODE(4), NAME(CODE(5)), *VALUE(1), CODE(6), NAME(CODE(7)), *VALUE(2))) {
			VM_GOES_ON;
		}
		*static_cast<Variant *>(c->result) = *value;
		FINISHED;
	}

	OPERATION(return_typed_object) {
		const Variant *value = VALUE(0);
		if (value->get_type() != Variant::OBJECT && value->get_type() != Variant::NIL) {
			VM_GOES_ON;
		}
#ifdef DEBUG_ENABLED
		bool freed = false;
		Object *object = value->get_validated_object_with_check(freed);
		if (freed) {
			VM_GOES_ON;
		}
#else
		Object *object = value->operator Object *();
#endif
		Object *type = VALUE(1)->operator Object *();
		bool valid = !object;
		if (CODE(0) == F::OPCODE_RETURN_TYPED_NATIVE) {
			const GDScriptNativeClass *native = Object::cast_to<GDScriptNativeClass>(type);
			valid = native && (valid || object->is_class(native->get_name()));
		} else {
			const Script *script = Object::cast_to<Script>(type);
			valid = script && (valid || is_script(object, script));
		}
		if (!valid) {
			VM_GOES_ON;
		}
		*static_cast<Variant *>(c->result) = *value;
		FINISHED;
	}

	static _FORCE_INLINE_ void set_int(Variant *r_value, int64_t p_int) {
		VariantInternal::initialize(r_value, Variant::INT);
		*VariantInternal::get_int(r_value) = p_int;
	}

	static _FORCE_INLINE_ void set_float(Variant *r_value, double p_float) {
		VariantInternal::initialize(r_value, Variant::FLOAT);
		*VariantInternal::get_float(r_value) = p_float;
	}

	OPERATION(iterate_begin) {
		Variant *counter = VALUE(0);
		const Variant *container = VALUE(1);
		*counter = Variant();
		bool valid = false;
		if (!container->iter_init(*counter, valid)) {
#ifdef DEBUG_ENABLED
			if (!valid) {
				VM_GOES_ON;
			}
#endif
			JUMP;
		}
		Variant value = container->iter_get(*counter, valid);
#ifdef DEBUG_ENABLED
		if (!valid) {
			VM_GOES_ON;
		}
#endif
		*VALUE(2) = std::move(value);
		NEXT;
	}

	OPERATION(iterate) {
		Variant *counter = VALUE(0);
		const Variant *container = VALUE(1);
		bool valid = false;
		if (!container->iter_next(*counter, valid)) {
#ifdef DEBUG_ENABLED
			if (!valid) {
				VM_GOES_ON;
			}
#endif
			JUMP;
		}
		Variant value = container->iter_get(*counter, valid);
#ifdef DEBUG_ENABLED
		if (!valid) {
			DONE_WITH_ERROR("Unable to obtain the next element (but was obtained on first iteration?).");
		}
#endif
		*VALUE(2) = std::move(value);
		NEXT;
	}

	OPERATION(iterate_begin_float) {
		const double size = *VariantInternal::get_float(VALUE(1));
		set_float(VALUE(0), 0);
		if (!(size > 0)) {
			JUMP;
		}
		set_float(VALUE(2), 0);
		NEXT;
	}

	OPERATION(iterate_float) {
		double *counter = VariantInternal::get_float(VALUE(0));
		(*counter)++;
		if (*counter >= *VariantInternal::get_float(VALUE(1))) {
			JUMP;
		}
		*VariantInternal::get_float(VALUE(2)) = *counter;
		NEXT;
	}

	OPERATION(iterate_begin_vector2) {
		const Vector2 bounds = *VariantInternal::get_vector2(VALUE(1));
		set_float(VALUE(0), bounds.x);
		if (!(bounds.x < bounds.y)) {
			JUMP;
		}
		set_float(VALUE(2), bounds.x);
		NEXT;
	}

	OPERATION(iterate_vector2) {
		double *counter = VariantInternal::get_float(VALUE(0));
		(*counter)++;
		if (*counter >= VariantInternal::get_vector2(VALUE(1))->y) {
			JUMP;
		}
		*VariantInternal::get_float(VALUE(2)) = *counter;
		NEXT;
	}

	OPERATION(iterate_begin_vector2i) {
		const Vector2i bounds = *VariantInternal::get_vector2i(VALUE(1));
		set_int(VALUE(0), bounds.x);
		if (bounds.x >= bounds.y) {
			JUMP;
		}
		set_int(VALUE(2), bounds.x);
		NEXT;
	}

	OPERATION(iterate_vector2i) {
		int64_t *counter = VariantInternal::get_int(VALUE(0));
		(*counter)++;
		if (*counter >= VariantInternal::get_vector2i(VALUE(1))->y) {
			JUMP;
		}
		*VariantInternal::get_int(VALUE(2)) = *counter;
		NEXT;
	}

	template <typename T>
	static bool range_continues(T p_from, T p_to, T p_step) {
		return p_from == p_to ? false : (p_from < p_to ? p_step > 0 : p_step < 0);
	}

	OPERATION(iterate_begin_vector3) {
		const Vector3 bounds = *VariantInternal::get_vector3(VALUE(1));
		set_float(VALUE(0), bounds.x);
		if (!range_continues(bounds.x, bounds.y, bounds.z)) {
			JUMP;
		}
		set_float(VALUE(2), bounds.x);
		NEXT;
	}

	OPERATION(iterate_vector3) {
		const Vector3 &bounds = *VariantInternal::get_vector3(VALUE(1));
		double *counter = VariantInternal::get_float(VALUE(0));
		*counter += bounds.z;
		if ((bounds.z < 0 && *counter <= bounds.y) || (bounds.z > 0 && *counter >= bounds.y)) {
			JUMP;
		}
		*VariantInternal::get_float(VALUE(2)) = *counter;
		NEXT;
	}

	OPERATION(iterate_begin_vector3i) {
		const Vector3i bounds = *VariantInternal::get_vector3i(VALUE(1));
		set_int(VALUE(0), bounds.x);
		if (!range_continues(bounds.x, bounds.y, bounds.z)) {
			JUMP;
		}
		set_int(VALUE(2), bounds.x);
		NEXT;
	}

	OPERATION(iterate_vector3i) {
		const Vector3i &bounds = *VariantInternal::get_vector3i(VALUE(1));
		int64_t *counter = VariantInternal::get_int(VALUE(0));
		*counter += bounds.z;
		if ((bounds.z < 0 && *counter <= bounds.y) || (bounds.z > 0 && *counter >= bounds.y)) {
			JUMP;
		}
		*VariantInternal::get_int(VALUE(2)) = *counter;
		NEXT;
	}

	OPERATION(iterate_begin_string) {
		const String text = *VariantInternal::get_string(VALUE(1));
		set_int(VALUE(0), 0);
		if (text.is_empty()) {
			JUMP;
		}
		*VALUE(2) = text.substr(0, 1);
		NEXT;
	}

	OPERATION(iterate_string) {
		const String &text = *VariantInternal::get_string(VALUE(1));
		int64_t *counter = VariantInternal::get_int(VALUE(0));
		(*counter)++;
		if (*counter >= text.length()) {
			JUMP;
		}
		*VALUE(2) = text.substr(*counter, 1);
		NEXT;
	}

	OPERATION(iterate_begin_dictionary) {
		const Dictionary *dictionary = VariantInternal::get_dictionary(VALUE(1));
		const Variant *key = dictionary->next(nullptr);
		if (!key) {
			JUMP;
		}
		*VALUE(0) = *key;
		*VALUE(2) = *key;
		NEXT;
	}

	OPERATION(iterate_dictionary) {
		const Variant *key = VariantInternal::get_dictionary(VALUE(1))->next(VALUE(0));
		if (!key) {
			JUMP;
		}
		*VALUE(0) = *key;
		*VALUE(2) = *key;
		NEXT;
	}

	OPERATION(iterate_begin_array) {
		const Array *array = VariantInternal::get_array(VALUE(1));
		set_int(VALUE(0), 0);
		if (array->is_empty()) {
			JUMP;
		}
		*VALUE(2) = array->get(0);
		NEXT;
	}

	OPERATION(iterate_array) {
		const Array *array = VariantInternal::get_array(VALUE(1));
		int64_t *counter = VariantInternal::get_int(VALUE(0));
		(*counter)++;
		if (*counter >= array->size()) {
			JUMP;
		}
		*VALUE(2) = array->get(*counter);
		NEXT;
	}

	template <typename T>
	OPERATION(iterate_begin_packed) {
		const Vector<T> *array = &VariantInternalAccessor<Vector<T>>::get(VALUE(1));
		set_int(VALUE(0), 0);
		if (array->is_empty()) {
			JUMP;
		}
		*VALUE(2) = array->get(0);
		NEXT;
	}

	template <typename T>
	OPERATION(iterate_packed) {
		const Vector<T> *array = &VariantInternalAccessor<Vector<T>>::get(VALUE(1));
		int64_t *counter = VariantInternal::get_int(VALUE(0));
		(*counter)++;
		if (*counter >= array->size()) {
			JUMP;
		}
		*VALUE(2) = array->get(*counter);
		NEXT;
	}

	static int32_t get_iterated(Context *c, int32_t p_ip, uint8_t **p_operands, Object *p_object, Variant *p_state) {
		Callable::CallError error;
		Variant value = p_object->callp(CoreStringName(_iter_get), const_cast<const Variant **>(&p_state), 1, error);
#ifdef DEBUG_ENABLED
		if (error.error != Callable::CallError::CALL_OK) {
			DONE_WITH_ERROR(R"(There was an error calling "_iter_get" on an iterator object.)");
		}
#endif
		*VALUE(2) = std::move(value);
		NEXT;
	}

	OPERATION(iterate_begin_object) {
		Variant *state = VALUE(0);
		GET_CALL_OBJECT(VALUE(1));
		Array reference = { Variant() };
		VariantInternal::initialize(state, Variant::ARRAY);
		*VariantInternal::get_array(state) = reference;
		Callable::CallError error;
		const Variant has_next = object->callp(CoreStringName(_iter_init), const_cast<const Variant **>(&state), 1, error);
#ifdef DEBUG_ENABLED
		if (error.error != Callable::CallError::CALL_OK) {
			VM_GOES_ON;
		}
		if (reference.size() != 1) {
			DONE_WITH_ERROR(R"(There was an error calling "_iter_init" on an iterator object.)");
		}
#endif
		if (!has_next.booleanize()) {
			JUMP;
		}
		return get_iterated(c, p_ip, p_operands, object, &reference[0]);
	}

	OPERATION(iterate_object) {
		Variant *state = VALUE(0);
		GET_CALL_OBJECT(VALUE(1));
		Callable::CallError error;
		const Variant has_next = object->callp(CoreStringName(_iter_next), const_cast<const Variant **>(&state), 1, error);
#ifdef DEBUG_ENABLED
		if (error.error != Callable::CallError::CALL_OK) {
			VM_GOES_ON;
		}
		if (VariantInternal::get_array(state)->size() != 1) {
			DONE_WITH_ERROR(R"(There was an error calling "_iter_next" on an iterator object.)");
		}
#endif
		if (!has_next.booleanize()) {
			JUMP;
		}
		return get_iterated(c, p_ip, p_operands, object, &(*VariantInternal::get_array(state))[0]);
	}

	OPERATION(store_global) {
		*VALUE(0) = GDScriptLanguage::get_singleton()->get_global_array()[CODE(2)];
		NEXT;
	}

	OPERATION(store_named_global) {
		const Variant *value = GDScriptLanguage::get_singleton()->get_named_globals_map().getptr(NAME(CODE(2)));
		if (!value) {
			VM_GOES_ON;
		}
		*VALUE(0) = *value;
		NEXT;
	}
};

const HEGDScriptNative::Operation *HEGDScriptNative::_get_operations(uint32_t &r_count) {
	using F = GDScriptFunction;
	using O = HEGDScriptNativeOperations;
	static Operation operations[F::OPCODE_END + 1] = {};
	r_count = F::OPCODE_END + 1;
	if (operations[F::OPCODE_OPERATOR]) {
		return operations;
	}

	operations[F::OPCODE_OPERATOR] = O::evaluate;
	operations[F::OPCODE_TYPE_TEST_ARRAY] = O::type_test_array;
	operations[F::OPCODE_TYPE_TEST_DICTIONARY] = O::type_test_dictionary;
	operations[F::OPCODE_TYPE_TEST_NATIVE] = O::type_test_native;
	operations[F::OPCODE_TYPE_TEST_SCRIPT] = O::type_test_script;
	operations[F::OPCODE_SET_KEYED] = O::set_keyed;
	operations[F::OPCODE_SET_KEYED_VALIDATED] = O::set_keyed_validated;
	operations[F::OPCODE_GET_KEYED] = O::get_keyed;
	operations[F::OPCODE_GET_KEYED_VALIDATED] = O::get_keyed_validated;
	operations[F::OPCODE_SET_NAMED] = O::set_named;
	operations[F::OPCODE_GET_NAMED] = O::get_named;
	operations[F::OPCODE_SET_MEMBER] = O::set_member;
	operations[F::OPCODE_GET_MEMBER] = O::get_member;
	operations[F::OPCODE_SET_STATIC_VARIABLE] = O::set_static_variable;
	operations[F::OPCODE_GET_STATIC_VARIABLE] = O::get_static_variable;
	operations[F::OPCODE_ASSIGN_TYPED_BUILTIN] = O::assign_typed_builtin;
	operations[F::OPCODE_ASSIGN_TYPED_ARRAY] = O::assign_typed_array;
	operations[F::OPCODE_ASSIGN_TYPED_DICTIONARY] = O::assign_typed_dictionary;
	operations[F::OPCODE_ASSIGN_TYPED_NATIVE] = O::assign_typed_object;
	operations[F::OPCODE_ASSIGN_TYPED_SCRIPT] = O::assign_typed_object;
	operations[F::OPCODE_CAST_TO_BUILTIN] = O::cast_to_builtin;
	operations[F::OPCODE_CAST_TO_NATIVE] = O::cast_to_object;
	operations[F::OPCODE_CAST_TO_SCRIPT] = O::cast_to_object;
	operations[F::OPCODE_CONSTRUCT] = O::construct;
	operations[F::OPCODE_CONSTRUCT_ARRAY] = O::construct_array;
	operations[F::OPCODE_CONSTRUCT_TYPED_ARRAY] = O::construct_typed_array;
	operations[F::OPCODE_CONSTRUCT_DICTIONARY] = O::construct_dictionary;
	operations[F::OPCODE_CONSTRUCT_TYPED_DICTIONARY] = O::construct_typed_dictionary;
	operations[F::OPCODE_CALL] = O::call;
	operations[F::OPCODE_CALL_RETURN] = O::call;
	operations[F::OPCODE_CALL_ASYNC] = O::call;
	operations[F::OPCODE_CALL_UTILITY] = O::call_utility;
	operations[F::OPCODE_CALL_GDSCRIPT_UTILITY] = O::call_gdscript_utility;
	operations[F::OPCODE_CALL_SELF_BASE] = O::call_self_base;
	operations[F::OPCODE_CALL_METHOD_BIND] = O::call_method_bind;
	operations[F::OPCODE_CALL_METHOD_BIND_RET] = O::call_method_bind;
	operations[F::OPCODE_CALL_BUILTIN_STATIC] = O::call_builtin_static;
	operations[F::OPCODE_CALL_NATIVE_STATIC] = O::call_native_static;
	operations[F::OPCODE_CALL_NATIVE_STATIC_VALIDATED_RETURN] = O::call_native_static_validated;
	operations[F::OPCODE_CALL_NATIVE_STATIC_VALIDATED_NO_RETURN] = O::call_native_static_validated;
	operations[F::OPCODE_CALL_METHOD_BIND_VALIDATED_RETURN] = O::call_method_bind_validated;
	operations[F::OPCODE_CALL_METHOD_BIND_VALIDATED_NO_RETURN] = O::call_method_bind_validated;
	operations[F::OPCODE_AWAIT] = O::await;
	operations[F::OPCODE_AWAIT_RESUME] = O::await_resume;
	operations[F::OPCODE_CREATE_LAMBDA] = O::create_lambda;
	operations[F::OPCODE_CREATE_SELF_LAMBDA] = O::create_lambda;
	operations[F::OPCODE_JUMP_IF_SHARED] = O::jump_if_shared;
	operations[F::OPCODE_RETURN_TYPED_BUILTIN] = O::return_typed_builtin;
	operations[F::OPCODE_RETURN_TYPED_ARRAY] = O::return_typed_array;
	operations[F::OPCODE_RETURN_TYPED_DICTIONARY] = O::return_typed_dictionary;
	operations[F::OPCODE_RETURN_TYPED_NATIVE] = O::return_typed_object;
	operations[F::OPCODE_RETURN_TYPED_SCRIPT] = O::return_typed_object;
	operations[F::OPCODE_ITERATE_BEGIN] = O::iterate_begin;
	operations[F::OPCODE_ITERATE] = O::iterate;
#define ITERATE(m_opcode, m_name) \
	operations[F::OPCODE_ITERATE_BEGIN_##m_opcode] = O::iterate_begin_##m_name; \
	operations[F::OPCODE_ITERATE_##m_opcode] = O::iterate_##m_name
	ITERATE(FLOAT, float);
	ITERATE(VECTOR2, vector2);
	ITERATE(VECTOR2I, vector2i);
	ITERATE(VECTOR3, vector3);
	ITERATE(VECTOR3I, vector3i);
	ITERATE(STRING, string);
	ITERATE(DICTIONARY, dictionary);
	ITERATE(ARRAY, array);
	ITERATE(PACKED_BYTE_ARRAY, packed<uint8_t>);
	ITERATE(PACKED_INT32_ARRAY, packed<int32_t>);
	ITERATE(PACKED_INT64_ARRAY, packed<int64_t>);
	ITERATE(PACKED_FLOAT32_ARRAY, packed<float>);
	ITERATE(PACKED_FLOAT64_ARRAY, packed<double>);
	ITERATE(PACKED_STRING_ARRAY, packed<String>);
	ITERATE(PACKED_VECTOR2_ARRAY, packed<Vector2>);
	ITERATE(PACKED_VECTOR3_ARRAY, packed<Vector3>);
	ITERATE(PACKED_COLOR_ARRAY, packed<Color>);
	ITERATE(PACKED_VECTOR4_ARRAY, packed<Vector4>);
	ITERATE(OBJECT, object);
#undef ITERATE
	operations[F::OPCODE_STORE_GLOBAL] = O::store_global;
	operations[F::OPCODE_STORE_NAMED_GLOBAL] = O::store_named_global;
	return operations;
}

static constexpr uint64_t SIMPLE_TYPES = (uint64_t(1) << Variant::NIL) | (uint64_t(1) << Variant::BOOL) | (uint64_t(1) << Variant::INT) | (uint64_t(1) << Variant::FLOAT) |
		(uint64_t(1) << Variant::VECTOR2) | (uint64_t(1) << Variant::VECTOR2I) | (uint64_t(1) << Variant::VECTOR3) | (uint64_t(1) << Variant::VECTOR3I) | (uint64_t(1) << Variant::COLOR);

static _FORCE_INLINE_ void _copy_argument(Variant *r_target, const Variant *p_value) {
	if (likely((SIMPLE_TYPES >> p_value->get_type()) & 1)) {
		memcpy(static_cast<void *>(r_target), static_cast<const void *>(p_value), sizeof(Variant));
	} else {
		memnew_placement(r_target, Variant(*p_value));
	}
}

static bool _convert_argument(const GDScriptDataType &p_type, const Variant *p_value, Variant *r_target, Callable::CallError &r_error) {
	if (p_type.is_type(*p_value, false)) {
		memnew_placement(r_target, Variant(*p_value));
		return true;
	}
	if (!p_type.is_type(*p_value, true)) {
		return false;
	}
	if (p_type.kind != GDScriptDataType::BUILTIN) {
		memnew_placement(r_target, Variant(*p_value));
		return true;
	}
	if (p_type.builtin_type == Variant::DICTIONARY && p_type.has_container_element_types()) {
		const GDScriptDataType key = p_type.get_container_element_type_or_variant(0);
		const GDScriptDataType value = p_type.get_container_element_type_or_variant(1);
		memnew_placement(r_target, Variant(Dictionary(p_value->operator Dictionary(), key.builtin_type, key.native_type, key.script_type, value.builtin_type, value.native_type, value.script_type)));
		return true;
	}
	if (p_type.builtin_type == Variant::ARRAY && p_type.has_container_element_type(0)) {
		const GDScriptDataType element = p_type.get_container_element_type(0);
		memnew_placement(r_target, Variant(Array(p_value->operator Array(), element.builtin_type, element.native_type, element.script_type)));
		return true;
	}
	memnew_placement(r_target, Variant);
	Variant::construct(p_type.builtin_type, *r_target, &p_value, 1, r_error);
	if (unlikely(r_error.error != Callable::CallError::CALL_OK)) {
		r_target->~Variant();
		return false;
	}
	return true;
}

Variant GDScriptFunction::_call_native(GDScriptInstance *p_instance, const Variant **p_args, int p_argcount, Callable::CallError &r_err, CallState *p_state) {
	const HEGDScriptNative::Bound &bound = *_he_native;

	r_err.error = Callable::CallError::CALL_OK;

	if (unlikely(HEGDScriptNative::call_depth >= MAX_CALL_DEPTH)) {
#ifndef DEBUG_ENABLED
		return GDScriptHelper::construct_empty_value_for_data_type(return_type);
#else
		return _call_vm(p_instance, p_args, p_argcount, r_err, p_state);
#endif
	}

	HEGDScriptNative::Context context;
	context.line = _initial_line;
	context.default_argument = 0;
	int ip = 0;
	Variant *stack = nullptr;

	if (p_state) {
		stack = reinterpret_cast<Variant *>(p_state->stack.ptrw());
		ip = p_state->ip;
		context.line = p_state->line;
		context.default_argument = p_state->defarg;
		p_instance = p_state->instance;
		p_state->stack_size = 0; // The stack belongs to this call now.
	} else {
		if (unlikely(p_argcount != _argument_count)) {
			if (p_argcount > _argument_count) {
				if (!is_vararg()) {
					r_err.error = Callable::CallError::CALL_ERROR_TOO_MANY_ARGUMENTS;
					r_err.expected = _argument_count;
					return GDScriptHelper::construct_empty_value_for_data_type(return_type);
				}
			} else if (p_argcount < _argument_count - _default_arg_count) {
				r_err.error = Callable::CallError::CALL_ERROR_TOO_FEW_ARGUMENTS;
				r_err.expected = _argument_count - _default_arg_count;
				return GDScriptHelper::construct_empty_value_for_data_type(return_type);
			} else {
				context.default_argument = _argument_count - p_argcount;
			}
		}

		stack = static_cast<Variant *>(alloca(HEGDScriptNativeOperations::get_stack_bytes(this)));

		const int given = MIN(p_argcount, _argument_count);
		for (int i = 0; i < given; i++) {
			Variant *target = &stack[i + FIXED_ADDRESSES_MAX];
			const int8_t type = bound.arguments[i];
			if (likely(type == HEGDScriptNative::Bound::ARGUMENT_ANY || type == p_args[i]->get_type())) {
				_copy_argument(target, p_args[i]);
			} else if (unlikely(!_convert_argument(argument_types[i], p_args[i], target, r_err))) {
				for (int j = 0; j < i; j++) {
					stack[j + FIXED_ADDRESSES_MAX].~Variant();
				}
				r_err.error = Callable::CallError::CALL_ERROR_INVALID_ARGUMENT;
				r_err.argument = i;
				r_err.expected = argument_types[i].builtin_type;
				return GDScriptHelper::construct_empty_value_for_data_type(return_type);
			}
		}
		const int next = given + FIXED_ADDRESSES_MAX;
		if (likely(!bound.stack.is_empty())) {
			memcpy(static_cast<void *>(stack + next), static_cast<const void *>(bound.stack.ptr() + next), sizeof(Variant) * (_stack_size - next));
		} else {
			for (int i = next; i < _stack_size; i++) {
				memnew_placement(&stack[i], Variant);
			}
			for (const Pair<int, Variant::Type> &E : temporary_slots) {
				VariantInternal::initialize(&stack[E.first], E.second);
			}
		}
		if (is_vararg()) {
			Array extra;
			if (p_argcount > _argument_count) {
				extra.resize(p_argcount - _argument_count);
				for (int i = 0; i < p_argcount - _argument_count; i++) {
					extra[i] = *p_args[i + _argument_count];
				}
			}
			stack[_vararg_index] = extra;
		}
	}

	HEGDScriptNative::call_depth++;

	if (p_instance) {
		memnew_placement(&stack[ADDR_STACK_SELF], Variant(p_instance->owner));
		context.script = p_instance->script.ptr();
	} else {
		memnew_placement(&stack[ADDR_STACK_SELF], Variant);
		context.script = _script;
	}
	memnew_placement(&stack[ADDR_STACK_CLASS], Variant);
	VariantInternal::object_assign_without_ref_unsafe(&stack[ADDR_STACK_CLASS], context.script);
	memnew_placement(&stack[ADDR_STACK_NIL], Variant);

	Variant result;
	context.memory[ADDR_TYPE_STACK] = reinterpret_cast<uint8_t *>(stack);
	context.memory[ADDR_TYPE_CONSTANT] = reinterpret_cast<uint8_t *>(_constants_ptr);
	context.memory[ADDR_TYPE_MEMBER] = p_instance ? reinterpret_cast<uint8_t *>(p_instance->members.ptr()) : nullptr;
	context.pools = &bound.pools;
	context.result = &result;
	context.ip = ip;
	context.function = this;
	context.instance = p_instance;
	context.state = p_state;
	context.awaited = false;

	GDScriptLanguage *language = GDScriptLanguage::get_singleton();
	GDScriptLanguage::CallLevel call_level;
	language->enter_function(&call_level, p_instance, this, stack, &context.ip, &context.line);

#ifdef DEBUG_ENABLED
	context.error = nullptr;
	context.call_time = 0;
	uint64_t start_time = 0;
	const bool profiling = language->profiling;
	if (profiling) {
		start_time = OS::get_singleton()->get_ticks_usec();
	}
#endif

	int32_t outcome = bound.function(&context, ip);
#ifndef DEBUG_ENABLED
	// Without debug checks, an instruction that the VM can't do either only ends the function.
	outcome = HEGDScriptNative::RESULT_FINISHED;
#endif

#ifdef DEBUG_ENABLED
	if (outcome == HEGDScriptNative::RESULT_ERROR) {
		const String error_file = source.is_empty() ? String("<built-in>") : String(source);
		const String error_function = _script->local_name.is_empty() ? String(name) : _script->local_name.string() + "." + name;
		_err_print_error(error_function.utf8().get_data(), error_file.utf8().get_data(), context.line, context.error, false, ERR_HANDLER_SCRIPT);
		language->debug_break(context.error, false);
		result = GDScriptHelper::construct_empty_value_for_data_type(return_type);
	}
#endif

#ifdef DEBUG_ENABLED
	if (profiling) {
		if (outcome != HEGDScriptNative::RESULT_VM) { // The VM counts the call too.
			profile.call_count.increment();
			profile.frame_call_count.increment();
		}
		const uint64_t time = OS::get_singleton()->get_ticks_usec() - start_time;
		const uint64_t self_time = time - MIN(time, context.call_time);
		profile.total_time.add(time);
		profile.self_time.add(self_time);
		profile.frame_total_time.add(time);
		profile.frame_self_time.add(self_time);
		if (Thread::is_main_thread()) {
			language->script_frame_time += self_time;
		}
	}
#endif

	if (unlikely(outcome == HEGDScriptNative::RESULT_VM)) {
		[[maybe_unused]] const Variant self = stack[ADDR_STACK_SELF]; // It can be the last reference to the instance.
		language->exit_function();
		HEGDScriptNative::call_depth--;
		stack[ADDR_STACK_SELF].~Variant();
		stack[ADDR_STACK_NIL].~Variant();

		HEGDScriptNative::Frame frame;
		frame.stack = stack;
		frame.ip = context.ip;
		frame.line = context.line;
		frame.default_argument = context.default_argument;
		return _call_vm(p_instance, nullptr, 0, r_err, p_state, &frame);
	}

	if (p_state && !context.awaited) {
		// The function has ended after waiting, so what waits for it can go on. See the end of the VM.
		const Variant *args[1] = { &result };
		p_state->completed.emit(args, 1);
	}

	language->exit_function();

	// `ADDR_STACK_CLASS` doesn't own its reference.
	stack[ADDR_STACK_SELF].~Variant();
	stack[ADDR_STACK_NIL].~Variant();
	for (int i = FIXED_ADDRESSES_MAX; i < _stack_size; i++) {
		stack[i].~Variant();
	}
	HEGDScriptNative::call_depth--;

	return result;
}

// Builds that join several files into one would see them in the others.
#undef OPERATION
#undef VALUE
#undef ARGUMENTS
#undef CODE
#undef EXTRA
#undef NAME
#undef VM_GOES_ON
#undef NEXT
#undef JUMP
#undef FINISHED
#undef DONE_WITH_ERROR
#undef METHOD_CALL_STARTS
#undef METHOD_CALL_ENDS
#undef GET_CALL_OBJECT
