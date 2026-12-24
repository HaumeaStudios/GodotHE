/**************************************************************************/
/*  he_mcp_ops_game.cpp                                                   */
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

#include "core/os/os.h"
#include "editor/debugger/script_editor_debugger.h"
#include "editor/mcp/he_mcp_ops.h"
#include "scene/main/scene_tree.h"

// Asks the running game, see HEMCPGame.
static void ask_game(HEMCPTools *p_tools, HEMCPOps::Call p_call, const String &p_operation, const Dictionary &p_arguments, uint64_t p_msec = 5000) {
	if (!HEMCPOps::require_game(p_call)) {
		return;
	}
	if (HEMCPOps::is_paused(p_tools)) {
		p_call->fail("The game is paused in the debugger. Use debug_control to continue.");
		return;
	}
	p_call->token = HEMCPOps::new_request(p_tools);
	HEMCPOps::get_debugger()->send_message("he_mcp:request", { p_call->token, p_operation, p_arguments });
	p_call->wait(p_msec);
}

static void wait_reply(HEMCPTools *t, HEMCPOps::Call c) {
	Variant result;
	bool ok = false;
	if (HEMCPOps::take_reply(t, c->token, ok, result)) {
		if (ok) {
			c->finish(result);
		} else {
			c->fail(result);
		}
	} else if (!HEMCPOps::get_debugger()->is_session_active()) {
		c->fail("The game was closed.");
	} else if (HEMCPOps::is_paused(t)) {
		c->fail(vformat("The game stopped in the debugger: %s. See debug_state.", HEMCPOps::get_pause_reason(t)));
	}
}

static void send_input(HEMCPTools *p_tools, HEMCPOps::Call p_call, const String &p_kind) {
	Dictionary input = p_call->arguments.duplicate();
	input["input"] = p_kind;
	if (input.has("position")) {
		Variant position;
		if (!HEMCPOps::convert(p_tools, p_call, "position", Variant::VECTOR2, input["position"], position)) {
			return;
		}
		input["position"] = position;
	}
	ask_game(p_tools, p_call, "input", input);
}

static const char *EVAL_HEADER = "extends Node\n\nfunc _he_eval():\n";

