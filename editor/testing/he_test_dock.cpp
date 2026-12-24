/**************************************************************************/
/*  he_test_dock.cpp                                                      */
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

#include "he_test_dock.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/json.h"
#include "core/io/resource_loader.h"
#include "core/object/callable_mp.h"
#include "editor/debugger/editor_debugger_node.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/editor_string_names.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/file_system/editor_paths.h"
#include "editor/run/editor_run_bar.h"
#include "editor/script/script_editor_plugin.h"
#include "editor/settings/editor_settings.h"
#include "editor/testing/he_test_suite.h"
#include "editor/themes/editor_scale.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/check_box.h"
#include "scene/gui/flow_container.h"
#include "scene/gui/label.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/rich_text_label.h"
#include "scene/gui/split_container.h"
#include "scene/gui/tree.h"
#include "scene/main/timer.h"

static constexpr const char *METADATA_SECTION = "he_tests";

static bool _is_setup(const String &p_id) {
	return p_id.ends_with("::before_all") || p_id.ends_with("::after_all");
}

// Failures out of the tests, such as in `before_all`, need the whole file.
static String _get_target(const String &p_id) {
	return HETestSuite::get_id(p_id.get_slice("::", 0), _is_setup(p_id) ? String() : p_id.get_slice("::", 1).get_slice("[", 0));
}

TreeItem *HETestDock::_get_file_item(const String &p_path) {
	TreeItem **found = items.getptr(p_path);
	if (found) {
		return *found;
	}
	TreeItem *item = tree->create_item(tree->get_root());
	item->set_text(0, p_path.trim_prefix("res://"));
	item->set_metadata(0, p_path);
	item->set_meta("path", p_path);
	item->set_meta("line", 1);
	items[p_path] = item;
	return item;
}

TreeItem *HETestDock::_add_test_item(TreeItem *p_parent, const String &p_id, const String &p_name, int p_line) {
	TreeItem *item = tree->create_item(p_parent);
	item->set_text(0, p_name);
	item->set_metadata(0, p_id);
	item->set_meta("path", p_id.get_slice("::", 0));
	item->set_meta("line", p_line);
	items[p_id] = item;
	return item;
}

void HETestDock::_scan() {
	dirty = false;
	scanned = true;
	const String selected = tree->get_selected() ? String(tree->get_selected()->get_metadata(0)) : String();
	HashSet<String> collapsed;
	for (const KeyValue<String, TreeItem *> &E : items) {
		if (E.value->is_collapsed()) {
			collapsed.insert(E.key);
		}
	}
	tree->clear();
	items.clear();
	tree->create_item();

	Vector<String> paths;
	HETestSuite::find_files("res://", paths);
	HashMap<String, Dictionary> kept;
	int count = 0;
	for (const String &path : paths) {
		const HETestSuite suite = HETestSuite::load(path);
		if (suite.error.is_empty() && suite.tests.is_empty()) {
			continue;
		}
		TreeItem *file = _get_file_item(path);
		file->set_tooltip_text(0, suite.error.is_empty() ? path : path + "\n" + suite.error);
		if (results.has(path)) {
			kept[path] = results[path];
		}
		if (!suite.standalone) {
			for (const HETestSuite::Test &test : suite.tests) {
				const String id = HETestSuite::get_id(path, test.name);
				_add_test_item(file, id, test.name, test.line);
				count++;
			}
			// Cases of tests with parameters are only known after running them.
			for (const KeyValue<String, Dictionary> &E : results) {
				if (!E.key.begins_with(path + "::")) {
					continue;
				}
				const String parent = E.key.get_slice("[", 0);
				if (items.has(E.key)) {
					kept[E.key] = E.value;
				} else if (parent != E.key && items.has(parent)) {
					_add_test_item(items[parent], E.key, E.key.get_slice("::", 1), int(items[parent]->get_meta("line")));
					kept[E.key] = E.value;
				} else if (_is_setup(E.key)) {
					_add_test_item(file, E.key, E.key.get_slice("::", 1), 1);
					kept[E.key] = E.value;
				}
			}
		} else {
			count++;
		}
		file->set_collapsed(collapsed.has(path));
	}
	results = kept;
	for (const KeyValue<String, TreeItem *> &E : items) {
		const Dictionary *result = results.getptr(E.key);
		_update_item(E.value, result ? String((*result)["status"]) : String());
	}
	for (const String &path : paths) {
		_update_file_status(path);
	}
	if (items.has(selected)) {
		items[selected]->select(0);
	}
	expected_count = count;
	_filter_changed(filter->get_text());
	_update_summary();
	_update_buttons();
}

