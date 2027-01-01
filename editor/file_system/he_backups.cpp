/**************************************************************************/
/*  he_backups.cpp                                                        */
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

#include "he_backups.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/time.h"
#include "editor/file_system/editor_paths.h"

String HEBackups::_get_directory() {
	return ProjectSettings::get_singleton()->globalize_path(EditorPaths::get_singleton()->get_project_data_dir().path_join("he/backup"));
}

String HEBackups::_get_prefix(const String &p_path) {
	// The hash tells apart files with the same name in different folders.
	return p_path.get_file().get_basename() + "." + p_path.md5_text().left(8) + ".";
}

Vector<String> HEBackups::_list(const String &p_path) {
	Vector<String> backups;
	const String directory = _get_directory();
	if (!DirAccess::dir_exists_absolute(directory)) {
		return backups;
	}
	const String prefix = _get_prefix(p_path);
	for (const String &file : DirAccess::get_files_at(directory)) {
		if (file.begins_with(prefix)) {
			backups.push_back(directory.path_join(file));
		}
	}
	backups.sort();
	return backups;
}

String HEBackups::prepare(const String &p_path) {
	const String directory = _get_directory();
	ERR_FAIL_COND_V(DirAccess::make_dir_recursive_absolute(directory) != OK, String());

	// The names have to sort by age, also for backups made in the same millisecond.
	uint64_t time = uint64_t(Time::get_singleton()->get_unix_time_from_system() * 1000.0);
	String path;
	do {
		path = directory.path_join(_get_prefix(p_path) + String::num_uint64(time++) + "." + p_path.get_extension());
	} while (FileAccess::exists(path) || path <= get_latest(p_path));
	return path;
}

void HEBackups::prune(const String &p_path) {
	const Vector<String> backups = _list(p_path);
	for (int i = 0; i < backups.size() - MAX_BACKUPS; i++) {
		DirAccess::remove_absolute(backups[i]);
	}
}

bool HEBackups::save_text(const String &p_path, const String &p_text) {
	const String backup = prepare(p_path);
	ERR_FAIL_COND_V(backup.is_empty(), false);
	{
		Ref<FileAccess> file = FileAccess::open(backup, FileAccess::WRITE);
		ERR_FAIL_COND_V_MSG(file.is_null(), false, vformat("Can't write the backup of \"%s\".", p_path));
		file->store_string(p_text);
		ERR_FAIL_COND_V_MSG(file->get_error() != OK, false, vformat("Can't write the backup of \"%s\".", p_path));
	}
	prune(p_path);
	return true;
}

bool HEBackups::save_copy(const String &p_path) {
	const String backup = prepare(p_path);
	ERR_FAIL_COND_V(backup.is_empty(), false);
	ERR_FAIL_COND_V_MSG(DirAccess::copy_absolute(p_path, backup) != OK, false, vformat("Can't write the backup of \"%s\".", p_path));
	prune(p_path);
	return true;
}

String HEBackups::get_latest(const String &p_path) {
	const Vector<String> backups = _list(p_path);
	return backups.is_empty() ? String() : backups[backups.size() - 1];
}
