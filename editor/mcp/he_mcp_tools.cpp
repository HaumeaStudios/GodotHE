/**************************************************************************/
/*  he_mcp_tools.cpp                                                      */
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

#include "he_mcp_tools.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/core_bind.h"
#include "core/debugger/debugger_marshalls.h"
#include "core/he_version.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_uid.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/editor_language.h"
#include "core/object/script_language.h"
#include "core/os/os.h"
#include "core/string/string_builder.h"
#include "core/variant/variant_parser.h"
#include "editor/debugger/editor_debugger_node.h"
#include "editor/debugger/editor_debugger_plugin.h"
#include "editor/debugger/script_editor_debugger.h"
#include "editor/doc/doc_tools.h"
#include "editor/doc/editor_help.h"
#include "editor/docks/scene_tree_dock.h"
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_log.h"
#include "editor/editor_node.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/mcp/he_mcp_ops.h"
#include "editor/run/editor_run_bar.h"
#include "editor/script/script_editor_plugin.h"
#include "scene/debugger/scene_debugger_object.h"
#include "scene/main/viewport.h"
#include "scene/resources/packed_scene.h"
#include "scene/resources/shader.h"
#include "scene/resources/shader_include.h"
#include "scene/resources/texture.h"

static constexpr int MAX_LOGS = 5000;
static constexpr int MAX_NODES = 1500;
static constexpr int MAX_FILES = 2000;
static constexpr int64_t MAX_FILE_SIZE = 4 * 1024 * 1024;

HEMCPTools *HEMCPTools::singleton = nullptr;

void HEMCPCall::finish(const Variant &p_result) {
	Dictionary text;
	text["type"] = "text";
	text["text"] = p_result.is_string() ? String(p_result) : HEMCPTools::stringify(p_result, "  ");
	content.push_back(text);
	done = true;
}

void HEMCPCall::finish_image(const Ref<Image> &p_image, int p_max_size) {
	if (p_image.is_null() || p_image->is_empty()) {
		fail("There is no image to capture. The editor may be running without a display.");
		return;
	}
	Ref<Image> image = p_image->duplicate();
	if (image->is_compressed()) {
		image->decompress();
	}
	const int largest = MAX(image->get_width(), image->get_height());
	if (largest > p_max_size) {
		const double scale = double(p_max_size) / largest;
		image->resize(MAX(1, int(image->get_width() * scale)), MAX(1, int(image->get_height() * scale)), Image::INTERPOLATE_LANCZOS);
	}
	image->convert(Image::FORMAT_RGB8);
	Dictionary item;
	item["type"] = "image";
	item["mimeType"] = "image/png";
	item["data"] = CoreBind::Marshalls::get_singleton()->raw_to_base64(image->save_png_to_buffer());
	content.push_back(item);
	done = true;
}

void HEMCPCall::fail(const String &p_message) {
	content.clear();
	finish(p_message);
	failed = true;
}

void HEMCPCall::wait(uint64_t p_msec) {
	deadline = OS::get_singleton()->get_ticks_msec() + p_msec;
}

// Conversions.

String HEMCPTools::stringify(const Variant &p_value, const String &p_indent) {
	const String text = JSON::stringify(p_value, p_indent, false, true);
	StringBuilder result;
	int copied = 0;
	for (int i = 0; i < text.length(); i++) {
		int length = 1;
		char32_t character = text[i];
		if (character == '\\' && i + 1 < text.length()) {
			length = 2;
			character = text[i + 1] == 'v' ? '\v' : ' ';
		}
		if (character < 0x20 && character != '\n') {
			result += text.substr(copied, i - copied);
			result += "\\u" + String::num_int64(character, 16).lpad(4, "0");
			copied = i + length;
		}
		i += length - 1;
	}
	result += text.substr(copied);
	return result.as_string();
}

Variant HEMCPTools::to_json(const Variant &p_value, const Node *p_root, int p_depth) {
	if (p_depth > 64) {
		return "...";
	}
	switch (p_value.get_type()) {
		case Variant::NIL:
		case Variant::BOOL:
		case Variant::INT:
		case Variant::STRING:
			return p_value;
		case Variant::FLOAT: {
			const double value = p_value;
			return Math::is_finite(value) ? p_value : Variant(String::num(value));
		}
		case Variant::STRING_NAME:
		case Variant::NODE_PATH:
			return String(p_value);
		case Variant::OBJECT: {
			Object *object = p_value.get_validated_object();
			if (!object) {
				return Variant();
			}
			Dictionary result;
			result["class"] = object->get_class();
			if (Resource *resource = Object::cast_to<Resource>(object)) {
				if (!resource->get_path().is_empty()) {
					result["path"] = resource->get_path();
				}
			} else if (Node *node = Object::cast_to<Node>(object)) {
				if (p_root && (node == p_root || p_root->is_ancestor_of(node))) {
					result["node"] = String(p_root->get_path_to(node));
				}
			}
			return result;
		}
		case Variant::ARRAY: {
			Array result;
			for (const Variant &item : Array(p_value)) {
				result.push_back(to_json(item, p_root, p_depth + 1));
			}
			return result;
		}
		case Variant::DICTIONARY: {
			Dictionary result;
			for (const KeyValue<Variant, Variant> &kv : Dictionary(p_value)) {
				result[kv.key.is_string() ? String(kv.key) : kv.key.stringify()] = to_json(kv.value, p_root, p_depth + 1);
			}
			return result;
		}
		default: {
			String text;
			VariantWriter::write_to_string(p_value, text);
			return text;
		}
	}
}

static bool parse_variant(const String &p_text, Variant &r_value) {
	// Objects are created by class name, never from text.
	const String compact = p_text.remove_chars(" \t\r\n");
	const bool has_comments = p_text.contains_char(';');
	for (const String name : { "Object", "Resource" }) {
		if (compact.contains(has_comments ? name : name + "(")) {
			return false;
		}
	}
	VariantParser::StreamString stream;
	stream.s = p_text;
	String error;
	int line = 0;
	return VariantParser::parse(&stream, r_value, error, line) == OK;
}

bool HEMCPTools::_convert_property(Object *p_object, const String &p_property, const Variant &p_value, Variant &r_value, String &r_error) const {
	List<PropertyInfo> properties;
	p_object->get_property_list(&properties);
	const PropertyInfo *info = nullptr;
	for (const PropertyInfo &E : properties) {
		if (E.name == p_property) {
			info = &E;
			break;
		}
	}

	if (!info) {
		// Properties outside the editor list, such as a script's plain "var" or sub properties
		// like "position:x", keep the type they already have on the object.
		bool valid = false;
		const Vector<StringName> names = NodePath(p_property).get_as_property_path().get_subnames();
		if (names.size() > 1) {
			Object *owner = p_object->get_indexed(names.slice(0, names.size() - 1), &valid).get_validated_object();
			if (valid && owner) {
				return _convert_property(owner, names[names.size() - 1], p_value, r_value, r_error);
			}
		}
		const Variant current = p_object->get_indexed(names, &valid);
		if (!valid) {
			r_error = vformat("%s has no property \"%s\".", p_object->get_class(), p_property);
			return false;
		}
		return _convert_value(PropertyInfo(current.get_type(), p_property), p_value, r_value, r_error);
	}
	if (info->usage & PROPERTY_USAGE_READ_ONLY) {
		r_error = vformat("\"%s\" is read only.", p_property);
		return false;
	}

	if (!_convert_value(*info, p_value, r_value, r_error)) {
		return false;
	}
	// Its setter has no limits.
	if (p_property == "input_count" && p_object->is_class("AnimationNodeTransition") && (int64_t(r_value) < 0 || int64_t(r_value) > 32)) {
		r_error = "\"input_count\" goes from 0 to 32.";
		return false;
	}
	return true;
}

