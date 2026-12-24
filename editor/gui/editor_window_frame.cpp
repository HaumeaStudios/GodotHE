/**************************************************************************/
/*  editor_window_frame.cpp                                               */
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

#include "editor_window_frame.h"

#include "core/object/callable_mp.h"
#include "editor/editor_string_names.h"
#include "editor/gui/editor_splash.h"
#include "editor/settings/editor_settings.h"
#include "editor/themes/editor_scale.h"
#include "scene/gui/button.h"
#include "scene/gui/dialogs.h"
#include "scene/gui/label.h"
#include "scene/main/scene_tree.h"
#include "scene/main/viewport.h"
#include "scene/main/window.h"
#include "servers/display/display_server.h"

#ifdef WINDOWS_ENABLED
#include <windows.h>

#include <dwmapi.h>
#endif

bool EditorWindowFrame::is_enabled() {
#if defined(ANDROID_ENABLED) || defined(MACOS_ENABLED)
	// macOS keeps its own buttons, which already blend with the title bar.
	return false;
#else
	return DisplayServer::get_singleton()->has_feature(DisplayServerEnums::FEATURE_WINDOW_DRAG) && bool(EDITOR_GET("interface/editor/appearance/custom_window_frame"));
#endif
}

void EditorWindowFrame::round_corners(int p_window_id, bool p_round) {
#ifdef WINDOWS_ENABLED
	DisplayServer *ds = DisplayServer::get_singleton();
	if (p_window_id == DisplayServerEnums::INVALID_WINDOW_ID || !ds->has_feature(DisplayServerEnums::FEATURE_SUBWINDOWS)) {
		return;
	}
	const HWND window = (HWND)ds->window_get_native_handle(DisplayServerEnums::WINDOW_HANDLE, p_window_id);
	// DWMWA_WINDOW_CORNER_PREFERENCE, DWMWCP_ROUND and DWMWCP_DONOTROUND, missing from older SDKs.
	const DWORD preference = p_round ? 2 : 1;
	DwmSetWindowAttribute(window, 33, &preference, sizeof(preference));
#endif
}

void EditorWindowFrame::apply_to_main_window() {
	round_corners(DisplayServerEnums::MAIN_WINDOW_ID);

	// The root window is not in the tree yet while the editor is being built.
	DisplayServer *ds = DisplayServer::get_singleton();
	if (ds->window_get_flag(DisplayServerEnums::WINDOW_FLAG_BORDERLESS)) {
		return;
	}
#ifdef WINDOWS_ENABLED
	const bool was_maximized = ds->window_get_mode() == DisplayServerEnums::WINDOW_MODE_MAXIMIZED;
	if (was_maximized) {
		ds->window_set_mode(DisplayServerEnums::WINDOW_MODE_WINDOWED);
	}
	ds->window_set_flag(DisplayServerEnums::WINDOW_FLAG_BORDERLESS, true);
	if (was_maximized) {
		// Maximize again so the borderless window leaves the taskbar visible.
		ds->window_set_mode(DisplayServerEnums::WINDOW_MODE_MAXIMIZED);
	}
#else
	// X11 changes the mode later, so maximizing again right away would be ignored.
	ds->window_set_flag(DisplayServerEnums::WINDOW_FLAG_BORDERLESS, true);
#endif
}

bool EditorWindowFrame::is_maximized(const Window *p_window) {
	if (p_window->get_mode() == Window::MODE_MAXIMIZED) {
		return true;
	}
	// Windows stops reporting borderless windows as maximized after they are resized by a few pixels.
	const Rect2i usable = DisplayServer::get_singleton()->screen_get_usable_rect(p_window->get_current_screen());
	const Vector2i offset = (p_window->get_position() - usable.position).abs();
	const Vector2i difference = (p_window->get_size() - usable.size).abs();
	return MAX(offset.x, offset.y) <= 4 && MAX(difference.x, difference.y) <= 4;
}

