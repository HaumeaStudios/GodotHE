/**************************************************************************/
/*  he_mcp_ops_world.cpp                                                  */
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
#include "editor/mcp/he_mcp_ops.h"
#include "scene/2d/navigation/navigation_region_2d.h"
#include "scene/2d/node_2d.h"
#include "scene/3d/navigation/navigation_region_3d.h"
#include "scene/3d/node_3d.h"
#include "scene/main/viewport.h"
#include "scene/resources/3d/primitive_meshes.h"
#include "scene/resources/3d/world_3d.h"
#include "scene/resources/canvas_item_material.h"
#include "scene/resources/curve_texture.h"
#include "scene/resources/gradient_texture.h"
#include "scene/resources/material.h"
#include "scene/resources/mesh.h"
#include "scene/resources/particle_process_material.h"
#include "scene/resources/texture.h"
#include "scene/resources/world_2d.h"
#include "servers/navigation_2d/navigation_server_2d.h"
#include "servers/navigation_3d/navigation_server_3d.h"

static const char *particle_classes[] = { "GPUParticles3D", "GPUParticles2D", "CPUParticles3D", "CPUParticles2D" };

static bool has_property(const Object *p_object, const String &p_property) {
	bool valid = false;
	p_object->get(p_property, &valid);
	return valid;
}

static bool is_particles(HEMCPOps::Call p_call, Node *p_node) {
	for (const char *name : particle_classes) {
		if (p_node->is_class(name)) {
			return true;
		}
	}
	p_call->fail(vformat("%s is not a particles node.", p_node->get_class()));
	return false;
}

// Properties of the emitter go to the node, and the rest to its process material.
static bool split_particle_properties(HEMCPOps::Call p_call, Node *p_node, Object *p_process, const Dictionary &p_properties, Dictionary &r_node, Dictionary &r_process) {
	const bool is_2d = p_node->is_class("Node2D");
	for (const KeyValue<Variant, Variant> &kv : p_properties) {
		String name = kv.key;
		if (!p_process) {
			// The CPU nodes have other names for the same.
			if (name == "scale_min" || name == "scale_max") {
				name = "scale_amount_" + name.trim_prefix("scale_");
			} else if (name == "scale_curve") {
				name = "scale_amount_curve";
			} else if (name == "emission_box_extents" && is_2d) {
				name = "emission_rect_extents";
			}
		}
		const String base = name.get_slicec(':', 0);
		if (has_property(p_node, base)) {
			r_node[name] = kv.value;
		} else if (p_process && has_property(p_process, base)) {
			r_process[name] = kv.value;
		} else {
			p_call->fail(vformat("There is no particle property \"%s\". See class_docs of %s and ParticleProcessMaterial.", kv.key, p_node->get_class()));
			return false;
		}
	}
	return true;
}

static Variant make_ramp(const Vector<Pair<float, Color>> &p_stops, bool p_texture) {
	Ref<Gradient> gradient;
	gradient.instantiate();
	Vector<float> offsets;
	Vector<Color> colors;
	for (const Pair<float, Color> &stop : p_stops) {
		offsets.push_back(stop.first);
		colors.push_back(stop.second);
	}
	gradient->set_offsets(offsets);
	gradient->set_colors(colors);
	if (!p_texture) {
		return gradient;
	}
	Ref<GradientTexture1D> texture;
	texture.instantiate();
	texture->set_gradient(gradient);
	return texture;
}

static Variant make_scale_curve(float p_from, float p_to, bool p_texture) {
	Ref<Curve> curve;
	curve.instantiate();
	curve->add_point(Vector2(0, p_from));
	curve->add_point(Vector2(1, p_to));
	if (!p_texture) {
		return curve;
	}
	Ref<CurveTexture> texture;
	texture.instantiate();
	texture->set_curve(curve);
	return texture;
}

static const Vector<String> &get_particle_presets() {
	static const Vector<String> presets = { "fire", "smoke", "spark_burst", "magic_swirl", "rain", "explosion", "lightning" };
	return presets;
}

