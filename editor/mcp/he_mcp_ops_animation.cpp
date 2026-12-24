/**************************************************************************/
/*  he_mcp_ops_animation.cpp                                              */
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
#include "core/core_bind.h"
#include "core/math/random_number_generator.h"
#include "core/object/class_db.h"
#include "core/object/script_language.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/mcp/he_mcp_ops.h"
#include "scene/2d/node_2d.h"
#include "scene/3d/node_3d.h"
#include "scene/3d/skeleton_3d.h"
#include "scene/animation/animation_blend_space_1d.h"
#include "scene/animation/animation_blend_space_2d.h"
#include "scene/animation/animation_blend_tree.h"
#include "scene/animation/animation_node_state_machine.h"
#include "scene/animation/animation_player.h"
#include "scene/animation/animation_tree.h"
#include "scene/gui/control.h"
#include "scene/resources/animation_library.h"
#include "scene/resources/audio/audio_stream.h"
#include "servers/audio/audio_effect.h"
#include "servers/audio/audio_server.h"

static const Vector<String> &get_loop_modes() {
	static const Vector<String> modes = { "none", "linear", "pingpong" };
	return modes;
}

static AnimationMixer *get_mixer(HEMCPTools *p_tools, HEMCPOps::Call p_call, bool p_edit = true) {
	return Object::cast_to<AnimationMixer>(HEMCPOps::get_node(p_tools, p_call, "path", "AnimationMixer", p_edit));
}

static Ref<Animation> get_clip(HEMCPOps::Call p_call, AnimationMixer *p_mixer) {
	const String clip = HEMCPOps::get_string(p_call, "clip");
	if (!p_mixer->has_animation(clip)) {
		PackedStringArray names;
		LocalVector<StringName> list;
		p_mixer->get_animation_list(&list);
		for (const StringName &name : list) {
			names.push_back(name);
		}
		p_call->fail(vformat("There is no clip \"%s\". There are: %s.", clip, String(", ").join(names)));
		return Ref<Animation>();
	}
	return p_mixer->get_animation(clip);
}

static bool is_changeable(HEMCPOps::Call p_call, const Ref<Resource> &p_resource) {
	const String path = p_resource->get_path().get_slice("::", 0);
	if (!p_resource->is_built_in() && !path.is_empty()) {
		p_call->fail(vformat("It is saved in \"%s\", which is shared. Change it from there.", path));
		return false;
	}
	if (!path.is_empty() && path != HEMCPOps::get_root()->get_scene_file_path()) {
		p_call->fail(vformat("It belongs to \"%s\" and can't be changed from this scene.", path));
		return false;
	}
	return true;
}

static Node *get_track_root(AnimationMixer *p_mixer) {
	return p_mixer->get_node_or_null(p_mixer->get_root_node());
}

static bool make_track(HEMCPTools *p_tools, HEMCPOps::Call p_call, AnimationMixer *p_mixer, const Ref<Animation> &p_animation, const Dictionary &p_spec) {
	Node *track_root = get_track_root(p_mixer);
	if (!track_root) {
		p_call->fail("The \"root_node\" of the player doesn't exist.");
		return false;
	}
	for (const KeyValue<Variant, Variant> &kv : p_spec) {
		static const Vector<String> known = { "target", "property", "kind", "keys", "interpolation", "update" };
		if (!known.has(kv.key)) {
			p_call->fail(vformat("Unknown key \"%s\" in a track. Use: %s.", kv.key, String(", ").join(known)));
			return false;
		}
	}
	static const Vector<String> kinds = { "value", "position_3d", "rotation_3d", "scale_3d", "blend_shape", "method", "bezier", "audio", "animation" };
	const int kind = HEMCPOps::find_name(p_spec.get("kind", "value"), kinds);
	if (kind < 0) {
		p_call->fail(vformat("\"kind\" must be one of: %s.", String(", ").join(kinds)));
		return false;
	}
	p_call->arguments["target"] = p_spec.get("target", String());
	Node *target = HEMCPOps::get_node(p_tools, p_call, "target", StringName(), false);
	if (!target) {
		return false;
	}
	const String property = p_spec.get("property", String());
	const bool uses_property = kind == Animation::TYPE_VALUE || kind == Animation::TYPE_BEZIER || kind == Animation::TYPE_BLEND_SHAPE;
	if (uses_property && property.is_empty()) {
		p_call->fail("The track needs a \"property\".");
		return false;
	}
	String path = String(track_root->get_path_to(target));
	if (uses_property) {
		path += ":" + property;
		bool valid = false;
		target->get_indexed(NodePath(property).get_as_property_path().get_subnames(), &valid);
		if (!valid && kind != Animation::TYPE_BLEND_SHAPE) {
			p_call->fail(vformat("%s has no property \"%s\".", target->get_class(), property));
			return false;
		}
	}
	if (kind == Animation::TYPE_AUDIO && !target->is_class("AudioStreamPlayer") && !target->is_class("AudioStreamPlayer2D") && !target->is_class("AudioStreamPlayer3D")) {
		p_call->fail("Audio tracks need an AudioStreamPlayer.");
		return false;
	}
	if (kind >= Animation::TYPE_POSITION_3D && kind <= Animation::TYPE_SCALE_3D && !target->is_class("Node3D")) {
		p_call->fail("That kind of track needs a Node3D.");
		return false;
	}
	const Variant keys_value = p_spec.get("keys", Variant());
	if (keys_value.get_type() != Variant::ARRAY || Array(keys_value).is_empty()) {
		p_call->fail("The track needs \"keys\".");
		return false;
	}

	const int track = p_animation->add_track(Animation::TrackType(kind));
	p_animation->track_set_path(track, path);
	if (p_spec.has("interpolation")) {
		static const Vector<String> interpolations = { "nearest", "linear", "cubic", "linear_angle", "cubic_angle" };
		const int interpolation = HEMCPOps::find_name(p_spec["interpolation"], interpolations);
		if (interpolation < 0) {
			p_call->fail(vformat("\"interpolation\" must be one of: %s.", String(", ").join(interpolations)));
			return false;
		}
		p_animation->track_set_interpolation_type(track, Animation::InterpolationType(interpolation));
	}
	if (kind == Animation::TYPE_VALUE && p_spec.has("update")) {
		const int update = HEMCPOps::find_name(p_spec["update"], { "continuous", "discrete", "capture" });
		if (update < 0) {
			p_call->fail("\"update\" must be continuous, discrete or capture.");
			return false;
		}
		p_animation->value_track_set_update_mode(track, Animation::UpdateMode(update));
	}

	for (const Variant &item : Array(keys_value)) {
		if (item.get_type() != Variant::DICTIONARY || !Dictionary(item).has("time") || !Dictionary(item)["time"].is_num() || double(Dictionary(item)["time"]) < 0) {
			p_call->fail("Each key must be an object with a \"time\" of 0 or more.");
			return false;
		}
		const Dictionary key = item;
		const double time = key["time"];
		p_animation->set_length(MAX(p_animation->get_length(), time));
		Variant value = key.get("value", Variant());
		String error;
		switch (kind) {
			case Animation::TYPE_VALUE: {
				if (!HEMCPOps::convert_property(p_tools, target, property, key.get("value", Variant()), value, error)) {
					p_call->fail(error);
					return false;
				}
				p_animation->track_insert_key(track, time, value, key.get("ease", 1.0));
			} break;
			case Animation::TYPE_POSITION_3D:
			case Animation::TYPE_SCALE_3D: {
				if (!HEMCPOps::convert(p_tools, p_call, "value", Variant::VECTOR3, key.get("value", Variant()), value)) {
					return false;
				}
				if (kind == Animation::TYPE_POSITION_3D) {
					p_animation->position_track_insert_key(track, time, value);
				} else {
					p_animation->scale_track_insert_key(track, time, value);
				}
			} break;
			case Animation::TYPE_ROTATION_3D: {
				// Degrees are easier to write than quaternions.
				if (!HEMCPOps::convert(p_tools, p_call, "value", Variant::VECTOR3, key.get("value", Variant()), value)) {
					return false;
				}
				const Vector3 degrees = value;
				p_animation->rotation_track_insert_key(track, time, Quaternion::from_euler(Vector3(Math::deg_to_rad(degrees.x), Math::deg_to_rad(degrees.y), Math::deg_to_rad(degrees.z))));
			} break;
			case Animation::TYPE_BLEND_SHAPE:
			case Animation::TYPE_BEZIER: {
				if (!value.is_num()) {
					p_call->fail("The values of this track must be numbers. Use a component such as position:x.");
					return false;
				}
				if (kind == Animation::TYPE_BLEND_SHAPE) {
					p_animation->blend_shape_track_insert_key(track, time, value);
				} else {
					Variant in = Vector2();
					Variant out = Vector2();
					if ((key.has("in") && !HEMCPOps::convert(p_tools, p_call, "in", Variant::VECTOR2, key["in"], in)) || (key.has("out") && !HEMCPOps::convert(p_tools, p_call, "out", Variant::VECTOR2, key["out"], out))) {
						return false;
					}
					p_animation->bezier_track_insert_key(track, time, value, in, out);
				}
			} break;
			case Animation::TYPE_METHOD: {
				const String method = key.get("method", String());
				const Variant arguments = key.get("arguments", Array());
				const Ref<Script> script = target->get_script();
				if (arguments.get_type() != Variant::ARRAY || (!target->has_method(method) && (script.is_null() || !script->has_method(method)))) {
					p_call->fail(vformat("%s has no method \"%s\", or its \"arguments\" are not a list.", target->get_class(), method));
					return false;
				}
				Dictionary call;
				call["method"] = StringName(method);
				call["args"] = arguments;
				p_animation->track_insert_key(track, time, call);
			} break;
			case Animation::TYPE_AUDIO: {
				const Ref<AudioStream> stream = HEMCPOps::load_resource(p_tools, p_call, key.get("stream", String()), "AudioStream");
				if (stream.is_null()) {
					return false;
				}
				p_animation->audio_track_insert_key(track, time, stream, key.get("start_offset", 0.0), key.get("end_offset", 0.0));
			} break;
			case Animation::TYPE_ANIMATION: {
				p_animation->animation_track_insert_key(track, time, String(key.get("clip", String())));
			} break;
		}
	}
	return true;
}

