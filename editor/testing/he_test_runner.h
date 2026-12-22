/**************************************************************************/
/*  he_test_runner.h                                                      */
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

#include "core/error/error_macros.h"
#include "core/io/file_access.h"
#include "core/os/mutex.h"
#include "core/os/os.h"
#include "core/os/thread.h"
#include "core/string/print_string.h"
#include "core/templates/hash_set.h"
#include "core/templates/safe_refcount.h"
#include "editor/testing/he_test_suite.h"
#include "scene/main/node.h"

// Runs tests in a game process started with `--he-test`, which quits when it finishes.
class HETestRunner : public Node {
	GDCLASS(HETestRunner, Node);

public:
	struct Options {
		Vector<String> targets; // Files, folders or `file::test`. Empty to run everything.
		String filter;
		String report; // JSON lines, for the editor.
		String junit;
		double timeout = 30.0;
		bool list = false;
		bool window = false;
	};

private:
	enum Phase {
		PHASE_START,
		PHASE_SUITE,
		PHASE_BEFORE_ALL,
		PHASE_CASE,
		PHASE_BEFORE_EACH,
		PHASE_TEST,
		PHASE_AFTER_EACH,
		PHASE_CLEANUP,
		PHASE_AFTER_ALL,
		PHASE_END_SUITE,
		PHASE_STANDALONE,
		PHASE_FINISH,
	};

	struct Failure {
		String message;
		String file;
		int line = 0;
		String details;
	};

	struct Case {
		HETestSuite::Test test;
		String name;
		Array arguments;
		String error;
	};

	struct Result {
		String suite;
		String name;
		String status;
		String reason;
		double seconds = 0.0;
		Vector<Failure> failures;
		String output;
	};

	Options options;
	Vector<HETestSuite> suites;
	Vector<Result> results;
	Phase phase = PHASE_START;
	int suite_index = -1;
	int case_index = -1;
	Vector<Case> cases;
	ObjectID instance_id;
	Variant instance_ref; // Keeps `RefCounted` suites alive.
	Variant call_state;
	uint64_t call_id = 0;
	bool call_finished = true;
	uint64_t call_deadline = 0;
	uint64_t case_start = 0;
	bool case_failed_setup = false;
	HashSet<ObjectID> known_nodes;
	int orphans_before = 0;
	Ref<FileAccess> report;
	uint64_t run_start = 0;
	uint64_t ready_time = 0;
	ProcessID child = 0;
	String child_log;
	bool finished = false;

	// Ends the process if a test never returns, since nothing else can run then.
	Thread watchdog;
	SafeFlag watchdog_exit;
	SafeNumeric<uint32_t> watchdog_beats;
	SafeNumeric<uint64_t> watchdog_limit_msec; // 0 to wait for ever.
	String running_id; // Uses `capture_mutex`.

	Mutex capture_mutex;
	bool capturing = false;
	Vector<Failure> captured_failures;
	String captured_output;
	ErrorHandlerList error_handler;
	PrintHandlerList print_handler;

	static void _error_handler(void *p_self, const char *p_function, const char *p_file, int p_line, const char *p_error, const char *p_message, bool p_editor_notify, ErrorHandlerType p_type);
	static void _print_handler(void *p_self, const String &p_text, bool p_error, bool p_rich);

	static void _watchdog_function(void *p_self);
	void _emit_start(const String &p_id);

	const HETestSuite &_suite() const { return suites[suite_index]; }
	const Case &_case() const { return cases[case_index]; }
	void _collect();
	void _prepare_cases();
	void _step();
	// Returns false if the call is waiting for something.
	bool _call(const StringName &p_method, const Array &p_arguments = Array());
	void _call_completed(uint64_t p_call);
	bool _is_call_done();
	void _add_timeout(const String &p_message);
	void _begin_capture();
	Result _end_capture();
	void _snapshot_nodes();
	void _free_new_nodes(Node *p_parent);
	void _apply_expected_errors(const String &p_test, Result &r_result) const;
	void _add_result(Result p_result);
	void _start_standalone();
	void _find_failures(Result &r_result) const;
	bool _poll_standalone();
	void _emit(const Dictionary &p_event);
	void _print(const String &p_text) const;
	void _print_failures() const;
	bool _write_junit() const;
	bool _summarize();
	void _finish();
	void _abort();

protected:
	void _notification(int p_what);

public:
	static constexpr int EXIT_FAILED = 1;
	static constexpr int EXIT_NO_TESTS = 5;

	static bool parse_options(const List<String> &p_arguments, Options &r_options, String &r_error);

	HETestRunner(const Options &p_options);
	~HETestRunner();
};