void HETestDock::_files_changed() {
	if (process != 0) {
		dirty = true;
	} else if (is_visible_in_tree()) {
		_scan();
	} else {
		dirty = true;
	}
}

void HETestDock::_update_item(TreeItem *p_item, const String &p_status) {
	StringName icon = SNAME("GuiRadioUnchecked");
	if (p_status == "passed") {
		icon = SNAME("StatusSuccess");
	} else if (p_status == "failed") {
		icon = SNAME("StatusError");
	} else if (p_status == "skipped") {
		icon = SNAME("StatusWarning");
	} else if (p_status == "running") {
		icon = SNAME("Play");
	}
	p_item->set_icon(0, get_editor_theme_icon(icon));
	p_item->set_meta("status", p_status);
	const Dictionary *result = results.getptr(p_item->get_metadata(0));
	const double seconds = result ? double(result->get("seconds", 0.0)) : 0.0;
	p_item->set_text(1, seconds >= 0.001 ? vformat("%s ms", String::num(seconds * 1000, 0)) : String());
}

void HETestDock::_update_file_status(const String &p_path) {
	TreeItem **found = items.getptr(p_path);
	if (!found || !(*found)->get_first_child()) {
		return;
	}
	bool failed = false;
	bool running = false;
	bool pending = false;
	const Dictionary *own = results.getptr(p_path);
	for (TreeItem *item = (*found)->get_first_child(); item; item = item->get_next()) {
		if (item->get_first_child()) {
			bool case_failed = false;
			bool case_running = false;
			for (TreeItem *test_case = item->get_first_child(); test_case; test_case = test_case->get_next()) {
				case_failed = case_failed || String(test_case->get_meta("status", "")) == "failed";
				case_running = case_running || String(test_case->get_meta("status", "")) == "running";
			}
			_update_item(item, case_failed ? "failed" : (case_running ? "running" : "passed"));
		}
		const String status = item->get_meta("status", "");
		failed = failed || status == "failed";
		running = running || status == "running";
		pending = pending || status.is_empty();
	}
	failed = failed || (own && String((*own)["status"]) == "failed");
	_update_item(*found, failed ? "failed" : (running ? "running" : (pending ? "" : "passed")));
}

void HETestDock::_update_buttons() {
	const bool running = process != 0 || debugging;
	bool any_failed = false;
	for (const KeyValue<String, Dictionary> &E : results) {
		any_failed = any_failed || String(E.value["status"]) == "failed";
	}
	run_all->set_disabled(running || items.is_empty());
	run_selected->set_disabled(running || !tree->get_selected());
	debug_selected->set_disabled(running || !tree->get_selected());
	run_failed->set_disabled(running || !any_failed);
	refresh->set_disabled(running);
	stop->set_disabled(process == 0);
}

void HETestDock::_update_summary() {
	int passed = 0;
	int failed = 0;
	int skipped = 0;
	for (const KeyValue<String, Dictionary> &E : results) {
		const String status = E.value["status"];
		passed += status == "passed";
		failed += status == "failed";
		skipped += status == "skipped";
	}
	StringName color = SNAME("font_color");
	String text;
	if (items.is_empty()) {
		text = TTR("No tests yet. Add scripts named \"test_*.gd\" with functions named \"test_*\".");
	} else if (process != 0) {
		text = vformat(TTR("Running: %d done, %d failed."), done_count, failed);
	} else if (passed + failed + skipped == 0) {
		text = vformat(TTRN("%d test found.", "%d tests found.", expected_count), expected_count);
	} else {
		text = vformat(TTR("%d passed, %d failed, %d skipped."), passed, failed, skipped);
		color = failed > 0 ? SNAME("error_color") : SNAME("success_color");
		if (stopped_early) {
			text = TTR("The tests stopped before finishing.") + " " + text;
			color = SNAME("error_color");
		}
	}
	summary->set_text(text);
	summary->add_theme_color_override(SceneStringName(font_color), get_theme_color(color, EditorStringName(Editor)));
}

