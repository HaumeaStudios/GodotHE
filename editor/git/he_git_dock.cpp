/**************************************************************************/
/*  he_git_dock.cpp                                                       */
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

#include "he_git_dock.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/object/callable_mp.h"
#include "core/os/keyboard.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/editor_string_names.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/file_system/editor_paths.h"
#include "editor/script/script_editor_plugin.h"
#include "editor/themes/editor_scale.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/check_box.h"
#include "scene/gui/dialogs.h"
#include "scene/gui/flow_container.h"
#include "scene/gui/label.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/option_button.h"
#include "scene/gui/rich_text_label.h"
#include "scene/gui/split_container.h"
#include "scene/gui/tab_container.h"
#include "scene/gui/text_edit.h"
#include "scene/gui/tree.h"
#include "scene/main/timer.h"

void HEGitDock::_show_info(const String &p_text, bool p_error) {
	info->set_text(p_text);
	info->add_theme_color_override(SceneStringName(font_color), get_theme_color(p_error ? SNAME("error_color") : SNAME("font_color"), EditorStringName(Editor)));
}

void HEGitDock::_find_repository() {
	git->set_directory(ProjectSettings::get_singleton()->globalize_path("res://"));
	git->run({ "rev-parse", "--show-toplevel" }, callable_mp(this, &HEGitDock::_repository_found));
}

void HEGitDock::_show_failure(int p_code, const String &p_errors) {
	ready = false;
	status = HEGit::Status();
	status_text = String();
	last_head = String();
	changes->clear();
	history->clear();
	more->hide();
	branches->clear();
	diff_request++;
	history_request++;
	_show_diff(String());
	_update_controls();
	if (p_code == HEGit::NOT_INSTALLED) {
		_show_info(TTR("Git is not installed, or it is not in the PATH."), true);
	} else if (p_errors.contains("not a git repository")) {
		_show_info(TTR("This project is not in a Git repository."));
	} else {
		_show_info(p_errors.strip_edges(), true);
	}
}

void HEGitDock::_repository_found(int p_code, const String &p_output, const String &p_errors) {
	if (p_code != 0) {
		_show_failure(p_code, p_errors);
		return;
	}
	ready = true;
	root = p_output.strip_edges();
	git->set_directory(root);
	_refresh();
}

void HEGitDock::_queue_refresh() {
	dirty = true;
	if (is_visible_in_tree()) {
		refresh_timer->start();
	}
}

void HEGitDock::_refresh() {
	if (!ready) {
		dirty = false;
		_find_repository();
		return;
	}
	dirty = false;
	git->run({ "status", "--porcelain=v2", "--branch", "--untracked-files=all" }, callable_mp(this, &HEGitDock::_status_received));
	git->run({ "for-each-ref", "--sort=-committerdate", "--format=%(refname)", "refs/heads", "refs/remotes" }, callable_mp(this, &HEGitDock::_branches_received));
}

void HEGitDock::_status_received(int p_code, const String &p_output, const String &p_errors) {
	if (p_code != 0) {
		_show_failure(p_code, p_errors);
		return;
	}
	const bool changed = p_output != status_text;
	status_text = p_output;
	status = HEGit::parse_status(p_output);

	String text;
	if (status.unborn) {
		text = TTR("No commits yet.");
	} else if (status.detached) {
		text = vformat(TTR("Not on a branch, at %s."), status.commit.left(10));
	} else if (status.upstream.is_empty()) {
		text = TTR("This branch only exists on this computer.");
	} else if (status.ahead == 0 && status.behind == 0) {
		text = vformat(TTR("Up to date with %s, as of the last fetch."), status.upstream);
	} else {
		text = vformat(TTR("%d commits ahead and %d behind %s, as of the last fetch."), status.ahead, status.behind, status.upstream);
	}
	_show_info(text);
	if (changed) {
		_update_changes();
	} else {
		_change_selected(); // The status is the same after changing a modified file again.
	}
	_update_controls();

	const String head = status.branch + status.commit + status.upstream + itos(status.ahead) + itos(status.behind);
	if (head != last_head) {
		last_head = head;
		_load_history();
	}
}

