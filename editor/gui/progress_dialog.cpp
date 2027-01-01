/**************************************************************************/
/*  progress_dialog.cpp                                                   */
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

#include "progress_dialog.h"

#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "core/os/thread.h"
#include "editor/editor_main_screen.h"
#include "editor/editor_node.h"
#include "editor/gui/editor_splash.h"
#include "editor/themes/editor_scale.h"
#include "main/main.h"
#include "scene/gui/panel_container.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "servers/display/display_server.h"

void BackgroundProgress::_add_task(const String &p_task, const String &p_label, int p_steps) {
	_THREAD_SAFE_METHOD_
	ERR_FAIL_COND_MSG(tasks.has(p_task), "Task '" + p_task + "' already exists.");
	BackgroundProgress::Task t;
	t.hb = memnew(HBoxContainer);
	Label *l = memnew(Label);
	l->set_text(p_label + " ");
	t.hb->add_child(l);
	t.progress = memnew(ProgressBar);
	t.progress->set_theme_type_variation("PopupProgressBar");
	t.progress->set_max(p_steps);
	t.progress->set_value(p_steps);
	Control *ec = memnew(Control);
	ec->set_h_size_flags(SIZE_EXPAND_FILL);
	ec->set_v_size_flags(SIZE_EXPAND_FILL);
	t.progress->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	ec->add_child(t.progress);
	ec->set_custom_minimum_size(Size2(80, 5) * EDSCALE);
	t.hb->add_child(ec);

	add_child(t.hb);

	tasks[p_task] = t;
}

void BackgroundProgress::_update() {
	_THREAD_SAFE_METHOD_

	for (const KeyValue<String, int> &E : updates) {
		if (tasks.has(E.key)) {
			_task_step(E.key, E.value);
		}
	}

	updates.clear();
}

void BackgroundProgress::_task_step(const String &p_task, int p_step) {
	_THREAD_SAFE_METHOD_

	ERR_FAIL_COND(!tasks.has(p_task));

	Task &t = tasks[p_task];
	if (p_step < 0) {
		t.progress->set_value(t.progress->get_value() + 1);
	} else {
		t.progress->set_value(p_step);
	}
}

void BackgroundProgress::_end_task(const String &p_task) {
	_THREAD_SAFE_METHOD_

	ERR_FAIL_COND(!tasks.has(p_task));
	Task &t = tasks[p_task];

	memdelete(t.hb);
	tasks.erase(p_task);
}

void BackgroundProgress::add_task(const String &p_task, const String &p_label, int p_steps) {
	callable_mp(this, &BackgroundProgress::_add_task).call_deferred(p_task, p_label, p_steps);
}

void BackgroundProgress::task_step(const String &p_task, int p_step) {
	//this code is weird, but it prevents deadlock.
	bool no_updates = true;
	{
		_THREAD_SAFE_METHOD_
		no_updates = updates.is_empty();
	}

	if (no_updates) {
		callable_mp(this, &BackgroundProgress::_update).call_deferred();
	}

	{
		_THREAD_SAFE_METHOD_
		updates[p_task] = p_step;
	}
}

void BackgroundProgress::end_task(const String &p_task) {
	callable_mp(this, &BackgroundProgress::_end_task).call_deferred(p_task);
}

////////////////////////////////////////////////

ProgressDialog *ProgressDialog::singleton = nullptr;
bool ProgressDialog::background_scope = false;
int ProgressDialog::background_frames = 0;

void ProgressDialog::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_PROCESS: {
			_run_deferred_calls();
		} break;
		case NOTIFICATION_VISIBILITY_CHANGED: {
			Window *base_window = get_window();
			if (base_window) {
				base_window->set_taskbar_progress_value(0.0);
				if (is_visible()) {
					base_window->set_taskbar_progress_state(DisplayServerEnums::PROGRESS_STATE_NORMAL);
				} else {
					base_window->set_taskbar_progress_state(DisplayServerEnums::PROGRESS_STATE_NOPROGRESS);
				}
			}
		} break;
		case NOTIFICATION_THEME_CHANGED: {
			Ref<StyleBox> style = main->get_theme_stylebox(SceneStringName(panel), SNAME("PopupMenu"));
			main_border_size = style->get_minimum_size();
			main->set_offset(SIDE_LEFT, style->get_margin(SIDE_LEFT));
			main->set_offset(SIDE_RIGHT, -style->get_margin(SIDE_RIGHT));
			main->set_offset(SIDE_TOP, style->get_margin(SIDE_TOP));
			main->set_offset(SIDE_BOTTOM, -style->get_margin(SIDE_BOTTOM));

			center_panel->add_theme_style_override(SceneStringName(panel), get_theme_stylebox(SceneStringName(panel), "PopupPanel"));
		} break;
	}
}

void ProgressDialog::input(const Ref<InputEvent> &p_event) {
	last_input_tick = OS::get_singleton()->get_ticks_usec();
}

bool ProgressDialog::is_background_frame() {
	return background_frames > 0 && Thread::is_main_thread();
}

