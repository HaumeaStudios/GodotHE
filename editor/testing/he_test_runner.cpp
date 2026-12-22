/**************************************************************************/
/*  he_test_runner.cpp                                                    */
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

#include "he_test_runner.h"

#include "core/config/project_settings.h"
#include "core/debugger/engine_debugger.h"
#include "core/io/dir_access.h"
#include "core/io/json.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/os/thread.h"
#include "main/performance.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"

#include <cstdio>
#include <cstdlib>

static String _describe(const Variant &p_value) {
	String text;
	if (p_value.is_string()) {
		text = "\"" + String(p_value).c_escape() + "\"";
	} else {
		text = p_value.stringify();
	}
	return text.length() > 160 ? text.left(157) + "..." : text;
}

static String _source_line(const String &p_file, int p_line) {
	if (p_line <= 0 || !FileAccess::exists(p_file)) {
		return String();
	}
	const PackedStringArray lines = FileAccess::get_file_as_string(p_file).split("\n");
	return p_line <= lines.size() ? lines[p_line - 1].strip_edges() : String();
}

// The two sides of a comparison, if evaluating them again has no side effects.
static bool _split_comparison(const String &p_line, String &r_left, String &r_right) {
	if (!p_line.begins_with("assert(")) {
		return false;
	}
	int depth = 0;
	char32_t quote = 0;
	int end = -1;
	int comparison = -1;
	int comparison_size = 0;
	for (int i = 7; i < p_line.length() && end < 0; i++) {
		const char32_t c = p_line[i];
		if (quote) {
			if (c == '\\') {
				i++;
			} else if (c == quote) {
				quote = 0;
			}
			continue;
		}
		if (c == '"' || c == '\'') {
			quote = c;
		} else if (c == '(' || c == '[' || c == '{') {
			if (c == '(') {
				return false;
			}
			depth++;
		} else if (depth > 0 && (c == ']' || c == '}')) {
			depth--;
		} else if (depth == 0 && (c == ')' || c == ',')) {
			end = i;
		} else if (depth == 0 && comparison < 0) {
			const String two = p_line.substr(i, 2);
			if (two == "==" || two == "!=" || two == "<=" || two == ">=") {
				comparison = i;
				comparison_size = 2;
				i++;
			} else if (c == '<' || c == '>') {
				comparison = i;
				comparison_size = 1;
			}
		}
	}
	if (end < 0 || comparison < 0) {
		return false;
	}
	r_left = p_line.substr(7, comparison - 7).strip_edges();
	r_right = p_line.substr(comparison + comparison_size, end - comparison - comparison_size).strip_edges();
	const String both = " " + r_left + " " + r_right + " ";
	return !both.contains(" and ") && !both.contains(" or ") && !both.contains(" if ") && !both.contains("&&") && !both.contains("||");
}

void HETestRunner::_error_handler(void *p_self, const char *p_function, const char *p_file, int p_line, const char *p_error, const char *p_message, bool p_editor_notify, ErrorHandlerType p_type) {
	HETestRunner *self = static_cast<HETestRunner *>(p_self);
	if (p_type == ERR_HANDLER_WARNING) {
		return;
	}
	const String file = String::utf8(p_file);
	const bool pushed = file.ends_with("variant_utility.cpp");
	const String error = String::utf8(p_error);
	const String message = p_message && p_message[0] ? String::utf8(p_message) : error;

	if (p_type != ERR_HANDLER_SCRIPT && !pushed) {
		// Errors of the engine are not failures on their own, but they usually explain them.
		MutexLock lock(self->capture_mutex);
		if (self->capturing) {
			self->captured_output += vformat("ERROR: %s (%s:%d)\n", message, file, p_line);
		}
		return;
	}

	Failure failure;
	failure.message = message;
	failure.file = file;
	failure.line = p_line;

	for (int i = 0; i < ScriptServer::get_language_count(); i++) {
		ScriptLanguage *language = ScriptServer::get_language(i);
		const Vector<ScriptLanguage::StackInfo> stack = language->debug_get_current_stack_info();
		if (stack.is_empty()) {
			continue;
		}
		failure.file = stack[0].file;
		failure.line = stack[0].line;

		List<String> names;
		List<Variant> values;
		language->debug_get_stack_level_locals(0, &names, &values);
		String locals;
		const List<Variant>::Element *value = values.front();
		for (const String &name : names) {
			if (value) {
				locals += (locals.is_empty() ? "" : ", ") + name + " = " + _describe(value->get());
				value = value->next();
			}
		}

		const String source = _source_line(failure.file, failure.line);
		String left;
		String right;
		if (_split_comparison(source, left, right)) {
			for (const String &side : { left, right }) {
				const String result = language->debug_parse_stack_level_expression(0, side);
				if (!result.is_empty() && result != side) {
					failure.details += vformat("%s = %s\n", side, result.left(300));
				}
			}
		}
		if (!locals.is_empty()) {
			failure.details += "with " + locals + "\n";
		}
		for (int j = 1; j < stack.size(); j++) {
			failure.details += vformat("called from %s:%d in %s()\n", stack[j].file, stack[j].line, stack[j].func);
		}
		break;
	}

	MutexLock lock(self->capture_mutex);
	if (self->capturing) {
		self->captured_failures.push_back(failure);
	}
}

