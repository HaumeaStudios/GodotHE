/**************************************************************************/
/*  he_blueprint_editor.cpp                                               */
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

#include "he_blueprint_editor.h"

#include "../../gdscript.h"
#include "../gdscript_highlighter.h"
#include "he_blueprint_palette.h"

#include "core/input/input.h"
#include "core/io/config_file.h"
#include "core/io/dir_access.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "editor/editor_string_names.h"
#include "editor/file_system/editor_paths.h"
#include "editor/script/script_editor_base.h"
#include "editor/script/script_editor_plugin.h"
#include "editor/settings/editor_settings.h"
#include "editor/themes/editor_scale.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/check_box.h"
#include "scene/gui/code_edit.h"
#include "scene/gui/graph_edit.h"
#include "scene/gui/label.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/option_button.h"
#include "scene/gui/panel_container.h"
#include "scene/gui/popup_menu.h"
#include "scene/gui/separator.h"
#include "scene/gui/split_container.h"
#include "scene/gui/tree.h"
#include "scene/main/viewport.h"
#include "scene/resources/style_box_flat.h"
#include "servers/display/display_server.h"

static Color _get_type_color(Variant::Type p_type) {
	switch (p_type) {
		case Variant::NIL:
			return Color(0.65, 0.68, 0.72);
		case Variant::BOOL:
			return Color(0.85, 0.3, 0.3);
		case Variant::INT:
			return Color(0.3, 0.8, 0.7);
		case Variant::FLOAT:
			return Color(0.6, 0.85, 0.35);
		case Variant::STRING:
		case Variant::STRING_NAME:
		case Variant::NODE_PATH:
			return Color(0.9, 0.45, 0.8);
		case Variant::VECTOR2:
		case Variant::VECTOR2I:
		case Variant::VECTOR3:
		case Variant::VECTOR3I:
		case Variant::VECTOR4:
		case Variant::VECTOR4I:
			return Color(0.95, 0.78, 0.25);
		case Variant::COLOR:
			return Color(0.95, 0.6, 0.45);
		case Variant::OBJECT:
			return Color(0.35, 0.65, 0.95);
		case Variant::CALLABLE:
		case Variant::SIGNAL:
			return Color(0.95, 0.5, 0.25);
		case Variant::ARRAY:
		case Variant::DICTIONARY:
			return Color(0.6, 0.55, 0.95);
		default:
			return Color(0.55, 0.7, 0.85);
	}
}

static Color _get_node_color(const HEBlueprint::GraphNode &p_node) {
	switch (p_node.kind) {
		case HEBlueprint::NODE_ENTRY:
			return Color(0.6, 0.2, 0.2);
		case HEBlueprint::NODE_VARIABLE:
		case HEBlueprint::NODE_CONSTANT:
		case HEBlueprint::NODE_ASSIGNMENT:
			return Color(0.2, 0.45, 0.25);
		case HEBlueprint::NODE_CALL:
			return p_node.statement ? Color(0.17, 0.36, 0.6) : Color(0.2, 0.45, 0.45);
		case HEBlueprint::NODE_IF:
		case HEBlueprint::NODE_FOR:
		case HEBlueprint::NODE_WHILE:
		case HEBlueprint::NODE_MATCH:
			return Color(0.4, 0.4, 0.44);
		case HEBlueprint::NODE_AWAIT:
			return Color(0.5, 0.35, 0.6);
		case HEBlueprint::NODE_RETURN:
		case HEBlueprint::NODE_BREAK:
		case HEBlueprint::NODE_CONTINUE:
			return Color(0.55, 0.3, 0.15);
		case HEBlueprint::NODE_OPERATOR:
		case HEBlueprint::NODE_VALUE:
			return Color(0.3, 0.38, 0.45);
		default:
			return Color(0.33, 0.33, 0.33);
	}
}

static const Color FLOW_COLOR = Color(0.95, 0.95, 0.95);

/* Document. */

CodeEdit *HEBlueprintEditor::_get_code() const {
	return ObjectDB::get_instance<CodeEdit>(code_editor);
}

bool HEBlueprintEditor::handles(ScriptEditorBase *p_editor) const {
	CodeEditorBase *editor = Object::cast_to<CodeEditorBase>(p_editor);
	const Ref<GDScript> script = p_editor->get_edited_resource();
	return editor && script.is_valid();
}

void HEBlueprintEditor::edit(ScriptEditorBase *p_editor) {
	CodeEdit *code = p_editor ? Object::cast_to<CodeEdit>(p_editor->get_base_editor()) : nullptr;
	CodeEdit *previous = _get_code();
	if (code == previous && code) {
		_text_changed();
		return;
	}
	if (previous) {
		_save_layout();
		previous->disconnect(SceneStringName(text_changed), callable_mp(this, &HEBlueprintEditor::_text_changed));
		previous->disconnect("text_set", callable_mp(this, &HEBlueprintEditor::_text_changed));
	}
	code_editor = code ? code->get_instance_id() : ObjectID();
	script_editor = p_editor ? p_editor->get_instance_id() : ObjectID();
	if (!code) {
		return;
	}
	code->connect(SceneStringName(text_changed), callable_mp(this, &HEBlueprintEditor::_text_changed));
	code->connect("text_set", callable_mp(this, &HEBlueprintEditor::_text_changed)); // Reloaded from disk.
	script_path = p_editor->get_edited_resource()->get_path();

	const Ref<GDScriptSyntaxHighlighter> highlighter = details->get_syntax_highlighter();
	if (highlighter.is_valid()) {
		highlighter->_set_edited_resource(p_editor->get_edited_resource());
	}

	moved.clear();
	current_graph = -1;
	current_member = -1;
	details_node = -1;
	valid = blueprint.set_source(code->get_text(), script_path, true) == OK;
	_load_layout();
	const String *last = last_graphs.getptr(script_path);
	current_key = last ? *last : String();
	_reload();
}

void HEBlueprintEditor::_show_message(const String &p_text, bool p_error) {
	message->set_text(p_text);
	message->set_visible(!p_text.is_empty());
	message->add_theme_color_override(SceneStringName(font_color), get_theme_color(p_error ? SNAME("error_color") : SNAME("warning_color"), EditorStringName(Editor)));
}

void HEBlueprintEditor::_text_changed() {
	CodeEdit *code = _get_code();
	if (pushing || !code || code->get_text() == blueprint.get_source()) {
		return;
	}
	const HEBlueprint before = blueprint;
	const bool was_valid = valid;
	valid = blueprint.set_source(code->get_text(), script_path, true) == OK;
	if (was_valid && valid) {
		_carry_positions(before);
		_save_layout();
	}
	_reload();
}

// Rebuilds everything shown from the current source.
void HEBlueprintEditor::_reload() {
	if (!valid) {
		_show_message(vformat(TTR("The script has errors and can't be shown as a graph. Line %d: %s"), blueprint.get_error_line(), blueprint.get_error()), true);
	} else {
		_show_message(String(), false);
	}
	graph_edit->set_visible(valid);
	const String indent = blueprint.get_indent_unit();
	details->set_indent_using_spaces(indent != "\t");
	if (indent != "\t") {
		details->set_indent_size(indent.length());
	}
	_update_members();
	_select_member_named(current_key);
}

template <typename F>
bool HEBlueprintEditor::_edit(F p_edit, const String &p_select) {
	const CodeEdit *code = _get_code();
	if (!valid || !code) {
		return false;
	}
	if (code->get_text() != blueprint.get_source()) {
		_text_changed();
		_show_message(TTR("The script changed. Try the edit again."), true);
		return false;
	}
	const HEBlueprint before = blueprint;
	const String details_path = details_node >= 0 && current_graph >= 0 ? before.get_graphs()[current_graph].nodes[details_node].path : String();
	if (p_edit() != OK) {
		const String error = blueprint.get_error();
		blueprint = before;
		_update_graph(); // The fields go back to what the script says.
		_show_message(error, true);
		return false;
	}
	_carry_positions(before);
	_push_source();
	_reload();
	const int selected = _find_path(p_select.is_empty() ? details_path : p_select);
	if (selected > 0) {
		graph_edit->set_selected(views[selected].control);
	}
	_save_layout();
	return true;
}

