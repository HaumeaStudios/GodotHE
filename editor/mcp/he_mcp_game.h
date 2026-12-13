/**************************************************************************/
/*  he_mcp_game.h                                                         */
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

#pragma once

#include "core/object/object.h"
#include "core/templates/hash_set.h"
#include "core/templates/list.h"

class InputEvent;
class Node;
class SceneTree;

// The side of the MCP tools that lives in the running game. It only exists when the editor runs the project.
class HEMCPGame : public Object {
	GDCLASS(HEMCPGame, Object);

	struct Step {
		int64_t frame = 0;
		Dictionary input;
	};

	// Inputs that are applied at a given frame.
	struct Sequence {
		int64_t request = 0;
		int64_t start = 0;
		int64_t end = 0;
		List<Step> steps;
		int applied = 0;
	};

	static HEMCPGame *singleton;

	SceneTree *tree = nullptr;
	int64_t frame = 0;
	List<Sequence> sequences;
	List<Pair<int64_t, Ref<InputEvent>>> releases;
	Vector2 mouse_position;
	int held_buttons = 0;

	static Error _capture(void *p_user, const String &p_message, const Array &p_data, bool &r_captured);
	void _reply(int64_t p_request, bool p_ok, const Variant &p_result) const;
	void _process_frame();

	void _send_event(const Ref<InputEvent> &p_event, bool p_release);
	bool _apply_input(const Dictionary &p_input, String &r_error);
	void _type_character(char32_t p_character);

	void _eval(int64_t p_request, const String &p_code);
	void _eval_finished(const Variant &p_result, int64_t p_request, ObjectID p_node);
	Dictionary _get_status() const;
	void _collect_controls(Node *p_node, int p_depth, bool p_hidden, Array &r_controls) const;

public:
	static void create(SceneTree *p_tree);
	static void destroy();

	HEMCPGame(SceneTree *p_tree);
	~HEMCPGame();
};