bool HEMCPTools::_convert_value(const PropertyInfo &p_info, const Variant &p_value, Variant &r_value, String &r_error) const {
	const PropertyInfo *info = &p_info;
	const String &p_property = p_info.name;
	r_value = p_value;
	const Variant::Type type = info->type;

	if ((type == Variant::INT || type == Variant::STRING || type == Variant::STRING_NAME) && p_value.is_string() && (info->hint == PROPERTY_HINT_ENUM || info->hint == PROPERTY_HINT_FLAGS) && !String(p_value).is_valid_int()) {
		// Enums also take the name shown in the inspector.
		const auto simplify = [](const String &p_name) { return p_name.to_lower().remove_chars(" _-"); };
		int64_t next = 0;
		PackedStringArray names;
		for (const String &item : info->hint_string.split(",")) {
			const String name = item.get_slicec(':', 0);
			if (item.contains_char(':')) {
				next = item.get_slicec(':', 1).to_int();
			}
			if (simplify(name) == simplify(p_value)) {
				r_value = type == Variant::INT ? Variant(info->hint == PROPERTY_HINT_FLAGS && !item.contains_char(':') ? int64_t(1) << next : next) : Variant(name);
				return true;
			}
			names.push_back(name);
			next++;
		}
		if (type == Variant::INT) {
			r_error = vformat("\"%s\" must be one of: %s.", p_property, String(", ").join(names));
			return false;
		}
	}
	if (type == Variant::ARRAY && p_value.get_type() == Variant::ARRAY && info->hint == PROPERTY_HINT_ARRAY_TYPE && info->hint_string.contains_char(':')) {
		// Such as "24/17:Texture2D": the type, the hint and its text.
		const String element = info->hint_string.get_slicec(':', 0);
		PropertyInfo item_info;
		item_info.name = p_property;
		item_info.type = Variant::Type(CLAMP(element.get_slicec('/', 0).to_int(), 0, int(Variant::VARIANT_MAX) - 1));
		item_info.hint = PropertyHint(element.get_slicec('/', 1).to_int());
		item_info.hint_string = info->hint_string.substr(element.length() + 1);
		Array items;
		for (const Variant &item : Array(p_value)) {
			Variant converted;
			if (!_convert_value(item_info, item, converted, r_error)) {
				return false;
			}
			items.push_back(converted);
		}
		r_value = items;
		return true;
	}
	if (p_value.get_type() == Variant::DICTIONARY && type != Variant::DICTIONARY && type != Variant::OBJECT && type != Variant::NIL) {
		// {"x": 1, "y": 2} is accepted for the math types.
		Array numbers;
		const Dictionary fields = p_value;
		for (const char *key : { "x", "y", "z", "w", "r", "g", "b", "a" }) {
			if (fields.has(key)) {
				numbers.push_back(fields[key]);
			}
		}
		for (const char *key : { "position", "size" }) {
			if (fields.has(key)) {
				if (fields[key].get_type() == Variant::DICTIONARY) {
					const Dictionary axes = fields[key];
					for (const char *axis : { "x", "y", "z" }) {
						if (axes.has(axis)) {
							numbers.push_back(axes[axis]);
						}
					}
				} else {
					numbers.append_array(fields[key]);
				}
			}
		}
		if (numbers.size() != fields.size() && !fields.has("size")) {
			r_error = vformat("\"%s\" expects a value of type %s.", p_property, Variant::get_type_name(type));
			return false;
		}
		return _convert_value(p_info, numbers, r_value, r_error);
	}

	if (type == Variant::OBJECT) {
		if (p_value.get_type() == Variant::NIL) {
			return true;
		}
		Ref<Resource> resource;
		if (p_value.is_string()) {
			const String text = p_value;
			if (info->hint == PROPERTY_HINT_NODE_TYPE) {
				Node *root = EditorInterface::get_singleton()->get_edited_scene_root();
				Node *target = root ? root->get_node_or_null(text) : nullptr;
				if (!target) {
					r_error = vformat("There is no node \"%s\" for \"%s\".", text, p_property);
					return false;
				}
				r_value = target;
				return true;
			}
			if (!text.begins_with("res://") && !text.begins_with("uid://")) {
				r_error = vformat("\"%s\" expects a resource path or a dictionary with a \"class\".", p_property);
				return false;
			}
			r_error = _get_path_error(ResourceUID::ensure_path(text).get_slice("::", 0), false);
			if (!r_error.is_empty()) {
				return false;
			}
			resource = ResourceLoader::load(text);
			if (resource.is_null()) {
				r_error = vformat("The resource \"%s\" could not be loaded.", text);
				return false;
			}
		} else if (p_value.get_type() == Variant::OBJECT) {
			resource = p_value; // Made by another operation.
			if (resource.is_null()) {
				r_error = vformat("\"%s\" expects a resource.", p_property);
				return false;
			}
		} else if (p_value.get_type() == Variant::DICTIONARY) {
			Dictionary description = p_value;
			const StringName class_name = description.get("class", String());
			if (ScriptServer::is_global_class(class_name)) {
				const Ref<Script> script = ResourceLoader::load(ScriptServer::get_global_class_path(class_name));
				const StringName base = ScriptServer::get_global_class_native_base(class_name);
				if (script.is_valid() && ClassDB::is_parent_class(base, SNAME("Resource")) && ClassDB::can_instantiate(base)) {
					resource = Ref<Resource>(Object::cast_to<Resource>(ClassDB::instantiate(base)));
					resource->set_script(script);
				}
			} else if (!ClassDB::class_exists(class_name) || !ClassDB::is_parent_class(class_name, SNAME("Resource")) || !ClassDB::can_instantiate(class_name)) {
				resource.unref();
			} else {
				resource = Ref<Resource>(Object::cast_to<Resource>(ClassDB::instantiate(class_name)));
			}
			if (resource.is_null()) {
				r_error = vformat("\"%s\" is not a resource class that can be created.", class_name);
				return false;
			}
			// The values can also be apart, in "properties".
			bool separate = false;
			resource->get("properties", &separate);
			if (!separate && description.get("properties", Variant()).get_type() == Variant::DICTIONARY) {
				const Dictionary properties = description["properties"];
				description = description.duplicate();
				description.erase("properties");
				description.merge(properties, true);
			}
			for (const KeyValue<Variant, Variant> &kv : description) {
				if (String(kv.key) == "class") {
					continue;
				}
				Variant value;
				if (!_convert_property(resource.ptr(), kv.key, kv.value, value, r_error)) {
					return false;
				}
				resource->set_indexed(NodePath(String(kv.key)).get_as_property_path().get_subnames(), value);
			}
		} else {
			r_error = vformat("\"%s\" expects a resource.", p_property);
			return false;
		}
		if (info->hint == PROPERTY_HINT_RESOURCE_TYPE && !info->hint_string.is_empty()) {
			bool accepted = false;
			for (const String &allowed : info->hint_string.split(",")) {
				const String name = allowed.strip_edges();
				// Classes made with scripts cannot be checked here.
				accepted = accepted || !ClassDB::class_exists(name) || resource->is_class(name);
			}
			if (!accepted) {
				r_error = vformat("\"%s\" expects %s, not %s.", p_property, info->hint_string, resource->get_class());
				return false;
			}
		}
		r_value = resource;
		return true;
	}

	if (type == Variant::NIL) {
		// Without a known type, only what can't be a normal text is converted.
		if (p_value.is_string() && (String(p_value).begins_with("Vector") || String(p_value).begins_with("Color(") || String(p_value).begins_with("Transform") || String(p_value).begins_with("Quaternion("))) {
			Variant parsed;
			if (parse_variant(p_value, parsed)) {
				r_value = parsed;
			}
		}
		return true;
	}
	if (p_value.get_type() == type) {
		return true;
	}
	if (p_value.is_string() && type != Variant::STRING && type != Variant::STRING_NAME && type != Variant::NODE_PATH) {
		Variant parsed;
		if (type == Variant::COLOR && Color::html_is_valid(p_value)) {
			parsed = Color::html(p_value);
		} else if (type == Variant::COLOR && Color::find_named_color(p_value) >= 0) {
			parsed = Color::named(p_value);
		} else if (!parse_variant(p_value, parsed)) {
			r_error = vformat("\"%s\" expects a value of type %s, for example written as in GDScript.", p_property, Variant::get_type_name(type));
			return false;
		}
		r_value = parsed;
	} else if (p_value.get_type() == Variant::ARRAY && type >= Variant::PACKED_BYTE_ARRAY && type < Variant::VARIANT_MAX) {
		static const Variant::Type element_types[] = { Variant::INT, Variant::INT, Variant::INT, Variant::FLOAT, Variant::FLOAT, Variant::STRING, Variant::VECTOR2, Variant::VECTOR3, Variant::COLOR, Variant::VECTOR4 };
		static_assert(std_size(element_types) == Variant::VARIANT_MAX - Variant::PACKED_BYTE_ARRAY);
		const Variant::Type element_type = element_types[type - Variant::PACKED_BYTE_ARRAY];
		Array items;
		for (const Variant &item : Array(p_value)) {
			Variant converted;
			// The conversion of the engine turns what it doesn't understand into zeros.
			if (!_convert_value(PropertyInfo(element_type, p_property), item, converted, r_error)) {
				return false;
			}
			items.push_back(converted);
		}
		r_value = items;
	} else if (p_value.get_type() == Variant::ARRAY && type < Variant::OBJECT) {
		// [1, 2, 3] is accepted for the math types.
		String numbers;
		for (const Variant &number : Array(p_value)) {
			if (!number.is_num()) {
				r_error = vformat("\"%s\" expects numbers.", p_property);
				return false;
			}
			numbers += (numbers.is_empty() ? "" : ", ") + number.stringify();
		}
		Variant parsed;
		if (!parse_variant(vformat("%s(%s)", Variant::get_type_name(type), numbers), parsed)) {
			r_error = vformat("\"%s\" expects a value of type %s.", p_property, Variant::get_type_name(type));
			return false;
		}
		r_value = parsed;
	}
	if (r_value.get_type() != type) {
		if (!Variant::can_convert_strict(r_value.get_type(), type)) {
			r_error = vformat("\"%s\" expects a value of type %s, not %s.", p_property, Variant::get_type_name(type), Variant::get_type_name(r_value.get_type()));
			return false;
		}
		Variant converted;
		const Variant *argument = &r_value;
		Callable::CallError error;
		Variant::construct(type, converted, &argument, 1, error);
		if (error.error != Callable::CallError::CALL_OK) {
			r_error = vformat("\"%s\" expects a value of type %s.", p_property, Variant::get_type_name(type));
			return false;
		}
		r_value = converted;
	}
	return true;
}

// Helpers.

Node *HEMCPTools::_get_node(const Ref<HEMCPCall> &p_call, const String &p_argument, bool p_required) const {
	Node *root = EditorInterface::get_singleton()->get_edited_scene_root();
	if (!root) {
		p_call->fail("There is no open scene.");
		return nullptr;
	}
	if (!p_call->arguments.has(p_argument)) {
		if (p_required) {
			p_call->fail(vformat("The argument \"%s\" is required.", p_argument));
			return nullptr;
		}
		return root;
	}
	const String path = String(p_call->arguments[p_argument]).trim_prefix("/");
	if (path.is_empty() || path == "." || path == String(root->get_name())) {
		return root;
	}
	Node *node = root->get_node_or_null(path);
	if (!node) {
		node = root->get_node_or_null(path.trim_prefix(String(root->get_name()) + "/"));
	}
	if (!node || (node != root && !root->is_ancestor_of(node))) {
		p_call->fail(vformat("There is no node \"%s\" in the open scene.", path));
		return nullptr;
	}
	return node;
}

bool HEMCPTools::_check_editable(const Ref<HEMCPCall> &p_call, Node *p_node) const {
	Node *root = EditorInterface::get_singleton()->get_edited_scene_root();
	if (p_node == root || p_node->get_owner() == root || (p_node->get_owner() && root->is_editable_instance(p_node->get_owner()))) {
		return true;
	}
	p_call->fail(vformat("\"%s\" belongs to an instantiated scene. Open that scene to change it.", root->get_path_to(p_node)));
	return false;
}

// Nodes of the base of an inherited scene can be changed, but not removed, moved or renamed: the scene can't store it.
bool HEMCPTools::_check_owned(const Ref<HEMCPCall> &p_call, Node *p_node) const {
	Node *root = EditorInterface::get_singleton()->get_edited_scene_root();
	const Ref<SceneState> state = root->get_scene_inherited_state();
	if (p_node != root && state.is_valid() && state->find_node_by_path(root->get_path_to(p_node)) >= 0) {
		p_call->fail(vformat("\"%s\" comes from the scene that this one inherits. Change it there.", root->get_path_to(p_node)));
		return false;
	}
	return true;
}

String HEMCPTools::_get_path_error(const String &p_path, bool p_write) {
	const String path = p_path.simplify_path();
	if (!path.begins_with("res://") || path.contains("..") || path.contains_char('\\') || path.substr(6).contains_char(':')) {
		return "Paths must be inside the project and start with res://.";
	}
	// What follows compares the path as it was given, and so do the tools.
	if (path != "res://" && path != p_path.trim_suffix("/")) {
		return "Write the path without \".\" or repeated slashes.";
	}
	const String folder = path.trim_prefix("res://").get_slicec('/', 0);
	const String data_folder = ProjectSettings::get_singleton()->get_project_data_dir_name();
	if (!folder.is_empty() && (folder.nocasecmp_to(".godot") == 0 || folder.nocasecmp_to(data_folder) == 0 || DirAccess::create(DirAccess::ACCESS_RESOURCES)->is_equivalent("res://" + folder, "res://" + data_folder))) {
		return vformat("The %s folder is private to the editor.", data_folder);
	}
	if (p_write && path.nocasecmp_to("res://project.godot") == 0) {
		return "Use project_setting_set to change the project settings.";
	}
	return String();
}

bool HEMCPTools::_check_path(const Ref<HEMCPCall> &p_call, const String &p_path, bool p_write) const {
	const String error = _get_path_error(p_path, p_write);
	if (!error.is_empty()) {
		p_call->fail(error);
		return false;
	}
	return true;
}

bool HEMCPTools::_apply_properties(const Ref<HEMCPCall> &p_call, Object *p_object, const Dictionary &p_properties) const {
	for (const KeyValue<Variant, Variant> &kv : p_properties) {
		Variant value;
		String error;
		if (!_convert_property(p_object, kv.key, kv.value, value, error)) {
			p_call->fail(error);
			return false;
		}
		p_object->set_indexed(NodePath(String(kv.key)).get_as_property_path().get_subnames(), value);
	}
	return true;
}

Error HEMCPTools::_store_file(const String &p_path, const String &p_content) const {
	const String folder = p_path.get_base_dir();
	if (!DirAccess::dir_exists_absolute(folder)) {
		const Error error = DirAccess::make_dir_recursive_absolute(folder);
		if (error != OK) {
			return error;
		}
	}
	Error error = OK;
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::WRITE, &error);
	if (file.is_null()) {
		return error;
	}
	file->store_string(p_content);
	error = file->get_error();
	return error == ERR_FILE_EOF ? OK : error;
}

void HEMCPTools::_set_node_owner(Node *p_node, Node *p_owner) const {
	p_node->set_owner(p_owner);
	if (!p_node->get_scene_file_path().is_empty()) {
		return;
	}
	for (int i = 0; i < p_node->get_child_count(false); i++) {
		_set_node_owner(p_node->get_child(i, false), p_owner);
	}
}

// Logs and debugger.

void HEMCPTools::_log(const String &p_source, const String &p_type, const String &p_text) {
	LogEntry entry;
	entry.index = next_log++;
	entry.source = p_source;
	entry.type = p_type;
	entry.text = p_text;
	logs.push_back(entry);
	if (logs.size() > MAX_LOGS) {
		logs.pop_front();
	}
}

void HEMCPTools::push_editor_log(const String &p_text, int p_type) {
	if (!singleton) {
		return;
	}
	String type = "message";
	if (p_type == EditorLog::MSG_TYPE_ERROR) {
		type = "error";
	} else if (p_type == EditorLog::MSG_TYPE_WARNING) {
		type = "warning";
	}
	singleton->_log("output", type, p_text);
}

void HEMCPTools::_session_started() {
	break_active = false;
	stack_frames.clear();
	stack_variables.clear();
	replies.clear();
}

