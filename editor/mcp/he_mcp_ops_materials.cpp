/**************************************************************************/
/*  he_mcp_ops_materials.cpp                                              */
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
#include "core/object/class_db.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/mcp/he_mcp_ops.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/resources/material.h"
#include "scene/resources/shader.h"
#include "scene/resources/shader_include.h"
#include "servers/rendering/rendering_server.h"
#include "servers/rendering/shader_language.h"
#include "servers/rendering/shader_preprocessor.h"
#include "servers/rendering/shader_types.h"

#include "modules/modules_enabled.gen.h" // For visual_shader.

#ifdef MODULE_VISUAL_SHADER_ENABLED
#include "modules/visual_shader/visual_shader.h"
#endif

static const Vector<String> &get_material_types() {
	static const Vector<String> types = { "standard", "orm", "canvas_item", "shader", "particles" };
	return types;
}

static Ref<Material> make_material(HEMCPTools *p_tools, HEMCPOps::Call p_call, int p_type, const Dictionary &p_properties, const String &p_shader) {
	static const char *classes[] = { "StandardMaterial3D", "ORMMaterial3D", "CanvasItemMaterial", "ShaderMaterial", "ParticleProcessMaterial" };
	Ref<Material> material = HEMCPOps::create_resource(p_tools, p_call, classes[p_type], Dictionary());
	const Ref<ShaderMaterial> shader_material = material;
	if (shader_material.is_valid() && !p_shader.is_empty()) {
		const Ref<Shader> shader = HEMCPOps::load_resource(p_tools, p_call, p_shader, "Shader");
		if (shader.is_null()) {
			return Ref<Material>();
		}
		shader_material->set_shader(shader);
	}
	if (material.is_null() || !HEMCPOps::set_properties(p_tools, p_call, material.ptr(), p_properties)) {
		return Ref<Material>();
	}
	return material;
}

static bool get_preset(HEMCPOps::Call p_call, Dictionary &r_values) {
	int preset = 0;
	if (!HEMCPOps::get_choice(p_call, "preset", { "metal", "glass", "emissive", "unlit", "matte", "ceramic" }, preset)) {
		return false;
	}
	switch (preset) {
		case 0:
			r_values["albedo_color"] = Color(0.78, 0.79, 0.81);
			r_values["metallic"] = 1.0;
			r_values["roughness"] = 0.25;
			break;
		case 1:
			r_values["albedo_color"] = Color(0.85, 0.94, 1.0, 0.2);
			r_values["transparency"] = int(BaseMaterial3D::TRANSPARENCY_ALPHA);
			r_values["roughness"] = 0.04;
			r_values["metallic_specular"] = 0.9;
			break;
		case 2:
			r_values["albedo_color"] = Color(0.05, 0.05, 0.05);
			r_values["emission_enabled"] = true;
			r_values["emission"] = Color(0.3, 0.75, 1.0);
			r_values["emission_energy_multiplier"] = 3.0;
			break;
		case 3:
			r_values["shading_mode"] = int(BaseMaterial3D::SHADING_MODE_UNSHADED);
			break;
		case 4:
			r_values["roughness"] = 1.0;
			r_values["metallic_specular"] = 0.1;
			break;
		case 5:
			r_values["albedo_color"] = Color(0.95, 0.94, 0.91);
			r_values["roughness"] = 0.35;
			r_values["clearcoat_enabled"] = true;
			r_values["clearcoat"] = 1.0;
			r_values["clearcoat_roughness"] = 0.08;
			break;
	}
	return true;
}

// Finds the property that holds the material of a node.
static bool find_slot(HEMCPOps::Call p_call, Node *p_node, String &r_property) {
	const String slot = HEMCPOps::get_string(p_call, "slot", "auto");
	if (slot.begins_with("surface_") && slot.trim_prefix("surface_").is_valid_int()) {
		r_property = "surface_material_override/" + slot.trim_prefix("surface_");
	} else if (slot == "auto") {
		r_property = p_node->is_class("GeometryInstance3D") ? "material_override" : "material";
	} else if (slot == "override") {
		r_property = "material_override";
	} else if (slot == "overlay") {
		r_property = "material_overlay";
	} else if (slot == "canvas" || slot == "material") {
		r_property = "material";
	} else if (slot == "process") {
		r_property = "process_material";
	} else {
		p_call->fail("\"slot\" must be auto, override, overlay, surface_N, canvas or process.");
		return false;
	}
	bool valid = false;
	p_node->get(r_property, &valid);
	if (!valid) {
		p_call->fail(vformat("%s has no material in \"%s\".", p_node->get_class(), r_property));
	}
	return valid;
}

