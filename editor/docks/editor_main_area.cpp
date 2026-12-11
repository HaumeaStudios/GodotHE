/**************************************************************************/
/*  editor_main_area.cpp                                                  */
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

#include "editor_main_area.h"

#include "core/object/callable_mp.h"
#include "editor/docks/editor_dock_manager.h"
#include "editor/script/script_editor_plugin.h"
#include "editor/settings/editor_settings.h"

bool EditorMainArea::is_script_editor_fullscreen() {
	ScriptEditor *editor = ScriptEditor::get_singleton();
	return editor && editor->is_visible_in_tree() && bool(EDITOR_GET("interface/editor/appearance/hide_side_docks_in_script_editor"));
}

bool EditorMainArea::_should_hide_docks() const {
	return is_script_editor_fullscreen() && center->is_ancestor_of(ScriptEditor::get_singleton());
}

void EditorMainArea::_split_sorted() {
	if (!docks_hidden) {
		fit_child_in_rect(center, Rect2(split->get_position() + placeholder->get_position(), placeholder->get_size()));
	}
}

void EditorMainArea::_queue_update() {
	queue_sort();
}

Size2 EditorMainArea::get_minimum_size() const {
	if (!center) {
		return Size2();
	}
	return center->get_combined_minimum_size().max(split->get_combined_minimum_size());
}

void EditorMainArea::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_READY: {
			ScriptEditor::get_singleton()->connect(SceneStringName(visibility_changed), callable_mp(this, &EditorMainArea::_queue_update));
		} break;

		case EditorSettings::NOTIFICATION_EDITOR_SETTINGS_CHANGED: {
			queue_sort();
		} break;

		case NOTIFICATION_SORT_CHILDREN: {
			if (!center) {
				break;
			}
			placeholder->set_custom_minimum_size(Size2(center->get_combined_minimum_size().x, 0));
			docks_hidden = _should_hide_docks();
			if (docks_hidden) {
				fit_child_in_rect(center, Rect2(Point2(), get_size()));
				// Moved out of view: DockSplitContainer shows itself again if it is hidden.
				fit_child_in_rect(split, Rect2(Point2(-2 * get_size().x, 0), get_size()));
				break;
			}
			fit_child_in_rect(split, Rect2(Point2(), get_size()));
			split->notification(NOTIFICATION_SORT_CHILDREN);
			_split_sorted();
		} break;
	}
}

void EditorMainArea::setup(Control *p_center, DockSplitContainer *p_split) {
	center = p_center;
	split = p_split;
	add_child(center);
	add_child(split);
	split->set_mouse_filter(MOUSE_FILTER_IGNORE);
	split->connect("sort_children", callable_mp(this, &EditorMainArea::_split_sorted));
}

EditorMainArea::EditorMainArea() {
	placeholder = memnew(Control);
	placeholder->set_h_size_flags(SIZE_EXPAND_FILL);
	placeholder->set_mouse_filter(MOUSE_FILTER_IGNORE);
}