void HETestRunner::_print_handler(void *p_self, const String &p_text, bool p_error, bool p_rich) {
	HETestRunner *self = static_cast<HETestRunner *>(p_self);
	MutexLock lock(self->capture_mutex);
	if (self->capturing && !p_error) {
		self->captured_output += p_text + "\n";
	}
}

bool HETestRunner::parse_options(const List<String> &p_arguments, Options &r_options, String &r_error) {
	for (const List<String>::Element *E = p_arguments.front(); E; E = E->next()) {
		const String argument = E->get();
		if (!argument.begins_with("--he-test")) {
			continue;
		}
		const String value = E->next() && !E->next()->get().begins_with("-") ? E->next()->get() : String();
		if (argument == "--he-test") {
			for (const List<String>::Element *T = E->next(); T && !T->get().begins_with("-"); T = T->next()) {
				r_options.targets.push_back(T->get());
			}
		} else if (argument == "--he-test-list") {
			r_options.list = true;
		} else if (argument == "--he-test-window") {
			r_options.window = true;
		} else if (value.is_empty()) {
			r_error = vformat("Missing value for \"%s\", or unknown option.", argument);
			return false;
		} else if (argument == "--he-test-filter") {
			r_options.filter = value;
		} else if (argument == "--he-test-report") {
			r_options.report = value;
		} else if (argument == "--he-test-junit") {
			r_options.junit = value;
		} else if (argument == "--he-test-timeout") {
			r_options.timeout = MAX(0.1, value.to_float());
		} else {
			r_error = vformat("Unknown option \"%s\".", argument);
			return false;
		}
	}
	return true;
}

void HETestRunner::_print(const String &p_text) const {
	OS::get_singleton()->print("%s\n", p_text.utf8().get_data());
}

void HETestRunner::_emit(const Dictionary &p_event) {
	if (report.is_valid()) {
		const String text = JSON::stringify(p_event);
		String line;
		// The engine leaves some control characters as they are, such as those of colors.
		int start = 0;
		for (int i = 0; i < text.length(); i++) {
			if (text[i] < 0x20) {
				line += text.substr(start, i - start) + "\\u" + String::num_int64(text[i], 16).lpad(4, "0");
				start = i + 1;
			}
		}
		report->store_line(line + text.substr(start));
		report->flush();
	}
}

void HETestRunner::_emit_start(const String &p_id) {
	{
		MutexLock lock(capture_mutex);
		running_id = p_id;
	}
	Dictionary event;
	event["event"] = "start";
	event["id"] = p_id;
	_emit(event);
}

void HETestRunner::_watchdog_function(void *p_self) {
	HETestRunner *self = static_cast<HETestRunner *>(p_self);
	const uint32_t step_msec = 100;
	uint32_t beats = 0;
	uint64_t stuck_msec = 0;
	while (!self->watchdog_exit.is_set()) {
		OS::get_singleton()->delay_usec(step_msec * 1000);
		const uint32_t current = self->watchdog_beats.get();
		const uint64_t limit = self->watchdog_limit_msec.get();
		if (current != beats || limit == 0) {
			beats = current;
			stuck_msec = 0;
			continue;
		}
		stuck_msec += step_msec;
		if (stuck_msec > limit) {
			String id;
			{
				MutexLock lock(self->capture_mutex);
				id = self->running_id;
			}
			self->_print(vformat("FAILED  %s (it never returned, so the tests stop here)", id));
			fflush(stdout);
			std::_Exit(EXIT_FAILED);
		}
	}
}

