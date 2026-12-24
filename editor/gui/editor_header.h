/**************************************************************************/
/*  editor_header.h                                                       */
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
#include "scene/gui/texture_rect.h"

class Label;

// Header logo whose eyes follow the mouse when it gets close.
class EditorHeaderLogo : public TextureRect {
	GDCLASS(EditorHeaderLogo, TextureRect);

	Vector2 look;

	Vector2 _get_target_look() const;
	void _draw_eyes();

protected:
	void _notification(int p_what);

public:
	EditorHeaderLogo();
};

class EditorHeader : public HBoxContainer {
	GDCLASS(EditorHeader, HBoxContainer);

	Control *start_spacer = nullptr;
	Control *end_spacer = nullptr;
	EditorHeaderLogo *logo = nullptr;
	VBoxContainer *rows = nullptr;
	HBoxContainer *document_row = nullptr;
	Label *project_name = nullptr;

	void _update_project_name();

protected:
	void _notification(int p_what);
	virtual void gui_input(const Ref<InputEvent> &p_event) override;

public:
	void add_menu_row(Control *p_control);
	void add_document_control(Control *p_control);
	void set_window_buttons_margins(int p_start, int p_end);

	EditorHeader();
};