static Dictionary describe_clip(const Ref<Animation> &p_animation, bool p_keys) {
	static const char *kinds[] = { "value", "position_3d", "rotation_3d", "scale_3d", "blend_shape", "method", "bezier", "audio", "animation" };
	Dictionary result;
	result["length"] = p_animation->get_length();
	result["loop"] = get_loop_modes()[p_animation->get_loop_mode()];
	if (!p_keys) {
		result["tracks"] = p_animation->get_track_count();
		return result;
	}
	Array tracks;
	for (int i = 0; i < p_animation->get_track_count(); i++) {
		const int type = p_animation->track_get_type(i);
		Dictionary track;
		track["index"] = i;
		track["path"] = String(p_animation->track_get_path(i));
		track["kind"] = kinds[type];
		track["enabled"] = p_animation->track_is_enabled(i);
		Array keys;
		for (int j = 0; j < MIN(p_animation->track_get_key_count(i), 200); j++) {
			Dictionary key;
			key["time"] = p_animation->track_get_key_time(i, j);
			if (type == Animation::TYPE_BEZIER) {
				key["value"] = p_animation->bezier_track_get_key_value(i, j);
				key["in"] = HEMCPTools::to_json(p_animation->bezier_track_get_key_in_handle(i, j));
				key["out"] = HEMCPTools::to_json(p_animation->bezier_track_get_key_out_handle(i, j));
			} else {
				key["value"] = HEMCPTools::to_json(p_animation->track_get_key_value(i, j));
			}
			keys.push_back(key);
		}
		track["keys"] = keys;
		track["key_count"] = p_animation->track_get_key_count(i);
		tracks.push_back(track);
	}
	result["tracks"] = tracks;
	return result;
}

// Adds a clip to a library of the player, creating the library if needed.
static void store_clip(HEMCPOps::Call p_call, AnimationMixer *p_mixer, const Ref<Animation> &p_animation) {
	const String clip = HEMCPOps::get_string(p_call, "clip");
	const String library_name = clip.contains_char('/') ? clip.get_slicec('/', 0) : String();
	const String name = clip.contains_char('/') ? clip.get_slicec('/', 1) : clip;
	if (clip.get_slice_count("/") > 2 || !AnimationLibrary::is_valid_library_name(library_name) || !AnimationLibrary::is_valid_animation_name(name)) {
		p_call->fail(vformat("\"%s\" is not a valid name for a clip.", clip));
		return;
	}
	Ref<AnimationLibrary> library;
	if (p_mixer->has_animation_library(library_name)) {
		library = p_mixer->get_animation_library(library_name);
		if (!is_changeable(p_call, library)) {
			return;
		}
	}
	const bool exists = library.is_valid() && library->has_animation(name);
	if (exists && !bool(p_call->arguments.get("overwrite", false))) {
		p_call->fail(vformat("There is already a clip \"%s\". Use \"overwrite\" to replace it.", clip));
		return;
	}
	EditorUndoRedoManager *undo_redo = HEMCPOps::begin(vformat("Add Clip %s", clip));
	if (library.is_null()) {
		library.instantiate();
		undo_redo->add_do_method(p_mixer, "add_animation_library", library_name, library);
		undo_redo->add_undo_method(p_mixer, "remove_animation_library", library_name);
	}
	if (exists) {
		undo_redo->add_do_method(library.ptr(), "remove_animation", name);
	}
	undo_redo->add_do_method(library.ptr(), "add_animation", name, p_animation);
	undo_redo->add_undo_method(library.ptr(), "remove_animation", name);
	if (exists) {
		undo_redo->add_undo_method(library.ptr(), "add_animation", name, library->get_animation(name));
	}
	undo_redo->commit_action();
	Dictionary result = describe_clip(p_animation, false);
	result["clip"] = clip;
	p_call->finish(result);
}

static Dictionary make_keys_track(const String &p_target, const String &p_property, const Vector<Pair<double, Variant>> &p_keys, double p_ease = 1.0) {
	Array keys;
	for (const Pair<double, Variant> &item : p_keys) {
		Dictionary key;
		key["time"] = item.first;
		key["value"] = item.second;
		key["ease"] = p_ease;
		keys.push_back(key);
	}
	Dictionary track;
	track["target"] = p_target;
	track["property"] = p_property;
	track["keys"] = keys;
	return track;
}

static Ref<AnimationRootNode> get_graph(HEMCPOps::Call p_call, AnimationTree *p_tree) {
	Ref<AnimationNode> node = p_tree->get_root_animation_node();
	const String path = HEMCPOps::get_string(p_call, "graph");
	for (const String &name : path.split("/", false)) {
		const Ref<AnimationNodeBlendTree> blend_tree = node;
		const Ref<AnimationNodeStateMachine> machine = node;
		const Ref<AnimationNodeBlendSpace1D> space_1d = node;
		const Ref<AnimationNodeBlendSpace2D> space_2d = node;
		Ref<AnimationNode> child;
		if (blend_tree.is_valid() && blend_tree->has_node(name)) {
			child = blend_tree->get_node(name);
		} else if (machine.is_valid() && machine->has_node(name)) {
			child = machine->get_node(name);
		} else if (space_1d.is_valid() && space_1d->find_blend_point_by_name(name) >= 0) {
			child = space_1d->get_blend_point_node(space_1d->find_blend_point_by_name(name));
		} else if (space_2d.is_valid() && space_2d->find_blend_point_by_name(name) >= 0) {
			child = space_2d->get_blend_point_node(space_2d->find_blend_point_by_name(name));
		}
		if (child.is_null()) {
			p_call->fail(vformat("There is no \"%s\" in \"%s\".", name, path));
			return Ref<AnimationRootNode>();
		}
		node = child;
	}
	if (node.is_null()) {
		p_call->fail("The AnimationTree is empty. Give it a \"tree_root\" with resource.create.");
	} else if (!Object::cast_to<AnimationRootNode>(node.ptr())) {
		p_call->fail(vformat("\"%s\" is a %s, which has nothing inside.", path, node->get_class()));
		return Ref<AnimationRootNode>();
	}
	return node;
}

static AnimationTree *get_tree(HEMCPTools *p_tools, HEMCPOps::Call p_call, bool p_edit = true) {
	return Object::cast_to<AnimationTree>(HEMCPOps::get_node(p_tools, p_call, "path", "AnimationTree", p_edit));
}

// Finds the graph and what kind it is, for the operations that only work in one.
template <typename T>
static Ref<T> get_graph_as(HEMCPTools *p_tools, HEMCPOps::Call p_call) {
	AnimationTree *tree = get_tree(p_tools, p_call);
	const Ref<AnimationRootNode> graph = tree ? get_graph(p_call, tree) : Ref<AnimationRootNode>();
	if (graph.is_null() || !is_changeable(p_call, graph)) {
		return Ref<T>();
	}
	const Ref<T> result = graph;
	if (result.is_null()) {
		p_call->fail(vformat("That graph is a %s, and this needs a %s.", graph->get_class(), T::get_class_static()));
	}
	return result;
}

static Dictionary describe_graph(const Ref<AnimationNode> &p_node, int p_depth) {
	Dictionary result;
	result["class"] = p_node->get_class();
	Dictionary properties = HEMCPOps::describe(p_node.ptr());
	for (const char *name : { "min_space", "max_space", "snap" }) {
		// The inspector hides these ones.
		bool valid = false;
		const Variant value = p_node->get(name, &valid);
		if (valid) {
			properties[name] = HEMCPTools::to_json(value);
		}
	}
	result["properties"] = properties;
	if (p_depth <= 0) {
		return result;
	}
	const Ref<AnimationNodeBlendTree> blend_tree = p_node;
	const Ref<AnimationNodeStateMachine> machine = p_node;
	const Ref<AnimationNodeBlendSpace1D> space_1d = p_node;
	const Ref<AnimationNodeBlendSpace2D> space_2d = p_node;
	Dictionary nodes;
	Array connections;
	if (blend_tree.is_valid() || machine.is_valid()) {
		for (const Variant &item : Array(p_node->call("get_node_list"))) {
			const StringName name = item;
			const Ref<AnimationNode> child = p_node->call("get_node", name);
			Dictionary description = describe_graph(child, p_depth - 1);
			description["position"] = HEMCPTools::to_json(p_node->call("get_node_position", name));
			if (blend_tree.is_valid()) {
				Array inputs;
				for (int i = 0; i < child->get_input_count(); i++) {
					inputs.push_back(child->get_input_name(i));
				}
				description["inputs"] = inputs;
			}
			nodes[String(name)] = description;
		}
	}
	if (blend_tree.is_valid()) {
		LocalVector<AnimationNodeBlendTree::NodeConnection> list;
		blend_tree->get_node_connections(&list);
		for (const AnimationNodeBlendTree::NodeConnection &connection : list) {
			Dictionary item;
			item["from"] = String(connection.output_node);
			item["to"] = String(connection.input_node);
			item["input"] = connection.input_index;
			connections.push_back(item);
		}
		result["connections"] = connections;
	} else if (machine.is_valid()) {
		for (int i = 0; i < machine->get_transition_count(); i++) {
			Dictionary item;
			item["from"] = String(machine->get_transition_from(i));
			item["to"] = String(machine->get_transition_to(i));
			item["properties"] = HEMCPOps::describe(machine->get_transition(i).ptr());
			connections.push_back(item);
		}
		result["transitions"] = connections;
	} else if (space_1d.is_valid() || space_2d.is_valid()) {
		for (int i = 0; i < int(p_node->call("get_blend_point_count")); i++) {
			Dictionary description = describe_graph(p_node->call("get_blend_point_node", i), p_depth - 1);
			description["position"] = HEMCPTools::to_json(p_node->call("get_blend_point_position", i));
			nodes[String(p_node->call("get_blend_point_name", i))] = description;
		}
		result["points"] = nodes;
		if (space_2d.is_valid()) {
			Array triangles;
			for (int i = 0; i < space_2d->get_triangle_count(); i++) {
				triangles.push_back(Array{ space_2d->get_triangle_point(i, 0), space_2d->get_triangle_point(i, 1), space_2d->get_triangle_point(i, 2) });
			}
			result["triangles"] = triangles;
		}
		return result;
	}
	if (!nodes.is_empty()) {
		result["nodes"] = nodes;
	}
	return result;
}