// Replaces only what changed, as one step of the undo history of the text editor.
void HEBlueprintEditor::_push_source() {
	CodeEdit *code = _get_code();
	const String from = code->get_text();
	const String &to = blueprint.get_source();
	int start = 0;
	const int limit = MIN(from.length(), to.length());
	while (start < limit && from[start] == to[start]) {
		start++;
	}
	int tail = 0;
	while (tail < limit - start && from[from.length() - 1 - tail] == to[to.length() - 1 - tail]) {
		tail++;
	}
	const auto get_place = [&](int p_offset) {
		Point2i place;
		const String before = from.substr(0, p_offset);
		place.y = before.count("\n");
		place.x = p_offset - (before.rfind_char('\n') + 1);
		return place;
	};
	const Point2i first = get_place(start);
	const Point2i last = get_place(from.length() - tail);

	pushing = true;
	code->begin_complex_operation();
	if (first != last) {
		code->remove_text(first.y, first.x, last.y, last.x);
	}
	const String added = to.substr(start, to.length() - tail - start);
	if (!added.is_empty()) {
		code->insert_text(added, first.y, first.x);
	}
	code->end_complex_operation();
	pushing = false;
}

/* Layout cache. */

String HEBlueprintEditor::_get_layout_path() const {
	return EditorPaths::get_singleton()->get_project_data_dir().path_join("he/blueprints").path_join(script_path.md5_text() + ".cfg");
}

void HEBlueprintEditor::_load_layout() {
	Ref<ConfigFile> config;
	config.instantiate();
	const String path = _get_layout_path();
	if (!FileAccess::exists(path) || config->load(path) != OK || config->get_value("layout", "source", String()) != blueprint.get_source().sha256_text()) {
		return;
	}
	const Dictionary functions = config->get_value("layout", "nodes", Dictionary());
	for (const KeyValue<Variant, Variant> &function : functions) {
		const Dictionary nodes = function.value;
		Positions positions;
		for (const KeyValue<Variant, Variant> &node : nodes) {
			if (node.value.get_type() == Variant::VECTOR2) {
				positions[node.key] = node.value;
			}
		}
		moved[function.key] = positions;
	}
}

void HEBlueprintEditor::_save_layout() const {
	if (!valid || script_path.is_empty()) {
		return;
	}
	const String path = _get_layout_path();
	Dictionary functions;
	for (const KeyValue<String, Positions> &function : moved) {
		Dictionary nodes;
		for (const KeyValue<String, Vector2> &node : function.value) {
			nodes[node.key] = node.value;
		}
		if (!nodes.is_empty()) {
			functions[function.key] = nodes;
		}
	}
	if (functions.is_empty()) {
		if (FileAccess::exists(path)) {
			DirAccess::remove_absolute(path);
		}
		return;
	}
	DirAccess::make_dir_recursive_absolute(path.get_base_dir());
	Ref<ConfigFile> config;
	config.instantiate();
	config->set_value("layout", "source", blueprint.get_source().sha256_text());
	config->set_value("layout", "nodes", functions);
	config->save(path);
}

String HEBlueprintEditor::_get_member_key(const HEBlueprint &p_blueprint, int p_member) const {
	String key;
	for (int i = p_member; i >= 0; i = p_blueprint.get_members()[i].parent) {
		key = p_blueprint.get_members()[i].name + (key.is_empty() ? String() : "/" + key);
	}
	return key;
}

// Nodes are known by their place in the function, which edits change. This finds where each one went.
void HEBlueprintEditor::_carry_positions(const HEBlueprint &p_before) {
	HashMap<String, Positions> result;
	const LocalVector<HEBlueprint::Graph> &old_graphs = p_before.get_graphs();
	const LocalVector<HEBlueprint::Graph> &new_graphs = blueprint.get_graphs();
	for (uint32_t g = 0; g < old_graphs.size(); g++) {
		const String key = _get_member_key(p_before, old_graphs[g].member);
		const Positions *positions = moved.getptr(key);
		if (!positions) {
			continue;
		}
		int target = -1;
		for (uint32_t i = 0; i < new_graphs.size() && target < 0; i++) {
			if (_get_member_key(blueprint, new_graphs[i].member) == key) {
				target = i;
			}
		}
		if (target < 0 && new_graphs.size() == old_graphs.size()) {
			target = g; // Renamed.
		}
		if (target < 0) {
			continue;
		}
		const LocalVector<HEBlueprint::GraphNode> &new_nodes = new_graphs[target].nodes;
		const String &old_source = p_before.get_source();
		const String &new_source = blueprint.get_source();
		HashMap<String, LocalVector<int>> by_text;
		for (uint32_t i = 1; i < new_nodes.size(); i++) {
			by_text[new_source.substr(new_nodes[i].start, new_nodes[i].end - new_nodes[i].start)].push_back(i);
		}
		HashSet<int> used;
		Positions carried;
		LocalVector<int> pending;
		for (uint32_t i = 0; i < old_graphs[g].nodes.size(); i++) {
			const HEBlueprint::GraphNode &node = old_graphs[g].nodes[i];
			const String text = old_source.substr(node.start, node.end - node.start);
			int found = i == 0 ? 0 : -1;
			if (const LocalVector<int> *candidates = i > 0 ? by_text.getptr(text) : nullptr) {
				for (const int candidate : *candidates) {
					if (used.has(candidate) || new_nodes[candidate].statement != node.statement) {
						continue;
					}
					if (found < 0 || new_nodes[candidate].path == node.path) {
						found = candidate;
					}
				}
			}
			if (found < 0) {
				pending.push_back(i);
				continue;
			}
			used.insert(found);
			if (const Vector2 *position = positions->getptr(node.path)) {
				carried[new_nodes[found].path] = *position;
			}
		}
		// What is left has a new text: the same kind of node in the same place is the same node.
		for (const int i : pending) {
			const HEBlueprint::GraphNode &node = old_graphs[g].nodes[i];
			const Vector2 *position = positions->getptr(node.path);
			for (uint32_t j = 1; position && j < new_nodes.size(); j++) {
				if (!used.has(j) && new_nodes[j].path == node.path && new_nodes[j].kind == node.kind) {
					carried[node.path] = *position;
					used.insert(j);
					break;
				}
			}
		}
		result[_get_member_key(blueprint, new_graphs[target].member)] = carried;
	}
	moved = result;
}

/* Members. */

struct HEMemberCategory {
	const char *name;
	const char *icon;
	HEBlueprint::MemberKind kind;
	const char *base;
	const char *text;
};

static const HEMemberCategory CATEGORIES[] = {
	{ TTRC("Functions"), "MemberMethod", HEBlueprint::MEMBER_FUNCTION, "new_function", "func %s():\n\tpass" },
	{ TTRC("Variables"), "MemberProperty", HEBlueprint::MEMBER_VARIABLE, "new_variable", "var %s = null" },
	{ TTRC("Signals"), "MemberSignal", HEBlueprint::MEMBER_SIGNAL, "new_signal", "signal %s" },
	{ TTRC("Constants"), "MemberConstant", HEBlueprint::MEMBER_CONSTANT, "NEW_CONSTANT", "const %s = 0" },
	{ TTRC("Enums"), "Enum", HEBlueprint::MEMBER_ENUM, "NewEnum", "enum %s { FIRST, SECOND }" },
	{ TTRC("Classes"), "Script", HEBlueprint::MEMBER_CLASS, "NewClass", "class %s:\n\tpass" },
};