void HETestRunner::_collect() {
	Vector<String> paths;
	HashMap<String, HashSet<String>> only;
	Vector<String> targets = options.targets;
	if (targets.is_empty()) {
		targets.push_back("res://");
	}
	for (const String &target : targets) {
		const String path = ProjectSettings::get_singleton()->localize_path(target.get_slice("::", 0));
		const String test = target.get_slice_count("::") > 1 ? target.get_slice("::", 1).get_slice("[", 0) : String();
		if (DirAccess::dir_exists_absolute(path)) {
			HETestSuite::find_files(path, paths);
		} else if (FileAccess::exists(path)) {
			if (!paths.has(path)) {
				paths.push_back(path);
			}
			if (!test.is_empty()) {
				only[path].insert(test);
			}
		} else {
			HETestSuite missing;
			missing.path = target;
			missing.error = "The file doesn't exist.";
			suites.push_back(missing);
		}
	}

	HashSet<String> seen;
	for (const String &path : paths) {
		if (seen.has(path)) {
			continue;
		}
		seen.insert(path);
		HETestSuite suite = HETestSuite::load(path);
		const HashSet<String> *names = only.getptr(path);
		Vector<HETestSuite::Test> kept;
		for (const HETestSuite::Test &test : suite.tests) {
			if (names && !names->has(test.name)) {
				continue;
			}
			if (!options.filter.is_empty() && !HETestSuite::get_id(path, test.name).containsn(options.filter)) {
				continue;
			}
			kept.push_back(test);
		}
		suite.tests = kept;
		const bool filtered_error = !options.filter.is_empty() && !path.containsn(options.filter);
		if (!kept.is_empty() || (!suite.error.is_empty() && !filtered_error)) {
			suites.push_back(suite);
		}
	}
}

void HETestRunner::_prepare_cases() {
	cases.clear();
	Object *object = ObjectDB::get_instance(instance_id);
	for (const HETestSuite::Test &test : _suite().tests) {
		Case base;
		base.test = test;
		base.name = test.name;
		if (test.required_arguments == 0) {
			cases.push_back(base);
			continue;
		}

		const String name = test.name.trim_prefix("test_") + "_cases";
		Variant values = _suite().get_constant(name.to_upper());
		if (values.get_type() == Variant::NIL && object && _suite().has_method(name)) {
			values = object->call(name);
		}
		if (!values.is_array()) {
			base.error = vformat("The test has parameters, but there is no \"%s\" constant or \"%s()\" function returning an array.", name.to_upper(), name);
			cases.push_back(base);
			continue;
		}
		const Array list = values;
		for (int i = 0; i < list.size(); i++) {
			Case current = base;
			current.name = vformat("%s[%d]", test.name, i);
			if (list[i].is_array()) {
				current.arguments = list[i];
			} else {
				current.arguments.push_back(list[i]);
			}
			if (current.arguments.size() < test.required_arguments || current.arguments.size() > test.argument_count) {
				current.error = vformat("The case has %d values, but the test has %d parameters.", current.arguments.size(), test.argument_count);
			}
			cases.push_back(current);
		}
	}
}

void HETestRunner::_call_completed(uint64_t p_call) {
	if (p_call == call_id) {
		call_finished = true;
	}
}

bool HETestRunner::_call(const StringName &p_method, const Array &p_arguments) {
	call_id++;
	call_finished = true;
	call_state = Variant();
	call_deadline = OS::get_singleton()->get_ticks_usec() + uint64_t(_suite().get_timeout(options.timeout) * 1000000);
	Object *object = ObjectDB::get_instance(instance_id);
	if (!object || !_suite().has_method(p_method)) {
		return true;
	}
	const uint64_t id = call_id;
	const Variant result = object->callv(p_method, p_arguments);
	Object *state = result.get_validated_object();
	if (state && state->is_class("GDScriptFunctionState")) {
		call_finished = false;
		call_state = result;
		state->connect("completed", callable_mp(this, &HETestRunner::_call_completed).bind(id).unbind(1), CONNECT_ONE_SHOT);
	} else if (!EngineDebugger::is_active() && OS::get_singleton()->get_ticks_usec() > call_deadline) {
		_add_timeout(vformat("Took more than %s seconds.", String::num(_suite().get_timeout(options.timeout))));
	}
	return call_finished;
}

void HETestRunner::_add_timeout(const String &p_message) {
	Failure failure;
	failure.message = p_message;
	failure.file = _suite().path;
	failure.line = case_index >= 0 && case_index < cases.size() ? _case().test.line : 0;
	MutexLock lock(capture_mutex);
	captured_failures.push_back(failure);
}