// The setter of the engine has no limits, and hangs or crashes with a bad count.
static bool check_input_count(HEMCPOps::Call p_call, const Dictionary &p_properties) {
	const Variant count = p_properties.get("input_count", 0);
	if (!count.is_num() || double(count) < 0 || double(count) > 32) {
		p_call->fail("\"input_count\" goes from 0 to 32.");
		return false;
	}
	return true;
}

static Ref<AnimationNode> make_graph_node(HEMCPTools *p_tools, HEMCPOps::Call p_call) {
	String type = HEMCPOps::get_string(p_call, "class", "Animation");
	if (!type.begins_with("AnimationNode") && !type.begins_with("AnimationRootNode")) {
		type = "AnimationNode" + type;
	}
	Dictionary properties = Dictionary(p_call->arguments.get("properties", Dictionary())).duplicate();
	if (p_call->arguments.has("clip")) {
		properties["animation"] = p_call->arguments["clip"];
	}
	if (!check_input_count(p_call, properties)) {
		return Ref<AnimationNode>();
	}
	const Ref<Resource> node = HEMCPOps::create_resource(p_tools, p_call, type, Dictionary(), "AnimationNode");
	if (node.is_null()) {
		return Ref<AnimationNode>();
	}
	// Before the rest, since it creates the inputs.
	if (properties.has("input_count")) {
		node->set("input_count", properties["input_count"]);
		properties.erase("input_count");
	}
	return HEMCPOps::set_properties(p_tools, p_call, node.ptr(), properties) ? node : Ref<Resource>();
}

static int find_transition(HEMCPOps::Call p_call, const Ref<AnimationNodeStateMachine> &p_machine) {
	const String from = HEMCPOps::get_string(p_call, "from");
	const String to = HEMCPOps::get_string(p_call, "to");
	for (int i = 0; i < p_machine->get_transition_count(); i++) {
		if (String(p_machine->get_transition_from(i)) == from && String(p_machine->get_transition_to(i)) == to) {
			return i;
		}
	}
	p_call->fail(vformat("There is no transition from \"%s\" to \"%s\".", from, to));
	return -1;
}

static bool is_free_name(HEMCPOps::Call p_call, const String &p_name) {
	if (p_name.is_empty() || p_name.contains_char('/') || p_name.contains_char('.') || p_name.contains_char(':')) {
		p_call->fail(vformat("\"%s\" is not a valid name.", p_name));
		return false;
	}
	return true;
}

static int find_bus(HEMCPOps::Call p_call, const String &p_argument) {
	const int bus = AudioServer::get_singleton()->get_bus_index(HEMCPOps::get_string(p_call, p_argument));
	if (bus < 0) {
		p_call->fail(vformat("There is no bus \"%s\".", HEMCPOps::get_string(p_call, p_argument)));
	}
	return bus;
}

static Array describe_buses() {
	const AudioServer *audio = AudioServer::get_singleton();
	Array buses;
	for (int i = 0; i < audio->get_bus_count(); i++) {
		Dictionary bus;
		bus["name"] = audio->get_bus_name(i);
		bus["volume_db"] = audio->get_bus_volume_db(i);
		bus["send"] = String(audio->get_bus_send(i));
		bus["mute"] = audio->is_bus_mute(i);
		bus["solo"] = audio->is_bus_solo(i);
		bus["bypass_effects"] = audio->is_bus_bypassing_effects(i);
		Array effects;
		for (int j = 0; j < const_cast<AudioServer *>(audio)->get_bus_effect_count(i); j++) {
			const Ref<AudioEffect> effect = const_cast<AudioServer *>(audio)->get_bus_effect(i, j);
			Dictionary item;
			item["class"] = effect->get_class();
			item["enabled"] = audio->is_bus_effect_enabled(i, j);
			item["properties"] = HEMCPOps::describe(effect.ptr());
			effects.push_back(item);
		}
		bus["effects"] = effects;
		buses.push_back(bus);
	}
	return buses;
}

// The buses are changed first, and this makes the change permanent and lets it be undone.
static void finish_buses(HEMCPOps::Call p_call, const String &p_action, const Ref<AudioBusLayout> &p_before) {
	AudioServer *audio = AudioServer::get_singleton();
	const Ref<AudioBusLayout> after = audio->generate_bus_layout();
	const String path = ResourceUID::ensure_path(GLOBAL_GET("audio/buses/default_bus_layout"));
	Object *saver = CoreBind::ResourceSaver::get_singleton();
	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	undo_redo->create_action_for_history("MCP: " + p_action, EditorUndoRedoManager::GLOBAL_HISTORY);
	undo_redo->force_fixed_history();
	undo_redo->add_do_method(audio, "set_bus_layout", after);
	undo_redo->add_undo_method(audio, "set_bus_layout", p_before);
	if (path.begins_with("res://")) {
		undo_redo->add_do_method(saver, "save", after, path);
		undo_redo->add_undo_method(saver, "save", p_before, path);
	}
	undo_redo->commit_action();
	p_call->finish(describe_buses());
}

void HEMCPOps::start_preview(HEMCPTools *p_tools, AnimationPlayer *p_player, const Ref<Animation> &p_clip) {
	stop_preview(p_tools, p_player->get_instance_id());
	List<HEMCPTools::PreviewValue> &values = p_tools->previews[p_player->get_instance_id()];
	Node *root = p_player->get_node_or_null(p_player->get_root_node());
	for (int i = 0; root && i < p_clip->get_track_count(); i++) {
		Ref<Resource> resource;
		Vector<StringName> names;
		Node *node = root->get_node_and_resource(p_clip->track_get_path(i), resource, names);
		if (!node) {
			continue;
		}
		const auto add = [&](Object *p_object, const NodePath &p_property) {
			bool valid = false;
			const Variant value = p_object->get_indexed(p_property.get_subnames(), &valid);
			if (valid) {
				values.push_back({ p_object->get_instance_id(), p_property, value });
			}
		};
		const Animation::TrackType type = p_clip->track_get_type(i);
		if (type == Animation::TYPE_VALUE || type == Animation::TYPE_BEZIER) {
			if (!names.is_empty()) {
				add(resource.is_valid() ? (Object *)resource.ptr() : node, NodePath(Vector<StringName>(), { names[0] }, false));
			}
		} else if (type == Animation::TYPE_BLEND_SHAPE) {
			const Vector<StringName> track_names = p_clip->track_get_path(i).get_subnames();
			if (!track_names.is_empty()) {
				add(node, NodePath(Vector<StringName>(), { "blend_shapes/" + String(track_names[0]) }, false));
			}
		} else if (type == Animation::TYPE_POSITION_3D || type == Animation::TYPE_ROTATION_3D || type == Animation::TYPE_SCALE_3D) {
			const Skeleton3D *skeleton = Object::cast_to<Skeleton3D>(node);
			const Vector<StringName> track_names = p_clip->track_get_path(i).get_subnames();
			const int bone = skeleton && !track_names.is_empty() ? skeleton->find_bone(track_names[0]) : -1;
			if (bone >= 0) {
				for (const char *part : { "position", "rotation", "scale" }) {
					add(node, NodePath(Vector<StringName>(), { vformat("bones/%d/%s", bone, part) }, false));
				}
			} else {
				add(node, NodePath(Vector<StringName>(), { "transform" }, false));
			}
		}
	}
}

void HEMCPOps::stop_preview(HEMCPTools *p_tools, ObjectID p_player) {
	const List<HEMCPTools::PreviewValue> *values = p_tools->previews.getptr(p_player);
	if (!values) {
		return;
	}
	if (AnimationPlayer *player = ObjectDB::get_instance<AnimationPlayer>(p_player)) {
		player->stop(true);
	}
	for (const List<HEMCPTools::PreviewValue>::Element *E = values->back(); E; E = E->prev()) {
		if (Object *object = ObjectDB::get_instance(E->get().object)) {
			object->set_indexed(E->get().property.get_subnames(), E->get().value);
		}
	}
	p_tools->previews.erase(p_player);
}