// Lengths are in meters, and `p_unit` turns them into pixels in 2D, where Y goes down.
static Dictionary get_particle_preset(int p_preset, bool p_2d, bool p_gpu, bool &r_additive) {
	const double unit = p_2d ? 100.0 : 1.0;
	const auto up = [&](double p_x, double p_y) { return p_2d && !p_gpu ? Variant(Vector2(p_x * unit, -p_y * unit)) : Variant(Vector3(p_x * unit, p_2d ? -p_y * unit : p_y, 0)); };
	const auto direction = [&](double p_x, double p_y) { return p_2d && !p_gpu ? Variant(Vector2(p_x, -p_y)) : Variant(Vector3(p_x, p_2d ? -p_y : p_y, 0)); };
	Dictionary v;
	const auto speed = [&](double p_min, double p_max) {
		v["initial_velocity_min"] = p_min * unit;
		v["initial_velocity_max"] = p_max * unit;
	};
	const auto scale = [&](double p_min, double p_max) {
		v["scale_min"] = p_min;
		v["scale_max"] = p_max;
	};
	r_additive = p_preset != 1 && p_preset != 4;
	switch (p_preset) {
		case 0: { // Fire.
			v["amount"] = 64;
			v["lifetime"] = 1.0;
			v["emission_shape"] = "Sphere";
			v["emission_sphere_radius"] = 0.2 * unit;
			v["direction"] = direction(0, 1);
			v["spread"] = 12.0;
			v["gravity"] = up(0, 1.2);
			speed(0.8, 1.6);
			scale(0.6, 1.2);
			v["scale_curve"] = make_scale_curve(1, 0, p_gpu);
			v["color_ramp"] = make_ramp({ { 0, Color(1, 0.9, 0.45, 0) }, { 0.15, Color(1, 0.75, 0.25, 1) }, { 0.6, Color(1, 0.3, 0.05, 0.7) }, { 1, Color(0.3, 0.05, 0.02, 0) } }, p_gpu);
		} break;
		case 1: { // Smoke.
			v["amount"] = 32;
			v["lifetime"] = 3.0;
			v["emission_shape"] = "Sphere";
			v["emission_sphere_radius"] = 0.15 * unit;
			v["direction"] = direction(0, 1);
			v["spread"] = 18.0;
			v["gravity"] = up(0, 0.3);
			speed(0.4, 0.8);
			scale(1.0, 2.0);
			v["scale_curve"] = make_scale_curve(0.4, 1, p_gpu);
			v["angle_max"] = 360.0;
			v["color_ramp"] = make_ramp({ { 0, Color(0.45, 0.45, 0.45, 0) }, { 0.2, Color(0.45, 0.45, 0.45, 0.5) }, { 1, Color(0.6, 0.6, 0.6, 0) } }, p_gpu);
		} break;
		case 2: { // Sparks.
			v["amount"] = 48;
			v["lifetime"] = 0.7;
			v["one_shot"] = true;
			v["explosiveness"] = 1.0;
			v["spread"] = 180.0;
			v["gravity"] = up(0, -9.8);
			speed(2, 5);
			scale(0.1, 0.25);
			v["scale_curve"] = make_scale_curve(1, 0, p_gpu);
			v["color_ramp"] = make_ramp({ { 0, Color(1, 1, 0.8, 1) }, { 0.5, Color(1, 0.7, 0.2, 1) }, { 1, Color(1, 0.3, 0, 0) } }, p_gpu);
		} break;
		case 3: { // Swirl.
			v["amount"] = 96;
			v["lifetime"] = 2.0;
			v["emission_shape"] = "Sphere";
			v["emission_sphere_radius"] = 0.8 * unit;
			v["direction"] = direction(0, 1);
			v["spread"] = 40.0;
			v["gravity"] = up(0, 0.4);
			speed(0.1, 0.4);
			scale(0.1, 0.3);
			v["orbit_velocity_min"] = 0.3;
			v["orbit_velocity_max"] = 0.6;
			v["scale_curve"] = make_scale_curve(1, 0, p_gpu);
			v["color_ramp"] = make_ramp({ { 0, Color(0.4, 0.6, 1, 0) }, { 0.3, Color(0.55, 0.45, 1, 1) }, { 1, Color(1, 0.4, 0.9, 0) } }, p_gpu);
		} break;
		case 4: { // Rain.
			v["amount"] = 400;
			v["lifetime"] = 1.2;
			v["preprocess"] = 1.2;
			v["emission_shape"] = p_2d && !p_gpu ? "Rectangle" : "Box";
			v["emission_box_extents"] = p_2d && !p_gpu ? Variant(Vector2(600, 5)) : Variant(p_2d ? Vector3(600, 5, 1) : Vector3(6, 0.1, 6));
			v["direction"] = direction(0, -1);
			v["spread"] = 2.0;
			v["gravity"] = up(0, -9.8);
			speed(7, 9);
			scale(0.04, 0.08);
			v["color"] = Color(0.7, 0.8, 1, 0.6);
		} break;
		case 5: { // Explosion.
			v["amount"] = 96;
			v["lifetime"] = 1.0;
			v["one_shot"] = true;
			v["explosiveness"] = 1.0;
			v["emission_shape"] = "Sphere";
			v["emission_sphere_radius"] = 0.15 * unit;
			v["spread"] = 180.0;
			v["gravity"] = up(0, 0.5);
			speed(2, 6);
			v["damping_min"] = 4.0 * unit;
			v["damping_max"] = 7.0 * unit;
			scale(0.6, 1.5);
			v["scale_curve"] = make_scale_curve(1, 0.2, p_gpu);
			v["color_ramp"] = make_ramp({ { 0, Color(1, 1, 0.85, 1) }, { 0.25, Color(1, 0.6, 0.15, 1) }, { 0.6, Color(0.5, 0.15, 0.05, 0.7) }, { 1, Color(0.15, 0.15, 0.15, 0) } }, p_gpu);
		} break;
		default: { // Lightning.
			v["amount"] = 40;
			v["lifetime"] = 0.15;
			v["emission_shape"] = p_2d && !p_gpu ? "Rectangle" : "Box";
			v["emission_box_extents"] = p_2d && !p_gpu ? Variant(Vector2(6, 150)) : Variant(p_2d ? Vector3(6, 150, 1) : Vector3(0.06, 1.5, 0.06));
			v["spread"] = 180.0;
			v["gravity"] = up(0, 0);
			speed(0.2, 1);
			scale(0.1, 0.35);
			v["color_ramp"] = make_ramp({ { 0, Color(1, 1, 1, 1) }, { 0.5, Color(0.6, 0.8, 1, 1) }, { 1, Color(0.3, 0.5, 1, 0) } }, p_gpu);
		} break;
	}
	return v;
}

static Dictionary describe_particles(Node *p_node) {
	Dictionary result;
	result["path"] = String(HEMCPOps::get_root()->get_path_to(p_node));
	result["class"] = p_node->get_class();
	result["properties"] = HEMCPOps::describe(p_node);
	if (has_property(p_node, "process_material")) {
		const Ref<Material> process = p_node->get("process_material");
		if (process.is_valid()) {
			result["process"] = HEMCPOps::describe(process.ptr());
		}
	}
	return result;
}

static bool get_cell(HEMCPOps::Call p_call, const Variant &p_value, int p_size, Vector3i &r_cell) {
	Array numbers;
	if (p_value.get_type() == Variant::ARRAY) {
		numbers = p_value;
	} else if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary fields = p_value;
		for (const char *key : { "x", "y", "z" }) {
			if (fields.has(key)) {
				numbers.push_back(fields[key]);
			}
		}
	}
	bool valid = numbers.size() == p_size;
	for (int i = 0; valid && i < p_size; i++) {
		valid = numbers[i].is_num();
		r_cell[i] = valid ? int(numbers[i]) : 0;
	}
	if (!valid) {
		p_call->fail(p_size == 2 ? "Cells are written as [x, y]." : "Cells are written as [x, y, z].");
	}
	return valid;
}