void HEGitDock::_branches_received(int p_code, const String &p_output, const String &p_errors) {
	if (p_code != 0 || !ready) {
		return;
	}
	branches->clear();
	if (status.detached || status.unborn) {
		branches->add_item(status.detached ? status.commit.left(10) : status.branch);
		branches->set_item_metadata(-1, String());
		branches->select(0);
	}
	HashSet<String> local;
	Vector<String> remote;
	for (const String &line : p_output.split("\n", false)) {
		const String ref = line.strip_edges();
		if (ref.begins_with("refs/heads/")) {
			const String name = ref.trim_prefix("refs/heads/");
			local.insert(name);
			branches->add_item(name);
			branches->set_item_metadata(-1, name);
			if (name == status.branch) {
				branches->select(branches->get_item_count() - 1);
			}
		} else if (ref.begins_with("refs/remotes/") && !ref.ends_with("/HEAD")) {
			remote.push_back(ref.trim_prefix("refs/remotes/"));
		}
	}
	bool separator = false;
	for (const String &name : remote) {
		// Switching to a remote branch creates the local one.
		const String local_name = name.substr(name.find_char('/') + 1);
		if (local.has(local_name)) {
			continue;
		}
		if (!separator) {
			branches->add_separator(TTR("Remote"));
			separator = true;
		}
		local.insert(local_name);
		branches->add_item(name);
		branches->set_item_metadata(-1, local_name);
	}
	_update_controls();
}

static String _get_status_name(char32_t p_letter) {
	switch (p_letter) {
		case 'A':
			return TTR("Added");
		case 'D':
			return TTR("Deleted");
		case 'R':
			return TTR("Renamed");
		case 'C':
			return TTR("Copied");
		case 'T':
			return TTR("Type changed");
		case 'U':
			return TTR("Conflict");
		case '?':
			return TTR("New");
		default:
			return TTR("Modified");
	}
}

void HEGitDock::_add_change(TreeItem *p_group, const HEGit::Change &p_change, bool p_staged) {
	const char32_t letter = p_change.conflicted ? 'U' : (p_change.untracked ? '?' : (p_staged ? p_change.staged : p_change.unstaged));
	TreeItem *item = changes->create_item(p_group);
	item->set_text(0, p_change.path);
	item->set_tooltip_text(0, p_change.old_path.is_empty() ? p_change.path : vformat(TTR("%s, before %s"), p_change.path, p_change.old_path));
	item->set_text(1, _get_status_name(letter));
	item->set_meta("path", p_change.path);
	item->set_meta("old_path", p_change.old_path);
	item->set_meta("staged", p_staged);
	item->set_meta("untracked", p_change.untracked);
	StringName color = SNAME("warning_color");
	if (letter == 'A' || letter == '?') {
		color = SNAME("success_color");
	} else if (letter == 'D' || letter == 'U') {
		color = SNAME("error_color");
	}
	item->set_custom_color(1, get_theme_color(color, EditorStringName(Editor)));
	if (p_staged) {
		item->add_button(2, get_editor_theme_icon(SNAME("GuiTreeArrowDown")), BUTTON_UNSTAGE, false, TTR("Take it out of the next commit"));
	} else {
		item->add_button(2, get_editor_theme_icon(SNAME("Add")), BUTTON_STAGE, false, TTR("Include it in the next commit"));
	}
}