void HEMCPTools::_session_stopped() {
	break_active = false;
}

void HEMCPTools::_debug_data(const String &p_message, const Array &p_data) {
	if (p_message == "error") {
		DebuggerMarshalls::OutputError error;
		if (!error.deserialize(p_data)) {
			return;
		}
		String text = error.error_descr.is_empty() ? error.error : error.error_descr;
		text += vformat("\n   at: %s (%s:%d)", error.source_func, error.source_file, error.source_line);
		for (const ScriptLanguage::StackInfo &frame : error.callstack) {
			text += vformat("\n   from: %s (%s:%d)", frame.func, frame.file, frame.line);
		}
		_log("game", error.warning ? "warning" : "error", text);
	} else if (p_message == "debug_enter" && p_data.size() >= 2) {
		break_active = true;
		break_reason = p_data[1];
		_log("game", "break", break_reason);
	} else if (p_message == "debug_exit") {
		break_active = false;
		stack_frames.clear();
	} else if (p_message == "stack_dump") {
		DebuggerMarshalls::ScriptStackDump dump;
		dump.deserialize(p_data);
		stack_frames.clear();
		for (const ScriptLanguage::StackInfo &frame : dump.frames) {
			Dictionary item;
			item["frame"] = stack_frames.size();
			item["function"] = frame.func;
			item["file"] = frame.file;
			item["line"] = frame.line;
			stack_frames.push_back(item);
		}
	} else if (p_message == "stack_frame_vars" && !p_data.is_empty()) {
		stack_variables.clear();
		stack_variables_expected = p_data[0];
	} else if (p_message == "stack_frame_var") {
		DebuggerMarshalls::ScriptStackVariable variable;
		if (variable.deserialize(p_data)) {
			static const char *scopes[] = { "local", "member", "global", "evaluation" };
			Dictionary item;
			item["name"] = variable.name;
			item["scope"] = variable.type >= 0 && variable.type < 4 ? scopes[variable.type] : "unknown";
			item["value"] = to_json(variable.value);
			stack_variables.push_back(item);
		}
	} else if (p_message == "he_mcp:reply" && p_data.size() == 3) {
		replies[p_data[0]] = Array{ p_data[1], p_data[2] };
	} else if (p_message == "scene:scene_tree") {
		tree_updates++;
	} else if (p_message == "scene:inspect_objects") {
		inspected = p_data;
		inspect_updates++;
	} else if (p_message == "game_view:get_screenshot" && p_data.size() == 4) {
		if (int64_t(p_data[0]) >= int64_t(1) << 40) {
			screenshots[p_data[0]] = p_data[3];
		}
	}
}

static ScriptEditorDebugger *get_debugger() {
	return EditorDebuggerNode::get_singleton()->get_default_debugger();
}

static bool require_game(const Ref<HEMCPCall> &p_call) {
	if (get_debugger()->is_session_active()) {
		return true;
	}
	p_call->fail("The game is not running.");
	return false;
}

// Reading tools.

void HEMCPTools::_editor_state(const Ref<HEMCPCall> &p_call) {
	EditorInterface *editor = EditorInterface::get_singleton();
	Dictionary result;
	result["engine"] = Engine::get_singleton()->get_version_info()["string"];
	result["project"] = GLOBAL_GET("application/config/name");
	result["project_path"] = ProjectSettings::get_singleton()->globalize_path("res://");
	result["main_scene"] = GLOBAL_GET("application/run/main_scene");
	Node *root = editor->get_edited_scene_root();
	result["edited_scene"] = root ? Variant(root->get_scene_file_path()) : Variant();
	result["open_scenes"] = editor->get_open_scenes();
	result["unsaved_scenes"] = editor->get_unsaved_scenes();
	Array selection;
	if (root) {
		for (const Variant &item : editor->get_selection()->get_selected_nodes()) {
			Node *node = Object::cast_to<Node>(item);
			if (node && (node == root || root->is_ancestor_of(node))) {
				selection.push_back(String(root->get_path_to(node)));
			}
		}
	}
	result["selected_nodes"] = selection;
	result["running"] = editor->is_playing_scene();
	result["game_connected"] = get_debugger()->is_session_active();
	result["paused_in_debugger"] = break_active;
	result["last_log"] = next_log - 1;
	p_call->finish(result);
}

Dictionary HEMCPTools::_describe_node(Node *p_node, Node *p_root, int p_depth, int &r_budget) const {
	r_budget--;
	Dictionary result;
	result["name"] = String(p_node->get_name());
	result["class"] = p_node->get_class();
	result["path"] = String(p_root->get_path_to(p_node));
	const Ref<Script> script = p_node->get_script();
	if (script.is_valid()) {
		result["script"] = script->get_path();
	}
	if (p_node != p_root && !p_node->get_scene_file_path().is_empty()) {
		result["instance_of"] = p_node->get_scene_file_path();
	}
	const int count = p_node->get_child_count(false);
	if (count == 0) {
		return result;
	}
	if (p_depth == 0 || r_budget <= 0) {
		result["child_count"] = count;
		return result;
	}
	Array children;
	for (int i = 0; i < count && r_budget > 0; i++) {
		children.push_back(_describe_node(p_node->get_child(i, false), p_root, p_depth - 1, r_budget));
	}
	result["children"] = children;
	if (children.size() < count) {
		result["child_count"] = count;
	}
	return result;
}

void HEMCPTools::_scene_tree(const Ref<HEMCPCall> &p_call) {
	Node *node = _get_node(p_call, "path", false);
	if (!node) {
		return;
	}
	int budget = MAX_NODES;
	p_call->finish(_describe_node(node, EditorInterface::get_singleton()->get_edited_scene_root(), p_call->arguments.get("depth", 32), budget));
}

void HEMCPTools::_node_get(const Ref<HEMCPCall> &p_call) {
	Node *node = _get_node(p_call, "path");
	if (!node) {
		return;
	}
	Node *root = EditorInterface::get_singleton()->get_edited_scene_root();
	const Array wanted = p_call->arguments.get("properties", Array());
	const bool all = p_call->arguments.get("all", false);

	Dictionary properties;
	if (!wanted.is_empty()) {
		for (const Variant &name : wanted) {
			bool valid = false;
			const Variant value = node->get_indexed(NodePath(String(name)).get_as_property_path().get_subnames(), &valid);
			if (!valid) {
				p_call->fail(vformat("%s has no property \"%s\".", node->get_class(), name));
				return;
			}
			properties[name] = to_json(value, root);
		}
	} else {
		List<PropertyInfo> list;
		node->get_property_list(&list);
		for (const PropertyInfo &info : list) {
			if (!(info.usage & PROPERTY_USAGE_EDITOR) || (info.usage & (PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_GROUP | PROPERTY_USAGE_SUBGROUP))) {
				continue;
			}
			const Variant value = node->get(info.name);
			if (!all) {
				const Variant fallback = ClassDB::class_get_default_property_value(node->get_class_name(), info.name);
				if (fallback == value) {
					continue;
				}
			}
			properties[info.name] = to_json(value, root);
		}
	}

	int budget = 1;
	Dictionary result = _describe_node(node, root, 0, budget);
	result["properties"] = properties;
	Array groups;
	List<Node::GroupInfo> group_list;
	node->get_groups(&group_list);
	for (const Node::GroupInfo &group : group_list) {
		if (group.persistent) {
			groups.push_back(String(group.name));
		}
	}
	result["groups"] = groups;
	Array node_connections;
	List<Object::Connection> connection_list;
	node->get_all_signal_connections(&connection_list);
	for (const Object::Connection &connection : connection_list) {
		Node *target = Object::cast_to<Node>(connection.callable.get_object());
		if (!(connection.flags & CONNECT_PERSIST) || !target) {
			continue;
		}
		Dictionary item;
		item["signal"] = String(connection.signal.get_name());
		item["target"] = String(root->get_path_to(target));
		item["method"] = String(connection.callable.get_method());
		node_connections.push_back(item);
	}
	result["connections"] = node_connections;
	p_call->finish(result);
}

static String describe_method(const DocData::MethodDoc &p_method) {
	String arguments;
	for (const DocData::ArgumentDoc &argument : p_method.arguments) {
		arguments += (arguments.is_empty() ? "" : ", ") + argument.name + ": " + argument.type;
		if (!argument.default_value.is_empty()) {
			arguments += " = " + argument.default_value;
		}
	}
	return p_method.name + "(" + arguments + ")" + (p_method.return_type.is_empty() ? "" : " -> " + p_method.return_type) + (p_method.qualifiers.is_empty() ? "" : " " + p_method.qualifiers);
}

void HEMCPTools::_class_docs(const Ref<HEMCPCall> &p_call) {
	const String name = p_call->arguments.get("class", "");
	const String member = p_call->arguments.get("member", "");
	DocTools *docs = EditorHelp::get_doc_data();
	const DocData::ClassDoc *doc = docs ? docs->class_list.getptr(name) : nullptr;
	if (!doc) {
		Array similar;
		if (docs) {
			for (const KeyValue<String, DocData::ClassDoc> &kv : docs->class_list) {
				if (kv.key.containsn(name) && similar.size() < 20) {
					similar.push_back(kv.key);
				}
			}
		}
		p_call->fail(vformat("There is no class \"%s\". Similar names: %s", name, similar));
		return;
	}

	Dictionary result;
	result["class"] = doc->name;
	result["inherits"] = doc->inherits;
	if (member.is_empty()) {
		result["brief"] = doc->brief_description.strip_edges();
		result["description"] = doc->description.dedent().strip_edges();
	}
	const auto add_methods = [&](const char *p_key, const Vector<DocData::MethodDoc> &p_methods) {
		Array list;
		for (const DocData::MethodDoc &method : p_methods) {
			if (member.is_empty()) {
				list.push_back(describe_method(method));
			} else if (method.name == member) {
				Dictionary item;
				item["signature"] = describe_method(method);
				item["description"] = method.description.dedent().strip_edges();
				list.push_back(item);
			}
		}
		if (!list.is_empty()) {
			result[p_key] = list;
		}
	};
	add_methods("constructors", doc->constructors);
	add_methods("methods", doc->methods);
	add_methods("signals", doc->signals);
	Array properties;
	for (const DocData::PropertyDoc &property : doc->properties) {
		const String signature = property.name + ": " + property.type + (property.default_value.is_empty() ? "" : " = " + property.default_value);
		if (member.is_empty()) {
			properties.push_back(signature);
		} else if (property.name == member) {
			Dictionary item;
			item["signature"] = signature;
			item["description"] = property.description.dedent().strip_edges();
			properties.push_back(item);
		}
	}
	if (!properties.is_empty()) {
		result["properties"] = properties;
	}
	Array constants;
	for (const DocData::ConstantDoc &constant : doc->constants) {
		if (member.is_empty() || constant.name == member || constant.enumeration == member) {
			constants.push_back(constant.name + " = " + constant.value + (constant.enumeration.is_empty() ? "" : " (" + constant.enumeration + ")") + (member.is_empty() ? "" : ": " + constant.description.strip_edges()));
		}
	}
	if (!constants.is_empty()) {
		result["constants"] = constants;
	}
	if (!member.is_empty() && result.size() == 2) {
		p_call->fail(vformat("%s has no member \"%s\". It may be inherited from %s.", name, member, doc->inherits));
		return;
	}
	p_call->finish(result);
}

void HEMCPTools::_collect_files(const String &p_dir, bool p_recursive, const String &p_pattern, Vector<String> &r_files) const {
	Ref<DirAccess> dir = DirAccess::open(p_dir);
	if (dir.is_null()) {
		return;
	}
	Vector<String> folders;
	Vector<String> files;
	dir->list_dir_begin();
	for (String entry = dir->get_next(); !entry.is_empty(); entry = dir->get_next()) {
		if (entry.begins_with(".")) {
			continue;
		}
		if (dir->current_is_dir()) {
			folders.push_back(entry);
		} else if (!entry.ends_with(".import") && !entry.ends_with(".uid") && (p_pattern.is_empty() || entry.matchn(p_pattern))) {
			files.push_back(entry);
		}
	}
	dir->list_dir_end();
	files.sort();
	folders.sort();
	for (const String &file : files) {
		r_files.push_back(p_dir.path_join(file));
	}
	for (const String &folder : folders) {
		const String path = p_dir.path_join(folder);
		if (p_recursive) {
			if (r_files.size() < MAX_FILES) {
				_collect_files(path, true, p_pattern, r_files);
			}
		} else {
			r_files.push_back(path + "/");
		}
	}
}