static Dictionary describe_material(const Ref<Material> &p_material) {
	Dictionary result = HEMCPTools::to_json(p_material);
	const Ref<ShaderMaterial> shader_material = p_material;
	result["properties"] = HEMCPOps::describe(p_material.ptr());
	if (shader_material.is_valid() && shader_material->get_shader().is_valid()) {
		List<PropertyInfo> uniforms;
		shader_material->get_shader()->get_shader_uniform_list(&uniforms);
		Dictionary values;
		for (const PropertyInfo &uniform : uniforms) {
			Dictionary item;
			item["type"] = Variant::get_type_name(uniform.type);
			const Variant value = shader_material->get_shader_parameter(uniform.name);
			item["value"] = HEMCPTools::to_json(value);
			values[uniform.name] = item;
		}
		result["uniforms"] = values;
	}
	return result;
}

static ShaderLanguage::DataType get_global_uniform_type(const StringName &p_name) {
	return ShaderLanguage::DataType(RS::global_shader_uniform_type_get_shader_datatype(RS::get_singleton()->global_shader_parameter_get_type(p_name)));
}

static Dictionary check_shader(const String &p_code, const String &p_path, bool p_include) {
	Dictionary result;
	Array errors;
	const auto add_error = [&](const String &p_file, int p_line, const String &p_text) {
		Dictionary error;
		if (!p_file.is_empty()) {
			error["file"] = p_file;
		}
		error["line"] = p_line;
		error["text"] = p_text;
		errors.push_back(error);
	};

	ShaderPreprocessor preprocessor;
	String code;
	String error_text;
	List<ShaderPreprocessor::FilePosition> positions;
	if (preprocessor.preprocess_for_editor(p_code, p_path, code, &error_text, &positions) != OK) {
		add_error(positions.is_empty() ? String() : positions.back()->get().file, positions.is_empty() ? 0 : positions.back()->get().line, error_text);
	} else {
		ShaderLanguage::ShaderCompileInfo info;
		info.global_shader_uniform_type_func = get_global_uniform_type;
		info.is_include = p_include;
		if (!p_include) {
			const String type = ShaderLanguage::get_shader_type(code);
			static const Vector<String> types = { "spatial", "canvas_item", "particles", "sky", "fog", "texture_blit" };
			const int mode = types.find(type);
			if (mode < 0) {
				add_error(String(), 1, "The shader has to start with shader_type and one of: " + String(", ").join(types) + ".");
				result["valid"] = false;
				result["errors"] = errors;
				return result;
			}
			result["type"] = type;
			info.functions = ShaderTypes::get_singleton()->get_functions(RSE::ShaderMode(mode));
			info.render_modes = ShaderTypes::get_singleton()->get_modes(RSE::ShaderMode(mode));
			info.stencil_modes = ShaderTypes::get_singleton()->get_stencil_modes(RSE::ShaderMode(mode));
			info.shader_types = ShaderTypes::get_singleton()->get_types();
		}
		ShaderLanguage language;
		if (language.compile(code, info) != OK) {
			const Vector<ShaderLanguage::FilePosition> includes = language.get_include_positions();
			const bool in_include = includes.size() > 1;
			add_error(in_include ? includes[includes.size() - 1].file : String(), in_include ? includes[includes.size() - 1].line : language.get_error_line(), language.get_error_text());
		} else if (!p_include) {
			Array uniforms;
			for (const KeyValue<StringName, ShaderLanguage::ShaderNode::Uniform> &E : language.get_shader()->uniforms) {
				const PropertyInfo property = ShaderLanguage::uniform_to_property_info(E.value);
				Dictionary uniform;
				uniform["name"] = String(E.key);
				uniform["type"] = ShaderLanguage::get_datatype_name(E.value.type);
				if (!property.hint_string.is_empty()) {
					uniform["hint"] = property.hint_string;
				}
				uniforms.push_back(uniform);
			}
			result["uniforms"] = uniforms;
			Array modes;
			for (const StringName &mode : language.get_shader()->render_modes) {
				modes.push_back(String(mode));
			}
			result["render_modes"] = modes;
		}
	}
	result["valid"] = errors.is_empty();
	if (!errors.is_empty()) {
		result["errors"] = errors;
	}
	return result;
}

#ifdef MODULE_VISUAL_SHADER_ENABLED
static const Vector<String> &get_shader_modes() {
	static const Vector<String> modes = { "spatial", "canvas_item", "particles", "sky", "fog" };
	return modes;
}