void HEGitDock::_update_changes() {
	String selected;
	bool selected_staged = false;
	if (changes->get_selected() && changes->get_selected()->has_meta("path")) {
		selected = changes->get_selected()->get_meta("path");
		selected_staged = changes->get_selected()->get_meta("staged");
	}
	changes->clear();
	TreeItem *tree_root = changes->create_item();
	TreeItem *staged = nullptr;
	TreeItem *unstaged = nullptr;
	int staged_count = 0;
	int unstaged_count = 0;
	for (const HEGit::Change &change : status.changes) {
		if (!change.conflicted && !change.untracked && change.staged != '.') {
			staged_count++;
		}
		if (change.conflicted || change.untracked || change.unstaged != '.') {
			unstaged_count++;
		}
	}
	const auto add_group = [&](const String &p_text) {
		TreeItem *group = changes->create_item(tree_root);
		group->set_text(0, p_text);
		group->set_selectable(0, false);
		group->set_selectable(1, false);
		group->set_selectable(2, false);
		return group;
	};
	if (staged_count > 0) {
		staged = add_group(vformat(TTR("In the Next Commit (%d)"), staged_count));
	}
	if (unstaged_count > 0) {
		unstaged = add_group(vformat(TTR("Changes (%d)"), unstaged_count));
	}
	if (staged_count + unstaged_count == 0) {
		add_group(TTR("No changes."));
	}
	for (const HEGit::Change &change : status.changes) {
		if (!change.conflicted && !change.untracked && change.staged != '.') {
			_add_change(staged, change, true);
		}
		if (change.conflicted || change.untracked || change.unstaged != '.') {
			_add_change(unstaged, change, false);
		}
	}
	TreeItem *item = tree_root;
	while (!selected.is_empty() && (item = item->get_next_in_tree())) {
		if (item->has_meta("path") && String(item->get_meta("path")) == selected && bool(item->get_meta("staged")) == selected_staged) {
			item->select(0);
			break;
		}
	}
	if (!selected.is_empty() && !changes->get_selected() && tabs->get_current_tab() == TAB_CHANGES) {
		diff_request++; // Ignores the one that may be on its way.
		_show_diff(String());
	}
}

void HEGitDock::_update_controls() {
	bool has_staged = false;
	bool has_unstaged = false;
	bool has_conflicts = false;
	for (const HEGit::Change &change : status.changes) {
		has_conflicts = has_conflicts || change.conflicted;
		has_staged = has_staged || (!change.conflicted && !change.untracked && change.staged != '.');
		has_unstaged = has_unstaged || change.untracked || change.conflicted || change.unstaged != '.';
	}
	const bool busy = !ready || pending_actions > 0;
	branches->set_disabled(busy || branches->get_item_count() == 0);
	new_branch->set_disabled(busy);
	stage_all->set_disabled(busy || !has_unstaged);
	unstage_all->set_disabled(busy || !has_staged);
	message->set_editable(ready);
	commit->set_disabled(busy || !has_staged || has_conflicts || message->get_text().strip_edges().is_empty());
	commit->set_tooltip_text(has_conflicts ? TTR("Fix the conflicts and stage those files first.") : (has_staged ? String() : TTR("There is nothing in the next commit yet.")));
	search->set_editable(ready);
	all_branches->set_disabled(!ready);
}

void HEGitDock::_load_history() {
	if (!ready || status.unborn) {
		history->clear();
		more->hide();
		return;
	}
	Vector<String> command = { "log", HEGit::LOG_FORMAT, "--date=format:%Y-%m-%d %H:%M", "--max-count=" + itos(history_limit + 1) };
	const String text = search->get_text().strip_edges();
	if (!text.is_empty()) {
		command.push_back("--regexp-ignore-case");
		command.push_back("--fixed-strings");
		command.push_back("--grep=" + text);
	}
	if (all_branches->is_pressed()) {
		command.push_back("--branches");
		command.push_back("--remotes");
	}
	history_request++;
	git->run(command, callable_mp(this, &HEGitDock::_history_received).bind(history_request));
}