void ProgressDialog::queue_call(const Callable &p_callable, bool p_background) {
	ERR_FAIL_NULL(singleton);
	for (const DeferredCall &call : singleton->deferred_calls) {
		if (call.callable == p_callable) {
			return;
		}
	}
	singleton->deferred_calls.push_back({ p_callable, p_background });
	singleton->set_process(true);
}

bool ProgressDialog::defer_call(const Callable &p_callable, bool p_background) {
	if (!singleton || !is_background_frame()) {
		return false;
	}
	queue_call(p_callable, p_background);
	return true;
}

void ProgressDialog::_run_deferred_calls() {
	if (running_deferred_calls || background_frames > 0 || !tasks.is_empty()) {
		return;
	}
	running_deferred_calls = true;
	while (!deferred_calls.is_empty()) {
		const DeferredCall call = deferred_calls.front()->get();
		deferred_calls.pop_front();
		BackgroundScope scope(call.background);
		call.callable.call();
	}
	running_deferred_calls = false;
	set_process(false);
}

bool ProgressDialog::_has_blocking_tasks() const {
	for (const KeyValue<String, Task> &E : tasks) {
		if (E.value.blocking) {
			return true;
		}
	}
	return false;
}

void ProgressDialog::_update_ui() {
	// Run main loop for two frames.
	if (is_inside_tree()) {
		const bool background = !_has_blocking_tasks();
		BackgroundScope scope(false);
		background_frames += background ? 1 : 0;
		DisplayServer::get_singleton()->process_events();
		Main::iteration();
		background_frames -= background ? 1 : 0;
	}
}

void ProgressDialog::_set_blocking(bool p_blocking) {
	if (blocking == p_blocking) {
		return;
	}
	blocking = p_blocking;
	set_mouse_filter(p_blocking ? MOUSE_FILTER_STOP : MOUSE_FILTER_IGNORE);

	// Activate processing of all inputs in EditorNode, and the EditorNode::input method
	// will discard every key input.
	if (EditorNode::get_singleton()) {
		EditorNode::get_singleton()->set_process_input(p_blocking);
	}
	// Disable all other windows to prevent interaction with them.
	for (ObjectID wid : host_windows) {
		Window *w = ObjectDB::get_instance<Window>(wid);
		if (w) {
			w->set_process_mode(p_blocking ? PROCESS_MODE_DISABLED : PROCESS_MODE_INHERIT);
		}
	}
}

void ProgressDialog::_update_margins() {
	const int margin = 12 * EDSCALE;
	Point2 end = Point2(margin, margin);

	// In the main window, stay in the corner of the viewport, without covering the docks.
	const Control *main_screen = EditorNode::get_singleton() && EditorNode::get_editor_main_screen() ? EditorNode::get_editor_main_screen()->get_control() : nullptr;
	if (main_screen && main_screen->is_visible_in_tree() && main_screen->get_window() == get_window()) {
		const Rect2 rect = main_screen->get_global_rect();
		const Size2 window_size = get_window()->get_size();
		if (rect.size.x > center_panel->get_custom_minimum_size().x) {
			end.x += MAX(0, is_layout_rtl() ? rect.position.x : window_size.x - rect.get_end().x);
			end.y += MAX(0, window_size.y - rect.get_end().y);
		}
	}

	const bool rtl = is_layout_rtl();
	add_theme_constant_override(SNAME("margin_left"), rtl ? int(end.x) : 0);
	add_theme_constant_override(SNAME("margin_right"), rtl ? 0 : int(end.x));
	add_theme_constant_override(SNAME("margin_bottom"), int(end.y));
}

Rect2 ProgressDialog::get_panel_rect() const {
	return is_visible_in_tree() ? center_panel->get_global_rect() : Rect2();
}

void ProgressDialog::_popup() {
	// The editor splash reports progress while it is up.
	if (EditorSplash::is_active()) {
		return;
	}

	const bool was_blocking = blocking;
	_set_blocking(_has_blocking_tasks());

	Size2 ms = main->get_combined_minimum_size();
	ms.width = MAX(320 * EDSCALE, ms.width);
	ms += main_border_size;

	center_panel->set_custom_minimum_size(ms);

	if (!blocking) {
		// Don't show tasks that end right away.
		if (background_start_tick == 0) {
			background_start_tick = OS::get_singleton()->get_ticks_usec();
		}
		if (!is_visible() && OS::get_singleton()->get_ticks_usec() - background_start_tick < 300000) {
			return;
		}
	}

	if (is_visible() && was_blocking == blocking && !blocking) {
		_update_margins();
	} else if (is_ready()) {
		_reparent_and_show();
	} else {
		callable_mp(this, &ProgressDialog::_reparent_and_show).call_deferred();
	}
}

void ProgressDialog::_reparent_and_show() {
	Window *root = SceneTree::get_singleton()->get_root();
	Window *current_window = blocking ? root->get_last_exclusive_window() : root;
	ERR_FAIL_NULL(current_window);
	if (get_parent() != current_window) {
		reparent(current_window);
	}

	if (blocking) {
		// Ensures that events are properly released before the dialog blocks input.
		bool window_is_input_disabled = current_window->is_input_disabled();
		current_window->set_disable_input(!window_is_input_disabled);
		current_window->set_disable_input(window_is_input_disabled);
	}

	_update_margins();
	show();
}