bool HETestRunner::_is_call_done() {
	if (call_finished) {
		call_state = Variant();
		return true;
	}
	if (OS::get_singleton()->get_ticks_usec() < call_deadline) {
		return false;
	}
	_add_timeout(vformat("Still waiting after %s seconds.", String::num(_suite().get_timeout(options.timeout))));
	call_id++; // Whatever it does from now on doesn't matter.
	call_finished = true;
	call_state = Variant();
	return true;
}

void HETestRunner::_begin_capture() {
	MutexLock lock(capture_mutex);
	captured_failures.clear();
	captured_output = String();
	capturing = true;
}

HETestRunner::Result HETestRunner::_end_capture() {
	MutexLock lock(capture_mutex);
	Result result;
	result.suite = _suite().path;
	result.failures = captured_failures;
	result.output = captured_output;
	result.status = captured_failures.is_empty() ? "passed" : "failed";
	captured_failures.clear();
	captured_output = String();
	capturing = false;
	return result;
}

void HETestRunner::_snapshot_nodes() {
	known_nodes.clear();
	Node *root = get_tree()->get_root();
	for (int i = 0; i < root->get_child_count(); i++) {
		known_nodes.insert(root->get_child(i)->get_instance_id());
	}
	Node *instance = ObjectDB::get_instance<Node>(instance_id);
	if (instance) {
		for (int i = 0; i < instance->get_child_count(); i++) {
			known_nodes.insert(instance->get_child(i)->get_instance_id());
		}
	}
	orphans_before = Performance::get_singleton()->get_monitor(Performance::OBJECT_ORPHAN_NODE_COUNT);
}

void HETestRunner::_free_new_nodes(Node *p_parent) {
	if (!p_parent) {
		return;
	}
	for (int i = p_parent->get_child_count() - 1; i >= 0; i--) {
		Node *child_node = p_parent->get_child(i);
		if (!known_nodes.has(child_node->get_instance_id()) && !child_node->is_queued_for_deletion()) {
			child_node->queue_free();
		}
	}
}

void HETestRunner::_apply_expected_errors(const String &p_test, Result &r_result) const {
	for (const String &expected : _suite().get_expected_errors(p_test)) {
		bool found = false;
		for (int i = r_result.failures.size() - 1; i >= 0; i--) {
			if (r_result.failures[i].message.contains(expected)) {
				r_result.failures.remove_at(i);
				found = true;
			}
		}
		if (!found) {
			Failure failure;
			failure.message = vformat("Expected an error with \"%s\".", expected);
			failure.file = _suite().path;
			failure.line = _suite().script->get_member_line(p_test);
			r_result.failures.push_back(failure);
		}
	}
	r_result.status = r_result.failures.is_empty() ? "passed" : "failed";
}

void HETestRunner::_add_result(Result p_result) {
	const String id = HETestSuite::get_id(p_result.suite, p_result.name);
	results.push_back(p_result);

	Dictionary event;
	event["event"] = "result";
	event["id"] = id;
	event["path"] = p_result.suite;
	event["name"] = p_result.name;
	event["status"] = p_result.status;
	event["reason"] = p_result.reason;
	event["seconds"] = p_result.seconds;
	event["output"] = p_result.output;
	Array failures;
	for (const Failure &failure : p_result.failures) {
		Dictionary entry;
		entry["message"] = failure.message;
		entry["file"] = failure.file;
		entry["line"] = failure.line;
		entry["source"] = _source_line(failure.file, failure.line);
		entry["details"] = failure.details;
		failures.push_back(entry);
	}
	event["failures"] = failures;
	_emit(event);

	String line = p_result.status.to_upper().rpad(8) + id;
	if (!p_result.reason.is_empty()) {
		line += " (" + p_result.reason + ")";
	} else if (p_result.seconds >= 0.1) {
		line += vformat(" (%.2f s)", p_result.seconds);
	}
	_print(line);
}