static const Vector<String> &get_shader_stages() {
	static const Vector<String> stages = { "vertex", "fragment", "light", "start", "process", "collide", "start_custom", "process_custom", "sky", "fog" };
	return stages;
}

static bool stage_matches(int p_mode, int p_stage) {
	switch (p_mode) {
		case Shader::MODE_SPATIAL:
		case Shader::MODE_CANVAS_ITEM:
			return p_stage <= VisualShader::TYPE_LIGHT;
		case Shader::MODE_PARTICLES:
			return p_stage >= VisualShader::TYPE_START && p_stage <= VisualShader::TYPE_PROCESS_CUSTOM;
		case Shader::MODE_SKY:
			return p_stage == VisualShader::TYPE_SKY;
		default:
			return p_stage == VisualShader::TYPE_FOG;
	}
}

static String get_node_class(const String &p_name) {
	return p_name.begins_with("VisualShaderNode") ? p_name : "VisualShaderNode" + p_name;
}

struct GraphEditor {
	HEMCPTools *tools = nullptr;
	Ref<HEMCPCall> call;
	Ref<VisualShader> shader;
	HashMap<String, int> ids; // Names given to the new nodes.
	Dictionary added;

	bool find_stage(const Dictionary &p_edit, VisualShader::Type &r_stage) {
		const int stage = HEMCPOps::find_name(p_edit.get("stage", String()), get_shader_stages());
		if (stage < 0 || !stage_matches(shader->get_mode(), stage)) {
			call->fail(vformat("\"%s\" is not a stage of this kind of shader.", p_edit.get("stage", String())));
			return false;
		}
		r_stage = VisualShader::Type(stage);
		return true;
	}

	bool find_id(VisualShader::Type p_stage, const Variant &p_value, int &r_id) {
		const String name = p_value.is_num() ? itos(p_value) : String(p_value); // JSON has no integers.
		if (name == "output") {
			r_id = VisualShader::NODE_ID_OUTPUT;
			return true;
		}
		const int *id = ids.getptr(itos(p_stage) + ":" + name);
		r_id = id ? *id : (p_value.is_num() ? int(p_value) : (name.is_valid_int() ? name.to_int() : -1));
		if (r_id < 0 || !shader->get_node_list(p_stage).has(r_id)) {
			call->fail(vformat("There is no node \"%s\" in that stage.", name));
			return false;
		}
		return true;
	}

	bool set_values(const Ref<VisualShaderNode> &p_node, const Dictionary &p_edit) {
		if (!HEMCPOps::set_properties(tools, call, p_node.ptr(), p_edit.get("properties", Dictionary()))) {
			return false;
		}
		// Values of the ports that are not connected.
		for (const KeyValue<Variant, Variant> &kv : Dictionary(p_edit.get("inputs", Dictionary()))) {
			int port = String(kv.key).is_valid_int() ? String(kv.key).to_int() : -1;
			for (int i = 0; port < 0 && i < p_node->get_input_port_count(); i++) {
				if (p_node->get_input_port_name(i) == String(kv.key)) {
					port = i;
				}
			}
			if (port < 0 || port >= p_node->get_input_port_count()) {
				call->fail(vformat("%s has no input \"%s\".", p_node->get_class(), kv.key));
				return false;
			}
			Variant value;
			if (!HEMCPOps::convert(tools, call, kv.key, p_node->get_input_port_default_value(port).get_type(), kv.value, value)) {
				return false;
			}
			p_node->set_input_port_default_value(port, value);
		}
		return true;
	}

	bool add_node(const Dictionary &p_edit) {
		VisualShader::Type stage;
		if (!find_stage(p_edit, stage)) {
			return false;
		}
		const String class_name = get_node_class(p_edit.get("class", String()));
		if (class_name == "VisualShaderNodeOutput" || !ClassDB::is_parent_class(class_name, "VisualShaderNode") || !ClassDB::can_instantiate(class_name)) {
			call->fail(vformat("There is no visual shader node \"%s\". See visual_shader.node_types.", p_edit.get("class", String())));
			return false;
		}
		const Ref<VisualShaderNode> node = Ref<VisualShaderNode>(Object::cast_to<VisualShaderNode>(ClassDB::instantiate(class_name)));
		if (!node->is_available(shader->get_mode(), stage)) {
			call->fail(vformat("%s can't be used in that stage.", class_name));
			return false;
		}
		Variant position = Vector2(shader->get_node_list(stage).size() * 220 - 600, 100);
		if (p_edit.has("position") && !HEMCPOps::convert(tools, call, "position", Variant::VECTOR2, p_edit["position"], position)) {
			return false;
		}
		int id = shader->get_valid_node_id(stage);
		const Variant id_value = p_edit.get("id", String());
		const String name = id_value.is_num() ? itos(id_value) : String(id_value);
		if (name.is_valid_int()) {
			id = name.to_int();
			if (id <= VisualShader::NODE_ID_OUTPUT || shader->get_node_list(stage).has(id)) {
				call->fail(vformat("The id %d is not free. Ids start at 1.", id));
				return false;
			}
		}
		shader->add_node(stage, node, position, id);
		if (!name.is_empty()) {
			ids[itos(stage) + ":" + name] = id;
			added[get_shader_stages()[stage] + "/" + name] = id;
		}
		return set_values(node, p_edit); // After it knows the kind of shader.
	}

