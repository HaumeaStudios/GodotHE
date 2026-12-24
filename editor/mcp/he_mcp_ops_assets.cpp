/**************************************************************************/
/*  he_mcp_ops_assets.cpp                                                 */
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
#include "core/object/script_language.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/mcp/he_mcp_ops.h"
#include "scene/2d/node_2d.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/3d/multimesh_instance_3d.h"
#include "scene/gui/control.h"
#include "scene/resources/3d/concave_polygon_shape_3d.h"
#include "scene/resources/3d/convex_polygon_shape_3d.h"
#include "scene/resources/3d/sky_material.h"
#include "scene/resources/atlas_texture.h"
#include "scene/resources/curve.h"
#include "scene/resources/environment.h"
#include "scene/resources/gradient_texture.h"
#include "scene/resources/multimesh.h"
#include "scene/resources/sky.h"
#include "scene/resources/sprite_frames.h"
#include "scene/resources/style_box_flat.h"
#include "scene/resources/style_box_texture.h"
#include "scene/resources/theme.h"

static Variant describe_deep(const Variant &p_value, int p_depth) {
	Object *object = p_value.get_type() == Variant::OBJECT ? p_value.get_validated_object() : nullptr;
	const Resource *resource = Object::cast_to<Resource>(object);
	if (!resource || p_depth <= 0) {
		return HEMCPTools::to_json(p_value, HEMCPOps::get_root());
	}
	List<PropertyInfo> list;
	object->get_property_list(&list);
	Dictionary properties;
	for (const PropertyInfo &info : list) {
		if (!(info.usage & PROPERTY_USAGE_EDITOR) || (info.usage & (PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_GROUP | PROPERTY_USAGE_SUBGROUP))) {
			continue;
		}
		const Variant value = object->get(info.name);
		if (ClassDB::class_get_default_property_value(object->get_class_name(), info.name) == value) {
			continue;
		}
		if (value.get_type() == Variant::ARRAY) {
			Array items;
			for (const Variant &item : Array(value)) {
				items.push_back(describe_deep(item, p_depth - 1));
			}
			properties[info.name] = items;
		} else {
			properties[info.name] = describe_deep(value, p_depth - 1);
		}
	}
	Dictionary result = HEMCPTools::to_json(p_value);
	result["properties"] = properties;
	return result;
}

static bool set_curve_points(HEMCPTools *p_tools, HEMCPOps::Call p_call, const Ref<Resource> &p_curve, const Array &p_points) {
	const Ref<Curve> curve = p_curve;
	const Ref<Curve2D> curve_2d = p_curve;
	const Ref<Curve3D> curve_3d = p_curve;
	const Variant::Type type = curve_3d.is_valid() ? Variant::VECTOR3 : Variant::VECTOR2;
	for (const Variant &item : p_points) {
		// Points are a position, or an object with more details.
		Dictionary point;
		if (item.get_type() == Variant::DICTIONARY && Dictionary(item).has("position")) {
			point = item;
		} else {
			point["position"] = item;
		}
		Variant values[3];
		static const char *names[3] = { "position", "in", "out" };
		for (int i = 0; i < 3; i++) {
			values[i] = type == Variant::VECTOR3 ? Variant(Vector3()) : Variant(Vector2());
			if (point.has(names[i]) && !HEMCPOps::convert(p_tools, p_call, names[i], type, point[names[i]], values[i])) {
				return false;
			}
		}
		if (curve.is_valid()) {
			const Vector2 position = values[0];
			if (position.x < curve->get_min_domain() || position.x > curve->get_max_domain()) {
				curve->set_min_domain(MIN(curve->get_min_domain(), position.x));
				curve->set_max_domain(MAX(curve->get_max_domain(), position.x));
			}
			if (position.y < curve->get_min_value() || position.y > curve->get_max_value()) {
				curve->set_min_value(MIN(curve->get_min_value(), position.y));
				curve->set_max_value(MAX(curve->get_max_value(), position.y));
			}
			const bool linear = point.get("linear", false);
			const Curve::TangentMode mode = linear ? Curve::TANGENT_LINEAR : Curve::TANGENT_FREE;
			curve->add_point(position, point.get("left_tangent", 0.0), point.get("right_tangent", 0.0), mode, mode);
		} else if (curve_2d.is_valid()) {
			curve_2d->add_point(values[0], values[1], values[2]);
		} else {
			curve_3d->add_point(values[0], values[1], values[2]);
			curve_3d->set_point_tilt(curve_3d->get_point_count() - 1, point.get("tilt", 0.0));
		}
	}
	return true;
}

static bool get_bounds(Node *p_node, AABB &r_bounds) {
	if (VisualInstance3D *visual = Object::cast_to<VisualInstance3D>(p_node)) {
		r_bounds = visual->get_aabb();
		return r_bounds.has_surface();
	}
	if (CanvasItem *item = Object::cast_to<CanvasItem>(p_node)) {
		if (item->_edit_use_rect()) {
			const Rect2 rect = item->_edit_get_rect();
			r_bounds = AABB(Vector3(rect.position.x, rect.position.y, 0), Vector3(rect.size.x, rect.size.y, 0));
			return rect.has_area();
		}
	}
	return false;
}

static const Vector<String> &get_shapes_3d() {
	static const Vector<String> shapes = { "box", "sphere", "capsule", "cylinder", "convex", "trimesh", "auto" };
	return shapes;
}

