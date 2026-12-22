/**************************************************************************/
/*  test_he_git.cpp                                                       */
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

#include "tests/test_macros.h"

TEST_FORCE_LINK(test_he_git)

#ifdef TOOLS_ENABLED

#include "editor/git/he_git.h"
#include "editor/testing/he_test_suite.h"

namespace TestHEGit {

TEST_CASE("[Editor][HEGit] Read the status") {
	const String output =
			"# branch.oid 1234567890\n"
			"# branch.head main\n"
			"# branch.upstream origin/main\n"
			"# branch.ab +2 -3\n"
			"1 M. N... 100644 100644 100644 aaa bbb staged file.gd\n"
			"1 .M N... 100644 100644 100644 aaa bbb changed.gd\n"
			"2 R. N... 100644 100644 100644 aaa bbb R100 new name.gd\told name.gd\n"
			"u UU N... 100644 100644 100644 100644 aaa bbb ccc both.gd\n"
			"? \"quoted \\\"name\\\".txt\"\n";
	const HEGit::Status status = HEGit::parse_status(output);
	CHECK(status.branch == "main");
	CHECK(status.upstream == "origin/main");
	CHECK(status.ahead == 2);
	CHECK(status.behind == 3);
	CHECK_FALSE(status.detached);
	CHECK_FALSE(status.unborn);
	REQUIRE(status.changes.size() == 5);
	CHECK(status.changes[0].path == "staged file.gd");
	CHECK(status.changes[0].staged == 'M');
	CHECK(status.changes[0].unstaged == '.');
	CHECK(status.changes[1].unstaged == 'M');
	CHECK(status.changes[2].path == "new name.gd");
	CHECK(status.changes[2].old_path == "old name.gd");
	CHECK(status.changes[3].path == "both.gd");
	CHECK(status.changes[3].conflicted);
	CHECK(status.changes[4].path == "quoted \"name\".txt");
	CHECK(status.changes[4].untracked);
}

TEST_CASE("[Editor][HEGit] Read a repository without commits or a branch") {
	CHECK(HEGit::parse_status("# branch.oid (initial)\n# branch.head main\n").unborn);
	CHECK(HEGit::parse_status("# branch.oid 1234\n# branch.head (detached)\n").detached);
	CHECK(HEGit::parse_status("").changes.is_empty());
	CHECK(HEGit::parse_status("1 M\n2\nu x\n").changes.is_empty());
}

TEST_CASE("[Editor][HEGit] Read the history") {
	const String separator = String::chr(0x1f);
	const String line = String(separator).join({ "hash", "short", "Author", "2026-01-01", "HEAD -> main, tag: v1", "Subject" });
	const Vector<HEGit::Commit> commits = HEGit::parse_log(line + "\nnot a commit\n");
	REQUIRE(commits.size() == 1);
	CHECK(commits[0].hash == "hash");
	CHECK(commits[0].refs.size() == 2);
	CHECK(commits[0].subject == "Subject");
}

TEST_CASE("[Editor][HEGit] Branch names") {
	for (const char *name : { "main", "feat/new-thing", "v1.2" }) {
		CHECK_MESSAGE(HEGit::is_branch_name_safe(name), name);
	}
	for (const char *name : { "", "-D", "--force", "a b", "a..b", "a/", "/a", "a.lock", ".a", "a/.b", "a~1", "a^", "a:b", "@", "HEAD", "a@{1}", "a\\b" }) {
		CHECK_FALSE_MESSAGE(HEGit::is_branch_name_safe(name), name);
	}
}

TEST_CASE("[Editor][HEGit] Arguments on Windows") {
	CHECK(HEGit::escape_windows_argument("status") == "status");
	CHECK(HEGit::escape_windows_argument("two words") == "two words");
	CHECK(HEGit::escape_windows_argument("a \"b\"") == "a \\\"b\\\"");
	CHECK(HEGit::escape_windows_argument("a\\\"b") == "a\\\\\\\"b");
	CHECK(HEGit::escape_windows_argument("C:\\dir\\") == "C:\\dir\\");
	CHECK(HEGit::escape_windows_argument("C:\\my dir\\") == "C:\\my dir\\\\");
}

TEST_CASE("[Editor][HETestSuite] Names of test files") {
	CHECK(HETestSuite::is_test_file("res://tests/test_player.gd"));
	CHECK(HETestSuite::is_test_file("res://player_test.gd"));
	CHECK_FALSE(HETestSuite::is_test_file("res://player.gd"));
	CHECK_FALSE(HETestSuite::is_test_file("res://test_player.tscn"));
	CHECK_FALSE(HETestSuite::is_test_file("res://latest.gd"));
}

} // namespace TestHEGit

#endif // TOOLS_ENABLED