	bool find_port(const Ref<VisualShaderNode> &p_node, const Variant &p_value, bool p_output, int &r_port) {
		const int count = p_output ? p_node->get_output_port_count() : p_node->get_input_port_count();
		const String name = p_value.is_num() ? itos(p_value) : String(p_value); // JSON has no integers.
		r_port = name.is_valid_int() ? name.to_int() : -1;
		if (!name.is_valid_int()) {
			for (int i = 0; i < count; i++) {
				if ((p_output ? p_node->get_output_port_name(i) : p_node->get_input_port_name(i)) == name) {
					r_port = i;
				}
			}
		}
		if (r_port < 0 || r_port >= count) {
			PackedStringArray names;
			for (int i = 0; i < count; i++) {
				names.push_back(vformat("%d %s", i, p_output ? p_node->get_output_port_name(i) : p_node->get_input_port_name(i)));
			}
			call->fail(vformat("%s has no port \"%s\". It has: %s.", p_node->get_class(), name, String(", ").join(names)));
			return false;
		}
		return true;
	}

	bool connect_nodes(const Dictionary &p_edit, bool p_connect) {
		VisualShader::Type stage;
		int from = 0;
		int to = 0;
		int from_port = 0;
		int to_port = 0;
		if (!find_stage(p_edit, stage) || !find_id(stage, p_edit.get("from", String()), from) || !find_id(stage, p_edit.get("to", String()), to) ||
				!find_port(shader->get_node(stage, from), p_edit.get("from_port", 0), true, from_port) || !find_port(shader->get_node(stage, to), p_edit.get("to_port", 0), false, to_port)) {
			return false;
		}
		if (!p_connect) {
			if (!shader->is_node_connection(stage, from, from_port, to, to_port)) {
				call->fail("They are not connected.");
				return false;
			}
			shader->disconnect_nodes(stage, from, from_port, to, to_port);
			return true;
		}
		if (!shader->can_connect_nodes(stage, from, from_port, to, to_port)) {
			call->fail(vformat("Port %d of node %d can't be connected to port %d of node %d. It may be connected already, have another type or make a loop.", from_port, from, to_port, to));
			return false;
		}
		// An input only takes one connection.
		List<ShaderGraph::Connection> connections;
		shader->get_node_connections(stage, &connections);
		for (const ShaderGraph::Connection &connection : connections) {
			if (connection.to_node == to && connection.to_port == to_port) {
				shader->disconnect_nodes(stage, connection.from_node, connection.from_port, to, to_port);
			}
		}
		if (shader->connect_nodes(stage, from, from_port, to, to_port) != OK) {
			call->fail("The nodes could not be connected.");
			return false;
		}
		return true;
	}

