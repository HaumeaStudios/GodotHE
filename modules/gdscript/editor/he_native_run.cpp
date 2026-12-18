/**************************************************************************/
/*  he_native_run.cpp                                                     */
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

#include "he_native_run.h"

#include "../he_native.h"
#include "he_native_compiler.h"

#include "core/config/project_settings.h"
#include "core/io/config_file.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "core/version.h"
#include "editor/debugger/editor_debugger_node.h"
#include "editor/editor_log.h"
#include "editor/editor_node.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/file_system/editor_paths.h"
#include "editor/gui/editor_toaster.h"
#include "editor/run/editor_run.h"
#include "editor/settings/editor_settings.h"

void HENativeRun::_find_scripts(EditorFileSystemDirectory *p_directory, PackedStringArray &r_scripts) {
	for (int i = 0; i < p_directory->get_file_count(); i++) {
		if (p_directory->get_file_path(i).has_extension("gd")) {
			r_scripts.push_back(p_directory->get_file_path(i));
		}
	}
	for (int i = 0; i < p_directory->get_subdir_count(); i++) {
		_find_scripts(p_directory->get_subdir(i), r_scripts);
	}
}

String HENativeRun::_get_library(Dictionary &r_result, String &r_error, bool &r_canceled) {
	r_canceled = false;
	PackedStringArray scripts;
	_find_scripts(EditorFileSystem::get_singleton()->get_filesystem(), scripts);
	if (scripts.is_empty()) {
		r_error = TTR("The project has no scripts.");
		return String();
	}

	HENativeCompiler::Options options;
	options.compiler = EDITOR_GET("export/he_native/compiler");
	options.platform = HENativeCompiler::get_host_platform();
	options.architecture = HENativeCompiler::get_host_architecture();
	if (!HENativeCompiler::is_target_supported(options.platform, options.architecture)) {
		r_error = TTR("Native code is not available on this platform.");
		return String();
	}

	String state = String(GODOT_VERSION_FULL_CONFIG) + GODOT_VERSION_HASH + options.compiler + FileAccess::get_sha256("res://project.godot");
	for (const String &script : scripts) {
		state += script + FileAccess::get_sha256(script);
	}
	const String dir = EditorPaths::get_singleton()->get_project_data_dir().path_join("he/native");
	const String base = "run_" + state.sha256_text().left(16);
	options.output = dir.path_join(base + (options.platform == "windows" ? ".dll" : (options.platform == "macos" ? ".dylib" : ".so")));
	const String result_path = dir.path_join(base + ".cfg");

	Ref<ConfigFile> cache;
	cache.instantiate();
	if (FileAccess::exists(options.output) && cache->load(result_path) == OK) {
		r_result = cache->get_value("run", "result", Dictionary());
		return options.output;
	}

	DirAccess::make_dir_recursive_absolute(dir);
	// Libraries of games that are still running can't be removed.
	for (const String &file : DirAccess::get_files_at(dir)) {
		if (file.begins_with("run_")) {
			DirAccess::remove_absolute(dir.path_join(file));
		}
	}

	for (const String &folder : DirAccess::get_directories_at(dir)) {
		if (folder.begins_with("run_") && folder.ends_with("_build")) {
			Ref<DirAccess> build_dir = DirAccess::open(dir.path_join(folder));
			if (build_dir.is_valid()) {
				build_dir->erase_contents_recursive();
				DirAccess::remove_absolute(dir.path_join(folder));
			}
		}
	}

	Error err = HENativeCompiler::require_compiler(options.platform, options.architecture, true, options.compiler, r_error);
	if (err != OK) {
		r_canceled = err == ERR_SKIP;
		return String();
	}
	options.objects_dir = dir.path_join("run_objects");
	err = HENativeCompiler::compile_scripts(scripts, false, options, r_result, r_error);
	if (err != OK) {
		r_canceled = err == ERR_SKIP;
		return String();
	}
	if (!FileAccess::exists(options.output)) {
		r_error = TTR("No function could be compiled to native code.");
		return String();
	}
	cache->clear();
	cache->set_value("run", "result", r_result);
	cache->save(result_path);
	return options.output;
}

