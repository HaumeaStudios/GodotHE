/**************************************************************************/
/*  he_blueprint_palette.cpp                                              */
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

#include "he_blueprint_palette.h"

#include "../../gdscript_utility_functions.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/script_language.h"
#include "editor/gui/filter_line_edit.h"
#include "editor/themes/editor_scale.h"
#include "scene/gui/box_container.h"
#include "scene/gui/tree.h"

String HEBlueprintPalette::get_default_value(Variant::Type p_type) {
	switch (p_type) {
		case Variant::BOOL:
			return "false";
		case Variant::INT:
			return "0";
		case Variant::FLOAT:
			return "0.0";
		case Variant::STRING:
			return "\"\"";
		case Variant::STRING_NAME:
			return "&\"\"";
		case Variant::NODE_PATH:
			return "^\"\"";
		case Variant::ARRAY:
			return "[]";
		case Variant::DICTIONARY:
			return "{}";
		case Variant::NIL:
		case Variant::OBJECT:
			return "null";
		default:
			return Variant::get_type_name(p_type) + "()";
	}
}

void HEBlueprintPalette::_add(const String &p_category, const String &p_label, const String &p_text) {
	entries.push_back({ p_category, p_label, p_text });
}

void HEBlueprintPalette::_add_method(const String &p_category, const String &p_prefix, const MethodInfo &p_method) {
	Vector<String> arguments;
	const int required = p_method.arguments.size() - p_method.default_arguments.size();
	for (int i = 0; i < required; i++) {
		arguments.push_back(get_default_value(p_method.arguments[i].type));
	}
	_add(p_category, p_method.name, vformat("%s%s(%s)", p_prefix, p_method.name, String(", ").join(arguments)));
}

void HEBlueprintPalette::_add_statements(const HEBlueprint &p_blueprint) {
	_add("Flow", "If", "if true:\n\tpass");
	_add("Flow", "If Else", "if true:\n\tpass\nelse:\n\tpass");
	_add("Flow", "For Each", "for i in 10:\n\tpass");
	_add("Flow", "While", "while false:\n\tpass");
	_add("Flow", "Match", "match null:\n\t_:\n\t\tpass");
	_add("Flow", "Return", "return");
	_add("Flow", "Break", "break");
	_add("Flow", "Continue", "continue");
	_add("Flow", "Assert", "assert(true)");
	if (ClassDB::is_parent_class(p_blueprint.get_base_class(), "Node")) {
		_add("Flow", "Await Next Frame", "await get_tree().process_frame");
		_add("Flow", "Await Seconds", "await get_tree().create_timer(1.0).timeout");
	}
	_add("Variables", "New Local Variable", "var value = null");
	_add("Variables", "New Local Constant", "const VALUE = 0");
	for (const HEBlueprint::Member &member : p_blueprint.get_members()) {
		if (member.kind == HEBlueprint::MEMBER_SIGNAL && member.parent < 0) {
			_add("Signals", "Emit " + member.name, member.name + ".emit()");
			_add("Signals", "Connect " + member.name, member.name + ".connect(func(): pass)");
			_add("Signals", "Await " + member.name, "await " + member.name);
		}
	}
}

