/**************************************************************************/
/*  he_native_crash.cpp                                                   */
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

#include "he_native_crash.h"

#include "core/object/script_backtrace.h"
#include "core/object/script_language.h"
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "core/version.h"

#if defined(WINDOWS_ENABLED)
#include <windows.h>
#elif defined(UNIX_ENABLED) && !defined(WEB_ENABLED)
#include <unistd.h>

#include <csignal>
#include <cstdlib>
#endif

#if defined(WINDOWS_ENABLED) || (defined(UNIX_ENABLED) && !defined(WEB_ENABLED))
// The report can wait forever for a lock that was taken when the game crashed.
static constexpr int REPORT_TIMEOUT_SECONDS = 5;

static void _print_report() {
	static SafeFlag reported;
	if (reported.is_set()) {
		return; // The report crashed too.
	}
	reported.set();
	print_error("\n================================================================");
	print_error(vformat("The game crashed. %s (%s)", GODOT_VERSION_FULL_NAME, GODOT_VERSION_HASH));
	for (const Ref<ScriptBacktrace> &backtrace : ScriptServer::capture_script_backtraces(false)) {
		if (!backtrace->is_empty()) {
			print_error(backtrace->format());
		}
	}
	print_error("================================================================");
}
#endif

#if defined(WINDOWS_ENABLED)
static SafeFlag report_finished;

static DWORD WINAPI _end_if_stuck(LPVOID p_data) {
	Sleep(REPORT_TIMEOUT_SECONDS * 1000);
	if (!report_finished.is_set()) {
		TerminateProcess(GetCurrentProcess(), EXIT_FAILURE);
	}
	return 0;
}

static LONG WINAPI _handle_exception(EXCEPTION_POINTERS *p_exception) {
	HANDLE thread = CreateThread(nullptr, 0, _end_if_stuck, nullptr, 0, nullptr);
	if (thread) {
		CloseHandle(thread);
	}
	_print_report();
	report_finished.set();
	return EXCEPTION_CONTINUE_SEARCH;
}

void HENativeCrashHandler::install() {
	// To have where to run after a stack overflow.
	ULONG reserved = 128 * 1024;
	SetThreadStackGuarantee(&reserved);
	SetUnhandledExceptionFilter(_handle_exception);
}
#elif defined(UNIX_ENABLED) && !defined(WEB_ENABLED)
static struct sigaction previous_actions[NSIG];

static void _handle_signal(int p_signal) {
	// The next time it goes to who handled it before, which is usually the system.
	sigaction(p_signal, &previous_actions[p_signal], nullptr);
	signal(SIGALRM, SIG_DFL);
	alarm(REPORT_TIMEOUT_SECONDS);
	_print_report();
	alarm(0);
	raise(p_signal);
}

void HENativeCrashHandler::install() {
	// To have where to run after a stack overflow. It has to last until the process ends.
	static constexpr size_t STACK_SIZE = 256 * 1024;
	stack_t stack = {};
	stack.ss_sp = malloc(STACK_SIZE);
	stack.ss_size = STACK_SIZE;
	if (stack.ss_sp) {
		sigaltstack(&stack, nullptr);
	}
	struct sigaction action = {};
	action.sa_handler = _handle_signal;
	action.sa_flags = SA_ONSTACK;
	sigemptyset(&action.sa_mask);
	for (const int code : { SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT, SIGTRAP }) {
		sigaction(code, &action, &previous_actions[code]);
	}
}
#else
void HENativeCrashHandler::install() {}
#endif
