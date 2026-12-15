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

#include "../he_native.h"

#include "core/string/ustring.h"
#include "core/templates/hash_set.h"
#include "core/templates/vector.h"

// Generates C for the byte-code of GDScript functions and builds a library with it.
class HENativeCompiler {
public:
	struct Options {
		String compiler; // Empty to find one.
		String platform; // "windows", "linux" or "macos".
		String architecture; // "x86_64" or "arm64".
		String output;
	};

	struct Statistics {
		int functions = 0;
		int instructions = 0;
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
		uint64_t hash[2] = {};
		String source;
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
	static String _write_instruction(const GDScriptFunction *p_function, const HEGDScriptNative::Code &p_code, const HEGDScriptNative::Instruction &p_instruction);
	static String _get_prelude();
	Error _write_sources(const String &p_dir, Vector<String> &r_files) const;

public:
	static bool is_target_supported(const String &p_platform, const String &p_architecture);
	// Returns an empty string if there is nothing to build for the target with.
	static String find_compiler(const String &p_platform, const String &p_architecture);

	void begin(const HashSet<String> &p_sources, bool p_release);
	void end();
	bool has_functions() const { return !compiled.is_empty(); }
	const Statistics &get_statistics() const { return statistics; }
	Error build(const Options &p_options, String &r_error) const;

	// Compiles scripts in another process. The result has the keys that `run_request` writes.
	static Error compile_scripts(const PackedStringArray &p_scripts, bool p_release, const Options &p_options, Dictionary &r_result, String &r_error);
	static String get_host_platform();
	static String get_host_architecture();

	// Entry point of `--he-compile-gdscript`.
	static int run_request(const String &p_path);

	~HENativeCompiler();
};