void HEGitDock::_history_received(int p_code, const String &p_output, const String &p_errors, int p_request) {
	if (p_request != history_request) {
		return;
	}
	const String selected = history->get_selected() ? String(history->get_selected()->get_metadata(0)) : String();
	history->clear();
	if (p_code != 0) {
		more->hide();
		return;
	}
	TreeItem *tree_root = history->create_item();
	const Vector<HEGit::Commit> commits = HEGit::parse_log(p_output);
	const Color accent = get_theme_color(SNAME("accent_color"), EditorStringName(Editor));
	for (int i = 0; i < MIN(commits.size(), history_limit); i++) {
		const HEGit::Commit &entry = commits[i];
		TreeItem *item = history->create_item(tree_root);
		String subject = entry.subject;
		if (!entry.refs.is_empty()) {
			subject = "[" + String("] [").join(entry.refs) + "] " + subject;
			item->set_custom_color(0, accent);
		}
		item->set_text(0, subject);
		item->set_tooltip_text(0, entry.subject);
		item->set_metadata(0, entry.hash);
		item->set_text(1, entry.author);
		item->set_text(2, entry.date);
		item->set_text(3, entry.short_hash);
		if (entry.hash == selected) {
			item->select(0);
		}
	}
	more->set_visible(commits.size() > history_limit);
}

void HEGitDock::_load_more() {
	history_limit += HISTORY_PAGE;
	_load_history();
}

void HEGitDock::_search_changed(const String &p_text) {
	history_limit = HISTORY_PAGE;
	search_timer->start();
}

void HEGitDock::_request_diff(const Vector<String> &p_command) {
	diff_request++;
	git->run(p_command, callable_mp(this, &HEGitDock::_diff_received).bind(diff_request));
}

void HEGitDock::_change_selected() {
	TreeItem *item = changes->get_selected();
	if (tabs->get_current_tab() != TAB_CHANGES || !item || !item->has_meta("path")) {
		return;
	}
	const String path = item->get_meta("path");
	const String old_path = item->get_meta("old_path");
	if (item->get_meta("untracked")) {
		_request_diff({ "diff", "--no-ext-diff", "--no-textconv", "--no-index", "--", "/dev/null", path });
		return;
	}
	Vector<String> command = { "diff", "--no-ext-diff", "--no-textconv" };
	if (item->get_meta("staged")) {
		command.push_back("--cached");
		command.push_back("--find-renames");
	}
	command.push_back("--");
	if (!old_path.is_empty()) {
		command.push_back(":(top,literal)" + old_path);
	}
	command.push_back(":(top,literal)" + path);
	_request_diff(command);
}

void HEGitDock::_change_activated() {
	TreeItem *item = changes->get_selected();
	if (!item || !item->has_meta("path")) {
		return;
	}
	const String path = ProjectSettings::get_singleton()->localize_path(root.path_join(item->get_meta("path")));
	if (path.begins_with("res://") && ResourceLoader::exists(path)) {
		EditorNode::get_singleton()->load_scene_or_resource(path);
	}
}

void HEGitDock::_commit_selected() {
	TreeItem *item = history->get_selected();
	if (item && tabs->get_current_tab() == TAB_HISTORY) {
		_request_diff({ "show", "--no-ext-diff", "--no-textconv", "--stat", "--patch", "--format=commit %H%nAuthor: %an%nDate:   %ad%nRefs:   %D%n%n%B", "--date=format:%Y-%m-%d %H:%M", String(item->get_metadata(0)) });
	}
}

void HEGitDock::_tab_changed(int p_tab) {
	if (p_tab == TAB_CHANGES) {
		_change_selected();
	} else {
		_commit_selected();
	}
}

void HEGitDock::_diff_received(int p_code, const String &p_output, const String &p_errors, int p_request) {
	if (p_request != diff_request) {
		return;
	}
	const String &text = p_code != 0 && p_output.is_empty() ? p_errors : p_output;
	// Keeps the scroll and the selection when nothing changed.
	if (text != diff_text) {
		_show_diff(text);
	}
}