void HEMCPOps::stop_previews(HEMCPTools *p_tools) {
	LocalVector<ObjectID> players;
	for (const KeyValue<ObjectID, List<HEMCPTools::PreviewValue>> &kv : p_tools->previews) {
		players.push_back(kv.key);
	}
	for (const ObjectID &player : players) {
		stop_preview(p_tools, player);
	}
}

void HEMCPOps::register_animation(HEMCPTools *p_tools) {
	const HEMCPTools::Access READ = HEMCPTools::ACCESS_READ_ONLY;
	const HEMCPTools::Access EDIT = HEMCPTools::ACCESS_FULL;

	p_tools->_add_group("animation", "Clips of an AnimationPlayer, given with \"path\". Clips are named clip, or library/clip. Targets are paths from the root of the scene.");
	p_tools->_add_operation("animation", "list", READ, "path:string!", "Libraries and clips of a player.", HE_MCP_OP {
		AnimationMixer *mixer = get_mixer(t, c, false);
		if (!mixer) {
			return;
		}
		Array libraries;
		LocalVector<StringName> names;
		mixer->get_animation_library_list(&names);
		for (const StringName &name : names) {
			const Ref<AnimationLibrary> library = mixer->get_animation_library(name);
			Dictionary clips;
			LocalVector<StringName> clip_names;
			library->get_animation_list(&clip_names);
			for (const StringName &clip : clip_names) {
				clips[String(clip)] = describe_clip(library->get_animation(clip), false);
			}
			Dictionary item;
			item["name"] = String(name);
			item["file"] = library->is_built_in() ? String() : library->get_path();
			item["clips"] = clips;
			libraries.push_back(item);
		}
		Dictionary result;
		result["libraries"] = libraries;
		if (const AnimationPlayer *player = Object::cast_to<AnimationPlayer>(mixer)) {
			result["autoplay"] = String(player->get_autoplay());
		}
		c->finish(result); });
	p_tools->_add_operation("animation", "get", READ, "path:string! clip:string!", "Tracks and keys of a clip.", HE_MCP_OP {
		AnimationMixer *mixer = get_mixer(t, c, false);
		const Ref<Animation> animation = mixer ? get_clip(c, mixer) : Ref<Animation>();
		if (animation.is_valid()) {
			c->finish(describe_clip(animation, true));
		} });
	p_tools->_add_operation("animation", "create", EDIT, "path:string! clip:string! length:number loop:string tracks:objects tweens:objects overwrite:boolean", "Creates a clip, with its tracks as in track_add, or with tweens {target, property, from, to, duration, delay, ease}. loop: none, linear or pingpong.", HE_MCP_OP {
		AnimationMixer *mixer = get_mixer(t, c);
		int loop = 0;
		if (!mixer || !get_choice(c, "loop", get_loop_modes(), loop, 0)) {
			return;
		}
		Ref<Animation> animation;
		animation.instantiate();
		animation->set_length(0.001);
		Array tracks = Array(c->arguments.get("tracks", Array())).duplicate();
		for (const Variant &item : Array(c->arguments.get("tweens", Array()))) {
			const Dictionary tween = item;
			const double delay = tween.get("delay", 0.0);
			const double duration = tween.get("duration", 0.5);
			tracks.push_back(make_keys_track(tween.get("target", String()), tween.get("property", String()), { { delay, tween.get("from", Variant()) }, { delay + MAX(duration, 0.001), tween.get("to", Variant()) } }, tween.get("ease", 1.0)));
		}
		for (const Variant &track : tracks) {
			if (!make_track(t, c, mixer, animation, track)) {
				return;
			}
		}
		const double length = c->arguments.get("length", tracks.is_empty() ? 1.0 : double(animation->get_length()));
		if (length <= 0) {
			c->fail("\"length\" must be greater than 0.");
			return;
		}
		animation->set_length(length);
		animation->set_loop_mode(Animation::LoopMode(loop));
		store_clip(c, mixer, animation); });
	p_tools->_add_operation("animation", "track_add", EDIT, "path:string! clip:string! target:string! property:string kind:string keys:objects! interpolation:string update:string", "Adds a track to a clip. kind: value by default, bezier, method, audio, position_3d, rotation_3d in degrees, scale_3d, blend_shape or animation. Keys have a time and: value and ease; value, in and out for bezier; method and arguments; stream, start_offset and end_offset for audio; clip for animation. Properties can be nested, such as material_override:albedo_color.", HE_MCP_OP {
		AnimationMixer *mixer = get_mixer(t, c);
		const Ref<Animation> animation = mixer ? get_clip(c, mixer) : Ref<Animation>();
		if (animation.is_null() || !is_changeable(c, animation)) {
			return;
		}
		Dictionary spec = c->arguments.duplicate();
		spec.erase("path");
		spec.erase("clip");
		const Ref<Animation> changed = animation->duplicate();
		if (!make_track(t, c, mixer, changed, spec)) {
			return;
		}
		EditorUndoRedoManager *undo_redo = begin("Add Track");
		change_resource(undo_redo, animation, changed);
		undo_redo->commit_action();
		c->finish(describe_clip(animation, true)); });
	p_tools->_add_operation("animation", "track_remove", EDIT, "path:string! clip:string! index:integer!", "Removes a track of a clip.", HE_MCP_OP {
		AnimationMixer *mixer = get_mixer(t, c);
		const Ref<Animation> animation = mixer ? get_clip(c, mixer) : Ref<Animation>();
		const int index = c->arguments["index"];
		if (animation.is_null() || !is_changeable(c, animation)) {
			return;
		}
		if (index < 0 || index >= animation->get_track_count()) {
			c->fail("There is no track with that index.");
			return;
		}
		const Ref<Animation> changed = animation->duplicate();
		changed->remove_track(index);
		EditorUndoRedoManager *undo_redo = begin("Remove Track");
		change_resource(undo_redo, animation, changed);
		undo_redo->commit_action();
		c->finish(describe_clip(animation, true)); });
	p_tools->_add_operation("animation", "set", EDIT, "path:string! clip:string! length:number loop:string", "Changes the length and the loop of a clip.", HE_MCP_OP {
		AnimationMixer *mixer = get_mixer(t, c);
		const Ref<Animation> animation = mixer ? get_clip(c, mixer) : Ref<Animation>();
		int loop = 0;
		if (animation.is_null() || !is_changeable(c, animation) || !get_choice(c, "loop", get_loop_modes(), loop, animation->get_loop_mode())) {
			return;
		}
		EditorUndoRedoManager *undo_redo = begin("Change Clip");
		add_changes(undo_redo, animation.ptr(), { { "length", MAX(0.001, double(c->arguments.get("length", animation->get_length()))) }, { "loop_mode", loop } });
		undo_redo->commit_action();
		c->finish(describe_clip(animation, false)); });
	p_tools->_add_operation("animation", "delete", EDIT, "path:string! clip:string!", "Removes a clip.", HE_MCP_OP {
		AnimationMixer *mixer = get_mixer(t, c);
		const Ref<Animation> animation = mixer ? get_clip(c, mixer) : Ref<Animation>();
		if (animation.is_null()) {
			return;
		}
		const String clip = get_string(c, "clip");
		const Ref<AnimationLibrary> library = mixer->get_animation_library(clip.contains_char('/') ? clip.get_slicec('/', 0) : String());
		const StringName name = clip.contains_char('/') ? clip.get_slicec('/', 1) : clip;
		if (!is_changeable(c, library)) {
			return;
		}
		EditorUndoRedoManager *undo_redo = begin("Remove Clip");
		undo_redo->add_do_method(library.ptr(), "remove_animation", name);
		undo_redo->add_undo_method(library.ptr(), "add_animation", name, animation);
		AnimationPlayer *player = Object::cast_to<AnimationPlayer>(mixer);
		if (player && String(player->get_autoplay()) == clip) {
			undo_redo->add_do_property(player, "autoplay", String());
			undo_redo->add_undo_property(player, "autoplay", player->get_autoplay());
		}
		undo_redo->commit_action();
		c->finish("Clip removed."); });
	p_tools->_add_operation("animation", "validate", READ, "path:string! clip:string!", "Tracks of a clip whose node, property or method doesn't exist.", HE_MCP_OP {
		AnimationMixer *mixer = get_mixer(t, c, false);
		const Ref<Animation> animation = mixer ? get_clip(c, mixer) : Ref<Animation>();
		if (animation.is_null()) {
			return;
		}
		Node *track_root = get_track_root(mixer);
		Array problems;
		for (int i = 0; i < animation->get_track_count(); i++) {
			const NodePath path = animation->track_get_path(i);
			Node *node = track_root ? track_root->get_node_or_null(NodePath(path.get_names(), Vector<StringName>(), false)) : nullptr;
			String problem;
			if (!node) {
				problem = "The node doesn't exist.";
			} else if (animation->track_get_type(i) == Animation::TYPE_VALUE || animation->track_get_type(i) == Animation::TYPE_BEZIER) {
				bool valid = false;
				node->get_indexed(path.get_subnames(), &valid);
				if (!valid) {
					problem = vformat("%s has no such property.", node->get_class());
				}
			} else if (animation->track_get_type(i) == Animation::TYPE_METHOD) {
				const Ref<Script> script = node->get_script();
				for (int j = 0; j < animation->track_get_key_count(i); j++) {
					const StringName method = animation->method_track_get_name(i, j);
					if (!node->has_method(method) && (script.is_null() || !script->has_method(method))) {
						problem = vformat("%s has no method \"%s\".", node->get_class(), method);
					}
				}
			}
			if (!problem.is_empty()) {
				Dictionary item;
				item["index"] = i;
				item["path"] = String(path);
				item["problem"] = problem;
				problems.push_back(item);
			}
		}
		Dictionary result;
		result["valid"] = problems.is_empty();
		result["problems"] = problems;
		c->finish(result); });
	p_tools->_add_operation("animation", "preset", EDIT, "path:string! preset:string! target:string! clip:string mode:string direction:string distance:number duration:number intensity:number frequency:number seed:integer from:number to:number overwrite:boolean", "Creates a ready clip: fade and slide with mode in or out, slide with a direction (left, right, up, down) and a distance, shake with intensity, frequency and seed, or pulse with the scales from and to.", HE_MCP_OP {
		AnimationMixer *mixer = get_mixer(t, c);
		int preset = 0;
		int mode = 0;
		if (!mixer || !get_choice(c, "preset", { "fade", "slide", "shake", "pulse" }, preset) || !get_choice(c, "mode", { "in", "out" }, mode, 0)) {
			return;
		}
		const String target_path = get_string(c, "target");
		Node *target = get_node(t, c, "target", StringName(), false);
		if (!target) {
			return;
		}
		const bool is_3d = target->is_class("Node3D");
		if (!is_3d && !target->is_class("CanvasItem")) {
			c->fail("The target must be a CanvasItem or a Node3D.");
			return;
		}
		static const double durations[] = { 0.5, 0.4, 0.3, 0.4 };
		const double duration = MAX(0.01, double(c->arguments.get("duration", durations[preset])));
		static const char *names[] = { "fade", "slide", "shake", "pulse" };
		if (!c->arguments.has("clip")) {
			c->arguments["clip"] = String(names[preset]) + (preset < 2 ? (mode == 0 ? "_in" : "_out") : "");
		}
		Dictionary track;
		if (preset == 0) {
			String property = "modulate:a";
			if (is_3d) {
				if (!target->is_class("GeometryInstance3D")) {
					c->fail("Only visible 3D nodes can fade.");
					return;
				}
				property = "transparency";
			}
			const double visible = is_3d ? 0.0 : 1.0;
			track = make_keys_track(target_path, property, { { 0.0, mode == 0 ? 1.0 - visible : visible }, { duration, mode == 0 ? visible : 1.0 - visible } });
		} else if (preset == 3) {
			const Variant scale = target->get("scale");
			const double from = c->arguments.get("from", 1.0);
			const double to = c->arguments.get("to", 1.1);
			const auto scaled = [&](double p_factor) { return is_3d ? Variant(Vector3(scale) * p_factor) : Variant(Vector2(scale) * p_factor); };
			track = make_keys_track(target_path, "scale", { { 0.0, scaled(from) }, { duration / 2, scaled(to) }, { duration, scaled(from) } });
		} else {
			const Variant position = target->get("position");
			const auto moved = [&](const Vector2 &p_offset) { return is_3d ? Variant(Vector3(position) + Vector3(p_offset.x, -p_offset.y, 0)) : Variant(Vector2(position) + p_offset); };
			if (preset == 1) {
				int direction = 0;
				if (!get_choice(c, "direction", { "left", "right", "up", "down" }, direction, 0)) {
					return;
				}
				static const Vector2 directions[] = { Vector2(-1, 0), Vector2(1, 0), Vector2(0, -1), Vector2(0, 1) };
				const Variant away = moved(directions[direction] * real_t(double(c->arguments.get("distance", is_3d ? 2.0 : 200.0))));
				track = make_keys_track(target_path, "position", { { 0.0, mode == 0 ? away : position }, { duration, mode == 0 ? position : away } }, mode == 0 ? 0.4 : 2.0);
			} else {
				const double intensity = c->arguments.get("intensity", is_3d ? 0.1 : 8.0);
				const int count = CLAMP(int(duration * double(c->arguments.get("frequency", 30.0))), 2, 1000);
				RandomNumberGenerator random;
				random.set_seed(uint64_t(int64_t(c->arguments.get("seed", 0))));
				Vector<Pair<double, Variant>> keys = { { 0.0, position } };
				for (int i = 1; i < count; i++) {
					const real_t strength = intensity * (1.0 - double(i) / count);
					keys.push_back({ duration * i / count, moved(Vector2(random.randf_range(-1, 1), random.randf_range(-1, 1)) * strength) });
				}
				keys.push_back({ duration, position });
				track = make_keys_track(target_path, "position", keys);
			}
		}
		Ref<Animation> animation;
		animation.instantiate();
		animation->set_length(duration);
		if (make_track(t, c, mixer, animation, track)) {
			store_clip(c, mixer, animation);
		} });
	p_tools->_add_operation("animation", "autoplay", EDIT, "path:string! clip:string", "Clip that plays when the scene starts, or none.", HE_MCP_OP {
		AnimationPlayer *player = Object::cast_to<AnimationPlayer>(get_node(t, c, "path", "AnimationPlayer"));
		const String clip = get_string(c, "clip");
		if (!player || (!clip.is_empty() && get_clip(c, player).is_null())) {
			return;
		}
		EditorUndoRedoManager *undo_redo = begin("Set Autoplay");
		undo_redo->add_do_method(player, "set_autoplay", clip);
		undo_redo->add_undo_method(player, "set_autoplay", player->get_autoplay());
		undo_redo->commit_action();
		c->finish(clip.is_empty() ? String("Nothing plays at the start.") : vformat("\"%s\" plays at the start.", clip)); });
	p_tools->_add_operation("animation", "play", EDIT, "path:string! clip:string!", "Plays a clip in the editor. Use stop to put the scene back.", HE_MCP_OP {
		AnimationPlayer *player = Object::cast_to<AnimationPlayer>(get_node(t, c, "path", "AnimationPlayer"));
		if (!player || get_clip(c, player).is_null()) {
			return;
		}
		// Playing is not an edit, so what the clip changes is put back afterwards.
		start_preview(t, player, get_clip(c, player));
		player->play(get_string(c, "clip"));
		c->finish("Playing."); });
	p_tools->_add_operation("animation", "stop", EDIT, "path:string!", "Stops the clip that plays in the editor.", HE_MCP_OP {
		AnimationPlayer *player = Object::cast_to<AnimationPlayer>(get_node(t, c, "path", "AnimationPlayer"));
		if (!player) {
			return;
		}
		player->stop();
		stop_preview(t, player->get_instance_id());
		c->finish("Stopped."); });
	p_tools->_add_operation("animation", "library_add", EDIT, "path:string! file:string! name:string", "Adds a saved AnimationLibrary to a player, as the default one without a name.", HE_MCP_OP {
		AnimationMixer *mixer = get_mixer(t, c);
		const Ref<AnimationLibrary> library = mixer ? load_resource(t, c, get_string(c, "file"), "AnimationLibrary") : Ref<Resource>();
		const String name = get_string(c, "name");
		if (library.is_null()) {
			return;
		}
		if (mixer->has_animation_library(name) || !AnimationLibrary::is_valid_library_name(name)) {
			c->fail(vformat("The player already has a library \"%s\", or the name is not valid.", name));
			return;
		}
		EditorUndoRedoManager *undo_redo = begin("Add Library");
		undo_redo->add_do_method(mixer, "add_animation_library", name, library);
		undo_redo->add_undo_method(mixer, "remove_animation_library", name);
		undo_redo->commit_action();
		c->finish("Library added."); });
	p_tools->_add_operation("animation", "library_remove", EDIT, "path:string! name:string", "Takes a library out of a player.", HE_MCP_OP {
		AnimationMixer *mixer = get_mixer(t, c);
		const String name = get_string(c, "name");
		if (!mixer) {
			return;
		}
		if (!mixer->has_animation_library(name)) {
			c->fail(vformat("The player has no library \"%s\".", name));
			return;
		}
		EditorUndoRedoManager *undo_redo = begin("Remove Library");
		undo_redo->add_do_method(mixer, "remove_animation_library", name);
		undo_redo->add_undo_method(mixer, "add_animation_library", name, mixer->get_animation_library(name));
		undo_redo->commit_action();
		c->finish("Library removed."); });

	p_tools->_add_group("animation_tree", "Graphs of an AnimationTree, given with \"path\". \"graph\" selects a graph inside the first one, such as Locomotion/Run. Parameters are changed with node_set, such as parameters/Blend/blend_amount.");
	p_tools->_add_operation("animation_tree", "create", EDIT, "player:string! type:string parent:string name:string", "Adds an inactive AnimationTree for a player. type: state_machine, blend_tree, blend_space_1d or blend_space_2d.", HE_MCP_OP {
		if (!c->arguments.has("parent")) {
			c->arguments["parent"] = ".";
		}
		int type = 0;
		Node *parent = get_node(t, c, "parent");
		Node *player = parent ? get_node(t, c, "player", "AnimationPlayer", false) : nullptr;
		if (!player || !get_choice(c, "type", { "state_machine", "blend_tree", "blend_space_1d", "blend_space_2d" }, type, 0)) {
			return;
		}
		static const char *classes[] = { "AnimationNodeStateMachine", "AnimationNodeBlendTree", "AnimationNodeBlendSpace1D", "AnimationNodeBlendSpace2D" };
		AnimationTree *tree = memnew(AnimationTree);
		tree->set_active(false);
		tree->set_root_animation_node(Ref<AnimationRootNode>(Object::cast_to<AnimationRootNode>(ClassDB::instantiate(classes[type]))));
		const String name = get_string(c, "name").validate_node_name();
		tree->set_name(name.is_empty() ? "AnimationTree" : name);
		EditorUndoRedoManager *undo_redo = begin("Add AnimationTree");
		add_node(undo_redo, parent, tree);
		undo_redo->commit_action();
		tree->set_animation_player(tree->get_path_to(player));
		finish_node(t, c, tree); });
	p_tools->_add_operation("animation_tree", "get", READ, "path:string! graph:string depth:integer", "Nodes, connections, points and transitions of a graph, and the parameters of the tree.", HE_MCP_OP {
		AnimationTree *tree = get_tree(t, c, false);
		const Ref<AnimationRootNode> graph = tree ? get_graph(c, tree) : Ref<AnimationRootNode>();
		if (graph.is_null()) {
			return;
		}
		Dictionary result = describe_graph(graph, CLAMP(int(c->arguments.get("depth", 3)), 1, 8));
		Dictionary parameters;
		List<PropertyInfo> list;
		tree->get_property_list(&list);
		for (const PropertyInfo &info : list) {
			if (info.name.begins_with("parameters/")) {
				parameters[info.name] = to_json(tree->get(info.name));
			}
		}
		result["parameters"] = parameters;
		result["active"] = tree->is_active();
		c->finish(result); });
	p_tools->_add_operation("animation_tree", "node_add", EDIT, "path:string! graph:string name:string! class:string clip:string properties:object position:any", "Adds a node to a state machine or a blend tree. class: Animation by default, BlendTree, StateMachine, BlendSpace1D, Blend2, OneShot, TimeScale, Transition and others.", HE_MCP_OP {
		AnimationTree *tree = get_tree(t, c);
		const Ref<AnimationRootNode> graph = tree ? get_graph(c, tree) : Ref<AnimationRootNode>();
		const String name = get_string(c, "name");
		if (graph.is_null() || !is_changeable(c, graph) || !is_free_name(c, name)) {
			return;
		}
		const bool is_machine = graph->is_class("AnimationNodeStateMachine");
		if (!is_machine && !graph->is_class("AnimationNodeBlendTree")) {
			c->fail("Blend spaces have points, use point_add.");
			return;
		}
		if (bool(graph->call("has_node", name))) {
			c->fail(vformat("There is already a node \"%s\".", name));
			return;
		}
		const Ref<AnimationNode> node = make_graph_node(t, c);
		if (node.is_null()) {
			return;
		}
		if (is_machine && !Object::cast_to<AnimationRootNode>(node.ptr())) {
			c->fail(vformat("%s can't be in a state machine.", node->get_class()));
			return;
		}
		Variant position = Vector2(Array(graph->call("get_node_list")).size() * 200, 100);
		if (c->arguments.has("position") && !convert(t, c, "position", Variant::VECTOR2, c->arguments["position"], position)) {
			return;
		}
		EditorUndoRedoManager *undo_redo = begin(vformat("Add %s", name));
		undo_redo->add_do_method(graph.ptr(), "add_node", name, node, position);
		undo_redo->add_undo_method(graph.ptr(), "remove_node", name);
		undo_redo->commit_action();
		c->finish(describe_graph(graph, 1)); });
	p_tools->_add_operation("animation_tree", "node_remove", EDIT, "path:string! graph:string name:string!", "Removes a node and its connections.", HE_MCP_OP {
		AnimationTree *tree = get_tree(t, c);
		const Ref<AnimationRootNode> graph = tree ? get_graph(c, tree) : Ref<AnimationRootNode>();
		const StringName name = get_string(c, "name");
		if (graph.is_null() || !is_changeable(c, graph)) {
			return;
		}
		const Ref<AnimationNodeBlendTree> blend_tree = graph;
		const Ref<AnimationNodeStateMachine> machine = graph;
		if ((blend_tree.is_null() && machine.is_null()) || !bool(graph->call("has_node", name)) || String(name) == "output" || String(name) == "Start" || String(name) == "End") {
			c->fail(vformat("There is no node \"%s\" that can be removed.", name));
			return;
		}
		EditorUndoRedoManager *undo_redo = begin(vformat("Remove %s", name));
		undo_redo->add_do_method(graph.ptr(), "remove_node", name);
		undo_redo->add_undo_method(graph.ptr(), "add_node", name, graph->call("get_node", name), graph->call("get_node_position", name));
		if (blend_tree.is_valid()) {
			LocalVector<AnimationNodeBlendTree::NodeConnection> connections;
			blend_tree->get_node_connections(&connections);
			for (const AnimationNodeBlendTree::NodeConnection &connection : connections) {
				if (connection.input_node == name || connection.output_node == name) {
					undo_redo->add_undo_method(graph.ptr(), "connect_node", connection.input_node, connection.input_index, connection.output_node);
				}
			}
		} else {
			for (int i = 0; i < machine->get_transition_count(); i++) {
				if (machine->get_transition_from(i) == name || machine->get_transition_to(i) == name) {
					undo_redo->add_undo_method(graph.ptr(), "add_transition", machine->get_transition_from(i), machine->get_transition_to(i), machine->get_transition(i));
				}
			}
		}
		undo_redo->commit_action();
		c->finish(describe_graph(graph, 1)); });
	p_tools->_add_operation("animation_tree", "node_set", EDIT, "path:string! graph:string! properties:object!", "Changes properties of the node or point that \"graph\" selects, such as animation, fadein_time or min_space.", HE_MCP_OP {
		AnimationTree *tree = get_tree(t, c);
		if (!tree) {
			return;
		}
		const String path = get_string(c, "graph");
		Ref<AnimationNode> node;
		if (path.is_empty()) {
			node = tree->get_root_animation_node();
		} else {
			c->arguments["graph"] = path.contains_char('/') ? path.get_base_dir() : String();
			const Ref<AnimationRootNode> graph = get_graph(c, tree);
			const String name = path.get_file();
			if (graph.is_null()) {
				return;
			}
			if (graph->has_method("has_node")) {
				if (bool(graph->call("has_node", name))) {
					node = graph->call("get_node", name);
				}
			} else if (graph->has_method("find_blend_point_by_name")) {
				const int point = graph->call("find_blend_point_by_name", name);
				if (point >= 0) {
					node = graph->call("get_blend_point_node", point);
				}
			}
		}
		if (node.is_null()) {
			c->fail(vformat("There is no \"%s\".", path));
			return;
		}
		if (is_changeable(c, node) && check_input_count(c, c->arguments["properties"]) && change(t, c, node.ptr(), c->arguments["properties"], "Change Animation Node")) {
			c->finish(describe_graph(node, 1));
		} });
	p_tools->_add_operation("animation_tree", "connect", EDIT, "path:string! graph:string from:string! to:string! input:integer", "Connects a node to an input of another one in a blend tree. The last node is \"output\".", HE_MCP_OP {
		const Ref<AnimationNodeBlendTree> graph = get_graph_as<AnimationNodeBlendTree>(t, c);
		if (graph.is_null()) {
			return;
		}
		const String from = get_string(c, "from");
		const String to = get_string(c, "to");
		const int input = c->arguments.get("input", 0);
		static const char *errors[] = { "", "The \"to\" node doesn't exist.", "It has no input with that number.", "The \"from\" node doesn't exist.", "A node can't be connected to itself.", "That input, or the output of that node, is already connected." };
		const int error = graph->can_connect_node(to, input, from);
		if (error != 0) {
			c->fail(errors[CLAMP(error, 0, 5)]);
			return;
		}
		EditorUndoRedoManager *undo_redo = begin("Connect Nodes");
		undo_redo->add_do_method(graph.ptr(), "connect_node", to, input, from);
		undo_redo->add_undo_method(graph.ptr(), "disconnect_node", to, input);
		undo_redo->commit_action();
		c->finish(describe_graph(graph, 1)); });
	p_tools->_add_operation("animation_tree", "disconnect", EDIT, "path:string! graph:string to:string! input:integer", "Disconnects an input in a blend tree.", HE_MCP_OP {
		const Ref<AnimationNodeBlendTree> graph = get_graph_as<AnimationNodeBlendTree>(t, c);
		if (graph.is_null()) {
			return;
		}
		LocalVector<AnimationNodeBlendTree::NodeConnection> connections;
		graph->get_node_connections(&connections);
		const int input = c->arguments.get("input", 0);
		for (const AnimationNodeBlendTree::NodeConnection &connection : connections) {
			if (String(connection.input_node) == get_string(c, "to") && connection.input_index == input) {
				EditorUndoRedoManager *undo_redo = begin("Disconnect Nodes");
				undo_redo->add_do_method(graph.ptr(), "disconnect_node", connection.input_node, input);
				undo_redo->add_undo_method(graph.ptr(), "connect_node", connection.input_node, input, connection.output_node);
				undo_redo->commit_action();
				c->finish(describe_graph(graph, 1));
				return;
			}
		}
		c->fail("That input is not connected."); });
	p_tools->_add_operation("animation_tree", "point_add", EDIT, "path:string! graph:string name:string! position:any! class:string clip:string properties:object", "Adds a point to a blend space. position: a number in 1D, {x, y} in 2D.", HE_MCP_OP {
		AnimationTree *tree = get_tree(t, c);
		const Ref<AnimationRootNode> graph = tree ? get_graph(c, tree) : Ref<AnimationRootNode>();
		const String name = get_string(c, "name");
		if (graph.is_null() || !is_changeable(c, graph) || !is_free_name(c, name)) {
			return;
		}
		const bool is_1d = graph->is_class("AnimationNodeBlendSpace1D");
		if (!is_1d && !graph->is_class("AnimationNodeBlendSpace2D")) {
			c->fail("That graph is not a blend space.");
			return;
		}
		if (int(graph->call("find_blend_point_by_name", name)) >= 0 || int(graph->call("get_blend_point_count")) >= 64) {
			c->fail("There is already a point with that name, or there are too many.");
			return;
		}
		Variant position;
		if (!convert(t, c, "position", is_1d ? Variant::FLOAT : Variant::VECTOR2, c->arguments["position"], position)) {
			return;
		}
		const Ref<AnimationNode> node = make_graph_node(t, c);
		if (node.is_null()) {
			return;
		}
		if (!Object::cast_to<AnimationRootNode>(node.ptr())) {
			c->fail(vformat("%s can't be in a blend space.", node->get_class()));
			return;
		}
		EditorUndoRedoManager *undo_redo = begin(vformat("Add Point %s", name));
		undo_redo->add_do_method(graph.ptr(), "add_blend_point", node, position, -1, name);
		undo_redo->add_undo_method(graph.ptr(), "remove_blend_point", graph->call("get_blend_point_count"));
		undo_redo->commit_action();
		c->finish(describe_graph(graph, 1)); });
	p_tools->_add_operation("animation_tree", "point_move", EDIT, "path:string! graph:string name:string! position:any!", "Moves a point of a blend space.", HE_MCP_OP {
		AnimationTree *tree = get_tree(t, c);
		const Ref<AnimationRootNode> graph = tree ? get_graph(c, tree) : Ref<AnimationRootNode>();
		if (graph.is_null() || !is_changeable(c, graph)) {
			return;
		}
		const int point = graph->has_method("find_blend_point_by_name") ? int(graph->call("find_blend_point_by_name", get_string(c, "name"))) : -1;
		if (point < 0) {
			c->fail("There is no point with that name.");
			return;
		}
		Variant position;
		if (!convert(t, c, "position", graph->is_class("AnimationNodeBlendSpace1D") ? Variant::FLOAT : Variant::VECTOR2, c->arguments["position"], position)) {
			return;
		}
		EditorUndoRedoManager *undo_redo = begin("Move Point");
		undo_redo->add_do_method(graph.ptr(), "set_blend_point_position", point, position);
		undo_redo->add_undo_method(graph.ptr(), "set_blend_point_position", point, graph->call("get_blend_point_position", point));
		undo_redo->commit_action();
		c->finish(describe_graph(graph, 1)); });
	p_tools->_add_operation("animation_tree", "point_remove", EDIT, "path:string! graph:string name:string!", "Removes a point of a blend space.", HE_MCP_OP {
		AnimationTree *tree = get_tree(t, c);
		const Ref<AnimationRootNode> graph = tree ? get_graph(c, tree) : Ref<AnimationRootNode>();
		if (graph.is_null() || !is_changeable(c, graph)) {
			return;
		}
		const int point = graph->has_method("find_blend_point_by_name") ? int(graph->call("find_blend_point_by_name", get_string(c, "name"))) : -1;
		if (point < 0) {
			c->fail("There is no point with that name.");
			return;
		}
		EditorUndoRedoManager *undo_redo = begin("Remove Point");
		undo_redo->add_do_method(graph.ptr(), "remove_blend_point", point);
		undo_redo->add_undo_method(graph.ptr(), "add_blend_point", graph->call("get_blend_point_node", point), graph->call("get_blend_point_position", point), point, get_string(c, "name"));
		if (graph->is_class("AnimationNodeBlendSpace2D") && !bool(graph->get("auto_triangles"))) {
			undo_redo->add_undo_method(graph.ptr(), "_set_triangles", graph->call("_get_triangles"));
		}
		undo_redo->commit_action();
		c->finish(describe_graph(graph, 1)); });
	p_tools->_add_operation("animation_tree", "transition_add", EDIT, "path:string! graph:string from:string! to:string! properties:object", "Adds a transition between states. The first and last states are Start and End. Properties: xfade_time, switch_mode, advance_mode, advance_condition, advance_expression.", HE_MCP_OP {
		const Ref<AnimationNodeStateMachine> machine = get_graph_as<AnimationNodeStateMachine>(t, c);
		const String from = get_string(c, "from");
		const String to = get_string(c, "to");
		if (machine.is_null()) {
			return;
		}
		if (!machine->has_node(from) || !machine->has_node(to) || machine->has_transition(from, to) || from == "End" || to == "Start") {
			c->fail("One of the states doesn't exist, the transition already exists or it is not possible.");
			return;
		}
		Ref<AnimationNodeStateMachineTransition> transition;
		transition.instantiate();
		if (!set_properties(t, c, transition.ptr(), c->arguments.get("properties", Dictionary()))) {
			return;
		}
		EditorUndoRedoManager *undo_redo = begin("Add Transition");
		undo_redo->add_do_method(machine.ptr(), "add_transition", from, to, transition);
		undo_redo->add_undo_method(machine.ptr(), "remove_transition", from, to);
		undo_redo->commit_action();
		c->finish(describe_graph(machine, 1)); });
	p_tools->_add_operation("animation_tree", "transition_set", EDIT, "path:string! graph:string from:string! to:string! properties:object!", "Changes a transition.", HE_MCP_OP {
		const Ref<AnimationNodeStateMachine> machine = get_graph_as<AnimationNodeStateMachine>(t, c);
		const int index = machine.is_valid() ? find_transition(c, machine) : -1;
		if (index >= 0 && change(t, c, machine->get_transition(index).ptr(), c->arguments["properties"], "Change Transition")) {
			c->finish(describe_graph(machine, 1));
		} });
	p_tools->_add_operation("animation_tree", "transition_remove", EDIT, "path:string! graph:string from:string! to:string!", "Removes a transition.", HE_MCP_OP {
		const Ref<AnimationNodeStateMachine> machine = get_graph_as<AnimationNodeStateMachine>(t, c);
		const int index = machine.is_valid() ? find_transition(c, machine) : -1;
		if (index < 0) {
			return;
		}
		const String from = get_string(c, "from");
		const String to = get_string(c, "to");
		EditorUndoRedoManager *undo_redo = begin("Remove Transition");
		undo_redo->add_do_method(machine.ptr(), "remove_transition", from, to);
		undo_redo->add_undo_method(machine.ptr(), "add_transition", from, to, machine->get_transition(index));
		undo_redo->commit_action();
		c->finish(describe_graph(machine, 1)); });

	p_tools->_add_group("audio", "Sound buses, effects and previews. AudioStreamPlayer nodes are added and changed with node_add and node_set.");
	p_tools->_add_operation("audio", "streams", READ, "folder:string", "Sounds of the project with their length in seconds.", HE_MCP_OP {
		Array streams;
		Vector<EditorFileSystemDirectory *> pending = { EditorFileSystem::get_singleton()->get_filesystem() };
		const String folder = get_string(c, "folder", "res://");
		while (!pending.is_empty()) {
			EditorFileSystemDirectory *dir = pending[pending.size() - 1];
			pending.remove_at(pending.size() - 1);
			for (int i = 0; i < dir->get_subdir_count(); i++) {
				pending.push_back(dir->get_subdir(i));
			}
			for (int i = 0; i < dir->get_file_count(); i++) {
				if (!dir->get_file_path(i).begins_with(folder) || !ClassDB::is_parent_class(dir->get_file_type(i), "AudioStream")) {
					continue;
				}
				Dictionary item;
				item["path"] = dir->get_file_path(i);
				item["class"] = String(dir->get_file_type(i));
				const Ref<AudioStream> stream = ResourceLoader::load(dir->get_file_path(i));
				if (stream.is_valid()) {
					item["seconds"] = stream->get_length();
				}
				streams.push_back(item);
			}
		}
		c->finish(streams); });
	p_tools->_add_operation("audio", "play", EDIT, "path:string! from:number", "Plays an AudioStreamPlayer in the editor.", HE_MCP_OP {
		Node *player = get_node(t, c, "path", StringName(), false);
		if (!player) {
			return;
		}
		if (!player->has_method("get_stream_playback") || Ref<AudioStream>(player->get("stream")).is_null()) {
			c->fail("The node is not an AudioStreamPlayer with a stream.");
			return;
		}
		player->call("play", c->arguments.get("from", 0.0));
		c->finish("Playing."); });
	p_tools->_add_operation("audio", "stop", EDIT, "path:string!", "Stops an AudioStreamPlayer.", HE_MCP_OP {
		Node *player = get_node(t, c, "path", StringName(), false);
		if (player && player->has_method("get_stream_playback")) {
			player->call("stop");
			c->finish("Stopped.");
		} else if (player) {
			c->fail("The node is not an AudioStreamPlayer.");
		} });
	p_tools->_add_operation("audio", "buses", READ, "", "Buses with their effects.", HE_MCP_OP { c->finish(describe_buses()); });
	p_tools->_add_operation("audio", "bus_add", EDIT, "name:string! index:integer send:string", "Adds a bus.", HE_MCP_OP {
		AudioServer *audio = AudioServer::get_singleton();
		const String name = get_string(c, "name");
		if (name.is_empty() || audio->get_bus_index(name) >= 0) {
			c->fail(vformat("There is already a bus \"%s\".", name));
			return;
		}
		const int index = c->arguments.get("index", -1);
		if (index == 0 || index > audio->get_bus_count() || (c->arguments.has("send") && find_bus(c, "send") < 0)) {
			if (!c->failed) {
				c->fail("That position is not possible. Master is always the first.");
			}
			return;
		}
		const Ref<AudioBusLayout> before = audio->generate_bus_layout();
		audio->add_bus(index);
		const int bus = index < 0 ? audio->get_bus_count() - 1 : index;
		audio->set_bus_name(bus, name);
		audio->set_bus_send(bus, get_string(c, "send", "Master"));
		finish_buses(c, "Add Bus", before); });
	p_tools->_add_operation("audio", "bus_remove", EDIT, "name:string!", "Removes a bus. The buses that send to it send to Master.", HE_MCP_OP {
		AudioServer *audio = AudioServer::get_singleton();
		const int bus = find_bus(c, "name");
		if (bus < 0) {
			return;
		}
		if (bus == 0) {
			c->fail("Master can't be removed.");
			return;
		}
		const Ref<AudioBusLayout> before = audio->generate_bus_layout();
		for (int i = 1; i < audio->get_bus_count(); i++) {
			if (audio->get_bus_send(i) == StringName(audio->get_bus_name(bus))) {
				audio->set_bus_send(i, "Master");
			}
		}
		audio->remove_bus(bus);
		finish_buses(c, "Remove Bus", before); });
	p_tools->_add_operation("audio", "bus_set", EDIT, "name:string! new_name:string volume_db:number send:string mute:boolean solo:boolean bypass_effects:boolean", "Changes a bus.", HE_MCP_OP {
		AudioServer *audio = AudioServer::get_singleton();
		const int bus = find_bus(c, "name");
		const int send = bus >= 0 && c->arguments.has("send") ? find_bus(c, "send") : 0;
		if (bus < 0 || send < 0) {
			return;
		}
		const String new_name = get_string(c, "new_name");
		if ((c->arguments.has("send") && send >= bus) || (!new_name.is_empty() && (bus == 0 || audio->get_bus_index(new_name) >= 0))) {
			c->fail("A bus can only send to one before it, Master can't be renamed and names can't be repeated.");
			return;
		}
		const Ref<AudioBusLayout> before = audio->generate_bus_layout();
		if (c->arguments.has("volume_db")) {
			audio->set_bus_volume_db(bus, c->arguments["volume_db"]);
		}
		if (c->arguments.has("send")) {
			audio->set_bus_send(bus, get_string(c, "send"));
		}
		if (c->arguments.has("mute")) {
			audio->set_bus_mute(bus, c->arguments["mute"]);
		}
		if (c->arguments.has("solo")) {
			audio->set_bus_solo(bus, c->arguments["solo"]);
		}
		if (c->arguments.has("bypass_effects")) {
			audio->set_bus_bypass_effects(bus, c->arguments["bypass_effects"]);
		}
		if (!new_name.is_empty()) {
			for (int i = 1; i < audio->get_bus_count(); i++) {
				if (audio->get_bus_send(i) == StringName(audio->get_bus_name(bus))) {
					audio->set_bus_send(i, new_name);
				}
			}
			audio->set_bus_name(bus, new_name);
		}
		finish_buses(c, "Change Bus", before); });
	p_tools->_add_operation("audio", "effect_add", EDIT, "bus:string! class:string! properties:object index:integer enabled:boolean", "Adds an effect to a bus, such as AudioEffectReverb.", HE_MCP_OP {
		AudioServer *audio = AudioServer::get_singleton();
		const int bus = find_bus(c, "bus");
		if (bus < 0) {
			return;
		}
		const Ref<AudioEffect> effect = create_resource(t, c, get_string(c, "class"), c->arguments.get("properties", Dictionary()), "AudioEffect");
		if (effect.is_null()) {
			return;
		}
		const Ref<AudioBusLayout> before = audio->generate_bus_layout();
		const int count = audio->get_bus_effect_count(bus);
		const int index = CLAMP(int(c->arguments.get("index", count)), 0, count);
		audio->add_bus_effect(bus, effect, index);
		audio->set_bus_effect_enabled(bus, index, c->arguments.get("enabled", true));
		finish_buses(c, "Add Effect", before); });
	p_tools->_add_operation("audio", "effect_set", EDIT, "bus:string! index:integer! properties:object enabled:boolean", "Changes an effect of a bus.", HE_MCP_OP {
		AudioServer *audio = AudioServer::get_singleton();
		const int bus = find_bus(c, "bus");
		const int index = c->arguments["index"];
		if (bus < 0) {
			return;
		}
		if (index < 0 || index >= audio->get_bus_effect_count(bus)) {
			c->fail("The bus has no effect with that index.");
			return;
		}
		const Ref<AudioBusLayout> before = audio->generate_bus_layout();
		const Ref<AudioEffect> effect = audio->get_bus_effect(bus, index)->duplicate();
		if (!set_properties(t, c, effect.ptr(), c->arguments.get("properties", Dictionary()))) {
			return;
		}
		const bool enabled = c->arguments.get("enabled", audio->is_bus_effect_enabled(bus, index));
		audio->remove_bus_effect(bus, index);
		audio->add_bus_effect(bus, effect, index);
		audio->set_bus_effect_enabled(bus, index, enabled);
		finish_buses(c, "Change Effect", before); });
	p_tools->_add_operation("audio", "effect_remove", EDIT, "bus:string! index:integer!", "Removes an effect of a bus.", HE_MCP_OP {
		AudioServer *audio = AudioServer::get_singleton();
		const int bus = find_bus(c, "bus");
		const int index = c->arguments["index"];
		if (bus < 0) {
			return;
		}
		if (index < 0 || index >= audio->get_bus_effect_count(bus)) {
			c->fail("The bus has no effect with that index.");
			return;
		}
		const Ref<AudioBusLayout> before = audio->generate_bus_layout();
		audio->remove_bus_effect(bus, index);
		finish_buses(c, "Remove Effect", before); });
	p_tools->_add_operation("audio", "layout_save", EDIT, "save_path:string! overwrite:boolean", "Saves a copy of the buses in another file.", HE_MCP_OP {
		if (store_resource(t, c, AudioServer::get_singleton()->generate_bus_layout(), get_string(c, "save_path"), c->arguments.get("overwrite", false))) {
			c->finish("Layout saved.");
		} });
	p_tools->_add_operation("audio", "interactive_create", EDIT, "clips:objects! first:string save_path:string! overwrite:boolean", "Creates an AudioStreamInteractive from clips {name, stream, next}, where next is the clip that follows by itself.", HE_MCP_OP {
		const Array clips = c->arguments["clips"];
		if (clips.is_empty() || clips.size() > 63) {
			c->fail("There must be from 1 to 63 clips.");
			return;
		}
		const Ref<Resource> music = create_resource(t, c, "AudioStreamInteractive", Dictionary());
		if (music.is_null()) {
			return;
		}
		Vector<String> names;
		for (const Variant &item : clips) {
			names.push_back(Dictionary(item).get("name", String()));
		}
		const int first = c->arguments.has("first") ? names.find(get_string(c, "first")) : 0;
		music->call("set_clip_count", clips.size());
		for (int i = 0; i < clips.size(); i++) {
			const Dictionary clip = clips[i];
			const Ref<AudioStream> stream = load_resource(t, c, clip.get("stream", String()), "AudioStream");
			if (stream.is_null()) {
				return;
			}
			const int next = clip.has("next") ? names.find(clip["next"]) : i;
			if (names[i].is_empty() || names.find(names[i]) != i || next < 0 || first < 0) {
				c->fail("Each clip needs a different name, and \"next\" and \"first\" must be the name of a clip.");
				return;
			}
			music->call("set_clip_name", i, names[i]);
			music->call("set_clip_stream", i, stream);
			if (clip.has("next")) {
				music->call("set_clip_auto_advance", i, 1);
				music->call("set_clip_auto_advance_next_clip", i, next);
			}
		}
		music->call("set_initial_clip", first);
		if (store_resource(t, c, music, get_string(c, "save_path"), c->arguments.get("overwrite", false))) {
			c->finish("Music saved.");
		} });
	p_tools->_add_operation("audio", "interactive_get", READ, "file:string!", "Clips of an AudioStreamInteractive.", HE_MCP_OP {
		const Ref<Resource> music = load_resource(t, c, get_string(c, "file"), "AudioStreamInteractive");
		if (music.is_null()) {
			return;
		}
		Array clips;
		for (int i = 0; i < int(music->call("get_clip_count")); i++) {
			Dictionary clip;
			clip["name"] = String(music->call("get_clip_name", i));
			clip["stream"] = to_json(music->call("get_clip_stream", i));
			if (int(music->call("get_clip_auto_advance", i)) == 1) {
				clip["next"] = String(music->call("get_clip_name", music->call("get_clip_auto_advance_next_clip", i)));
			}
			clips.push_back(clip);
		}
		Dictionary result;
		result["clips"] = clips;
		result["first"] = String(music->call("get_clip_name", music->call("get_initial_clip")));
		c->finish(result); });
	p_tools->_add_operation("audio", "interactive_switch", EDIT, "path:string! clip:string!", "Changes the clip of an AudioStreamPlayer that is playing interactive music in the editor.", HE_MCP_OP {
		Node *player = get_node(t, c, "path", StringName(), false);
		if (!player) {
			return;
		}
		const Ref<AudioStreamPlayback> playback = player->has_method("get_stream_playback") && bool(player->call("is_playing")) ? player->call("get_stream_playback") : Variant();
		if (playback.is_null() || !playback->is_class("AudioStreamPlaybackInteractive")) {
			c->fail("The node is not playing interactive music. Start it with play.");
			return;
		}
		const String clip = get_string(c, "clip");
		const Ref<Resource> music = player->get("stream");
		bool found = false;
		for (int i = 0; music.is_valid() && i < int(music->call("get_clip_count")); i++) {
			found = found || String(music->call("get_clip_name", i)) == clip;
		}
		if (clip.is_empty() || !found) {
			c->fail(vformat("The music has no clip \"%s\".", clip));
			return;
		}
		playback->call("switch_to_clip_by_name", clip);
		c->finish("Changing the clip."); });
}
