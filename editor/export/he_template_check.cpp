/**************************************************************************/
/*  he_template_check.cpp                                                 */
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

#include "he_template_check.h"

#include "core/io/file_access.h"
#include "core/io/zip_io.h"
#include "core/string/translation_server.h"
#include "core/version.h"
#include "editor/export/editor_export_platform_pc.h"
#include "editor/export/he_export_options.h"

using TemplateKind = HEPackProtection::TemplateKind;

static TemplateKind _identify_zip(const String &p_path) {
	Ref<FileAccess> io_file;
	zlib_filefunc_def io = zipio_create_io(&io_file);
	unzFile zip = unzOpen2(p_path.utf8().get_data(), &io);
	if (!zip) {
		return HEPackProtection::TEMPLATE_UNKNOWN;
	}
	TemplateKind kind = HEPackProtection::TEMPLATE_UNKNOWN;
	for (int result = unzGoToFirstFile(zip); result == UNZ_OK; result = unzGoToNextFile(zip)) {
		unz_file_info info;
		if (unzGetCurrentFileInfo(zip, &info, nullptr, 0, nullptr, 0, nullptr, 0) != UNZ_OK) {
			break;
		}
		// The engine is never small.
		if (info.uncompressed_size < 1024 * 1024 || info.uncompressed_size > INT32_MAX || unzOpenCurrentFile(zip) != UNZ_OK) {
			continue;
		}
		Vector<uint8_t> data;
		data.resize(info.uncompressed_size);
		if (unzReadCurrentFile(zip, data.ptrw(), data.size()) == data.size()) {
			kind = HEPackProtection::identify_template(data.ptr(), data.size());
		}
		unzCloseCurrentFile(zip);
		if (kind == HEPackProtection::TEMPLATE_COMPATIBLE || kind == HEPackProtection::TEMPLATE_OTHER_VERSION) {
			break;
		}
	}
	unzClose(zip);
	return kind;
}

TemplateKind HETemplateCheck::identify(const String &p_path) {
	struct Known {
		uint64_t modified = 0;
		int64_t size = 0;
		TemplateKind kind = HEPackProtection::TEMPLATE_UNKNOWN;
	};
	static HashMap<String, Known> cache;

	const uint64_t modified = FileAccess::get_modified_time(p_path);
	const int64_t size = FileAccess::get_size(p_path);
	const Known *known = cache.getptr(p_path);
	if (known && known->modified == modified && known->size == size) {
		return known->kind;
	}

	Known result;
	result.modified = modified;
	result.size = size;
	const String extension = p_path.get_extension().to_lower();
	if (extension == "zip" || extension == "apk") {
		result.kind = _identify_zip(p_path);
	} else {
		const Vector<uint8_t> data = FileAccess::get_file_as_bytes(p_path);
		if (!data.is_empty()) {
			result.kind = HEPackProtection::identify_template(data.ptr(), data.size());
		}
	}
	cache[p_path] = result;
	return result.kind;
}

String HETemplateCheck::get_message(const String &p_path, TemplateKind p_kind) {
	switch (p_kind) {
		case HEPackProtection::TEMPLATE_NOT_HE:
			return vformat(TTR("\"%s\" is not compatible with Godot HE: it is from the original Godot or another engine."), p_path.get_file());
		case HEPackProtection::TEMPLATE_OTHER_VERSION:
			return vformat(TTR("The export template \"%s\" is from another version of Godot HE. Use the ones of %s."), p_path.get_file(), GODOT_VERSION_FULL_CONFIG);
		default:
			return String();
	}
}

static String _get_template_name(const EditorExportPlatform *p_platform, const Ref<EditorExportPreset> &p_preset, const String &p_target) {
	const EditorExportPlatformPC *pc = Object::cast_to<EditorExportPlatformPC>(p_platform);
	if (pc) {
		return pc->get_template_file_name(p_target, p_preset->get("binary_format/architecture"));
	}
	const String os_name = p_platform->get_os_name();
	if (os_name == "macOS" || os_name == "iOS" || os_name == "visionOS") {
		return os_name.to_lower() + ".zip";
	}
	if (os_name == "Android") {
		return "android_" + p_target + ".apk";
	}
	if (os_name == "Web") {
		return String("web") + (p_preset->get("variant/extensions_support") ? "_dlink" : "") + (p_preset->get("variant/thread_support") ? "" : "_nothreads") + "_" + p_target + ".zip";
	}
	return String();
}

bool HETemplateCheck::check_preset(const EditorExportPlatform *p_platform, const Ref<EditorExportPreset> &p_preset, String &r_error) {
	Vector<String> messages;
	bool usable = false;
	for (const String target : { "debug", "release" }) {
		const String option = "custom_template/" + target;
		String path = p_preset->has(option) ? String(p_preset->get(option)).strip_edges() : String();
		if (path.is_empty()) {
			const String name = _get_template_name(p_platform, p_preset, target);
			path = name.is_empty() ? String() : p_platform->find_export_template(name);
		}
		if (path.is_empty() || !FileAccess::exists(path)) {
			continue;
		}
		const String message = get_message(path, identify(path));
		if (message.is_empty()) {
			usable = true;
		} else if (!messages.has(message)) {
			messages.push_back(message);
		}
	}
	if (messages.is_empty()) {
		return true;
	}

	const bool is_protected = HEExportOptions::is_protection_enabled(p_preset);
	messages.push_back(is_protected ? TTR("Use the export templates of Godot HE, or turn off \"Protect Exported Game\" in the Godot HE tab to export without protection.") : TTR("The game will be exported without protection, and its scripts will run in the virtual machine."));
	for (const String &message : messages) {
		r_error += message + "\n";
	}
	return usable || !is_protected;
}