bool HETestDock::_filter_item(TreeItem *p_item, const String &p_text) {
	const bool matches = p_text.is_empty() || String(p_item->get_metadata(0)).containsn(p_text);
	bool child_matches = false;
	for (TreeItem *item = p_item->get_first_child(); item; item = item->get_next()) {
		child_matches = _filter_item(item, p_text) || child_matches;
	}
	p_item->set_visible(matches || child_matches);
	return matches || child_matches;
}

void HETestDock::_filter_changed(const String &p_text) {
	if (tree->get_root()) {
		for (TreeItem *item = tree->get_root()->get_first_child(); item; item = item->get_next()) {
			_filter_item(item, p_text.strip_edges());
		}
	}
}

void HETestDock::_run(const Vector<String> &p_targets, bool p_debug) {
	if (process != 0) {
		return;
	}
	EditorNode::get_singleton()->save_all_scenes();
	EditorInterface::get_singleton()->get_script_editor()->save_all_scripts();
	save_timer->stop(); // What was just saved is part of this run.
	if (dirty) {
		_scan();
	}

	const String dir = EditorPaths::get_singleton()->get_project_data_dir().path_join("he/tests");
	DirAccess::make_dir_recursive_absolute(dir);
	report_path = dir.path_join("report.jsonl");
	if (FileAccess::exists(report_path)) {
		DirAccess::remove_absolute(report_path);
	}
	report_position = 0;
	run_finished = false;
	stopped_early = false;
	child = 0;
	done_count = 0;
	current_test = String();

	List<String> arguments;
	arguments.push_back("--path");
	arguments.push_back(ProjectSettings::get_singleton()->globalize_path("res://"));
	if (p_debug) {
		EditorDebuggerNode::get_singleton()->start();
		arguments.push_back("--remote-debug");
		arguments.push_back(EditorDebuggerNode::get_singleton()->get_server_uri());
		List<String> breakpoints;
		EditorNode::get_editor_data().get_editor_breakpoints(&breakpoints);
		String list;
		for (const String &breakpoint : breakpoints) {
			list += (list.is_empty() ? "" : ",") + breakpoint.replace(" ", "%20");
		}
		if (!list.is_empty()) {
			arguments.push_back("--breakpoints");
			arguments.push_back(list);
		}
		// Stopping at a breakpoint is not taking too long.
		arguments.push_back("--he-test-timeout");
		arguments.push_back("86400");
	}
	if (p_debug || show_window->is_pressed()) {
		arguments.push_back("--he-test-window");
	}
	arguments.push_back("--he-test-report");
	arguments.push_back(ProjectSettings::get_singleton()->globalize_path(report_path));
	arguments.push_back("--he-test");
	for (const String &target : p_targets) {
		arguments.push_back(target);
	}

	Vector<String> outdated;
	for (const KeyValue<String, TreeItem *> &E : items) {
		bool included = p_targets.is_empty();
		for (const String &target : p_targets) {
			included = included || E.key == target || E.key.begins_with(target + "::") || E.key.begins_with(target + "[");
		}
		if (included) {
			results.erase(E.key);
			_update_item(E.value, String());
			if (E.key.get_slice("::", 1).contains_char('[') || _is_setup(E.key)) {
				outdated.push_back(E.key);
			}
		}
	}
	// These only exist after running, and may not come back.
	for (const String &id : outdated) {
		memdelete(items[id]);
		items.erase(id);
	}
	details->clear();

	const Error err = OS::get_singleton()->create_process(OS::get_singleton()->get_executable_path(), arguments, &process);
	if (err != OK) {
		process = 0;
		if (p_debug) {
			EditorDebuggerNode::get_singleton()->stop();
		}
		summary->set_text(TTR("Can't start the tests."));
		return;
	}
	debugging = p_debug;
	poll_timer->start();
	_update_buttons();
	_update_summary();
}

