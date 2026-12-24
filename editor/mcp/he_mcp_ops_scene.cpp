/**************************************************************************/
/*  he_mcp_ops_scene.cpp                                                  */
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

#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/object/class_db.h"
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/mcp/he_mcp_ops.h"
#include "editor/script/script_editor_plugin.h"
#include "scene/2d/camera_2d.h"
#include "scene/3d/camera_3d.h"
#include "scene/3d/visual_instance_3d.h"
#include "scene/gui/control.h"
#include "scene/gui/rich_text_label.h"
#include "scene/main/window.h"
#include "scene/resources/theme.h"

#include "modules/modules_enabled.gen.h" // For gdscript.

static const Vector<String> &get_anchor_presets() {
	static const Vector<String> presets = { "top_left", "top_right", "bottom_left", "bottom_right", "center_left", "center_top", "center_right", "center_bottom", "center", "left_wide", "top_wide", "right_wide", "bottom_wide", "vcenter_wide", "hcenter_wide", "full_rect" };
	return presets;
}

static void collect_nodes(Node *p_node, Vector<Node *> &r_nodes) {
	r_nodes.push_back(p_node);
	for (int i = 0; i < p_node->get_child_count(false); i++) {
		collect_nodes(p_node->get_child(i, false), r_nodes);
	}
}

static Dictionary describe_camera(Node *p_camera) {
	Dictionary result;
	result["path"] = String(HEMCPOps::get_root()->get_path_to(p_camera));
	result["class"] = p_camera->get_class();
	result["current"] = p_camera->is_class("Camera3D") ? bool(p_camera->get("current")) : bool(p_camera->call("is_current"));
	result["properties"] = HEMCPOps::describe(p_camera);
	return result;
}

// Only one camera of a kind can be the current one.
static void make_current(EditorUndoRedoManager *p_undo_redo, Node *p_camera) {
	if (!p_camera->is_class("Camera3D")) {
		return;
	}
	Vector<Node *> nodes;
	collect_nodes(HEMCPOps::get_root(), nodes);
	for (Node *node : nodes) {
		if (node != p_camera && node->is_class("Camera3D") && bool(node->get("current"))) {
			p_undo_redo->add_do_property(node, "current", false);
			p_undo_redo->add_undo_property(node, "current", true);
		}
	}
	p_undo_redo->add_do_property(p_camera, "current", true);
}

static Node *build_ui(HEMCPTools *p_tools, HEMCPOps::Call p_call, const Dictionary &p_spec, int p_depth, int &r_count) {
	if (p_depth > 32 || ++r_count > 1000) {
		p_call->fail("The layout is too big.");
		return nullptr;
	}
	for (const KeyValue<Variant, Variant> &kv : p_spec) {
		static const Vector<String> keys = { "class", "type", "name", "properties", "anchors", "margin", "theme", "script", "groups", "children" };
		if (!keys.has(kv.key)) {
			p_call->fail(vformat("Unknown key \"%s\". Use: %s.", kv.key, String(", ").join(keys)));
			return nullptr;
		}
	}
	Node *node = HEMCPOps::instantiate(p_call, p_spec.get("class", p_spec.get("type", String())));
	if (!node) {
		return nullptr;
	}
	bool valid = true;
	if (p_spec.has("name")) {
		node->set_name(String(p_spec["name"]).validate_node_name());
	}
	Control *control = Object::cast_to<Control>(node);
	if (p_spec.has("anchors")) {
		const int preset = HEMCPOps::find_name(p_spec["anchors"], get_anchor_presets());
		if (!control || preset < 0) {
			p_call->fail(vformat("\"anchors\" needs a Control and one of: %s.", String(", ").join(get_anchor_presets())));
			valid = false;
		} else {
			control->set_anchors_and_offsets_preset(Control::LayoutPreset(preset), Control::PRESET_MODE_MINSIZE, p_spec.get("margin", 0));
			// Its size is not known until it has its properties and children.
			control->set_grow_direction_preset(Control::LayoutPreset(preset));
		}
	}
	const Variant properties = p_spec.get("properties", Dictionary());
	if (valid && properties.get_type() != Variant::DICTIONARY) {
		p_call->fail("\"properties\" must be an object.");
		valid = false;
	}
	Dictionary values = properties;
	for (const char *key : { "theme", "script" }) {
		if (p_spec.has(key)) {
			values[key] = p_spec[key];
		}
	}
	valid = valid && HEMCPOps::set_properties(p_tools, p_call, node, values);
	if (valid && p_spec.get("groups", Variant()).get_type() == Variant::ARRAY) {
		for (const Variant &group : Array(p_spec["groups"])) {
			node->add_to_group(String(group), true);
		}
	}
	if (valid && p_spec.get("children", Variant()).get_type() == Variant::ARRAY) {
		for (const Variant &child_spec : Array(p_spec["children"])) {
			Node *child = child_spec.get_type() == Variant::DICTIONARY ? build_ui(p_tools, p_call, child_spec, p_depth + 1, r_count) : nullptr;
			if (!child) {
				if (!p_call->failed) {
					p_call->fail("Each child must be an object.");
				}
				valid = false;
				break;
			}
			node->add_child(child, true);
		}
	}
	if (!valid) {
		memdelete(node);
		return nullptr;
	}
	return node;
}