// Bigger coordinates are cut when the cells are stored.
static bool is_cell_in_range(const Vector3i &p_cell) {
	return p_cell == p_cell.clampi(INT16_MIN, INT16_MAX);
}

// Cells given one by one or as an area.
static bool get_cells(HEMCPOps::Call p_call, int p_size, Vector<Vector3i> &r_cells) {
	for (const Variant &item : Array(p_call->arguments.get("cells", Array()))) {
		Vector3i cell;
		if (!get_cell(p_call, item, p_size, cell)) {
			return false;
		}
		if (!is_cell_in_range(cell)) {
			p_call->fail("Cells go from -32768 to 32767.");
			return false;
		}
		r_cells.push_back(cell);
	}
	if (p_call->arguments.has("from") || p_call->arguments.has("size")) {
		Vector3i from;
		Vector3i size(1, 1, 1);
		if (!get_cell(p_call, p_call->arguments.get("from", Variant()), p_size, from) || !get_cell(p_call, p_call->arguments.get("size", Variant()), p_size, size)) {
			return false;
		}
		const int limit = 1 << 16;
		if (size.x < 1 || size.y < 1 || size.z < 1 || size.x > limit || size.y > limit || size.z > limit || int64_t(size.x) * size.y * size.z > 1000000) {
			p_call->fail("The area is empty or too big.");
			return false;
		}
		if (!is_cell_in_range(from) || !is_cell_in_range(from + size - Vector3i(1, 1, 1))) {
			p_call->fail("Cells go from -32768 to 32767.");
			return false;
		}
		for (int z = 0; z < size.z; z++) {
			for (int y = 0; y < size.y; y++) {
				for (int x = 0; x < size.x; x++) {
					r_cells.push_back(from + Vector3i(x, y, z));
				}
			}
		}
	}
	if (r_cells.is_empty()) {
		p_call->fail("Give \"cells\", or an area with \"from\" and \"size\".");
		return false;
	}
	return true;
}

static Ref<Resource> get_atlas(HEMCPTools *p_tools, HEMCPOps::Call p_call) {
	const Ref<Resource> tile_set = HEMCPOps::load_resource(p_tools, p_call, HEMCPOps::get_string(p_call, "file"), "TileSet");
	if (tile_set.is_null()) {
		return Ref<Resource>();
	}
	const int source = p_call->arguments.get("source", 0);
	if (!bool(tile_set->call("has_source", source))) {
		Array ids;
		for (int i = 0; i < int(tile_set->call("get_source_count")); i++) {
			ids.push_back(tile_set->call("get_source_id", i));
		}
		p_call->fail(vformat("There is no source %d. There are: %s.", source, String(Variant(ids))));
		return Ref<Resource>();
	}
	const Ref<Resource> atlas = tile_set->call("get_source", source);
	if (!atlas->is_class("TileSetAtlasSource")) {
		p_call->fail("That source is not an atlas.");
		return Ref<Resource>();
	}
	return atlas;
}