void HEMCPTools::_list_files(const Ref<HEMCPCall> &p_call) {
	const String path = p_call->arguments.get("path", "res://");
	if (!_check_path(p_call, path, false)) {
		return;
	}
	if (!DirAccess::dir_exists_absolute(path)) {
		p_call->fail(vformat("There is no folder \"%s\".", path));
		return;
	}
	Vector<String> files;
	_collect_files(path, p_call->arguments.get("recursive", false), p_call->arguments.get("pattern", ""), files);
	String text;
	for (int i = 0; i < MIN(files.size(), MAX_FILES); i++) {
		text += files[i] + "\n";
	}
	if (files.size() > MAX_FILES) {
		text += "The list was cut, use a narrower path or pattern.\n";
	}
	p_call->finish(text.is_empty() ? String("No files.") : text);
}

void HEMCPTools::_read_file(const Ref<HEMCPCall> &p_call) {
	const String path = p_call->arguments.get("path", "");
	if (!_check_path(p_call, path, false)) {
		return;
	}
	Ref<FileAccess> file = FileAccess::open(path, FileAccess::READ);
	if (file.is_null()) {
		p_call->fail(vformat("\"%s\" could not be opened.", path));
		return;
	}
	if (int64_t(file->get_length()) > MAX_FILE_SIZE) {
		p_call->fail(vformat("\"%s\" is too large to be read.", path));
		return;
	}
	const Vector<uint8_t> bytes = file->get_buffer(file->get_length());
	String text;
	if (!bytes.is_empty() && (bytes.has(0) || text.append_utf8((const char *)bytes.ptr(), bytes.size()) != OK)) {
		p_call->fail(vformat("\"%s\" is not a text file.", path));
		return;
	}
	const int start = MAX(1, int(p_call->arguments.get("start_line", 1)));
	const int end = p_call->arguments.get("end_line", 0);
	if (start > 1 || end > 0) {
		const Vector<String> lines = text.split("\n");
		text = String();
		for (int i = start - 1; i < (end > 0 ? MIN(end, lines.size()) : lines.size()); i++) {
			text += lines[i] + "\n";
		}
	}
	p_call->finish(text);
}

void HEMCPTools::_search_files(const Ref<HEMCPCall> &p_call) {
	const String query = p_call->arguments.get("query", "");
	const String path = p_call->arguments.get("path", "res://");
	if (query.is_empty()) {
		p_call->fail("The argument \"query\" is required.");
		return;
	}
	if (!_check_path(p_call, path, false)) {
		return;
	}
	const bool match_case = p_call->arguments.get("match_case", false);
	Vector<String> files;
	_collect_files(path, true, p_call->arguments.get("pattern", ""), files);
	static const char *text_extensions[] = { "gd", "tscn", "tres", "gdshader", "gdshaderinc", "cfg", "godot", "json", "txt", "md", "csv", "cs", "xml", nullptr };
	String text;
	int matches = 0;
	for (const String &name : files) {
		bool is_text = false;
		for (int i = 0; text_extensions[i]; i++) {
			is_text = is_text || name.get_extension().to_lower() == text_extensions[i];
		}
		if (!is_text) {
			continue;
		}
		const Vector<String> lines = FileAccess::get_file_as_string(name).split("\n");
		for (int i = 0; i < lines.size() && matches < 200; i++) {
			if (match_case ? lines[i].contains(query) : lines[i].containsn(query)) {
				text += vformat("%s:%d: %s\n", name, i + 1, lines[i].strip_edges().left(300));
				matches++;
			}
		}
		if (matches >= 200) {
			text += "Only the first 200 matches are listed.\n";
			break;
		}
	}
	p_call->finish(text.is_empty() ? String("No matches.") : text);
}

Dictionary HEMCPTools::_validate_source(const String &p_path, const String &p_source) const {
	Dictionary result;
	ScriptLanguage *language = ScriptServer::get_language_for_extension(p_path.get_extension());
	if (!language || !language->get_editor_language()) {
		result["valid"] = false;
		result["errors"] = Array{ "There is no script language for this file." };
		return result;
	}
	List<EditorLanguage::ScriptError> errors;
	List<EditorLanguage::Warning> warnings;
	result["valid"] = language->get_editor_language()->validate(p_source, p_path, &errors, &warnings, nullptr, nullptr);
	Array error_list;
	for (const EditorLanguage::ScriptError &error : errors) {
		error_list.push_back(vformat("%s:%d:%d: %s", error.path.is_empty() ? p_path : error.path, error.start_line, error.start_column, error.message));
	}
	Array warning_list;
	for (const EditorLanguage::Warning &warning : warnings) {
		warning_list.push_back(vformat("%s:%d: %s", p_path, warning.start_line, warning.message));
	}
	result["errors"] = error_list;
	result["warnings"] = warning_list;
	return result;
}

void HEMCPTools::_validate_script(const Ref<HEMCPCall> &p_call) {
	const String path = p_call->arguments.get("path", "");
	if (!_check_path(p_call, path, false)) {
		return;
	}
	String source;
	if (p_call->arguments.has("content")) {
		source = p_call->arguments["content"];
	} else if (FileAccess::exists(path)) {
		source = FileAccess::get_file_as_string(path);
	} else {
		p_call->fail(vformat("There is no file \"%s\".", path));
		return;
	}
	p_call->finish(_validate_source(path, source));
}

void HEMCPTools::_read_logs(const Ref<HEMCPCall> &p_call) {
	const int64_t since = p_call->arguments.get("since", 0);
	const int limit = CLAMP(int(p_call->arguments.get("limit", 200)), 1, 2000);
	const String type = p_call->arguments.get("type", "");
	Array lines;
	for (const List<LogEntry>::Element *E = logs.back(); E && lines.size() < limit; E = E->prev()) {
		const LogEntry &entry = E->get();
		if (entry.index <= since) {
			break;
		}
		if (!type.is_empty() && entry.type != type) {
			continue;
		}
		lines.push_back(vformat("[%d] %s %s: %s", entry.index, entry.source, entry.type, entry.text));
	}
	lines.reverse();
	Dictionary result;
	result["last_log"] = next_log - 1;
	result["lines"] = lines;
	p_call->finish(result);
}

void HEMCPTools::_screenshot(const Ref<HEMCPCall> &p_call) {
	const String target = p_call->arguments.get("target", "editor");
	const int max_size = CLAMP(int(p_call->arguments.get("max_size", 1280)), 64, 4096);
	Viewport *viewport = nullptr;
	if (target == "game") {
		if (!require_game(p_call)) {
			return;
		}
		if (break_active) {
			p_call->fail("The game is paused in the debugger.");
			return;
		}
		p_call->token = next_screenshot++;
		get_debugger()->send_message("scene:rq_screenshot", Array{ p_call->token });
		p_call->wait(10000);
		return;
	} else if (target == "editor") {
		viewport = EditorNode::get_singleton()->get_viewport();
	} else if (target == "2d") {
		viewport = EditorInterface::get_singleton()->get_editor_viewport_2d();
	} else if (target == "3d") {
		viewport = EditorInterface::get_singleton()->get_editor_viewport_3d(0);
	} else {
		p_call->fail("\"target\" must be editor, 2d, 3d or game.");
		return;
	}
	const Ref<ViewportTexture> texture = viewport ? viewport->get_texture() : Ref<ViewportTexture>();
	p_call->finish_image(texture.is_valid() ? texture->get_image() : Ref<Image>(), max_size);
}

void HEMCPTools::_screenshot_poll(const Ref<HEMCPCall> &p_call) {
	if (!screenshots.has(p_call->token)) {
		return;
	}
	const String path = screenshots[p_call->token];
	screenshots.erase(p_call->token);
	const Ref<Image> image = Image::load_from_file(path);
	DirAccess::remove_absolute(path);
	p_call->finish_image(image, CLAMP(int(p_call->arguments.get("max_size", 1280)), 64, 4096));
}

void HEMCPTools::_project_setting_get(const Ref<HEMCPCall> &p_call) {
	const String prefix = p_call->arguments.get("name", "");
	List<PropertyInfo> properties;
	ProjectSettings::get_singleton()->get_property_list(&properties);
	Dictionary result;
	for (const PropertyInfo &info : properties) {
		if ((prefix.is_empty() ? ProjectSettings::get_singleton()->is_builtin_setting(info.name) == false : info.name.begins_with(prefix)) && result.size() < 300) {
			result[info.name] = to_json(GLOBAL_GET(info.name));
		}
	}
	if (result.is_empty()) {
		p_call->fail(vformat("There are no settings that start with \"%s\".", prefix));
		return;
	}
	p_call->finish(result);
}

void HEMCPTools::_game_tree(const Ref<HEMCPCall> &p_call) {
	if (!require_game(p_call)) {
		return;
	}
	if (break_active) {
		p_call->fail("The game is paused in the debugger.");
		return;
	}
	p_call->token = tree_updates;
	get_debugger()->request_remote_tree();
	p_call->wait(5000);
}

static Dictionary describe_remote(const List<SceneDebuggerTree::RemoteNode>::Element *&r_element, const String &p_path, int &r_budget) {
	const SceneDebuggerTree::RemoteNode &node = r_element->get();
	const String path = p_path + "/" + node.name;
	Dictionary result;
	result["name"] = node.name;
	result["class"] = node.type_name;
	result["path"] = path;
	result["id"] = String::num_uint64(uint64_t(node.id));
	if (!node.scene_file_path.is_empty()) {
		result["instance_of"] = node.scene_file_path;
	}
	Array children;
	const int count = node.child_count;
	r_budget--;
	for (int i = 0; i < count && r_element->next(); i++) {
		r_element = r_element->next();
		const Dictionary child = describe_remote(r_element, path, r_budget);
		if (r_budget > 0) {
			children.push_back(child);
		}
	}
	if (!children.is_empty()) {
		result["children"] = children;
	}
	if (children.size() < count) {
		result["child_count"] = count;
	}
	return result;
}

void HEMCPTools::_game_tree_poll(const Ref<HEMCPCall> &p_call) {
	if (tree_updates == p_call->token) {
		return;
	}
	const SceneDebuggerTree *tree = get_debugger()->get_remote_tree();
	if (!tree || tree->nodes.is_empty()) {
		p_call->fail("The game did not send its scene tree.");
		return;
	}
	const List<SceneDebuggerTree::RemoteNode>::Element *element = tree->nodes.front();
	int budget = MAX_NODES;
	p_call->finish(describe_remote(element, "", budget));
}

void HEMCPTools::_game_inspect(const Ref<HEMCPCall> &p_call) {
	if (!require_game(p_call)) {
		return;
	}
	const uint64_t id = String(p_call->arguments.get("id", "")).to_int();
	if (id == 0) {
		p_call->fail("The argument \"id\" is required. The ids are in game_tree.");
		return;
	}
	p_call->token = inspect_updates;
	get_debugger()->request_remote_objects(TypedArray<uint64_t>{ id }, false);
	p_call->wait(5000);
}

void HEMCPTools::_game_inspect_poll(const Ref<HEMCPCall> &p_call) {
	if (inspect_updates == p_call->token) {
		return;
	}
	const uint64_t id = String(p_call->arguments["id"]).to_int();
	for (const Variant &item : inspected) {
		const Array object = item;
		if (object.size() != 3 || uint64_t(object[0]) != id) {
			continue;
		}
		Dictionary properties;
		for (const Variant &entry : Array(object[2])) {
			const Array property = entry;
			if (property.size() < 6 || (int64_t(property[4]) & (PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_GROUP | PROPERTY_USAGE_SUBGROUP))) {
				continue;
			}
			properties[property[0]] = to_json(property[5]);
		}
		Dictionary result;
		result["class"] = object[1];
		result["properties"] = properties;
		p_call->finish(result);
		return;
	}
	p_call->token = inspect_updates;
}

