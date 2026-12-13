/**************************************************************************/
/*  he_mcp_ops.cpp                                                        */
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

#include "he_mcp_ops.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/object/class_db.h"
#include "core/object/script_language.h"
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/file_system/editor_file_system.h"
#include "scene/main/node.h"
#include "scene/resources/packed_scene.h"

Node *HEMCPOps::get_root() {
	return EditorInterface::get_singleton()->get_edited_scene_root();
}

Node *HEMCPOps::get_node(HEMCPTools *p_tools, Call p_call, const String &p_argument, const StringName &p_class, bool p_edit) {
	Node *node = p_tools->_get_node(p_call, p_argument);
	if (!node || (p_edit && !p_tools->_check_editable(p_call, node))) {
		return nullptr;
	}
	if (p_class != StringName() && !node->is_class(p_class)) {
		p_call->fail(vformat("\"%s\" is a %s, not a %s.", p_call->arguments[p_argument], node->get_class(), p_class));
		return nullptr;
	}
	return node;
}

bool HEMCPOps::check_path(HEMCPTools *p_tools, Call p_call, const String &p_path, bool p_write) {
	return p_tools->_check_path(p_call, p_path, p_write);
}

Ref<Resource> HEMCPOps::load_resource(HEMCPTools *p_tools, Call p_call, const String &p_path, const StringName &p_class) {
	if (!check_path(p_tools, p_call, p_path)) {
		return Ref<Resource>();
	}
	Ref<Resource> resource;
	if (ResourceLoader::exists(p_path)) {
		resource = ResourceLoader::load(p_path);
	}
	if (resource.is_null()) {
		p_call->fail(vformat("The resource \"%s\" could not be loaded.", p_path));
	} else if (!resource->is_class(p_class)) {
		p_call->fail(vformat("\"%s\" is a %s, not a %s.", p_path, resource->get_class(), p_class));
		return Ref<Resource>();
	}
	return resource;
}

Ref<Resource> HEMCPOps::create_resource(HEMCPTools *p_tools, Call p_call, const String &p_class, const Dictionary &p_properties, const StringName &p_base) {
	String native = p_class;
	Ref<Script> script;
	if (ScriptServer::is_global_class(p_class)) {
		script = ResourceLoader::load(ScriptServer::get_global_class_path(p_class));
		native = ScriptServer::get_global_class_native_base(p_class);
	}
	if (!ClassDB::class_exists(native) || !ClassDB::is_parent_class(native, p_base) || !ClassDB::can_instantiate(native)) {
		p_call->fail(vformat("\"%s\" is not a class of %s that can be created.", p_class, p_base));
		return Ref<Resource>();
	}
	Ref<Resource> resource = Ref<Resource>(Object::cast_to<Resource>(ClassDB::instantiate(native)));
	if (script.is_valid()) {
		resource->set_script(script);
	}
	if (!set_properties(p_tools, p_call, resource.ptr(), p_properties)) {
		return Ref<Resource>();
	}
	return resource;
}

bool HEMCPOps::store_resource(HEMCPTools *p_tools, Call p_call, const Ref<Resource> &p_resource, const String &p_path, bool p_overwrite) {
	if (!check_path(p_tools, p_call, p_path, true)) {
		return false;
	}
	List<String> extensions;
	ResourceSaver::get_recognized_extensions(p_resource, &extensions);
	if (!extensions.find(p_path.get_extension().to_lower())) {
		p_call->fail(vformat("A %s can't be saved as \"%s\". Use the extension .tres.", p_resource->get_class(), p_path.get_file()));
		return false;
	}
	if (FileAccess::exists(p_path) && !p_overwrite && p_resource->get_path() != p_path) {
		p_call->fail(vformat("\"%s\" already exists. Use \"overwrite\" to replace it.", p_path));
		return false;
	}
	DirAccess::make_dir_recursive_absolute(p_path.get_base_dir());

	// What already uses the file has to see the change.
	Ref<Resource> saved = p_resource;
	const Ref<Resource> cached = ResourceCache::get_ref(p_path);
	if (cached.is_valid() && cached != p_resource) {
		if (cached->get_class() == p_resource->get_class() && cached->get_script() == p_resource->get_script()) {
			cached->copy_from(p_resource);
			saved = cached;
		} else {
			saved->set_path(p_path, true);
		}
	}
	const Error error = ResourceSaver::save(saved, p_path, ResourceSaver::FLAG_CHANGE_PATH);
	if (error != OK) {
		p_call->fail(vformat("\"%s\" could not be saved: %s.", p_path, error_names[error]));
		return false;
	}
	EditorFileSystem::get_singleton()->update_file(p_path);
	return true;
}

