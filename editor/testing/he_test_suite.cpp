/**************************************************************************/
/*  he_test_suite.cpp                                                     */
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

#include "he_test_suite.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/object/class_db.h"
#include "core/object/editor_language.h"
#include "core/object/script_language.h"

bool HETestSuite::is_test_file(const String &p_file) {
	const String name = p_file.get_file();
	return name.has_extension("gd") && (name.begins_with("test_") || name.get_basename().ends_with("_test"));
}

void HETestSuite::find_files(const String &p_dir, Vector<String> &r_paths) {
	Ref<DirAccess> dir = DirAccess::open(p_dir);
	if (dir.is_null() || (p_dir != "res://" && dir->file_exists(".gdignore"))) {
		return;
	}
	PackedStringArray files = dir->get_files();
	files.sort();
	for (const String &file : files) {
		if (is_test_file(file)) {
			r_paths.push_back(p_dir.path_join(file));
		}
	}
	PackedStringArray dirs = dir->get_directories();
	dirs.sort();
	for (const String &name : dirs) {
		// Addons have their own tests, which only run when asked for.
		if (name.begins_with(".") || (p_dir == "res://" && name == "addons")) {
			continue;
		}
		find_files(p_dir.path_join(name), r_paths);
	}
}

HETestSuite HETestSuite::load(const String &p_path) {
	HETestSuite suite;
	suite.path = p_path;
	// Checked first, since loading a script with errors prints them every time.
	ScriptLanguage *language = ScriptServer::get_language_for_extension(p_path.get_extension());
	if (language && language->get_editor_language()) {
		List<EditorLanguage::ScriptError> errors;
		if (!language->get_editor_language()->validate(FileAccess::get_file_as_string(p_path), p_path, &errors, nullptr, nullptr, nullptr)) {
			suite.error = "The script has errors.";
			if (!errors.is_empty()) {
				suite.error = errors.front()->get().message;
				suite.error_line = MAX(1, errors.front()->get().start_line);
			}
			return suite;
		}
	}
	suite.script = ResourceLoader::load(p_path, "", ResourceFormatLoader::CACHE_MODE_REUSE);
	if (suite.script.is_null() || !suite.script->is_script_valid()) {
		suite.error = "The script has errors.";
		return suite;
	}
	if (suite.script->is_abstract()) {
		return suite;
	}

	if (ClassDB::is_parent_class(suite.script->get_instance_base_type(), "MainLoop")) {
		suite.standalone = true;
		suite.tests.push_back(Test());
		return suite;
	}

	// Inherited tests also count, but not twice if they are overridden.
	HashSet<StringName> known;
	Ref<Script> script = suite.script;
	while (script.is_valid()) {
		List<MethodInfo> methods;
		script->get_script_method_list(&methods);
		for (const MethodInfo &method : methods) {
			if (!method.name.begins_with("test_") || known.has(method.name)) {
				continue;
			}
			known.insert(method.name);
			Test test;
			test.name = method.name;
			test.line = suite.script->get_member_line(method.name);
			test.argument_count = method.arguments.size();
			test.required_arguments = method.arguments.size() - method.default_arguments.size();
			suite.tests.push_back(test);
		}
		script = script->get_base_script();
	}
	struct TestLineSort {
		bool operator()(const Test &p_a, const Test &p_b) const { return p_a.line < p_b.line; }
	};
	suite.tests.sort_custom<TestLineSort>();
	return suite;
}

bool HETestSuite::has_method(const StringName &p_method) const {
	for (Ref<Script> base = script; base.is_valid(); base = base->get_base_script()) {
		if (base->has_method(p_method)) {
			return true;
		}
	}
	return false;
}

Variant HETestSuite::get_constant(const StringName &p_name) const {
	for (Ref<Script> base = script; base.is_valid(); base = base->get_base_script()) {
		HashMap<StringName, Variant> constants;
		base->get_constants(&constants);
		if (constants.has(p_name)) {
			return constants[p_name];
		}
	}
	return Variant();
}

String HETestSuite::get_skip_reason(const String &p_test) const {
	const Variant skip = get_constant("SKIP");
	if (skip.get_type() == Variant::DICTIONARY) {
		return Dictionary(skip).get(p_test, String());
	}
	if (skip.is_string()) {
		return skip;
	}
	return String();
}

double HETestSuite::get_timeout(double p_default) const {
	const Variant timeout = get_constant("TIMEOUT");
	return timeout.is_num() && double(timeout) > 0 ? double(timeout) : p_default;
}

Vector<String> HETestSuite::get_expected_errors(const String &p_test) const {
	const Variant expected = get_constant("EXPECTED_ERRORS");
	if (expected.get_type() != Variant::DICTIONARY) {
		return Vector<String>();
	}
	const Variant texts = Dictionary(expected).get(p_test, Variant());
	if (texts.is_string()) {
		return Vector<String>({ String(texts) });
	}
	return texts;
}