void HEBlueprintPalette::_add_operations(const String &p_value) {
	const String value = p_value.is_empty() ? String("null") : (HEBlueprint::is_atomic(p_value) ? p_value : "(" + p_value + ")");
	for (const char *operation : { "+", "-", "*", "/", "%", "**", "==", "!=", "<", "<=", ">", ">=", "and", "or", "in", "&", "|", "^", "<<", ">>" }) {
		_add("Operators", String("Operator ") + operation, vformat("%s %s %s", value, operation, value));
	}
	_add("Operators", "Not", "not " + value);
	_add("Operators", "Negate", "-" + value);
	_add("Operators", "Select (if else)", value + " if true else " + value);
	_add("Operators", "Is Type", value + " is Node");
	_add("Operators", "Cast", value + " as Node");
	_add("Operators", "Get Element", value + "[0]");
	_add("Operators", "Await", "await " + value);
	_add("Values", "Array", "[" + value + "]");
	_add("Values", "Dictionary", "{ \"key\": " + value + " }");
	_add("Values", "Function", "func(): pass");
	_add("Values", "true", "true");
	_add("Values", "false", "false");
	_add("Values", "null", "null");
	_add("Values", "self", "self");
	for (int i = Variant::NIL + 1; i < Variant::VARIANT_MAX; i++) {
		const Variant::Type type = Variant::Type(i);
		if (type == Variant::OBJECT) {
			continue;
		}
		List<MethodInfo> constructors;
		Variant::get_constructor_list(type, &constructors);
		for (const MethodInfo &constructor : constructors) {
			Vector<String> names;
			Vector<String> values;
			for (const PropertyInfo &argument : constructor.arguments) {
				names.push_back(argument.name);
				values.push_back(get_default_value(argument.type));
			}
			const String name = Variant::get_type_name(type);
			_add("Constructors", vformat("%s(%s)", name, String(", ").join(names)), vformat("%s(%s)", name, String(", ").join(values)));
		}
	}
}

void HEBlueprintPalette::_add_values(const HEBlueprint &p_blueprint, int p_graph, int p_node, bool p_assign) {
	const auto add = [&](const String &p_category, const String &p_name, Variant::Type p_type) {
		if (p_assign) {
			_add(p_category, "Set " + p_name, vformat("%s = %s", p_name, get_default_value(p_type)));
		} else {
			_add(p_category, p_name, p_name);
		}
	};
	const LocalVector<HEBlueprint::GraphNode> &nodes = p_blueprint.get_graphs()[p_graph].nodes;
	for (int i = 0; i <= p_node && i < int(nodes.size()); i++) {
		if (p_assign && nodes[i].kind == HEBlueprint::NODE_CONSTANT) {
			continue;
		}
		for (const HEBlueprint::Output &output : nodes[i].outputs) {
			if (!output.name.is_empty()) {
				add("Local Variables", output.name, output.type);
			}
		}
	}
	for (const HEBlueprint::Member &member : p_blueprint.get_members()) {
		if (member.parent >= 0) {
			continue;
		}
		if (member.kind == HEBlueprint::MEMBER_VARIABLE || (!p_assign && (member.kind == HEBlueprint::MEMBER_CONSTANT || member.kind == HEBlueprint::MEMBER_SIGNAL))) {
			add("Script Variables", member.name, member.type);
		}
	}
	List<PropertyInfo> properties;
	ClassDB::get_property_list(p_blueprint.get_base_class(), &properties);
	for (const PropertyInfo &property : properties) {
		if ((property.usage & (PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_GROUP | PROPERTY_USAGE_SUBGROUP | PROPERTY_USAGE_INTERNAL)) || !String(property.name).is_valid_ascii_identifier()) {
			continue;
		}
		add(p_blueprint.get_base_class() + " Properties", property.name, property.type);
	}
	if (!p_assign) {
		for (const KeyValue<StringName, ProjectSettings::AutoloadInfo> &autoload : ProjectSettings::get_singleton()->get_autoload_list()) {
			if (autoload.value.is_singleton) {
				_add("Autoloads", autoload.key, autoload.key);
			}
		}
		LocalVector<StringName> classes;
		ScriptServer::get_global_class_list(classes);
		for (const StringName &name : classes) {
			_add("Project Classes", String(name) + ".new", String(name) + ".new()");
		}
	}
}

