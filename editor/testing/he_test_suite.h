/**************************************************************************/
/*  he_test_suite.h                                                       */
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

#include "core/object/script_language.h"
#include "core/templates/vector.h"

// Tests are plain scripts named `test_*.gd` or `*_test.gd`, with no dependency on Godot HE:
//
// - Functions named `test_*`, in a script of any type. They fail with `assert()`, `push_error()` or any
//   script error, and can use `await`. Nodes are added to the tree.
// - `before_all`, `after_all`, `before_each` and `after_each` are optional.
// - A `test_add` with parameters takes them from `const ADD_CASES` or `func add_cases()`, an array of arrays.
// - Optional constants: `SKIP` (a reason, or a dictionary from tests to reasons), `TIMEOUT` (seconds) and
//   `EXPECTED_ERRORS` (a dictionary from tests to a text, or an array of them, of errors they must raise).
// - Scripts extending `SceneTree` or `MainLoop` are a single test, run as with `--script`: they pass if the
//   exit code is 0.
struct HETestSuite {
	struct Test {
		String name;
		int line = 0;
		int argument_count = 0;
		int required_arguments = 0;
	};

	String path;
	String error;
	int error_line = 1; // Not empty if the script can't be used.
	bool standalone = false;
	Ref<Script> script;
	Vector<Test> tests;

	static bool is_test_file(const String &p_file);
	static void find_files(const String &p_dir, Vector<String> &r_paths);
	static HETestSuite load(const String &p_path);

	bool has_method(const StringName &p_method) const;
	Variant get_constant(const StringName &p_name) const;
	String get_skip_reason(const String &p_test) const;
	double get_timeout(double p_default) const;
	Vector<String> get_expected_errors(const String &p_test) const;
	static String get_id(const String &p_path, const String &p_test) { return p_test.is_empty() ? p_path : p_path + "::" + p_test; }
};