void HEBlueprintEditor::_update_members() {
	rebuilding = true;
	member_tree->clear();
	TreeItem *root = member_tree->create_item();
	if (!valid) {
		rebuilding = false;
		return;
	}
	const LocalVector<HEBlueprint::Member> &members = blueprint.get_members();
	HashMap<int, TreeItem *> items;

	TreeItem *header = member_tree->create_item(root);
	header->set_text(0, vformat("%s (%s)", members[0].name, members[0].detail));
	header->set_icon(0, get_theme_icon(SNAME("Script"), EditorStringName(EditorIcons)));
	header->set_metadata(0, 0);

	for (uint32_t c = 0; c < std_size(CATEGORIES); c++) {
		TreeItem *category = member_tree->create_item(root);
		category->set_text(0, TTR(CATEGORIES[c].name));
		category->set_selectable(0, false);
		category->set_custom_color(0, get_theme_color(SNAME("font_disabled_color"), EditorStringName(Editor)));
		category->add_button(0, get_theme_icon(SNAME("Add"), EditorStringName(EditorIcons)), c, false, TTRC("Add"));
		items[-1 - int(c)] = category;
	}
	const auto add_item = [&](int p_member, TreeItem *p_parent, const StringName &p_icon) {
		const HEBlueprint::Member &member = members[p_member];
		TreeItem *item = member_tree->create_item(p_parent);
		item->set_text(0, member.name);
		item->set_icon(0, get_theme_icon(p_icon, EditorStringName(EditorIcons)));
		item->set_metadata(0, p_member);
		item->set_tooltip_text(0, blueprint.get_member_text(p_member).left(400));
		if (member.kind == HEBlueprint::MEMBER_VARIABLE) {
			item->set_icon_modulate(0, _get_type_color(member.type));
		}
		items[p_member] = item;
	};
	for (uint32_t i = 1; i < members.size(); i++) {
		const HEBlueprint::Member &member = members[i];
		if (member.kind == HEBlueprint::MEMBER_GROUP) {
			continue;
		}
		if (member.kind == HEBlueprint::MEMBER_ACCESSOR) {
			add_item(i, items[member.parent], SNAME("MemberMethod"));
			continue;
		}
		for (uint32_t c = 0; c < std_size(CATEGORIES); c++) {
			if (CATEGORIES[c].kind == member.kind) {
				add_item(i, member.parent >= 0 ? items[member.parent] : items[-1 - int(c)], CATEGORIES[c].icon);
				break;
			}
		}
	}
	rebuilding = false;
}

void HEBlueprintEditor::_select_member_named(const String &p_key) {
	const LocalVector<HEBlueprint::Member> &members = blueprint.get_members();
	int target = -1;
	int first_graph = -1;
	for (uint32_t i = 0; i < members.size(); i++) {
		if (target < 0 && !p_key.is_empty() && _get_member_key(blueprint, i) == p_key) {
			target = i;
		}
		if (members[i].graph >= 0 && (first_graph < 0 || (members[first_graph].kind == HEBlueprint::MEMBER_ACCESSOR && members[i].kind == HEBlueprint::MEMBER_FUNCTION))) {
			first_graph = i;
		}
	}
	if (target < 0) {
		target = first_graph >= 0 ? first_graph : 0;
	}
	_show_member(valid ? target : -1);
}

void HEBlueprintEditor::_show_member(int p_member) {
	const String old_key = current_key;
	const int old_graph = current_graph;
	current_member = p_member;
	details_node = -1;
	current_graph = p_member >= 0 ? blueprint.get_members()[p_member].graph : -1;
	if (p_member >= 0) {
		current_key = _get_member_key(blueprint, p_member);
		last_graphs[script_path] = current_key;
		rebuilding = true;
		for (TreeItem *item = member_tree->get_root(); item; item = item->get_next_in_tree()) {
			if (item->get_metadata(0).get_type() == Variant::INT && int(item->get_metadata(0)) == p_member) {
				// The signal would arrive later, and deselect the node that was being edited.
				member_tree->set_block_signals(true);
				item->select(0);
				member_tree->set_block_signals(false);
			}
		}
		rebuilding = false;
	}
	_update_graph();
	if (current_graph >= 0 && (old_graph < 0 || old_key != current_key)) {
		_center_on(0);
	}

	details->set_editable(p_member >= 0);
	details_title->set_text(p_member >= 0 ? blueprint.get_members()[p_member].name : String());
	details->set_text(p_member >= 0 ? blueprint.get_member_text(p_member) : String());
	apply_button->set_disabled(true);
	code_button->set_disabled(!_get_code());
}

void HEBlueprintEditor::_member_selected() {
	TreeItem *item = member_tree->get_selected();
	if (rebuilding || !item || item->get_metadata(0).get_type() != Variant::INT) {
		return;
	}
	const int member = item->get_metadata(0);
	if (member != current_member || details_node >= 0) {
		_show_member(member);
	}
}

void HEBlueprintEditor::_member_edited() {
	TreeItem *item = member_tree->get_edited();
	if (!item || item->get_metadata(0).get_type() != Variant::INT) {
		return;
	}
	const int member = item->get_metadata(0);
	const String name = item->get_text(0).strip_edges();
	if (name == blueprint.get_members()[member].name) {
		return;
	}
	callable_mp(this, &HEBlueprintEditor::_rename_member).call_deferred(member, name);
}

void HEBlueprintEditor::_rename_member(int p_member, const String &p_name) {
	const String old_key = current_key;
	const String base = _get_member_key(blueprint, p_member).get_base_dir();
	current_key = base.is_empty() ? p_name : base + "/" + p_name;
	if (!_edit([&]() { return blueprint.rename_member(p_member, p_name); })) {
		current_key = old_key;
		const String error = message->get_text();
		_reload();
		_show_message(error, true);
	}
}

void HEBlueprintEditor::_add_member(int p_category) {
	const HEMemberCategory &category = CATEGORIES[p_category];
	const String name = blueprint.get_unique_name(category.base);
	const String old_key = current_key;
	current_key = name;
	if (!_edit([&]() { return blueprint.add_member(category.kind, vformat(category.text, name)); })) {
		current_key = old_key;
	}
}

void HEBlueprintEditor::_member_button(Object *p_item, int p_column, int p_id, MouseButton p_button) {
	if (p_button != MouseButton::LEFT) {
		return;
	}
	if (CATEGORIES[p_id].kind == HEBlueprint::MEMBER_FUNCTION) {
		// The functions that the engine calls are the usual ones to add.
		function_menu->clear();
		overrides.clear();
		function_menu->add_item(TTRC("New Function"), MENU_NEW_FUNCTION);
		HashSet<String> existing;
		for (const HEBlueprint::Member &member : blueprint.get_members()) {
			if (member.parent < 0) {
				existing.insert(member.name);
			}
		}
		String owner = blueprint.get_base_class();
		while (!owner.is_empty()) {
			List<MethodInfo> methods;
			ClassDB::get_virtual_methods(owner, &methods, true);
			bool separated = false;
			for (const MethodInfo &method : methods) {
				if (existing.has(method.name)) {
					continue;
				}
				existing.insert(method.name);
				if (!separated) {
					function_menu->add_separator(owner);
					separated = true;
				}
				Vector<String> arguments;
				const auto get_type = [](const PropertyInfo &p_info) {
					if (p_info.type == Variant::OBJECT) {
						return p_info.class_name == StringName() ? String("Object") : String(p_info.class_name);
					}
					return Variant::get_type_name(p_info.type);
				};
				for (int i = 0; i < method.arguments.size(); i++) {
					const PropertyInfo &argument = method.arguments[i];
					const String name = argument.name.is_empty() ? vformat("argument_%d", i + 1) : argument.name;
					arguments.push_back(argument.type == Variant::NIL ? name : vformat("%s: %s", name, get_type(argument)));
				}
				const bool returns = method.return_val.type != Variant::NIL || (method.return_val.usage & PROPERTY_USAGE_NIL_IS_VARIANT);
				String type = "void";
				String body = "pass";
				if (returns) {
					type = method.return_val.type == Variant::NIL ? String("Variant") : get_type(method.return_val);
					body = "return " + HEBlueprintPalette::get_default_value(method.return_val.type);
				}
				function_menu->add_item(method.name, MENU_OVERRIDE + overrides.size());
				overrides.push_back(vformat("func %s(%s) -> %s:\n\t%s", method.name, String(", ").join(arguments), type, body));
			}
			owner = ClassDB::get_parent_class(owner);
		}
		function_menu->reset_size();
		function_menu->popup(Rect2i(DisplayServer::get_singleton()->mouse_get_position(), Size2i()));
		return;
	}
	callable_mp(this, &HEBlueprintEditor::_add_member).call_deferred(p_id);
}

void HEBlueprintEditor::_member_menu_requested(const Vector2 &p_position, MouseButton p_button) {
	const TreeItem *item = member_tree->get_selected();
	if (p_button != MouseButton::RIGHT || !item || item->get_metadata(0).get_type() != Variant::INT) {
		return;
	}
	const HEBlueprint::Member &member = blueprint.get_members()[item->get_metadata(0)];
	member_menu->set_item_disabled(member_menu->get_item_index(MENU_RENAME), member.name_start < 0);
	member_menu->set_item_disabled(member_menu->get_item_index(MENU_REMOVE), member.kind == HEBlueprint::MEMBER_HEADER);
	member_menu->reset_size();
	member_menu->popup(Rect2i(member_tree->get_screen_position() + p_position, Size2i()));
}

