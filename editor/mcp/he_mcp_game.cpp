/**************************************************************************/
/*  he_mcp_game.cpp                                                       */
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

#include "he_mcp_game.h"

#include "core/debugger/engine_debugger.h"
#include "core/input/input.h"
#include "core/input/input_event.h"
#include "core/input/input_map.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/script_language.h"
#include "core/os/keyboard.h"
#include "editor/mcp/he_mcp_ops.h"
#include "editor/mcp/he_mcp_tools.h"
#include "main/performance.h"
#include "scene/gui/control.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"

HEMCPGame *HEMCPGame::singleton = nullptr;

static const int MAX_CONTROLS = 500;
static const int MAX_RESULT_SIZE = 1 << 20;

Error HEMCPGame::_capture(void *p_user, const String &p_message, const Array &p_data, bool &r_captured) {
	if (p_message != "request" || p_data.size() != 3) {
		return OK;
	}
	r_captured = true;
	HEMCPGame *self = static_cast<HEMCPGame *>(p_user);
	const int64_t request = p_data[0];
	const String operation = p_data[1];
	const Dictionary arguments = p_data[2];
	String error;
	if (operation == "eval") {
		self->_eval(request, arguments.get("code", String()));
	} else if (operation == "status") {
		self->_reply(request, true, self->_get_status());
	} else if (operation == "input") {
		if (self->_apply_input(arguments, error)) {
			self->_reply(request, true, "Sent.");
		} else {
			self->_reply(request, false, error);
		}
	} else if (operation == "type") {
		const String text = arguments.get("text", String());
		for (const char32_t &character : text.span()) {
			self->_type_character(character);
		}
		if (bool(arguments.get("submit", false))) {
			self->_type_character('\n');
		}
		const Control *focus = self->tree->get_root()->gui_get_focus_owner();
		Dictionary result;
		result["focus"] = focus ? Variant(String(focus->get_path())) : Variant();
		if (!focus) {
			result["note"] = "No Control has the focus, so nothing may have received the text.";
		}
		self->_reply(request, true, result);
	} else if (operation == "sequence") {
		if (self->tree->is_suspended()) {
			self->_reply(request, false, "The game is suspended. Use game.resume first.");
			return OK;
		}
		Sequence sequence;
		sequence.request = request;
		sequence.start = self->frame + 1;
		sequence.end = sequence.start;
		for (const Variant &item : Array(arguments.get("steps", Array()))) {
			Step step;
			step.input = item;
			step.frame = sequence.start + MAX(0, int(step.input.get("frame", 0)));
			step.input.erase("frame");
			sequence.end = MAX(sequence.end, step.frame);
			sequence.steps.push_back(step);
		}
		sequence.end += MAX(0, int(arguments.get("settle", 0)));
		self->sequences.push_back(sequence);
	} else if (operation == "input_state") {
		Dictionary result;
		const Array wanted = arguments.get("actions", Array());
		for (const StringName action : InputMap::get_singleton()->get_actions()) {
			if (wanted.is_empty() ? String(action).begins_with("ui_") : !wanted.has(String(action))) {
				continue;
			}
			Dictionary state;
			state["pressed"] = Input::get_singleton()->is_action_pressed(action);
			state["strength"] = Input::get_singleton()->get_action_strength(action);
			result[String(action)] = state;
		}
		self->_reply(request, true, result);
	} else if (operation == "ui") {
		Node *root = self->tree->get_root();
		if (arguments.has("root")) {
			root = root->get_node_or_null(NodePath(String(arguments["root"])));
			if (!root) {
				self->_reply(request, false, "The root node doesn't exist.");
				return OK;
			}
		}
		Array controls;
		self->_collect_controls(root, 0, arguments.get("hidden", false), controls);
		self->_reply(request, true, controls);
	} else {
		self->_reply(request, false, "Unknown operation.");
	}
	return OK;
}

void HEMCPGame::_reply(int64_t p_request, bool p_ok, const Variant &p_result) const {
	EngineDebugger::get_singleton()->send_message("he_mcp:reply", { p_request, p_ok, p_result });
}