void EditorWindowFrame::toggle_maximize(Window *p_window) {
	const StringName restore_key = SNAME("_he_restore_rect");
	if (!is_maximized(p_window)) {
		p_window->set_meta(restore_key, Rect2i(p_window->get_position(), p_window->get_size()));
		p_window->set_mode(Window::MODE_MAXIMIZED);
		return;
	}

	const Rect2i usable = DisplayServer::get_singleton()->screen_get_usable_rect(p_window->get_current_screen());
	const Rect2i fallback = Rect2i(usable.position + usable.size / 8, usable.size * 3 / 4);
	const Rect2i rect = p_window->get_meta(restore_key, fallback);
	p_window->set_mode(Window::MODE_WINDOWED);
	p_window->set_size(rect.size);
	p_window->set_position(rect.position);
}

void EditorWindowFrame::handle_drag(Window *p_window, const Ref<InputEvent> &p_event, bool p_allow_maximize) {
	Ref<InputEventMouseButton> mb = p_event;
	if (mb.is_null() || !mb->is_pressed() || mb->get_button_index() != MouseButton::LEFT) {
		return;
	}
	if (mb->is_double_click()) {
		if (p_allow_maximize) {
			toggle_maximize(p_window);
		}
		return;
	}
	DisplayServer::get_singleton()->window_start_drag(p_window->get_window_id());
}

void EditorWindowControls::_minimize() {
	get_window()->set_mode(Window::MODE_MINIMIZED);
}

void EditorWindowControls::_maximize() {
	EditorWindowFrame::toggle_maximize(get_window());
}

static void _notify_close_request(Node *p_node) {
	p_node->notification(Node::NOTIFICATION_WM_CLOSE_REQUEST);
	for (int i = 0; i < p_node->get_child_count(); i++) {
		Node *child = p_node->get_child(i);
		if (!Object::cast_to<Window>(child)) {
			_notify_close_request(child);
		}
	}
}

void EditorWindowControls::_close() {
	// Behave like the native close button, which does not close the child windows.
	Window *w = get_window();
	if (w->get_exclusive_child()) {
		return;
	}
	_notify_close_request(w);
	w->emit_signal(SNAME("close_requested"));
}

void EditorWindowControls::_update_icons() {
	minimize_button->set_button_icon(get_theme_icon(SNAME("HEWindowMinimize"), EditorStringName(EditorIcons)));
	maximize_button->set_button_icon(get_theme_icon(maximized ? SNAME("HEWindowRestore") : SNAME("HEWindowMaximize"), EditorStringName(EditorIcons)));
	close_button->set_button_icon(get_theme_icon(SNAME("HEWindowClose"), EditorStringName(EditorIcons)));
}

void EditorWindowControls::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_THEME_CHANGED: {
			_update_icons();
		} break;

		case NOTIFICATION_PROCESS: {
			if (!get_window()->is_visible()) {
				break;
			}
			const bool now_maximized = EditorWindowFrame::is_maximized(get_window());
			if (maximized != now_maximized) {
				maximized = now_maximized;
				_update_icons();
			}
		} break;
	}
}

EditorWindowControls::EditorWindowControls(bool p_minimize, bool p_maximize) {
	add_theme_constant_override("separation", 0);
	for (Button **button : { &minimize_button, &maximize_button, &close_button }) {
		*button = memnew(Button);
		(*button)->set_theme_type_variation(SceneStringName(FlatButton));
		(*button)->set_custom_minimum_size(Size2(40, 0) * EDSCALE);
		(*button)->set_icon_alignment(HORIZONTAL_ALIGNMENT_CENTER);
		(*button)->set_focus_mode(FOCUS_NONE);
		add_child(*button);
	}
	minimize_button->set_accessibility_name(TTRC("Minimize"));
	maximize_button->set_accessibility_name(TTRC("Maximize"));
	close_button->set_accessibility_name(TTRC("Close"));
	minimize_button->connect(SceneStringName(pressed), callable_mp(this, &EditorWindowControls::_minimize));
	maximize_button->connect(SceneStringName(pressed), callable_mp(this, &EditorWindowControls::_maximize));
	close_button->connect(SceneStringName(pressed), callable_mp(this, &EditorWindowControls::_close));
	minimize_button->set_visible(p_minimize);
	maximize_button->set_visible(p_maximize);
	set_process(true);
}

