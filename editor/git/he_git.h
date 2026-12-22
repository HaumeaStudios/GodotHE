/**************************************************************************/
/*  he_git.h                                                              */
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

#include "core/object/ref_counted.h"
#include "core/os/mutex.h"
#include "core/os/semaphore.h"
#include "core/os/thread.h"
#include "core/templates/list.h"
#include "core/templates/vector.h"

// Runs the `git` program in a thread. Commands run one at a time, in order.
class HEGit : public Object {
	GDCLASS(HEGit, Object);

public:
	struct Change {
		String path;
		String old_path;
		char32_t staged = '.'; // Letters of `git status`, '.' if there are no changes.
		char32_t unstaged = '.';
		bool untracked = false;
		bool conflicted = false;
	};

	struct Status {
		String branch;
		String commit;
		String upstream;
		int ahead = 0;
		int behind = 0;
		bool detached = false;
		bool unborn = false; // No commits yet.
		Vector<Change> changes;
	};

	struct Commit {
		String hash;
		String short_hash;
		String author;
		String date;
		PackedStringArray refs;
		String subject;
	};

private:
	struct Request {
		Vector<Vector<String>> commands;
		Callable callback;
	};

	static constexpr uint64_t EXIT_WAIT_MSEC = 3000;

	Thread thread;
	Mutex mutex;
	Semaphore semaphore;
	List<Request> queue;
	SafeFlag exiting;
	String directory;

	static void _thread_function(void *p_self);
	static String _unquote(const String &p_path);
	static String _decode(const Vector<uint8_t> &p_data);
	int _execute(const String &p_directory, const Vector<String> &p_command, String &r_output, String &r_errors) const;

public:
	static constexpr const char *LOG_FORMAT = "--pretty=format:%H%x1f%h%x1f%an%x1f%ad%x1f%D%x1f%s";

	static constexpr int NOT_INSTALLED = -1;

	// The callback gets the exit code, the output and the errors of the last command that ran: it stops at the first that fails.
	void run(const Vector<Vector<String>> &p_commands, const Callable &p_callback);
	void run(const Vector<String> &p_command, const Callable &p_callback) { run(Vector<Vector<String>>({ p_command }), p_callback); }
	void set_directory(const String &p_directory);

	static Status parse_status(const String &p_output);
	static Vector<Commit> parse_log(const String &p_output);
	static bool is_branch_name_safe(const String &p_name);
	static String escape_windows_argument(const String &p_argument);

	HEGit();
	~HEGit();
};