bool HEMCPOps::convert(HEMCPTools *p_tools, Call p_call, const String &p_name, Variant::Type p_type, const Variant &p_value, Variant &r_value) {
	String error;
	if (!p_tools->_convert_value(PropertyInfo(p_type, p_name), p_value, r_value, error)) {
		p_call->fail(error);
		return false;
	}
	return true;
}

bool HEMCPOps::convert_properties(HEMCPTools *p_tools, Call p_call, Object *p_object, const Dictionary &p_properties, Changes &r_changes) {
	for (const KeyValue<Variant, Variant> &kv : p_properties) {
		Variant value;
		String error;
		if (!p_tools->_convert_property(p_object, kv.key, kv.value, value, error)) {
			p_call->fail(error);
			return false;
		}
		r_changes.push_back({ kv.key, value });
	}
	return true;
}

bool HEMCPOps::set_properties(HEMCPTools *p_tools, Call p_call, Object *p_object, const Dictionary &p_properties) {
	return p_tools->_apply_properties(p_call, p_object, p_properties);
}

EditorUndoRedoManager *HEMCPOps::begin(const String &p_action) {
	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	undo_redo->create_action("MCP: " + p_action, UndoRedo::MERGE_DISABLE, get_root());
	return undo_redo;
}

void HEMCPOps::add_changes(EditorUndoRedoManager *p_undo_redo, Object *p_object, const Changes &p_changes) {
	for (const Pair<String, Variant> &change : p_changes) {
		const NodePath property = NodePath(change.first).get_as_property_path();
		p_undo_redo->add_do_method(p_object, "set_indexed", property, change.second);
	}
	// Backwards, since setting a property can change others.
	for (int i = p_changes.size() - 1; i >= 0; i--) {
		const NodePath property = NodePath(p_changes[i].first).get_as_property_path();
		p_undo_redo->add_undo_method(p_object, "set_indexed", property, p_object->get_indexed(property.get_subnames()));
	}
	p_undo_redo->add_do_method(p_object, "notify_property_list_changed");
	p_undo_redo->add_undo_method(p_object, "notify_property_list_changed");
}

void HEMCPOps::add_node(EditorUndoRedoManager *p_undo_redo, Node *p_parent, Node *p_node) {
	p_undo_redo->add_do_method(p_parent, "add_child", p_node, true);
	List<Node *> pending;
	pending.push_back(p_node);
	while (!pending.is_empty()) {
		Node *node = pending.front()->get();
		pending.pop_front();
		p_undo_redo->add_do_method(node, "set_owner", get_root());
		for (int i = 0; i < node->get_child_count(false); i++) {
			Node *child = node->get_child(i, false);
			// What belongs to an instantiated scene keeps its owner.
			if (!child->get_owner() || child->get_owner() == get_root()) {
				pending.push_back(child);
			}
		}
	}
	p_undo_redo->add_do_reference(p_node);
	p_undo_redo->add_undo_method(p_parent, "remove_child", p_node);
}

void HEMCPOps::change_resource(EditorUndoRedoManager *p_undo_redo, const Ref<Resource> &p_resource, const Ref<Resource> &p_changed) {
	p_undo_redo->add_do_method(p_resource.ptr(), "copy_from_resource", p_changed);
	p_undo_redo->add_undo_method(p_resource.ptr(), "copy_from_resource", p_resource->duplicate());
}

bool HEMCPOps::change(HEMCPTools *p_tools, Call p_call, Object *p_object, const Dictionary &p_properties, const String &p_action) {
	Changes changes;
	if (!convert_properties(p_tools, p_call, p_object, p_properties, changes)) {
		return false;
	}
	EditorUndoRedoManager *undo_redo = begin(p_action);
	add_changes(undo_redo, p_object, changes);
	undo_redo->commit_action();
	return true;
}

void HEMCPOps::finish_node(HEMCPTools *p_tools, Call p_call, Node *p_node) {
	int budget = 50;
	p_call->finish(p_tools->_describe_node(p_node, get_root(), 3, budget));
}