void HETestRunner::_start_standalone() {
	child_log = OS::get_singleton()->get_temp_path().path_join(vformat("he_test_%d_%d.log", OS::get_singleton()->get_process_id(), suite_index));
	List<String> arguments;
	if (!options.window) {
		arguments.push_back("--headless");
	}
	arguments.push_back("--path");
	arguments.push_back(ProjectSettings::get_singleton()->globalize_path("res://"));
	arguments.push_back("--log-file");
	arguments.push_back(child_log);
	arguments.push_back("--script");
	arguments.push_back(_suite().path);
	case_start = OS::get_singleton()->get_ticks_usec();
	child = 0;
	const Error err = OS::get_singleton()->create_process(OS::get_singleton()->get_executable_path(), arguments, &child);
	if (err != OK) {
		child = 0;
		return;
	}
	// Who stops this process has to stop the other one too.
	Dictionary event;
	event["event"] = "child";
	event["pid"] = child;
	_emit(event);
}

static String get_last_lines(const String &p_text, int p_count) {
	const PackedStringArray lines = p_text.strip_edges(false).split("\n");
	return String("\n").join(lines.slice(MAX(0, lines.size() - p_count)));
}

// These tests only say if they failed, so the reasons are the errors they print.
void HETestRunner::_find_failures(Result &r_result) const {
	const int max_failures = 20;
	const PackedStringArray lines = r_result.output.split("\n");
	for (int i = 0; i < lines.size() && r_result.failures.size() < max_failures; i++) {
		String message;
		for (const char *prefix : { "ERROR: ", "SCRIPT ERROR: ", "USER ERROR: ", "USER SCRIPT ERROR: " }) {
			if (lines[i].begins_with(prefix)) {
				message = lines[i].trim_prefix(prefix).strip_edges();
			}
		}
		if (message.is_empty()) {
			continue;
		}
		Failure failure;
		failure.message = message;
		failure.file = r_result.suite;
		failure.line = 1;
		// The outermost line of the test in the call stack is the check that failed.
		for (int j = i + 1; j < lines.size() && lines[j].begins_with(" "); j++) {
			const int start = lines[j].rfind("(" + r_result.suite + ":");
			if (start >= 0) {
				failure.line = MAX(1, lines[j].substr(start + r_result.suite.length() + 2).to_int());
			}
		}
		r_result.failures.push_back(failure);
	}
}

bool HETestRunner::_poll_standalone() {
	const double seconds = (OS::get_singleton()->get_ticks_usec() - case_start) / 1000000.0;
	// Starting a project takes a while, so these tests get more time.
	const double timeout = _suite().get_timeout(options.timeout * 10);
	const bool running = child != 0 && OS::get_singleton()->is_process_running(child);
	if (running && seconds < timeout) {
		return false;
	}

	Result result;
	result.suite = _suite().path;
	result.seconds = seconds;
	result.status = "passed";
	Failure failure;
	failure.file = _suite().path;
	failure.line = 1;
	if (child == 0) {
		failure.message = "Can't start another process.";
	} else if (running) {
		OS::get_singleton()->kill(child);
		failure.message = vformat("Still running after %s seconds.", String::num(timeout));
	} else {
		const int exit_code = OS::get_singleton()->get_process_exit_code(child);
		if (exit_code != 0) {
			failure.message = vformat("Finished with exit code %d.", exit_code);
		}
	}
	child = 0;
	if (FileAccess::exists(child_log)) {
		result.output = FileAccess::get_file_as_string(child_log);
		DirAccess::remove_absolute(child_log);
	}
	// A script that can't start leaves the exit code at 0.
	if (failure.message.is_empty() && (result.output.contains("SCRIPT ERROR: Parse Error") || result.output.contains("SCRIPT ERROR: Compile Error"))) {
		failure.message = "A script has errors.";
	}
	if (!failure.message.is_empty()) {
		result.status = "failed";
		_find_failures(result);
		failure.details = result.failures.is_empty() ? get_last_lines(result.output, 15) : String();
		result.failures.push_back(failure);
	}
	_add_result(result);
	return true;
}

