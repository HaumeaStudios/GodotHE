/**************************************************************************/
/*  he_git_dock.h                                                         */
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

#include "editor/docks/editor_dock.h"
#include "editor/git/he_git.h"

class Button;
class CheckBox;
class ConfirmationDialog;
class Label;
class LineEdit;
class OptionButton;
class RichTextLabel;
class SplitContainer;
class TabContainer;
class TextEdit;
class Timer;
class Tree;
class TreeItem;

// Branches, changes, history and diffs of the repository the project is in.
class HEGitDock : public EditorDock {
	GDCLASS(HEGitDock, EditorDock);

	static constexpr int HISTORY_PAGE = 200;
	static constexpr int MAX_DIFF_LINES = 4000;

	enum {
		BUTTON_STAGE,
		BUTTON_UNSTAGE,
	};

	enum {
		TAB_CHANGES,
		TAB_HISTORY,
	};

	HEGit *git = nullptr;
	String root;
	bool ready = false; // There is a repository.
	bool dirty = true;
	HEGit::Status status;
	String status_text;
	String last_head;
	String diff_text;
	int history_limit = HISTORY_PAGE;
	int diff_request = 0;
	int history_request = 0;
	int pending_actions = 0;

	OptionButton *branches = nullptr;
	Button *new_branch = nullptr;
	Button *refresh = nullptr;
	Label *info = nullptr;
	SplitContainer *split = nullptr;
	TabContainer *tabs = nullptr;
	Tree *changes = nullptr;
	Button *stage_all = nullptr;
	Button *unstage_all = nullptr;
	TextEdit *message = nullptr;
	Button *commit = nullptr;
	Tree *history = nullptr;
	LineEdit *search = nullptr;
	CheckBox *all_branches = nullptr;
	Button *more = nullptr;
	RichTextLabel *diff = nullptr;
	Timer *refresh_timer = nullptr;
	Timer *search_timer = nullptr;
	ConfirmationDialog *branch_dialog = nullptr;
	LineEdit *branch_name = nullptr;

	void _show_info(const String &p_text, bool p_error = false);
	void _find_repository();
	void _repository_found(int p_code, const String &p_output, const String &p_errors);
	void _show_failure(int p_code, const String &p_errors);
	void _queue_refresh();
	void _refresh();
	void _status_received(int p_code, const String &p_output, const String &p_errors);
	void _branches_received(int p_code, const String &p_output, const String &p_errors);
	void _update_changes();
	void _add_change(TreeItem *p_group, const HEGit::Change &p_change, bool p_staged);
	void _update_controls();

	void _load_history();
	void _history_received(int p_code, const String &p_output, const String &p_errors, int p_request);
	void _load_more();
	void _search_changed(const String &p_text);

	void _change_selected();
	void _change_activated();
	void _change_button_clicked(TreeItem *p_item, int p_column, int p_id, int p_mouse_button);
	void _commit_selected();
	void _tab_changed(int p_tab);
	void _request_diff(const Vector<String> &p_command);
	void _diff_received(int p_code, const String &p_output, const String &p_errors, int p_request);
	void _show_diff(const String &p_text);

	Vector<String> _get_unstage_command(const Vector<String> &p_paths) const;
	void _run_action(const Vector<Vector<String>> &p_commands, bool p_files_change);
	void _action_done(int p_code, const String &p_output, const String &p_errors, bool p_files_change);
	void _stage_all();
	void _unstage_all();
	void _message_changed();
	void _commit();
	void _commit_done(int p_code, const String &p_output, const String &p_errors);
	void _branch_selected(int p_index);
	void _new_branch();
	void _branch_name_changed(const String &p_name);
	void _create_branch();
	void _save_everything();

protected:
	void _notification(int p_what);

public:
	HEGitDock();
	~HEGitDock();
};