void HEMCPOps::create_node(HEMCPTools *p_tools, Call p_call, Node *p_parent, Node *p_node) {
	const String name = get_string(p_call, "name").validate_node_name();
	p_node->set_name(name.is_empty() ? p_node->get_class() : name);
	EditorUndoRedoManager *undo_redo = begin(vformat("Add %s", p_node->get_class()));
	add_node(undo_redo, p_parent, p_node);
	undo_redo->commit_action();
	finish_node(p_tools, p_call, p_node);
}

void HEMCPOps::deliver_resource(HEMCPTools *p_tools, Call p_call, const Ref<Resource> &p_resource) {
	const String save_path = get_string(p_call, "save_path");
	Dictionary result;
	if (!save_path.is_empty()) {
		if (!store_resource(p_tools, p_call, p_resource, save_path, p_call->arguments.get("overwrite", false))) {
			return;
		}
		result["saved"] = save_path;
	}
	if (p_call->arguments.has("path")) {
		Node *node = get_node(p_tools, p_call, "path");
		if (!node) {
			return;
		}
		const String property = get_string(p_call, "property");
		bool valid = false;
		node->get_indexed(NodePath(property).get_as_property_path().get_subnames(), &valid);
		if (property.is_empty() || !valid) {
			p_call->fail(vformat("%s has no property \"%s\".", node->get_class(), property));
			return;
		}
		const Ref<Resource> value = save_path.is_empty() ? p_resource : Ref<Resource>(ResourceLoader::load(save_path));
		EditorUndoRedoManager *undo_redo = begin(vformat("Set %s", property));
		if (property == "sprite_frames") {
			// Changing the frames also changes the current animation.
			for (const char *name : { "animation", "frame", "frame_progress" }) {
				undo_redo->add_undo_property(node, name, node->get(name));
			}
		}
		add_changes(undo_redo, node, { { property, value } });
		undo_redo->commit_action();
		if (node->get_indexed(NodePath(property).get_as_property_path().get_subnames()) != Variant(value)) {
			EditorUndoRedoManager::get_singleton()->undo_history(EditorNode::get_editor_data().get_current_edited_scene_history_id());
			p_call->fail(vformat("\"%s\" doesn't accept a %s.", property, value->get_class()));
			return;
		}
		result["node"] = String(get_root()->get_path_to(node));
		result["property"] = property;
	} else if (save_path.is_empty()) {
		p_call->fail("Say where to put the resource: a node with \"path\" and \"property\", or a file with \"save_path\".");
		return;
	}
	result["class"] = p_resource->get_class();
	p_call->finish(result);
}

Dictionary HEMCPOps::describe(Object *p_object, bool p_all) {
	List<PropertyInfo> list;
	p_object->get_property_list(&list);
	Dictionary result;
	for (const PropertyInfo &info : list) {
		if (!(info.usage & (p_all ? PROPERTY_USAGE_DEFAULT : PROPERTY_USAGE_EDITOR)) || (info.usage & (PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_GROUP | PROPERTY_USAGE_SUBGROUP)) || info.name == "resource_path") {
			continue;
		}
		const Variant value = p_object->get(info.name);
		if (!p_all && ClassDB::class_get_default_property_value(p_object->get_class_name(), info.name) == value) {
			continue;
		}
		result[info.name] = HEMCPTools::to_json(value, get_root());
	}
	return result;
}

int HEMCPOps::find_name(const String &p_name, const Vector<String> &p_names) {
	const String name = p_name.to_lower().remove_chars(" _-");
	for (int i = 0; i < p_names.size(); i++) {
		if (p_names[i].to_lower().remove_chars(" _-") == name) {
			return i;
		}
	}
	return -1;
}

bool HEMCPOps::get_choice(Call p_call, const String &p_argument, const Vector<String> &p_choices, int &r_index, int p_default) {
	if (!p_call->arguments.has(p_argument) && p_default >= 0) {
		r_index = p_default;
		return true;
	}
	r_index = find_name(get_string(p_call, p_argument), p_choices);
	if (r_index < 0) {
		p_call->fail(vformat("\"%s\" must be one of: %s.", p_argument, String(", ").join(p_choices)));
		return false;
	}
	return true;
}

bool HEMCPOps::take_reply(HEMCPTools *p_tools, int64_t p_request, bool &r_ok, Variant &r_result) {
	if (!p_tools->replies.has(p_request)) {
		return false;
	}
	const Array reply = p_tools->replies[p_request];
	p_tools->replies.erase(p_request);
	r_ok = reply[0];
	r_result = reply[1];
	return true;
}