void HEGitDock::_show_diff(const String &p_text) {
	diff_text = p_text;
	diff->clear();
	const Color added = get_theme_color(SNAME("success_color"), EditorStringName(Editor));
	const Color removed = get_theme_color(SNAME("error_color"), EditorStringName(Editor));
	const Color header = get_theme_color(SNAME("accent_color"), EditorStringName(Editor));
	const PackedStringArray lines = p_text.replace("\r\n", "\n").split("\n");
	diff->push_font(get_theme_font(SNAME("source"), EditorStringName(EditorFonts)));
	bool in_hunk = false;
	const int count = MIN(lines.size(), MAX_DIFF_LINES);
	for (int i = 0; i < count; i++) {
		// Files with old line endings leave them inside the line.
		const String line = lines[i].trim_suffix("\r").left(1000);
		if (line.begins_with("diff ")) {
			in_hunk = false;
		} else if (line.begins_with("@@")) {
			in_hunk = true;
		}
		bool colored = true;
		if (line.begins_with("diff ") || line.begins_with("@@") || line.begins_with("commit ")) {
			diff->push_color(header);
		} else if (in_hunk && line.begins_with("+")) {
			diff->push_color(added);
		} else if (in_hunk && line.begins_with("-")) {
			diff->push_color(removed);
		} else {
			colored = false;
		}
		diff->add_text(line);
		if (colored) {
			diff->pop();
		}
		diff->add_newline();
	}
	diff->pop();
	if (lines.size() > MAX_DIFF_LINES) {
		diff->add_text(vformat(TTR("%d more lines are not shown."), lines.size() - MAX_DIFF_LINES));
	}
	diff->scroll_to_line(0);
}

Vector<String> HEGitDock::_get_unstage_command(const Vector<String> &p_paths) const {
	Vector<String> command;
	if (status.unborn) {
		command = { "rm", "--cached", "--force", "--quiet", "-r", "--" };
	} else {
		command = { "reset", "--quiet", "HEAD", "--" };
	}
	for (const String &path : p_paths) {
		command.push_back(":(top,literal)" + path);
	}
	if (p_paths.is_empty()) {
		command.push_back(":/");
	}
	return command;
}

void HEGitDock::_run_action(const Vector<Vector<String>> &p_commands, bool p_files_change) {
	pending_actions++;
	_update_controls();
	git->run(p_commands, callable_mp(this, &HEGitDock::_action_done).bind(p_files_change));
}

void HEGitDock::_action_done(int p_code, const String &p_output, const String &p_errors, bool p_files_change) {
	pending_actions--;
	if (p_code == 0 && p_files_change) {
		EditorFileSystem::get_singleton()->scan_changes();
		// Open scenes, scripts and settings would overwrite the new files with the old ones.
		EditorNode::get_singleton()->scan_external_changes();
		EditorInterface::get_singleton()->get_script_editor()->reload_open_files();
	}
	if (p_code != 0) {
		EditorNode::get_singleton()->show_warning((p_output + "\n" + p_errors).strip_edges(), TTR("Git"));
	}
	_refresh();
	_update_controls();
}

void HEGitDock::_change_button_clicked(TreeItem *p_item, int p_column, int p_id, int p_mouse_button) {
	if (p_mouse_button != int(MouseButton::LEFT) || pending_actions > 0) {
		return;
	}
	Vector<String> paths = { String(p_item->get_meta("path")) };
	if (p_id == BUTTON_STAGE) {
		_run_action({ { "add", "--all", "--", ":(top,literal)" + paths[0] } }, false);
	} else {
		const String old_path = p_item->get_meta("old_path");
		if (!old_path.is_empty()) {
			paths.push_back(old_path);
		}
		_run_action({ _get_unstage_command(paths) }, false);
	}
}

void HEGitDock::_stage_all() {
	_run_action({ { "add", "--all", "--", ":/" } }, false);
}

void HEGitDock::_unstage_all() {
	_run_action({ _get_unstage_command(Vector<String>()) }, false);
}

void HEGitDock::_message_changed() {
	_update_controls();
}