void HETestDock::_run_all() {
	_run(Vector<String>());
}

void HETestDock::_run_automatically() {
	if (!run_on_save->is_pressed()) {
		return;
	}
	if (process != 0 || EditorRunBar::get_singleton()->is_playing()) {
		save_timer->start(); // Running the tests would stop the game, so they wait.
		return;
	}
	_run_all();
}

void HETestDock::_run_selected() {
	if (tree->get_selected()) {
		_run({ _get_target(tree->get_selected()->get_metadata(0)) });
	}
}

void HETestDock::_debug_selected() {
	if (tree->get_selected()) {
		_run({ _get_target(tree->get_selected()->get_metadata(0)) }, true);
	}
}

void HETestDock::_run_failed() {
	Vector<String> targets;
	for (const KeyValue<String, Dictionary> &E : results) {
		if (String(E.value["status"]) != "failed") {
			continue;
		}
		const String target = _get_target(E.key);
		const String known = items.has(target) ? target : target.get_slice("::", 0);
		if (!targets.has(known)) {
			targets.push_back(known);
		}
	}
	if (!targets.is_empty()) {
		_run(targets);
	}
}

void HETestDock::_kill_processes() {
	if (process != 0) {
		OS::get_singleton()->kill(process);
		process = 0;
	}
	if (child != 0) {
		OS::get_singleton()->kill(child);
		child = 0;
	}
}

void HETestDock::_stop() {
	if (process != 0) {
		_read_report();
		_kill_processes();
		run_finished = true;
		_process_ended();
	}
}

void HETestDock::_read_report() {
	// With safe saving, Windows refuses to open files that another process is writing.
	const bool backup_save = FileAccess::is_backup_save_enabled();
	FileAccess::set_backup_save(false);
	Ref<FileAccess> file = FileAccess::open(report_path, FileAccess::READ);
	FileAccess::set_backup_save(backup_save);
	if (file.is_null() || file->get_length() <= report_position) {
		return;
	}
	file->seek(report_position);
	const Vector<uint8_t> report = file->get_buffer(file->get_length() - report_position);
	int start = 0;
	for (int i = 0; i < report.size(); i++) {
		if (report[i] != '\n') {
			continue;
		}
		const String line = String::utf8(reinterpret_cast<const char *>(report.ptr()) + start, i - start);
		start = i + 1;
		const Variant event = JSON::parse_string(line);
		if (event.get_type() == Variant::DICTIONARY) {
			_process_event(event);
		}
	}
	report_position += start;
}

void HETestDock::_process_event(const Dictionary &p_event) {
	const String type = p_event["event"];
	const String id = p_event.get("id", String());
	if (type == "start") {
		current_test = id;
		if (items.has(id)) {
			_update_item(items[id], "running");
			_update_file_status(id.get_slice("::", 0));
		}
	} else if (type == "child") {
		child = int64_t(p_event["pid"]);
	} else if (type == "result") {
		current_test = String();
		child = 0;
		done_count++;
		results[id] = p_event;
		const String path = id.get_slice("::", 0);
		if (!items.has(id) && id.contains("::")) {
			const String parent = id.get_slice("[", 0);
			TreeItem *parent_item = parent != id && items.has(parent) ? items[parent] : _get_file_item(path);
			TreeItem *item = _add_test_item(parent_item, id, id.get_slice("::", 1), int(parent_item->get_meta("line")));
			if (parent_item != items[path]) {
				parent_item->set_collapsed(p_event["status"] != Variant("failed"));
			}
			_filter_item(item, filter->get_text().strip_edges());
		} else if (!items.has(id)) {
			_get_file_item(path);
		}
		_update_item(items[id], p_event["status"]);
		_update_file_status(path);
		if (tree->get_selected() && String(tree->get_selected()->get_metadata(0)) == id) {
			_show_details(id);
		}
	} else if (type == "finished") {
		run_finished = true;
	}
}