void EditorWindowEdges::_edge_input(const Ref<InputEvent> &p_event, int p_edge) {
	Ref<InputEventMouseButton> mb = p_event;
	if (mb.is_valid() && mb->is_pressed() && mb->get_button_index() == MouseButton::LEFT) {
		DisplayServer::get_singleton()->window_start_resize(DisplayServerEnums::WindowResizeEdge(p_edge), get_window()->get_window_id());
		accept_event();
	}
}

void EditorWindowEdges::_notification(int p_what) {
	if (p_what == NOTIFICATION_PROCESS) {
		const Window *w = get_window();
		if (!w->is_visible()) {
			return;
		}
		const bool maximized = w->get_mode() != Window::MODE_WINDOWED || EditorWindowFrame::is_maximized(w);
		set_visible(!maximized);
		// Windows does not know that a borderless window fills the screen, so its corners are squared here.
		const int window_id = w->get_window_id();
		if (window_id != corners_window_id || maximized != corners_maximized) {
			corners_window_id = window_id;
			corners_maximized = maximized;
			EditorWindowFrame::round_corners(window_id, !maximized);
		}
	}
}

EditorWindowEdges::EditorWindowEdges() {
	set_mouse_filter(MOUSE_FILTER_IGNORE);
	set_anchors_and_offsets_preset(PRESET_FULL_RECT);
	// The edges are physical, right-to-left languages must not mirror them.
	set_layout_direction(LAYOUT_DIRECTION_LTR);

	// Ordered as DisplayServerEnums::WindowResizeEdge: anchors of each handle and its cursor.
	struct Handle {
		float left, top, right, bottom;
		CursorShape cursor;
	};
	const Handle handles[] = {
		{ 0, 0, 0, 0, CURSOR_FDIAGSIZE },
		{ 0, 0, 1, 0, CURSOR_VSIZE },
		{ 1, 0, 1, 0, CURSOR_BDIAGSIZE },
		{ 0, 0, 0, 1, CURSOR_HSIZE },
		{ 1, 0, 1, 1, CURSOR_HSIZE },
		{ 0, 1, 0, 1, CURSOR_BDIAGSIZE },
		{ 0, 1, 1, 1, CURSOR_VSIZE },
		{ 1, 1, 1, 1, CURSOR_FDIAGSIZE },
	};
	const float size = 5 * EDSCALE;
	for (int i = 0; i < 8; i++) {
		const Handle &handle = handles[i];
		Control *edge = memnew(Control);
		add_child(edge);
		edge->set_anchor_and_offset(SIDE_LEFT, handle.left, handle.left == 1 ? -size : (handle.right == 1 ? size : 0));
		edge->set_anchor_and_offset(SIDE_RIGHT, handle.right, handle.right == 0 ? size : (handle.left == 0 ? -size : 0));
		edge->set_anchor_and_offset(SIDE_TOP, handle.top, handle.top == 1 ? -size : (handle.bottom == 1 ? size : 0));
		edge->set_anchor_and_offset(SIDE_BOTTOM, handle.bottom, handle.bottom == 0 ? size : (handle.top == 0 ? -size : 0));
		edge->set_default_cursor_shape(handle.cursor);
		edge->connect(SceneStringName(gui_input), callable_mp(this, &EditorWindowEdges::_edge_input).bind(i));
	}
	set_process(true);
}

void EditorWindowTitle::_notification(int p_what) {
	if (p_what == NOTIFICATION_DRAW) {
		draw_style_box(get_theme_stylebox(SNAME("PanelForeground"), EditorStringName(EditorStyles)), Rect2(Point2(), get_size()));
	}
}

void EditorWindowTitle::gui_input(const Ref<InputEvent> &p_event) {
	EditorWindowFrame::handle_drag(get_window(), p_event, allow_maximize);
}

void EditorWindowTitle::set_title(const String &p_title) {
	label->set_text(p_title);
}

EditorWindowTitle::EditorWindowTitle(bool p_minimize, bool p_maximize) {
	allow_maximize = p_maximize;
	HBoxContainer *row = memnew(HBoxContainer);
	row->set_mouse_filter(MOUSE_FILTER_PASS);
	add_child(row);

	label = memnew(Label);
	label->set_h_size_flags(SIZE_EXPAND_FILL);
	label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	row->add_child(label);
	row->add_child(memnew(EditorWindowControls(p_minimize, p_maximize)));
}

float EditorDialogTitle::_get_height() const {
	return 32 * EDSCALE;
}