void HETestRunner::_step() {
	// Goes on until something has to wait for the next frame.
	while (true) {
		watchdog_beats.increment();
		switch (phase) {
			case PHASE_START: {
				run_start = OS::get_singleton()->get_ticks_usec();
				if (!options.report.is_empty()) {
					report = FileAccess::open(options.report, FileAccess::WRITE);
					if (report.is_null()) {
						_print(vformat("Can't write \"%s\".", options.report));
						finished = true;
						get_tree()->quit(EXIT_FAILED);
						return;
					}
				}
				_collect();
				int count = 0;
				Array ids;
				for (const HETestSuite &suite : suites) {
					count += suite.tests.size();
					for (const HETestSuite::Test &test : suite.tests) {
						ids.push_back(HETestSuite::get_id(suite.path, test.name));
						if (options.list) {
							_print(ids.back());
						}
					}
				}
				Dictionary event;
				event["event"] = "collected";
				event["tests"] = ids;
				_emit(event);
				if (options.list) {
					finished = true;
					get_tree()->quit(EXIT_SUCCESS);
					return;
				}
				_print(vformat("Running %d tests in %d files.\n", count, suites.size()));
				phase = PHASE_SUITE;
			} break;

			case PHASE_SUITE: {
				suite_index++;
				case_index = -1;
				cases.clear();
				instance_id = ObjectID();
				instance_ref = Variant();
				if (suite_index >= suites.size()) {
					phase = PHASE_FINISH;
					break;
				}
				const HETestSuite &suite = _suite();
				// Breakpoints also stop everything.
				watchdog_limit_msec.set(EngineDebugger::is_active() ? 0 : uint64_t(suite.get_timeout(options.timeout) * 2000) + 10000);
				if (!suite.error.is_empty()) {
					Result result;
					result.suite = suite.path;
					result.status = "failed";
					Failure failure;
					failure.message = suite.error;
					failure.file = suite.path;
					failure.line = suite.error_line;
					result.failures.push_back(failure);
					_add_result(result);
					break;
				}
				if (suite.standalone) {
					const String reason = suite.get_skip_reason(String());
					_emit_start(suite.path);
					if (!reason.is_empty()) {
						Result result;
						result.suite = suite.path;
						result.status = "skipped";
						result.reason = reason;
						_add_result(result);
						break;
					}
					_start_standalone();
					phase = PHASE_STANDALONE;
					break;
				}

				_emit_start(suite.path);
				_begin_capture();
				Object *object = ClassDB::instantiate(suite.script->get_instance_base_type());
				if (object) {
					instance_id = object->get_instance_id();
					if (Object::cast_to<RefCounted>(object)) {
						instance_ref = object;
					}
					object->set_script(suite.script);
					Node *node = Object::cast_to<Node>(object);
					if (node) {
						node->set_name(suite.path.get_file().get_basename().to_pascal_case());
						get_tree()->get_root()->add_child(node);
					}
				}
				_prepare_cases();
				phase = PHASE_BEFORE_ALL;
				if (!_call("before_all")) {
					return;
				}
			} break;

			case PHASE_BEFORE_ALL: {
				if (!_is_call_done()) {
					return;
				}
				Result result = _end_capture();
				if (!ObjectDB::get_instance(instance_id)) {
					Failure failure;
					failure.message = "Can't create an instance of the script.";
					failure.file = _suite().path;
					failure.line = 1;
					result.failures.push_back(failure);
				}
				if (!result.failures.is_empty()) {
					result.name = "before_all";
					result.status = "failed";
					_add_result(result);
					phase = PHASE_END_SUITE;
				} else {
					phase = PHASE_CASE;
				}
			} break;

			case PHASE_CASE: {
				case_index++;
				if (case_index >= cases.size()) {
					_emit_start(_suite().path);
					_begin_capture();
					phase = PHASE_AFTER_ALL;
					if (!_call("after_all")) {
						return;
					}
					break;
				}
				const Case &current = _case();
				const String id = HETestSuite::get_id(_suite().path, current.name);
				_emit_start(id);

				const String reason = _suite().get_skip_reason(current.test.name);
				String error = current.error;
				if (error.is_empty() && !ObjectDB::get_instance(instance_id)) {
					error = "The instance of the script was freed by an earlier test.";
				}
				if (!reason.is_empty() || !error.is_empty()) {
					Result result;
					result.suite = _suite().path;
					result.name = current.name;
					result.status = reason.is_empty() ? "failed" : "skipped";
					result.reason = reason;
					if (reason.is_empty()) {
						Failure failure;
						failure.message = error;
						failure.file = _suite().path;
						failure.line = current.test.line;
						result.failures.push_back(failure);
					}
					_add_result(result);
					break;
				}
				_snapshot_nodes();
				_begin_capture();
				case_start = OS::get_singleton()->get_ticks_usec();
				phase = PHASE_BEFORE_EACH;
				if (!_call("before_each")) {
					return;
				}
			} break;

			case PHASE_BEFORE_EACH: {
				if (!_is_call_done()) {
					return;
				}
				{
					MutexLock lock(capture_mutex);
					if (!ObjectDB::get_instance(instance_id)) {
						Failure failure;
						failure.message = "The instance of the script was freed before the test.";
						failure.file = _suite().path;
						failure.line = _case().test.line;
						captured_failures.push_back(failure);
					}
					case_failed_setup = !captured_failures.is_empty();
				}
				phase = PHASE_TEST;
				if (!case_failed_setup && !_call(_case().test.name, _case().arguments)) {
					return;
				}
			} break;

			case PHASE_TEST: {
				if (!_is_call_done()) {
					return;
				}
				phase = PHASE_AFTER_EACH;
				if (!_call("after_each")) {
					return;
				}
			} break;

			case PHASE_AFTER_EACH: {
				if (!_is_call_done()) {
					return;
				}
				_free_new_nodes(get_tree()->get_root());
				_free_new_nodes(ObjectDB::get_instance<Node>(instance_id));
				phase = PHASE_CLEANUP;
				return; // Nodes are freed at the end of the frame.
			}

			case PHASE_CLEANUP: {
				Result result = _end_capture();
				result.name = _case().name;
				result.seconds = (OS::get_singleton()->get_ticks_usec() - case_start) / 1000000.0;
				_apply_expected_errors(_case().test.name, result);
				const int orphans = int(Performance::get_singleton()->get_monitor(Performance::OBJECT_ORPHAN_NODE_COUNT)) - orphans_before;
				if (orphans > 0) {
					result.output += vformat("%d nodes were left out of the tree without being freed.\n", orphans);
				}
				_add_result(result);
				phase = PHASE_CASE;
			} break;

			case PHASE_AFTER_ALL: {
				if (!_is_call_done()) {
					return;
				}
				Result result = _end_capture();
				if (!result.failures.is_empty()) {
					result.name = "after_all";
					_add_result(result);
				}
				phase = PHASE_END_SUITE;
			} break;

			case PHASE_END_SUITE: {
				Object *object = ObjectDB::get_instance(instance_id);
				Node *node = Object::cast_to<Node>(object);
				if (node) {
					node->queue_free();
				} else if (object && instance_ref.get_type() == Variant::NIL) {
					memdelete(object);
				}
				instance_ref = Variant();
				phase = PHASE_SUITE;
				return;
			}

			case PHASE_STANDALONE: {
				if (!_poll_standalone()) {
					return;
				}
				phase = PHASE_SUITE;
			} break;

			case PHASE_FINISH: {
				_finish();
				return;
			}
		}
	}
}