	bool apply(const Dictionary &p_edit) {
		const String kind = p_edit.get("edit", String());
		if (kind == "add_node") {
			return add_node(p_edit);
		}
		if (kind == "connect" || kind == "disconnect") {
			return connect_nodes(p_edit, kind == "connect");
		}
		if (kind == "add_varying") {
			const int mode = HEMCPOps::find_name(p_edit.get("mode", "vertex_to_frag_light"), { "vertex_to_frag_light", "frag_to_light" });
			const int type = HEMCPOps::find_name(p_edit.get("type", "float"), { "float", "int", "uint", "vector2", "vector3", "vector4", "boolean", "transform" });
			const String name = p_edit.get("name", String());
			if (mode < 0 || type < 0 || !name.is_valid_ascii_identifier() || shader->has_varying(name)) {
				call->fail("A varying needs a new \"name\", a \"mode\" (vertex_to_frag_light or frag_to_light) and a \"type\".");
				return false;
			}
			shader->add_varying(name, VisualShader::VaryingMode(mode), VisualShader::VaryingType(type));
			return true;
		}
		if (kind == "remove_varying") {
			if (!shader->has_varying(p_edit.get("name", String()))) {
				call->fail("There is no varying with that name.");
				return false;
			}
			shader->remove_varying(p_edit["name"]);
			return true;
		}
		static const Vector<String> kinds = { "add_node", "remove_node", "replace_node", "set_node", "move_node", "connect", "disconnect", "add_varying", "remove_varying" };
		VisualShader::Type stage;
		int id = 0;
		if (!kinds.has(kind)) {
			call->fail(vformat("\"edit\" must be one of: %s.", String(", ").join(kinds)));
			return false;
		}
		if (!find_stage(p_edit, stage) || !find_id(stage, p_edit.get("id", String()), id)) {
			return false;
		}
		if (kind == "set_node") {
			return set_values(shader->get_node(stage, id), p_edit);
		}
		if (kind == "move_node") {
			Variant position;
			if (!HEMCPOps::convert(tools, call, "position", Variant::VECTOR2, p_edit.get("position", Variant()), position)) {
				return false;
			}
			shader->set_node_position(stage, id, position);
			return true;
		}
		if (id == VisualShader::NODE_ID_OUTPUT) {
			call->fail("The output node can't be removed.");
			return false;
		}
		if (kind == "remove_node") {
			shader->remove_node(stage, id);
			return true;
		}
		const String class_name = get_node_class(p_edit.get("class", String()));
		if (class_name == "VisualShaderNodeOutput" || !ClassDB::is_parent_class(class_name, "VisualShaderNode") || !ClassDB::can_instantiate(class_name)) {
			call->fail("That node class doesn't exist.");
			return false;
		}
		const Ref<VisualShaderNode> replacement = Ref<VisualShaderNode>(Object::cast_to<VisualShaderNode>(ClassDB::instantiate(class_name)));
		if (!replacement->is_available(shader->get_mode(), stage)) {
			call->fail(vformat("%s can't be used in that stage.", class_name));
			return false;
		}
		shader->replace_node(stage, id, class_name);
		return set_values(shader->get_node(stage, id), p_edit);
	}

	// VisualShader::reset_state() clears nothing, so the nodes that are gone would stay.
	static void clear(const Ref<VisualShader> &p_shader) {
		for (int i = 0; i < VisualShader::TYPE_MAX; i++) {
			const VisualShader::Type stage = VisualShader::Type(i);
			for (const int id : p_shader->get_node_list(stage)) {
				if (id != VisualShader::NODE_ID_OUTPUT) {
					p_shader->remove_node(stage, id);
				}
			}
		}
		while (p_shader->get_varyings_count() > 0) {
			p_shader->remove_varying(p_shader->get_varying_by_index(0)->name);
		}
	}

	void save(const String &p_path, bool p_overwrite) {
		const Dictionary check = check_shader(shader->get_code(), String(), false);
		if (!bool(check["valid"])) {
			call->fail("The graph makes a shader with errors, nothing was saved: " + String(Variant(check["errors"])));
			return;
		}
		const Ref<VisualShader> cached = ResourceCache::get_ref(p_path);
		Ref<VisualShader> backup;
		if (cached.is_valid() && p_overwrite) {
			backup = cached->duplicate(true);
			clear(cached);
		}
		if (HEMCPOps::store_resource(tools, call, shader, p_path, p_overwrite)) {
			Dictionary result;
			result["saved"] = p_path;
			result["ids"] = added;
			call->finish(result);
		} else if (backup.is_valid()) {
			clear(cached);
			cached->copy_from(backup);
		}
	}
};
#endif // MODULE_VISUAL_SHADER_ENABLED

