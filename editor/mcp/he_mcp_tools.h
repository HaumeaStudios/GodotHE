/**************************************************************************/
/*  he_mcp_tools.h                                                        */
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

#include "core/object/ref_counted.h"
#include "core/templates/list.h"
#include "core/variant/typed_dictionary.h"

class EditorUndoRedoManager;
class Image;
class Node;

// A tool call. Tools that wait for the running game stay pending and are polled every frame.
class HEMCPCall : public RefCounted {
	GDCLASS(HEMCPCall, RefCounted);

public:
	String tool;
	String operation; // Only in grouped tools.
	Dictionary arguments;
	bool read_only = false;
	bool in_batch = false;
	uint64_t deadline = 0;
	int stage = 0;
	int64_t token = 0;

	bool done = false;
	bool failed = false;
	Array content;

	void finish(const Variant &p_result);
	void finish_image(const Ref<Image> &p_image, int p_max_size);
	void fail(const String &p_message);
	void wait(uint64_t p_msec);
};

class HEMCPTools : public Object {
	GDCLASS(HEMCPTools, Object);

public:
	enum Access {
		ACCESS_READ_ONLY,
		ACCESS_FULL,
	};

	typedef void (*OperationFunc)(HEMCPTools *p_tools, const Ref<HEMCPCall> &p_call);

private:
	friend class HEMCPOps;

	typedef void (HEMCPTools::*ToolFunc)(const Ref<HEMCPCall> &p_call);

	struct Param {
		String name;
		String type;
		bool required = false;
	};

	struct Operation {
		OperationFunc start = nullptr;
		OperationFunc poll = nullptr;
		Access access = ACCESS_READ_ONLY;
		Vector<Param> params;
		String description;
	};

	struct Tool {
		ToolFunc start = nullptr;
		ToolFunc poll = nullptr;
		Access access = ACCESS_READ_ONLY;
		String description;
		Dictionary schema;
		HashMap<String, Operation> operations; // Grouped tools run one of these.
		Vector<String> operation_order;
	};

	struct LogEntry {
		int64_t index = 0;
		String source;
		String type;
		String text;
	};

	static HEMCPTools *singleton;

	HashMap<String, Tool> tools;
	Vector<String> tool_order;

	List<LogEntry> logs;
	int64_t next_log = 1;

	bool break_active = false;
	String break_reason;
	Array stack_frames;
	Array stack_variables;
	int stack_variables_expected = -1;
	int64_t tree_updates = 0;
	Array inspected;
	int64_t inspect_updates = 0;
	int64_t next_screenshot = int64_t(1) << 40;
	Dictionary screenshots;
	int64_t next_request = 1;
	Dictionary replies; // Of the running game.
	struct PreviewValue {
		ObjectID object;
		NodePath property;
		Variant value;
	};
	HashMap<ObjectID, List<PreviewValue>> previews; // What was there before the clips that play.

	void _add_tool(const String &p_name, Access p_access, ToolFunc p_start, ToolFunc p_poll, const String &p_description, const Array &p_params);
	void _add_group(const String &p_name, const String &p_description);
	void _add_operation(const String &p_group, const String &p_name, Access p_access, const String &p_params, const String &p_description, OperationFunc p_start, OperationFunc p_poll = nullptr);
	static bool _is_type(const String &p_type, const Variant &p_value);
	static Dictionary _type_schema(const String &p_type);
	void _batch(const Ref<HEMCPCall> &p_call);
	void _log(const String &p_source, const String &p_type, const String &p_text);
	void _debug_data(const String &p_message, const Array &p_data);
	void _session_started();
	void _session_stopped();

