/**************************************************************************/
/*  editor_he_widgets.cpp                                                 */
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

#include "editor_he_widgets.h"

#include "core/config/engine.h"
#include "core/object/callable_mp.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/editor_string_names.h"
#include "editor/run/editor_run.h"
#include "editor/run/game_view_plugin.h"
#include "editor/settings/editor_feature_profile.h"
#include "scene/gui/label.h"
#include "scene/gui/popup_menu.h"
#include "scene/gui/separator.h"

void EditorHEButton::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_THEME_CHANGED: {
			if (!icon_name.is_empty()) {
				set_button_icon(get_theme_icon(icon_name, EditorStringName(EditorIcons)));
			}
		} break;
	}
}

void EditorHEButton::_update_3d_visibility() {
	set_visible(is_3d_view_enabled());
}

bool EditorHEButton::is_3d_view_enabled() {
	const Ref<EditorFeatureProfile> profile = EditorFeatureProfileManager::get_singleton()->get_current_profile();
	return profile.is_null() || !profile->is_feature_disabled(EditorFeatureProfile::FEATURE_3D);
}

EditorHEButton *EditorHEButton::create(const String &p_text, const StringName &p_icon_name, const String &p_tooltip) {
	EditorHEButton *button = memnew(EditorHEButton);
	button->set_text(p_text);
	button->set_tooltip_text(p_tooltip);
	button->set_accessibility_name(p_tooltip);
	button->set_theme_type_variation(SceneStringName(FlatButton));
	button->set_focus_mode(FOCUS_ACCESSIBILITY);
	button->icon_name = p_icon_name;
	return button;
}

static void _save_scene() {
	EditorNode::get_singleton()->trigger_menu_option(EditorNode::SCENE_SAVE_SCENE, false);
}

static void _switch_view(const String &p_view) {
	EditorInterface::get_singleton()->set_main_screen_editor(p_view);
}

void EditorHEButton::add_view_switch(Control *p_toolbar, const String &p_current) {
	HBoxContainer *group = memnew(HBoxContainer);
	group->add_theme_constant_override("separation", 0);
	for (const String &view : { String("2D"), String("3D") }) {
		EditorHEButton *button = create(view, StringName(), String());
		button->set_auto_translate_mode(AUTO_TRANSLATE_MODE_DISABLED);
		button->set_tooltip_text(view);
		button->set_accessibility_name(view);
		if (view == p_current) {
			// Each view has its own toolbar, so only this button is ever shown as selected.
			button->set_toggle_mode(true);
			button->set_pressed_no_signal(true);
			button->set_mouse_filter(MOUSE_FILTER_IGNORE);
			button->set_focus_mode(FOCUS_NONE);
		} else if (view == "3D") {
			EditorFeatureProfileManager::get_singleton()->connect("current_feature_profile_changed", callable_mp(button, &EditorHEButton::_update_3d_visibility));
		}
		button->connect(SceneStringName(pressed), callable_mp_static(&_switch_view).bind(view));
		group->add_child(button);
	}
	p_toolbar->add_child(group);
	p_toolbar->add_child(memnew(VSeparator));
}

void EditorHEButton::add_tool_modes(Control *p_toolbar) {
	EditorHEButton *save = create(String(), SNAME("Save"), String());
	save->set_tooltip_text(TTRC("Save Scene"));
	save->set_accessibility_name(TTRC("Save Scene"));
	save->connect(SceneStringName(pressed), callable_mp_static(&_save_scene));
	p_toolbar->add_child(save);
	p_toolbar->add_child(memnew(VSeparator));
}

void EditorHEButton::add_toolbar_status(Control *p_toolbar_margin, Control *p_toolbar) {
	HBoxContainer *row = memnew(HBoxContainer);
	p_toolbar_margin->add_child(row);
	p_toolbar->set_h_size_flags(SIZE_EXPAND_FILL);
	p_toolbar->reparent(row, false);
	row->add_child(memnew(EditorFPSLabel));
}

void EditorFPSLabel::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_PROCESS: {
			label->set_text(vformat("%d FPS", Math::round(Engine::get_singleton()->get_frames_per_second())));
		} break;
	}
}

EditorFPSLabel::EditorFPSLabel() {
	label = memnew(Label);
	label->set_auto_translate_mode(AUTO_TRANSLATE_MODE_DISABLED);
	add_child(label);
	set_process(true);
}

EditorPlaceholderDock::EditorPlaceholderDock(const String &p_name, const StringName &p_icon_name) {
	set_name(p_name);
	set_icon_name(p_icon_name);
	set_default_slot(EditorDock::DOCK_SLOT_BOTTOM);
	set_available_layouts(EditorDock::DOCK_LAYOUT_HORIZONTAL | EditorDock::DOCK_LAYOUT_FLOATING);

	Label *message = memnew(Label);
	message->set_text(vformat(TTR("%s is not implemented yet."), p_name));
	message->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	message->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	message->set_custom_minimum_size(Size2(0, 120));
	add_child(message);
}

void EditorPlayModeButton::_about_to_popup() {
	PopupMenu *menu = get_popup();
	menu->clear();
	const GameView *game_view = GameView::get_singleton();
	if (!game_view) {
		return;
	}

	menu->add_separator(TTRC("Play Mode"));
	// Ids match the embed modes of the game view.
	menu->add_radio_check_item(TTRC("Play in Editor"), GameView::PLAY_IN_EDITOR);
	menu->add_radio_check_item(TTRC("Play in Floating Window"), GameView::PLAY_FLOATING);
	menu->add_radio_check_item(TTRC("Play in Separate Window"), GameView::PLAY_SEPARATE);
	menu->set_item_disabled(menu->get_item_index(GameView::PLAY_FLOATING), !EditorNode::get_singleton()->is_multi_window_enabled());
	menu->set_item_checked(menu->get_item_index(game_view->get_play_mode()), true);

	if (EditorRun::native_prepare_callback) {
		menu->add_separator(TTRC("Scripts"));
		menu->add_check_item(TTRC("Run as Native Code"), MENU_NATIVE);
		menu->set_item_checked(-1, EditorRun::is_native_enabled());
		menu->set_item_tooltip(-1, TTRC("Compile the scripts before running the project, as exports do."));
		menu->add_item(TTRC("Report Slow Script Lines"), MENU_NATIVE_REPORT);
	}
}

void EditorPlayModeButton::_mode_pressed(int p_mode) {
	if (p_mode == MENU_NATIVE) {
		EditorRun::set_native_enabled(!EditorRun::is_native_enabled());
		return;
	}
	if (p_mode == MENU_NATIVE_REPORT) {
		EditorRun::native_report_callback();
		return;
	}
	GameView::get_singleton()->set_play_mode(GameView::PlayMode(p_mode));
}

void EditorPlayModeButton::_notification(int p_what) {
	if (p_what == NOTIFICATION_THEME_CHANGED) {
		set_button_icon(get_theme_icon(SNAME("GuiTabMenuHl"), EditorStringName(EditorIcons)));
	}
}

EditorPlayModeButton::EditorPlayModeButton() {
	set_flat(false);
	set_theme_type_variation("RunBarButton");
	set_tooltip_text(TTRC("Choose where the project runs."));
	set_accessibility_name(TTRC("Play Mode"));
	get_popup()->connect(SNAME("about_to_popup"), callable_mp(this, &EditorPlayModeButton::_about_to_popup));
	get_popup()->connect(SceneStringName(id_pressed), callable_mp(this, &EditorPlayModeButton::_mode_pressed));
}