void HEGitDock::_commit() {
	const String path = EditorPaths::get_singleton()->get_project_data_dir().path_join("he/commit_message.txt");
	DirAccess::make_dir_recursive_absolute(path.get_base_dir());
	{
		Ref<FileAccess> file = FileAccess::open(path, FileAccess::WRITE);
		if (file.is_null()) {
			EditorNode::get_singleton()->show_warning(TTR("Can't write the commit message."), TTR("Git"));
			return;
		}
		file->store_string(message->get_text().strip_edges() + "\n");
	}
	pending_actions++;
	_update_controls();
	git->run({ "commit", "--quiet", "--file", ProjectSettings::get_singleton()->globalize_path(path) }, callable_mp(this, &HEGitDock::_commit_done));
}

void HEGitDock::_commit_done(int p_code, const String &p_output, const String &p_errors) {
	DirAccess::remove_absolute(EditorPaths::get_singleton()->get_project_data_dir().path_join("he/commit_message.txt"));
	if (p_code == 0) {
		message->set_text(String());
	}
	_action_done(p_code, p_output, p_errors, false);
}

void HEGitDock::_save_everything() {
	EditorNode::get_singleton()->save_all_scenes();
	EditorInterface::get_singleton()->get_script_editor()->save_all_scripts();
}

void HEGitDock::_branch_selected(int p_index) {
	const String name = branches->get_item_metadata(p_index);
	if (name.is_empty() || name == status.branch) {
		return;
	}
	_save_everything();
	// Git refuses to switch if it would lose changes.
	_run_action({ { "switch", name } }, true);
}

void HEGitDock::_new_branch() {
	branch_name->clear();
	branch_dialog->get_ok_button()->set_disabled(true);
	branch_dialog->popup_centered(Size2(320, 0) * EDSCALE);
	branch_name->grab_focus();
}

void HEGitDock::_branch_name_changed(const String &p_name) {
	branch_dialog->get_ok_button()->set_disabled(!HEGit::is_branch_name_safe(p_name.strip_edges()));
}

void HEGitDock::_create_branch() {
	const String name = branch_name->get_text().strip_edges();
	if (HEGit::is_branch_name_safe(name)) {
		_run_action({ { "switch", "--create", name } }, false);
	}
}

void HEGitDock::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_READY: {
			EditorFileSystem::get_singleton()->connect("filesystem_changed", callable_mp(this, &HEGitDock::_queue_refresh));
			EditorNode::get_singleton()->connect("resource_saved", callable_mp(this, &HEGitDock::_queue_refresh).unbind(1));
			EditorNode::get_singleton()->connect("scene_saved", callable_mp(this, &HEGitDock::_queue_refresh).unbind(1));
		} break;
		case NOTIFICATION_APPLICATION_FOCUS_IN: {
			_queue_refresh();
		} break;
		case NOTIFICATION_VISIBILITY_CHANGED: {
			if (is_visible_in_tree() && dirty) {
				_refresh();
			}
		} break;
		case NOTIFICATION_THEME_CHANGED: {
			new_branch->set_button_icon(get_editor_theme_icon(SNAME("Add")));
			refresh->set_button_icon(get_editor_theme_icon(SNAME("Reload")));
			search->set_right_icon(get_editor_theme_icon(SNAME("Search")));
			if (ready && !status_text.is_empty()) {
				_update_changes();
			}
			if (!diff_text.is_empty()) {
				_show_diff(diff_text);
			}
		} break;
	}
}