void HEMCPOps::register_game(HEMCPTools *p_tools) {
	const HEMCPTools::Access READ = HEMCPTools::ACCESS_READ_ONLY;
	const HEMCPTools::Access EDIT = HEMCPTools::ACCESS_FULL;

	p_tools->_add_group("game", "The running game: its state, its interface and simulated input. Start it with run. Positions are in the coordinates of its main viewport, the same that game.ui returns.");
	p_tools->_add_operation("game", "status", READ, "", "Frame, scene, size, focus, performance and whether it is suspended.", HE_MCP_OP { ask_game(t, c, "status", Dictionary()); }, wait_reply);
	p_tools->_add_operation("game", "ui", READ, "root:string hidden:boolean", "Control nodes with their position, size, text and state. root: path such as /root/Main/Menu.", HE_MCP_OP { ask_game(t, c, "ui", c->arguments); }, wait_reply);
	p_tools->_add_operation("game", "input_state", READ, "actions:array", "Input actions that are pressed, by default the ones of the project.", HE_MCP_OP { ask_game(t, c, "input_state", c->arguments); }, wait_reply);
	p_tools->_add_operation("game", "eval", EDIT, "code:string! timeout:number", "Runs GDScript statements inside the game and returns what they return. It can use await, get_tree() and get_node(). timeout: seconds, 10 by default.", HE_MCP_OP {
		if (!require_game(c)) {
			return;
		}
		String code = EVAL_HEADER;
		const PackedStringArray lines = get_string(c, "code").split("\n");
		for (const String &line : lines) {
			code += "\t" + line + "\n";
		}
		code += "\tpass\n";
		// The editor explains the errors better.
		const Dictionary validation = t->_validate_source("res://eval.gd", code);
		if (!bool(validation["valid"])) {
			PackedStringArray errors;
			for (const Variant &error : Array(validation["errors"])) {
				// The lines the user sent start after the header.
				const PackedStringArray parts = String(error).trim_prefix("res://eval.gd:").split(":", true, 2);
				errors.push_back(parts.size() == 3 && parts[0].is_valid_int() ? vformat("line %d:%s", MAX(1, parts[0].to_int() - 3), parts[2]) : String(error));
			}
			c->fail("The code has errors: " + String("; ").join(errors));
			return;
		}
		Dictionary arguments;
		arguments["code"] = code;
		ask_game(t, c, "eval", arguments, uint64_t(CLAMP(double(c->arguments.get("timeout", 10.0)), 0.1, 600.0) * 1000)); }, HE_MCP_OP {
		if (is_paused(t)) {
			// An error in the code must not leave the game stopped, but a breakpoint has to.
			const String reason = get_pause_reason(t);
			c->fail(vformat("The code stopped with: %s. See logs.", reason));
			if (reason != "Breakpoint" && !reason.is_empty()) {
				get_debugger()->debug_continue();
			}
			return;
		}
		wait_reply(t, c); });
	p_tools->_add_operation("game", "key", EDIT, "key:string! pressed:boolean ctrl:boolean shift:boolean alt:boolean meta:boolean echo:boolean", "Presses and releases a key such as Space or A, or only one of the two with \"pressed\".", HE_MCP_OP { send_input(t, c, "key"); }, wait_reply);
	p_tools->_add_operation("game", "text", EDIT, "text:string! submit:boolean", "Types a text in the Control that has the focus, and Enter with \"submit\".", HE_MCP_OP { ask_game(t, c, "type", c->arguments); }, wait_reply);
	p_tools->_add_operation("game", "mouse", EDIT, "event:string position:any button:string", "Mouse. event: click by default, double_click, move, press or release, so press, move and release drag. button: left, right, middle, wheel_up or wheel_down.", HE_MCP_OP { send_input(t, c, "mouse"); }, wait_reply);
	p_tools->_add_operation("game", "gamepad", EDIT, "button:integer pressed:boolean axis:integer value:number device:integer", "Presses a gamepad button or moves an axis, from -1 to 1.", HE_MCP_OP { send_input(t, c, "gamepad"); }, wait_reply);
	p_tools->_add_operation("game", "action", EDIT, "action:string! pressed:boolean strength:number", "Presses and releases an input action, or only one of the two with \"pressed\".", HE_MCP_OP { send_input(t, c, "action"); }, wait_reply);
	p_tools->_add_operation("game", "sequence", EDIT, "steps:objects! settle:integer", "Several inputs at exact frames. Each step is {frame, input, ...}, where input is action, key, mouse or gamepad with the parameters of that operation. settle: frames to wait at the end.", HE_MCP_OP {
		Array steps;
		int last = 0;
		for (const Variant &item : Array(c->arguments["steps"])) {
			Dictionary step = Dictionary(item).duplicate();
			if (step.has("position")) {
				Variant position;
				if (!convert(t, c, "position", Variant::VECTOR2, step["position"], position)) {
					return;
				}
				step["position"] = position;
			}
			last = MAX(last, int(step.get("frame", 0)));
			steps.push_back(step);
		}
		const int settle = c->arguments.get("settle", 0);
		if (last + settle > 36000) {
			c->fail("The sequence is too long.");
			return;
		}
		Dictionary arguments;
		arguments["steps"] = steps;
		arguments["settle"] = settle;
		ask_game(t, c, "sequence", arguments, 10000 + uint64_t(last + settle) * 100); }, wait_reply);
	p_tools->_add_operation("game", "suspend", EDIT, "", "Freezes the game without entering the debugger.", HE_MCP_OP {
		if (require_game(c)) {
			get_debugger()->send_message("scene:suspend_changed", { true });
			ask_game(t, c, "status", Dictionary());
		} }, wait_reply);
	p_tools->_add_operation("game", "resume", EDIT, "", "Continues after suspend.", HE_MCP_OP {
		if (require_game(c)) {
			get_debugger()->send_message("scene:suspend_changed", { false });
			ask_game(t, c, "status", Dictionary());
		} }, wait_reply);
	p_tools->_add_operation("game", "next_frame", EDIT, "", "Advances one frame of a suspended game.", HE_MCP_OP {
		if (require_game(c)) {
			get_debugger()->send_message("scene:next_frame", {});
			ask_game(t, c, "status", Dictionary());
		} }, HE_MCP_OP {
		Variant status;
		bool succeeded = false;
		if (!take_reply(t, c->token, succeeded, status)) {
			wait_reply(t, c);
		} else if (bool(Dictionary(status).get("suspended", false))) {
			c->finish(status);
		} else if (++c->stage > 30) {
			c->fail("The game is not suspended. Use game.suspend first.");
		} else {
			ask_game(t, c, "status", Dictionary()); // The frame is still running.
		} });
}
