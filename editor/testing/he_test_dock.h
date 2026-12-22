/**************************************************************************/
/*  he_test_dock.h                                                        */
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

#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/templates/hash_map.h"
#include "editor/docks/editor_dock.h"

class Button;
class CheckBox;
class Label;
class LineEdit;
class RichTextLabel;
class SplitContainer;
class Timer;
class Tree;
class TreeItem;

// Finds the tests of the project and runs them in another process.
class HETestDock : public EditorDock {
	GDCLASS(HETestDock, EditorDock);

	Button *run_all = nullptr;
	Button *run_selected = nullptr;
	Button *run_failed = nullptr;
	Button *debug_selected = nullptr;
	Button *stop = nullptr;
	Button *refresh = nullptr;
	LineEdit *filter = nullptr;
	CheckBox *run_on_save = nullptr;
	CheckBox *show_window = nullptr;
	Label *summary = nullptr;
	SplitContainer *split = nullptr;
	Tree *tree = nullptr;
	RichTextLabel *details = nullptr;
	Timer *poll_timer = nullptr;
	Timer *save_timer = nullptr;

	HashMap<String, Dictionary> results;
	HashMap<String, TreeItem *> items;
	bool scanned = false;
	bool dirty = true;

	ProcessID process = 0;
	ProcessID child = 0; // Started by the other one, for a test that runs on its own.
	bool debugging = false;
	String report_path;
	uint64_t report_position = 0;
	String current_test;
	bool run_finished = false;
	bool stopped_early = false;
	int expected_count = 0;
	int done_count = 0;

	void _scan();
	void _files_changed();
	TreeItem *_get_file_item(const String &p_path);
	TreeItem *_add_test_item(TreeItem *p_parent, const String &p_id, const String &p_name, int p_line);
	void _update_item(TreeItem *p_item, const String &p_status);
	void _update_file_status(const String &p_path);
	void _update_buttons();
	void _update_summary();
	void _filter_changed(const String &p_text);
	bool _filter_item(TreeItem *p_item, const String &p_text);
	void _run(const Vector<String> &p_targets, bool p_debug = false);
	void _run_all();
	void _run_automatically();
	void _run_selected();
	void _debug_selected();
	void _run_failed();
	void _stop();
	void _kill_processes();
	void _poll();
	void _read_report();
	void _process_event(const Dictionary &p_event);
	void _process_ended();
	void _item_selected();
	void _item_activated();
	void _show_details(const String &p_id);
	void _meta_clicked(const Variant &p_meta);
	void _open_location(const String &p_path, int p_line);
	void _option_toggled(bool p_pressed);
	void _resource_saved(const Ref<Resource> &p_resource);

protected:
	void _notification(int p_what);

public:
	HETestDock();
};
