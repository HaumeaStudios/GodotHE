/**************************************************************************/
/*  he_export_options.h                                                   */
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

#include "core/io/config_file.h"
#include "editor/export/editor_export_preset.h"

// Godot HE export settings of a preset. They live in `.godot/he/export.cfg`, never in
// `export_presets.cfg`, so official Godot sees the same presets as always.
class HEExportOptions {
	static String _get_config_path();
	static Variant _get(const Ref<EditorExportPreset> &p_preset, const String &p_option, const Variant &p_default);
	static void _set(const Ref<EditorExportPreset> &p_preset, const String &p_option, const Variant &p_value);
	static Vector<uint8_t> _get_project_key(const Ref<EditorExportPreset> &p_preset);

public:
	static constexpr const char *ENV_PROTECT = "GODOT_HE_PROTECT";
	static constexpr const char *ENV_NATIVE = "GODOT_HE_NATIVE";
	static constexpr const char *ENV_ONLY_NATIVE = "GODOT_HE_ONLY_NATIVE";
	static constexpr const char *ENV_NATIVE_LINES = "GODOT_HE_NATIVE_LINES";
	static constexpr const char *ENV_NATIVE_SYMBOLS = "GODOT_HE_NATIVE_SYMBOLS";
	static constexpr const char *ENV_KEY = "GODOT_HE_PROTECTION_KEY";

	static bool is_protection_supported(const Ref<EditorExportPreset> &p_preset);
	static bool is_protection_enabled(const Ref<EditorExportPreset> &p_preset);
	static void set_protection_enabled(const Ref<EditorExportPreset> &p_preset, bool p_enabled);

	static bool is_native_supported(const Ref<EditorExportPreset> &p_preset);
	static bool is_native_enabled(const Ref<EditorExportPreset> &p_preset);
	static void set_native_enabled(const Ref<EditorExportPreset> &p_preset, bool p_enabled);

	// Release exports without the byte-code of the scripts.
	static bool is_only_native_enabled(const Ref<EditorExportPreset> &p_preset);
	// It is the default of protected exports, but the user can ask for it too.
	static bool is_only_native_chosen(const Ref<EditorExportPreset> &p_preset);
	static void set_only_native_enabled(const Ref<EditorExportPreset> &p_preset, bool p_enabled);

	// Keeps track of the lines of the scripts in release exports, so crash reports have them.
	static bool is_native_lines_enabled(const Ref<EditorExportPreset> &p_preset);
	static void set_native_lines_enabled(const Ref<EditorExportPreset> &p_preset, bool p_enabled);

	// Writes the files that native debuggers and profilers need, outside of the export.
	static bool is_native_symbols_enabled(const Ref<EditorExportPreset> &p_preset);
	static void set_native_symbols_enabled(const Ref<EditorExportPreset> &p_preset, bool p_enabled);

	// Hexadecimal. Created the first time it is needed.
	static String get_key(const Ref<EditorExportPreset> &p_preset);
	static void set_key(const Ref<EditorExportPreset> &p_preset, const String &p_key);
	static bool is_key_valid(const String &p_key);

	// The key of the executable, empty unless the preset is protected.
	// Debug exports run under debuggers, so they get a key that says nothing about the one of release exports.
	static Vector<uint8_t> resolve_key(const Ref<EditorExportPreset> &p_preset, bool p_debug);
	// The half of a split key that goes in the native library. Both halves are derived from the key of the preset,
	// so a copy of it is enough for patches, and neither half says anything about the other.
	static Vector<uint8_t> get_share(const Ref<EditorExportPreset> &p_preset);
	// True when the pack key is split between the executable and the native library.
	static bool is_library_split(const Ref<EditorExportPreset> &p_preset, bool p_debug);
	// The key the pack is encrypted with: the master key, combined with the library share when the key is split.
	static Vector<uint8_t> resolve_pack_key(const Ref<EditorExportPreset> &p_preset, bool p_debug);

	static void copy_options(const Ref<EditorExportPreset> &p_from, const Ref<EditorExportPreset> &p_to);
	static void rename_preset(const String &p_from, const String &p_to);
};
