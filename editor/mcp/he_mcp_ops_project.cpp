/**************************************************************************/
/*  he_mcp_ops_project.cpp                                                */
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

#include "core/config/project_settings.h"
#include "core/core_constants.h"
#include "core/input/input_event.h"
#include "core/input/input_map.h"
#include "core/io/config_file.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/io/resource_loader.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/script_language.h"
#include "core/os/keyboard.h"
#include "core/os/os.h"
#include "editor/debugger/script_editor_debugger.h"
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_log.h"
#include "editor/editor_node.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/file_system/editor_paths.h"
#include "editor/mcp/he_mcp_ops.h"
#include "editor/plugins/editor_plugin.h"
#include "editor/scene/3d/node_3d_editor_plugin.h"
#include "editor/script/script_editor_plugin.h"
#include "editor/settings/editor_autoload_settings.h"
#include "editor/settings/project_settings_editor.h"
#include "main/performance.h"
#include "scene/main/scene_tree.h"
#include "scene/resources/packed_scene.h"

static void change_setting(const String &p_action, const String &p_name, const Variant &p_value) {
	ProjectSettings *settings = ProjectSettings::get_singleton();
	EditorAutoloadSettings *autoloads = ProjectSettingsEditor::get_singleton()->get_autoload_settings();
	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	undo_redo->create_action("MCP: " + p_action);
	undo_redo->add_do_property(settings, p_name, p_value);
	undo_redo->add_undo_property(settings, p_name, settings->has_setting(p_name) ? settings->get_setting(p_name) : Variant());
	if (settings->has_setting(p_name)) {
		undo_redo->add_undo_method(settings, "set_order", p_name, settings->get_order(p_name));
	}
	undo_redo->add_do_method(settings, "save");
	undo_redo->add_undo_method(settings, "save");
	if (p_name.begins_with("autoload/")) {
		undo_redo->add_do_method(autoloads, "update_autoload");
		undo_redo->add_undo_method(autoloads, "update_autoload");
		undo_redo->add_do_method(autoloads, "emit_signal", "autoload_changed");
		undo_redo->add_undo_method(autoloads, "emit_signal", "autoload_changed");
	}
	undo_redo->commit_action();
}

// The names that scripts could not use.
static bool is_reserved_name(const String &p_name) {
	if (ClassDB::class_exists(p_name) || ScriptServer::is_global_class(p_name) || Variant::get_type_by_name(p_name) < Variant::VARIANT_MAX) {
		return true;
	}
	for (int i = 0; i < CoreConstants::get_global_constant_count(); i++) {
		if (p_name == CoreConstants::get_global_constant_name(i)) {
			return true;
		}
	}
	for (int i = 0; i < ScriptServer::get_language_count(); i++) {
		if (ScriptServer::get_language(i)->get_reserved_words().has(p_name)) {
			return true;
		}
	}
	return false;
}

static bool find_action(HEMCPOps::Call p_call, const String &p_name, Dictionary &r_action) {
	if (p_name.is_empty() || p_name.contains_char('/') || p_name.contains_char(':') || p_name.contains_char('"') || p_name.contains_char('=') || p_name.contains_char('\\')) {
		p_call->fail(vformat("\"%s\" is not a valid name for an action.", p_name));
		return false;
	}
	const String setting = "input/" + p_name;
	const bool exists = ProjectSettings::get_singleton()->has_setting(setting);
	if (exists) {
		r_action = Dictionary(ProjectSettings::get_singleton()->get_setting(setting)).duplicate(true);
	} else {
		r_action["deadzone"] = InputMap::DEFAULT_DEADZONE;
		r_action["events"] = Array();
	}
	return true;
}

static Dictionary describe_action(const String &p_name, const Dictionary &p_action) {
	Dictionary result;
	result["name"] = p_name;
	result["deadzone"] = p_action.get("deadzone", InputMap::DEFAULT_DEADZONE);
	Array events;
	for (const Variant &item : Array(p_action.get("events", Array()))) {
		const Ref<InputEvent> event = item;
		if (event.is_valid()) {
			events.push_back(event->as_text());
		}
	}
	result["events"] = events;
	return result;
}

static void collect_infos(EditorFileSystemDirectory *p_dir, Vector<Pair<String, EditorFileSystemDirectory *>> &r_files, Vector<int> &r_indices) {
	for (int i = 0; i < p_dir->get_file_count(); i++) {
		r_files.push_back({ p_dir->get_file_path(i), p_dir });
		r_indices.push_back(i);
	}
	for (int i = 0; i < p_dir->get_subdir_count(); i++) {
		collect_infos(p_dir->get_subdir(i), r_files, r_indices);
	}
}