void HEMCPGame::_process_frame() {
	if (tree->is_suspended()) {
		return;
	}
	frame++;
	while (!releases.is_empty() && releases.front()->get().first <= frame) {
		Input::get_singleton()->parse_input_event(releases.front()->get().second);
		releases.pop_front();
	}
	for (List<Sequence>::Element *E = sequences.front(); E;) {
		List<Sequence>::Element *next = E->next();
		Sequence &sequence = E->get();
		String error;
		for (List<Step>::Element *S = sequence.steps.front(); S && error.is_empty();) {
			List<Step>::Element *next_step = S->next();
			if (S->get().frame <= frame) {
				_apply_input(S->get().input, error);
				sequence.applied++;
				sequence.steps.erase(S);
			}
			S = next_step;
		}
		if (!error.is_empty()) {
			_reply(sequence.request, false, vformat("Step %d: %s", sequence.applied, error));
			sequences.erase(E);
		} else if (frame >= sequence.end) {
			Dictionary result;
			result["steps"] = sequence.applied;
			result["frames"] = frame - sequence.start + 1;
			_reply(sequence.request, true, result);
			sequences.erase(E);
		}
		E = next;
	}
}

void HEMCPGame::_send_event(const Ref<InputEvent> &p_event, bool p_release) {
	Input::get_singleton()->parse_input_event(p_event);
	if (!p_release) {
		return;
	}
	const Ref<InputEvent> release = p_event->duplicate();
	const Ref<InputEventKey> key = release;
	const Ref<InputEventMouseButton> button = release;
	const Ref<InputEventJoypadButton> joy_button = release;
	if (key.is_valid()) {
		key->set_pressed(false);
	} else if (button.is_valid()) {
		button->set_pressed(false);
		button->set_button_mask(BitField<MouseButtonMask>(held_buttons));
	} else if (joy_button.is_valid()) {
		joy_button->set_pressed(false);
	}
	// The next frame, so that the game can see it pressed.
	releases.push_back({ frame + 2, release });
}