void EditorDialogTitle::_update_panel() {
	if (updating) {
		return;
	}
	updating = true;
	Ref<StyleBox> base = dialog->get_theme_stylebox(SceneStringName(panel));
	if (panel.is_valid() && base == panel) {
		dialog->remove_theme_style_override(SceneStringName(panel));
		base = dialog->get_theme_stylebox(SceneStringName(panel));
	}
	panel = base->duplicate();
	panel->set_content_margin(SIDE_TOP, base->get_margin(SIDE_TOP) + _get_height());
	dialog->add_theme_style_override(SceneStringName(panel), panel);
	updating = false;
}

void EditorDialogTitle::_visibility_changed() {
	set_process(dialog->is_visible());
	if (dialog->is_visible()) {
		EditorSplash::close();
		EditorWindowFrame::round_corners(dialog->get_window_id());
		callable_mp(this, &EditorDialogTitle::_center).call_deferred();
	}
}

void EditorDialogTitle::_center() {
	const Window *main_window = get_tree()->get_root();
	const Rect2i usable = DisplayServer::get_singleton()->screen_get_usable_rect(main_window->get_current_screen());
	const Point2i position = main_window->get_position() + (main_window->get_size() - dialog->get_size()) / 2;
	// The title bar has to stay on screen.
	dialog->set_position(position.min(usable.get_end() - dialog->get_size()).max(usable.position));
}

void EditorDialogTitle::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_READY: {
			dialog->connect(SceneStringName(theme_changed), callable_mp(this, &EditorDialogTitle::_update_panel));
			dialog->connect(SceneStringName(visibility_changed), callable_mp(this, &EditorDialogTitle::_visibility_changed));
			_update_panel();
			_visibility_changed();
		} break;

		case NOTIFICATION_PROCESS: {
			set_title(dialog->atr(dialog->get_title()));
		} break;
	}
}

EditorDialogTitle::EditorDialogTitle(AcceptDialog *p_dialog, bool p_resizable) :
		EditorWindowTitle(false, p_resizable) {
	dialog = p_dialog;
	// Top level controls are ignored by the dialog layout.
	set_as_top_level(true);
	set_anchors_and_offsets_preset(PRESET_TOP_WIDE);
	set_offset(SIDE_BOTTOM, _get_height());
}

void EditorWindowFrame::decorate_dialogs() {
	SceneTree *tree = SceneTree::get_singleton();
	const Callable added = callable_mp_static(&EditorWindowFrame::_node_added);
	if (is_enabled() && !tree->is_connected(SNAME("node_added"), added)) {
		DisplayServer::animate_subwindows = true;
		tree->connect(SNAME("node_added"), added);
	}
}

void EditorWindowFrame::_node_added(Node *p_node) {
	AcceptDialog *dialog = Object::cast_to<AcceptDialog>(p_node);
	if (!dialog || dialog->get_flag(Window::FLAG_BORDERLESS) || dialog->get_flag(Window::FLAG_POPUP) || dialog->get_tree()->get_root()->is_embedding_subwindows()) {
		return;
	}
	// Never touch dialogs which belong to a scene: they render inside a SubViewport.
	for (Node *parent = dialog->get_parent(); parent; parent = parent->get_parent()) {
		if (Object::cast_to<SubViewport>(parent)) {
			return;
		}
	}
	dialog->set_flag(Window::FLAG_BORDERLESS, true);
	callable_mp_static(&EditorWindowFrame::_decorate_dialog).call_deferred(dialog->get_instance_id());
}

void EditorWindowFrame::_decorate_dialog(ObjectID p_dialog) {
	AcceptDialog *dialog = ObjectDB::get_instance<AcceptDialog>(p_dialog);
	if (!dialog) {
		return;
	}
	const bool resizable = !dialog->get_flag(Window::FLAG_RESIZE_DISABLED);
	dialog->add_child(memnew(EditorDialogTitle(dialog, resizable)), false, Node::INTERNAL_MODE_BACK);
	if (resizable) {
		EditorWindowEdges *edges = memnew(EditorWindowEdges);
		edges->set_as_top_level(true);
		dialog->add_child(edges, false, Node::INTERNAL_MODE_BACK);
	}
}