// The scale of the visual goes into the shape, since physics doesn't support scaled shapes.
static Ref<Resource> make_shape_3d(HEMCPOps::Call p_call, int p_shape, Node *p_source, const AABB &p_bounds, const Vector3 &p_scale) {
	const Vector3 size = (p_bounds.size * p_scale).abs().maxf(0.001);
	const MeshInstance3D *instance = Object::cast_to<MeshInstance3D>(p_source);
	const Ref<Mesh> mesh = instance ? instance->get_mesh() : Ref<Mesh>();
	if (get_shapes_3d()[p_shape] == "auto") {
		const String type = mesh.is_valid() ? mesh->get_class() : String();
		p_shape = type == "SphereMesh" ? 1 : (type == "CapsuleMesh" ? 2 : (type == "CylinderMesh" ? 3 : 0));
	}
	if (p_shape >= 4) {
		if (mesh.is_null()) {
			p_call->fail("Shapes made from triangles need a MeshInstance3D with a mesh.");
			return Ref<Resource>();
		}
		if (p_shape == 4) {
			Ref<ConvexPolygonShape3D> shape = mesh->create_convex_shape();
			if (shape.is_valid()) {
				Vector<Vector3> points = shape->get_points();
				for (Vector3 &point : points) {
					point *= p_scale;
				}
				shape->set_points(points);
			}
			return shape;
		}
		Ref<ConcavePolygonShape3D> shape = mesh->create_trimesh_shape();
		if (shape.is_valid()) {
			Vector<Vector3> faces = shape->get_faces();
			for (Vector3 &point : faces) {
				point *= p_scale;
			}
			shape->set_faces(faces);
		}
		return shape;
	}
	static const char *classes[4] = { "BoxShape3D", "SphereShape3D", "CapsuleShape3D", "CylinderShape3D" };
	const Ref<Resource> shape = Ref<Resource>(Object::cast_to<Resource>(ClassDB::instantiate(classes[p_shape])));
	const real_t radius = MAX(size.x, size.z) * 0.5;
	if (p_shape == 0) {
		shape->set("size", size);
	} else if (p_shape == 1) {
		shape->set("radius", MAX(radius, size.y * 0.5));
	} else {
		// The capsule limits the height by its radius.
		shape->set("radius", radius);
		shape->set("height", p_shape == 2 ? MAX(size.y, radius * 2) : size.y);
		shape->set("radius", radius);
	}
	return shape;
}

static Ref<Theme> load_theme(HEMCPTools *p_tools, HEMCPOps::Call p_call) {
	return HEMCPOps::load_resource(p_tools, p_call, HEMCPOps::get_string(p_call, "file"), "Theme");
}

static bool check_theme_item(HEMCPOps::Call p_call) {
	if (Theme::is_valid_type_name(HEMCPOps::get_string(p_call, "type")) && Theme::is_valid_item_name(HEMCPOps::get_string(p_call, "name"))) {
		return true;
	}
	p_call->fail("\"type\" or \"name\" is not valid.");
	return false;
}

static void store_theme(HEMCPTools *p_tools, HEMCPOps::Call p_call, const Ref<Theme> &p_theme) {
	if (HEMCPOps::store_resource(p_tools, p_call, p_theme, p_theme->get_path(), true)) {
		p_call->finish("Theme saved.");
	}
}

// Short names for the many properties of a flat box.
static bool set_flat_box(HEMCPTools *p_tools, HEMCPOps::Call p_call, const Ref<StyleBox> &p_box, const Dictionary &p_values) {
	Dictionary values;
	for (const KeyValue<Variant, Variant> &kv : p_values) {
		const String key = kv.key;
		static const Vector<String> sides = { "left", "top", "right", "bottom" };
		static const Vector<String> corners = { "top_left", "top_right", "bottom_right", "bottom_left" };
		if (key == "border" || key == "margins" || key == "corners") {
			const String pattern = key == "border" ? "border_width_%s" : (key == "corners" ? "corner_radius_%s" : "content_margin_%s");
			for (const String &side : key == "corners" ? corners : sides) {
				if (kv.value.is_num()) {
					values[vformat(pattern, side)] = kv.value;
				} else if (kv.value.get_type() == Variant::DICTIONARY) {
					const Dictionary parts = kv.value;
					if (parts.has(side) || parts.has("all")) {
						values[vformat(pattern, side)] = parts.get(side, parts.get("all", 0));
					}
				} else {
					p_call->fail(vformat("\"%s\" must be a number or an object with all, %s.", key, String(", ").join(key == "corners" ? corners : sides)));
					return false;
				}
			}
		} else if (key == "shadow" && kv.value.get_type() == Variant::DICTIONARY) {
			for (const KeyValue<Variant, Variant> &part : Dictionary(kv.value)) {
				values[vformat("shadow_%s", part.key)] = part.value;
			}
		} else {
			values[key] = kv.value;
		}
	}
	return HEMCPOps::set_properties(p_tools, p_call, p_box.ptr(), values);
}

