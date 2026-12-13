/**************************************************************************/
/*  he_mcp_ops.h                                                          */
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

#include "core/io/dir_access.h"
#include "core/io/resource.h"
#include "editor/mcp/he_mcp_tools.h"

class Animation;
class AnimationPlayer;
class EditorUndoRedoManager;
class ScriptEditorDebugger;

#define HE_MCP_OP [](HEMCPTools *t, HEMCPOps::Call c)

// Operations of the grouped tools, and what they share.
class HEMCPOps {
public:
	typedef const Ref<HEMCPCall> &Call;
	typedef Vector<Pair<String, Variant>> Changes;

	static Node *get_root();
	static String get_string(Call p_call, const String &p_name, const String &p_default = String()) { return p_call->arguments.get(p_name, p_default); }

	// All of these set the error of the call when they fail.
	static Node *get_node(HEMCPTools *p_tools, Call p_call, const String &p_argument, const StringName &p_class = StringName(), bool p_edit = true);
	static bool check_path(HEMCPTools *p_tools, Call p_call, const String &p_path, bool p_write = false);
	static Ref<Resource> load_resource(HEMCPTools *p_tools, Call p_call, const String &p_path, const StringName &p_class = SNAME("Resource"));
	static Ref<Resource> create_resource(HEMCPTools *p_tools, Call p_call, const String &p_class, const Dictionary &p_properties, const StringName &p_base = SNAME("Resource"));
	static bool store_resource(HEMCPTools *p_tools, Call p_call, const Ref<Resource> &p_resource, const String &p_path, bool p_overwrite);
	static bool convert(HEMCPTools *p_tools, Call p_call, const String &p_name, Variant::Type p_type, const Variant &p_value, Variant &r_value);
	static bool convert_properties(HEMCPTools *p_tools, Call p_call, Object *p_object, const Dictionary &p_properties, Changes &r_changes);
	static bool set_properties(HEMCPTools *p_tools, Call p_call, Object *p_object, const Dictionary &p_properties);

	// Changes that can be undone.
	static EditorUndoRedoManager *begin(const String &p_action);
	static void add_changes(EditorUndoRedoManager *p_undo_redo, Object *p_object, const Changes &p_changes);
	static void add_node(EditorUndoRedoManager *p_undo_redo, Node *p_parent, Node *p_node);
	static void change_resource(EditorUndoRedoManager *p_undo_redo, const Ref<Resource> &p_resource, const Ref<Resource> &p_changed);
	static bool change(HEMCPTools *p_tools, Call p_call, Object *p_object, const Dictionary &p_properties, const String &p_action);
	static Node *instantiate(Call p_call, const String &p_class);
	static ScriptEditorDebugger *get_debugger();
	static bool require_game(Call p_call);
	static bool convert_property(HEMCPTools *p_tools, Object *p_object, const String &p_property, const Variant &p_value, Variant &r_value, String &r_error) { return p_tools->_convert_property(p_object, p_property, p_value, r_value, r_error); }
	static void start_preview(HEMCPTools *p_tools, AnimationPlayer *p_player, const Ref<Animation> &p_clip);
	static void stop_preview(HEMCPTools *p_tools, ObjectID p_player);
	static void stop_previews(HEMCPTools *p_tools);
	static bool is_paused(HEMCPTools *p_tools) { return p_tools->break_active; }
	static String get_pause_reason(HEMCPTools *p_tools) { return p_tools->break_reason; }
	static int64_t new_request(HEMCPTools *p_tools) { return p_tools->next_request++; }
	static bool take_reply(HEMCPTools *p_tools, int64_t p_request, bool &r_ok, Variant &r_result);
	// Finishes the call with the description of the new node.
	static void finish_node(HEMCPTools *p_tools, Call p_call, Node *p_node);
	static void create_node(HEMCPTools *p_tools, Call p_call, Node *p_parent, Node *p_node);

	// Puts a new resource in a property of a node, given as `path` and `property`, or in a file, given as `save_path`.
	static void deliver_resource(HEMCPTools *p_tools, Call p_call, const Ref<Resource> &p_resource);

	static Variant to_json(const Variant &p_value, const Node *p_root = nullptr) { return HEMCPTools::to_json(p_value, p_root); }
	static Dictionary describe(Object *p_object, bool p_all = false);
	static int find_name(const String &p_name, const Vector<String> &p_names); // Ignores case, spaces and underscores.
	static bool get_choice(Call p_call, const String &p_argument, const Vector<String> &p_choices, int &r_index, int p_default = -1);

	static void register_scene(HEMCPTools *p_tools);
	static void register_project(HEMCPTools *p_tools);
	static void register_assets(HEMCPTools *p_tools);
	static void register_materials(HEMCPTools *p_tools);
	static void register_animation(HEMCPTools *p_tools);
	static void register_world(HEMCPTools *p_tools);
	static void register_game(HEMCPTools *p_tools);
};