bool HENativeRun::prepare() {
	OS::get_singleton()->unset_environment(HEGDScriptNative::ENV_LIBRARY);
	if (!EditorRun::is_native_enabled()) {
		return true;
	}
	Dictionary result;
	String error;
	bool canceled = false;
	const String library = _get_library(result, error, canceled);
	if (canceled) {
		return false;
	}
	String message;
	EditorLog::MessageType type = EditorLog::MSG_TYPE_EDITOR;
	if (library.is_empty()) {
		message = error + "\n" + TTR("Scripts will run in the virtual machine.");
		type = EditorLog::MSG_TYPE_ERROR;
		EditorToaster::get_singleton()->popup_str(TTR("The scripts could not be compiled to native code, so the project runs in the virtual machine. The Output panel has the details."), EditorToaster::SEVERITY_ERROR, error);
	} else {
		OS::get_singleton()->set_environment(HEGDScriptNative::ENV_LIBRARY, ProjectSettings::get_singleton()->globalize_path(library));
		message = vformat(TTR("Native scripts: %d functions."), int(result.get("functions", 0)));
		const int failed = result.get("failed_functions", 0);
		if (failed > 0) {
			const String text = vformat(TTR("The C compiler failed with %d functions, which will run in the virtual machine."), failed);
			message += "\n" + text;
			type = EditorLog::MSG_TYPE_WARNING;
			EditorToaster::get_singleton()->popup_str(text, EditorToaster::SEVERITY_WARNING);
		}
		const int unoptimized = result.get("unoptimized_functions", 0);
		if (unoptimized > 0) {
			message += "\n" + vformat(TTR("The C compiler could not optimize %d functions."), unoptimized);
		}
		List<String> breakpoints;
		EditorNode::get_editor_data().get_editor_breakpoints(&breakpoints);
		if (!breakpoints.is_empty() && !EditorDebuggerNode::get_singleton()->is_skip_breakpoints()) {
			message += " " + TTR("There are breakpoints, so they will run in the virtual machine.");
			type = EditorLog::MSG_TYPE_WARNING;
		}
	}
	// The log can be cleared when the project starts.
	callable_mp(EditorNode::get_log(), &EditorLog::add_message).call_deferred(message, type);
	return true;
}

void HENativeRun::report() {
	Dictionary result;
	String error;
	bool canceled = false;
	if (_get_library(result, error, canceled).is_empty()) {
		EditorNode::get_log()->add_message(error, EditorLog::MSG_TYPE_WARNING);
		return;
	}
	const PackedStringArray in_loops = result.get("slow_in_loops", PackedStringArray());
	const PackedStringArray others = result.get("slow", PackedStringArray());
	const int failed = result.get("failed_scripts", 0);

	String text = vformat(TTR("Native scripts: %d functions."), int(result.get("functions", 0)));
	if (failed > 0) {
		text += "\n" + vformat(TTR("%d scripts have errors and have no native code."), failed);
	}
	if (in_loops.is_empty() && others.is_empty()) {
		text += "\n" + TTR("No operations without static types were found.");
	} else {
		text += "\n" + TTR("Lines with operations on values without a static type, and how many. Adding types makes them faster.");
	}
	constexpr int MAX_LINES = 100;
	int shown = 0;
	for (const PackedStringArray *list : { &in_loops, &others }) {
		if (list->is_empty() || shown >= MAX_LINES) {
			continue;
		}
		text += "\n" + (list == &in_loops ? TTR("Inside loops:") : TTR("Outside loops:"));
		for (const String &line : *list) {
			if (shown++ >= MAX_LINES) {
				break;
			}
			text += "\n    " + line;
		}
	}
	const int total = in_loops.size() + others.size();
	if (total > MAX_LINES) {
		text += "\n" + vformat(TTR("And %d more."), total - MAX_LINES);
	}
	EditorNode::get_log()->add_message(text, EditorLog::MSG_TYPE_EDITOR);
}