void HEBlueprintPalette::_add_functions(const HEBlueprint &p_blueprint) {
	for (const HEBlueprint::Member &member : p_blueprint.get_members()) {
		if (member.kind != HEBlueprint::MEMBER_FUNCTION || member.parent >= 0) {
			continue;
		}
		Vector<String> arguments;
		if (member.graph >= 0) {
			const HEBlueprint::GraphNode &entry = p_blueprint.get_graphs()[member.graph].nodes[0];
			for (const HEBlueprint::Output &output : entry.outputs) {
				bool optional = output.label.begins_with("...");
				for (const HEBlueprint::Field &field : entry.fields) {
					optional = optional || (field.row == output.row && field.label == "Default" && field.present);
				}
				if (!optional) {
					arguments.push_back(get_default_value(output.type));
				}
			}
		}
		_add("Script Functions", member.name, vformat("%s(%s)", member.name, String(", ").join(arguments)));
	}

	List<MethodInfo> methods;
	ClassDB::get_method_list(p_blueprint.get_base_class(), &methods);
	for (const MethodInfo &method : methods) {
		if (!method.name.begins_with("_")) {
			_add_method(p_blueprint.get_base_class() + " Methods", String(), method);
		}
	}

	List<StringName> names;
	GDScriptUtilityFunctions::get_function_list(&names);
	for (const StringName &name : names) {
		_add_method("Functions", String(), GDScriptUtilityFunctions::get_function_info(name));
	}
	names.clear();
	Variant::get_utility_function_list(&names);
	for (const StringName &name : names) {
		_add_method("Functions", String(), Variant::get_utility_function_info(name));
	}

	List<Engine::Singleton> singletons;
	Engine::get_singleton()->get_singletons(&singletons);
	for (const Engine::Singleton &singleton : singletons) {
		if (singleton.editor_only || !singleton.ptr || !ClassDB::is_class_exposed(singleton.ptr->get_class_name())) {
			continue;
		}
		methods.clear();
		ClassDB::get_method_list(singleton.ptr->get_class_name(), &methods, true);
		for (const MethodInfo &method : methods) {
			if (!method.name.begins_with("_")) {
				_add_method(singleton.name, String(singleton.name) + ".", method);
			}
		}
	}
}

void HEBlueprintPalette::_add_target(const String &p_target, Variant::Type p_type, const String &p_type_name) {
	const String category = vformat("%s (%s)", p_target, p_type_name.is_empty() ? String("Variant") : p_type_name);
	_add(category, "Set " + p_target, vformat("%s = %s", p_target, get_default_value(p_type)));
	_add(category, "Print " + p_target, vformat("print(%s)", p_target));
	_add(category, "If " + p_target, vformat("if %s:\n\tpass", p_target));
	_add(category, "For Each in " + p_target, vformat("for i in %s:\n\tpass", p_target));
	_add(category, "Match " + p_target, vformat("match %s:\n\t_:\n\t\tpass", p_target));
	_add(category, "Return " + p_target, "return " + p_target);
	if (p_type == Variant::OBJECT) {
		String native = p_type_name;
		if (!ClassDB::class_exists(native) && ScriptServer::is_global_class(native)) {
			native = ScriptServer::get_global_class_native_base(native);
		}
		List<PropertyInfo> properties;
		ClassDB::get_property_list(native, &properties);
		for (const PropertyInfo &property : properties) {
			if (!(property.usage & (PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_GROUP | PROPERTY_USAGE_SUBGROUP | PROPERTY_USAGE_INTERNAL)) && String(property.name).is_valid_ascii_identifier()) {
				_add(category, vformat("Set %s", property.name), vformat("%s.%s = %s", p_target, property.name, get_default_value(property.type)));
			}
		}
		List<MethodInfo> methods;
		ClassDB::get_method_list(native, &methods);
		for (const MethodInfo &method : methods) {
			if (!method.name.begins_with("_")) {
				_add_method(category, p_target + ".", method);
			}
		}
	} else if (p_type != Variant::NIL) {
		List<StringName> names;
		Variant::get_builtin_method_list(p_type, &names);
		for (const StringName &name : names) {
			_add_method(category, p_target + ".", Variant::get_builtin_method_info(p_type, name));
		}
	}
}