// Files that use any of the given ones and are not among them.
static Vector<String> find_owners(const HashMap<String, String> &p_paths) {
	Vector<Pair<String, EditorFileSystemDirectory *>> files;
	Vector<int> indices;
	collect_infos(EditorFileSystem::get_singleton()->get_filesystem(), files, indices);
	Vector<String> owners;
	for (int i = 0; i < files.size(); i++) {
		if (p_paths.has(files[i].first)) {
			continue;
		}
		List<String> dependencies;
		ResourceLoader::get_dependencies(files[i].first, &dependencies);
		for (const String &dependency : dependencies) {
			String path = dependency.get_slice("::", 0);
			if (path.begins_with("uid://")) {
				path = ResourceUID::uid_to_path(path);
			}
			if (p_paths.has(path) || p_paths.has(dependency.get_slice("::", 2))) {
				owners.push_back(files[i].first);
				break;
			}
		}
	}
	return owners;
}

// Some systems also find a file when the case is different, but nothing here would match it.
static bool is_exact_path(const String &p_path) {
	String dir = "res://";
	for (const String &part : p_path.trim_prefix(dir).split("/")) {
		if (!DirAccess::get_files_at(dir).has(part) && !DirAccess::get_directories_at(dir).has(part)) {
			return false;
		}
		dir = dir.path_join(part);
	}
	return true;
}

static bool collect_moved(HEMCPOps::Call p_call, const String &p_path, const String &p_new_path, HashMap<String, String> &r_paths) {
	if (!is_exact_path(p_path)) {
		p_call->fail(vformat("\"%s\" doesn't exist. Upper and lower case matter, and hidden files can't be used.", p_path));
		return false;
	}
	if (FileAccess::exists(p_path)) {
		r_paths[p_path] = p_new_path;
	} else if (DirAccess::dir_exists_absolute(p_path)) {
		Vector<String> pending = { p_path };
		while (!pending.is_empty()) {
			const String dir = pending[pending.size() - 1];
			pending.remove_at(pending.size() - 1);
			for (const String &file : DirAccess::get_files_at(dir)) {
				const String path = dir.path_join(file);
				r_paths[path] = p_new_path + path.substr(p_path.length());
			}
			for (const String &child : DirAccess::get_directories_at(dir)) {
				pending.push_back(dir.path_join(child));
			}
		}
	} else {
		p_call->fail(vformat("\"%s\" doesn't exist.", p_path));
		return false;
	}
	for (const String &scene : EditorInterface::get_singleton()->get_open_scenes()) {
		if (r_paths.has(scene)) {
			p_call->fail(vformat("\"%s\" is open. Close it first with scene.close.", scene));
			return false;
		}
	}
	return true;
}

static String get_tests_report() {
	return ProjectSettings::get_singleton()->globalize_path(EditorPaths::get_singleton()->get_project_data_dir().path_join("he/tests/mcp_report.jsonl"));
}

static void finish_tests(HEMCPOps::Call p_call, bool p_all) {
	const Ref<FileAccess> file = FileAccess::open(get_tests_report(), FileAccess::READ);
	if (file.is_null()) {
		p_call->fail("The tests have not run yet.");
		return;
	}
	Array results;
	Dictionary summary;
	while (!file->eof_reached()) {
		const String line = file->get_line();
		if (line.is_empty()) {
			continue;
		}
		Dictionary event = JSON::parse_string(line);
		const String kind = event.get("event", String());
		event.erase("event");
		if (kind == "finished") {
			summary = event;
		} else if (kind == "result" && (p_all || event.get("status", String()) == Variant("failed"))) {
			results.push_back(event);
		}
	}
	if (summary.is_empty()) {
		p_call->fail("The tests stopped before finishing. Run the project tests from a terminal with --he-test to see why.");
		return;
	}
	summary[p_all ? "results" : "failures"] = results;
	p_call->finish(summary);
}

// Also stops the test that runs on its own in another process, if there is one.
static void stop_tests(ProcessID p_process) {
	OS::get_singleton()->kill(p_process);
	const Ref<FileAccess> file = FileAccess::open(get_tests_report(), FileAccess::READ);
	ProcessID child = 0;
	while (file.is_valid() && !file->eof_reached()) {
		const String line = file->get_line();
		if (line.is_empty()) {
			continue;
		}
		const Dictionary event = JSON::parse_string(line);
		const String kind = event.get("event", String());
		if (kind == "child") {
			child = int64_t(event["pid"]);
		} else if (kind == "result") {
			child = 0;
		}
	}
	if (child != 0) {
		OS::get_singleton()->kill(child);
	}
}