void HETestDock::_process_ended() {
	poll_timer->stop();
	process = 0;
	_kill_processes(); // The other one, if the first crashed.
	if (debugging) {
		EditorDebuggerNode::get_singleton()->stop();
		debugging = false;
	}
	if (!run_finished) {
		// It crashed or closed while running a test.
		if (!current_test.is_empty()) {
			Dictionary failure;
			failure["message"] = TTR("The process closed while running this test.");
			failure["file"] = current_test.get_slice("::", 0);
			failure["line"] = 1;
			Dictionary result;
			result["event"] = "result";
			result["id"] = current_test;
			result["status"] = "failed";
			Array failures;
			failures.push_back(failure);
			result["failures"] = failures;
			_process_event(result);
		}
	} else if (!current_test.is_empty() && items.has(current_test)) {
		_update_item(items[current_test], String());
		_update_file_status(current_test.get_slice("::", 0));
	}
	current_test = String();
	const bool failed_to_run = !run_finished && done_count == 0;
	stopped_early = !run_finished;
	if (dirty) {
		_scan();
	}
	_update_summary();
	_update_buttons();
	if (failed_to_run) {
		summary->set_text(TTR("The tests could not run. Check that the project starts without errors."));
		summary->add_theme_color_override(SceneStringName(font_color), get_theme_color(SNAME("error_color"), EditorStringName(Editor)));
	}

	if (!tree->get_selected()) {
		for (const KeyValue<String, Dictionary> &E : results) {
			if (String(E.value["status"]) == "failed" && items.has(E.key)) {
				items[E.key]->select(0);
				tree->scroll_to_item(items[E.key]);
				break;
			}
		}
	}
}

void HETestDock::_poll() {
	if (process == 0) {
		return;
	}
	const bool running = OS::get_singleton()->is_process_running(process);
	_read_report();
	if (!running) {
		_process_ended();
	} else {
		_update_summary();
	}
}

void HETestDock::_item_selected() {
	_update_buttons();
	if (tree->get_selected()) {
		_show_details(tree->get_selected()->get_metadata(0));
	}
}

void HETestDock::_item_activated() {
	TreeItem *item = tree->get_selected();
	if (!item) {
		return;
	}
	const Dictionary *result = results.getptr(item->get_metadata(0));
	if (result) {
		const Array failures = result->get("failures", Array());
		if (!failures.is_empty()) {
			const Dictionary failure = failures[0];
			_open_location(failure["file"], failure["line"]);
			return;
		}
	}
	_open_location(item->get_meta("path"), item->get_meta("line"));
}

void HETestDock::_open_location(const String &p_path, int p_line) {
	if (!p_path.begins_with("res://") || !ResourceLoader::exists(p_path)) {
		return;
	}
	Ref<Script> script = ResourceLoader::load(p_path);
	if (script.is_valid()) {
		EditorInterface::get_singleton()->edit_script(script, MAX(1, p_line), 0, true);
	}
}

void HETestDock::_meta_clicked(const Variant &p_meta) {
	const Dictionary location = p_meta;
	_open_location(location["file"], location["line"]);
}

void HETestDock::_show_details(const String &p_id) {
	details->clear();
	const Dictionary *found = results.getptr(p_id);
	if (!found) {
		details->add_text(p_id.trim_prefix("res://"));
		return;
	}
	const Dictionary result = *found;
	const Color error_color = get_theme_color(SNAME("error_color"), EditorStringName(Editor));
	const Color muted_color = get_theme_color(SNAME("font_disabled_color"), EditorStringName(Editor));
	const Ref<Font> code_font = get_theme_font(SNAME("source"), EditorStringName(EditorFonts));

	details->add_text(p_id.trim_prefix("res://"));
	details->add_newline();
	const String reason = result.get("reason", String());
	if (!reason.is_empty()) {
		details->push_color(muted_color);
		details->add_text(vformat(TTR("Skipped: %s"), reason));
		details->pop();
		details->add_newline();
	}
	for (const Variant &entry : Array(result.get("failures", Array()))) {
		const Dictionary failure = entry;
		details->add_newline();
		const String source = failure.get("source", String());
		details->push_font(code_font);
		if (!source.is_empty()) {
			details->add_text(source);
			details->add_newline();
		}
		details->push_color(error_color);
		details->add_text(failure["message"]);
		details->pop();
		details->add_newline();
		const String extra = String(failure.get("details", String())).strip_edges();
		if (!extra.is_empty()) {
			details->push_color(muted_color);
			details->add_text(extra);
			details->pop();
			details->add_newline();
		}
		details->pop();
		Dictionary location;
		location["file"] = failure["file"];
		location["line"] = int(failure["line"]);
		details->push_meta(location);
		details->add_text(vformat("%s:%d", String(failure["file"]).trim_prefix("res://"), int(failure["line"])));
		details->pop();
		details->add_newline();
	}
	const String output = String(result.get("output", String())).strip_edges();
	if (!output.is_empty()) {
		details->add_newline();
		details->add_text(TTR("Output"));
		details->add_newline();
		details->push_font(code_font);
		details->push_color(muted_color);
		details->add_text(output);
		details->pop();
		details->pop();
	}
}

