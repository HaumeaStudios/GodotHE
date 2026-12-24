/**************************************************************************/
/*  he_export_panel.cpp                                                   */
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

#include "he_export_panel.h"

#include "core/io/he_pack_protection.h"
#include "core/object/callable_mp.h"
#include "editor/editor_string_names.h"
#include "editor/export/he_export_options.h"
#include "scene/gui/button.h"
#include "scene/gui/check_button.h"
#include "scene/gui/dialogs.h"
#include "scene/gui/label.h"
#include "scene/gui/line_edit.h"

void HEExportPanel::_update() {
	if (preset.is_null()) {
		return;
	}
	updating = true;
	const bool supported = HEExportOptions::is_protection_supported(preset);
	const bool enabled = HEExportOptions::is_protection_enabled(preset);
	unsupported->set_visible(!supported);
	native->set_disabled(!HEExportOptions::is_native_supported(preset));
	native->set_pressed_no_signal(HEExportOptions::is_native_enabled(preset));
	only_native->set_disabled(!HEExportOptions::is_native_enabled(preset));
	only_native->set_pressed_no_signal(HEExportOptions::is_only_native_enabled(preset));
	native_lines->set_disabled(!HEExportOptions::is_native_enabled(preset));
	native_lines->set_pressed_no_signal(HEExportOptions::is_native_lines_enabled(preset));
	native_symbols->set_disabled(!HEExportOptions::is_native_enabled(preset));
	native_symbols->set_pressed_no_signal(HEExportOptions::is_native_symbols_enabled(preset));
	protect->set_disabled(!supported);
	protect->set_pressed_no_signal(enabled);
	const String current = enabled ? HEExportOptions::get_key(preset) : String();
	if (key->get_text() != current) {
		key->set_text(current);
	}
	key_options->set_visible(enabled);
	if (standard_encryption) {
		standard_encryption->set_visible(!enabled);
	}
	key_error->set_visible(enabled && !HEExportOptions::is_key_valid(current));
	updating = false;
}

void HEExportPanel::_native_toggled(bool p_pressed) {
	HEExportOptions::set_native_enabled(preset, p_pressed);
	_update();
}

void HEExportPanel::_only_native_toggled(bool p_pressed) {
	HEExportOptions::set_only_native_enabled(preset, p_pressed);
	_update();
}

void HEExportPanel::_native_symbols_toggled(bool p_pressed) {
	HEExportOptions::set_native_symbols_enabled(preset, p_pressed);
}

void HEExportPanel::_native_lines_toggled(bool p_pressed) {
	HEExportOptions::set_native_lines_enabled(preset, p_pressed);
	_update();
}

void HEExportPanel::_protect_toggled(bool p_pressed) {
	HEExportOptions::set_protection_enabled(preset, p_pressed);
	_update();
}

void HEExportPanel::_key_changed(const String &p_key) {
	if (updating) {
		return;
	}
	const bool valid = HEExportOptions::is_key_valid(p_key.strip_edges());
	key_error->set_visible(!valid);
	if (valid) {
		HEExportOptions::set_key(preset, p_key);
	}
}

void HEExportPanel::_show_key_toggled(bool p_pressed) {
	key->set_secret(!p_pressed);
}

void HEExportPanel::_generate_key() {
	const Vector<uint8_t> generated = HEPackProtection::generate_key();
	ERR_FAIL_COND(generated.is_empty());
	HEExportOptions::set_key(preset, String::hex_encode_buffer(generated.ptr(), generated.size()));
	_update();
}

void HEExportPanel::edit(const Ref<EditorExportPreset> &p_preset) {
	preset = p_preset;
	_update();
}

void HEExportPanel::set_standard_encryption(Control *p_options) {
	standard_encryption = p_options;
	add_child(standard_encryption);
}

void HEExportPanel::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_THEME_CHANGED: {
			show_key->set_button_icon(get_theme_icon(SNAME("GuiVisibilityVisible"), EditorStringName(EditorIcons)));
			new_key->set_button_icon(get_theme_icon(SNAME("Reload"), EditorStringName(EditorIcons)));
			key_error->add_theme_color_override(SceneStringName(font_color), get_theme_color(SNAME("error_color"), EditorStringName(Editor)));
		} break;
	}
}