static bool get_addon_tools(Array &r_tools, const String &p_name, EditorPlugin *&r_plugin) {
	EditorData &data = EditorNode::get_editor_data();
	for (int i = 0; i < data.get_editor_plugin_count(); i++) {
		EditorPlugin *plugin = data.get_editor_plugin(i);
		if (!plugin || !plugin->has_method("_get_mcp_tools") || !plugin->has_method("_call_mcp_tool")) {
			continue;
		}
		const Variant tools = plugin->call("_get_mcp_tools");
		if (tools.get_type() != Variant::ARRAY) {
			continue;
		}
		for (const Variant &tool : Array(tools)) {
			if (tool.get_type() != Variant::DICTIONARY) {
				continue;
			}
			r_tools.push_back(tool);
			if (Dictionary(tool).get("name", String()) == Variant(p_name)) {
				r_plugin = plugin;
				return true;
			}
		}
	}
	return false;
}

void HEMCPOps::register_project(HEMCPTools *p_tools) {
	const HEMCPTools::Access READ = HEMCPTools::ACCESS_READ_ONLY;
	const HEMCPTools::Access EDIT = HEMCPTools::ACCESS_FULL;

	p_tools->_add_group("project", "Autoloads, input actions and main scene. They are saved in project.godot.");
	p_tools->_add_operation("project", "autoloads", READ, "", "Scripts and scenes that are loaded at the start.", HE_MCP_OP {
		Array result;
		for (const KeyValue<StringName, ProjectSettings::AutoloadInfo> &E : ProjectSettings::get_singleton()->get_autoload_list()) {
			Dictionary item;
			item["name"] = String(E.key);
			item["path"] = E.value.path;
			item["singleton"] = E.value.is_singleton;
			result.push_back(item);
		}
		c->finish(result); });
	p_tools->_add_operation("project", "autoload_add", EDIT, "name:string! path:string! singleton:boolean", "Loads a script or scene at the start. With \"singleton\", true by default, scripts can use it by its name.", HE_MCP_OP {
		const String name = get_string(c, "name");
		const String path = get_string(c, "path");
		if (!check_path(t, c, path)) {
			return;
		}
		if (!name.is_valid_ascii_identifier() || is_reserved_name(name)) {
			c->fail(vformat("\"%s\" is not a valid name, or it is already used by the engine or by a class.", name));
			return;
		}
		if (ProjectSettings::get_singleton()->has_setting("autoload/" + name)) {
			c->fail(vformat("There is already an autoload \"%s\". Remove it first with autoload_remove.", name));
			return;
		}
		const String type = ResourceLoader::get_resource_type(path);
		if (type != "PackedScene" && !ClassDB::is_parent_class(type, "Script")) {
			c->fail(vformat("\"%s\" is not a script or a scene.", path));
			return;
		}
		change_setting(vformat("Add Autoload %s", name), "autoload/" + name, (bool(c->arguments.get("singleton", true)) ? "*" : "") + path);
		c->finish(vformat("Added %s.", name)); });
	p_tools->_add_operation("project", "autoload_remove", EDIT, "name:string!", "Stops loading it at the start. The file is kept.", HE_MCP_OP {
		const String setting = "autoload/" + get_string(c, "name");
		if (!ProjectSettings::get_singleton()->has_setting(setting)) {
			c->fail("There is no autoload with that name.");
			return;
		}
		change_setting("Remove Autoload", setting, Variant());
		c->finish("Removed."); });
	p_tools->_add_operation("project", "main_scene", EDIT, "path:string!", "Changes the scene the project starts with.", HE_MCP_OP {
		if (load_resource(t, c, get_string(c, "path"), "PackedScene").is_null()) {
			return;
		}
		change_setting("Set Main Scene", "application/run/main_scene", get_string(c, "path"));
		c->finish("Main scene changed."); });
	p_tools->_add_operation("project", "actions", READ, "builtin:boolean", "Input actions and their events, optionally with the ones Godot adds.", HE_MCP_OP {
		List<PropertyInfo> properties;
		ProjectSettings::get_singleton()->get_property_list(&properties);
		Array result;
		for (const PropertyInfo &info : properties) {
			if (info.name.begins_with("input/")) {
				const String name = info.name.trim_prefix("input/");
				if (!name.begins_with("ui_") || bool(c->arguments.get("builtin", false))) {
					result.push_back(describe_action(name, ProjectSettings::get_singleton()->get_setting(info.name)));
				}
			}
		}
		c->finish(result); });
	p_tools->_add_operation("project", "action_add", EDIT, "name:string! deadzone:number", "Creates an input action, or changes its dead zone when it exists.", HE_MCP_OP {
		const String name = get_string(c, "name");
		Dictionary action;
		if (!find_action(c, name, action)) {
			return;
		}
		const double deadzone = c->arguments.get("deadzone", action["deadzone"]);
		if (deadzone < 0 || deadzone > 1) {
			c->fail("\"deadzone\" goes from 0 to 1.");
			return;
		}
		action["deadzone"] = deadzone;
		change_setting(vformat("Add Action %s", name), "input/" + name, action);
		c->finish(describe_action(name, action)); });
	p_tools->_add_operation("project", "action_remove", EDIT, "name:string!", "Removes an input action.", HE_MCP_OP {
		const String setting = "input/" + get_string(c, "name");
		if (!ProjectSettings::get_singleton()->has_setting(setting)) {
			c->fail("There is no action with that name.");
			return;
		}
		if (ProjectSettings::get_singleton()->get_input_presets().find(setting)) {
			c->fail("Godot adds that action, so it can't be removed.");
			return;
		}
		change_setting("Remove Action", setting, Variant());
		c->finish("Removed."); });
	p_tools->_add_operation("project", "action_bind", EDIT, "name:string! key:string mouse_button:integer joy_button:integer joy_axis:integer axis_value:number ctrl:boolean shift:boolean alt:boolean meta:boolean unbind:boolean", "Adds an event to an action, creating the action if needed, or takes it away with \"unbind\". Give one of: key such as Space or A, by its physical position, mouse_button (1 left, 2 right, 3 middle), joy_button, or joy_axis with axis_value -1 or 1.", HE_MCP_OP {
		const String name = get_string(c, "name");
		Dictionary action;
		if (!find_action(c, name, action)) {
			return;
		}
		struct Limits {
			const char *name;
			int first;
			int last;
		};
		for (const Limits &range : { Limits{ "mouse_button", int(MouseButton::LEFT), int(MouseButton::MB_XBUTTON2) }, Limits{ "joy_button", 0, int(JoyButton::MAX) - 1 }, Limits{ "joy_axis", 0, int(JoyAxis::MAX) - 1 } }) {
			const double value = c->arguments.get(range.name, range.first);
			if (value < range.first || value > range.last) {
				c->fail(vformat("\"%s\" goes from %d to %d.", range.name, range.first, range.last));
				return;
			}
		}
		Ref<InputEvent> event;
		if (c->arguments.has("key")) {
			const Key key = find_keycode(get_string(c, "key"));
			if (key == Key::NONE) {
				c->fail(vformat("There is no key \"%s\". Use names such as A, Space, Enter, Escape, Left or F1.", get_string(c, "key")));
				return;
			}
			Ref<InputEventKey> key_event;
			key_event.instantiate();
			key_event->set_physical_keycode(key);
			event = key_event;
		} else if (c->arguments.has("mouse_button")) {
			Ref<InputEventMouseButton> button;
			button.instantiate();
			button->set_button_index(MouseButton(int(c->arguments["mouse_button"])));
			event = button;
		} else if (c->arguments.has("joy_button")) {
			Ref<InputEventJoypadButton> button;
			button.instantiate();
			button->set_button_index(JoyButton(int(c->arguments["joy_button"])));
			event = button;
		} else if (c->arguments.has("joy_axis")) {
			Ref<InputEventJoypadMotion> motion;
			motion.instantiate();
			motion->set_axis(JoyAxis(int(c->arguments["joy_axis"])));
			motion->set_axis_value(double(c->arguments.get("axis_value", 1.0)) < 0 ? -1.0f : 1.0f);
			event = motion;
		} else {
			c->fail("Give a \"key\", \"mouse_button\", \"joy_button\" or \"joy_axis\".");
			return;
		}
		event->set_device(-1); // Any device.
		const Ref<InputEventWithModifiers> modifiers = event;
		if (modifiers.is_valid()) {
			modifiers->set_ctrl_pressed(c->arguments.get("ctrl", false));
			modifiers->set_shift_pressed(c->arguments.get("shift", false));
			modifiers->set_alt_pressed(c->arguments.get("alt", false));
			modifiers->set_meta_pressed(c->arguments.get("meta", false));
		}
		Array events = action["events"];
		int found = -1;
		for (int i = 0; i < events.size(); i++) {
			const Ref<InputEvent> existing = events[i];
			if (existing.is_valid() && existing->is_match(event, true)) {
				found = i;
			}
		}
		const bool unbind = c->arguments.get("unbind", false);
		if (unbind && found < 0) {
			c->fail("The action doesn't have that event.");
			return;
		}
		if (unbind || found < 0) {
			if (unbind) {
				events.remove_at(found);
			} else {
				events.push_back(event);
			}
			action["events"] = events;
			change_setting(vformat("Bind %s", name), "input/" + name, action);
		}
		c->finish(describe_action(name, action)); });

	p_tools->_add_group("file", "Project files beyond reading and writing text.");
	p_tools->_add_operation("file", "find", READ, "class:string name:string folder:string limit:integer", "Files that hold a class of resource or its subclasses, such as Texture2D, or whose name contains a text.", HE_MCP_OP {
		Vector<Pair<String, EditorFileSystemDirectory *>> files;
		Vector<int> indices;
		collect_infos(EditorFileSystem::get_singleton()->get_filesystem(), files, indices);
		const String type = get_string(c, "class");
		const String name = get_string(c, "name");
		const String folder = get_string(c, "folder", "res://");
		const int limit = c->arguments.get("limit", 200);
		Array found;
		int total = 0;
		for (int i = 0; i < files.size(); i++) {
			const String path = files[i].first;
			const String file_type = files[i].second->get_file_type(indices[i]);
			const String script_type = files[i].second->get_file_resource_script_class(indices[i]);
			if (!path.begins_with(folder) || (!name.is_empty() && !path.get_file().containsn(name)) || (!type.is_empty() && file_type != type && script_type != type && !ClassDB::is_parent_class(file_type, type))) {
				continue;
			}
			total++;
			if (found.size() < limit) {
				Dictionary item;
				item["path"] = path;
				item["class"] = script_type.is_empty() ? file_type : script_type;
				found.push_back(item);
			}
		}
		Dictionary result;
		result["files"] = found;
		result["total"] = total;
		c->finish(result); });
	p_tools->_add_operation("file", "users", READ, "path:string!", "Files that use another one.", HE_MCP_OP {
		HashMap<String, String> paths;
		paths[get_string(c, "path")] = String();
		c->finish(find_owners(paths)); });
	p_tools->_add_operation("file", "move", EDIT, "path:string! new_path:string!", "Moves or renames a file or folder and updates the scenes, resources and settings that use it. Reports the scripts that mention the old path, which are not changed. Can't be undone.", HE_MCP_OP {
		const String path = get_string(c, "path").rstrip("/");
		const String new_path = get_string(c, "new_path").rstrip("/");
		if (!check_path(t, c, path, true) || !check_path(t, c, new_path, true)) {
			return;
		}
		if (path.simplify_path() == "res://" || new_path == path || (new_path + "/").begins_with(path + "/")) {
			c->fail("It can't be moved there.");
			return;
		}
		if (FileAccess::exists(new_path) || DirAccess::dir_exists_absolute(new_path)) {
			c->fail(vformat("\"%s\" already exists.", new_path));
			return;
		}
		HashMap<String, String> paths;
		if (!collect_moved(c, path, new_path, paths)) {
			return;
		}
		if (!EditorInterface::get_singleton()->get_unsaved_scenes().is_empty()) {
			c->fail("Save the open scenes first, since they may use the file.");
			return;
		}
		const Vector<String> owners = find_owners(paths);
		HashSet<String> to_fix;
		for (const String &owner : owners) {
			to_fix.insert(owner);
		}
		const bool is_file = FileAccess::exists(path);
		Ref<DirAccess> dir = DirAccess::create(DirAccess::ACCESS_RESOURCES);
		dir->make_dir_recursive(new_path.get_base_dir());
		if (dir->rename(path, new_path) != OK) {
			c->fail(vformat("\"%s\" could not be moved.", path));
			return;
		}
		if (is_file) {
			for (const char *suffix : { ".import", ".uid" }) {
				if (FileAccess::exists(path + suffix)) {
					dir->rename(path + suffix, new_path + suffix);
				}
			}
		}
		for (const KeyValue<String, String> &E : paths) {
			const ResourceUID::ID uid = EditorFileSystem::get_singleton()->get_file_uid(E.key);
			if (uid != ResourceUID::INVALID_ID && ResourceUID::get_singleton()->has_id(uid)) {
				ResourceUID::get_singleton()->set_id(uid, E.value);
			}
			to_fix.insert(E.value); // The moved ones can use each other.
		}
		List<Ref<Resource>> cached;
		ResourceCache::get_cached_resources(&cached);
		for (const Ref<Resource> &resource : cached) {
			const String base = resource->get_path().get_slice("::", 0);
			if (paths.has(base)) {
				resource->set_path(paths[base] + resource->get_path().substr(base.length()), true);
			}
		}
		Array updated;
		Array failed;
		for (const String &file : to_fix) {
			List<String> dependencies;
			ResourceLoader::get_dependencies(file, &dependencies);
			if (dependencies.is_empty()) {
				continue;
			}
			// Formats that can't do it, such as scripts, don't give an error.
			const String before = FileAccess::get_md5(file);
			if (ResourceLoader::rename_dependencies(file, paths) != OK) {
				failed.push_back(file);
			} else if (FileAccess::get_md5(file) != before) {
				updated.push_back(file);
			}
		}
		// Settings hold paths too.
		ProjectSettings *settings = ProjectSettings::get_singleton();
		List<PropertyInfo> properties;
		settings->get_property_list(&properties);
		Array changed_settings;
		for (const PropertyInfo &info : properties) {
			const Variant value = settings->get_setting(info.name);
			if (value.is_string()) {
				const String text = value;
				const String plain = text.trim_prefix("*");
				if (paths.has(plain)) {
					settings->set_setting(info.name, (text.begins_with("*") ? "*" : "") + paths[plain]);
					changed_settings.push_back(info.name);
				}
			} else if (value.get_type() == Variant::PACKED_STRING_ARRAY) {
				PackedStringArray list = value;
				bool changed = false;
				for (String &item : list) {
					if (paths.has(item)) {
						item = paths[item];
						changed = true;
					}
				}
				if (changed) {
					settings->set_setting(info.name, list);
					changed_settings.push_back(info.name);
				}
			}
		}
		if (!changed_settings.is_empty()) {
			settings->save();
			ProjectSettingsEditor::get_singleton()->get_autoload_settings()->update_autoload();
		}
		// Scripts can use the path in any way, so they are only reported.
		Vector<String> scripts;
		t->_collect_files("res://", true, "*.gd", scripts);
		Array mentions;
		for (const String &script : scripts) {
			if (FileAccess::get_file_as_string(script).contains(path)) {
				mentions.push_back(script);
			}
		}
		Vector<String> to_update;
		for (const KeyValue<String, String> &E : paths) {
			to_update.push_back(E.key);
			to_update.push_back(E.value);
		}
		EditorFileSystem::get_singleton()->update_files(to_update);
		EditorFileSystem::get_singleton()->scan_changes();
		for (const String &scene : EditorInterface::get_singleton()->get_open_scenes()) {
			if (updated.has(scene)) {
				EditorInterface::get_singleton()->reload_scene_from_path(scene);
			}
		}
		Dictionary result;
		result["moved"] = paths.size();
		result["updated"] = updated;
		result["settings"] = changed_settings;
		result["scripts_with_the_old_path"] = mentions;
		if (!failed.is_empty()) {
			result["not_updated"] = failed;
		}
		c->finish(result); });
	p_tools->_add_operation("file", "remove", EDIT, "path:string! force:boolean", "Moves a file or folder to the trash of the system. When something uses it, it needs \"force\".", HE_MCP_OP {
		const String path = get_string(c, "path").rstrip("/");
		if (!check_path(t, c, path, true)) {
			return;
		}
		if (path.simplify_path() == "res://") {
			c->fail("The project folder can't be removed.");
			return;
		}
		HashMap<String, String> paths;
		if (!collect_moved(c, path, String(), paths)) {
			return;
		}
		Vector<String> owners = find_owners(paths);
		List<PropertyInfo> properties;
		ProjectSettings::get_singleton()->get_property_list(&properties);
		for (const PropertyInfo &info : properties) {
			const Variant value = ProjectSettings::get_singleton()->get_setting(info.name);
			if (value.is_string() && paths.has(String(value).trim_prefix("*"))) {
				owners.push_back("project.godot: " + info.name);
			}
		}
		if (!owners.is_empty() && !bool(c->arguments.get("force", false))) {
			c->fail(vformat("It is used by: %s. Use \"force\" to remove it anyway.", String(", ").join(owners)));
			return;
		}
		if (OS::get_singleton()->move_to_trash(ProjectSettings::get_singleton()->globalize_path(path)) != OK) {
			c->fail("It could not be moved to the trash.");
			return;
		}
		for (const char *suffix : { ".import", ".uid" }) {
			if (FileAccess::exists(path + suffix)) {
				OS::get_singleton()->move_to_trash(ProjectSettings::get_singleton()->globalize_path(path + suffix));
			}
		}
		Vector<String> to_update;
		for (const KeyValue<String, String> &E : paths) {
			to_update.push_back(E.key);
		}
		EditorFileSystem::get_singleton()->update_files(to_update);
		EditorFileSystem::get_singleton()->scan_changes();
		c->finish(vformat("%d files moved to the trash.", int(paths.size()))); });
	p_tools->_add_operation("file", "scan", EDIT, "", "Looks for files that changed outside the editor, imports them and updates the project classes.", HE_MCP_OP {
		EditorFileSystem::get_singleton()->scan();
		c->wait(120000); }, HE_MCP_OP {
		EditorFileSystem *files = EditorFileSystem::get_singleton();
		// The import starts some frames after the scan.
		if (files->is_scanning() || files->is_importing()) {
			c->stage = 0;
		} else if (++c->stage > 10) {
			c->finish("The project files are up to date.");
		} });
	p_tools->_add_operation("file", "reimport", EDIT, "paths:array!", "Imports files again, such as textures, models and sounds.", HE_MCP_OP {
		Vector<String> files;
		Array skipped;
		for (const Variant &path : Array(c->arguments["paths"])) {
			if (!check_path(t, c, path)) {
				return;
			}
			if (FileAccess::exists(String(path) + ".import")) {
				files.push_back(path);
			} else {
				skipped.push_back(path);
			}
		}
		if (!files.is_empty()) {
			EditorFileSystem::get_singleton()->reimport_files(files);
		}
		Array broken;
		for (const String &file : files) {
			if (!ResourceLoader::is_import_valid(file)) {
				broken.push_back(file);
			}
		}
		Dictionary result;
		result["imported"] = files.size() - broken.size();
		result["failed"] = broken;
		result["not_imported_files"] = skipped;
		c->finish(result); });
	p_tools->_add_operation("file", "import_get", READ, "path:string!", "Importer and import options of a file.", HE_MCP_OP {
		const String path = get_string(c, "path");
		Ref<ConfigFile> config;
		config.instantiate();
		if (!check_path(t, c, path)) {
			return;
		}
		if (config->load(path + ".import") != OK) {
			c->fail(vformat("\"%s\" is not an imported file.", path));
			return;
		}
		Dictionary options;
		if (config->has_section("params")) {
			for (const String &key : config->get_section_keys("params")) {
				options[key] = to_json(config->get_value("params", key));
			}
		}
		Dictionary result;
		result["importer"] = config->get_value("remap", "importer", String());
		result["class"] = config->get_value("remap", "type", String());
		result["valid"] = ResourceLoader::is_import_valid(path);
		result["options"] = options;
		c->finish(result); });
	p_tools->_add_operation("file", "import_set", EDIT, "path:string! options:object!", "Changes import options of a file and imports it again. Can't be undone.", HE_MCP_OP {
		const String path = get_string(c, "path");
		Ref<ConfigFile> config;
		config.instantiate();
		if (!check_path(t, c, path)) {
			return;
		}
		if (config->load(path + ".import") != OK || !config->has_section("params")) {
			c->fail(vformat("\"%s\" is not an imported file with options.", path));
			return;
		}
		for (const KeyValue<Variant, Variant> &kv : Dictionary(c->arguments["options"])) {
			if (!config->has_section_key("params", kv.key)) {
				c->fail(vformat("There is no option \"%s\". They are: %s.", kv.key, String(", ").join(config->get_section_keys("params"))));
				return;
			}
			const Variant before = config->get_value("params", kv.key);
			Variant value = kv.value;
			if (before.get_type() != Variant::NIL && !convert(t, c, kv.key, before.get_type(), kv.value, value)) {
				return;
			}
			config->set_value("params", kv.key, value);
		}
		if (config->save(path + ".import") != OK) {
			c->fail("The options could not be saved.");
			return;
		}
		EditorFileSystem::get_singleton()->reimport_files({ path });
		if (!ResourceLoader::is_import_valid(path)) {
			c->fail("The options were saved, but the file could not be imported. See logs.");
			return;
		}
		c->finish("Imported again."); });

	p_tools->_add_group("editor", "The editor itself.");
	p_tools->_add_operation("editor", "select", EDIT, "paths:array!", "Selects nodes of the open scene.", HE_MCP_OP {
		Vector<Node *> nodes;
		for (const Variant &path : Array(c->arguments["paths"])) {
			c->arguments["path"] = path;
			Node *node = get_node(t, c, "path", StringName(), false);
			if (!node) {
				return;
			}
			nodes.push_back(node);
		}
		EditorSelection *selection = EditorInterface::get_singleton()->get_selection();
		selection->clear();
		for (Node *node : nodes) {
			selection->add_node(node);
		}
		c->finish(vformat("%d nodes selected.", int(nodes.size()))); });
	p_tools->_add_operation("editor", "monitors", READ, "names:array", "Performance of the editor: frames per second, memory, draw calls and more. For the game use game.status.", HE_MCP_OP {
		const Performance *performance = Performance::get_singleton();
		const Array names = c->arguments.get("names", Array());
		Dictionary result;
		for (int i = 0; i < Performance::MONITOR_MAX; i++) {
			const String name = performance->get_monitor_name(Performance::Monitor(i));
			if (names.is_empty() || names.has(name)) {
				result[name] = performance->get_monitor(Performance::Monitor(i));
			}
		}
		c->finish(result); });
	p_tools->_add_operation("editor", "view_3d", READ, "", "What the 3D editor shows: grid, gizmos, snapping and cameras.", HE_MCP_OP { c->finish(to_json(Node3DEditor::get_singleton()->get_state())); });
	p_tools->_add_operation("editor", "clear_logs", EDIT, "", "Clears the output panel and the logs of these tools.", HE_MCP_OP {
		const int count = t->logs.size();
		t->logs.clear();
		EditorNode::get_log()->clear();
		c->finish(vformat("%d entries cleared.", count)); });
	p_tools->_add_operation("editor", "quit", EDIT, "discard:boolean", "Closes the editor. With unsaved scenes or scripts it needs \"discard\".", HE_MCP_OP {
		if (!bool(c->arguments.get("discard", false))) {
			if (!EditorInterface::get_singleton()->get_unsaved_scenes().is_empty()) {
				c->fail("There are unsaved scenes. Save them or use \"discard\".");
				return;
			}
			const PackedStringArray scripts = ScriptEditor::get_singleton()->get_unsaved_files();
			if (!scripts.is_empty()) {
				c->fail(vformat("There are unsaved scripts: %s. Save them or use \"discard\".", String(", ").join(scripts)));
				return;
			}
		}
		c->finish("Closing the editor.");
		// After the answer is sent.
		SceneTree::get_singleton()->create_timer(0.5)->connect("timeout", callable_mp(SceneTree::get_singleton(), &SceneTree::quit).bind(0)); });

	p_tools->_add_group("tests", "Tests of the project: files named test_*.gd or *_test.gd with functions named test_*.");
	p_tools->_add_operation("tests", "run", EDIT, "targets:array filter:string timeout:integer", "Runs the tests in another process and returns the failures. targets: files or folders. timeout: seconds for all of them, 300 by default.", HE_MCP_OP {
		const String report = get_tests_report();
		DirAccess::make_dir_recursive_absolute(report.get_base_dir());
		if (FileAccess::exists(report)) {
			DirAccess::remove_absolute(report);
		}
		List<String> arguments = { "--path", ProjectSettings::get_singleton()->globalize_path("res://"), "--he-test-report", report };
		if (!get_string(c, "filter").is_empty()) {
			arguments.push_back("--he-test-filter");
			arguments.push_back(get_string(c, "filter"));
		}
		arguments.push_back("--he-test");
		for (const Variant &target : Array(c->arguments.get("targets", Array()))) {
			if (!check_path(t, c, target)) {
				return;
			}
			arguments.push_back(target);
		}
		ProcessID process = 0;
		if (OS::get_singleton()->create_process(OS::get_singleton()->get_executable_path(), arguments, &process) != OK) {
			c->fail("The tests could not be started.");
			return;
		}
		c->token = process;
		c->wait(uint64_t(MAX(1, int(c->arguments.get("timeout", 300)))) * 1000); }, HE_MCP_OP {
		if (OS::get_singleton()->is_process_running(c->token)) {
			if (OS::get_singleton()->get_ticks_msec() > c->deadline) {
				stop_tests(c->token);
				c->fail("The tests did not finish in time and were stopped.");
			}
			return;
		}
		finish_tests(c, false); });
	p_tools->_add_operation("tests", "results", READ, "all:boolean", "Results of the last run, all of them or only the failures.", HE_MCP_OP { finish_tests(c, c->arguments.get("all", false)); });

	p_tools->_add_group("addon", "Tools that the editor plugins of the project offer. A plugin offers them with the methods _get_mcp_tools(), that returns a list of {name, description, parameters}, and _call_mcp_tool(name, arguments).");
	p_tools->_add_operation("addon", "list", READ, "", "Tools of the plugins.", HE_MCP_OP {
		Array tools;
		EditorPlugin *plugin = nullptr;
		get_addon_tools(tools, String(), plugin);
		c->finish(to_json(tools)); });
	p_tools->_add_operation("addon", "call", EDIT, "name:string! arguments:object", "Uses a tool of a plugin.", HE_MCP_OP {
		Array tools;
		EditorPlugin *plugin = nullptr;
		const String name = get_string(c, "name");
		if (!get_addon_tools(tools, name, plugin)) {
			c->fail(vformat("No plugin offers \"%s\".", name));
			return;
		}
		c->finish(to_json(plugin->call("_call_mcp_tool", name, c->arguments.get("arguments", Dictionary())), get_root())); });
}