/* Graph. */

int HEBlueprintEditor::_find_id(const StringName &p_name) const {
	for (uint32_t i = 0; i < views.size(); i++) {
		if (views[i].control && views[i].control->get_name() == p_name) {
			return i;
		}
	}
	return -1;
}

int HEBlueprintEditor::_find_path(const String &p_path) const {
	if (current_graph < 0 || p_path.is_empty()) {
		return -1;
	}
	const LocalVector<HEBlueprint::GraphNode> &nodes = blueprint.get_graphs()[current_graph].nodes;
	for (uint32_t i = 0; i < nodes.size() && i < views.size(); i++) {
		if (nodes[i].path == p_path) {
			return i;
		}
	}
	return -1;
}

LocalVector<int> HEBlueprintEditor::_get_selected() const {
	LocalVector<int> selected;
	for (uint32_t i = 1; i < views.size(); i++) {
		if (views[i].control->is_selected()) {
			selected.push_back(i);
		}
	}
	return selected;
}

Control *HEBlueprintEditor::_create_field(int p_node, int p_field) {
	const HEBlueprint::GraphNode &node = blueprint.get_graphs()[current_graph].nodes[p_node];
	const HEBlueprint::Field &field = node.fields[p_field];

	if (field.kind == HEBlueprint::FIELD_OPERATOR) {
		OptionButton *options = memnew(OptionButton);
		options->set_auto_translate_mode(AUTO_TRANSLATE_MODE_DISABLED);
		Vector<String> operators;
		if (node.kind == HEBlueprint::NODE_ASSIGNMENT) {
			operators = String("= += -= *= /= %= **= &= |= ^= <<= >>=").split(" ");
		} else {
			operators = String("+ - * / % ** == != < <= > >= and or in & | ^ << >>").split(" ");
			operators.push_back("not in");
		}
		if (!operators.has(field.text)) {
			operators.push_back(field.text);
		}
		for (const String &name : operators) {
			options->add_item(name);
		}
		options->select(operators.find(field.text));
		options->connect(SceneStringName(item_selected), callable_mp(this, &HEBlueprintEditor::_operator_selected).bind(options, generation, p_node, p_field), CONNECT_DEFERRED);
		return options;
	}
	if (field.kind == HEBlueprint::FIELD_EXPRESSION && field.type == Variant::BOOL && (field.text == "true" || field.text == "false")) {
		CheckBox *check = memnew(CheckBox);
		check->set_pressed_no_signal(field.text == "true");
		check->connect(SceneStringName(toggled), callable_mp(this, &HEBlueprintEditor::_field_toggled).bind(generation, p_node, p_field), CONNECT_DEFERRED);
		return check;
	}

	LineEdit *edit = memnew(LineEdit);
	edit->set_text(field.text);
	edit->set_tooltip_text(field.text);
	edit->set_auto_translate_mode(AUTO_TRANSLATE_MODE_DISABLED);
	edit->set_accessibility_name(field.label);
	if (!field.present) {
		edit->set_placeholder(field.kind == HEBlueprint::FIELD_TYPE ? "Variant" : (field.kind == HEBlueprint::FIELD_TEXT ? field.label : String()));
	}
	if (field.text.length() <= 40) {
		edit->set_expand_to_text_length_enabled(true);
		edit->add_theme_constant_override("minimum_character_width", 4);
	} else {
		edit->set_custom_minimum_size(Size2(300, 0) * EDSCALE);
	}
	edit->connect(SceneStringName(text_submitted), callable_mp(this, &HEBlueprintEditor::_field_submitted).bind(generation, p_node, p_field), CONNECT_DEFERRED);
	edit->connect(SceneStringName(focus_exited), callable_mp(this, &HEBlueprintEditor::_field_exited).bind(edit, generation, p_node, p_field));
	return edit;
}

void HEBlueprintEditor::_create_node(int p_id) {
	const HEBlueprint::GraphNode &node = blueprint.get_graphs()[current_graph].nodes[p_id];
	NodeView &view = views[p_id];
	GraphNode *control = memnew(GraphNode);
	view.control = control;
	control->set_name(vformat("node_%d_%d", generation, p_id));
	control->set_auto_translate_mode(AUTO_TRANSLATE_MODE_DISABLED);
	const CodeEdit *code = _get_code();
	const bool breakpoint = node.statement && p_id > 0 && code && code->is_line_breakpointed(blueprint.get_line(node.start));
	control->set_title((breakpoint ? String::utf8("● ") : String()) + node.title);
	control->set_tooltip_text(blueprint.get_source().substr(node.start, MIN(600, node.end - node.start)));

	const Color color = _get_node_color(node);
	for (const char *style_name : { "titlebar", "titlebar_selected" }) {
		Ref<StyleBoxFlat> style = get_theme_stylebox(style_name, SNAME("GraphNode"));
		if (style.is_valid()) {
			style = style->duplicate();
			style->set_bg_color(color);
			control->add_theme_style_override(style_name, style);
		}
	}
	control->get_titlebar_hbox()->add_theme_color_override(SceneStringName(font_color), Color(1, 1, 1));

	const auto shorten = [](const String &p_text, int p_lines) {
		Vector<String> lines = p_text.split("\n");
		if (lines.size() > p_lines) {
			lines.resize(p_lines);
			lines.push_back("...");
		}
		for (String &line : lines) {
			line = line.replace("\t", "    ");
			if (line.length() > 60) {
				line = line.left(57) + "...";
			}
		}
		return String("\n").join(lines);
	};

	int slot = 0;
	// The flow, or the result of an expression.
	{
		HBoxContainer *row = memnew(HBoxContainer);
		row->set_custom_minimum_size(Size2(0, 24) * EDSCALE);
		control->add_child(row);
		if (node.statement) {
			const bool in = p_id > 0;
			const bool out = p_id == 0 || node.flows;
			control->set_slot(slot, in, PORT_FLOW, FLOW_COLOR, out, PORT_FLOW, FLOW_COLOR);
			if (in) {
				view.inputs.push_back({ Port::NEXT, -1 });
			}
			if (out) {
				view.outputs.push_back(p_id == 0 ? Port{ Port::BRANCH, 0 } : Port{ Port::NEXT, -1 });
			}
		} else {
			const HEBlueprint::Output &output = node.outputs[0];
			Label *label = memnew(Label);
			label->set_text(output.type_name.is_empty() ? output.label : output.type_name);
			label->set_h_size_flags(SIZE_EXPAND_FILL);
			label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
			row->add_child(label);
			control->set_slot(slot, false, PORT_VALUE, Color(), true, PORT_VALUE, _get_type_color(output.type));
			view.outputs.push_back({ Port::OUTPUT, 0 });
		}
		slot++;
	}

	if (!node.comment.is_empty()) {
		Label *comment = memnew(Label);
		comment->set_text(shorten(node.comment, 4));
		comment->add_theme_color_override(SceneStringName(font_color), EDITOR_GET("text_editor/theme/highlighting/comment_color"));
		control->add_child(comment);
		slot++;
	}

	if (node.kind == HEBlueprint::NODE_CODE) {
		Label *text = memnew(Label);
		text->set_text(shorten(blueprint.get_node_text(current_graph, p_id), 12));
		text->add_theme_font_override(SceneStringName(font), get_theme_font(SNAME("source"), EditorStringName(EditorFonts)));
		control->add_child(text);
		slot++;
	}

	for (int r = 1; r <= node.rows; r++, slot++) {
		HBoxContainer *row = memnew(HBoxContainer);
		control->add_child(row);
		int input = -1;
		for (uint32_t f = 0; f < node.fields.size(); f++) {
			const HEBlueprint::Field &field = node.fields[f];
			if (field.row != r) {
				continue;
			}
			const bool connected = field.kind == HEBlueprint::FIELD_EXPRESSION && field.from_node > 0 && !blueprint.get_graphs()[current_graph].nodes[field.from_node].statement;
			if (!field.label.is_empty() && (field.present || field.kind != HEBlueprint::FIELD_TEXT) && field.kind != HEBlueprint::FIELD_NAME && field.kind != HEBlueprint::FIELD_OPERATOR) {
				Label *label = memnew(Label);
				label->set_text(field.label);
				if (!field.present) {
					label->set_modulate(Color(1, 1, 1, 0.5));
				}
				row->add_child(label);
			}
			if (!connected) {
				row->add_child(_create_field(p_id, f));
			}
			if (field.kind == HEBlueprint::FIELD_EXPRESSION && input < 0) {
				input = f;
			}
		}

		Port output;
		String label;
		Color output_color;
		bool has_output = false;
		for (uint32_t b = 0; b < node.branches.size(); b++) {
			if (node.branches[b].row == r) {
				output = { Port::BRANCH, int(b) };
				label = node.branches[b].label;
				output_color = FLOW_COLOR;
				has_output = true;
			}
		}
		for (uint32_t o = 0; o < node.outputs.size() && node.statement; o++) {
			if (node.outputs[o].row == r) {
				output = { Port::OUTPUT, int(o) };
				label = node.outputs[o].label;
				output_color = _get_type_color(node.outputs[o].type);
				has_output = true;
			}
		}
		if (has_output) {
			Label *output_label = memnew(Label);
			output_label->set_text(label);
			output_label->set_h_size_flags(SIZE_EXPAND_FILL);
			output_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
			row->add_child(output_label);
			view.outputs.push_back(output);
		}
		if (input >= 0) {
			view.inputs.push_back({ Port::FIELD, input });
		}
		control->set_slot(slot, input >= 0, PORT_VALUE, input >= 0 ? _get_type_color(node.fields[input].type) : Color(), has_output, output.kind == Port::BRANCH ? PORT_FLOW : PORT_VALUE, output_color);
	}
	graph_edit->add_child(control);
}