	Node *_get_node(const Ref<HEMCPCall> &p_call, const String &p_argument, bool p_required = true) const;
	static String _get_path_error(const String &p_path, bool p_write);
	bool _check_path(const Ref<HEMCPCall> &p_call, const String &p_path, bool p_write) const;
	bool _check_owned(const Ref<HEMCPCall> &p_call, Node *p_node) const;
	bool _check_editable(const Ref<HEMCPCall> &p_call, Node *p_node) const;
	bool _convert_value(const PropertyInfo &p_info, const Variant &p_value, Variant &r_value, String &r_error) const;
	bool _convert_property(Object *p_object, const String &p_property, const Variant &p_value, Variant &r_value, String &r_error) const;
	bool _apply_properties(const Ref<HEMCPCall> &p_call, Object *p_object, const Dictionary &p_properties) const;
	Dictionary _describe_node(Node *p_node, Node *p_root, int p_depth, int &r_budget) const;
	Dictionary _validate_source(const String &p_path, const String &p_source) const;
	void _collect_files(const String &p_dir, bool p_recursive, const String &p_pattern, Vector<String> &r_files) const;
	Error _store_file(const String &p_path, const String &p_content) const;
	void _set_node_owner(Node *p_node, Node *p_owner) const;
	void _finish_script(const Ref<HEMCPCall> &p_call, const String &p_path, const String &p_content);

	void _editor_state(const Ref<HEMCPCall> &p_call);
	void _scene_tree(const Ref<HEMCPCall> &p_call);
	void _node_get(const Ref<HEMCPCall> &p_call);
	void _class_docs(const Ref<HEMCPCall> &p_call);
	void _list_files(const Ref<HEMCPCall> &p_call);
	void _read_file(const Ref<HEMCPCall> &p_call);
	void _search_files(const Ref<HEMCPCall> &p_call);
	void _validate_script(const Ref<HEMCPCall> &p_call);
	void _read_logs(const Ref<HEMCPCall> &p_call);
	void _screenshot(const Ref<HEMCPCall> &p_call);
	void _screenshot_poll(const Ref<HEMCPCall> &p_call);
	void _project_setting_get(const Ref<HEMCPCall> &p_call);
	void _game_tree(const Ref<HEMCPCall> &p_call);
	void _game_tree_poll(const Ref<HEMCPCall> &p_call);
	void _game_inspect(const Ref<HEMCPCall> &p_call);
	void _game_inspect_poll(const Ref<HEMCPCall> &p_call);
	void _debug_state(const Ref<HEMCPCall> &p_call);
	void _debug_state_poll(const Ref<HEMCPCall> &p_call);

	void _scene_open(const Ref<HEMCPCall> &p_call);
	void _scene_new(const Ref<HEMCPCall> &p_call);
	void _scene_save(const Ref<HEMCPCall> &p_call);
	void _node_add(const Ref<HEMCPCall> &p_call);
	void _node_set(const Ref<HEMCPCall> &p_call);
	void _node_remove(const Ref<HEMCPCall> &p_call);
	void _node_move(const Ref<HEMCPCall> &p_call);
	void _node_rename(const Ref<HEMCPCall> &p_call);
	void _signal_connect(const Ref<HEMCPCall> &p_call);
	void _undo(const Ref<HEMCPCall> &p_call);
	void _redo(const Ref<HEMCPCall> &p_call);
	void _script_write(const Ref<HEMCPCall> &p_call);
	void _script_edit(const Ref<HEMCPCall> &p_call);
	void _project_setting_set(const Ref<HEMCPCall> &p_call);
	void _run(const Ref<HEMCPCall> &p_call);
	void _run_poll(const Ref<HEMCPCall> &p_call);
	void _stop(const Ref<HEMCPCall> &p_call);
	void _breakpoint_set(const Ref<HEMCPCall> &p_call);
	void _debug_control(const Ref<HEMCPCall> &p_call);

public:
	static HEMCPTools *get_singleton() { return singleton; }

	static Variant to_json(const Variant &p_value, const Node *p_root = nullptr, int p_depth = 0);
	// Like JSON::stringify, but control characters are escaped as strict parsers need.
	static String stringify(const Variant &p_value, const String &p_indent = String());
	static void push_editor_log(const String &p_text, int p_type);

	void setup();
	Array list_tools(Access p_access) const;
	bool has_tool(const String &p_name) const { return tools.has(p_name); }
	Access get_tool_access(const String &p_name) const { return tools[p_name].access; }

	void start(const Ref<HEMCPCall> &p_call);
	void poll(const Ref<HEMCPCall> &p_call);

	HEMCPTools();
	~HEMCPTools();
};