HEExportPanel::HEExportPanel() {
	Label *native_title = memnew(Label(TTRC("Native Code")));
	native_title->set_theme_type_variation("HeaderSmall");
	add_child(native_title);

	native = memnew(CheckButton);
	native->set_text(TTRC("Compile Scripts to Native Code"));
	native->connect(SceneStringName(toggled), callable_mp(this, &HEExportPanel::_native_toggled));
	add_child(native);

	Label *native_info = memnew(Label);
	native_info->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	native_info->set_custom_minimum_size(Size2(200, 0));
	native_info->set_text(TTRC("Makes the scripts faster, typed code the most. Debugging and hot reload work as usual. Uses the Zig compiler, and asks before downloading it the first time (about 100 MB). Another one can be chosen in the editor settings, in Export > HE Native."));
	add_child(native_info);

	only_native = memnew(CheckButton);
	only_native->set_text(TTRC("Leave the Code of the Scripts Out of Release Exports"));
	only_native->connect(SceneStringName(toggled), callable_mp(this, &HEExportPanel::_only_native_toggled));
	add_child(only_native);

	Label *only_native_info = memnew(Label);
	only_native_info->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	only_native_info->set_custom_minimum_size(Size2(200, 0));
	only_native_info->set_text(TTRC("The game only has the declarations of its scripts, and their code is in the native library. The export fails if a script can't be compiled. It is the default of protected exports. Needs the export templates of Godot HE."));
	add_child(only_native_info);

	native_lines = memnew(CheckButton);
	native_lines->set_text(TTRC("Lines of the Scripts in Crash Reports"));
	native_lines->set_tooltip_text(TTRC("Release exports print which functions and lines of the scripts were running when the game crashes. Every call and line is a bit slower."));
	native_lines->connect(SceneStringName(toggled), callable_mp(this, &HEExportPanel::_native_lines_toggled));
	add_child(native_lines);

	native_symbols = memnew(CheckButton);
	native_symbols->set_text(TTRC("Symbols for Native Debuggers and Profilers"));
	native_symbols->set_tooltip_text(TTRC("Writes the names of the functions of the scripts in a file apart, in the \".godot/he/native/symbols\" folder. It is never exported. Only for Windows, Linux and Android, and for Apple systems when exporting from macOS."));
	native_symbols->connect(SceneStringName(toggled), callable_mp(this, &HEExportPanel::_native_symbols_toggled));
	add_child(native_symbols);

	Label *protection_title = memnew(Label(TTRC("Protection")));
	protection_title->set_theme_type_variation("HeaderSmall");
	add_child(protection_title);

	protect = memnew(CheckButton);
	protect->set_text(TTRC("Protect Exported Game"));
	protect->connect(SceneStringName(toggled), callable_mp(this, &HEExportPanel::_protect_toggled));
	add_child(protect);

	Label *info = memnew(Label);
	info->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	info->set_custom_minimum_size(Size2(200, 0));
	info->set_text(TTRC("Encrypts and authenticates every file with a key of this project, written in the exported executable. The game only loads its own packs, ignores settings overrides and does not run under a debugger. It makes extraction harder, but it can't make it impossible."));
	add_child(info);

	unsupported = memnew(Label);
	unsupported->set_text(TTRC("The protection is only available for Windows, Linux and macOS."));
	add_child(unsupported);

	key_options = memnew(VBoxContainer);
	add_child(key_options);

	HBoxContainer *key_row = memnew(HBoxContainer);
	key = memnew(LineEdit);
	key->set_secret(true);
	key->set_h_size_flags(SIZE_EXPAND_FILL);
	key->set_accessibility_name(TTRC("Protection Key"));
	key->connect(SceneStringName(text_changed), callable_mp(this, &HEExportPanel::_key_changed));
	key_row->add_child(key);
	show_key = memnew(Button);
	show_key->set_toggle_mode(true);
	show_key->set_tooltip_text(TTRC("Show the key"));
	show_key->connect(SceneStringName(toggled), callable_mp(this, &HEExportPanel::_show_key_toggled));
	key_row->add_child(show_key);
	new_key = memnew(Button);
	new_key->set_tooltip_text(TTRC("Generate a new key"));
	key_row->add_child(new_key);
	key_options->add_margin_child(TTRC("Protection Key"), key_row);

	key_error = memnew(Label);
	key_error->set_text(TTRC("The key must have 64 hexadecimal digits."));
	key_options->add_child(key_error);

	Label *backup = memnew(Label);
	backup->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	backup->set_custom_minimum_size(Size2(200, 0));
	backup->set_text(TTRC("Keep a copy of the key outside the project if you plan to publish patches or DLC packs: it is stored in the \".godot\" folder, and packs exported with another key won't load."));
	key_options->add_child(backup);

	new_key_dialog = memnew(ConfirmationDialog);
	new_key_dialog->set_text(TTRC("Packs exported with the current key won't work with games exported after this change. Generate a new key?"));
	new_key_dialog->connect(SceneStringName(confirmed), callable_mp(this, &HEExportPanel::_generate_key));
	add_child(new_key_dialog);
	new_key->connect(SceneStringName(pressed), callable_mp((Window *)new_key_dialog, &Window::popup_centered).bind(Size2i()));
}