void HEBlueprintEditor::_update_graph() {
	rebuilding = true;
	generation++;
	const Vector2 scroll = graph_edit->get_scroll_offset();
	graph_edit->clear_connections();
	for (NodeView &view : views) {
		if (view.control) {
			graph_edit->remove_child(view.control);
			view.control->queue_free();
		}
	}
	views.clear();
	graph_title->set_text(current_graph >= 0 ? blueprint.get_graphs()[current_graph].name : (valid ? TTR("Select a function to see its graph") : String()));
	if (current_graph >= 0) {
		views.resize(blueprint.get_graphs()[current_graph].nodes.size());
		for (uint32_t i = 0; i < views.size(); i++) {
			_create_node(i);
		}
		_connect_nodes();
		_layout();
		_scroll_to(scroll, 2);
	}
	rebuilding = false;
}

void HEBlueprintEditor::_connect_nodes() {
	const LocalVector<HEBlueprint::GraphNode> &nodes = blueprint.get_graphs()[current_graph].nodes;
	const auto find_port = [](const LocalVector<Port> &p_ports, Port::Kind p_kind, int p_index) {
		for (uint32_t i = 0; i < p_ports.size(); i++) {
			if (p_ports[i].kind == p_kind && p_ports[i].index == p_index) {
				return int(i);
			}
		}
		return -1;
	};
	const auto connect_ports = [&](int p_from, int p_from_port, int p_to, int p_to_port) {
		if (p_from_port >= 0 && p_to_port >= 0) {
			graph_edit->connect_node(views[p_from].control->get_name(), p_from_port, views[p_to].control->get_name(), p_to_port);
		}
	};
	for (uint32_t i = 0; i < nodes.size(); i++) {
		for (uint32_t b = 0; b < nodes[i].branches.size(); b++) {
			const LocalVector<int> &statements = nodes[i].branches[b].statements;
			for (uint32_t s = 0; s < statements.size(); s++) {
				if (s == 0) {
					connect_ports(i, find_port(views[i].outputs, Port::BRANCH, b), statements[s], 0);
				} else {
					connect_ports(statements[s - 1], find_port(views[statements[s - 1]].outputs, Port::NEXT, -1), statements[s], 0);
				}
			}
		}
		for (uint32_t f = 0; f < nodes[i].fields.size(); f++) {
			const HEBlueprint::Field &field = nodes[i].fields[f];
			if (field.from_node >= 0) {
				connect_ports(field.from_node, find_port(views[field.from_node].outputs, Port::OUTPUT, field.from_output), i, find_port(views[i].inputs, Port::FIELD, f));
			}
		}
	}
}

LocalVector<int> HEBlueprintEditor::_get_values(int p_id) const {
	LocalVector<int> values;
	const LocalVector<HEBlueprint::GraphNode> &nodes = blueprint.get_graphs()[current_graph].nodes;
	for (const HEBlueprint::Field &field : nodes[p_id].fields) {
		if (field.from_node >= 0 && nodes[field.from_node].parent == p_id && !nodes[field.from_node].statement) {
			values.push_back(field.from_node);
		}
	}
	return values;
}

static float _get_gap() {
	return 50 * EDSCALE;
}

Size2 HEBlueprintEditor::_get_value_size(int p_id) const {
	const Size2 size = views[p_id].control->get_combined_minimum_size();
	Size2 children;
	for (const int value : _get_values(p_id)) {
		const Size2 child = _get_value_size(value);
		children.x = MAX(children.x, child.x);
		children.y += child.y + _get_gap() * 0.4;
	}
	return Size2(size.x + (children.x > 0 ? children.x + _get_gap() : 0), MAX(size.y, children.y));
}

float HEBlueprintEditor::_place_value(int p_id, float p_right, float p_top) {
	const Size2 size = views[p_id].control->get_combined_minimum_size();
	views[p_id].control->set_position_offset(Vector2(p_right - size.x, p_top));
	float top = p_top;
	for (const int value : _get_values(p_id)) {
		top += _place_value(value, p_right - size.x - _get_gap(), top) + _get_gap() * 0.4;
	}
	return MAX(size.y, top - p_top);
}

Size2 HEBlueprintEditor::_place_branch(const HEBlueprint::Branch &p_branch, const Vector2 &p_position) {
	Size2 size;
	for (const int statement : p_branch.statements) {
		const Size2 placed = _place_statement(statement, p_position + Vector2(size.x, 0));
		size.x += placed.x + _get_gap();
		size.y = MAX(size.y, placed.y);
	}
	return size;
}

Size2 HEBlueprintEditor::_place_statement(int p_id, const Vector2 &p_position) {
	const HEBlueprint::GraphNode &node = blueprint.get_graphs()[current_graph].nodes[p_id];
	const Size2 size = views[p_id].control->get_combined_minimum_size();
	// The values go below the line of the flow, at the left of the node that uses them.
	const float lane = 70 * EDSCALE;
	float values_width = 0;
	for (const int value : _get_values(p_id)) {
		values_width = MAX(values_width, _get_value_size(value).x + _get_gap());
	}
	const Vector2 place = p_position + Vector2(values_width, 0);
	views[p_id].control->set_position_offset(place);
	float bottom = place.y + size.y;
	float top = p_position.y + lane;
	for (const int value : _get_values(p_id)) {
		top += _place_value(value, place.x - _get_gap(), top) + _get_gap() * 0.4;
	}
	bottom = MAX(bottom, top);

	float right = place.x + size.x;
	if (p_id == 0) {
		const Size2 body = _place_branch(node.branches[0], Vector2(right + _get_gap(), p_position.y));
		return Size2(right + body.x, MAX(bottom - p_position.y, body.y));
	}
	float branch_top = p_position.y + lane;
	const float branch_left = right + _get_gap();
	for (const HEBlueprint::Branch &branch : node.branches) {
		if (branch.statements.is_empty()) {
			continue;
		}
		const Size2 placed = _place_branch(branch, Vector2(branch_left, branch_top));
		right = MAX(right, branch_left + placed.x);
		branch_top += placed.y + _get_gap();
		bottom = MAX(bottom, branch_top);
	}
	return Size2(right - p_position.x, bottom - p_position.y);
}

void HEBlueprintEditor::_layout() {
	(void)_place_statement(0, Vector2());
	if (const Positions *positions = moved.getptr(current_key)) {
		const LocalVector<HEBlueprint::GraphNode> &nodes = blueprint.get_graphs()[current_graph].nodes;
		for (uint32_t i = 0; i < views.size(); i++) {
			if (const Vector2 *position = positions->getptr(nodes[i].path)) {
				views[i].control->set_position_offset(*position);
			}
		}
	}
}

