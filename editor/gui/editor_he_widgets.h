/**************************************************************************/
/*  editor_he_widgets.h                                                   */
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

#include "editor/docks/editor_dock.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/menu_button.h"

class Label;

// Button of the Godot HE chrome. Without a connected action it reports the feature as not implemented.
class EditorHEButton : public Button {
	GDCLASS(EditorHEButton, Button);

	StringName icon_name;
	String feature;

protected:
	void _notification(int p_what);

public:
	void report_not_implemented();

	static EditorHEButton *create(const String &p_text, const StringName &p_icon_name, const String &p_feature);
	static void add_view_switch(Control *p_toolbar, const String &p_current);
	static void add_tool_modes(Control *p_toolbar);
	static void add_toolbar_status(Control *p_toolbar_margin, Control *p_toolbar);
};

class EditorFPSLabel : public HBoxContainer {
	GDCLASS(EditorFPSLabel, HBoxContainer);

	Label *label = nullptr;

protected:
	void _notification(int p_what);

public:
	EditorFPSLabel();
};

// Where the game runs, next to the play buttons since the Game screen is not reachable on its own.
class EditorPlayModeButton : public MenuButton {
	GDCLASS(EditorPlayModeButton, MenuButton);

	enum {
		MENU_NATIVE = 100,
		MENU_NATIVE_REPORT,
	};

	void _about_to_popup();
	void _mode_pressed(int p_mode);

protected:
	void _notification(int p_what);

public:
	EditorPlayModeButton();
};

class EditorPlaceholderDock : public EditorDock {
	GDCLASS(EditorPlaceholderDock, EditorDock);

public:
	EditorPlaceholderDock(const String &p_name, const StringName &p_icon_name);
};