void HEMCPOps::register_materials(HEMCPTools *p_tools) {
	const HEMCPTools::Access READ = HEMCPTools::ACCESS_READ_ONLY;
	const HEMCPTools::Access EDIT = HEMCPTools::ACCESS_FULL;

	p_tools->_add_group("material", "Materials, in files or in nodes. Enum values can be given by their name.");
	p_tools->_add_operation("material", "create", EDIT, "type:string properties:object shader:string save_path:string! overwrite:boolean", "Creates a material file. type: standard, orm, canvas_item, shader with the path of a \"shader\", or particles.", HE_MCP_OP {
		int type = 0;
		if (!get_choice(c, "type", get_material_types(), type, 0)) {
			return;
		}
		const Ref<Material> material = make_material(t, c, type, c->arguments.get("properties", Dictionary()), get_string(c, "shader"));
		if (material.is_valid() && store_resource(t, c, material, get_string(c, "save_path"), c->arguments.get("overwrite", false))) {
			c->finish(describe_material(material));
		} });
	p_tools->_add_operation("material", "preset", EDIT, "preset:string! properties:object path:string slot:string save_path:string overwrite:boolean", "Creates a material with a look: metal, glass, emissive, unlit, matte or ceramic. It goes to a node, a file or both.", HE_MCP_OP {
		Dictionary values;
		if (!get_preset(c, values)) {
			return;
		}
		values.merge(c->arguments.get("properties", Dictionary()), true);
		const Ref<Material> material = make_material(t, c, 0, values, String());
		if (material.is_null()) {
			return;
		}
		if (c->arguments.has("path")) {
			Node *node = get_node(t, c, "path");
			String property;
			if (!node || !find_slot(c, node, property)) {
				return;
			}
			c->arguments["property"] = property;
		}
		deliver_resource(t, c, material); });
	p_tools->_add_operation("material", "assign", EDIT, "path:string! file:string type:string properties:object shader:string slot:string save_path:string overwrite:boolean", "Gives a material to a node: the one in \"file\", or a new one of a \"type\". slot: auto, override, overlay, surface_N, canvas or process. With neither file nor type it removes the material.", HE_MCP_OP {
		Node *node = get_node(t, c, "path");
		String property;
		if (!node || !find_slot(c, node, property)) {
			return;
		}
		Ref<Material> material;
		if (c->arguments.has("file")) {
			material = load_resource(t, c, get_string(c, "file"), "Material");
		} else if (c->arguments.has("type")) {
			int type = 0;
			if (get_choice(c, "type", get_material_types(), type)) {
				material = make_material(t, c, type, c->arguments.get("properties", Dictionary()), get_string(c, "shader"));
			}
		}
		if (c->failed) {
			return;
		}
		if (material.is_valid()) {
			const String save_path = get_string(c, "save_path");
			if (c->arguments.has("file") && !save_path.is_empty() && save_path != material->get_path()) {
				// Saving it elsewhere would change the path of the one in use.
				material = material->duplicate();
			}
			c->arguments["property"] = property;
			deliver_resource(t, c, material);
			return;
		}
		EditorUndoRedoManager *undo_redo = begin("Remove Material");
		add_changes(undo_redo, node, { { property, Ref<Material>() } });
		undo_redo->commit_action();
		c->finish("Material removed."); });
	p_tools->_add_operation("material", "get", READ, "file:string path:string slot:string", "Properties of the material of a file or a node, and the uniforms of its shader.", HE_MCP_OP {
		Ref<Material> material;
		if (c->arguments.has("file")) {
			material = load_resource(t, c, get_string(c, "file"), "Material");
		} else {
			Node *node = get_node(t, c, "path", StringName(), false);
			String property;
			if (!node || !find_slot(c, node, property)) {
				return;
			}
			material = node->get(property);
			if (material.is_null()) {
				c->fail("The node has no material there.");
			}
		}
		if (material.is_valid()) {
			c->finish(describe_material(material));
		} });
	p_tools->_add_operation("material", "set", EDIT, "file:string path:string slot:string properties:object uniforms:object", "Changes properties of the material of a file or a node, and uniforms of a shader material. Changes to files can't be undone.", HE_MCP_OP {
		Ref<Material> material;
		if (c->arguments.has("file")) {
			material = load_resource(t, c, get_string(c, "file"), "Material");
		} else {
			Node *node = get_node(t, c, "path");
			String property;
			if (!node || !find_slot(c, node, property)) {
				return;
			}
			material = node->get(property);
			if (material.is_null()) {
				c->fail("The node has no material there.");
			}
		}
		if (material.is_null()) {
			return;
		}
		Dictionary values = Dictionary(c->arguments.get("properties", Dictionary())).duplicate();
		for (const KeyValue<Variant, Variant> &kv : Dictionary(c->arguments.get("uniforms", Dictionary()))) {
			values["shader_parameter/" + String(kv.key)] = kv.value;
		}
		const bool in_scene = !c->arguments.has("file") && material->is_built_in();
		if (!in_scene && FileAccess::exists(material->get_path() + ".import")) {
			c->fail("The material belongs to an imported file. Save it as another file first.");
			return;
		}
		if (in_scene) {
			if (!change(t, c, material.ptr(), values, "Change Material")) {
				return;
			}
		} else {
			Changes changes;
			if (!convert_properties(t, c, material.ptr(), values, changes)) {
				return;
			}
			for (const Pair<String, Variant> &item : changes) {
				material->set_indexed(NodePath(item.first).get_as_property_path().get_subnames(), item.second);
			}
			if (!store_resource(t, c, material, material->get_path(), true)) {
				return;
			}
		}
		c->finish(describe_material(material)); });

	p_tools->_add_group("shader", "Shaders written as text. script_write and script_edit write them and report their errors.");
	p_tools->_add_operation("shader", "validate", READ, "code:string file:string", "Errors, uniforms and render modes of a shader file, or of the code given. With both, the includes are looked up as if the code were in the file.", HE_MCP_OP {
		const String path = get_string(c, "file");
		if (!path.is_empty() && !check_path(t, c, path)) {
			return;
		}
		if (!c->arguments.has("code") && !FileAccess::exists(path)) {
			c->fail("Give the \"code\" or the \"file\" of a shader.");
			return;
		}
		const String code = c->arguments.has("code") ? get_string(c, "code") : FileAccess::get_file_as_string(path);
		c->finish(check_shader(code, path, path.get_extension() == "gdshaderinc")); });
	p_tools->_add_operation("shader", "write", EDIT, "file:string! code:string! overwrite:boolean", "Writes a .gdshader or .gdshaderinc only if it has no errors.", HE_MCP_OP {
		const String path = get_string(c, "file");
		if (!check_path(t, c, path, true)) {
			return;
		}
		if (path.get_extension() != "gdshader" && path.get_extension() != "gdshaderinc") {
			c->fail("Shaders use the extension .gdshader, and what they include .gdshaderinc.");
			return;
		}
		if (FileAccess::exists(path) && !bool(c->arguments.get("overwrite", false))) {
			c->fail(vformat("\"%s\" already exists. Use \"overwrite\" to replace it.", path));
			return;
		}
		const Dictionary check = check_shader(get_string(c, "code"), path, path.get_extension() == "gdshaderinc");
		if (!bool(check["valid"])) {
			c->fail("Nothing was written, the shader has errors: " + String(Variant(check["errors"])));
			return;
		}
		DirAccess::make_dir_recursive_absolute(path.get_base_dir());
		if (t->_store_file(path, get_string(c, "code")) != OK) {
			c->fail(vformat("\"%s\" could not be written.", path));
			return;
		}
		EditorFileSystem::get_singleton()->update_file(path);
		if (const Ref<Shader> shader = ResourceCache::get_ref(path); shader.is_valid()) {
			shader->reload_from_file();
		} else if (const Ref<ShaderInclude> include = ResourceCache::get_ref(path); include.is_valid()) {
			include->reload_from_file();
		}
		c->finish(check); });

#ifdef MODULE_VISUAL_SHADER_ENABLED
	p_tools->_add_group("visual_shader", "Shaders made of nodes, saved in .tres files. Stages: vertex, fragment and light in spatial and canvas_item, start, process, collide, start_custom and process_custom in particles, sky and fog.");
	p_tools->_add_operation("visual_shader", "node_types", READ, "filter:string limit:integer", "Classes of nodes with their properties and ports.", HE_MCP_OP {
		LocalVector<StringName> classes;
		ClassDB::get_inheriters_from_class("VisualShaderNode", classes);
		const String filter = get_string(c, "filter");
		const int limit = c->arguments.get("limit", 40);
		Array found;
		int total = 0;
		for (const StringName &name : classes) {
			if (!ClassDB::can_instantiate(name) || ClassDB::is_virtual(name) || !String(name).containsn(filter) || name == SNAME("VisualShaderNodeOutput")) {
				continue;
			}
			total++;
			if (found.size() >= limit) {
				continue;
			}
			const Ref<VisualShaderNode> node = Ref<VisualShaderNode>(Object::cast_to<VisualShaderNode>(ClassDB::instantiate(name)));
			Dictionary item;
			item["class"] = String(name).trim_prefix("VisualShaderNode");
			Array inputs;
			for (int i = 0; i < node->get_input_port_count(); i++) {
				inputs.push_back(node->get_input_port_name(i));
			}
			Array outputs;
			for (int i = 0; i < node->get_output_port_count(); i++) {
				outputs.push_back(node->get_output_port_name(i));
			}
			Dictionary properties;
			List<PropertyInfo> list;
			node->get_property_list(&list);
			for (const PropertyInfo &info : list) {
				if ((info.usage & PROPERTY_USAGE_EDITOR) && !(info.usage & (PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_GROUP | PROPERTY_USAGE_SUBGROUP)) && !info.name.begins_with("resource_") && info.name != "script" && info.name != "output_port_for_preview") {
					properties[info.name] = info.hint == PROPERTY_HINT_ENUM && !info.hint_string.is_empty() ? info.hint_string : Variant::get_type_name(info.type);
				}
			}
			item["inputs"] = inputs;
			item["outputs"] = outputs;
			item["properties"] = properties;
			found.push_back(item);
		}
		Dictionary result;
		result["types"] = found;
		result["total"] = total;
		c->finish(result); });
	p_tools->_add_operation("visual_shader", "get", READ, "file:string!", "Nodes, connections, varyings and code of a visual shader.", HE_MCP_OP {
		const Ref<VisualShader> shader = load_resource(t, c, get_string(c, "file"), "VisualShader");
		if (shader.is_null()) {
			return;
		}
		Dictionary stages;
		for (int i = 0; i < get_shader_stages().size(); i++) {
			const VisualShader::Type stage = VisualShader::Type(i);
			if (!stage_matches(shader->get_mode(), i)) {
				continue;
			}
			Array nodes;
			for (const int id : shader->get_node_list(stage)) {
				const Ref<VisualShaderNode> node = shader->get_node(stage, id);
				Dictionary item;
				item["id"] = id == VisualShader::NODE_ID_OUTPUT ? Variant("output") : Variant(id);
				item["class"] = node->get_class().trim_prefix("VisualShaderNode");
				item["position"] = to_json(shader->get_node_position(stage, id));
				item["properties"] = describe(node.ptr());
				Dictionary inputs;
				for (int port = 0; port < node->get_input_port_count(); port++) {
					const Variant value = node->get_input_port_default_value(port);
					if (value.get_type() != Variant::NIL) {
						inputs[node->get_input_port_name(port).is_empty() ? itos(port) : node->get_input_port_name(port)] = to_json(value);
					}
				}
				item["inputs"] = inputs;
				nodes.push_back(item);
			}
			List<ShaderGraph::Connection> list;
			shader->get_node_connections(stage, &list);
			Array connections;
			for (const ShaderGraph::Connection &connection : list) {
				Dictionary item;
				item["from"] = connection.from_node;
				item["from_port"] = connection.from_port;
				item["to"] = connection.to_node == VisualShader::NODE_ID_OUTPUT ? Variant("output") : Variant(connection.to_node);
				item["to_port"] = connection.to_port;
				connections.push_back(item);
			}
			if (nodes.size() > 1 || !connections.is_empty()) {
				Dictionary description;
				description["nodes"] = nodes;
				description["connections"] = connections;
				stages[get_shader_stages()[i]] = description;
			}
		}
		Dictionary result;
		result["type"] = get_shader_modes()[CLAMP(int(shader->get_mode()), 0, 4)];
		result["stages"] = stages;
		result["code"] = shader->get_code();
		c->finish(result); });
	p_tools->_add_operation("visual_shader", "create", EDIT, "save_path:string! type:string edits:objects overwrite:boolean", "Creates a visual shader and applies edits to it, see edit. type: spatial, canvas_item, particles, sky or fog.", HE_MCP_OP {
		int mode = 0;
		if (!get_choice(c, "type", get_shader_modes(), mode, 0)) {
			return;
		}
		GraphEditor editor;
		editor.tools = t;
		editor.call = c;
		editor.shader.instantiate();
		editor.shader->set_mode(Shader::Mode(mode));
		for (const Variant &edit : Array(c->arguments.get("edits", Array()))) {
			if (!editor.apply(edit)) {
				return;
			}
		}
		editor.save(get_string(c, "save_path"), c->arguments.get("overwrite", false)); });
	p_tools->_add_operation("visual_shader", "edit", EDIT, "file:string! edits:objects!", "Applies edits in order and saves only if all of them are valid and the shader compiles. Each has \"edit\" and \"stage\": add_node {id, class, position, properties, inputs}, set_node {id, properties, inputs}, move_node {id, position}, replace_node {id, class}, remove_node {id}, connect and disconnect {from, from_port, to, to_port}, add_varying {name, mode, type}, remove_varying {name}. Ports are numbers or names, ids of new nodes can be any text and the last node is \"output\".", HE_MCP_OP {
		const String path = get_string(c, "file");
		const Ref<VisualShader> original = load_resource(t, c, path, "VisualShader");
		if (original.is_null()) {
			return;
		}
		GraphEditor editor;
		editor.tools = t;
		editor.call = c;
		editor.shader = original->duplicate(true);
		for (const Variant &edit : Array(c->arguments["edits"])) {
			if (!editor.apply(edit)) {
				return;
			}
		}
		editor.save(path, true); });
#endif // MODULE_VISUAL_SHADER_ENABLED
}
