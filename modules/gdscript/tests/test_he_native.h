/**************************************************************************/
/*  test_he_native.h                                                      */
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

#ifdef TOOLS_ENABLED

#include "../editor/he_native_compiler.h"
#include "../gdscript.h"
#include "../gdscript_analyzer.h"
#include "../gdscript_compiler.h"
#include "../gdscript_parser.h"
#include "../he_native_data.h"
#include "gdscript_test_runner.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/marshalls.h"
#include "core/io/resource_saver.h"
#include "core/os/os.h"
#include "tests/test_macros.h"
#include "tests/test_utils.h"

namespace TestHENative {

static void compile_directory(const String &p_dir, LocalVector<Ref<GDScript>> &r_scripts) {
	Ref<DirAccess> dir = DirAccess::open(p_dir);
	ERR_FAIL_COND(dir.is_null());
	for (const String &name : dir->get_directories()) {
		if (name != "completion" && name != "lsp" && name != "errors") {
			compile_directory(p_dir.path_join(name), r_scripts);
		}
	}
	for (const String &name : dir->get_files()) {
		if (!name.has_extension("gd") || name.ends_with(".notest.gd")) {
			continue;
		}
		const String path = p_dir.path_join(name);
		Ref<GDScript> script;
		script.instantiate();
		script->set_path(path);
		script->set_source_code(FileAccess::get_file_as_string(path));
		GDScriptParser parser;
		if (parser.parse(script->get_source_code(), path, false) != OK) {
			continue;
		}
		GDScriptAnalyzer analyzer(&parser);
		if (analyzer.analyze() != OK) {
			continue;
		}
		GDScriptCompiler compiler;
		if (compiler.compile(&parser, script.ptr(), false) == OK) {
			r_scripts.push_back(script);
		}
	}
}

static String get_platform() {
#if defined(WINDOWS_ENABLED)
	return "windows";
#elif defined(MACOS_ENABLED)
	return "macos";
#elif defined(LINUXBSD_ENABLED)
	return "linux";
#else
	return String();
#endif
}

// Builds a library with the functions of every test script. `gdscript-he-native-build <output>`.
static int build_test_library() {
	const List<String> &arguments = OS::get_singleton()->get_cmdline_args();
	ERR_FAIL_COND_V(arguments.is_empty(), EXIT_FAILURE);

	HENativeCompiler compiler;
	{
		GDScriptTests::GDScriptTestRunner runner("modules/gdscript/tests/scripts", false, false);
		ERR_FAIL_COND_V(!runner.prepare(), EXIT_FAILURE);
		compiler.begin(HashSet<String>(), false, true);
		LocalVector<Ref<GDScript>> scripts;
		ERR_PRINT_OFF;
		compile_directory(ProjectSettings::get_singleton()->globalize_path("res://").simplify_path(), scripts);
		ERR_PRINT_ON;
		compiler.end();

		Vector<uint8_t> data;
		String error;
		ERR_FAIL_COND_V_MSG(compiler.write_data(scripts, true, data, error) != OK, EXIT_FAILURE, error);
		Ref<FileAccess> file = FileAccess::open(HENativeCompiler::get_data_path(arguments.back()->get()), FileAccess::WRITE);
		ERR_FAIL_COND_V(file.is_null(), EXIT_FAILURE);
		file->store_buffer(data);

		HEGDScriptNative::set_collector([](const GDScriptFunction *, const HEGDScriptNative::Code &) {}, false);
		int outlines = 0;
		for (const Ref<GDScript> &script : scripts) {
			String outline_error;
			if (HENativeCompiler::make_outline(script, outline_error).is_empty()) {
				ERR_PRINT(vformat("OUTLINE %s: %s", script->get_script_path(), outline_error));
			} else {
				outlines++;
			}
		}
		HEGDScriptNative::set_collector(nullptr, false);
		OS::get_singleton()->print("%s\n", vformat("%d of %d scripts have an outline.", outlines, scripts.size()).utf8().get_data());
	}

	HENativeCompiler::Options options;
	options.platform = get_platform();
	options.architecture = Engine::get_singleton()->get_architecture_name();
	options.output = arguments.back()->get();
	String error;
	const Error err = compiler.build(options, error);
	ERR_FAIL_COND_V_MSG(err != OK, EXIT_FAILURE, error);
	const HENativeCompiler::Statistics &statistics = compiler.get_statistics();
	OS::get_singleton()->print("%s\n", vformat("%d functions have native code (%d instructions).", statistics.functions, statistics.instructions).utf8().get_data());
	return EXIT_SUCCESS;
}

REGISTER_TEST_COMMAND("gdscript-he-native-build", &build_test_library);

static int run_child(const List<String> &p_arguments, String &r_output) {
	int exit_code = -1;
	r_output = String();
	const Error err = OS::get_singleton()->execute(OS::get_singleton()->get_executable_path(), p_arguments, &r_output, &exit_code, true);
	return err == OK ? exit_code : -1;
}

// The output of every GDScript test has to be the same with native code.
// In other processes, since the GDScript cache can't be used again after its cleanup.
TEST_CASE("[Modules][GDScript] Native code behaves like the virtual machine") {
	const String architecture = Engine::get_singleton()->get_architecture_name();
	if (!HENativeCompiler::is_target_supported(get_platform(), architecture) || HENativeCompiler::find_compiler(get_platform(), architecture).is_empty()) {
		MESSAGE("No C compiler available, skipping.");
		return;
	}

	// Not in the folder for tests, which every process cleans when it starts.
	const String library = OS::get_singleton()->get_temp_path().path_join(vformat("he_native_test_%d.library", OS::get_singleton()->get_process_id()));
	List<String> arguments;
	arguments.push_back("--test");
	arguments.push_back("gdscript-he-native-build");
	arguments.push_back(library);
	String output;
	const int build_code = run_child(arguments, output);
	INFO(output);
	REQUIRE(build_code == EXIT_SUCCESS);
	MESSAGE(output.strip_edges());
	CHECK_FALSE(output.contains("OUTLINE"));

	OS::get_singleton()->set_environment(HEGDScriptNative::ENV_TEST_LIBRARY, library);
	arguments.clear();
	arguments.push_back("--test");
	arguments.push_back("--test-case=*Script compilation and runtime*");
	const String data = HENativeCompiler::get_data_path(library);
	int used = 0;
	for (int i = 0; i < 2; i++) {
		if (i == 1) {
			// Again with the tables of the functions read from a file, like in games without byte-code.
			OS::get_singleton()->set_environment(HEGDScriptNative::ENV_TEST_DATA, data);
		}
		const int run_code = run_child(arguments, output);
		INFO(output);
		CHECK(run_code == EXIT_SUCCESS);
		CHECK(output.contains("Native functions used: "));
		const int count = output.get_slice("Native functions used: ", 1).to_int();
		CHECK(count > 500);
		CHECK(count >= used);
		used = count;
	}
	OS::get_singleton()->unset_environment(HEGDScriptNative::ENV_TEST_DATA);
	OS::get_singleton()->unset_environment(HEGDScriptNative::ENV_TEST_LIBRARY);
	DirAccess::remove_absolute(library);
	DirAccess::remove_absolute(data);
}

static Vector<uint8_t> make_data(const Vector<uint32_t> &p_values) {
	Vector<uint8_t> data = String(HEGDScriptData::MAGIC).to_utf8_buffer();
	for (const uint32_t value : p_values) {
		const int at = data.size();
		data.resize(at + 4);
		encode_uint32(value, data.ptrw() + at);
	}
	return data;
}

TEST_CASE("[Modules][GDScript] Built-in scripts are found in binary resources") {
	Ref<GDScript> script;
	script.instantiate();
	script->set_source_code("extends Resource\n");
	Ref<Resource> resource;
	resource.instantiate();
	resource->set_meta("script_holder", script);

	for (const int flags : { int(ResourceSaver::FLAG_NONE), int(ResourceSaver::FLAG_COMPRESS) }) {
		const String path = TestUtils::get_temp_path(flags == ResourceSaver::FLAG_COMPRESS ? "he_built_in_compressed.res" : "he_built_in.res");
		REQUIRE(ResourceSaver::save(resource, path, flags) == OK);
		ERR_PRINT_OFF; // The language may not be ready to compile the script.
		const int count = HENativeCompiler::find_built_in_scripts(path).size();
		ERR_PRINT_ON;
		CHECK(count == 1);
		DirAccess::remove_absolute(path);
	}
}

TEST_CASE("[Modules][GDScript] Damaged data of native code is rejected") {
	ERR_PRINT_OFF;
	CHECK(HEGDScriptData::load(Vector<uint8_t>()) == ERR_FILE_UNRECOGNIZED);
	CHECK(HEGDScriptData::load(String("Something else, long enough for the mark.").to_utf8_buffer()) == ERR_FILE_UNRECOGNIZED);
	ERR_PRINT_ON;

	// The number of scripts, with a name and a hash for each one. Then the number of functions, and for each one
	// the lengths of its three names and its position.
	const uint32_t end = make_data({ 1, 0, 0, 1, 0, 0, 0, 0 }).size();
	CHECK(HEGDScriptData::load(make_data({})) == ERR_FILE_CORRUPT);
	CHECK(HEGDScriptData::load(make_data({ 0xFFFFFFFF })) == ERR_FILE_CORRUPT);
	CHECK(HEGDScriptData::load(make_data({ 1, 0xFFFFFFFF, 0 })) == ERR_FILE_CORRUPT);
	CHECK(HEGDScriptData::load(make_data({ 1, 0, 0, 0xFFFFFFFF })) == ERR_FILE_CORRUPT);
	CHECK(HEGDScriptData::load(make_data({ 1, 0, 0, 1, 0, 0, 0 })) == ERR_FILE_CORRUPT);
	CHECK(HEGDScriptData::load(make_data({ 1, 0, 0, 1, 0xFFFFFFFF, 0, 0, 0 })) == ERR_FILE_CORRUPT);
	CHECK(HEGDScriptData::load(make_data({ 1, 0, 0, 1, 0, 0, 0, end })) == ERR_FILE_CORRUPT);
	CHECK(HEGDScriptData::load(make_data({ 1, 0, 0, 1, 0, 0, 0, 0xFFFFFFFF })) == ERR_FILE_CORRUPT);
	CHECK_FALSE(HEGDScriptData::is_loaded());

	CHECK(HEGDScriptData::load(make_data({ 1, 0, 0, 1, 0, 0, 0, end - 4 })) == OK);
	CHECK(HEGDScriptData::is_loaded());
	HEGDScriptData::clear();
}

} // namespace TestHENative

#endif // TOOLS_ENABLED
