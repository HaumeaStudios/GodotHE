/**************************************************************************/
/*  he_blueprint_editor.h                                                 */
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

#include "he_blueprint.h"

#include "core/object/object_id.h"
#include "core/templates/hash_map.h"
#include "editor/script/he_blueprint_view.h"

class Button;
class CodeEdit;
class GraphEdit;
class GraphNode;
class HEBlueprintPalette;
class HSplitContainer;
class Label;
class LineEdit;
class PopupMenu;
class Tree;
class TreeItem;

// Shows a script as graphs. The text editor of the script stays as the only document: edits go to it, so
// saving, undoing and reloading work as always, and any change of the text shows up here.
class HEBlueprintEditor : public HEBlueprintView {
	GDCLASS(HEBlueprintEditor, HEBlueprintView);

	enum {
		PORT_FLOW,
		PORT_VALUE,
	};

	enum MenuOption {
		MENU_ADD_AFTER,
		MENU_ADD_BRANCH,
		MENU_CUT,
		MENU_COPY,
		MENU_PASTE,
		MENU_DUPLICATE,
		MENU_DELETE,
		MENU_BREAKPOINT,
		MENU_SHOW_CODE,
		MENU_RENAME,
		MENU_REMOVE,
		MENU_SHOW_MEMBER_CODE,
		MENU_NEW_FUNCTION,
		MENU_OVERRIDE = 1000,
	};

	struct Port {
		enum Kind {
			NEXT,
			BRANCH,
			OUTPUT,
			FIELD,
		};
		Kind kind = NEXT;
		int index = -1;
	};

	struct NodeView {
		GraphNode *control = nullptr;
		LocalVector<Port> inputs;
		LocalVector<Port> outputs;
	};

	typedef HashMap<String, Vector2> Positions;

	HEBlueprint blueprint;
	bool valid = false;
	ObjectID script_editor;
	ObjectID code_editor;
	String script_path;
	HashMap<String, String> last_graphs;

	int current_graph = -1;
	int current_member = -1;
	String current_key;
	LocalVector<NodeView> views;
	HashMap<String, Positions> moved; // Nodes placed by hand, by function.
	int generation = 0;
	bool rebuilding = false;
	bool pushing = false;
	int details_node = -1;
	Vector2 menu_position;

	HSplitContainer *main_split = nullptr;
	Tree *member_tree = nullptr;
	GraphEdit *graph_edit = nullptr;
	Label *graph_title = nullptr;
	Label *message = nullptr;
	Label *details_title = nullptr;
	CodeEdit *details = nullptr;
	Button *apply_button = nullptr;
	Button *code_button = nullptr;
	HEBlueprintPalette *palette = nullptr;
	PopupMenu *node_menu = nullptr;
	PopupMenu *member_menu = nullptr;
	PopupMenu *function_menu = nullptr;
	LocalVector<String> overrides;

	CodeEdit *_get_code() const;
	String _get_member_key(const HEBlueprint &p_blueprint, int p_member) const;
	void _show_message(const String &p_text, bool p_error);

	template <typename F>
	bool _edit(F p_edit, const String &p_select = String());
	void _push_source();
	void _text_changed();
	void _reload();
	void _carry_positions(const HEBlueprint &p_before);

	String _get_layout_path() const;
	void _load_layout();
	void _save_layout() const;

	void _update_members();
	void _member_selected();
	void _member_edited();
	void _rename_member(int p_member, const String &p_name);
	void _add_member(int p_category);
	void _member_button(Object *p_item, int p_column, int p_id, MouseButton p_button);
	void _member_menu_requested(const Vector2 &p_position, MouseButton p_button);
	void _show_member(int p_member);
	void _select_member_named(const String &p_key);

	void _update_graph();
	void _create_node(int p_id);
	Control *_create_field(int p_node, int p_field);
	void _connect_nodes();
	void _layout();
	Size2 _get_value_size(int p_id) const;
	float _place_value(int p_id, float p_right, float p_top);
	Size2 _place_statement(int p_id, const Vector2 &p_position);
	Size2 _place_branch(const HEBlueprint::Branch &p_branch, const Vector2 &p_position);
	LocalVector<int> _get_values(int p_id) const;
	void _center_on(int p_id);
	void _scroll_to(const Vector2 &p_offset, int p_frames);

	int _find_id(const StringName &p_name) const;
	LocalVector<int> _get_selected() const;
	int _find_path(const String &p_path) const;
	void _get_place_after(int p_id, int &r_node, int &r_branch, int &r_index) const;

	void _field_submitted(const String &p_text, int p_generation, int p_node, int p_field);
	void _field_exited(LineEdit *p_edit, int p_generation, int p_node, int p_field);
	void _field_toggled(bool p_pressed, int p_generation, int p_node, int p_field);
	void _operator_selected(int p_index, Object *p_options, int p_generation, int p_node, int p_field);
	void _set_field(int p_generation, int p_node, int p_field, const String &p_text);
	void _insert(const String &p_text, int p_generation, int p_node, int p_branch, int p_index);

	void _connection_requested(const StringName &p_from, int p_from_port, const StringName &p_to, int p_to_port);
	void _connection_applied(int p_generation, int p_from, int p_from_port, int p_to, int p_to_port);
	void _dropped_from_output(const StringName &p_from, int p_from_port, const Vector2 &p_position);
	void _dropped_from_input(const StringName &p_to, int p_to_port, const Vector2 &p_position);
	void _popup_requested(const Vector2 &p_position);
	void _open_statements(const Vector2 &p_position, int p_node, int p_branch, int p_index, const String &p_target = String(), Variant::Type p_type = Variant::NIL, const String &p_type_name = String());
	void _node_moved();
	void _node_selected(Node *p_node);
	void _delete_requested(const TypedArray<StringName> &p_nodes);
	void _delete_selected();
	void _copy();
	void _cut();
	void _paste();
	void _duplicate();
	void _arrange();
	void _menu_option(int p_option);
	void _apply_details();
	void _details_changed();
	void _show_in_code();

	Point2i _to_screen(const Vector2 &p_position) const;

protected:
	void _notification(int p_what);
	virtual void shortcut_input(const Ref<InputEvent> &p_event) override;

public:
	virtual bool handles(ScriptEditorBase *p_editor) const override;
	virtual void edit(ScriptEditorBase *p_editor) override;

	static HEBlueprintView *create();

	HEBlueprintEditor();
};
