/**************************************************************************/
/*  editor_header.cpp                                                     */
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

#include "editor_header.h"

#include "core/config/project_settings.h"
#include "core/object/callable_mp.h"
#include "core/version.h"
#include "editor/editor_string_names.h"
#include "editor/gui/editor_window_frame.h"
#include "editor/themes/editor_scale.h"
#include "scene/gui/label.h"
#include "scene/gui/tab_bar.h"
#include "scene/main/window.h"
#include "servers/display/display_server.h"

// Positions in the 48x48 space of the logo icon.
static constexpr float LOGO_SIZE = 48;
static const Vector2 EYES[] = { Vector2(14.02, 24.66), Vector2(33.99, 24.66) };
static const Vector2 RESTING_LOOK = Vector2(0.37, 0.28);
static constexpr float PUPIL_RADIUS = 2.65;
static constexpr float PUPIL_TRAVEL = 1.55;
static constexpr float ATTENTION_DISTANCE = 130;

Vector2 EditorHeaderLogo::_get_target_look() const {
	const Vector2 mouse = Vector2(DisplayServer::get_singleton()->mouse_get_position()) - get_screen_position();
	const Vector2 from_center = mouse - get_size() / 2;
	if (from_center.length() > ATTENTION_DISTANCE * EDSCALE) {
		return RESTING_LOOK;
	}
	// Full travel once the mouse is past the eyes, centered when it is right between them.
	return (from_center / (16 * EDSCALE)).limit_length() * PUPIL_TRAVEL;
}

void EditorHeaderLogo::_draw_eyes() {
	const Ref<Texture2D> icon = get_texture();
	if (icon.is_null()) {
		return;
	}
	const float scale = icon->get_width() / LOGO_SIZE;
	const Vector2 origin = ((get_size() - icon->get_size()) / 2).floor();
	for (const Vector2 &eye : EYES) {
		draw_circle(origin + (eye + look) * scale, PUPIL_RADIUS * scale, Color::html("#414042"), true, -1.0, true);
	}
}

void EditorHeaderLogo::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_PROCESS: {
			const Vector2 target = _get_target_look();
			if (!look.is_equal_approx(target)) {
				look = look.distance_to(target) < 0.02 ? target : look.lerp(target, 1.0 - Math::exp(-20.0 * get_process_delta_time()));
				queue_redraw();
			}
		} break;

		case NOTIFICATION_DRAW: {
			_draw_eyes();
		} break;
	}
}

EditorHeaderLogo::EditorHeaderLogo() {
	look = RESTING_LOOK;
	set_process(true);
}

void EditorHeader::_update_project_name() {
	// There is no menu row on Android.
	if (project_name) {
		project_name->set_text(GLOBAL_GET("application/config/name"));
	}
}

void EditorHeader::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_THEME_CHANGED: {
			logo->set_texture(get_theme_icon(SNAME("HaumeaHeaderLogo"), EditorStringName(EditorIcons)));
			_update_project_name();
		} break;
	}
}

void EditorHeader::gui_input(const Ref<InputEvent> &p_event) {
	if (!EditorWindowFrame::is_enabled()) {
		return;
	}
	// Double clicking the tab bar already creates a new scene.
	EditorWindowFrame::handle_drag(get_window(), p_event, !Object::cast_to<TabBar>(get_viewport()->gui_get_hovered_control()));
}

void EditorHeader::add_menu_row(Control *p_control) {
	HBoxContainer *row = memnew(HBoxContainer);
	Label *version = memnew(Label);
	version->set_text("Godot HE v" GODOT_VERSION_FULL_CONFIG);
	version->set_auto_translate_mode(AUTO_TRANSLATE_MODE_DISABLED);
	row->add_child(version);
	p_control->set_h_size_flags(SIZE_EXPAND_FILL);
	row->add_child(p_control);

	project_name = memnew(Label);
	project_name->set_auto_translate_mode(AUTO_TRANSLATE_MODE_DISABLED);
	row->add_child(project_name);
	end_spacer = memnew(Control);
	end_spacer->set_mouse_filter(MOUSE_FILTER_IGNORE);
	end_spacer->hide();
	row->add_child(end_spacer);
	if (EditorWindowFrame::is_enabled()) {
		row->add_child(memnew(EditorWindowControls));
	}

	rows->add_child(row);
	rows->move_child(row, 0);
}

void EditorHeader::add_document_control(Control *p_control) {
	document_row->add_child(p_control);
}

// The room for the buttons that macOS draws over the window. They stay on the left in right-to-left languages
// if the system uses another one.
void EditorHeader::set_window_buttons_margins(int p_start, int p_end) {
	start_spacer->set_custom_minimum_size(Size2(p_start, 0));
	start_spacer->set_visible(p_start > 0);
	if (end_spacer) {
		end_spacer->set_custom_minimum_size(Size2(p_end, 0));
		end_spacer->set_visible(p_end > 0);
	}
}

EditorHeader::EditorHeader() {
	set_mouse_filter(MOUSE_FILTER_STOP);
	start_spacer = memnew(Control);
	start_spacer->set_mouse_filter(MOUSE_FILTER_IGNORE);
	start_spacer->hide();
	add_child(start_spacer);

	logo = memnew(EditorHeaderLogo);
	logo->set_stretch_mode(TextureRect::STRETCH_KEEP_CENTERED);
	logo->set_custom_minimum_size(Size2(60, 0) * EDSCALE);
	logo->set_mouse_filter(MOUSE_FILTER_IGNORE);
	add_child(logo);

	rows = memnew(VBoxContainer);
	rows->set_h_size_flags(SIZE_EXPAND_FILL);
	add_child(rows);

	document_row = memnew(HBoxContainer);
	rows->add_child(document_row);

	ProjectSettings::get_singleton()->connect("settings_changed", callable_mp(this, &EditorHeader::_update_project_name));
}