void HEMCPTools::_debug_state(const Ref<HEMCPCall> &p_call) {
	if (!break_active) {
		Dictionary result;
		result["paused"] = false;
		result["running"] = get_debugger()->is_session_active();
		p_call->finish(result);
		return;
	}
	stack_variables_expected = -1;
	p_call->wait(5000);
}

void HEMCPTools::_debug_state_poll(const Ref<HEMCPCall> &p_call) {
	if (stack_frames.is_empty()) {
		return;
	}
	if (p_call->stage == 0) {
		p_call->stage = 1;
		stack_variables.clear();
		get_debugger()->request_stack_dump(CLAMP(int(p_call->arguments.get("frame", 0)), 0, stack_frames.size() - 1));
		return;
	}
	if (stack_variables_expected < 0 || stack_variables.size() < stack_variables_expected) {
		return;
	}
	Dictionary result;
	result["paused"] = true;
	result["reason"] = break_reason;
	result["stack"] = stack_frames.duplicate();
	result["variables"] = stack_variables.duplicate();
	p_call->finish(result);
}

// Editing tools.

void HEMCPTools::_scene_open(const Ref<HEMCPCall> &p_call) {
	const String path = p_call->arguments.get("path", "");
	if (!_check_path(p_call, path, false)) {
		return;
	}
	if (!ResourceLoader::exists(path, "PackedScene")) {
		p_call->fail(vformat("\"%s\" is not a scene.", path));
		return;
	}
	const Error error = EditorNode::get_singleton()->open_scene(path);
	Node *root = EditorInterface::get_singleton()->get_edited_scene_root();
	if (error != OK || !root || root->get_scene_file_path() != ResourceUID::ensure_path(path)) {
		p_call->fail(vformat("\"%s\" could not be opened.", path));
		return;
	}
	int budget = MAX_NODES;
	p_call->finish(_describe_node(root, root, 32, budget));
}

static bool contains_scene(Node *p_node, const String &p_path) {
	if (p_node->get_scene_file_path() == p_path) {
		return true;
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		if (contains_scene(p_node->get_child(i), p_path)) {
			return true;
		}
	}
	return false;
}

static Node *create_node(const Ref<HEMCPCall> &p_call, const String &p_class, bool p_in_open_scene = true) {
	if (p_class.begins_with("res://") || p_class.begins_with("uid://")) {
		const Ref<PackedScene> scene = ResourceLoader::load(p_class);
		Node *node = scene.is_valid() ? scene->instantiate(PackedScene::GEN_EDIT_STATE_INSTANCE) : nullptr;
		if (!node) {
			p_call->fail(vformat("\"%s\" is not a scene that can be instantiated.", p_class));
			return nullptr;
		}
		const Node *root = p_in_open_scene ? EditorInterface::get_singleton()->get_edited_scene_root() : nullptr;
		if (root && !root->get_scene_file_path().is_empty() && contains_scene(node, root->get_scene_file_path())) {
			p_call->fail("A scene cannot contain itself.");
			memdelete(node);
			return nullptr;
		}
		return node;
	}
	if (ScriptServer::is_global_class(p_class)) {
		const Ref<Script> script = ResourceLoader::load(ScriptServer::get_global_class_path(p_class));
		const StringName base = ScriptServer::get_global_class_native_base(p_class);
		if (script.is_valid() && ClassDB::is_parent_class(base, SNAME("Node")) && ClassDB::can_instantiate(base)) {
			Node *node = Object::cast_to<Node>(ClassDB::instantiate(base));
			node->set_script(script);
			node->set_name(p_class);
			return node;
		}
	}
	if (!ClassDB::class_exists(p_class) || !ClassDB::is_parent_class(p_class, SNAME("Node")) || !ClassDB::can_instantiate(p_class)) {
		p_call->fail(vformat("\"%s\" is not a node class that can be created.", p_class));
		return nullptr;
	}
	Node *node = Object::cast_to<Node>(ClassDB::instantiate(p_class));
	node->set_name(p_class);
	return node;
}

void HEMCPTools::_scene_new(const Ref<HEMCPCall> &p_call) {
	const String path = p_call->arguments.get("path", "");
	if (!_check_path(p_call, path, true)) {
		return;
	}
	if (path.get_extension() != "tscn" && path.get_extension() != "scn") {
		p_call->fail("Scenes use the extension .tscn.");
		return;
	}
	if (FileAccess::exists(path)) {
		p_call->fail(vformat("\"%s\" already exists.", path));
		return;
	}
	Node *node = create_node(p_call, p_call->arguments.get("root_class", "Node"), false);
	if (!node) {
		return;
	}
	const String name = p_call->arguments.get("root_name", path.get_file().get_basename().to_pascal_case());
	node->set_name(name.validate_node_name());
	DirAccess::make_dir_recursive_absolute(path.get_base_dir());
	EditorNode::get_singleton()->new_scene();
	EditorInterface::get_singleton()->add_root_node(node);
	EditorInterface::get_singleton()->save_scene_as(path);
	if (!FileAccess::exists(path)) {
		p_call->fail(vformat("\"%s\" could not be saved.", path));
		return;
	}
	EditorNode::get_editor_data().set_scene_path(EditorNode::get_editor_data().get_edited_scene(), path);
	p_call->finish(vformat("Created %s and opened it.", path));
}

void HEMCPTools::_scene_save(const Ref<HEMCPCall> &p_call) {
	Node *root = EditorInterface::get_singleton()->get_edited_scene_root();
	if (!root) {
		p_call->fail("There is no open scene.");
		return;
	}
	const String path = root->get_scene_file_path();
	if (path.is_empty()) {
		p_call->fail("The scene was never saved. Create scenes with scene_new.");
		return;
	}
	HEMCPOps::stop_previews(this);
	EditorInterface::get_singleton()->save_scene();
	if (EditorInterface::get_singleton()->get_unsaved_scenes().has(path)) {
		p_call->fail(vformat("%s could not be saved. The logs may have the reason.", path));
		return;
	}
	p_call->finish(vformat("Saved %s.", path));
}

void HEMCPTools::_node_add(const Ref<HEMCPCall> &p_call) {
	Node *parent = _get_node(p_call, "parent", false);
	if (!parent || !_check_editable(p_call, parent)) {
		return;
	}
	Node *root = EditorInterface::get_singleton()->get_edited_scene_root();
	Node *node = create_node(p_call, p_call->arguments.get("class", ""));
	if (!node) {
		return;
	}
	if (p_call->arguments.has("name")) {
		node->set_name(String(p_call->arguments["name"]).validate_node_name());
	}
	if (!_apply_properties(p_call, node, p_call->arguments.get("properties", Dictionary()))) {
		memdelete(node);
		return;
	}

	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	undo_redo->create_action(vformat("MCP: Add %s", node->get_class()), UndoRedo::MERGE_DISABLE, root);
	undo_redo->add_do_method(parent, "add_child", node, true);
	undo_redo->add_do_method(node, "set_owner", root);
	undo_redo->add_do_reference(node);
	undo_redo->add_undo_method(parent, "remove_child", node);
	undo_redo->commit_action();

	int budget = 1;
	p_call->finish(_describe_node(node, root, 0, budget));
}

void HEMCPTools::_node_set(const Ref<HEMCPCall> &p_call) {
	Node *node = _get_node(p_call, "path");
	if (!node || !_check_editable(p_call, node)) {
		return;
	}
	const Dictionary properties = p_call->arguments.get("properties", Dictionary());
	if (properties.is_empty()) {
		p_call->fail("The argument \"properties\" is required.");
		return;
	}
	// Everything is converted first, so the change is applied whole or not at all.
	Vector<Pair<String, Variant>> changes;
	for (const KeyValue<Variant, Variant> &kv : properties) {
		Variant value;
		String error;
		if (!_convert_property(node, kv.key, kv.value, value, error)) {
			p_call->fail(error);
			return;
		}
		changes.push_back({ kv.key, value });
	}
	Node *root = EditorInterface::get_singleton()->get_edited_scene_root();
	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	undo_redo->create_action(vformat("MCP: Change %s", node->get_name()), UndoRedo::MERGE_DISABLE, root);
	HEMCPOps::add_changes(undo_redo, node, changes);
	undo_redo->commit_action();

	Dictionary result;
	for (const Pair<String, Variant> &change : changes) {
		result[change.first] = to_json(node->get_indexed(NodePath(change.first).get_as_property_path().get_subnames()), root);
	}
	p_call->finish(result);
}

static void collect_owned(Node *p_node, Node *p_owner, List<Node *> &r_nodes) {
	if (p_node->get_owner() == p_owner) {
		r_nodes.push_back(p_node);
	}
	for (int i = 0; i < p_node->get_child_count(false); i++) {
		collect_owned(p_node->get_child(i, false), p_owner, r_nodes);
	}
}

void HEMCPTools::_node_remove(const Ref<HEMCPCall> &p_call) {
	Node *node = _get_node(p_call, "path");
	if (!node || !_check_editable(p_call, node)) {
		return;
	}
	Node *root = EditorInterface::get_singleton()->get_edited_scene_root();
	if (node == root) {
		p_call->fail("The root of the scene cannot be removed.");
		return;
	}
	if (node->get_owner() != root) {
		p_call->fail("Nodes of an instantiated scene cannot be removed from here.");
		return;
	}
	if (!_check_owned(p_call, node)) {
		return;
	}
	const String path = String(root->get_path_to(node));
	Node *parent = node->get_parent();
	List<Node *> owned;
	collect_owned(node, root, owned);
	EditorNode::get_singleton()->hide_unused_editors();
	EditorInterface::get_singleton()->get_selection()->remove_node(node);

	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	undo_redo->create_action(vformat("MCP: Remove %s", node->get_name()), UndoRedo::MERGE_DISABLE, root);
	undo_redo->add_do_method(parent, "remove_child", node);
	undo_redo->add_undo_method(parent, "add_child", node, true);
	undo_redo->add_undo_method(parent, "move_child", node, node->get_index(false));
	for (Node *E : owned) {
		undo_redo->add_undo_method(E, "set_owner", root);
	}
	undo_redo->add_undo_reference(node);
	undo_redo->commit_action();
	p_call->finish(vformat("Removed %s.", path));
}

// So the paths of the properties and animations that point to the node follow it.
static void rename_paths(Node *p_node, const String &p_new_path) {
	HashMap<Node *, NodePath> renames;
	List<Pair<Node *, String>> pending;
	pending.push_back({ p_node, p_new_path });
	while (!pending.is_empty()) {
		const Pair<Node *, String> item = pending.front()->get();
		pending.pop_front();
		renames[item.first] = NodePath(item.second);
		for (int i = 0; i < item.first->get_child_count(); i++) {
			Node *child = item.first->get_child(i);
			pending.push_back({ child, item.second + "/" + String(child->get_name()) });
		}
	}
	SceneTreeDock::get_singleton()->perform_node_renames(nullptr, &renames);
}

