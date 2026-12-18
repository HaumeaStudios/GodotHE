/**************************************************************************/
/*  he_native_toolchain.h                                                 */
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

#include "core/error/error_list.h"
#include "core/string/ustring.h"

struct EditorProgress;

// The C compiler for native scripts. It is Zig, which
// can build for every platform. The editor asks to download it the first time it is needed, always the same
// version, and keeps it in its data folder.
class HENativeToolchain {
	static constexpr const char *VERSION = "0.17.1";

	enum Answer {
		ANSWER_CANCEL,
		ANSWER_SKIP,
		ANSWER_USE_INSTALLED,
		ANSWER_DOWNLOAD,
	};
	static inline Answer answer = ANSWER_CANCEL;

	static void _answered(const String &p_action);
	static Answer _ask(bool p_to_run, bool p_has_installed);
	static Error _install(String &r_error);
	static Error _download(const String &p_url, const String &p_path, EditorProgress &p_progress, int64_t p_minimum_speed, int64_t &r_speed);
	static Error _download_archive(const String &p_file, const String &p_sha256, const String &p_path, String &r_error);

public:
	static String get_path(); // Empty if it isn't installed.
	// Installs it if the user agrees. Returns `ERR_SKIP` if the user cancels, and other errors if there is no
	// compiler but the project can still run without native code.
	// If there is another compiler in the system, the user can choose it instead.
	static Error request(bool p_to_run, bool p_has_installed, String &r_error);
};