void HETestRunner::_print_failures() const {
	for (const Result &result : results) {
		if (result.status != "failed") {
			continue;
		}
		_print("\n" + String("-").repeat(80) + "\n" + HETestSuite::get_id(result.suite, result.name));
		for (const Failure &failure : result.failures) {
			_print("");
			const String source = _source_line(failure.file, failure.line);
			if (!source.is_empty() && failure.line > 1) {
				_print("    " + source);
			}
			_print(vformat("  %s", failure.message));
			for (const String &detail : failure.details.split("\n", false)) {
				_print("    " + detail);
			}
			_print(vformat("  at %s:%d", failure.file, failure.line));
		}
		const String output = result.output.strip_edges();
		if (!output.is_empty()) {
			_print("\n  Output:");
			for (const String &line : output.split("\n")) {
				_print("    " + line);
			}
		}
	}
}

static String _xml_text(const String &p_text) {
	// Control characters are not valid in XML, not even escaped.
	String text;
	for (int i = 0; i < p_text.length(); i++) {
		const char32_t c = p_text[i];
		if (c >= 0x20 || c == '\n' || c == '\t') {
			text += c;
		}
	}
	return text.xml_escape(true);
}

bool HETestRunner::_write_junit() const {
	Error err;
	const String path = options.junit.is_relative_path() && !options.junit.contains("://") ? "res://" + options.junit : options.junit;
	DirAccess::make_dir_recursive_absolute(ProjectSettings::get_singleton()->globalize_path(path).get_base_dir());
	Ref<FileAccess> file = FileAccess::open(path, FileAccess::WRITE, &err);
	ERR_FAIL_COND_V_MSG(file.is_null(), false, vformat("Can't write \"%s\".", path));

	file->store_line("<?xml version=\"1.0\" encoding=\"UTF-8\"?>");
	file->store_line("<testsuites>");
	int i = 0;
	while (i < results.size()) {
		const String suite = results[i].suite;
		int count = 0;
		int failures = 0;
		int skipped = 0;
		double seconds = 0.0;
		String body;
		for (; i < results.size() && results[i].suite == suite; i++) {
			const Result &result = results[i];
			count++;
			seconds += result.seconds;
			body += vformat("    <testcase classname=\"%s\" name=\"%s\" time=\"%.3f\">\n", _xml_text(suite), _xml_text(result.name.is_empty() ? suite.get_file() : result.name), result.seconds);
			if (result.status == "failed") {
				failures++;
				for (const Failure &failure : result.failures) {
					body += vformat("      <failure message=\"%s\">%s</failure>\n", _xml_text(failure.message), _xml_text(vformat("%s:%d\n%s\n%s", failure.file, failure.line, _source_line(failure.file, failure.line), failure.details)));
				}
			} else if (result.status == "skipped") {
				skipped++;
				body += vformat("      <skipped message=\"%s\"/>\n", _xml_text(result.reason));
			}
			if (!result.output.is_empty()) {
				body += vformat("      <system-out>%s</system-out>\n", _xml_text(result.output));
			}
			body += "    </testcase>\n";
		}
		file->store_line(vformat("  <testsuite name=\"%s\" tests=\"%d\" failures=\"%d\" skipped=\"%d\" time=\"%.3f\">", _xml_text(suite), count, failures, skipped, seconds));
		file->store_string(body);
		file->store_line("  </testsuite>");
	}
	file->store_line("</testsuites>");
	return true;
}