void HETestDock::_option_toggled(bool p_pressed) {
	EditorSettings::get_singleton()->set_project_metadata(METADATA_SECTION, "run_on_save", run_on_save->is_pressed());
	EditorSettings::get_singleton()->set_project_metadata(METADATA_SECTION, "show_window", show_window->is_pressed());
}

void HETestDock::_resource_saved(const Ref<Resource> &p_resource) {
	Ref<Script> script = p_resource;
	if (script.is_null()) {
		return;
	}
	dirty = true;
	if (run_on_save->is_pressed()) {
		save_timer->start();
	} else if (process == 0 && is_visible_in_tree()) {
		callable_mp(this, &HETestDock::_files_changed).call_deferred();
	}
}

void HETestDock::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_READY: {
			EditorFileSystem::get_singleton()->connect("filesystem_changed", callable_mp(this, &HETestDock::_files_changed));
			EditorNode::get_singleton()->connect("resource_saved", callable_mp(this, &HETestDock::_resource_saved));
		} break;
		case NOTIFICATION_VISIBILITY_CHANGED: {
			if (is_visible_in_tree() && dirty && process == 0 && !EditorFileSystem::get_singleton()->is_scanning()) {
				callable_mp(this, &HETestDock::_files_changed).call_deferred();
			}
		} break;
		case NOTIFICATION_THEME_CHANGED: {
			run_all->set_button_icon(get_editor_theme_icon(SNAME("Play")));
			debug_selected->set_button_icon(get_editor_theme_icon(SNAME("Debug")));
			stop->set_button_icon(get_editor_theme_icon(SNAME("Stop")));
			refresh->set_button_icon(get_editor_theme_icon(SNAME("Reload")));
			filter->set_right_icon(get_editor_theme_icon(SNAME("Search")));
			for (const KeyValue<String, TreeItem *> &E : items) {
				_update_item(E.value, E.value->get_meta("status", ""));
			}
			if (scanned) {
				_update_summary();
			}
		} break;
		case NOTIFICATION_PREDELETE: {
			_kill_processes(); // Not when leaving the tree, since docks do it when they are moved.
		} break;
	}
}

