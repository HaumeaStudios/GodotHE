/**************************************************************************/
/*  he_git.cpp                                                            */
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

#include "he_git.h"

#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "core/variant/callable.h"

void HEGit::_thread_function(void *p_self) {
	HEGit *self = static_cast<HEGit *>(p_self);
	while (true) {
		self->semaphore.wait();
		if (self->exiting.is_set()) {
			return;
		}
		Request request;
		String directory;
		{
			MutexLock lock(self->mutex);
			if (self->queue.is_empty()) {
				continue;
			}
			request = self->queue.front()->get();
			self->queue.pop_front();
			directory = self->directory;
		}

		int exit_code = 0;
		String output;
		for (const Vector<String> &command : request.commands) {
			// Settings of the repository can't start other programs just to look at it.
			List<String> arguments;
			for (const char *argument : { "--no-pager", "--no-optional-locks", "-c", "core.quotepath=off", "-c", "color.ui=false", "-c", "core.fsmonitor=false" }) {
				arguments.push_back(argument);
			}
			arguments.push_back("-C");
			arguments.push_back(directory);
			for (const String &argument : command) {
				arguments.push_back(argument);
			}
			output = String();
			exit_code = -1;
			if (OS::get_singleton()->execute("git", arguments, &output, &exit_code, true) != OK) {
				exit_code = -1;
			}
			if (exit_code != 0) {
				break;
			}
		}
		if (!self->exiting.is_set()) {
			request.callback.call_deferred(exit_code, output);
		}
	}
}

void HEGit::run(const Vector<Vector<String>> &p_commands, const Callable &p_callback) {
	{
		MutexLock lock(mutex);
		Request request;
		request.commands = p_commands;
		request.callback = p_callback;
		queue.push_back(request);
	}
	semaphore.post();
}

void HEGit::set_directory(const String &p_directory) {
	MutexLock lock(mutex);
	directory = p_directory;
}

String HEGit::_unquote(const String &p_path) {
	if (p_path.length() >= 2 && p_path.begins_with("\"") && p_path.ends_with("\"")) {
		return p_path.substr(1, p_path.length() - 2).c_unescape();
	}
	return p_path;
}

HEGit::Status HEGit::parse_status(const String &p_output) {
	Status status;
	for (const String &line : p_output.replace("\r\n", "\n").split("\n", false)) {
		if (line.begins_with("# branch.head ")) {
			status.branch = line.trim_prefix("# branch.head ");
			status.detached = status.branch == "(detached)";
		} else if (line.begins_with("# branch.oid ")) {
			status.commit = line.trim_prefix("# branch.oid ");
			status.unborn = status.commit == "(initial)";
		} else if (line.begins_with("# branch.upstream ")) {
			status.upstream = line.trim_prefix("# branch.upstream ");
		} else if (line.begins_with("# branch.ab ")) {
			const PackedStringArray counts = line.trim_prefix("# branch.ab ").split(" ");
			if (counts.size() == 2) {
				status.ahead = counts[0].trim_prefix("+").to_int();
				status.behind = counts[1].trim_prefix("-").to_int();
			}
		} else if (line.begins_with("? ")) {
			Change change;
			change.path = _unquote(line.substr(2));
			change.untracked = true;
			status.changes.push_back(change);
		} else if (line.begins_with("1 ") || line.begins_with("2 ") || line.begins_with("u ")) {
			// The path is the last field and can have spaces.
			const int fields = line[0] == '1' ? 8 : (line[0] == '2' ? 9 : 10);
			const PackedStringArray parts = line.split(" ", true, fields);
			if (parts.size() != fields + 1 || parts[1].length() != 2) {
				continue;
			}
			Change change;
			change.staged = parts[1][0];
			change.unstaged = parts[1][1];
			change.conflicted = line[0] == 'u';
			change.path = _unquote(parts[fields].get_slice("\t", 0));
			if (line[0] == '2') {
				change.old_path = _unquote(parts[fields].get_slice("\t", 1));
			}
			status.changes.push_back(change);
		}
	}
	return status;
}

Vector<HEGit::Commit> HEGit::parse_log(const String &p_output) {
	Vector<Commit> commits;
	for (const String &line : p_output.replace("\r\n", "\n").split("\n", false)) {
		const PackedStringArray parts = line.split(String::chr(0x1f), true, 5);
		if (parts.size() != 6) {
			continue;
		}
		Commit commit;
		commit.hash = parts[0];
		commit.short_hash = parts[1];
		commit.author = parts[2];
		commit.date = parts[3];
		commit.refs = parts[4].split(", ", false);
		commit.subject = parts[5];
		commits.push_back(commit);
	}
	return commits;
}

bool HEGit::is_branch_name_safe(const String &p_name) {
	// Rules of `git check-ref-format`, and nothing that looks like an option.
	if (p_name.is_empty() || p_name.begins_with("-") || p_name.begins_with("/") || p_name.ends_with("/") || p_name.ends_with(".") || p_name == "@" || p_name == "HEAD") {
		return false;
	}
	if (p_name.contains("..") || p_name.contains("//") || p_name.contains("@{")) {
		return false;
	}
	for (int i = 0; i < p_name.length(); i++) {
		const char32_t c = p_name[i];
		if (c <= 0x20 || c == 0x7f || c == '~' || c == '^' || c == ':' || c == '?' || c == '*' || c == '[' || c == '\\') {
			return false;
		}
	}
	for (const String &part : p_name.split("/")) {
		if (part.begins_with(".") || part.ends_with(".lock")) {
			return false;
		}
	}
	return true;
}

HEGit::HEGit() {
	thread.start(_thread_function, this);
}

HEGit::~HEGit() {
	exiting.set();
	semaphore.post();
	thread.wait_to_finish();
}