void HEMCPTools::_node_move(const Ref<HEMCPCall> &p_call) {
	Node *node = _get_node(p_call, "path");
	if (!node || !_check_editable(p_call, node)) {
		return;
	}
	Node *root = EditorInterface::get_singleton()->get_edited_scene_root();
	Node *old_parent = node->get_parent();
	Node *new_parent = old_parent;
	if (p_call->arguments.has("new_parent")) {
		new_parent = _get_node(p_call, "new_parent");
		if (!new_parent || !_check_editable(p_call, new_parent)) {
			return;
		}
	}
	if (node == root || node->get_owner() != root) {
		p_call->fail("This node cannot be moved.");
		return;
	}
	if (!_check_owned(p_call, node)) {
		return;
	}
	if (new_parent == node || node->is_ancestor_of(new_parent)) {
		p_call->fail("A node cannot be moved inside itself.");
		return;
	}
	if (new_parent != old_parent && new_parent->has_node(NodePath(String(node->get_name())))) {
		p_call->fail("The new parent already has a child with that name.");
		return;
	}
	const int old_index = node->get_index(false);
	const int last = new_parent->get_child_count(false) - (new_parent == old_parent ? 1 : 0);
	const int index = p_call->arguments.has("index") ? CLAMP(int(p_call->arguments["index"]), 0, last) : last;

	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	undo_redo->create_action(vformat("MCP: Move %s", node->get_name()), UndoRedo::MERGE_DISABLE, root);
	if (new_parent != old_parent) {
		List<Node *> owned;
		collect_owned(node, root, owned);
		undo_redo->add_do_method(node, "reparent", new_parent, bool(p_call->arguments.get("keep_global_transform", true)));
		for (Node *E : owned) {
			undo_redo->add_do_method(E, "set_owner", root);
		}
		undo_redo->add_do_method(new_parent, "move_child", node, index);
		undo_redo->add_undo_method(node, "reparent", old_parent, false);
		for (Node *E : owned) {
			undo_redo->add_undo_method(E, "set_owner", root);
		}
		for (const char *property : { "transform", "position", "rotation", "scale", "size" }) {
			bool valid = false;
			const Variant value = node->get(property, &valid);
			if (valid) {
				undo_redo->add_undo_property(node, property, value);
			}
		}
		undo_redo->add_undo_method(old_parent, "move_child", node, old_index);
		rename_paths(node, String(new_parent->get_path()) + "/" + String(node->get_name()));
	} else {
		undo_redo->add_do_method(old_parent, "move_child", node, index);
		undo_redo->add_undo_method(old_parent, "move_child", node, old_index);
	}
	undo_redo->commit_action();
	int budget = 1;
	p_call->finish(_describe_node(node, root, 0, budget));
}

void HEMCPTools::_node_rename(const Ref<HEMCPCall> &p_call) {
	Node *node = _get_node(p_call, "path");
	if (!node || !_check_editable(p_call, node)) {
		return;
	}
	const String name = String(p_call->arguments.get("name", "")).validate_node_name();
	if (name.is_empty()) {
		p_call->fail("The argument \"name\" is required.");
		return;
	}
	if (!_check_owned(p_call, node)) {
		return;
	}
	Node *root = EditorInterface::get_singleton()->get_edited_scene_root();
	if (node != root && node->get_parent()->has_node(NodePath(name)) && node->get_parent()->get_node(NodePath(name)) != node) {
		p_call->fail(vformat("There is already a node called \"%s\" there.", name));
		return;
	}
	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	undo_redo->create_action("MCP: Rename Node", UndoRedo::MERGE_DISABLE, root);
	rename_paths(node, String(node->get_parent()->get_path()) + "/" + name);
	undo_redo->add_do_method(node, "set_name", name);
	undo_redo->add_undo_method(node, "set_name", String(node->get_name()));
	undo_redo->commit_action();
	int budget = 1;
	p_call->finish(_describe_node(node, root, 0, budget));
}

void HEMCPTools::_signal_connect(const Ref<HEMCPCall> &p_call) {
	Node *source = _get_node(p_call, "path");
	if (!source) {
		return;
	}
	Node *target = _get_node(p_call, "target");
	if (!target || !_check_editable(p_call, source) || !_check_editable(p_call, target)) {
		return;
	}
	const StringName signal = p_call->arguments.get("signal", String());
	const StringName method = p_call->arguments.get("method", String());
	const bool disconnect = p_call->arguments.get("disconnect", false);
	if (!source->has_signal(signal)) {
		p_call->fail(vformat("%s has no signal \"%s\".", source->get_class(), signal));
		return;
	}
	if (method == StringName()) {
		p_call->fail("The argument \"method\" is required.");
		return;
	}
	const Callable callable(target, method);
	if (source->is_connected(signal, callable) != disconnect) {
		p_call->fail(disconnect ? "That connection does not exist." : "That connection already exists.");
		return;
	}
	if (!disconnect && !target->has_method(method)) {
		const Ref<Script> script = target->get_script();
		if (script.is_null() || !script->has_method(method)) {
			p_call->fail(vformat("The target has no method \"%s\". Add it to its script first.", method));
			return;
		}
	}
	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	undo_redo->create_action(disconnect ? "MCP: Disconnect Signal" : "MCP: Connect Signal", UndoRedo::MERGE_DISABLE, EditorInterface::get_singleton()->get_edited_scene_root());
	if (disconnect) {
		uint32_t flags = CONNECT_PERSIST;
		List<Object::Connection> connection_list;
		source->get_signal_connection_list(signal, &connection_list);
		for (const Object::Connection &connection : connection_list) {
			if (connection.callable == callable) {
				flags = connection.flags;
			}
		}
		undo_redo->add_do_method(source, "disconnect", signal, callable);
		undo_redo->add_undo_method(source, "connect", signal, callable, flags);
	} else {
		undo_redo->add_do_method(source, "connect", signal, callable, int(CONNECT_PERSIST));
		undo_redo->add_undo_method(source, "disconnect", signal, callable);
	}
	undo_redo->commit_action();
	p_call->finish(disconnect ? "Disconnected." : "Connected.");
}

void HEMCPTools::_undo(const Ref<HEMCPCall> &p_call) {
	if (!EditorUndoRedoManager::get_singleton()->undo()) {
		p_call->fail("There is nothing to undo.");
		return;
	}
	p_call->finish("Undone.");
}

void HEMCPTools::_redo(const Ref<HEMCPCall> &p_call) {
	if (!EditorUndoRedoManager::get_singleton()->redo()) {
		p_call->fail("There is nothing to redo.");
		return;
	}
	p_call->finish("Redone.");
}

void HEMCPTools::_finish_script(const Ref<HEMCPCall> &p_call, const String &p_path, const String &p_content) {
	static const char *extensions[] = { "gd", "gdshader", "gdshaderinc", "json", "txt", "md", "csv", "cfg", nullptr };
	bool accepted = false;
	for (int i = 0; extensions[i]; i++) {
		accepted = accepted || p_path.get_extension() == extensions[i];
	}
	if (!accepted) {
		p_call->fail("Only scripts, shaders and text files can be written. Use the scene tools for scenes.");
		return;
	}
	if (ScriptEditor::get_singleton()->get_unsaved_files().has(p_path)) {
		p_call->fail(vformat("%s has unsaved changes in the script editor.", p_path));
		return;
	}
	const Error error = _store_file(p_path, p_content);
	if (error != OK) {
		p_call->fail(vformat("%s could not be written: %s.", p_path, error_names[error]));
		return;
	}
	EditorFileSystem::get_singleton()->update_file(p_path);
	if (ResourceCache::has(p_path)) {
		const Ref<Script> script = ResourceCache::get_ref(p_path);
		if (script.is_valid()) {
			script->set_source_code(p_content);
			script->reload(true);
		} else if (const Ref<Shader> shader = ResourceCache::get_ref(p_path); shader.is_valid()) {
			shader->reload_from_file();
		} else if (const Ref<ShaderInclude> include = ResourceCache::get_ref(p_path); include.is_valid()) {
			include->reload_from_file();
		}
	}
	ScriptEditor::get_singleton()->reload_scripts();
	if (get_debugger()->is_session_active()) {
		EditorDebuggerNode::get_singleton()->reload_scripts({ p_path });
	}
	Dictionary result;
	result["written"] = p_path;
	if (p_path.get_extension() == "gd") {
		result["validation"] = _validate_source(p_path, p_content);
	}
	p_call->finish(result);
}

void HEMCPTools::_script_write(const Ref<HEMCPCall> &p_call) {
	const String path = p_call->arguments.get("path", "");
	if (!_check_path(p_call, path, true)) {
		return;
	}
	if (!p_call->arguments.has("content")) {
		p_call->fail("The argument \"content\" is required.");
		return;
	}
	_finish_script(p_call, path.simplify_path(), p_call->arguments["content"]);
}

void HEMCPTools::_script_edit(const Ref<HEMCPCall> &p_call) {
	const String path = String(p_call->arguments.get("path", "")).simplify_path();
	if (!_check_path(p_call, path, true)) {
		return;
	}
	if (!FileAccess::exists(path)) {
		p_call->fail(vformat("There is no file \"%s\".", path));
		return;
	}
	const String old_text = p_call->arguments.get("old_text", "");
	const String new_text = p_call->arguments.get("new_text", "");
	const String source = FileAccess::get_file_as_string(path);
	const int count = old_text.is_empty() ? 0 : source.count(old_text);
	if (count != 1) {
		p_call->fail(vformat("\"old_text\" must appear exactly once in the file, it appears %d times.", count));
		return;
	}
	_finish_script(p_call, path, source.replace_first(old_text, new_text));
}

void HEMCPTools::_project_setting_set(const Ref<HEMCPCall> &p_call) {
	const String name = p_call->arguments.get("name", "");
	ProjectSettings *settings = ProjectSettings::get_singleton();
	if (!name.contains_char('/') || !p_call->arguments.has("value")) {
		p_call->fail("The arguments \"name\", such as \"application/config/name\", and \"value\" are required.");
		return;
	}
	Variant value = p_call->arguments["value"];
	if (settings->has_setting(name) && value.get_type() != Variant::NIL) {
		String error;
		if (!_convert_property(settings, name, p_call->arguments["value"], value, error)) {
			p_call->fail(error);
			return;
		}
	} else if (!settings->has_setting(name) && value.get_type() != Variant::NIL && !name.begins_with("autoload/")) {
		p_call->fail(vformat("There is no setting \"%s\".", name));
		return;
	}
	if (value.get_type() == Variant::NIL && settings->is_builtin_setting(name)) {
		value = settings->property_get_revert(name);
	}
	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	undo_redo->create_action(vformat("MCP: Set %s", name));
	undo_redo->add_do_property(settings, name, value);
	undo_redo->add_undo_property(settings, name, settings->has_setting(name) ? settings->get_setting(name) : Variant());
	undo_redo->add_do_method(settings, "save");
	undo_redo->add_undo_method(settings, "save");
	undo_redo->commit_action();
	p_call->finish(vformat("%s = %s", name, JSON::stringify(to_json(settings->has_setting(name) ? settings->get_setting(name) : Variant()))));
}

void HEMCPTools::_run(const Ref<HEMCPCall> &p_call) {
	EditorInterface *editor = EditorInterface::get_singleton();
	const String scene = p_call->arguments.get("scene", "main");
	if (editor->is_playing_scene()) {
		p_call->fail("The project is already running. Use stop first.");
		return;
	}
	if (scene == "main") {
		if (String(GLOBAL_GET("application/run/main_scene")).is_empty()) {
			p_call->fail("The project has no main scene.");
			return;
		}
	} else if (scene == "current") {
		Node *root = editor->get_edited_scene_root();
		if (!root || root->get_scene_file_path().is_empty()) {
			p_call->fail("There is no saved scene open.");
			return;
		}
	} else if (!_check_path(p_call, scene, false)) {
		return;
	} else if (!ResourceLoader::exists(scene, "PackedScene")) {
		p_call->fail(vformat("\"%s\" is not a scene.", scene));
		return;
	}
	p_call->token = next_log - 1;
	if (scene == "main") {
		editor->play_main_scene();
	} else if (scene == "current") {
		editor->play_current_scene();
	} else {
		editor->play_custom_scene(scene);
	}
	if (!editor->is_playing_scene()) {
		p_call->fail("The project could not be started. The logs may have the reason.");
		return;
	}
	p_call->wait(20000);
}

void HEMCPTools::_run_poll(const Ref<HEMCPCall> &p_call) {
	// Waits a moment after the connection, to include the errors of the first frames.
	const uint64_t now = OS::get_singleton()->get_ticks_msec();
	const bool playing = EditorInterface::get_singleton()->is_playing_scene();
	if (p_call->stage == 0 && playing) {
		if (get_debugger()->is_session_active()) {
			p_call->stage = 1;
			p_call->deadline = now + 8000;
		}
		return;
	}
	if (playing && !break_active && p_call->deadline > now + 5000) {
		return;
	}
	Array lines;
	for (const LogEntry &entry : logs) {
		if (entry.index > p_call->token && lines.size() < 100) {
			lines.push_back(entry.type + ": " + entry.text);
		}
	}
	Dictionary result;
	result["running"] = playing;
	result["paused_in_debugger"] = break_active;
	result["last_log"] = next_log - 1;
	result["logs"] = lines;
	p_call->finish(result);
}