void HEMCPOps::register_world(HEMCPTools *p_tools) {
	const HEMCPTools::Access READ = HEMCPTools::ACCESS_READ_ONLY;
	const HEMCPTools::Access EDIT = HEMCPTools::ACCESS_FULL;

	p_tools->_add_group("particles", "Particle systems of the open scene.");
	p_tools->_add_operation("particles", "create", EDIT, "type:string preset:string parent:string name:string properties:object", "Adds particles. type: gpu_3d, gpu_2d, cpu_3d or cpu_2d. preset: fire, smoke, spark_burst, magic_swirl, rain, explosion or lightning. The properties can be of the node or of ParticleProcessMaterial.", HE_MCP_OP {
		if (!c->arguments.has("parent")) {
			c->arguments["parent"] = ".";
		}
		int type = 0;
		Node *parent = get_node(t, c, "parent");
		if (!parent || !get_choice(c, "type", { "gpu_3d", "gpu_2d", "cpu_3d", "cpu_2d" }, type, parent->is_class("CanvasItem") ? 1 : 0)) {
			return;
		}
		const bool is_2d = type % 2 == 1;
		const bool is_gpu = type < 2;
		Dictionary values;
		bool additive = false;
		if (c->arguments.has("preset")) {
			int preset = 0;
			if (!get_choice(c, "preset", get_particle_presets(), preset)) {
				return;
			}
			values = get_particle_preset(preset, is_2d, is_gpu, additive);
		}
		values.merge(c->arguments.get("properties", Dictionary()), true);

		Node *node = Object::cast_to<Node>(ClassDB::instantiate(particle_classes[type]));
		Ref<ParticleProcessMaterial> process;
		if (is_gpu) {
			process.instantiate();
			if (is_2d) {
				process->set_particle_flag(ParticleProcessMaterial::PARTICLE_FLAG_DISABLE_Z, true);
				process->set_gravity(Vector3(0, 980, 0));
			}
			node->set("process_material", process);
		}
		if (is_2d) {
			// A soft dot, since without a texture they are single pixels.
			Ref<GradientTexture2D> dot;
			dot.instantiate();
			dot->set_gradient(make_ramp({ { 0, Color(1, 1, 1, 1) }, { 1, Color(1, 1, 1, 0) } }, false));
			dot->set_width(32);
			dot->set_height(32);
			dot->set_fill(GradientTexture2D::FILL_RADIAL);
			dot->set_fill_from(Vector2(0.5, 0.5));
			dot->set_fill_to(Vector2(1, 0.5));
			node->set("texture", dot);
			if (additive) {
				Ref<CanvasItemMaterial> material;
				material.instantiate();
				material->set_blend_mode(CanvasItemMaterial::BLEND_MODE_ADD);
				node->set("material", material);
			}
		} else {
			Ref<StandardMaterial3D> material;
			material.instantiate();
			material->set_shading_mode(BaseMaterial3D::SHADING_MODE_UNSHADED);
			material->set_transparency(BaseMaterial3D::TRANSPARENCY_ALPHA);
			material->set_billboard_mode(BaseMaterial3D::BILLBOARD_PARTICLES);
			material->set_flag(BaseMaterial3D::FLAG_ALBEDO_FROM_VERTEX_COLOR, true);
			if (additive) {
				material->set_blend_mode(BaseMaterial3D::BLEND_MODE_ADD);
			}
			Ref<GradientTexture2D> dot;
			dot.instantiate();
			dot->set_gradient(make_ramp({ { 0, Color(1, 1, 1, 1) }, { 1, Color(1, 1, 1, 0) } }, false));
			dot->set_fill(GradientTexture2D::FILL_RADIAL);
			dot->set_fill_from(Vector2(0.5, 0.5));
			dot->set_fill_to(Vector2(1, 0.5));
			material->set_texture(BaseMaterial3D::TEXTURE_ALBEDO, dot);
			Ref<QuadMesh> quad;
			quad.instantiate();
			quad->set_size(Vector2(0.4, 0.4));
			quad->set_material(material);
			node->set(is_gpu ? "draw_pass_1" : "mesh", quad);
		}
		Dictionary node_values;
		Dictionary process_values;
		if (!split_particle_properties(c, node, process.ptr(), values, node_values, process_values) || !set_properties(t, c, node, node_values) || (process.is_valid() && !set_properties(t, c, process.ptr(), process_values))) {
			memdelete(node);
			return;
		}
		const String name = get_string(c, "name").validate_node_name();
		node->set_name(name.is_empty() ? node->get_class() : name);
		EditorUndoRedoManager *undo_redo = begin("Add Particles");
		add_node(undo_redo, parent, node);
		undo_redo->commit_action();
		c->finish(describe_particles(node)); });
	p_tools->_add_operation("particles", "get", READ, "path:string!", "Properties of the node and of its process material.", HE_MCP_OP {
		Node *node = get_node(t, c, "path", StringName(), false);
		if (node && is_particles(c, node)) {
			c->finish(describe_particles(node));
		} });
	p_tools->_add_operation("particles", "set", EDIT, "path:string! properties:object!", "Changes properties of the node or of its process material, which is created if needed.", HE_MCP_OP {
		Node *node = get_node(t, c, "path");
		if (!node || !is_particles(c, node)) {
			return;
		}
		Ref<Resource> process;
		bool is_new = false;
		if (has_property(node, "process_material")) {
			process = node->get("process_material");
			if (process.is_null()) {
				process = Ref<Resource>(memnew(ParticleProcessMaterial));
				is_new = true;
			}
		}
		Dictionary node_values;
		Dictionary process_values;
		Changes node_changes;
		Changes process_changes;
		if (!split_particle_properties(c, node, process.ptr(), c->arguments["properties"], node_values, process_values) || !convert_properties(t, c, node, node_values, node_changes) || (process.is_valid() && !convert_properties(t, c, process.ptr(), process_values, process_changes))) {
			return;
		}
		if (is_new && !process_changes.is_empty()) {
			node_changes.push_back({ "process_material", process });
		}
		EditorUndoRedoManager *undo_redo = begin("Change Particles");
		if (!process_changes.is_empty()) {
			add_changes(undo_redo, process.ptr(), process_changes);
		}
		if (!node_changes.is_empty()) {
			add_changes(undo_redo, node, node_changes);
		}
		undo_redo->commit_action();
		c->finish(describe_particles(node)); });
	p_tools->_add_operation("particles", "draw", EDIT, "path:string! mesh:any texture:any material:any pass:integer", "What each particle looks like: a mesh in 3D, for a draw pass from 1 to 4, a texture in 2D, and a material. They are res:// paths or {class, properties}.", HE_MCP_OP {
		Node *node = get_node(t, c, "path");
		if (!node || !is_particles(c, node)) {
			return;
		}
		const int pass = c->arguments.get("pass", 1);
		const bool is_2d = node->is_class("Node2D");
		const bool has_passes = node->is_class("GPUParticles3D");
		if (pass < 1 || pass > 4 || (is_2d && c->arguments.has("mesh")) || (!is_2d && c->arguments.has("texture"))) {
			c->fail("3D particles have meshes, 2D ones have textures, and passes go from 1 to 4.");
			return;
		}
		Dictionary values;
		if (has_passes && int(node->get("draw_passes")) < pass) {
			values["draw_passes"] = pass;
		}
		const String mesh_property = has_passes ? "draw_pass_" + itos(pass) : "mesh";
		if (c->arguments.has("mesh")) {
			values[mesh_property] = c->arguments["mesh"];
		}
		if (c->arguments.has("texture")) {
			values["texture"] = c->arguments["texture"];
		}
		if (c->arguments.has("material")) {
			values[is_2d ? "material" : "material_override"] = c->arguments["material"];
		}
		if (values.has("draw_passes") && c->arguments.has("mesh")) {
			// The property of the pass doesn't exist until the number of passes changes.
			Variant mesh;
			String error;
			if (!t->_convert_value(PropertyInfo(Variant::OBJECT, "mesh", PROPERTY_HINT_RESOURCE_TYPE, "Mesh"), c->arguments["mesh"], mesh, error)) {
				c->fail(error);
				return;
			}
			Variant material;
			const bool has_material = c->arguments.has("material");
			if (has_material && !convert_property(t, node, "material_override", c->arguments["material"], material, error)) {
				c->fail(error);
				return;
			}
			EditorUndoRedoManager *undo_redo = begin("Change Draw Pass");
			undo_redo->add_do_property(node, "draw_passes", pass);
			undo_redo->add_do_property(node, mesh_property, mesh);
			if (has_material) {
				undo_redo->add_do_property(node, "material_override", material);
				undo_redo->add_undo_property(node, "material_override", node->get("material_override"));
			}
			undo_redo->add_undo_property(node, "draw_passes", node->get("draw_passes"));
			undo_redo->commit_action();
		} else if (!change(t, c, node, values, "Change Particle Look")) {
			return;
		}
		c->finish(describe_particles(node)); });
	p_tools->_add_operation("particles", "restart", EDIT, "path:string!", "Emits again from the start in the editor, which is needed to see one shot particles.", HE_MCP_OP {
		Node *node = get_node(t, c, "path", StringName(), false);
		if (node && is_particles(c, node)) {
			node->call("restart");
			node->set("emitting", true);
			c->finish("Restarted.");
		} });

	if (ClassDB::class_exists("CSGShape3D")) {
		p_tools->_add_group("csg", "Solids that are joined and cut, for prototyping levels.");
		p_tools->_add_operation("csg", "create", EDIT, "shape:string! operation:string parent:string name:string properties:object", "Adds a shape: box, sphere, cylinder, torus, polygon, mesh or combiner, which joins the shapes under it. operation: union, intersection or subtraction.", HE_MCP_OP {
			if (!c->arguments.has("parent")) {
				c->arguments["parent"] = ".";
			}
			int shape = 0;
			int operation = 0;
			Node *parent = get_node(t, c, "parent");
			if (!parent || !get_choice(c, "shape", { "box", "sphere", "cylinder", "torus", "polygon", "mesh", "combiner" }, shape) || !get_choice(c, "operation", { "union", "intersection", "subtraction" }, operation, 0)) {
				return;
			}
			static const char *classes[] = { "CSGBox3D", "CSGSphere3D", "CSGCylinder3D", "CSGTorus3D", "CSGPolygon3D", "CSGMesh3D", "CSGCombiner3D" };
			Node *node = Object::cast_to<Node>(ClassDB::instantiate(classes[shape]));
			node->set("operation", operation);
			if (!set_properties(t, c, node, c->arguments.get("properties", Dictionary()))) {
				memdelete(node);
				return;
			}
			create_node(t, c, parent, node); });
		p_tools->_add_operation("csg", "operation", EDIT, "path:string! operation:string!", "How a shape combines with the ones before it: union, intersection or subtraction.", HE_MCP_OP {
			Node *node = get_node(t, c, "path", "CSGShape3D");
			int operation = 0;
			if (!node || !get_choice(c, "operation", { "union", "intersection", "subtraction" }, operation)) {
				return;
			}
			Dictionary values;
			values["operation"] = operation;
			if (change(t, c, node, values, "Set Operation")) {
				c->finish("Operation changed.");
			} });
		p_tools->_add_operation("csg", "bake", EDIT, "path:string! save_path:string! apply_override:boolean overwrite:boolean", "Saves the result of a root shape as a mesh, optionally with its material override in every surface.", HE_MCP_OP {
			Node *node = get_node(t, c, "path", "CSGShape3D", false);
			if (!node) {
				return;
			}
			if (!bool(node->call("is_root_shape"))) {
				c->fail("Only the shape that has the others under it can be saved.");
				return;
			}
			node->call("_update_shape");
			const Ref<ArrayMesh> mesh = node->call("bake_static_mesh");
			if (mesh.is_null() || mesh->get_surface_count() == 0) {
				c->fail("The shape is empty.");
				return;
			}
			const Ref<Material> material = node->get("material_override");
			if (material.is_valid() && bool(c->arguments.get("apply_override", false))) {
				for (int i = 0; i < mesh->get_surface_count(); i++) {
					mesh->surface_set_material(i, material);
				}
			}
			if (store_resource(t, c, mesh, get_string(c, "save_path"), c->arguments.get("overwrite", false))) {
				c->finish(vformat("Mesh saved with %d surfaces.", mesh->get_surface_count()));
			} });
	}

	if (ClassDB::class_exists("GridMap")) {
		p_tools->_add_group("gridmap", "Cells of a GridMap. Cells are written as [x, y, z].");
		p_tools->_add_operation("gridmap", "items", READ, "path:string!", "Items of its mesh library.", HE_MCP_OP {
			Node *node = get_node(t, c, "path", "GridMap", false);
			if (!node) {
				return;
			}
			const Ref<Resource> library = node->get("mesh_library");
			if (library.is_null()) {
				c->fail("The GridMap has no mesh library.");
				return;
			}
			Array items;
			for (const Variant &id : Array(library->call("get_item_list"))) {
				Dictionary item;
				item["item"] = id;
				item["name"] = library->call("get_item_name", id);
				item["mesh"] = to_json(library->call("get_item_mesh", id));
				items.push_back(item);
			}
			c->finish(items); });
		p_tools->_add_operation("gridmap", "get", READ, "path:string! limit:integer", "Cells in use with their item and orientation.", HE_MCP_OP {
			Node *node = get_node(t, c, "path", "GridMap", false);
			if (!node) {
				return;
			}
			const Array used = node->call("get_used_cells");
			const int limit = c->arguments.get("limit", 1000);
			Array cells;
			for (int i = 0; i < MIN(used.size(), limit); i++) {
				const Vector3i cell = used[i];
				Dictionary item;
				item["cell"] = Array{ cell.x, cell.y, cell.z };
				item["item"] = node->call("get_cell_item", cell);
				item["orientation"] = node->call("get_cell_item_orientation", cell);
				cells.push_back(item);
			}
			Dictionary result;
			result["cells"] = cells;
			result["total"] = used.size();
			c->finish(result); });
		p_tools->_add_operation("gridmap", "set", EDIT, "path:string! item:integer! cells:values from:values size:values orientation:integer", "Puts an item in some cells, or in the area with a \"from\" cell and a \"size\". Item -1 empties them. orientation: 0 to 23.", HE_MCP_OP {
			Node *node = get_node(t, c, "path", "GridMap");
			Vector<Vector3i> cells;
			if (!node || !get_cells(c, 3, cells)) {
				return;
			}
			const int item = c->arguments["item"];
			const int orientation = c->arguments.get("orientation", 0);
			const Ref<Resource> library = node->get("mesh_library");
			if (item != -1 && (library.is_null() || !Array(library->call("get_item_list")).has(item))) {
				c->fail(vformat("Its mesh library has no item %d. See gridmap.items.", item));
				return;
			}
			if (orientation < 0 || orientation > 23) {
				c->fail("\"orientation\" goes from 0 to 23.");
				return;
			}
			EditorUndoRedoManager *undo_redo = begin("Set Cells");
			for (const Vector3i &cell : cells) {
				undo_redo->add_do_method(node, "set_cell_item", cell, item, orientation);
				undo_redo->add_undo_method(node, "set_cell_item", cell, node->call("get_cell_item", cell), MAX(0, int(node->call("get_cell_item_orientation", cell))));
			}
			undo_redo->commit_action();
			c->finish(vformat("%d cells changed.", int(cells.size()))); });
		p_tools->_add_operation("gridmap", "clear", EDIT, "path:string!", "Empties all the cells.", HE_MCP_OP {
			Node *node = get_node(t, c, "path", "GridMap");
			if (!node) {
				return;
			}
			const Array used = node->call("get_used_cells");
			EditorUndoRedoManager *undo_redo = begin("Clear Cells");
			undo_redo->add_do_method(node, "clear");
			for (const Variant &cell : used) {
				undo_redo->add_undo_method(node, "set_cell_item", cell, node->call("get_cell_item", cell), node->call("get_cell_item_orientation", cell));
			}
			undo_redo->commit_action();
			c->finish(vformat("%d cells emptied.", used.size())); });
	}

	if (ClassDB::class_exists("TileMapLayer")) {
		p_tools->_add_group("tilemap", "Cells of a TileMapLayer. Cells are written as [x, y].");
		p_tools->_add_operation("tilemap", "get", READ, "path:string! limit:integer", "Cells in use with their source, atlas coordinates and alternative.", HE_MCP_OP {
			Node *node = get_node(t, c, "path", "TileMapLayer", false);
			if (!node) {
				return;
			}
			const Array used = node->call("get_used_cells");
			const int limit = c->arguments.get("limit", 1000);
			Array cells;
			for (int i = 0; i < MIN(used.size(), limit); i++) {
				const Vector2i cell = used[i];
				const Vector2i atlas = node->call("get_cell_atlas_coords", cell);
				Dictionary item;
				item["cell"] = Array{ cell.x, cell.y };
				item["source"] = node->call("get_cell_source_id", cell);
				item["atlas"] = Array{ atlas.x, atlas.y };
				item["alternative"] = node->call("get_cell_alternative_tile", cell);
				cells.push_back(item);
			}
			Dictionary result;
			result["cells"] = cells;
			result["total"] = used.size();
			result["area"] = to_json(node->call("get_used_rect"));
			c->finish(result); });
		p_tools->_add_operation("tilemap", "set", EDIT, "path:string! source:integer atlas:values alternative:integer erase:boolean cells:values from:values size:values", "Puts a tile in some cells, or in the area with a \"from\" cell and a \"size\". The tile is a source of the TileSet and its [column, row] in the atlas.", HE_MCP_OP {
			Node *node = get_node(t, c, "path", "TileMapLayer");
			Vector<Vector3i> cells;
			if (!node || !get_cells(c, 2, cells)) {
				return;
			}
			const bool erase = c->arguments.get("erase", false);
			const int source = erase ? -1 : int(c->arguments.get("source", 0));
			const int alternative = c->arguments.get("alternative", 0);
			Vector3i atlas(-1, -1, 0);
			if (!erase) {
				atlas = Vector3i();
				if (c->arguments.has("atlas") && !get_cell(c, c->arguments["atlas"], 2, atlas)) {
					return;
				}
				const Ref<Resource> tile_set = node->get("tile_set");
				if (tile_set.is_null() || !bool(tile_set->call("has_source", source))) {
					c->fail(vformat("Its TileSet has no source %d.", source));
					return;
				}
				const Ref<Resource> tile_source = tile_set->call("get_source", source);
				if (tile_source->is_class("TileSetAtlasSource") && !bool(tile_source->call("has_tile", Vector2i(atlas.x, atlas.y)))) {
					c->fail(vformat("The source has no tile at [%d, %d]. See tileset.tiles.", atlas.x, atlas.y));
					return;
				}
			}
			EditorUndoRedoManager *undo_redo = begin("Set Tiles");
			for (const Vector3i &cell : cells) {
				const Vector2i coords(cell.x, cell.y);
				undo_redo->add_do_method(node, "set_cell", coords, source, Vector2i(atlas.x, atlas.y), alternative);
				undo_redo->add_undo_method(node, "set_cell", coords, node->call("get_cell_source_id", coords), node->call("get_cell_atlas_coords", coords), node->call("get_cell_alternative_tile", coords));
			}
			undo_redo->commit_action();
			c->finish(vformat("%d cells changed.", int(cells.size()))); });
		p_tools->_add_operation("tilemap", "terrain", EDIT, "path:string! terrain_set:integer terrain:integer! cells:values from:values size:values", "Paints a terrain, that chooses the tiles that match the ones around.", HE_MCP_OP {
			Node *node = get_node(t, c, "path", "TileMapLayer");
			Vector<Vector3i> cells;
			if (!node || !get_cells(c, 2, cells)) {
				return;
			}
			const Ref<Resource> tile_set = node->get("tile_set");
			const int terrain_set = c->arguments.get("terrain_set", 0);
			const int terrain = c->arguments["terrain"];
			if (tile_set.is_null() || terrain_set < 0 || terrain_set >= int(tile_set->call("get_terrain_sets_count")) || terrain < 0 || terrain >= int(tile_set->call("get_terrains_count", terrain_set))) {
				c->fail("Its TileSet has no such terrain.");
				return;
			}
			TypedArray<Vector2i> list;
			for (const Vector3i &cell : cells) {
				list.push_back(Vector2i(cell.x, cell.y));
			}
			EditorUndoRedoManager *undo_redo = begin("Paint Terrain");
			undo_redo->add_do_method(node, "set_cells_terrain_connect", list, terrain_set, terrain, true);
			undo_redo->add_undo_method(node, "set_tile_map_data_from_array", node->call("get_tile_map_data_as_array"));
			undo_redo->commit_action();
			c->finish(vformat("%d cells painted.", int(cells.size()))); });
		p_tools->_add_operation("tilemap", "clear", EDIT, "path:string!", "Empties all the cells.", HE_MCP_OP {
			Node *node = get_node(t, c, "path", "TileMapLayer");
			if (!node) {
				return;
			}
			EditorUndoRedoManager *undo_redo = begin("Clear Tiles");
			undo_redo->add_do_method(node, "clear");
			undo_redo->add_undo_method(node, "set_tile_map_data_from_array", node->call("get_tile_map_data_as_array"));
			undo_redo->commit_action();
			c->finish("Emptied."); });

		p_tools->_add_group("tileset", "TileSet files.");
		p_tools->_add_operation("tileset", "create", EDIT, "texture:string! tile_size:any! tiles:values source:integer margins:any separation:any save_path:string! overwrite:boolean", "Creates a TileSet from an image. tiles: [column, row] of each one, or {coords, size}, all of the image by default. source: its id, 0 by default.", HE_MCP_OP {
			const Ref<Texture2D> texture = load_resource(t, c, get_string(c, "texture"), "Texture2D");
			Variant tile_size;
			Variant margins = Vector2i();
			Variant separation = Vector2i();
			if (texture.is_null() || !convert(t, c, "tile_size", Variant::VECTOR2I, c->arguments["tile_size"], tile_size) ||
					(c->arguments.has("margins") && !convert(t, c, "margins", Variant::VECTOR2I, c->arguments["margins"], margins)) ||
					(c->arguments.has("separation") && !convert(t, c, "separation", Variant::VECTOR2I, c->arguments["separation"], separation))) {
				return;
			}
			const Vector2i cell = tile_size;
			const Vector2i margin = margins;
			const Vector2i gap = separation;
			if (cell.x < 1 || cell.y < 1 || margin.x < 0 || margin.y < 0 || gap.x < 0 || gap.y < 0) {
				c->fail("The sizes can't be negative, and the tiles need at least one pixel.");
				return;
			}
			const Vector2i grid = (Vector2i(texture->get_size()) - margin + gap) / (cell + gap);
			if (grid.x < 1 || grid.y < 1) {
				c->fail("The image is smaller than a tile.");
				return;
			}
			const Ref<Resource> tile_set = create_resource(t, c, "TileSet", Dictionary());
			const Ref<Resource> atlas = create_resource(t, c, "TileSetAtlasSource", Dictionary());
			tile_set->set("tile_size", cell);
			atlas->set("texture", texture);
			atlas->set("margins", margin);
			atlas->set("separation", gap);
			atlas->set("texture_region_size", cell);
			if (int(tile_set->call("add_source", atlas, c->arguments.get("source", 0))) < 0) {
				c->fail("\"source\" is not valid.");
				return;
			}
			Array tiles = c->arguments.get("tiles", Array());
			if (tiles.is_empty()) {
				if (int64_t(grid.x) * grid.y > 65536) {
					c->fail(vformat("The image has %d columns and %d rows, which are too many. Give the \"tiles\" to use or a bigger \"tile_size\".", grid.x, grid.y));
					return;
				}
				tiles = Array();
				for (int y = 0; y < grid.y; y++) {
					for (int x = 0; x < grid.x; x++) {
						tiles.push_back(Array{ x, y });
					}
				}
			}
			for (const Variant &tile : tiles) {
				const bool detailed = tile.get_type() == Variant::DICTIONARY && Dictionary(tile).has("coords");
				Vector3i coords;
				Vector3i size(1, 1, 0);
				if (!get_cell(c, detailed ? Dictionary(tile)["coords"] : tile, 2, coords) || (detailed && Dictionary(tile).has("size") && !get_cell(c, Dictionary(tile)["size"], 2, size))) {
					return;
				}
				const Vector2i start(coords.x, coords.y);
				const Vector2i cells(size.x, size.y);
				if (start.x < 0 || start.y < 0 || cells.x < 1 || cells.y < 1 || start.x + cells.x > grid.x || start.y + cells.y > grid.y || !bool(atlas->call("has_room_for_tile", start, cells, 1, Vector2i(), 1))) {
					c->fail(vformat("There is no room for a tile at [%d, %d]. The image has %d columns and %d rows.", start.x, start.y, grid.x, grid.y));
					return;
				}
				atlas->call("create_tile", start, cells);
			}
			if (store_resource(t, c, tile_set, get_string(c, "save_path"), c->arguments.get("overwrite", false))) {
				c->finish(vformat("TileSet saved with %d tiles.", tiles.size()));
			} });
		p_tools->_add_operation("tileset", "tiles", READ, "file:string! source:integer", "Tiles of an atlas by [column, row], and the size of its grid.", HE_MCP_OP {
			const Ref<Resource> atlas = get_atlas(t, c);
			if (atlas.is_null()) {
				return;
			}
			Array tiles;
			for (int i = 0; i < int(atlas->call("get_tiles_count")); i++) {
				const Vector2i id = atlas->call("get_tile_id", i);
				tiles.push_back(Array{ id.x, id.y });
			}
			Dictionary result;
			result["tiles"] = tiles;
			result["grid"] = to_json(atlas->call("get_atlas_grid_size"));
			result["tile_size"] = to_json(atlas->get("texture_region_size"));
			result["texture"] = to_json(atlas->get("texture"));
			c->finish(result); });
		p_tools->_add_operation("tileset", "image", READ, "file:string! source:integer max_size:integer", "Image of an atlas.", HE_MCP_OP {
			const Ref<Resource> atlas = get_atlas(t, c);
			const Ref<Texture2D> texture = atlas.is_valid() ? atlas->get("texture") : Variant();
			if (texture.is_null()) {
				if (!c->failed) {
					c->fail("The atlas has no image.");
				}
				return;
			}
			const Ref<Image> image = texture->get_image();
			if (image.is_valid() && image->is_compressed()) {
				image->decompress();
			}
			c->finish_image(image, c->arguments.get("max_size", 1024)); });
	}

	p_tools->_add_group("navigation", "Navigation meshes and paths.");
	p_tools->_add_operation("navigation", "bake", EDIT, "path:string! timeout:integer", "Calculates the navigation of a NavigationRegion3D or NavigationRegion2D from the scene, creating its mesh if needed.", HE_MCP_OP {
		Node *node = get_node(t, c, "path");
		if (!node) {
			return;
		}
		const bool is_3d = node->is_class("NavigationRegion3D");
		if (!is_3d && !node->is_class("NavigationRegion2D")) {
			c->fail("The node is not a navigation region.");
			return;
		}
		if (bool(node->call("is_baking"))) {
			c->fail("It is already being calculated.");
			return;
		}
		// Baked in a copy, so that it can be undone.
		const String property = is_3d ? "navigation_mesh" : "navigation_polygon";
		const Ref<Resource> current = node->get(property);
		const Ref<Resource> baked = current.is_valid() ? current->duplicate() : create_resource(t, c, is_3d ? "NavigationMesh" : "NavigationPolygon", Dictionary());
		if (!is_3d && int(baked->call("get_outline_count")) == 0) {
			c->fail("The NavigationPolygon needs an outline with the area to cover. Set its \"outlines\" first.");
			return;
		}
		EditorUndoRedoManager *undo_redo = begin("Bake Navigation");
		add_changes(undo_redo, node, { { property, baked } });
		undo_redo->commit_action();
		node->call(is_3d ? "bake_navigation_mesh" : "bake_navigation_polygon", true);
		c->token = node->get_instance_id();
		c->wait(uint64_t(MAX(1, int(c->arguments.get("timeout", 120)))) * 1000); }, HE_MCP_OP {
		Node *node = ObjectDB::get_instance<Node>(ObjectID(uint64_t(c->token)));
		if (!node) {
			c->fail("The region was removed.");
			return;
		}
		if (bool(node->call("is_baking"))) {
			return;
		}
		const bool is_3d = node->is_class("NavigationRegion3D");
		const Ref<Resource> mesh = node->get(is_3d ? "navigation_mesh" : "navigation_polygon");
		if (mesh.is_null()) {
			c->fail("The navigation was removed before it was calculated.");
			return;
		}
		Dictionary result;
		result["polygons"] = mesh->call("get_polygon_count");
		result["vertices"] = PackedVector3Array(is_3d ? mesh->call("get_vertices") : Variant()).size();
		if (!is_3d) {
			result["vertices"] = PackedVector2Array(mesh->call("get_vertices")).size();
		}
		if (int(mesh->call("get_polygon_count")) == 0) {
			result["note"] = "It is empty. The region uses what is under it, by its meshes or its static colliders.";
		}
		c->finish(result); });
	p_tools->_add_operation("navigation", "path", READ, "from:any! to:any! region:string layers:integer optimize:boolean", "Path between two points of the world, in 2D or 3D, with the map of a region or the one of the scene.", HE_MCP_OP {
		if (!get_root()) {
			c->fail("There is no open scene.");
			return;
		}
		Node *region = nullptr;
		if (c->arguments.has("region")) {
			region = get_node(t, c, "region", StringName(), false);
			if (!region) {
				return;
			}
			if (!region->is_class("NavigationRegion3D") && !region->is_class("NavigationRegion2D")) {
				c->fail("The node is not a navigation region.");
				return;
			}
		}
		const Variant from_value = c->arguments["from"];
		const int numbers = from_value.get_type() == Variant::ARRAY ? Array(from_value).size() : (from_value.get_type() == Variant::DICTIONARY ? Dictionary(from_value).size() : 0);
		const bool is_3d = region ? region->is_class("NavigationRegion3D") : (numbers == 3 || (from_value.is_string() && String(from_value).strip_edges().begins_with("Vector3")));
		const Variant::Type type = is_3d ? Variant::VECTOR3 : Variant::VECTOR2;
		Variant from;
		Variant to;
		if (!convert(t, c, "from", type, from_value, from) || !convert(t, c, "to", type, c->arguments["to"], to)) {
			return;
		}
		const bool optimize = c->arguments.get("optimize", true);
		const int layers = c->arguments.get("layers", 1);
		Array points;
		if (is_3d) {
			const NavigationRegion3D *region_3d = Object::cast_to<NavigationRegion3D>(region);
			const RID map = region_3d ? region_3d->get_navigation_map() : get_root()->get_viewport()->find_world_3d()->get_navigation_map();
			NavigationServer3D::get_singleton()->map_force_update(map);
			for (const Vector3 &point : NavigationServer3D::get_singleton()->map_get_path(map, from, to, optimize, layers)) {
				points.push_back(Array{ point.x, point.y, point.z });
			}
		} else {
			const NavigationRegion2D *region_2d = Object::cast_to<NavigationRegion2D>(region);
			const RID map = region_2d ? region_2d->get_navigation_map() : get_root()->get_viewport()->find_world_2d()->get_navigation_map();
			NavigationServer2D::get_singleton()->map_force_update(map);
			for (const Vector2 &point : NavigationServer2D::get_singleton()->map_get_path(map, from, to, optimize, layers)) {
				points.push_back(Array{ point.x, point.y });
			}
		}
		Dictionary result;
		result["points"] = points;
		if (points.is_empty()) {
			result["note"] = "There is no path. The navigation may not be baked, or its map may be empty.";
		}
		c->finish(result); });
}
