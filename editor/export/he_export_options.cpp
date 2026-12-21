/**************************************************************************/
/*  he_export_options.cpp                                                 */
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

#include "he_export_options.h"

#include "core/io/dir_access.h"
#include "core/io/he_pack_protection.h"
#include "core/os/os.h"
#include "editor/export/editor_export_platform.h"
#include "editor/file_system/editor_paths.h"

String HEExportOptions::_get_config_path() {
	return EditorPaths::get_singleton()->get_project_data_dir().path_join("he/export.cfg");
}

Variant HEExportOptions::_get(const Ref<EditorExportPreset> &p_preset, const String &p_option, const Variant &p_default) {
	Ref<ConfigFile> config;
	config.instantiate();
	if (p_preset.is_null() || config->load(_get_config_path()) != OK) {
		return p_default;
	}
	return config->get_value(p_preset->get_name(), p_option, p_default);
}

void HEExportOptions::_set(const Ref<EditorExportPreset> &p_preset, const String &p_option, const Variant &p_value) {
	ERR_FAIL_COND(p_preset.is_null());
	const String path = _get_config_path();
	DirAccess::make_dir_recursive_absolute(path.get_base_dir());
	Ref<ConfigFile> config;
	config.instantiate();
	config->load(path);
	config->set_value(p_preset->get_name(), p_option, p_value);
	ERR_FAIL_COND_MSG(config->save(path) != OK, "Can't save the Godot HE export options.");
}

bool HEExportOptions::is_protection_supported(const Ref<EditorExportPreset> &p_preset) {
	if (p_preset.is_null() || p_preset->get_platform().is_null()) {
		return false;
	}
	const String os_name = p_preset->get_platform()->get_os_name();
	return os_name == "Windows" || os_name == "Linux" || os_name == "macOS";
}

bool HEExportOptions::is_protection_enabled(const Ref<EditorExportPreset> &p_preset) {
	if (!is_protection_supported(p_preset)) {
		return false;
	}
	const String from_env = OS::get_singleton()->get_environment(ENV_PROTECT);
	if (!from_env.is_empty()) {
		return from_env == "1";
	}
	return _get(p_preset, "protect", true);
}

void HEExportOptions::set_protection_enabled(const Ref<EditorExportPreset> &p_preset, bool p_enabled) {
	_set(p_preset, "protect", p_enabled);
}

bool HEExportOptions::is_native_supported(const Ref<EditorExportPreset> &p_preset) {
	if (is_protection_supported(p_preset)) {
		return true;
	}
	if (p_preset.is_null() || p_preset->get_platform().is_null()) {
		return false;
	}
	const String os_name = p_preset->get_platform()->get_os_name();
	return os_name == "Android" || os_name == "Web" || os_name == "iOS" || os_name == "visionOS";
}

bool HEExportOptions::is_native_enabled(const Ref<EditorExportPreset> &p_preset) {
	if (!is_native_supported(p_preset)) {
		return false;
	}
	const String from_env = OS::get_singleton()->get_environment(ENV_NATIVE);
	if (!from_env.is_empty()) {
		return from_env == "1";
	}
	return _get(p_preset, "native", true);
}

void HEExportOptions::set_native_enabled(const Ref<EditorExportPreset> &p_preset, bool p_enabled) {
	_set(p_preset, "native", p_enabled);
}

bool HEExportOptions::is_only_native_enabled(const Ref<EditorExportPreset> &p_preset) {
	if (!is_native_enabled(p_preset)) {
		return false;
	}
	const String from_env = OS::get_singleton()->get_environment(ENV_ONLY_NATIVE);
	if (!from_env.is_empty()) {
		return from_env == "1";
	}
	return _get(p_preset, "only_native", is_protection_enabled(p_preset));
}

bool HEExportOptions::is_only_native_chosen(const Ref<EditorExportPreset> &p_preset) {
	return is_only_native_enabled(p_preset) && (OS::get_singleton()->has_environment(ENV_ONLY_NATIVE) || bool(_get(p_preset, "only_native", false)));
}

void HEExportOptions::set_only_native_enabled(const Ref<EditorExportPreset> &p_preset, bool p_enabled) {
	_set(p_preset, "only_native", p_enabled);
}

bool HEExportOptions::is_native_lines_enabled(const Ref<EditorExportPreset> &p_preset) {
	if (!is_native_enabled(p_preset)) {
		return false;
	}
	const String from_env = OS::get_singleton()->get_environment(ENV_NATIVE_LINES);
	if (!from_env.is_empty()) {
		return from_env == "1";
	}
	return _get(p_preset, "native_lines", false);
}