HEGitDock::HEGitDock() {
	git = memnew(HEGit);

	set_name("Source Control");
	set_icon_name("VcsBranches");
	set_default_slot(EditorDock::DOCK_SLOT_BOTTOM);
	set_available_layouts(EditorDock::DOCK_LAYOUT_HORIZONTAL | EditorDock::DOCK_LAYOUT_FLOATING);

	VBoxContainer *box = memnew(VBoxContainer);
	add_child(box);

	HBoxContainer *bar = memnew(HBoxContainer);
	box->add_child(bar);
	branches = memnew(OptionButton);
	branches->set_accessibility_name(TTRC("Branch"));
	branches->set_tooltip_text(TTRC("Current branch. Scenes and scripts are saved before switching."));
	branches->connect(SceneStringName(item_selected), callable_mp(this, &HEGitDock::_branch_selected));
	bar->add_child(branches);
	new_branch = memnew(Button);
	new_branch->set_tooltip_text(TTRC("Create a branch from the current commit."));
	new_branch->set_accessibility_name(TTRC("New Branch"));
	new_branch->connect(SceneStringName(pressed), callable_mp(this, &HEGitDock::_new_branch));
	bar->add_child(new_branch);
	refresh = memnew(Button);
	refresh->set_tooltip_text(TTRC("Refresh"));
	refresh->set_accessibility_name(TTRC("Refresh"));
	refresh->connect(SceneStringName(pressed), callable_mp(this, &HEGitDock::_refresh));
	bar->add_child(refresh);
	info = memnew(Label);
	info->set_h_size_flags(SIZE_EXPAND_FILL);
	info->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	bar->add_child(info);

	split = memnew(HSplitContainer);
	split->set_v_size_flags(SIZE_EXPAND_FILL);
	box->add_child(split);
	tabs = memnew(TabContainer);
	tabs->set_h_size_flags(SIZE_EXPAND_FILL);
	tabs->set_custom_minimum_size(Size2(320, 0) * EDSCALE);
	split->add_child(tabs);

	HSplitContainer *changes_box = memnew(HSplitContainer);
	changes_box->set_name(TTRC("Changes"));
	tabs->add_child(changes_box);
	changes = memnew(Tree);
	changes->set_h_size_flags(SIZE_EXPAND_FILL);
	changes->set_custom_minimum_size(Size2(200, 160) * EDSCALE);
	changes->set_columns(3);
	changes->set_hide_root(true);
	changes->set_select_mode(Tree::SELECT_ROW);
	changes->set_column_expand(1, false);
	changes->set_column_custom_minimum_width(1, 110 * EDSCALE);
	changes->set_column_expand(2, false);
	changes->set_accessibility_name(TTRC("Changes"));
	changes->connect(SceneStringName(item_selected), callable_mp(this, &HEGitDock::_change_selected));
	changes->connect("item_activated", callable_mp(this, &HEGitDock::_change_activated));
	changes->connect("button_clicked", callable_mp(this, &HEGitDock::_change_button_clicked));
	changes_box->add_child(changes);

	VBoxContainer *commit_box = memnew(VBoxContainer);
	commit_box->set_custom_minimum_size(Size2(200, 0) * EDSCALE);
	changes_box->add_child(commit_box);
	HFlowContainer *stage_bar = memnew(HFlowContainer);
	commit_box->add_child(stage_bar);
	stage_all = memnew(Button);
	stage_all->set_text(TTRC("Stage All"));
	stage_all->connect(SceneStringName(pressed), callable_mp(this, &HEGitDock::_stage_all));
	stage_bar->add_child(stage_all);
	unstage_all = memnew(Button);
	unstage_all->set_text(TTRC("Unstage All"));
	unstage_all->connect(SceneStringName(pressed), callable_mp(this, &HEGitDock::_unstage_all));
	stage_bar->add_child(unstage_all);
	message = memnew(TextEdit);
	message->set_placeholder(TTRC("Commit Message"));
	message->set_accessibility_name(TTRC("Commit Message"));
	message->set_line_wrapping_mode(TextEdit::LineWrappingMode::LINE_WRAPPING_BOUNDARY);
	message->set_v_size_flags(SIZE_EXPAND_FILL);
	message->set_custom_minimum_size(Size2(0, 50) * EDSCALE);
	message->connect(SceneStringName(text_changed), callable_mp(this, &HEGitDock::_message_changed));
	commit_box->add_child(message);
	commit = memnew(Button);
	commit->set_text(TTRC("Commit"));
	commit->connect(SceneStringName(pressed), callable_mp(this, &HEGitDock::_commit));
	commit_box->add_child(commit);

	VBoxContainer *history_box = memnew(VBoxContainer);
	history_box->set_name(TTRC("History"));
	tabs->add_child(history_box);
	HBoxContainer *history_bar = memnew(HBoxContainer);
	history_box->add_child(history_bar);
	search = memnew(LineEdit);
	search->set_placeholder(TTRC("Search Messages"));
	search->set_accessibility_name(TTRC("Search Messages"));
	search->set_clear_button_enabled(true);
	search->set_h_size_flags(SIZE_EXPAND_FILL);
	search->connect(SceneStringName(text_changed), callable_mp(this, &HEGitDock::_search_changed));
	history_bar->add_child(search);
	all_branches = memnew(CheckBox);
	all_branches->set_text(TTRC("All Branches"));
	all_branches->connect(SceneStringName(toggled), callable_mp(this, &HEGitDock::_load_history).unbind(1));
	history_bar->add_child(all_branches);
	history = memnew(Tree);
	history->set_v_size_flags(SIZE_EXPAND_FILL);
	history->set_custom_minimum_size(Size2(0, 120) * EDSCALE);
	history->set_columns(4);
	history->set_hide_root(true);
	history->set_select_mode(Tree::SELECT_ROW);
	history->set_accessibility_name(TTRC("History"));
	history->set_column_expand_ratio(0, 5);
	history->set_column_clip_content(0, true);
	history->set_column_expand_ratio(1, 1);
	history->set_column_clip_content(1, true);
	history->set_column_expand(2, false);
	history->set_column_custom_minimum_width(2, 160 * EDSCALE);
	history->set_column_expand(3, false);
	history->set_column_custom_minimum_width(3, 90 * EDSCALE);
	history->connect(SceneStringName(item_selected), callable_mp(this, &HEGitDock::_commit_selected));
	history_box->add_child(history);
	more = memnew(Button);
	more->set_text(TTRC("Load More"));
	more->hide();
	more->connect(SceneStringName(pressed), callable_mp(this, &HEGitDock::_load_more));
	history_box->add_child(more);
	tabs->connect("tab_changed", callable_mp(this, &HEGitDock::_tab_changed));

	diff = memnew(RichTextLabel);
	diff->set_h_size_flags(SIZE_EXPAND_FILL);
	diff->set_custom_minimum_size(Size2(260, 0) * EDSCALE);
	diff->set_autowrap_mode(TextServer::AUTOWRAP_OFF);
	diff->set_selection_enabled(true);
	diff->set_context_menu_enabled(true);
	diff->set_accessibility_name(TTRC("Differences"));
	split->add_child(diff);

	refresh_timer = memnew(Timer);
	refresh_timer->set_one_shot(true);
	refresh_timer->set_wait_time(0.3);
	refresh_timer->connect("timeout", callable_mp(this, &HEGitDock::_refresh));
	add_child(refresh_timer);
	search_timer = memnew(Timer);
	search_timer->set_one_shot(true);
	search_timer->set_wait_time(0.3);
	search_timer->connect("timeout", callable_mp(this, &HEGitDock::_load_history));
	add_child(search_timer);

	branch_dialog = memnew(ConfirmationDialog);
	branch_dialog->set_title(TTRC("New Branch"));
	branch_dialog->set_ok_button_text(TTRC("Create"));
	branch_name = memnew(LineEdit);
	branch_name->set_placeholder(TTRC("Branch Name"));
	branch_name->set_accessibility_name(TTRC("Branch Name"));
	branch_name->connect(SceneStringName(text_changed), callable_mp(this, &HEGitDock::_branch_name_changed));
	branch_dialog->add_child(branch_name);
	branch_dialog->register_text_enter(branch_name);
	branch_dialog->connect(SceneStringName(confirmed), callable_mp(this, &HEGitDock::_create_branch));
	add_child(branch_dialog);

	_update_controls();
}

HEGitDock::~HEGitDock() {
	memdelete(git);
}