void ProgressDialog::add_task(const String &p_task, const String &p_label, int p_steps, bool p_can_cancel) {
	if (MessageQueue::get_singleton()->is_flushing()) {
		ERR_PRINT("Do not use progress dialog (task) while flushing the message queue or using call_deferred()!");
		return;
	}

	ERR_FAIL_COND_MSG(tasks.has(p_task), "Task '" + p_task + "' already exists.");
	ProgressDialog::Task t;
	t.blocking = !background_scope;
	t.vb = memnew(VBoxContainer);
	VBoxContainer *vb2 = memnew(VBoxContainer);
	t.vb->add_margin_child(p_label, vb2);
	t.progress = memnew(ProgressBar);
	t.progress->set_theme_type_variation("PopupProgressBar");
	t.progress->set_max(p_steps);
	t.progress->set_value(0);
	vb2->add_child(t.progress);
	t.state = memnew(Label);
	t.state->set_clip_text(true);
	vb2->add_child(t.state);
	main->add_child(t.vb);

	tasks[p_task] = t;
	if (p_can_cancel) {
		cancel_hb->show();
	} else {
		cancel_hb->hide();
	}
	cancel_hb->move_to_front();
	canceled = false;
	_popup();
	if (p_can_cancel && blocking) {
		cancel->grab_focus();
	}
	_update_ui();
}

bool ProgressDialog::task_step(const String &p_task, const String &p_state, int p_step, bool p_force_redraw) {
	ERR_FAIL_COND_V(!tasks.has(p_task), canceled);

	Task &t = tasks[p_task];
	if (!p_force_redraw) {
		const uint64_t tus = OS::get_singleton()->get_ticks_usec();
		uint64_t interval = 200000;
		if (!_has_blocking_tasks()) {
			// Drawing takes time from the task, so only draw often while the user is doing something.
			interval = tus - last_input_tick < 1000000 ? 16000 : 100000;
		}
		if (tus - t.last_progress_tick < interval) {
			return canceled;
		}
	}
	if (p_step < 0) {
		t.progress->set_value(t.progress->get_value() + 1);
	} else {
		t.progress->set_value(p_step);
	}

	Window *base_window = get_window();
	if (base_window) {
		base_window->set_taskbar_progress_value(t.progress->get_as_ratio());
	}

	t.state->set_text(p_state);
	EditorSplash::set_status(vformat("%s (%d%%)", p_state, int(t.progress->get_as_ratio() * 100)));
	if (!_has_blocking_tasks()) {
		_popup();
	}
	_update_ui();
	// Count the time since the frame ended, so a slow frame doesn't stop the task from advancing.
	t.last_progress_tick = OS::get_singleton()->get_ticks_usec();

	return canceled;
}

void ProgressDialog::set_task_indeterminate(const String &p_task, bool p_indeterminate) {
	ERR_FAIL_COND(!tasks.has(p_task));
	tasks[p_task].progress->set_indeterminate(p_indeterminate);
}

void ProgressDialog::set_task_blocking(const String &p_task, bool p_blocking) {
	ERR_FAIL_COND(!tasks.has(p_task));
	tasks[p_task].blocking = p_blocking;
	_popup();
}

void ProgressDialog::end_task(const String &p_task) {
	ERR_FAIL_COND(!tasks.has(p_task));
	Task &t = tasks[p_task];

	memdelete(t.vb);
	tasks.erase(p_task);

	if (tasks.is_empty()) {
		hide();
		_set_blocking(false);
		background_start_tick = 0;
	} else {
		_popup();
	}
}

void ProgressDialog::add_host_window(ObjectID p_window) {
	host_windows.push_back(p_window);
}

void ProgressDialog::remove_host_window(ObjectID p_window) {
	host_windows.erase(p_window);
}

void ProgressDialog::_cancel_pressed() {
	canceled = true;
}

ProgressDialog::ProgressDialog() {
	// Cover the entire screen to prevent the user from interacting with the Editor during the tasks that block it.
	set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	set_mouse_filter(MOUSE_FILTER_IGNORE);
	// Be sure it's the top most component.
	set_z_index(RSE::CANVAS_ITEM_Z_MAX);
	singleton = this;
	hide();
	set_process_input(true);

	center_panel = memnew(PanelContainer);
	add_child(center_panel);
	center_panel->set_h_size_flags(SIZE_SHRINK_END);
	center_panel->set_v_size_flags(SIZE_SHRINK_END);

	main = memnew(VBoxContainer);
	center_panel->add_child(main);

	cancel_hb = memnew(HBoxContainer);
	main->add_child(cancel_hb);
	cancel_hb->hide();
	cancel = memnew(Button);
	cancel_hb->add_spacer();
	cancel_hb->add_child(cancel);
	cancel->set_text(TTR("Cancel"));
	cancel_hb->add_spacer();
	cancel->connect(SceneStringName(pressed), callable_mp(this, &ProgressDialog::_cancel_pressed));
}

ProgressDialog::~ProgressDialog() {
	singleton = nullptr;
}