void HEBlueprintPalette::_update_results() {
	results->clear();
	TreeItem *root = results->create_item();
	const String text = filter->get_text().strip_edges();
	TreeItem *first = nullptr;
	HashMap<String, TreeItem *> categories;
	int count = 0;

	// Best matches first: the ones that start with the text.
	for (int pass = 0; pass < (text.is_empty() ? 1 : 2) && count < MAX_RESULTS; pass++) {
		for (uint32_t i = 0; i < entries.size() && count < MAX_RESULTS; i++) {
			const Entry &entry = entries[i];
			if (!text.is_empty()) {
				const bool starts = entry.label.to_lower().begins_with(text.to_lower());
				if (starts != (pass == 0) || !(starts || text.is_subsequence_ofn(entry.label) || text.is_subsequence_ofn(entry.text))) {
					continue;
				}
			}
			TreeItem **category = categories.getptr(entry.category);
			if (!category) {
				TreeItem *item = results->create_item(root);
				item->set_text(0, entry.category);
				item->set_selectable(0, false);
				item->set_collapsed(text.is_empty() && !categories.is_empty());
				category = &categories.insert(entry.category, item)->value;
			}
			TreeItem *item = results->create_item(*category);
			item->set_text(0, entry.label);
			item->set_tooltip_text(0, entry.text);
			item->set_metadata(0, entry.text);
			if (!first) {
				first = item;
			}
			count++;
		}
	}
	if (!text.is_empty()) {
		TreeItem *item = results->create_item(root);
		item->set_text(0, vformat(TTR("Code: %s"), text));
		item->set_metadata(0, text);
		if (!first) {
			first = item;
		}
	}
	if (first) {
		first->select(0);
	}
}

void HEBlueprintPalette::_activated() {
	const TreeItem *item = results->get_selected();
	if (!item || item->get_metadata(0).get_type() != Variant::STRING) {
		return;
	}
	const String text = item->get_metadata(0);
	hide();
	callback.call_deferred(text);
}

void HEBlueprintPalette::_notification(int p_what) {
	if (p_what == NOTIFICATION_VISIBILITY_CHANGED && is_visible()) {
		filter->grab_focus();
	}
}

void HEBlueprintPalette::_open(const Point2i &p_position, const Callable &p_callback) {
	callback = p_callback;
	filter->clear();
	_update_results();
	popup(Rect2i(p_position, Size2i(340, 420) * EDSCALE));
}

void HEBlueprintPalette::open_statements(const Point2i &p_position, const HEBlueprint &p_blueprint, int p_graph, int p_node, const Callable &p_callback, const String &p_target, Variant::Type p_type, const String &p_type_name) {
	entries.clear();
	if (!p_target.is_empty()) {
		_add_target(p_target, p_type, p_type_name);
	}
	_add_statements(p_blueprint);
	_add_values(p_blueprint, p_graph, p_node, true);
	_add_functions(p_blueprint);
	_open(p_position, p_callback);
}

void HEBlueprintPalette::open_values(const Point2i &p_position, const HEBlueprint &p_blueprint, int p_graph, int p_node, const String &p_value, const Callable &p_callback) {
	entries.clear();
	_add_values(p_blueprint, p_graph, p_node, false);
	_add_operations(p_value);
	_add_functions(p_blueprint);
	_open(p_position, p_callback);
}

HEBlueprintPalette::HEBlueprintPalette() {
	VBoxContainer *content = memnew(VBoxContainer);
	add_child(content);
	filter = memnew(FilterLineEdit);
	filter->set_placeholder(TTRC("Search or write code"));
	content->add_child(filter);
	results = memnew(Tree);
	results->set_hide_root(true);
	results->set_auto_translate_mode(AUTO_TRANSLATE_MODE_DISABLED);
	results->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	results->connect("item_activated", callable_mp(this, &HEBlueprintPalette::_activated));
	content->add_child(results);
	filter->set_forward_control(results);
	filter->connect(SceneStringName(text_changed), callable_mp(this, &HEBlueprintPalette::_update_results).unbind(1));
	filter->connect(SceneStringName(text_submitted), callable_mp(this, &HEBlueprintPalette::_activated).unbind(1));
}