void HEBlueprintEditor::_center_on(int p_id) {
	const Vector2 margin = Vector2(60, 80) * EDSCALE;
	_scroll_to(views[p_id].control->get_position_offset() * graph_edit->get_zoom() - margin, 2);
}

// The graph only accepts places inside its area, which it updates after the new nodes have their size.
void HEBlueprintEditor::_scroll_to(const Vector2 &p_offset, int p_frames) {
	if (p_frames > 0) {
		callable_mp(this, &HEBlueprintEditor::_scroll_to).call_deferred(p_offset, p_frames - 1);
	} else {
		graph_edit->set_scroll_offset(p_offset);
	}
}

/* Editing. */

void HEBlueprintEditor::_set_field(int p_generation, int p_node, int p_field, const String &p_text) {
	if (p_generation != generation || current_graph < 0) {
		return;
	}
	const HEBlueprint::Field &field = blueprint.get_graphs()[current_graph].nodes[p_node].fields[p_field];
	if (p_text.strip_edges() == field.text) {
		return;
	}
	_edit([&]() { return blueprint.set_field(current_graph, p_node, p_field, p_text); });
}

void HEBlueprintEditor::_field_submitted(const String &p_text, int p_generation, int p_node, int p_field) {
	_set_field(p_generation, p_node, p_field, p_text);
}

void HEBlueprintEditor::_field_exited(LineEdit *p_edit, int p_generation, int p_node, int p_field) {
	if (!rebuilding && p_generation == generation && p_edit->is_inside_tree()) {
		callable_mp(this, &HEBlueprintEditor::_set_field).call_deferred(p_generation, p_node, p_field, p_edit->get_text());
	}
}

void HEBlueprintEditor::_field_toggled(bool p_pressed, int p_generation, int p_node, int p_field) {
	_set_field(p_generation, p_node, p_field, p_pressed ? "true" : "false");
}

void HEBlueprintEditor::_operator_selected(int p_index, Object *p_options, int p_generation, int p_node, int p_field) {
	if (p_generation == generation) {
		_set_field(p_generation, p_node, p_field, Object::cast_to<OptionButton>(p_options)->get_item_text(p_index));
	}
}

void HEBlueprintEditor::_insert(const String &p_text, int p_generation, int p_node, int p_branch, int p_index) {
	if (p_generation != generation || current_graph < 0) {
		return;
	}
	const String path = vformat("%s.%d.%d", blueprint.get_graphs()[current_graph].nodes[p_node].path, p_branch, p_index);
	_edit([&]() { return blueprint.insert_statement(current_graph, p_node, p_branch, p_index, p_text); }, path);
}

// Where a statement goes to run right after another node.
void HEBlueprintEditor::_get_place_after(int p_id, int &r_node, int &r_branch, int &r_index) const {
	const LocalVector<HEBlueprint::GraphNode> &nodes = blueprint.get_graphs()[current_graph].nodes;
	const int statement = p_id > 0 && !nodes[p_id].statement ? nodes[p_id].owner : p_id;
	if (statement <= 0) {
		r_node = 0;
		r_branch = 0;
		r_index = 0;
	} else {
		r_node = nodes[statement].parent;
		r_branch = nodes[statement].branch;
		r_index = nodes[statement].index + 1;
	}
}

void HEBlueprintEditor::_connection_requested(const StringName &p_from, int p_from_port, const StringName &p_to, int p_to_port) {
	callable_mp(this, &HEBlueprintEditor::_connection_applied).call_deferred(generation, _find_id(p_from), p_from_port, _find_id(p_to), p_to_port);
}

void HEBlueprintEditor::_connection_applied(int p_generation, int p_from, int p_from_port, int p_to, int p_to_port) {
	if (p_generation != generation || p_from < 0 || p_to < 0) {
		return;
	}
	const Port from = views[p_from].outputs[p_from_port];
	const Port to = views[p_to].inputs[p_to_port];
	if (from.kind == Port::OUTPUT) {
		if (to.kind == Port::FIELD) {
			_edit([&]() { return blueprint.connect_value(current_graph, p_from, from.index, p_to, to.index); });
		}
		return;
	}
	if (to.kind != Port::NEXT) {
		return;
	}
	int node = p_from;
	int branch = from.index;
	int index = 0;
	if (from.kind == Port::NEXT) {
		_get_place_after(p_from, node, branch, index);
	}
	_edit([&]() { return blueprint.move_statement(current_graph, p_to, node, branch, index); });
}

Point2i HEBlueprintEditor::_to_screen(const Vector2 &p_position) const {
	return graph_edit->get_screen_transform().xform(p_position);
}

void HEBlueprintEditor::_open_statements(const Vector2 &p_position, int p_node, int p_branch, int p_index, const String &p_target, Variant::Type p_type, const String &p_type_name) {
	const LocalVector<int> &statements = blueprint.get_graphs()[current_graph].nodes[p_node].branches[p_branch].statements;
	const int before = p_index > 0 && p_index <= int(statements.size()) ? statements[p_index - 1] : p_node;
	palette->open_statements(_to_screen(p_position), blueprint, current_graph, before, callable_mp(this, &HEBlueprintEditor::_insert).bind(generation, p_node, p_branch, p_index), p_target, p_type, p_type_name);
}

void HEBlueprintEditor::_dropped_from_output(const StringName &p_from, int p_from_port, const Vector2 &p_position) {
	const int id = _find_id(p_from);
	if (id < 0) {
		return;
	}
	const HEBlueprint::GraphNode &node = blueprint.get_graphs()[current_graph].nodes[id];
	const Port port = views[id].outputs[p_from_port];
	int target = id;
	int branch = port.index;
	int index = 0;
	if (port.kind == Port::BRANCH) {
		_open_statements(p_position, target, branch, index);
		return;
	}
	_get_place_after(id, target, branch, index);
	if (port.kind == Port::NEXT) {
		_open_statements(p_position, target, branch, index);
		return;
	}
	const HEBlueprint::Output &output = node.outputs[port.index];
	if (output.name.is_empty()) {
		_show_message(TTR("Connect a value to the pin that should use it."), false);
		return;
	}
	if (id > 0 && !node.branches.is_empty()) {
		// The variable of a loop or a match only exists inside its block.
		target = id;
		index = 0;
		branch = 0;
		for (uint32_t b = 0; b < node.branches.size(); b++) {
			if (node.kind == HEBlueprint::NODE_MATCH && node.branches[b].row <= output.row) {
				branch = b;
			}
		}
	}
	_open_statements(p_position, target, branch, index, output.name, output.type, output.type_name);
}

void HEBlueprintEditor::_dropped_from_input(const StringName &p_to, int p_to_port, const Vector2 &p_position) {
	const int id = _find_id(p_to);
	if (id < 0) {
		return;
	}
	const HEBlueprint::GraphNode &node = blueprint.get_graphs()[current_graph].nodes[id];
	const Port port = views[id].inputs[p_to_port];
	if (port.kind == Port::FIELD) {
		palette->open_values(_to_screen(p_position), blueprint, current_graph, node.statement ? id : node.owner, node.fields[port.index].text, callable_mp(this, &HEBlueprintEditor::_field_submitted).bind(generation, id, port.index));
	} else {
		_open_statements(p_position, node.parent, node.branch, node.index);
	}
}