void HEMCPTools::_stop(const Ref<HEMCPCall> &p_call) {
	if (!EditorInterface::get_singleton()->is_playing_scene()) {
		p_call->fail("The project is not running.");
		return;
	}
	EditorInterface::get_singleton()->stop_playing_scene();
	p_call->finish("Stopped.");
}

void HEMCPTools::_breakpoint_set(const Ref<HEMCPCall> &p_call) {
	const String path = p_call->arguments.get("path", "");
	const int line = p_call->arguments.get("line", 0);
	if (!_check_path(p_call, path, false)) {
		return;
	}
	if (path.get_extension() != "gd" || !FileAccess::exists(path) || line < 1) {
		p_call->fail("A script \"path\" and a \"line\" that starts at 1 are required.");
		return;
	}
	const bool enabled = p_call->arguments.get("enabled", true);
	const Ref<Script> script = ResourceLoader::load(path);
	if (script.is_null()) {
		p_call->fail(vformat("\"%s\" could not be loaded.", path));
		return;
	}
	// Goes through the script editor, which shows it, remembers it and sends it to the debugger.
	EditorDebuggerNode::get_singleton()->emit_signal(SNAME("breakpoint_set_in_tree"), script, line - 1, enabled);
	p_call->finish(vformat("Breakpoint %s at %s:%d.", enabled ? "set" : "removed", path, line));
}

void HEMCPTools::_debug_control(const Ref<HEMCPCall> &p_call) {
	if (!require_game(p_call)) {
		return;
	}
	const String action = p_call->arguments.get("action", "");
	EditorDebuggerNode *debugger = EditorDebuggerNode::get_singleton();
	if (action == "pause") {
		if (break_active) {
			p_call->fail("The game is already paused.");
			return;
		}
		get_debugger()->debug_break();
	} else if (!break_active) {
		p_call->fail("The game is not paused in the debugger.");
		return;
	} else if (action == "continue") {
		debugger->debug_continue();
	} else if (action == "step_into") {
		debugger->debug_step();
	} else if (action == "step_over") {
		debugger->debug_next();
	} else if (action == "step_out") {
		get_debugger()->debug_out();
	} else {
		p_call->fail("\"action\" must be pause, continue, step_into, step_over or step_out.");
		return;
	}
	p_call->finish(vformat("Sent %s. Use debug_state to see where it is.", action));
}

// Registration.

Dictionary HEMCPTools::_type_schema(const String &p_type) {
	Dictionary schema;
	if (p_type == "any") {
		return schema;
	}
	const bool list = p_type == "array" || p_type == "objects" || p_type == "values";
	schema["type"] = list ? String("array") : p_type;
	if (list) {
		Dictionary items;
		if (p_type != "values") {
			items["type"] = p_type == "array" ? "string" : "object";
		}
		schema["items"] = items;
	}
	return schema;
}

bool HEMCPTools::_is_type(const String &p_type, const Variant &p_value) {
	const Variant::Type given = p_value.get_type();
	if (p_type == "objects") {
		if (given != Variant::ARRAY) {
			return false;
		}
		for (const Variant &item : Array(p_value)) {
			if (item.get_type() != Variant::DICTIONARY) {
				return false;
			}
		}
		return true;
	}
	return p_type == "any" || (p_type == "string" && given == Variant::STRING) || (p_type == "boolean" && given == Variant::BOOL) ||
			((p_type == "integer" || p_type == "number") && p_value.is_num()) || (p_type == "object" && given == Variant::DICTIONARY) ||
			((p_type == "array" || p_type == "values") && given == Variant::ARRAY);
}

void HEMCPTools::_add_group(const String &p_name, const String &p_description) {
	Tool tool;
	tool.access = ACCESS_FULL;
	tool.description = p_description;
	tools[p_name] = tool;
	tool_order.push_back(p_name);
}

void HEMCPTools::_add_operation(const String &p_group, const String &p_name, Access p_access, const String &p_params, const String &p_description, OperationFunc p_start, OperationFunc p_poll) {
	// The parameters are written as "name:type", with "!" at the end when they are required.
	Operation operation;
	operation.start = p_start;
	operation.poll = p_poll;
	operation.access = p_access;
	operation.description = p_description;
	for (const String &definition : p_params.split(" ", false)) {
		Param param;
		param.name = definition.get_slicec(':', 0);
		param.type = definition.get_slicec(':', 1).trim_suffix("!");
		param.required = definition.ends_with("!");
		operation.params.push_back(param);
	}
	Tool &tool = tools[p_group];
	tool.access = MIN(tool.access, p_access);
	tool.operations[p_name] = operation;
	tool.operation_order.push_back(p_name);
}

void HEMCPTools::_add_tool(const String &p_name, Access p_access, ToolFunc p_start, ToolFunc p_poll, const String &p_description, const Array &p_params) {
	// Parameters are written as "name:type" or "name:type!" when required, each followed by its description.
	Dictionary properties;
	Array required;
	for (int i = 0; i + 1 < p_params.size(); i += 2) {
		const String definition = p_params[i];
		const String name = definition.get_slicec(':', 0);
		const String type = definition.get_slicec(':', 1).trim_suffix("!");
		Dictionary property = _type_schema(type);
		property["description"] = p_params[i + 1];
		properties[name] = property;
		if (definition.ends_with("!")) {
			required.push_back(name);
		}
	}
	Tool tool;
	tool.start = p_start;
	tool.poll = p_poll;
	tool.access = p_access;
	tool.description = p_description;
	tool.schema["type"] = "object";
	tool.schema["properties"] = properties;
	if (!required.is_empty()) {
		tool.schema["required"] = required;
	}
	tool.schema["additionalProperties"] = false;
	tools[p_name] = tool;
	tool_order.push_back(p_name);
}

Array HEMCPTools::list_tools(Access p_access) const {
	Array list;
	for (const String &name : tool_order) {
		const Tool &tool = tools[name];
		if (tool.access > p_access) {
			continue;
		}
		String description = tool.description;
		Dictionary schema = tool.schema;
		// A batch can run any tool that the access allows.
		bool only_reads = tool.access == ACCESS_READ_ONLY && (name != "batch" || p_access == ACCESS_READ_ONLY);
		if (!tool.operations.is_empty()) {
			Array names;
			description += "\n\nOperations, \"?\" marks what is optional:";
			for (const String &operation_name : tool.operation_order) {
				const Operation &operation = tool.operations[operation_name];
				if (operation.access > p_access) {
					continue;
				}
				only_reads = only_reads && operation.access == ACCESS_READ_ONLY;
				names.push_back(operation_name);
				PackedStringArray params;
				for (const Param &param : operation.params) {
					params.push_back(param.name + (param.required ? "" : "?") + ": " + param.type);
				}
				description += vformat("\n- %s(%s): %s", operation_name, String(", ").join(params), operation.description);
			}
			Dictionary op = _type_schema("string");
			op["enum"] = names;
			Dictionary params = _type_schema("object");
			params["description"] = "Parameters of the operation.";
			Dictionary properties;
			properties["op"] = op;
			properties["params"] = params;
			schema = _type_schema("object");
			schema["properties"] = properties;
			schema["required"] = Array{ "op" };
			schema["additionalProperties"] = false;
		}
		Dictionary annotations;
		annotations["readOnlyHint"] = only_reads;
		annotations["openWorldHint"] = false;
		Dictionary item;
		item["name"] = name;
		item["description"] = description;
		item["inputSchema"] = schema;
		item["annotations"] = annotations;
		list.push_back(item);
	}
	return list;
}

void HEMCPTools::start(const Ref<HEMCPCall> &p_call) {
	const Tool *tool_ptr = tools.getptr(p_call->tool);
	if (!tool_ptr) {
		p_call->fail(vformat("There is no tool \"%s\".", p_call->tool));
		return;
	}
	const Tool &tool = *tool_ptr;
	if (!tool.operations.is_empty()) {
		const String name = p_call->arguments.get("op", String());
		const Operation *operation = tool.operations.getptr(name);
		if (!operation) {
			p_call->fail(vformat("\"op\" must be one of: %s.", String(", ").join(tool.operation_order)));
			return;
		}
		if (operation->access == ACCESS_FULL && p_call->read_only) {
			p_call->fail("The user only allows reading. The access can be changed in the MCP panel of the editor.");
			return;
		}
		if (operation->poll && p_call->in_batch) {
			p_call->fail(vformat("%s.%s takes time, so it can't be in a batch.", p_call->tool, name));
			return;
		}
		// Parameters next to "op" are also accepted.
		Dictionary arguments = p_call->arguments.duplicate();
		arguments.erase("op");
		if (arguments.has("params")) {
			if (arguments["params"].get_type() != Variant::DICTIONARY) {
				p_call->fail("\"params\" must be an object.");
				return;
			}
			const Dictionary params = arguments["params"];
			arguments.erase("params");
			arguments.merge(params, true);
		}
		HashSet<String> known;
		for (const Param &param : operation->params) {
			known.insert(param.name);
			if (!arguments.has(param.name)) {
				if (param.required) {
					p_call->fail(vformat("The parameter \"%s\" is required.", param.name));
					return;
				}
			} else if (!_is_type(param.type, arguments[param.name])) {
				p_call->fail(vformat("The parameter \"%s\" must be of type %s.", param.name, param.type));
				return;
			}
		}
		for (const KeyValue<Variant, Variant> &kv : arguments) {
			if (!known.has(kv.key)) {
				p_call->fail(vformat("%s.%s has no parameter \"%s\".", p_call->tool, name, kv.key));
				return;
			}
		}
		p_call->operation = name;
		p_call->arguments = arguments;
		operation->start(this, p_call);
		return;
	}
	if (tool.poll && p_call->in_batch) {
		p_call->fail(vformat("%s takes time, so it can't be in a batch.", p_call->tool));
		return;
	}
	const Dictionary properties = tool.schema["properties"];
	for (const KeyValue<Variant, Variant> &kv : p_call->arguments) {
		if (!properties.has(kv.key)) {
			p_call->fail(vformat("%s has no argument \"%s\".", p_call->tool, kv.key));
			return;
		}
		const String type = Dictionary(properties[kv.key]).get("type", "any");
		const bool valid = _is_type(type, kv.value);
		if (!valid) {
			p_call->fail(vformat("The argument \"%s\" must be of type %s.", kv.key, type));
			return;
		}
	}
	for (const Variant &name : Array(tool.schema.get("required", Array()))) {
		if (!p_call->arguments.has(name)) {
			p_call->fail(vformat("The argument \"%s\" is required.", name));
			return;
		}
	}
	(this->*tool.start)(p_call);
}

void HEMCPTools::poll(const Ref<HEMCPCall> &p_call) {
	const Tool *tool_ptr = tools.getptr(p_call->tool);
	const Operation *operation = tool_ptr ? tool_ptr->operations.getptr(p_call->operation) : nullptr;
	if (operation && operation->poll) {
		operation->poll(this, p_call);
		if (!p_call->done && OS::get_singleton()->get_ticks_msec() > p_call->deadline) {
			p_call->fail("It did not finish in time.");
		}
		return;
	}
	if (!tool_ptr || !tool_ptr->poll) {
		// A tool without a poll function should already be done; clear it instead of spinning.
		p_call->fail("This tool does not wait for a result.");
		return;
	}
	(this->*tool_ptr->poll)(p_call);
	if (!p_call->done && OS::get_singleton()->get_ticks_msec() > p_call->deadline) {
		p_call->fail("The game did not answer in time.");
	}
}

Node *HEMCPOps::instantiate(Call p_call, const String &p_class) {
	return ::create_node(p_call, p_class);
}