// The code of a script that draws a list of shapes.
static bool write_drawing(HEMCPTools *p_tools, HEMCPOps::Call p_call, const Array &p_shapes, String &r_code) {
	const auto text = [](const Variant &p_value) {
		String result;
		VariantWriter::write_to_string(p_value, result);
		return result;
	};
	for (const Variant &item : p_shapes) {
		const Dictionary shape = item;
		const String kind = shape.get("shape", String());
		Variant color = Color(1, 1, 1);
		if (shape.has("color") && !HEMCPOps::convert(p_tools, p_call, "color", Variant::COLOR, shape["color"], color)) {
			return false;
		}
		const auto point = [&](const char *p_name, const Vector2 &p_default) {
			Variant value = p_default;
			if (shape.has(p_name)) {
				HEMCPOps::convert(p_tools, p_call, p_name, Variant::VECTOR2, shape[p_name], value);
			}
			return text(Vector2(value));
		};
		const auto number = [&](const char *p_name, double p_default) {
			return text(double(shape.get(p_name, p_default)));
		};
		const bool filled = shape.get("filled", false);
		const String outline = filled ? String("true") : "false, " + number("width", 1);
		if (kind == "line") {
			r_code += vformat("\tdraw_line(%s, %s, %s, %s)\n", point("from", Vector2()), point("to", Vector2()), text(color), number("width", 1));
		} else if (kind == "rect") {
			r_code += vformat("\tdraw_rect(Rect2(%s, %s), %s, %s)\n", point("position", Vector2()), point("size", Vector2(10, 10)), text(color), outline);
		} else if (kind == "circle") {
			r_code += vformat("\tdraw_circle(%s, %s, %s, %s)\n", point("center", Vector2()), number("radius", 10), text(color), outline);
		} else if (kind == "arc") {
			r_code += vformat("\tdraw_arc(%s, %s, deg_to_rad(%s), deg_to_rad(%s), %d, %s, %s)\n", point("center", Vector2()), number("radius", 10), number("start", 0), number("end", 360), int(shape.get("segments", 32)), text(color), number("width", 1));
		} else if (kind == "polyline" || kind == "polygon") {
			Variant points;
			if (!HEMCPOps::convert(p_tools, p_call, "points", Variant::PACKED_VECTOR2_ARRAY, shape.get("points", Array()), points)) {
				return false;
			}
			if (PackedVector2Array(points).size() < (kind == "polygon" ? 3 : 2)) {
				p_call->fail(vformat("There are not enough \"points\" for a %s.", kind));
				return false;
			}
			if (kind == "polygon") {
				r_code += vformat("\tdraw_colored_polygon(%s, %s)\n", text(points), text(color));
			} else {
				r_code += vformat("\tdraw_polyline(%s, %s, %s)\n", text(points), text(color), number("width", 1));
			}
		} else if (kind == "string") {
			r_code += vformat("\tdraw_string(get_theme_default_font(), %s, %s, HORIZONTAL_ALIGNMENT_LEFT, -1, %d, %s)\n", point("position", Vector2()), text(String(shape.get("text", String()))), int(shape.get("font_size", 16)), text(color));
		} else {
			p_call->fail("\"shape\" must be one of: line, rect, circle, arc, polyline, polygon, string.");
			return false;
		}
		if (p_call->failed) {
			return false;
		}
	}
	return true;
}