HETestDock::HETestDock() {
	set_name("Tests");
	set_icon_name("StatusSuccess");
	set_default_slot(EditorDock::DOCK_SLOT_BOTTOM);
	set_available_layouts(EditorDock::DOCK_LAYOUT_HORIZONTAL | EditorDock::DOCK_LAYOUT_FLOATING);

	VBoxContainer *box = memnew(VBoxContainer);
	add_child(box);

	HFlowContainer *bar = memnew(HFlowContainer);
	box->add_child(bar);

	run_all = memnew(Button);
	run_all->set_text(TTRC("Run All"));
	run_all->connect(SceneStringName(pressed), callable_mp(this, &HETestDock::_run_all));
	bar->add_child(run_all);

	run_selected = memnew(Button);
	run_selected->set_text(TTRC("Run Selected"));
	run_selected->connect(SceneStringName(pressed), callable_mp(this, &HETestDock::_run_selected));
	bar->add_child(run_selected);

	run_failed = memnew(Button);
	run_failed->set_text(TTRC("Run Failed"));
	run_failed->connect(SceneStringName(pressed), callable_mp(this, &HETestDock::_run_failed));
	bar->add_child(run_failed);

	debug_selected = memnew(Button);
	debug_selected->set_tooltip_text(TTRC("Debug the selected test, stopping at breakpoints and errors."));
	debug_selected->set_accessibility_name(TTRC("Debug Selected"));
	debug_selected->connect(SceneStringName(pressed), callable_mp(this, &HETestDock::_debug_selected));
	bar->add_child(debug_selected);

	stop = memnew(Button);
	stop->set_tooltip_text(TTRC("Stop the tests."));
	stop->set_accessibility_name(TTRC("Stop"));
	stop->connect(SceneStringName(pressed), callable_mp(this, &HETestDock::_stop));
	bar->add_child(stop);

	refresh = memnew(Button);
	refresh->set_tooltip_text(TTRC("Look for tests again."));
	refresh->set_accessibility_name(TTRC("Refresh"));
	refresh->connect(SceneStringName(pressed), callable_mp(this, &HETestDock::_scan));
	bar->add_child(refresh);

	filter = memnew(LineEdit);
	filter->set_placeholder(TTRC("Filter Tests"));
	filter->set_accessibility_name(TTRC("Filter Tests"));
	filter->set_custom_minimum_size(Size2(180 * EDSCALE, 0));
	filter->set_clear_button_enabled(true);
	filter->connect(SceneStringName(text_changed), callable_mp(this, &HETestDock::_filter_changed));
	bar->add_child(filter);

	run_on_save = memnew(CheckBox);
	run_on_save->set_text(TTRC("Run on Save"));
	run_on_save->set_pressed(EditorSettings::get_singleton()->get_project_metadata(METADATA_SECTION, "run_on_save", false));
	run_on_save->connect(SceneStringName(toggled), callable_mp(this, &HETestDock::_option_toggled));
	bar->add_child(run_on_save);

	show_window = memnew(CheckBox);
	show_window->set_text(TTRC("Show Window"));
	show_window->set_tooltip_text(TTRC("Tests run without a window or rendering by default, which is faster."));
	show_window->set_pressed(EditorSettings::get_singleton()->get_project_metadata(METADATA_SECTION, "show_window", false));
	show_window->connect(SceneStringName(toggled), callable_mp(this, &HETestDock::_option_toggled));
	bar->add_child(show_window);

	summary = memnew(Label);
	summary->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	box->add_child(summary);

	split = memnew(HSplitContainer);
	split->set_v_size_flags(SIZE_EXPAND_FILL);
	box->add_child(split);

	tree = memnew(Tree);
	tree->set_custom_minimum_size(Size2(260, 180) * EDSCALE);
	tree->set_h_size_flags(SIZE_EXPAND_FILL);
	tree->set_hide_root(true);
	tree->set_columns(2);
	tree->set_column_expand(1, false);
	tree->set_column_custom_minimum_width(1, 80 * EDSCALE);
	tree->set_accessibility_name(TTRC("Tests"));
	tree->connect(SceneStringName(item_selected), callable_mp(this, &HETestDock::_item_selected));
	tree->connect("item_activated", callable_mp(this, &HETestDock::_item_activated));
	split->add_child(tree);

	details = memnew(RichTextLabel);
	details->set_h_size_flags(SIZE_EXPAND_FILL);
	details->set_custom_minimum_size(Size2(260, 0) * EDSCALE);
	details->set_selection_enabled(true);
	details->set_context_menu_enabled(true);
	details->connect("meta_clicked", callable_mp(this, &HETestDock::_meta_clicked));
	split->add_child(details);

	poll_timer = memnew(Timer);
	poll_timer->set_wait_time(0.1);
	poll_timer->connect("timeout", callable_mp(this, &HETestDock::_poll));
	add_child(poll_timer);

	save_timer = memnew(Timer);
	save_timer->set_wait_time(0.5);
	save_timer->set_one_shot(true);
	save_timer->connect("timeout", callable_mp(this, &HETestDock::_run_automatically));
	add_child(save_timer);

	_update_buttons();
}