bool HEMCPGame::_apply_input(const Dictionary &p_input, String &r_error) {
	// Without "pressed", keys and buttons are pressed and released.
	const bool tap = !p_input.has("pressed");
	const bool pressed = p_input.get("pressed", true);
	const String kind = p_input.get("input", String());
	const int device = p_input.get("device", 0);

	if (kind == "action") {
		const StringName action = p_input.get("action", String());
		if (!InputMap::get_singleton()->has_action(action)) {
			r_error = vformat("There is no action \"%s\".", action);
			return false;
		}
		// As an event, so that _input() receives it too.
		Ref<InputEventAction> event;
		event.instantiate();
		event->set_action(action);
		event->set_pressed(pressed);
		event->set_strength(pressed ? float(p_input.get("strength", 1.0)) : 0.0f);
		Input::get_singleton()->parse_input_event(event);
		if (tap) {
			const Ref<InputEventAction> release = event->duplicate();
			release->set_pressed(false);
			release->set_strength(0);
			releases.push_back({ frame + 2, release });
		}
		return true;
	}
	if (kind == "key") {
		const Key code = find_keycode(p_input.get("key", String()));
		if (code == Key::NONE) {
			r_error = vformat("There is no key \"%s\".", p_input.get("key", String()));
			return false;
		}
		Ref<InputEventKey> event;
		event.instantiate();
		event->set_window_id(tree->get_root()->get_window_id());
		event->set_keycode(code);
		event->set_physical_keycode(code);
		event->set_key_label(code);
		event->set_pressed(pressed);
		event->set_echo(p_input.get("echo", false));
		event->set_ctrl_pressed(p_input.get("ctrl", false));
		event->set_shift_pressed(p_input.get("shift", false));
		event->set_alt_pressed(p_input.get("alt", false));
		event->set_meta_pressed(p_input.get("meta", false));
		const char32_t character = char32_t(code);
		if (character >= 0x20 && character < 0x7f && !event->is_command_or_control_pressed()) {
			event->set_unicode(event->is_shift_pressed() ? character : String::char_lowercase(character));
		}
		_send_event(event, tap);
		return true;
	}
	if (kind == "mouse") {
		static const Vector<String> buttons = { "left", "right", "middle", "wheel_up", "wheel_down" };
		const String action = p_input.get("event", "click");
		const int button = buttons.find(String(p_input.get("button", "left"))) + 1;
		if (button == 0 || !(action == "move" || action == "click" || action == "double_click" || action == "press" || action == "release")) {
			r_error = "\"event\" must be move, click, double_click, press or release, and \"button\" left, right, middle, wheel_up or wheel_down.";
			return false;
		}
		Window *window = tree->get_root();
		Vector2 position = mouse_position;
		if (p_input.has("position")) {
			position = window->get_final_transform().xform(Vector2(p_input["position"]));
		}
		if (position != mouse_position || action == "move") {
			Ref<InputEventMouseMotion> motion;
			motion.instantiate();
			motion->set_window_id(window->get_window_id());
			motion->set_position(position);
			motion->set_global_position(position);
			motion->set_relative(position - mouse_position);
			motion->set_relative_screen_position(position - mouse_position);
			motion->set_button_mask(BitField<MouseButtonMask>(held_buttons));
			Input::get_singleton()->parse_input_event(motion);
			mouse_position = position;
		}
		if (action == "move") {
			return true;
		}
		const int mask = button <= 3 ? 1 << (button - 1) : 0;
		const bool press = action != "release";
		if (action == "press") {
			held_buttons |= mask;
		} else if (action == "release") {
			held_buttons &= ~mask;
		}
		Ref<InputEventMouseButton> event;
		event.instantiate();
		event->set_window_id(window->get_window_id());
		event->set_button_index(MouseButton(button));
		event->set_position(position);
		event->set_global_position(position);
		event->set_pressed(press);
		event->set_double_click(action == "double_click");
		event->set_button_mask(BitField<MouseButtonMask>(press ? held_buttons | mask : held_buttons));
		_send_event(event, action == "click" || action == "double_click");
		return true;
	}
	if (kind == "gamepad") {
		if (p_input.has("axis")) {
			Ref<InputEventJoypadMotion> event;
			event.instantiate();
			event->set_device(device);
			event->set_axis(JoyAxis(int(p_input["axis"])));
			event->set_axis_value(p_input.get("value", 0.0));
			Input::get_singleton()->parse_input_event(event);
			return true;
		}
		if (p_input.has("button")) {
			Ref<InputEventJoypadButton> event;
			event.instantiate();
			event->set_device(device);
			event->set_button_index(JoyButton(int(p_input["button"])));
			event->set_pressed(pressed);
			event->set_pressure(pressed ? 1.0f : 0.0f);
			_send_event(event, tap);
			return true;
		}
		r_error = "Give a \"button\", or an \"axis\" and its \"value\".";
		return false;
	}
	r_error = "\"input\" must be action, key, mouse or gamepad.";
	return false;
}

void HEMCPGame::_type_character(char32_t p_character) {
	Ref<InputEventKey> event;
	event.instantiate();
	event->set_window_id(tree->get_root()->get_window_id());
	Key code = Key::NONE;
	if (p_character == '\n') {
		code = Key::ENTER;
	} else if (p_character == '\t') {
		code = Key::TAB;
	} else {
		event->set_unicode(p_character);
		const char32_t upper = String::char_uppercase(p_character);
		if (upper < 0x7f) {
			code = Key(upper);
		}
	}
	event->set_keycode(code);
	event->set_physical_keycode(code);
	event->set_pressed(true);
	Input::get_singleton()->parse_input_event(event);
	const Ref<InputEventKey> release = event->duplicate();
	release->set_pressed(false);
	Input::get_singleton()->parse_input_event(release);
}

void HEMCPGame::_eval(int64_t p_request, const String &p_code) {
	Ref<Script> script = Ref<Script>(Object::cast_to<Script>(ClassDB::instantiate("GDScript")));
	if (script.is_null()) {
		_reply(p_request, false, "There is no GDScript in this build.");
		return;
	}
	script->set_source_code(p_code);
	if (script->reload() != OK) {
		_reply(p_request, false, "The code has errors. See logs.");
		return;
	}
	// In the tree while it runs, so that it can use get_tree() and get_node().
	Node *node = memnew(Node);
	node->set_name("HEMCPEval");
	node->set_script(script);
	tree->get_root()->add_child(node, false, Node::INTERNAL_MODE_BACK);
	const Variant result = node->call("_he_eval");
	Object *state = result.get_type() == Variant::OBJECT ? result.get_validated_object() : nullptr;
	if (state && state->is_class("GDScriptFunctionState")) {
		state->connect("completed", callable_mp(this, &HEMCPGame::_eval_finished).bind(p_request, node->get_instance_id()), CONNECT_ONE_SHOT);
		return;
	}
	_eval_finished(result, p_request, node->get_instance_id());
}