void HEExportOptions::set_native_lines_enabled(const Ref<EditorExportPreset> &p_preset, bool p_enabled) {
	_set(p_preset, "native_lines", p_enabled);
}

bool HEExportOptions::is_native_symbols_enabled(const Ref<EditorExportPreset> &p_preset) {
	if (!is_native_enabled(p_preset)) {
		return false;
	}
	const String from_env = OS::get_singleton()->get_environment(ENV_NATIVE_SYMBOLS);
	if (!from_env.is_empty()) {
		return from_env == "1";
	}
	return _get(p_preset, "native_symbols", false);
}

void HEExportOptions::set_native_symbols_enabled(const Ref<EditorExportPreset> &p_preset, bool p_enabled) {
	_set(p_preset, "native_symbols", p_enabled);
}

bool HEExportOptions::is_key_valid(const String &p_key) {
	return p_key.length() == HEPackProtection::KEY_SIZE * 2 && p_key.is_valid_hex_number(false);
}

String HEExportOptions::get_key(const Ref<EditorExportPreset> &p_preset) {
	const String from_env = OS::get_singleton()->get_environment(ENV_KEY).strip_edges();
	if (!from_env.is_empty()) {
		return from_env;
	}
	String key = _get(p_preset, "key", String());
	if (key.is_empty()) {
		const Vector<uint8_t> generated = HEPackProtection::generate_key();
		ERR_FAIL_COND_V_MSG(generated.is_empty(), String(), "Can't generate a protection key.");
		key = String::hex_encode_buffer(generated.ptr(), generated.size());
		_set(p_preset, "key", key);
	}
	return key;
}

void HEExportOptions::set_key(const Ref<EditorExportPreset> &p_preset, const String &p_key) {
	_set(p_preset, "key", p_key.strip_edges().to_lower());
}

Vector<uint8_t> HEExportOptions::_get_project_key(const Ref<EditorExportPreset> &p_preset) {
	const String key = get_key(p_preset);
	ERR_FAIL_COND_V_MSG(!is_key_valid(key), Vector<uint8_t>(), "The protection key must have 64 hexadecimal digits.");
	return key.hex_decode();
}

Vector<uint8_t> HEExportOptions::resolve_key(const Ref<EditorExportPreset> &p_preset, bool p_debug) {
	if (!is_protection_enabled(p_preset)) {
		return Vector<uint8_t>();
	}
	const Vector<uint8_t> key = _get_project_key(p_preset);
	if (key.is_empty()) {
		return key;
	}
	if (p_debug) {
		return HEPackProtection::derive_key(key, "he-debug-export");
	}
	return is_library_split(p_preset, p_debug) ? HEPackProtection::derive_key(key, "he-split-executable") : key;
}

Vector<uint8_t> HEExportOptions::get_share(const Ref<EditorExportPreset> &p_preset) {
	const Vector<uint8_t> key = _get_project_key(p_preset);
	return key.is_empty() ? key : HEPackProtection::derive_key(key, "he-split-library");
}

bool HEExportOptions::is_library_split(const Ref<EditorExportPreset> &p_preset, bool p_debug) {
	// Only release exports that leave the code of the scripts out always ship a native library to hold the share.
	return !p_debug && is_protection_enabled(p_preset) && is_only_native_enabled(p_preset);
}

Vector<uint8_t> HEExportOptions::resolve_pack_key(const Ref<EditorExportPreset> &p_preset, bool p_debug) {
	const Vector<uint8_t> master = resolve_key(p_preset, p_debug);
	if (master.is_empty() || !is_library_split(p_preset, p_debug)) {
		return master;
	}
	return HEPackProtection::combine_with_share(master, get_share(p_preset));
}

void HEExportOptions::copy_options(const Ref<EditorExportPreset> &p_from, const Ref<EditorExportPreset> &p_to) {
	Ref<ConfigFile> config;
	config.instantiate();
	if (config->load(_get_config_path()) != OK || !config->has_section(p_from->get_name())) {
		return;
	}
	for (const String &option : config->get_section_keys(p_from->get_name())) {
		_set(p_to, option, config->get_value(p_from->get_name(), option));
	}
}

void HEExportOptions::rename_preset(const String &p_from, const String &p_to) {
	Ref<ConfigFile> config;
	config.instantiate();
	if (p_from == p_to || config->load(_get_config_path()) != OK || !config->has_section(p_from)) {
		return;
	}
	for (const String &option : config->get_section_keys(p_from)) {
		config->set_value(p_to, option, config->get_value(p_from, option));
	}
	config->erase_section(p_from);
	config->save(_get_config_path());
}
