/**************************************************************************/
/*  he_native_compiler.h                                                  */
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

#include "../gdscript.h"
#include "../he_native.h"

#include "core/string/ustring.h"
#include "core/templates/hash_set.h"
#include "core/templates/vector.h"

struct HEBuildTool;

// Generates C for the byte-code of GDScript functions and builds a library with it.
class HENativeCompiler {
public:
	struct Options {
		String compiler; // Empty to find one.
		String platform; // "windows", "linux", "macos", "android", "ios", "visionos" or "web".
		String architecture; // Several ones, separated by commas, only for `compile_scripts`.
		String output;
		// The game won't have the code of the scripts, so all of them have to be compiled.
		bool only_native = false;
		bool lines = false; // Keep track of the lines in release code.
		bool symbols = false; // Names and lines of the scripts for native debuggers and profilers, in other files.
		String symbols_dir; // Next to the output if empty.
		String objects_dir; // Keeps the built files there to use them again.
		PackedStringArray built_in_scripts; // Paths inside of scenes and resources.
	};

	struct Statistics {
		int functions = 0;
		int instructions = 0;
		int unoptimized_functions = 0;
		int failed_functions = 0; // The C compiler can't build them, so they stay in the virtual machine.
	};

private:
	// Operations of a line that are done without knowing the types.
	struct SlowLine {
		String path;
		String function;
		int line = 0;
		int operations = 0;
		bool in_loop = false;
	};

	struct Compiled {
		String name;
		String path;
		uint64_t hash[2] = {};
		String source;
		String location;
	};

	// A file with generated code.
	struct Unit {
		String name; // Without extension.
		LocalVector<uint32_t> functions;
		int size = 0;
		bool failed = false;
	};

	static inline HENativeCompiler *singleton = nullptr;

	HashSet<String> sources; // Empty to collect everything.
	HashSet<HEGDScriptNative::Key, HEGDScriptNative::KeyHasher> known;
	LocalVector<Compiled> compiled;
	LocalVector<SlowLine> slow_lines;
	Statistics statistics;

	static void _collect(const GDScriptFunction *p_function, const HEGDScriptNative::Code &p_code);
	void _find_slow_lines(const GDScriptFunction *p_function, const HEGDScriptNative::Code &p_code);
	void _add_function(const GDScriptFunction *p_function, const HEGDScriptNative::Code &p_code);
	String _write_instruction(const GDScriptFunction *p_function, const HEGDScriptNative::Code &p_code, const HEGDScriptNative::Instruction &p_instruction) const;
	static String _get_prelude();
	Error _write_sources(const String &p_dir, const String &p_tool_id, bool p_incremental, int p_large_size, LocalVector<Unit> &r_units) const;
	Error _write_library(const String &p_dir, const LocalVector<Unit> &p_units) const;
	Error _build_units(HEBuildTool &p_tool, const String &p_objects_dir, bool p_only_native, LocalVector<Unit> &p_units, String &r_error);
	void _print_progress(int64_t p_done, int64_t p_total) const;
	bool print_progress = false;
	String _get_id() const;
	bool symbols = false;

	// Tables of the functions, see `HEGDScriptData`.
	bool keep_codes = false;
	bool release = false;
	HashMap<const GDScriptFunction *, HEGDScriptNative::Code> codes;
	class DataWriter;
	Error _write_only_native(const LocalVector<Ref<GDScript>> &p_scripts, const String &p_output, String &r_error) const;
	static String _find_zig();
	static String _find_installed_compiler(const String &p_platform, const String &p_architecture);
	static String _find_difference(const GDScript *p_script, const GDScript *p_outline);

public:
	static bool is_target_supported(const String &p_platform, const String &p_architecture);
	// Offers to install one if there is none for the target. Returns `ERR_SKIP` if the user cancels.
	static Error require_compiler(const String &p_platform, const String &p_architectures, bool p_to_run, String &r_compiler, String &r_error);
	// Returns an empty string if there is nothing to build for the target with.
	static String find_compiler(const String &p_platform, const String &p_architecture);

	// `p_keep_codes` is needed to use `write_data` later.
	void begin(const HashSet<String> &p_sources, bool p_release, bool p_keep_codes = false, bool p_lines = false);
	void end();
	bool has_functions() const { return !compiled.is_empty(); }
	const Statistics &get_statistics() const { return statistics; }
	Error build(const Options &p_options, String &r_error);

	// The script without its code. Fails if it wouldn't declare the same. Only while there is a collector.
	static String make_outline(const Ref<GDScript> &p_script, String &r_error);
	static String get_built_in_key(const String &p_path);
	static PackedStringArray find_built_in_scripts(const String &p_path);

	// The byte-code is only useful to compare the native code with the VM.
	// The hashes of the scripts are zero, which disables the check, until they are written in their positions.
	Error write_data(const LocalVector<Ref<GDScript>> &p_scripts, bool p_with_byte_code, Vector<uint8_t> &r_data, String &r_error, HashMap<String, uint32_t> *r_hash_positions = nullptr) const;

	// With `Options::only_native`.
	static String get_data_path(const String &p_output) { return p_output.get_basename() + ".data"; }
	static String get_outlines_path(const String &p_output) { return p_output.get_basename() + ".outlines"; } // Dictionary by path, with the tokens of the files and the text of the built-in scripts.

	// Compiles scripts in another process and shows the progress. Returns `ERR_SKIP` if it's canceled.
	// The result has the keys that `run_request` writes.
	// With several architectures, separated by commas, there is a library in a folder for each one.
	static String get_library_path(const Options &p_options, const String &p_architecture);
	static bool has_symbols(const String &p_platform) {
#ifdef MACOS_ENABLED
		// Only macOS has the tool that writes them.
		if (p_platform == "macos" || p_platform == "ios" || p_platform == "visionos") {
			return true;
		}
#endif
		return p_platform == "windows" || p_platform == "linux" || p_platform == "android";
	}
	static String get_symbols_path(const Options &p_options, const String &p_id) { return p_options.output.get_base_dir().path_join("symbols").path_join(p_id); }
	static Error compile_scripts(const PackedStringArray &p_scripts, bool p_release, const Options &p_options, Dictionary &r_result, String &r_error);
	static String get_host_platform();
	static String get_host_architecture();

	// Entry point of `--he-compile-gdscript`.
	static int run_request(const String &p_path);

	~HENativeCompiler();
};