void HEMCPOps::register_assets(HEMCPTools *p_tools) {
	const HEMCPTools::Access READ = HEMCPTools::ACCESS_READ_ONLY;
	const HEMCPTools::Access EDIT = HEMCPTools::ACCESS_FULL;
	// Where a new resource goes, see deliver_resource().
#define HE_MCP_TARGET " path:string property:string save_path:string overwrite:boolean"

	p_tools->_add_group("resource", "Resources, in files or inside the nodes of the open scene. New ones go to a property of a node, given with \"path\" and \"property\", to a file, given with \"save_path\", or to both.");
	p_tools->_add_operation("resource", "get", READ, "file:string path:string property:string depth:integer all:boolean", "Properties of a resource file, or of the resource in a property of a node, with the resources inside it up to a depth.", HE_MCP_OP {
		Ref<Resource> resource;
		if (c->arguments.has("file")) {
			resource = load_resource(t, c, get_string(c, "file"));
		} else {
			Node *node = get_node(t, c, "path", StringName(), false);
			if (!node) {
				return;
			}
			resource = node->get_indexed(NodePath(get_string(c, "property")).get_as_property_path().get_subnames());
			if (resource.is_null()) {
				c->fail("There is no resource in that property.");
			}
		}
		if (resource.is_null()) {
			return;
		}
		if (c->arguments.get("all", false)) {
			Dictionary result = to_json(resource);
			result["properties"] = describe(resource.ptr(), true);
			c->finish(result);
			return;
		}
		c->finish(describe_deep(resource, CLAMP(int(c->arguments.get("depth", 2)), 1, 5))); });
	p_tools->_add_operation("resource", "classes", READ, "base:string", "Resource classes that can be created, of a base class such as Shape3D. Their properties are in class_docs.", HE_MCP_OP {
		const String base = get_string(c, "base", "Resource");
		LocalVector<StringName> classes;
		ClassDB::get_inheriters_from_class(base, classes);
		Array names;
		if (ClassDB::can_instantiate(base) && ClassDB::is_parent_class(base, "Resource")) {
			names.push_back(base);
		}
		for (const StringName &name : classes) {
			if (ClassDB::is_parent_class(name, "Resource") && ClassDB::can_instantiate(name) && !ClassDB::is_virtual(name)) {
				names.push_back(String(name));
			}
		}
		LocalVector<StringName> global;
		ScriptServer::get_global_class_list(global);
		for (const StringName &name : global) {
			const StringName native = ScriptServer::get_global_class_native_base(name);
			if (ClassDB::is_parent_class(native, base) && ClassDB::is_parent_class(native, "Resource")) {
				names.push_back(String(name));
			}
		}
		c->finish(names); });
	p_tools->_add_operation("resource", "create", EDIT, "class:string! properties:object" HE_MCP_TARGET, "Creates a resource. Resources inside it are written as {\"class\": ..., \"properties\": {...}}.", HE_MCP_OP {
		const Ref<Resource> resource = create_resource(t, c, get_string(c, "class"), c->arguments.get("properties", Dictionary()));
		if (resource.is_valid()) {
			deliver_resource(t, c, resource);
		} });
	p_tools->_add_operation("resource", "set", EDIT, "file:string! properties:object!", "Changes properties of a resource file and saves it. Can't be undone.", HE_MCP_OP {
		const String path = get_string(c, "file");
		if (FileAccess::exists(path + ".import")) {
			c->fail("Imported files are changed with file.import_set.");
			return;
		}
		const Ref<Resource> resource = load_resource(t, c, path);
		if (resource.is_null()) {
			return;
		}
		if (resource->is_class("PackedScene") || resource->is_class("Script")) {
			c->fail("Scenes and scripts have their own tools.");
			return;
		}
		// Checked before changing anything that is in use.
		Changes changes;
		if (!convert_properties(t, c, resource.ptr(), c->arguments["properties"], changes)) {
			return;
		}
		for (const Pair<String, Variant> &change : changes) {
			resource->set_indexed(NodePath(change.first).get_as_property_path().get_subnames(), change.second);
		}
		if (store_resource(t, c, resource, path, true)) {
			c->finish(describe_deep(resource, 1));
		} });
	p_tools->_add_operation("resource", "curve", EDIT, "points:values! class:string" HE_MCP_TARGET, "Creates a Curve, Curve2D or Curve3D. Points are positions, or {position, in, out, tilt} in 2D and 3D and {position, left_tangent, right_tangent, linear} in a Curve.", HE_MCP_OP {
		int type = 0;
		if (!get_choice(c, "class", { "Curve", "Curve2D", "Curve3D" }, type, 0)) {
			return;
		}
		static const char *classes[] = { "Curve", "Curve2D", "Curve3D" };
		Ref<Resource> curve = Ref<Resource>(Object::cast_to<Resource>(ClassDB::instantiate(classes[type])));
		if (set_curve_points(t, c, curve, c->arguments["points"])) {
			deliver_resource(t, c, curve);
		} });
	p_tools->_add_operation("resource", "gradient", EDIT, "stops:objects! width:integer height:integer fill:string only_gradient:boolean" HE_MCP_TARGET, "Creates a GradientTexture2D from stops {offset, color}, or only its Gradient. fill: linear, radial, square or conic.", HE_MCP_OP {
		int fill = 0;
		if (!get_choice(c, "fill", { "linear", "radial", "square", "conic" }, fill, 0)) {
			return;
		}
		Vector<float> offsets;
		Vector<Color> colors;
		for (const Variant &item : Array(c->arguments["stops"])) {
			const Dictionary stop = item;
			Variant color;
			if (!convert(t, c, "color", Variant::COLOR, stop.get("color", Variant()), color)) {
				return;
			}
			offsets.push_back(CLAMP(float(stop.get("offset", 0.0)), 0.0f, 1.0f));
			colors.push_back(color);
		}
		if (offsets.is_empty()) {
			c->fail("There must be at least one stop.");
			return;
		}
		Ref<Gradient> gradient;
		gradient.instantiate();
		gradient->set_offsets(offsets);
		gradient->set_colors(colors);
		if (c->arguments.get("only_gradient", false)) {
			deliver_resource(t, c, gradient);
			return;
		}
		Ref<GradientTexture2D> texture;
		texture.instantiate();
		texture->set_gradient(gradient);
		texture->set_width(CLAMP(int(c->arguments.get("width", 256)), 1, 16384));
		texture->set_height(CLAMP(int(c->arguments.get("height", fill == 0 ? 1 : 256)), 1, 16384));
		texture->set_fill(GradientTexture2D::Fill(fill));
		if (fill != 0) {
			texture->set_fill_from(Vector2(0.5, 0.5));
			texture->set_fill_to(Vector2(1, 0.5));
		}
		deliver_resource(t, c, texture); });
	p_tools->_add_operation("resource", "noise", EDIT, "type:string width:integer height:integer frequency:number seed:integer octaves:integer seamless:boolean as_normal_map:boolean" HE_MCP_TARGET, "Creates a NoiseTexture2D. type: simplex, simplex_smooth, perlin, cellular, value or value_cubic.", HE_MCP_OP {
		int type = 0;
		if (!get_choice(c, "type", { "value", "value_cubic", "perlin", "cellular", "simplex", "simplex_smooth" }, type, 5)) {
			return;
		}
		static const int noise_types[] = { 5, 4, 3, 2, 0, 1 }; // In the order of FastNoiseLite.
		Dictionary noise_values;
		noise_values["noise_type"] = noise_types[type];
		noise_values["frequency"] = c->arguments.get("frequency", 0.01);
		noise_values["seed"] = c->arguments.get("seed", 0);
		if (c->arguments.has("octaves")) {
			noise_values["fractal_type"] = int(c->arguments["octaves"]) > 0 ? 1 : 0;
			noise_values["fractal_octaves"] = CLAMP(int(c->arguments["octaves"]), 1, 10);
		}
		const Ref<Resource> noise = create_resource(t, c, "FastNoiseLite", noise_values);
		Dictionary values;
		values["width"] = CLAMP(int(c->arguments.get("width", 512)), 1, 16384);
		values["height"] = CLAMP(int(c->arguments.get("height", 512)), 1, 16384);
		values["seamless"] = c->arguments.get("seamless", false);
		values["as_normal_map"] = c->arguments.get("as_normal_map", false);
		const Ref<Resource> texture = noise.is_valid() ? create_resource(t, c, "NoiseTexture2D", values) : Ref<Resource>();
		if (texture.is_valid()) {
			texture->set("noise", noise);
			deliver_resource(t, c, texture);
		} });
	p_tools->_add_operation("resource", "environment", EDIT, "preset:string sky:object properties:object" HE_MCP_TARGET, "Creates an Environment with a procedural sky, for a WorldEnvironment. preset: clear, sunset, night, fog or empty. sky: properties of ProceduralSkyMaterial.", HE_MCP_OP {
		int preset = 0;
		if (!get_choice(c, "preset", { "clear", "sunset", "night", "fog", "empty" }, preset, 0)) {
			return;
		}
		Ref<Environment> environment;
		environment.instantiate();
		if (preset != 4 || c->arguments.has("sky")) {
			Ref<ProceduralSkyMaterial> material;
			material.instantiate();
			if (preset == 1) {
				material->set_sky_top_color(Color(0.18, 0.2, 0.42));
				material->set_sky_horizon_color(Color(0.95, 0.5, 0.28));
				material->set_ground_horizon_color(Color(0.8, 0.42, 0.26));
				material->set_ground_bottom_color(Color(0.12, 0.09, 0.1));
			} else if (preset == 2) {
				material->set_sky_top_color(Color(0.008, 0.012, 0.035));
				material->set_sky_horizon_color(Color(0.05, 0.07, 0.14));
				material->set_ground_horizon_color(Color(0.04, 0.05, 0.1));
				material->set_ground_bottom_color(Color(0.005, 0.006, 0.012));
			} else if (preset == 3) {
				material->set_sky_top_color(Color(0.55, 0.6, 0.66));
				material->set_sky_horizon_color(Color(0.72, 0.75, 0.78));
				material->set_ground_horizon_color(Color(0.72, 0.75, 0.78));
			}
			if (!set_properties(t, c, material.ptr(), c->arguments.get("sky", Dictionary()))) {
				return;
			}
			Ref<Sky> sky;
			sky.instantiate();
			sky->set_material(material);
			environment->set_sky(sky);
			environment->set_background(Environment::BG_SKY);
			environment->set_ambient_source(Environment::AMBIENT_SOURCE_SKY);
			environment->set_tonemapper(Environment::TONE_MAPPER_FILMIC);
			environment->set_ambient_light_energy(preset == 2 ? 0.4 : 1.0);
		}
		if (preset == 3) {
			environment->set_fog_enabled(true);
			environment->set_fog_light_color(Color(0.72, 0.75, 0.78));
			environment->set_fog_density(0.03);
		}
		if (set_properties(t, c, environment.ptr(), c->arguments.get("properties", Dictionary()))) {
			deliver_resource(t, c, environment);
		} });
	p_tools->_add_operation("resource", "sprite_frames", EDIT, "animations:objects!" HE_MCP_TARGET, "Creates SpriteFrames. Each animation is {name, fps, loop, frames} or, for a sheet, {name, fps, loop, texture, columns, rows, from, count}. Each frame is a texture path or {texture, region: [x, y, w, h], duration}. loop: none, linear or pingpong.", HE_MCP_OP {
		Ref<SpriteFrames> frames;
		frames.instantiate();
		frames->remove_animation("default");
		for (const Variant &item : Array(c->arguments["animations"])) {
			const Dictionary animation = item;
			const String name = animation.get("name", String());
			if (name.is_empty() || frames->has_animation(name)) {
				c->fail("Each animation needs a different \"name\".");
				return;
			}
			const int loop = find_name(animation.get("loop", "linear").get_type() == Variant::BOOL ? String(bool(animation["loop"]) ? "linear" : "none") : String(animation.get("loop", "linear")), { "none", "linear", "pingpong" });
			if (loop < 0) {
				c->fail("\"loop\" must be none, linear or pingpong.");
				return;
			}
			frames->add_animation(name);
			frames->set_animation_speed(name, animation.get("fps", 5.0));
			frames->set_animation_loop_mode(name, SpriteFrames::LoopMode(loop));

			Array list = animation.get("frames", Array());
			if (animation.has("texture")) {
				const Ref<Texture2D> sheet = load_resource(t, c, animation["texture"], "Texture2D");
				if (sheet.is_null()) {
					return;
				}
				const int columns = MAX(1, int(animation.get("columns", 1)));
				const int rows = MAX(1, int(animation.get("rows", 1)));
				if (columns > sheet->get_width() || rows > sheet->get_height()) {
					c->fail(vformat("The sheet of \"%s\" has fewer pixels than columns or rows.", name));
					return;
				}
				const int from = animation.get("from", 0);
				const int count = animation.get("count", columns * rows - from);
				if (from < 0 || count < 1 || count > columns * rows - from) {
					c->fail(vformat("\"%s\" uses frames outside its sheet.", name));
					return;
				}
				if (count > 4096) {
					c->fail(vformat("\"%s\" has too many frames, the limit is 4096.", name));
					return;
				}
				const Vector2 size = sheet->get_size() / Vector2(columns, rows);
				for (int i = from; i < from + count; i++) {
					Dictionary frame;
					frame["texture"] = animation["texture"];
					frame["region"] = Rect2(Vector2(i % columns, i / columns) * size, size);
					list.push_back(frame);
				}
			}
			for (const Variant &frame_item : list) {
				Dictionary frame;
				if (frame_item.is_string()) {
					frame["texture"] = frame_item;
				} else if (frame_item.get_type() == Variant::DICTIONARY) {
					frame = frame_item;
				}
				Ref<Texture2D> texture = load_resource(t, c, frame.get("texture", String()), "Texture2D");
				if (texture.is_null()) {
					return;
				}
				if (frame.has("region")) {
					Variant region;
					if (!convert(t, c, "region", Variant::RECT2, frame["region"], region)) {
						return;
					}
					if (!Rect2(Vector2(), texture->get_size()).encloses(region) || !Rect2(region).has_area()) {
						c->fail(vformat("A \"region\" of \"%s\" is outside its texture.", name));
						return;
					}
					Ref<AtlasTexture> atlas;
					atlas.instantiate();
					atlas->set_atlas(texture);
					atlas->set_region(region);
					texture = atlas;
				}
				frames->add_frame(name, texture, frame.get("duration", 1.0));
			}
		}
		deliver_resource(t, c, frames); });
	p_tools->_add_operation("resource", "multimesh", EDIT, "path:string! instances:objects! mesh:string mesh_node:string", "Places the copies of a MultiMeshInstance3D. Each instance is {position, rotation in degrees, scale} or {transform}, and can have color and custom_data. The mesh comes from a file, from a MeshInstance3D or stays the same.", HE_MCP_OP {
		MultiMeshInstance3D *node = Object::cast_to<MultiMeshInstance3D>(get_node(t, c, "path", "MultiMeshInstance3D"));
		if (!node) {
			return;
		}
		Ref<Mesh> mesh;
		if (c->arguments.has("mesh")) {
			mesh = load_resource(t, c, get_string(c, "mesh"), "Mesh");
		} else if (c->arguments.has("mesh_node")) {
			const MeshInstance3D *source = Object::cast_to<MeshInstance3D>(get_node(t, c, "mesh_node", "MeshInstance3D", false));
			mesh = source ? source->get_mesh() : Ref<Mesh>();
		} else if (node->get_multimesh().is_valid()) {
			mesh = node->get_multimesh()->get_mesh();
		}
		if (mesh.is_null()) {
			if (!c->failed) {
				c->fail("There is no mesh. Give \"mesh\" or \"mesh_node\".");
			}
			return;
		}
		const Array instances = c->arguments["instances"];
		Ref<MultiMesh> multimesh;
		multimesh.instantiate();
		multimesh->set_transform_format(MultiMesh::TRANSFORM_3D);
		bool colors = false;
		bool custom = false;
		for (const Variant &item : instances) {
			colors = colors || Dictionary(item).has("color");
			custom = custom || Dictionary(item).has("custom_data");
		}
		multimesh->set_use_colors(colors);
		multimesh->set_use_custom_data(custom);
		multimesh->set_mesh(mesh);
		multimesh->set_instance_count(instances.size());
		for (int i = 0; i < instances.size(); i++) {
			const Dictionary item = instances[i];
			Variant transform = Transform3D();
			if (item.has("transform")) {
				if (!convert(t, c, "transform", Variant::TRANSFORM3D, item["transform"], transform)) {
					return;
				}
			} else {
				Variant position = Vector3();
				Variant rotation = Vector3();
				Variant scale = Vector3(1, 1, 1);
				if ((item.has("position") && !convert(t, c, "position", Variant::VECTOR3, item["position"], position)) ||
						(item.has("rotation") && !convert(t, c, "rotation", Variant::VECTOR3, item["rotation"], rotation)) ||
						(item.has("scale") && !item["scale"].is_num() && !convert(t, c, "scale", Variant::VECTOR3, item["scale"], scale))) {
					return;
				}
				if (item.has("scale") && item["scale"].is_num()) {
					scale = Vector3(1, 1, 1) * real_t(item["scale"]);
				}
				const Vector3 degrees = rotation;
				transform = Transform3D(Basis::from_euler(Vector3(Math::deg_to_rad(degrees.x), Math::deg_to_rad(degrees.y), Math::deg_to_rad(degrees.z))).scaled_local(scale), position);
			}
			multimesh->set_instance_transform(i, transform);
			if (colors) {
				Variant color = Color(1, 1, 1);
				if (item.has("color") && !convert(t, c, "color", Variant::COLOR, item["color"], color)) {
					return;
				}
				multimesh->set_instance_color(i, color);
			}
			if (custom) {
				Variant data = Color(0, 0, 0, 0);
				if (item.has("custom_data") && !convert(t, c, "custom_data", Variant::COLOR, item["custom_data"], data)) {
					return;
				}
				multimesh->set_instance_custom_data(i, data);
			}
		}
		EditorUndoRedoManager *undo_redo = begin("Place Instances");
		add_changes(undo_redo, node, { { "multimesh", multimesh } });
		undo_redo->commit_action();
		c->finish(vformat("%d instances placed.", int(instances.size()))); });
	p_tools->_add_operation("resource", "surfaces", READ, "path:string!", "Surfaces of the mesh of a MeshInstance3D: name, primitive, vertices, data and material.", HE_MCP_OP {
		MeshInstance3D *node = Object::cast_to<MeshInstance3D>(get_node(t, c, "path", "MeshInstance3D", false));
		if (!node) {
			return;
		}
		const Ref<Mesh> mesh = node->get_mesh();
		if (mesh.is_null()) {
			c->fail("The node has no mesh.");
			return;
		}
		static const char *primitives[] = { "points", "lines", "line_strip", "triangles", "triangle_strip" };
		static const char *arrays[] = { "vertex", "normal", "tangent", "color", "uv", "uv2", "custom0", "custom1", "custom2", "custom3", "bones", "weights", "index" };
		Array surfaces;
		for (int i = 0; i < mesh->get_surface_count(); i++) {
			Dictionary surface;
			const Ref<ArrayMesh> array_mesh = mesh;
			if (array_mesh.is_valid()) {
				surface["name"] = array_mesh->surface_get_name(i);
			}
			surface["primitive"] = primitives[CLAMP(int(mesh->surface_get_primitive_type(i)), 0, 4)];
			surface["vertices"] = mesh->surface_get_array_len(i);
			surface["indices"] = mesh->surface_get_array_index_len(i);
			Array data;
			for (int j = 0; j < 13; j++) {
				if (int64_t(mesh->surface_get_format(i)) & (int64_t(1) << j)) {
					data.push_back(arrays[j]);
				}
			}
			surface["data"] = data;
			surface["mesh_material"] = to_json(mesh->surface_get_material(i));
			surface["override"] = to_json(node->get_surface_override_material(i));
			surface["active_material"] = to_json(node->get_active_material(i));
			surfaces.push_back(surface);
		}
		Dictionary result;
		result["mesh"] = to_json(mesh);
		result["material_override"] = to_json(node->get_material_override());
		result["material_overlay"] = to_json(node->get_material_overlay());
		result["surfaces"] = surfaces;
		c->finish(result); });
	p_tools->_add_operation("resource", "shape_fit", EDIT, "path:string! source:string shape:string", "Gives a CollisionShape2D or CollisionShape3D a shape with the size of a visual node, by default the only one next to it or to its parent. shape: box, sphere, capsule, cylinder, convex or trimesh in 3D and rectangle, circle or capsule in 2D.", HE_MCP_OP {
		Node *node = get_node(t, c, "path");
		if (!node) {
			return;
		}
		const bool is_3d = node->is_class("CollisionShape3D");
		if (!is_3d && !node->is_class("CollisionShape2D")) {
			c->fail("The node is not a CollisionShape2D or CollisionShape3D.");
			return;
		}
		Node *source = nullptr;
		AABB bounds;
		if (c->arguments.has("source")) {
			source = get_node(t, c, "source", is_3d ? "VisualInstance3D" : "CanvasItem", false);
			if (!source) {
				return;
			}
			if (!get_bounds(source, bounds)) {
				c->fail("The source has no size.");
				return;
			}
		} else {
			for (Node *parent = node->get_parent(); parent && !source && (parent == get_root() || get_root()->is_ancestor_of(parent)) && parent != node->get_parent()->get_parent()->get_parent(); parent = parent->get_parent()) {
				PackedStringArray candidates;
				for (int i = 0; i < parent->get_child_count(false); i++) {
					Node *child = parent->get_child(i, false);
					AABB child_bounds;
					if (child != node && (is_3d ? child->is_class("GeometryInstance3D") : child->is_class("CanvasItem")) && !child->is_class("CollisionShape2D") && get_bounds(child, child_bounds)) {
						candidates.push_back(String(get_root()->get_path_to(child)));
						source = child;
						bounds = child_bounds;
					}
				}
				if (candidates.size() > 1) {
					c->fail(vformat("Several nodes could be the source: %s. Choose one with \"source\".", String(", ").join(candidates)));
					return;
				}
			}
			if (!source) {
				c->fail("There is no visual node near it. Give one with \"source\".");
				return;
			}
		}
		Changes changes;
		if (is_3d) {
			int shape = 0;
			if (!get_choice(c, "shape", get_shapes_3d(), shape, 6)) {
				return;
			}
			const Transform3D transform = Object::cast_to<Node3D>(source)->get_global_transform();
			const Vector3 scale = transform.basis.get_scale();
			const Ref<Resource> resource = make_shape_3d(c, shape, source, bounds, scale);
			if (resource.is_null()) {
				if (!c->failed) {
					c->fail("The shape could not be made from that mesh.");
				}
				return;
			}
			const bool from_mesh = resource->is_class("ConvexPolygonShape3D") || resource->is_class("ConcavePolygonShape3D");
			const Transform3D global(transform.basis.orthonormalized(), from_mesh ? transform.origin : transform.xform(bounds.get_center()));
			Node3D *parent = Object::cast_to<Node3D>(node->get_parent());
			changes.push_back({ "shape", resource });
			changes.push_back({ "transform", parent ? parent->get_global_transform().affine_inverse() * global : global });
		} else {
			int shape = 0;
			if (!get_choice(c, "shape", { "rectangle", "circle", "capsule" }, shape, 0)) {
				return;
			}
			const Transform2D transform = Object::cast_to<CanvasItem>(source)->get_global_transform();
			const Vector2 size = (Vector2(bounds.size.x, bounds.size.y) * transform.get_scale().abs()).maxf(0.01);
			static const char *classes[] = { "RectangleShape2D", "CircleShape2D", "CapsuleShape2D" };
			const Ref<Resource> resource = Ref<Resource>(Object::cast_to<Resource>(ClassDB::instantiate(classes[shape])));
			if (shape == 0) {
				resource->set("size", size);
			} else if (shape == 1) {
				resource->set("radius", MAX(size.x, size.y) * 0.5);
			} else {
				resource->set("height", MAX(size.y, size.x));
				resource->set("radius", size.x * 0.5);
			}
			const Vector3 center = bounds.get_center();
			const Transform2D global(transform.get_rotation(), transform.xform(Vector2(center.x, center.y)));
			CanvasItem *parent = Object::cast_to<CanvasItem>(node->get_parent());
			changes.push_back({ "shape", resource });
			changes.push_back({ "transform", parent ? parent->get_global_transform().affine_inverse() * global : global });
		}
		EditorUndoRedoManager *undo_redo = begin("Fit Shape");
		add_changes(undo_redo, node, changes);
		undo_redo->commit_action();
		Dictionary result;
		result["source"] = String(get_root()->get_path_to(source));
		result["shape"] = describe_deep(node->get("shape"), 1);
		c->finish(result); });
	p_tools->_add_operation("resource", "shape_generate", EDIT, "paths:array! shape:string body:string wrap:boolean", "Adds a physics body with a shape to each MeshInstance3D. shape: auto, box, sphere, capsule, cylinder, convex or trimesh. body: static, area, rigid or character. Meshes go under the body with \"wrap\", and always with rigid and character.", HE_MCP_OP {
		int shape = 0;
		int body = 0;
		if (!get_choice(c, "shape", get_shapes_3d(), shape, 6) || !get_choice(c, "body", { "static", "area", "rigid", "character" }, body, 0)) {
			return;
		}
		if (body >= 2 && get_shapes_3d()[shape] == "trimesh") {
			c->fail("Bodies that move can't use a trimesh. Use convex.");
			return;
		}
		static const char *bodies[] = { "StaticBody3D", "Area3D", "RigidBody3D", "CharacterBody3D" };
		const bool wrap = body >= 2 || bool(c->arguments.get("wrap", false));
		struct Item {
			MeshInstance3D *mesh = nullptr;
			Node3D *body = nullptr;
		};
		Vector<Item> items;
		HashSet<Node *> used;
		const auto discard = [&]() {
			for (const Item &item : items) {
				memdelete(item.body);
			}
		};
		for (const Variant &path : Array(c->arguments["paths"])) {
			c->arguments["path"] = path;
			MeshInstance3D *mesh = Object::cast_to<MeshInstance3D>(get_node(t, c, "path", "MeshInstance3D"));
			if (mesh && (mesh == get_root() || used.has(mesh) || mesh->get_parent()->has_node(String(mesh->get_name()) + "Collider"))) {
				c->fail(vformat("\"%s\" is the root, is repeated or already has a collider.", path));
			}
			if (mesh && wrap && !c->failed) {
				if (mesh->get_owner() != get_root()) {
					c->fail(vformat("\"%s\" belongs to an instantiated scene and can't be moved under a body.", path));
				} else {
					t->_check_owned(c, mesh);
				}
			}
			AABB bounds;
			if (mesh && !c->failed && !get_bounds(mesh, bounds)) {
				c->fail(vformat("\"%s\" has no mesh.", path));
			}
			if (c->failed) {
				discard();
				return;
			}
			used.insert(mesh);
			const Transform3D transform = mesh->get_transform();
			const Ref<Resource> resource = make_shape_3d(c, shape, mesh, bounds, transform.basis.get_scale());
			if (resource.is_null()) {
				if (!c->failed) {
					c->fail(vformat("The shape of \"%s\" could not be made.", path));
				}
				discard();
				return;
			}
			const bool from_mesh = resource->is_class("ConvexPolygonShape3D") || resource->is_class("ConcavePolygonShape3D");
			Node3D *collider = Object::cast_to<Node3D>(ClassDB::instantiate(bodies[body]));
			collider->set_name(String(mesh->get_name()) + "Collider");
			collider->set_transform(Transform3D(transform.basis.orthonormalized(), transform.origin));
			Node3D *collision = Object::cast_to<Node3D>(ClassDB::instantiate("CollisionShape3D"));
			collision->set_name("CollisionShape3D");
			collision->set("shape", resource);
			if (!from_mesh) {
				collision->set_position(bounds.get_center() * transform.basis.get_scale());
			}
			collider->add_child(collision);
			items.push_back({ mesh, collider });
		}
		EditorUndoRedoManager *undo_redo = begin("Generate Colliders");
		Array results;
		for (const Item &item : items) {
			Node *parent = item.mesh->get_parent();
			if (wrap) {
				// The mesh leaves the body before the body is removed.
				undo_redo->add_undo_method(item.mesh, "reparent", parent, true);
				undo_redo->add_undo_method(item.mesh, "set_owner", get_root());
			}
			add_node(undo_redo, parent, item.body);
			undo_redo->add_do_method(parent, "move_child", item.body, item.mesh->get_index(false));
			if (wrap) {
				undo_redo->add_do_method(item.mesh, "reparent", item.body, true);
				undo_redo->add_do_method(item.mesh, "set_owner", get_root());
			}
		}
		if (wrap) {
			// In order, since each one moves the ones after it.
			struct IndexCompare {
				bool operator()(const Item &p_a, const Item &p_b) const { return p_a.mesh->get_index(false) < p_b.mesh->get_index(false); }
			};
			Vector<Item> sorted = items;
			sorted.sort_custom<IndexCompare>();
			for (const Item &item : sorted) {
				undo_redo->add_undo_method(item.mesh->get_parent(), "move_child", item.mesh, item.mesh->get_index(false));
			}
		}
		undo_redo->commit_action();
		for (const Item &item : items) {
			Dictionary result;
			result["mesh"] = String(get_root()->get_path_to(item.mesh));
			result["body"] = String(get_root()->get_path_to(item.body));
			results.push_back(result);
		}
		c->finish(results); });

	p_tools->_add_group("theme", "Themes, the look of Control nodes. Changes to a theme file are saved and can't be undone.");
	p_tools->_add_operation("theme", "create", EDIT, "save_path:string! overwrite:boolean", "Creates an empty Theme.", HE_MCP_OP {
		Ref<Theme> theme;
		theme.instantiate();
		deliver_resource(t, c, theme); });
	p_tools->_add_operation("theme", "set", EDIT, "file:string! type:string! kind:string! name:string! value:any!", "Sets an item of a type such as Button. kind: color, constant, font, font_size, icon or stylebox. Fonts, icons and styleboxes are res:// paths or {class, properties}. A null value removes it.", HE_MCP_OP {
		const Ref<Theme> theme = load_theme(t, c);
		int kind = 0;
		if (theme.is_null() || !get_choice(c, "kind", { "color", "constant", "font", "font_size", "icon", "stylebox" }, kind)) {
			return;
		}
		const String type = get_string(c, "type");
		const String name = get_string(c, "name");
		if (!check_theme_item(c)) {
			return;
		}
		const Theme::DataType data = Theme::DataType(kind);
		if (c->arguments["value"].get_type() == Variant::NIL) {
			if (theme->has_theme_item(data, name, type)) {
				theme->clear_theme_item(data, name, type);
			}
			store_theme(t, c, theme);
			return;
		}
		static const Variant::Type types[] = { Variant::COLOR, Variant::INT, Variant::OBJECT, Variant::INT, Variant::OBJECT, Variant::OBJECT };
		static const char *classes[] = { "", "", "Font", "", "Texture2D", "StyleBox" };
		Variant value;
		String error;
		const PropertyInfo info(types[kind], name, types[kind] == Variant::OBJECT ? PROPERTY_HINT_RESOURCE_TYPE : PROPERTY_HINT_NONE, classes[kind]);
		if (!t->_convert_value(info, c->arguments["value"], value, error)) {
			c->fail(error);
			return;
		}
		if (types[kind] == Variant::OBJECT) {
			Object *object = value.get_validated_object();
			if (!object || !object->is_class(classes[kind])) {
				c->fail(vformat("The value must be a %s.", classes[kind]));
				return;
			}
		}
		theme->set_theme_item(data, name, type, value);
		store_theme(t, c, theme); });
	p_tools->_add_operation("theme", "stylebox_flat", EDIT, "file:string! type:string! name:string! properties:object!", "Makes a StyleBoxFlat for an item such as normal, hover or panel. Besides its properties it takes border, corners and margins as a number or {all, side}, and shadow as {size, color, offset}.", HE_MCP_OP {
		const Ref<Theme> theme = load_theme(t, c);
		Ref<StyleBoxFlat> box;
		box.instantiate();
		if (theme.is_null() || !check_theme_item(c) || !set_flat_box(t, c, box, c->arguments["properties"])) {
			return;
		}
		theme->set_stylebox(get_string(c, "name"), get_string(c, "type"), box);
		store_theme(t, c, theme); });
	p_tools->_add_operation("theme", "stylebox_texture", EDIT, "file:string! type:string! name:string! texture:string! region:any margins:any stretch_horizontal:string stretch_vertical:string modulate:any draw_center:boolean", "Makes a StyleBoxTexture from an image cut in nine parts. margins: number or {all, left, top, right, bottom}. stretch: stretch, tile or tile_fit.", HE_MCP_OP {
		const Ref<Theme> theme = load_theme(t, c);
		const Ref<Texture2D> texture = theme.is_valid() ? load_resource(t, c, get_string(c, "texture"), "Texture2D") : Ref<Resource>();
		int horizontal = 0;
		int vertical = 0;
		if (texture.is_null() || !check_theme_item(c) || !get_choice(c, "stretch_horizontal", { "stretch", "tile", "tile_fit" }, horizontal, 0) || !get_choice(c, "stretch_vertical", { "stretch", "tile", "tile_fit" }, vertical, 0)) {
			return;
		}
		Dictionary values;
		values["axis_stretch_horizontal"] = horizontal;
		values["axis_stretch_vertical"] = vertical;
		values["draw_center"] = c->arguments.get("draw_center", true);
		if (c->arguments.has("region")) {
			values["region_rect"] = c->arguments["region"];
		}
		if (c->arguments.has("modulate")) {
			values["modulate_color"] = c->arguments["modulate"];
		}
		const Variant margins = c->arguments.get("margins", 0);
		for (const char *side : { "left", "top", "right", "bottom" }) {
			const Dictionary parts = margins.get_type() == Variant::DICTIONARY ? Dictionary(margins) : Dictionary();
			values[String("texture_margin_") + side] = margins.is_num() ? margins : parts.get(side, parts.get("all", 0));
		}
		Ref<StyleBoxTexture> box;
		box.instantiate();
		box->set_texture(texture);
		if (set_properties(t, c, box.ptr(), values)) {
			theme->set_stylebox(get_string(c, "name"), get_string(c, "type"), box);
			store_theme(t, c, theme);
		} });
	p_tools->_add_operation("theme", "override", EDIT, "path:string! name:string! properties:object!", "Changes a stylebox of one Control only, starting from the one it uses now. Takes the same values as stylebox_flat.", HE_MCP_OP {
		Control *control = Object::cast_to<Control>(get_node(t, c, "path", "Control"));
		if (!control) {
			return;
		}
		const String name = get_string(c, "name");
		const String property = "theme_override_styles/" + name;
		if (!control->has_theme_stylebox(name)) {
			c->fail(vformat("%s has no stylebox \"%s\".", control->get_class(), name));
			return;
		}
		Ref<StyleBox> box = control->get_theme_stylebox(name);
		if (Object::cast_to<StyleBoxFlat>(box.ptr())) {
			box = box->duplicate();
		} else {
			box = memnew(StyleBoxFlat);
		}
		if (!set_flat_box(t, c, box, c->arguments["properties"])) {
			return;
		}
		EditorUndoRedoManager *undo_redo = begin("Override Stylebox");
		add_changes(undo_redo, control, { { property, box } });
		undo_redo->commit_action();
		c->finish(describe_deep(box, 1)); });
	p_tools->_add_operation("theme", "apply", EDIT, "path:string! file:string", "Uses a theme in a Control or Window and what is under it. Without \"file\" it removes the theme.", HE_MCP_OP {
		Node *node = get_node(t, c, "path");
		if (!node) {
			return;
		}
		if (!node->is_class("Control") && !node->is_class("Window")) {
			c->fail("Only Control and Window nodes have themes.");
			return;
		}
		Ref<Theme> theme;
		if (c->arguments.has("file")) {
			theme = load_theme(t, c);
			if (theme.is_null()) {
				return;
			}
		}
		EditorUndoRedoManager *undo_redo = begin("Set Theme");
		add_changes(undo_redo, node, { { "theme", theme } });
		undo_redo->commit_action();
		c->finish(theme.is_valid() ? "Theme applied." : "Theme removed."); });
}