void HEMCPOps::register_scene(HEMCPTools *p_tools) {
	const HEMCPTools::Access READ = HEMCPTools::ACCESS_READ_ONLY;
	const HEMCPTools::Access EDIT = HEMCPTools::ACCESS_FULL;

	p_tools->_add_group("node", "More operations on the nodes of the open scene. Paths are relative to its root.");
	p_tools->_add_operation("node", "find", READ, "name:string class:string group:string limit:integer", "Nodes whose name contains a text, of a class or its subclasses, or in a group.", HE_MCP_OP {
		if (!get_root()) {
			c->fail("There is no open scene.");
			return;
		}
		const String name = get_string(c, "name");
		const String type = get_string(c, "class");
		const String group = get_string(c, "group");
		const int limit = c->arguments.get("limit", 100);
		Vector<Node *> nodes;
		collect_nodes(get_root(), nodes);
		Array found;
		int total = 0;
		for (Node *node : nodes) {
			const Ref<Script> script = node->get_script();
			bool matches_type = type.is_empty() || node->is_class(type);
			for (Ref<Script> base = script; !matches_type && base.is_valid(); base = base->get_base_script()) {
				matches_type = String(base->get_global_name()) == type;
			}
			if (!matches_type || (!name.is_empty() && !String(node->get_name()).containsn(name)) || (!group.is_empty() && !node->is_in_group(group))) {
				continue;
			}
			total++;
			if (found.size() < limit) {
				Dictionary item;
				item["path"] = String(get_root()->get_path_to(node));
				item["class"] = node->get_class();
				found.push_back(item);
			}
		}
		Dictionary result;
		result["nodes"] = found;
		result["total"] = total;
		c->finish(result); });
	p_tools->_add_operation("node", "duplicate", EDIT, "path:string! name:string", "Copies a node and its children next to it.", HE_MCP_OP {
		Node *node = get_node(t, c, "path");
		if (!node) {
			return;
		}
		if (node == get_root()) {
			c->fail("The root of the scene can't be duplicated.");
			return;
		}
		HashMap<const Node *, Node *> map;
		Node *copy = node->duplicate_from_editor(map);
		if (!copy) {
			c->fail("The node could not be duplicated.");
			return;
		}
		copy->set_name(get_string(c, "name", node->get_name()).validate_node_name());
		EditorUndoRedoManager *undo_redo = begin(vformat("Duplicate %s", node->get_name()));
		undo_redo->add_do_method(node->get_parent(), "add_child", copy, true);
		undo_redo->add_do_method(copy, "set_owner", get_root());
		for (const KeyValue<const Node *, Node *> &kv : map) {
			// The nodes without an owner are not part of the scene, such as the ones that a tool script adds.
			if (kv.value != copy && kv.key->get_owner() && !kv.value->get_owner()) {
				undo_redo->add_do_method(kv.value, "set_owner", get_root());
			}
		}
		undo_redo->add_do_method(node->get_parent(), "move_child", copy, node->get_index(false) + 1);
		undo_redo->add_do_reference(copy);
		undo_redo->add_undo_method(node->get_parent(), "remove_child", copy);
		undo_redo->commit_action();
		finish_node(t, c, copy); });
	p_tools->_add_operation("node", "group_add", EDIT, "path:string! group:string!", "Adds a node to a group.", HE_MCP_OP {
		Node *node = get_node(t, c, "path");
		const String group = get_string(c, "group");
		if (!node) {
			return;
		}
		if (group.is_empty()) {
			c->fail("The group needs a name.");
			return;
		}
		if (node->is_in_group(group)) {
			c->finish(vformat("It is already in \"%s\".", group));
			return;
		}
		EditorUndoRedoManager *undo_redo = begin(vformat("Add to %s", group));
		undo_redo->add_do_method(node, "add_to_group", group, true);
		undo_redo->add_undo_method(node, "remove_from_group", group);
		undo_redo->commit_action();
		c->finish(vformat("Added to \"%s\".", group)); });
	p_tools->_add_operation("node", "group_remove", EDIT, "path:string! group:string!", "Takes a node out of a group.", HE_MCP_OP {
		Node *node = get_node(t, c, "path");
		const String group = get_string(c, "group");
		if (!node) {
			return;
		}
		if (!node->is_in_group(group)) {
			c->fail(vformat("It is not in \"%s\".", group));
			return;
		}
		EditorUndoRedoManager *undo_redo = begin(vformat("Remove from %s", group));
		undo_redo->add_do_method(node, "remove_from_group", group);
		undo_redo->add_undo_method(node, "add_to_group", group, true);
		undo_redo->commit_action();
		c->finish(vformat("Removed from \"%s\".", group)); });
	p_tools->_add_operation("node", "editable_children", EDIT, "path:string! editable:boolean!", "Whether the nodes inside an instantiated scene can be changed from this one.", HE_MCP_OP {
		Node *node = get_node(t, c, "path");
		if (!node) {
			return;
		}
		if (node == get_root() || !node->is_instance()) {
			c->fail("That node is not an instantiated scene.");
			return;
		}
		const bool editable = c->arguments["editable"];
		const bool before = get_root()->is_editable_instance(node);
		if (!editable && before) {
			Vector<Node *> nodes;
			collect_nodes(node, nodes);
			for (Node *child : nodes) {
				if (child != node && child->get_owner() == get_root() && child->get_parent() != node) {
					c->fail(vformat("\"%s\" was added inside the instantiated scene and would be lost. Move it first.", get_root()->get_path_to(child)));
					return;
				}
			}
		}
		EditorUndoRedoManager *undo_redo = begin("Set Editable Children");
		undo_redo->add_do_method(get_root(), "set_editable_instance", node, editable);
		undo_redo->add_undo_method(get_root(), "set_editable_instance", node, before);
		undo_redo->commit_action();
		c->finish(editable ? "Its children can be changed." : "Its children can't be changed. Changes made to them are discarded when the scene is saved."); });

	p_tools->_add_group("scene", "More operations on scenes. To instantiate one, use node_add with its path as the class.");
	p_tools->_add_operation("scene", "save_as", EDIT, "path:string! overwrite:boolean", "Saves the open scene as another file.", HE_MCP_OP {
		const String path = get_string(c, "path");
		if (!get_root()) {
			c->fail("There is no open scene.");
			return;
		}
		if (!check_path(t, c, path, true)) {
			return;
		}
		if (path.get_extension() != "tscn" && path.get_extension() != "scn") {
			c->fail("Scenes use the extension .tscn.");
			return;
		}
		if (FileAccess::exists(path) && !bool(c->arguments.get("overwrite", false)) && path != get_root()->get_scene_file_path()) {
			c->fail(vformat("\"%s\" already exists. Use \"overwrite\" to replace it.", path));
			return;
		}
		if (path != get_root()->get_scene_file_path() && EditorInterface::get_singleton()->get_open_scenes().has(path)) {
			c->fail(vformat("\"%s\" is open. Close it first with scene.close.", path));
			return;
		}
		stop_previews(t);
		DirAccess::make_dir_recursive_absolute(path.get_base_dir());
		EditorInterface::get_singleton()->save_scene_as(path);
		if (get_root()->get_scene_file_path() != path || !FileAccess::exists(path)) {
			c->fail(vformat("\"%s\" could not be saved.", path));
			return;
		}
		EditorNode::get_editor_data().set_scene_path(EditorNode::get_editor_data().get_edited_scene(), path);
		c->finish(vformat("Saved as %s.", path)); });
	p_tools->_add_operation("scene", "close", EDIT, "path:string discard:boolean", "Closes a scene, the current one by default. With unsaved changes it needs \"discard\".", HE_MCP_OP {
		EditorInterface *editor = EditorInterface::get_singleton();
		const String current = get_root() ? get_root()->get_scene_file_path() : String();
		const String path = get_string(c, "path", current);
		if (!get_root() || (path != current && !editor->get_open_scenes().has(path))) {
			c->fail("That scene is not open.");
			return;
		}
		if (path != current) {
			editor->open_scene_from_path(path);
		}
		const int history = EditorNode::get_editor_data().get_current_edited_scene_history_id();
		const bool unsaved = EditorUndoRedoManager::get_singleton()->is_history_unsaved(history);
		const bool close = !unsaved || bool(c->arguments.get("discard", false));
		if (close) {
			editor->close_scene();
		}
		if (path != current && !current.is_empty()) {
			editor->open_scene_from_path(current);
		}
		if (!close) {
			c->fail("The scene has unsaved changes. Save it or use \"discard\".");
			return;
		}
		c->finish(vformat("Closed %s.", path)); });

	p_tools->_add_group("ui", "Interfaces made of Control nodes.");
	p_tools->_add_operation("ui", "anchors", EDIT, "path:string! preset:string! resize:string margin:integer", "Places a Control with a layout preset such as full_rect, center or top_wide. resize: minsize, keep_width, keep_height or keep_size.", HE_MCP_OP {
		Control *control = Object::cast_to<Control>(get_node(t, c, "path", "Control"));
		int preset = 0;
		int resize = 0;
		if (!control || !get_choice(c, "preset", get_anchor_presets(), preset) || !get_choice(c, "resize", { "minsize", "keep_width", "keep_height", "keep_size" }, resize, 0)) {
			return;
		}
		EditorUndoRedoManager *undo_redo = begin("Set Anchors");
		undo_redo->add_do_method(control, "set_anchors_and_offsets_preset", preset, resize, c->arguments.get("margin", 0));
		undo_redo->add_undo_method(control, "_edit_set_state", control->_edit_get_state());
		undo_redo->commit_action();
		Dictionary result;
		result["position"] = to_json(control->get_position());
		result["size"] = to_json(control->get_size());
		c->finish(result); });
	p_tools->_add_operation("ui", "text", EDIT, "path:string! text:string! bbcode:boolean", "Text of a Label, Button, LineEdit, TextEdit or RichTextLabel.", HE_MCP_OP {
		Node *node = get_node(t, c, "path");
		if (!node) {
			return;
		}
		Dictionary properties;
		if (node->is_class("RichTextLabel")) {
			properties["bbcode_enabled"] = c->arguments.get("bbcode", true);
		}
		properties["text"] = c->arguments["text"];
		if (change(t, c, node, properties, "Set Text")) {
			c->finish("Text changed.");
		} });
	p_tools->_add_operation("ui", "build", EDIT, "tree:object! parent:string", "Adds a whole tree of nodes at once. Each node is {class, name, properties, anchors, margin, theme, script, groups, children}. Theme values go in properties, such as theme_override_constants/separation.", HE_MCP_OP {
		if (!c->arguments.has("parent")) {
			c->arguments["parent"] = ".";
		}
		Node *parent = get_node(t, c, "parent");
		if (!parent) {
			return;
		}
		int count = 0;
		Node *node = build_ui(t, c, c->arguments["tree"], 0, count);
		if (!node) {
			return;
		}
		EditorUndoRedoManager *undo_redo = begin("Build Layout");
		add_node(undo_redo, parent, node);
		undo_redo->commit_action();
		finish_node(t, c, node); });
	p_tools->_add_operation("ui", "draw", EDIT, "path:string! shapes:objects! script_path:string! overwrite:boolean", "Writes a script that draws shapes and puts it on a node without a script. Each shape is {shape, color, width, filled} plus: line from to, rect position size, circle center radius, arc center radius start end in degrees, polyline points, polygon points, string position text font_size.", HE_MCP_OP {
		Node *node = get_node(t, c, "path", "Control");
		const String path = get_string(c, "script_path");
		if (!node || !check_path(t, c, path, true)) {
			return;
		}
		const Ref<Script> current = node->get_script();
		if (path.get_extension() != "gd" || (current.is_valid() && current->get_path() != path)) {
			c->fail("\"script_path\" must be a .gd file, and the node can't have another script.");
			return;
		}
		if (FileAccess::exists(path) && !bool(c->arguments.get("overwrite", false))) {
			c->fail(vformat("\"%s\" already exists. Use \"overwrite\" to replace it.", path));
			return;
		}
		if (ScriptEditor::get_singleton()->get_unsaved_files().has(path)) {
			c->fail(vformat("%s has unsaved changes in the script editor.", path));
			return;
		}
		String code = vformat("extends %s\n\n\nfunc _draw() -> void:\n", node->get_class());
		if (!write_drawing(t, c, c->arguments["shapes"], code)) {
			return;
		}
		if (code.ends_with("void:\n")) {
			code += "\tpass\n";
		}
		DirAccess::make_dir_recursive_absolute(path.get_base_dir());
		if (t->_store_file(path, code) != OK) {
			c->fail(vformat("\"%s\" could not be written.", path));
			return;
		}
		Dictionary properties;
		properties["script"] = path;
		if (current.is_null() && !change(t, c, node, properties, "Attach Drawing")) {
			return;
		}
		t->_finish_script(c, path, code); });

	p_tools->_add_group("camera", "Cameras of the open scene. Any other property is changed with node_set.");
	p_tools->_add_operation("camera", "create", EDIT, "type:string parent:string name:string preset:string current:boolean properties:object", "Adds a camera. type: 2d or 3d. preset: topdown_2d, platformer_2d, cinematic_3d or action_3d.", HE_MCP_OP {
		if (!c->arguments.has("parent")) {
			c->arguments["parent"] = ".";
		}
		Node *parent = get_node(t, c, "parent");
		int type = 0;
		if (!parent || !get_choice(c, "type", { "2d", "3d" }, type, parent->is_class("Node3D") ? 1 : 0)) {
			return;
		}
		Dictionary values;
		if (c->arguments.has("preset")) {
			int preset = 0;
			if (!get_choice(c, "preset", { "topdown_2d", "platformer_2d", "cinematic_3d", "action_3d" }, preset)) {
				return;
			}
			type = preset >= 2 ? 1 : 0;
			if (preset == 0) {
				values["position_smoothing_enabled"] = true;
				values["position_smoothing_speed"] = 6.0;
			} else if (preset == 1) {
				values["position_smoothing_enabled"] = true;
				values["position_smoothing_speed"] = 8.0;
				values["drag_horizontal_enabled"] = true;
				values["drag_vertical_enabled"] = true;
				values["drag_left_margin"] = 0.1;
				values["drag_right_margin"] = 0.1;
				values["drag_top_margin"] = 0.3;
				values["drag_bottom_margin"] = 0.2;
			} else if (preset == 2) {
				values["fov"] = 35.0;
				values["near"] = 0.1;
				values["far"] = 1000.0;
			} else {
				values["fov"] = 80.0;
				values["near"] = 0.05;
				values["far"] = 500.0;
			}
		}
		values.merge(c->arguments.get("properties", Dictionary()), true);
		Node *camera = Object::cast_to<Node>(ClassDB::instantiate(type == 1 ? "Camera3D" : "Camera2D"));
		if (!set_properties(t, c, camera, values)) {
			memdelete(camera);
			return;
		}
		const String name = get_string(c, "name").validate_node_name();
		camera->set_name(name.is_empty() ? camera->get_class() : name);
		EditorUndoRedoManager *undo_redo = begin("Add Camera");
		add_node(undo_redo, parent, camera);
		if (c->arguments.get("current", false)) {
			make_current(undo_redo, camera);
		}
		undo_redo->commit_action();
		c->finish(describe_camera(camera)); });
	p_tools->_add_operation("camera", "list", READ, "", "Cameras of the scene, with what differs from the defaults.", HE_MCP_OP {
		if (!get_root()) {
			c->fail("There is no open scene.");
			return;
		}
		Vector<Node *> nodes;
		collect_nodes(get_root(), nodes);
		Array cameras;
		for (Node *node : nodes) {
			if (node->is_class("Camera2D") || node->is_class("Camera3D")) {
				cameras.push_back(describe_camera(node));
			}
		}
		c->finish(cameras); });
	p_tools->_add_operation("camera", "make_current", EDIT, "path:string!", "Makes a Camera3D the current one.", HE_MCP_OP {
		Node *camera = get_node(t, c, "path", "Camera3D");
		if (!camera) {
			return;
		}
		EditorUndoRedoManager *undo_redo = begin("Set Current Camera");
		undo_redo->add_undo_property(camera, "current", camera->get("current"));
		make_current(undo_redo, camera);
		undo_redo->commit_action();
		c->finish(describe_camera(camera)); });
	p_tools->_add_operation("camera", "limits", EDIT, "path:string! left:integer top:integer right:integer bottom:integer smoothed:boolean", "Area a Camera2D can't leave, in pixels.", HE_MCP_OP {
		Node *camera = get_node(t, c, "path", "Camera2D");
		if (!camera) {
			return;
		}
		Dictionary values;
		for (const char *side : { "left", "top", "right", "bottom", "smoothed" }) {
			if (c->arguments.has(side)) {
				values[String("limit_") + side] = c->arguments[side];
			}
		}
		if (change(t, c, camera, values, "Set Camera Limits")) {
			c->finish(describe_camera(camera));
		} });
	p_tools->_add_operation("camera", "damping", EDIT, "path:string! position_speed:number rotation_speed:number margins:object horizontal:boolean vertical:boolean", "Smooths a Camera2D. A speed of 0 turns the smoothing off. margins: {left, top, right, bottom} from 0 to 1.", HE_MCP_OP {
		Node *camera = get_node(t, c, "path", "Camera2D");
		if (!camera) {
			return;
		}
		Dictionary values;
		for (const char *kind : { "position", "rotation" }) {
			const String name = String(kind) + "_speed";
			if (c->arguments.has(name)) {
				const double speed = c->arguments[name];
				values[String(kind) + "_smoothing_enabled"] = speed > 0;
				if (speed > 0) {
					values[String(kind) + "_smoothing_speed"] = speed;
				}
			}
		}
		for (const KeyValue<Variant, Variant> &kv : Dictionary(c->arguments.get("margins", Dictionary()))) {
			values[vformat("drag_%s_margin", kv.key)] = kv.value;
		}
		if (c->arguments.has("horizontal")) {
			values["drag_horizontal_enabled"] = c->arguments["horizontal"];
		}
		if (c->arguments.has("vertical")) {
			values["drag_vertical_enabled"] = c->arguments["vertical"];
		}
		if (change(t, c, camera, values, "Set Camera Damping")) {
			c->finish(describe_camera(camera));
		} });
	p_tools->_add_operation("camera", "follow", EDIT, "path:string! target:string! speed:number reset:boolean", "Makes a Camera2D follow a node by moving it under that node, centered unless \"reset\" is false.", HE_MCP_OP {
		Node *camera = get_node(t, c, "path", "Camera2D");
		Node *target = camera ? get_node(t, c, "target", "Node2D") : nullptr;
		if (!target) {
			return;
		}
		if (camera == get_root() || camera == target || camera->is_ancestor_of(target)) {
			c->fail("The camera can't be moved under that node.");
			return;
		}
		if (camera->get_parent() != target) {
			if (camera->get_owner() != get_root()) {
				c->fail("The camera belongs to an instantiated scene and can't be moved out of it.");
				return;
			}
			if (!t->_check_owned(c, camera)) {
				return;
			}
		}
		Changes changes;
		if (c->arguments.get("reset", true)) {
			changes.push_back({ "transform", Transform2D() });
		}
		const double speed = c->arguments.get("speed", 5.0);
		changes.push_back({ "position_smoothing_enabled", speed > 0 });
		if (speed > 0) {
			changes.push_back({ "position_smoothing_speed", speed });
		}
		EditorUndoRedoManager *undo_redo = begin("Follow with Camera");
		if (camera->get_parent() != target) {
			undo_redo->add_do_method(camera, "reparent", target, true);
			undo_redo->add_do_method(camera, "set_owner", get_root());
			undo_redo->add_undo_method(camera, "reparent", camera->get_parent(), true);
			undo_redo->add_undo_method(camera->get_parent(), "move_child", camera, camera->get_index(false));
			undo_redo->add_undo_method(camera, "set_owner", get_root());
		}
		add_changes(undo_redo, camera, changes);
		undo_redo->commit_action();
		c->finish(describe_camera(camera)); });
	p_tools->_add_operation("camera", "framing", READ, "path:string! targets:array!", "Whether 3D nodes are inside the view of a Camera3D, by their bounds: inside, partial or outside.", HE_MCP_OP {
		Camera3D *camera = Object::cast_to<Camera3D>(get_node(t, c, "path", "Camera3D", false));
		if (!camera) {
			return;
		}
		static const Vector<String> plane_names = { "near", "far", "left", "top", "right", "bottom" };
		const Vector<Plane> planes = camera->get_frustum();
		Array results;
		for (const Variant &path : Array(c->arguments["targets"])) {
			c->arguments["target"] = path;
			VisualInstance3D *target = Object::cast_to<VisualInstance3D>(get_node(t, c, "target", "VisualInstance3D", false));
			if (!target) {
				return;
			}
			const AABB bounds = target->get_global_transform().xform(target->get_aabb());
			String state = "inside";
			Array crossed;
			for (int i = 0; i < planes.size(); i++) {
				int beyond = 0;
				for (int corner = 0; corner < 8; corner++) {
					beyond += planes[i].is_point_over(bounds.get_endpoint(corner)) ? 1 : 0;
				}
				if (beyond == 0) {
					continue;
				}
				crossed.push_back(i < plane_names.size() ? plane_names[i] : itos(i));
				if (beyond == 8) {
					state = "outside";
				} else if (state == "inside") {
					state = "partial";
				}
			}
			Dictionary item;
			item["target"] = path;
			item["state"] = state;
			item["crossed_planes"] = crossed;
			results.push_back(item);
		}
		c->finish(results); });
}