// Returns false if something failed.
bool HETestRunner::_summarize() {
	finished = true;
	watchdog_limit_msec.set(0);

	int passed = 0;
	int failed = 0;
	int skipped = 0;
	for (const Result &result : results) {
		passed += result.status == "passed";
		failed += result.status == "failed";
		skipped += result.status == "skipped";
	}
	const double seconds = (OS::get_singleton()->get_ticks_usec() - run_start) / 1000000.0;
	_print_failures();
	_print(vformat("\n%d passed, %d failed, %d skipped in %.2f s", passed, failed, skipped, seconds));
	const bool saved = options.junit.is_empty() || _write_junit();

	Dictionary event;
	event["event"] = "finished";
	event["passed"] = passed;
	event["failed"] = failed;
	event["skipped"] = skipped;
	event["seconds"] = seconds;
	_emit(event);
	report.unref();

	return failed == 0 && saved;
}

void HETestRunner::_finish() {
	const bool success = _summarize();
	get_tree()->quit(!success ? EXIT_FAILED : (results.is_empty() ? EXIT_NO_TESTS : EXIT_SUCCESS));
}

void HETestRunner::_abort() {
	if (suite_index >= 0 && suite_index < suites.size()) {
		Result result = _end_capture();
		result.name = case_index >= 0 && case_index < cases.size() ? _case().name : String();
		result.status = "failed";
		Failure failure;
		failure.message = "The project quit before the tests finished.";
		failure.file = _suite().path;
		failure.line = 1;
		result.failures.push_back(failure);
		_add_result(result);
	}
	_summarize();
	get_tree()->quit(EXIT_FAILED);
}

void HETestRunner::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_READY: {
			ready_time = OS::get_singleton()->get_ticks_msec();
			set_process(true);
		} break;
		case NOTIFICATION_PROCESS: {
			if (phase == PHASE_START && EngineDebugger::is_active() && ready_time + 500 > OS::get_singleton()->get_ticks_msec()) {
				break; // The breakpoints arrive after connecting to the editor.
			}
			if (!finished) {
				_step();
			}
		} break;
		case NOTIFICATION_EXIT_TREE: {
			if (!finished) {
				_abort();
			}
		} break;
	}
}

HETestRunner::HETestRunner(const Options &p_options) {
	options = p_options;
	set_name("HETestRunner");
	set_process_mode(PROCESS_MODE_ALWAYS); // Tests can pause the game.
	error_handler.errfunc = _error_handler;
	error_handler.userdata = this;
	add_error_handler(&error_handler);
	print_handler.printfunc = _print_handler;
	print_handler.userdata = this;
	add_print_handler(&print_handler);
#ifdef THREADS_ENABLED
	watchdog.start(_watchdog_function, this);
#endif
}

HETestRunner::~HETestRunner() {
	watchdog_exit.set();
	if (watchdog.is_started()) {
		watchdog.wait_to_finish();
	}
	if (child != 0) {
		OS::get_singleton()->kill(child);
		DirAccess::remove_absolute(child_log);
	}
	remove_error_handler(&error_handler);
	remove_print_handler(&print_handler);
}