void HEBlueprintEditor::_popup_requested(const Vector2 &p_position) {
	if (current_graph < 0) {
		return;
	}
	menu_position = p_position;
	const Vector2 mouse = graph_edit->get_global_transform().xform(p_position);
	int target = -1;
	for (int i = int(views.size()) - 1; i >= 0; i--) {
		if (views[i].control->get_global_rect().has_point(mouse)) {
			target = i;
			break;
		}
	}
	if (target < 0) {
		_menu_option(MENU_ADD_AFTER);
		return;
	}
	if (!views[target].control->is_selected()) {
		graph_edit->set_selected(views[target].control);
	}
	const HEBlueprint::GraphNode &node = blueprint.get_graphs()[current_graph].nodes[target];
	node_menu->clear();
	node_menu->add_item(TTRC("Add After..."), MENU_ADD_AFTER);
	if (node.kind == HEBlueprint::NODE_IF) {
		node_menu->add_item(TTRC("Add Else If"), MENU_ADD_BRANCH);
	} else if (node.kind == HEBlueprint::NODE_MATCH) {
		node_menu->add_item(TTRC("Add Case"), MENU_ADD_BRANCH);
	}
	node_menu->add_separator();
	if (target > 0) {
		if (node.statement) {
			node_menu->add_item(TTRC("Cut"), MENU_CUT);
			node_menu->add_item(TTRC("Copy"), MENU_COPY);
		}
		node_menu->add_item(TTRC("Paste After"), MENU_PASTE);
		if (node.statement) {
			node_menu->add_item(TTRC("Duplicate"), MENU_DUPLICATE);
		}
		node_menu->add_item(TTRC("Delete"), MENU_DELETE);
		node_menu->add_separator();
		if (node.statement) {
			node_menu->add_item(TTRC("Toggle Breakpoint"), MENU_BREAKPOINT);
		}
	} else {
		node_menu->add_item(TTRC("Paste After"), MENU_PASTE);
	}
	node_menu->add_item(TTRC("Show in Code"), MENU_SHOW_CODE);
	node_menu->reset_size();
	node_menu->popup(Rect2i(_to_screen(p_position), Size2i()));
}

void HEBlueprintEditor::_menu_option(int p_option) {
	if (p_option >= MENU_OVERRIDE) {
		const String text = overrides[p_option - MENU_OVERRIDE];
		const String old_key = current_key;
		current_key = text.get_slicec('(', 0).trim_prefix("func ");
		if (!_edit([&]() { return blueprint.add_member(HEBlueprint::MEMBER_FUNCTION, text); })) {
			current_key = old_key;
		}
		return;
	}
	switch (p_option) {
		case MENU_NEW_FUNCTION: {
			_add_member(0);
		} break;
		case MENU_ADD_AFTER: {
			int node = 0;
			int branch = 0;
			int index = 0;
			const LocalVector<int> selected = _get_selected();
			if (!selected.is_empty()) {
				_get_place_after(selected[selected.size() - 1], node, branch, index);
			} else if (!views[0].control->is_selected()) {
				index = blueprint.get_graphs()[current_graph].nodes[0].branches[0].statements.size();
			}
			_open_statements(menu_position, node, branch, index);
		} break;
		case MENU_ADD_BRANCH: {
			if (details_node > 0) {
				_edit([&]() { return blueprint.add_branch(current_graph, details_node); });
			}
		} break;
		case MENU_CUT: {
			_cut();
		} break;
		case MENU_COPY: {
			_copy();
		} break;
		case MENU_PASTE: {
			_paste();
		} break;
		case MENU_DUPLICATE: {
			_duplicate();
		} break;
		case MENU_DELETE: {
			_delete_selected();
		} break;
		case MENU_BREAKPOINT: {
			CodeEdit *code = _get_code();
			for (const int id : _get_selected()) {
				const HEBlueprint::GraphNode &node = blueprint.get_graphs()[current_graph].nodes[id];
				if (node.statement && code) {
					const int line = blueprint.get_line(node.start);
					code->set_line_as_breakpoint(line, !code->is_line_breakpointed(line));
				}
			}
			_update_graph();
		} break;
		case MENU_SHOW_CODE:
		case MENU_SHOW_MEMBER_CODE: {
			_show_in_code();
		} break;
		case MENU_RENAME: {
			member_tree->edit_selected(true);
		} break;
		case MENU_REMOVE: {
			if (current_member > 0) {
				_edit([&]() { return blueprint.remove_member(current_member); });
			}
		} break;
	}
}

void HEBlueprintEditor::_node_moved() {
	if (current_graph < 0) {
		return;
	}
	const LocalVector<HEBlueprint::GraphNode> &nodes = blueprint.get_graphs()[current_graph].nodes;
	for (uint32_t i = 0; i < views.size(); i++) {
		if (views[i].control->is_selected()) {
			moved[current_key][nodes[i].path] = views[i].control->get_position_offset();
		}
	}
	_save_layout();
}

void HEBlueprintEditor::_arrange() {
	moved.erase(current_key);
	if (current_graph >= 0) {
		_layout();
		_center_on(0);
		_save_layout();
	}
}

void HEBlueprintEditor::_node_selected(Node *p_node) {
	if (rebuilding || current_graph < 0) {
		return;
	}
	const int id = _find_id(p_node->get_name());
	if (id < 0) {
		return;
	}
	details_node = id;
	const HEBlueprint::GraphNode &node = blueprint.get_graphs()[current_graph].nodes[id];
	details_title->set_text(node.title);
	details->set_text(blueprint.get_node_text(current_graph, id));
	details->set_editable(true);
	apply_button->set_disabled(true);
	code_button->set_disabled(false);
}

void HEBlueprintEditor::_delete_requested(const TypedArray<StringName> &p_nodes) {
	callable_mp(this, &HEBlueprintEditor::_delete_selected).call_deferred();
}

void HEBlueprintEditor::_delete_selected() {
	const LocalVector<int> selected = _get_selected();
	if (!selected.is_empty()) {
		details_node = -1;
		_edit([&]() { return blueprint.remove_nodes(current_graph, selected); });
	}
}

void HEBlueprintEditor::_copy() {
	if (current_graph < 0) {
		return;
	}
	const String text = blueprint.get_nodes_text(current_graph, _get_selected());
	if (!text.is_empty()) {
		DisplayServer::get_singleton()->clipboard_set(text);
	}
}

void HEBlueprintEditor::_cut() {
	if (current_graph < 0 || blueprint.get_nodes_text(current_graph, _get_selected()).is_empty()) {
		return;
	}
	_copy();
	callable_mp(this, &HEBlueprintEditor::_delete_selected).call_deferred();
}

void HEBlueprintEditor::_paste() {
	const String text = DisplayServer::get_singleton()->clipboard_get();
	if (current_graph < 0 || text.strip_edges().is_empty()) {
		return;
	}
	int node = 0;
	int branch = 0;
	int index = blueprint.get_graphs()[current_graph].nodes[0].branches[0].statements.size();
	const LocalVector<int> selected = _get_selected();
	if (!selected.is_empty()) {
		_get_place_after(selected[selected.size() - 1], node, branch, index);
	}
	callable_mp(this, &HEBlueprintEditor::_insert).call_deferred(text.strip_edges(false, true), generation, node, branch, index);
}

void HEBlueprintEditor::_duplicate() {
	const LocalVector<int> selected = _get_selected();
	if (selected.is_empty()) {
		return;
	}
	const String text = blueprint.get_nodes_text(current_graph, selected);
	if (text.is_empty()) {
		return;
	}
	int node = 0;
	int branch = 0;
	int index = 0;
	_get_place_after(selected[selected.size() - 1], node, branch, index);
	callable_mp(this, &HEBlueprintEditor::_insert).call_deferred(text, generation, node, branch, index);
}

void HEBlueprintEditor::_details_changed() {
	apply_button->set_disabled(false);
}

void HEBlueprintEditor::_apply_details() {
	const String text = details->get_text();
	const int node = details_node;
	const int member = current_member;
	bool applied = false;
	if (node >= 0) {
		applied = _edit([&]() { return blueprint.set_node_text(current_graph, node, text); });
	} else if (member >= 0) {
		applied = _edit([&]() { return blueprint.set_member_text(member, text); });
	}
	if (!applied && details_node == node && current_member == member) {
		details->set_text(text); // Still there to be fixed.
	}
}

void HEBlueprintEditor::_show_in_code() {
	const ScriptEditorBase *editor = ObjectDB::get_instance<ScriptEditorBase>(script_editor);
	if (!editor) {
		return;
	}
	if (!valid) {
		ScriptEditor::get_singleton()->edit(editor->get_edited_resource(), MAX(0, blueprint.get_error_line() - 1), 0);
		return;
	}
	int offset = 0;
	if (details_node >= 0 && current_graph >= 0) {
		offset = blueprint.get_graphs()[current_graph].nodes[details_node].start;
	} else if (current_member >= 0) {
		offset = blueprint.get_members()[current_member].start;
	}
	ScriptEditor::get_singleton()->edit(editor->get_edited_resource(), blueprint.get_line(offset), 0);
}

