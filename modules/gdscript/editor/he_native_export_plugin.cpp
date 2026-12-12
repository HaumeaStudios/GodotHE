/**************************************************************************/
/*  he_native_export_plugin.cpp                                           */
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

#include "he_native_export_plugin.h"

#include "../he_native.h"
#include "he_native_compiler.h"

#include "core/config/project_settings.h"
#include "core/io/config_file.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "editor/export/editor_export_platform.h"
#include "editor/export/he_export_options.h"
#include "editor/file_system/editor_paths.h"
#include "editor/settings/editor_settings.h"

void HENativeExportPlugin::_warn(const String &p_message) {
	get_export_platform()->add_message(EditorExportPlatform::EXPORT_MESSAGE_WARNING, TTR("Native Scripts"), p_message);
}

void HENativeExportPlugin::_export_begin(const HashSet<String> &p_features, bool p_debug, const String &p_path, int p_flags) {
	scripts.clear();
	release = !p_debug;
	enabled = HEExportOptions::is_native_enabled(get_export_preset());
	const String extension = p_path.get_extension().to_lower();
	// Packs exported on their own don't carry libraries.
	if (!enabled || p_path.is_empty() || extension == "pck" || (extension == "zip" && !p_features.has("macos"))) {
		enabled = false;
		return;
	}

	platform_name = p_features.has("windows") ? "windows" : (p_features.has("macos") ? "macos" : "linux");
	architecture = String();
	int architectures = 0;
	for (const char *name : { "x86_64", "arm64", "x86_32", "arm32", "universal" }) {
		if (p_features.has(name)) {
			architecture = name;
			architectures++;
		}
	}
	if (architectures != 1 || !HENativeCompiler::is_target_supported(platform_name, architecture)) {
		_warn(TTR("Native code is only available for exports of a single architecture, x86_64 or arm64. Scripts will run in the virtual machine."));
		enabled = false;
		return;
	}

	const String library_extension = platform_name == "windows" ? ".dll" : (platform_name == "macos" ? ".dylib" : ".so");
	library_name = p_path.get_file().get_basename() + ".scripts" + library_extension;
}

void HENativeExportPlugin::_export_file(const String &p_path, const String &p_type, const HashSet<String> &p_features) {
	if (enabled && p_path.has_extension("gd")) {
		scripts.push_back(p_path);
	}
}

void HENativeExportPlugin::_export_files_end() {
	if (!enabled || scripts.is_empty()) {
		return;
	}
	enabled = false;

	const String dir = EditorPaths::get_singleton()->get_project_data_dir().path_join("he/native");
	DirAccess::make_dir_recursive_absolute(dir);
	const String request_path = dir.path_join("request.cfg");
	const String library_path = dir.path_join(library_name);

	Ref<ConfigFile> request;
	request.instantiate();
	request->set_value("request", "scripts", scripts);
	request->set_value("request", "release", release);
	request->set_value("request", "platform", platform_name);
	request->set_value("request", "architecture", architecture);
	request->set_value("request", "output", library_path);
	request->set_value("request", "compiler", EDITOR_GET("export/he_native/compiler"));
	if (request->save(request_path) != OK) {
		_warn(TTR("Can't write the compilation request. Scripts will run in the virtual machine."));
		return;
	}
	if (FileAccess::exists(library_path)) {
		DirAccess::remove_absolute(library_path);
	}

	// In another process, since the scripts are compiled as the exported game will do it.
	List<String> arguments;
	arguments.push_back("--headless");
	arguments.push_back("--path");
	arguments.push_back(ProjectSettings::get_singleton()->globalize_path("res://"));
	arguments.push_back("--he-compile-gdscript");
	arguments.push_back(ProjectSettings::get_singleton()->globalize_path(request_path));
	String log;
	int exit_code = -1;
	const Error err = OS::get_singleton()->execute(OS::get_singleton()->get_executable_path(), arguments, &log, &exit_code, true);
	print_verbose(log);

	Ref<ConfigFile> result;
	result.instantiate();
	const bool finished = err == OK && result->load(request_path) == OK && result->has_section("result");
	DirAccess::remove_absolute(request_path);
	if (!finished) {
		_warn(TTR("The compilation of the scripts didn't finish. They will run in the virtual machine.") + "\n" + log.right(2000));
		return;
	}
	const String error = result->get_value("result", "error", String());
	if (!error.is_empty()) {
		_warn(error + "\n" + TTR("Scripts will run in the virtual machine."));
		return;
	}
	const int failed = result->get_value("result", "failed_scripts", 0);
	if (failed > 0) {
		_warn(vformat(TTR("%d scripts have errors and won't have native code."), failed));
	}
	if (!FileAccess::exists(library_path)) {
		_warn(TTR("No function could be compiled to native code. Scripts will run in the virtual machine."));
		return;
	}

	Ref<ConfigFile> manifest;
	manifest.instantiate();
	manifest->set_value("library", "file", library_name);
	manifest->set_value("library", "sha256", FileAccess::get_sha256(library_path));
	const CharString text = manifest->encode_to_text().utf8();
	Vector<uint8_t> data;
	data.resize(text.length());
	memcpy(data.ptrw(), text.get_data(), text.length());
	add_file(HEGDScriptNative::MANIFEST_PATH, data, false);
	add_shared_object(library_path, Vector<String>());

	print_line(vformat("Native scripts: %d of %d functions, %d%% of their instructions.",
			int(result->get_value("result", "native_functions", 0)), int(result->get_value("result", "functions", 0)),
			100 * int(result->get_value("result", "native_instructions", 0)) / MAX(1, int(result->get_value("result", "instructions", 0)))));
}