void HEMCPGame::_eval_finished(const Variant &p_result, int64_t p_request, ObjectID p_node) {
	const Variant result = HEMCPTools::to_json(p_result, tree->get_root());
	if (result.stringify().length() > MAX_RESULT_SIZE) {
		_reply(p_request, false, "The result is too big. Return only a part of it.");
	} else {
		_reply(p_request, true, result);
	}
	if (Node *node = ObjectDB::get_instance<Node>(p_node)) {
		node->queue_free();
	}
}

Dictionary HEMCPGame::_get_status() const {
	const Performance *performance = Performance::get_singleton();
	Dictionary monitors;
	for (int i = 0; i < Performance::MONITOR_MAX; i++) {
		monitors[performance->get_monitor_name(Performance::Monitor(i))] = performance->get_monitor(Performance::Monitor(i));
	}
	const Node *scene = tree->get_current_scene();
	const Control *focus = tree->get_root()->gui_get_focus_owner();
	Dictionary result;
	result["frame"] = frame;
	result["suspended"] = tree->is_suspended();
	result["paused"] = tree->is_paused();
	result["scene"] = scene ? Variant(scene->get_scene_file_path()) : Variant();
	result["scene_path"] = scene ? Variant(String(scene->get_path())) : Variant();
	result["window_size"] = HEMCPTools::to_json(tree->get_root()->get_size());
	result["viewport_size"] = HEMCPTools::to_json(tree->get_root()->get_visible_rect().size);
	result["mouse"] = HEMCPTools::to_json(tree->get_root()->get_final_transform().affine_inverse().xform(mouse_position));
	result["focus"] = focus ? Variant(String(focus->get_path())) : Variant();
	result["monitors"] = monitors;
	return result;
}

void HEMCPGame::_collect_controls(Node *p_node, int p_depth, bool p_hidden, Array &r_controls) const {
	if (p_depth > 64 || r_controls.size() >= MAX_CONTROLS) {
		return;
	}
	const Control *control = Object::cast_to<Control>(p_node);
	if (control) {
		const bool visible = control->is_visible_in_tree();
		if (!visible && !p_hidden) {
			return;
		}
		const Rect2 rect = control->get_global_transform_with_canvas().xform(Rect2(Point2(), control->get_size()));
		Dictionary item;
		item["path"] = String(control->get_path());
		item["class"] = control->get_class();
		item["position"] = Array{ rect.position.x, rect.position.y };
		item["size"] = Array{ rect.size.x, rect.size.y };
		if (!visible) {
			item["visible"] = false;
		}
		for (const char *property : { "text", "disabled", "button_pressed", "value", "placeholder_text" }) {
			bool valid = false;
			const Variant value = control->get(property, &valid);
			if (valid && value.booleanize()) {
				item[property] = value;
			}
		}
		if (control->has_focus()) {
			item["focus"] = true;
		}
		r_controls.push_back(item);
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_collect_controls(p_node->get_child(i), p_depth + 1, p_hidden, r_controls);
	}
}

void HEMCPGame::create(SceneTree *p_tree) {
	if (!singleton && EngineDebugger::is_active()) {
		singleton = memnew(HEMCPGame(p_tree));
	}
}

void HEMCPGame::destroy() {
	if (singleton) {
		memdelete(singleton);
		singleton = nullptr;
	}
}

HEMCPGame::HEMCPGame(SceneTree *p_tree) {
	tree = p_tree;
	EngineDebugger::register_message_capture("he_mcp", EngineDebugger::Capture(this, &HEMCPGame::_capture));
	tree->connect("process_frame", callable_mp(this, &HEMCPGame::_process_frame));
}

HEMCPGame::~HEMCPGame() {
	if (EngineDebugger::has_capture("he_mcp")) {
		EngineDebugger::unregister_message_capture("he_mcp");
	}
}