ScriptEditorDebugger *HEMCPOps::get_debugger() {
	return ::get_debugger();
}

bool HEMCPOps::require_game(Call p_call) {
	return ::require_game(p_call);
}

void HEMCPTools::_batch(const Ref<HEMCPCall> &p_call) {
	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	const int history = EditorNode::get_editor_data().get_current_edited_scene_history_id();
	HashMap<int, uint64_t> versions;
	for (const int id : { int(EditorUndoRedoManager::GLOBAL_HISTORY), history }) {
		versions[id] = undo_redo->get_or_create_history(id).undo_redo->get_version();
	}
	Array results;
	int index = 0;
	for (const Variant &item : Array(p_call->arguments["calls"])) {
		const Dictionary description = item;
		Ref<HEMCPCall> call;
		call.instantiate();
		call->tool = description.get("tool", String());
		call->read_only = p_call->read_only;
		call->in_batch = true;
		const Variant arguments = description.get("arguments", Dictionary());
		if (arguments.get_type() != Variant::DICTIONARY || !tools.has(call->tool) || call->tool == "batch" || call->tool == "undo" || call->tool == "redo") {
			call->fail(vformat("Each call needs a \"tool\" and its \"arguments\", and \"%s\" can't be used here.", call->tool));
		} else if (tools[call->tool].access == ACCESS_FULL && call->read_only) {
			call->fail("The user only allows reading. The access can be changed in the MCP panel of the editor.");
		} else {
			call->arguments = arguments;
			start(call);
		}
		if (call->failed) {
			String undone;
			if (bool(p_call->arguments.get("undo_on_error", true))) {
				int count = 0;
				for (const KeyValue<int, uint64_t> &E : versions) {
					while (undo_redo->get_or_create_history(E.key).undo_redo->get_version() > E.value && undo_redo->undo_history(E.key)) {
						count++;
					}
				}
				undone = vformat(" The %d changes made before it were undone, except the ones to files.", count);
			}
			p_call->fail(vformat("Call %d (%s) failed: %s%s", index, call->tool, Dictionary(call->content[0])["text"], undone));
			return;
		}
		for (const Variant &content : call->content) {
			const Dictionary part = content;
			results.push_back(part.get("text", "image"));
		}
		index++;
	}
	p_call->finish(results);
}

// Without it the editor warns about the answers of the game, which arrive through "debug_data".
class HEMCPDebuggerPlugin : public EditorDebuggerPlugin {
	GDCLASS(HEMCPDebuggerPlugin, EditorDebuggerPlugin);

public:
	virtual bool capture(const String &p_message, const Array &p_data, int p_session) override { return true; }
	virtual bool has_capture(const String &p_capture) const override { return p_capture == "he_mcp"; }
};

void HEMCPTools::setup() {
	Ref<HEMCPDebuggerPlugin> plugin;
	plugin.instantiate();
	EditorDebuggerNode::get_singleton()->add_debugger_plugin(plugin);
	ScriptEditorDebugger *debugger = get_debugger();
	debugger->connect("debug_data", callable_mp(this, &HEMCPTools::_debug_data));
	debugger->connect("started", callable_mp(this, &HEMCPTools::_session_started));
	debugger->connect("stopped", callable_mp(this, &HEMCPTools::_session_stopped));
}

HEMCPTools::HEMCPTools() {
	singleton = this;
	const String node_path = "Path of the node from the root of the open scene, \".\" is the root.";
	const String values = "Values by property name. Math types are written as in GDScript, \"Vector3(1, 2, 3)\", or as [1, 2, 3]. Resources are a res:// path or {\"class\": \"BoxMesh\", \"size\": [1, 1, 1]}. \"position:x\" sets one component.";

	_add_tool("editor_state", ACCESS_READ_ONLY, &HEMCPTools::_editor_state, nullptr, "State of the editor: project, open and unsaved scenes, selection and whether the game runs.", {});
	_add_tool("scene_tree", ACCESS_READ_ONLY, &HEMCPTools::_scene_tree, nullptr, "Node tree of the open scene.", { "path:string", node_path, "depth:integer", "Levels of children to include." });
	_add_tool("node_get", ACCESS_READ_ONLY, &HEMCPTools::_node_get, nullptr, "Properties, groups and signal connections of a node. Lists only what differs from the defaults unless asked.", { "path:string!", node_path, "properties:array", "Names of the properties to read.", "all:boolean", "Include the properties that have their default value." });
	_add_tool("class_docs", ACCESS_READ_ONLY, &HEMCPTools::_class_docs, nullptr, "Documentation of a class of this exact engine version, or of a project class.", { "class:string!", "Class name.", "member:string", "Method, property, signal, constant or enum to describe in full." });
	_add_tool("list_files", ACCESS_READ_ONLY, &HEMCPTools::_list_files, nullptr, "Files of the project.", { "path:string", "Folder, res:// by default.", "recursive:boolean", "Include subfolders.", "pattern:string", "File name pattern such as *.gd." });
	_add_tool("read_file", ACCESS_READ_ONLY, &HEMCPTools::_read_file, nullptr, "Content of a text file of the project.", { "path:string!", "res:// path.", "start_line:integer", "First line, from 1.", "end_line:integer", "Last line." });
	_add_tool("search_files", ACCESS_READ_ONLY, &HEMCPTools::_search_files, nullptr, "Finds text in scripts, scenes and other text files.", { "query:string!", "Text to find.", "path:string", "Folder, res:// by default.", "pattern:string", "File name pattern such as *.gd.", "match_case:boolean", "Match upper and lower case." });
	_add_tool("validate_script", ACCESS_READ_ONLY, &HEMCPTools::_validate_script, nullptr, "Errors and warnings of a script, without running it.", { "path:string!", "res:// path of the script.", "content:string", "Source to check instead of the saved file." });
	_add_tool("logs", ACCESS_READ_ONLY, &HEMCPTools::_read_logs, nullptr, "Output of the editor and the game, with runtime errors and their call stack.", { "since:integer", "Only what came after this log number.", "limit:integer", "Most recent entries to return, 200 by default.", "type:string", "message, warning, error or break." });
	_add_tool("screenshot", ACCESS_READ_ONLY, &HEMCPTools::_screenshot, &HEMCPTools::_screenshot_poll, "Image of the editor window, a viewport or the running game.", { "target:string", "editor, 2d, 3d or game.", "max_size:integer", "Largest side in pixels, 1280 by default." });
	_add_tool("project_setting_get", ACCESS_READ_ONLY, &HEMCPTools::_project_setting_get, nullptr, "Project settings.", { "name:string", "Name or prefix such as display/window. Without it, only the settings the project adds." });
	_add_tool("game_tree", ACCESS_READ_ONLY, &HEMCPTools::_game_tree, &HEMCPTools::_game_tree_poll, "Live node tree of the running game.", {});
	_add_tool("game_inspect", ACCESS_READ_ONLY, &HEMCPTools::_game_inspect, &HEMCPTools::_game_inspect_poll, "Live properties of an object of the running game.", { "id:string!", "Id of the object, from game_tree." });
	_add_tool("debug_state", ACCESS_READ_ONLY, &HEMCPTools::_debug_state, &HEMCPTools::_debug_state_poll, "Whether the game is paused in the debugger, why, its call stack and variables.", { "frame:integer", "Stack frame of the variables, 0 is the innermost." });

	_add_tool("scene_open", ACCESS_FULL, &HEMCPTools::_scene_open, nullptr, "Opens a scene in the editor.", { "path:string!", "res:// path of the scene." });
	_add_tool("scene_new", ACCESS_FULL, &HEMCPTools::_scene_new, nullptr, "Creates a scene file and opens it.", { "path:string!", "res:// path of the new .tscn.", "root_class:string", "Class of the root, Node by default.", "root_name:string", "Name of the root." });
	_add_tool("scene_save", ACCESS_FULL, &HEMCPTools::_scene_save, nullptr, "Saves the open scene.", {});
	_add_tool("node_add", ACCESS_FULL, &HEMCPTools::_node_add, nullptr, "Adds a node to the open scene. Can be undone.", { "class:string!", "Node class, project class or res:// path of a scene to instantiate.", "parent:string", node_path, "name:string", "Name of the node.", "properties:object", values });
	_add_tool("node_set", ACCESS_FULL, &HEMCPTools::_node_set, nullptr, "Changes properties of a node of the open scene, including \"script\". Can be undone.", { "path:string!", node_path, "properties:object!", values });
	_add_tool("node_remove", ACCESS_FULL, &HEMCPTools::_node_remove, nullptr, "Removes a node and its children. Can be undone.", { "path:string!", node_path });
	_add_tool("node_move", ACCESS_FULL, &HEMCPTools::_node_move, nullptr, "Changes the parent or the order of a node. Can be undone.", { "path:string!", node_path, "new_parent:string", node_path, "index:integer", "Position between its siblings.", "keep_global_transform:boolean", "Keep its place in the world, true by default." });
	_add_tool("node_rename", ACCESS_FULL, &HEMCPTools::_node_rename, nullptr, "Renames a node. Can be undone.", { "path:string!", node_path, "name:string!", "New name." });
	_add_tool("signal_connect", ACCESS_FULL, &HEMCPTools::_signal_connect, nullptr, "Connects or disconnects a signal in the open scene. Can be undone.", { "path:string!", node_path, "signal:string!", "Signal name.", "target:string!", node_path, "method:string!", "Method of the target.", "disconnect:boolean", "Remove the connection instead." });
	_add_tool("undo", ACCESS_FULL, &HEMCPTools::_undo, nullptr, "Undoes the last change of the open scene or the project.", {});
	_add_tool("redo", ACCESS_FULL, &HEMCPTools::_redo, nullptr, "Redoes the last undone change.", {});
	_add_tool("script_write", ACCESS_FULL, &HEMCPTools::_script_write, nullptr, "Writes a whole script, shader or text file and reports its errors. Reloads it in the editor and the running game.", { "path:string!", "res:// path.", "content:string!", "Full content." });
	_add_tool("script_edit", ACCESS_FULL, &HEMCPTools::_script_edit, nullptr, "Replaces one piece of text of a script, shader or text file and reports its errors.", { "path:string!", "res:// path.", "old_text:string!", "Exact text to replace, it must appear once.", "new_text:string!", "Text to put in its place." });
	_add_tool("project_setting_set", ACCESS_FULL, &HEMCPTools::_project_setting_set, nullptr, "Changes a project setting and saves project.godot. Can be undone.", { "name:string!", "Setting name.", "value:any!", "New value, null restores the default." });
	_add_tool("run", ACCESS_FULL, &HEMCPTools::_run, &HEMCPTools::_run_poll, "Runs the project and returns the output of its first second.", { "scene:string", "main, current or the res:// path of a scene." });
	_add_tool("stop", ACCESS_FULL, &HEMCPTools::_stop, nullptr, "Stops the running project.", {});
	_add_tool("breakpoint_set", ACCESS_FULL, &HEMCPTools::_breakpoint_set, nullptr, "Sets or removes a breakpoint.", { "path:string!", "res:// path of the script.", "line:integer!", "Line, from 1.", "enabled:boolean", "False removes it." });
	_add_tool("debug_control", ACCESS_FULL, &HEMCPTools::_debug_control, nullptr, "Controls the debugger.", { "action:string!", "pause, continue, step_into, step_over or step_out." });
	_add_tool("batch", ACCESS_READ_ONLY, &HEMCPTools::_batch, nullptr, "Runs several tools in order and stops at the first error, undoing the changes made to the scene. Much faster than separate calls.", { "calls:objects!", "List of {\"tool\": name, \"arguments\": {}}.", "undo_on_error:boolean", "True by default." });

	HEMCPOps::register_scene(this);
	HEMCPOps::register_project(this);
	HEMCPOps::register_assets(this);
	HEMCPOps::register_materials(this);
	HEMCPOps::register_animation(this);
	HEMCPOps::register_world(this);
	HEMCPOps::register_game(this);
}

HEMCPTools::~HEMCPTools() {
	singleton = nullptr;
}