void HEBlueprintEditor::shortcut_input(const Ref<InputEvent> &p_event) {
	const Control *focused = get_viewport()->gui_get_focus_owner();
	if (!is_visible_in_tree() || !focused || !is_ancestor_of(focused) || !p_event->is_pressed()) {
		return;
	}
	CodeEdit *code = _get_code();
	if (code && p_event->is_action("ui_undo", true)) {
		code->undo();
		accept_event();
	} else if (code && p_event->is_action("ui_redo", true)) {
		code->redo();
		accept_event();
	}
}

void HEBlueprintEditor::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_THEME_CHANGED: {
			details->add_theme_font_override(SceneStringName(font), get_theme_font(SNAME("source"), EditorStringName(EditorFonts)));
			details->add_theme_font_size_override(SceneStringName(font_size), get_theme_font_size(SNAME("source_size"), EditorStringName(EditorFonts)));
			graph_edit->set_minimap_opacity(EDITOR_GET("editors/visual_editors/minimap_opacity"));
			graph_edit->set_connection_lines_curvature(EDITOR_GET("editors/visual_editors/lines_curvature"));
			if (valid && _get_code()) {
				_reload();
			}
		} break;
	}
}

HEBlueprintView *HEBlueprintEditor::create() {
	return memnew(HEBlueprintEditor);
}

HEBlueprintEditor::HEBlueprintEditor() {
	set_process_shortcut_input(true);

	VBoxContainer *content = memnew(VBoxContainer);
	add_child(content);

	main_split = memnew(HSplitContainer);
	main_split->set_v_size_flags(SIZE_EXPAND_FILL);
	content->add_child(main_split);

	member_tree = memnew(Tree);
	member_tree->set_custom_minimum_size(Size2(200, 0) * EDSCALE);
	member_tree->set_hide_root(true);
	member_tree->set_allow_rmb_select(true);
	member_tree->set_auto_translate_mode(AUTO_TRANSLATE_MODE_DISABLED);
	member_tree->set_accessibility_name(TTRC("Members"));
	member_tree->connect(SceneStringName(item_selected), callable_mp(this, &HEBlueprintEditor::_member_selected), CONNECT_DEFERRED);
	member_tree->connect("item_edited", callable_mp(this, &HEBlueprintEditor::_member_edited));
	member_tree->connect("button_clicked", callable_mp(this, &HEBlueprintEditor::_member_button));
	member_tree->connect("item_mouse_selected", callable_mp(this, &HEBlueprintEditor::_member_menu_requested));
	main_split->add_child(member_tree);

	HSplitContainer *right_split = memnew(HSplitContainer);
	right_split->set_h_size_flags(SIZE_EXPAND_FILL);
	main_split->add_child(right_split);

	PanelContainer *graph_panel = memnew(PanelContainer);
	graph_panel->set_h_size_flags(SIZE_EXPAND_FILL);
	graph_panel->set_stretch_ratio(3);
	right_split->add_child(graph_panel);
	graph_edit = memnew(GraphEdit);
	graph_edit->set_custom_minimum_size(Size2(300, 200) * EDSCALE);
	graph_edit->set_show_arrange_button(false);
	graph_edit->set_minimap_size(Vector2(200, 130) * EDSCALE);
	graph_edit->set_zoom_min(0.15);
	graph_panel->add_child(graph_edit);
	graph_edit->connect("connection_request", callable_mp(this, &HEBlueprintEditor::_connection_requested));
	graph_edit->connect("connection_to_empty", callable_mp(this, &HEBlueprintEditor::_dropped_from_output));
	graph_edit->connect("connection_from_empty", callable_mp(this, &HEBlueprintEditor::_dropped_from_input));
	graph_edit->connect("popup_request", callable_mp(this, &HEBlueprintEditor::_popup_requested));
	graph_edit->connect("end_node_move", callable_mp(this, &HEBlueprintEditor::_node_moved));
	graph_edit->connect("node_selected", callable_mp(this, &HEBlueprintEditor::_node_selected));
	graph_edit->connect("delete_nodes_request", callable_mp(this, &HEBlueprintEditor::_delete_requested));
	graph_edit->connect("copy_nodes_request", callable_mp(this, &HEBlueprintEditor::_copy));
	graph_edit->connect("cut_nodes_request", callable_mp(this, &HEBlueprintEditor::_cut));
	graph_edit->connect("paste_nodes_request", callable_mp(this, &HEBlueprintEditor::_paste));
	graph_edit->connect("duplicate_nodes_request", callable_mp(this, &HEBlueprintEditor::_duplicate));

	HBoxContainer *toolbar = graph_edit->get_menu_hbox();
	graph_title = memnew(Label);
	graph_title->set_auto_translate_mode(AUTO_TRANSLATE_MODE_DISABLED);
	toolbar->add_child(graph_title);
	toolbar->move_child(graph_title, 0);
	VSeparator *separator = memnew(VSeparator);
	toolbar->add_child(separator);
	toolbar->move_child(separator, 1);
	Button *arrange = memnew(Button);
	arrange->set_theme_type_variation(SceneStringName(FlatButton));
	arrange->set_text(TTRC("Arrange"));
	arrange->set_tooltip_text(TTRC("Forget the nodes moved by hand and lay out the graph again."));
	arrange->connect(SceneStringName(pressed), callable_mp(this, &HEBlueprintEditor::_arrange));
	toolbar->add_child(arrange);

	VBoxContainer *side = memnew(VBoxContainer);
	side->set_custom_minimum_size(Size2(220, 0) * EDSCALE);
	side->set_h_size_flags(SIZE_EXPAND_FILL);
	right_split->add_child(side);
	details_title = memnew(Label);
	details_title->set_auto_translate_mode(AUTO_TRANSLATE_MODE_DISABLED);
	details_title->set_theme_type_variation("HeaderSmall");
	details_title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	side->add_child(details_title);
	details = memnew(CodeEdit);
	details->set_v_size_flags(SIZE_EXPAND_FILL);
	details->set_accessibility_name(TTRC("Code"));
	details->set_draw_tabs(true);
	details->set_auto_indent_enabled(true);
	Ref<GDScriptSyntaxHighlighter> highlighter;
	highlighter.instantiate();
	details->set_syntax_highlighter(highlighter);
	details->connect(SceneStringName(text_changed), callable_mp(this, &HEBlueprintEditor::_details_changed));
	side->add_child(details);
	HBoxContainer *actions = memnew(HBoxContainer);
	side->add_child(actions);
	apply_button = memnew(Button);
	apply_button->set_text(TTRC("Apply"));
	apply_button->set_disabled(true);
	apply_button->connect(SceneStringName(pressed), callable_mp(this, &HEBlueprintEditor::_apply_details));
	actions->add_child(apply_button);
	code_button = memnew(Button);
	code_button->set_text(TTRC("Show in Code"));
	code_button->set_disabled(true);
	code_button->connect(SceneStringName(pressed), callable_mp(this, &HEBlueprintEditor::_show_in_code));
	actions->add_child(code_button);

	message = memnew(Label);
	message->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	message->set_auto_translate_mode(AUTO_TRANSLATE_MODE_DISABLED);
	message->hide();
	content->add_child(message);

	palette = memnew(HEBlueprintPalette);
	add_child(palette);
	node_menu = memnew(PopupMenu);
	node_menu->connect(SceneStringName(id_pressed), callable_mp(this, &HEBlueprintEditor::_menu_option), CONNECT_DEFERRED);
	add_child(node_menu);
	function_menu = memnew(PopupMenu);
	add_child(function_menu);
	function_menu->connect(SceneStringName(id_pressed), callable_mp(this, &HEBlueprintEditor::_menu_option), CONNECT_DEFERRED);
	member_menu = memnew(PopupMenu);
	member_menu->add_item(TTRC("Rename"), MENU_RENAME);
	member_menu->add_item(TTRC("Delete"), MENU_REMOVE);
	member_menu->add_separator();
	member_menu->add_item(TTRC("Show in Code"), MENU_SHOW_MEMBER_CODE);
	member_menu->connect(SceneStringName(id_pressed), callable_mp(this, &HEBlueprintEditor::_menu_option), CONNECT_DEFERRED);
	add_child(member_menu);
}
