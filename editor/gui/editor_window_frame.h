/**************************************************************************/
/*  editor_window_frame.h                                                 */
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

#include "scene/gui/box_container.h"
#include "scene/gui/margin_container.h"

class AcceptDialog;
class Button;
class Label;
class Window;

// Window decorations drawn by the editor, replacing the native ones.
class EditorWindowFrame {
	static void _node_added(Node *p_node);
	static void _decorate_dialog(ObjectID p_dialog);

public:
	static void decorate_dialogs();
	// Borderless windows are square unless asked otherwise. Windows 11 only.
	static void round_corners(int p_window_id, bool p_round = true);
	static bool is_enabled();
	static void apply_to_main_window();
	static bool is_maximized(const Window *p_window);
	static void toggle_maximize(Window *p_window);
	static void handle_drag(Window *p_window, const Ref<InputEvent> &p_event, bool p_allow_maximize = true);
};

class EditorWindowControls : public HBoxContainer {
	GDCLASS(EditorWindowControls, HBoxContainer);

	Button *minimize_button = nullptr;
	Button *maximize_button = nullptr;
	Button *close_button = nullptr;
	bool maximized = false;

	void _minimize();
	void _maximize();
	void _close();
	void _update_icons();

protected:
	void _notification(int p_what);

public:
	EditorWindowControls(bool p_minimize = true, bool p_maximize = true);
};

class EditorWindowEdges : public Control {
	GDCLASS(EditorWindowEdges, Control);

	// Last window given its corners, and whether it was maximized then.
	int corners_window_id = -1;
	bool corners_maximized = false;

	void _edge_input(const Ref<InputEvent> &p_event, int p_edge);

protected:
	void _notification(int p_what);

public:
	EditorWindowEdges();
};

class EditorWindowTitle : public MarginContainer {
	GDCLASS(EditorWindowTitle, MarginContainer);

	Label *label = nullptr;
	bool allow_maximize = true;

protected:
	void _notification(int p_what);
	virtual void gui_input(const Ref<InputEvent> &p_event) override;

public:
	void set_title(const String &p_title);

	EditorWindowTitle(bool p_minimize = true, bool p_maximize = true);
};

// Title bar of an editor dialog, which makes room for itself in the dialog panel.
class EditorDialogTitle : public EditorWindowTitle {
	GDCLASS(EditorDialogTitle, EditorWindowTitle);

	AcceptDialog *dialog = nullptr;
	Ref<StyleBox> panel;
	bool updating = false;

	float _get_height() const;
	void _update_panel();
	void _visibility_changed();
	void _center();

protected:
	void _notification(int p_what);

public:
	EditorDialogTitle(AcceptDialog *p_dialog, bool p_resizable);
};
