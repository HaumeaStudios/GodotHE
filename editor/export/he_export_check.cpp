/**************************************************************************/
/*  he_export_check.cpp                                                   */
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

#include "he_export_check.h"

#include "core/io/file_access.h"
#include "core/io/file_access_encrypted.h"
#include "core/io/file_access_pack.h"
#include "core/io/he_pack_protection.h"
#include "core/io/marshalls.h"
#include "core/string/translation_server.h"

static bool _contains(const Vector<uint8_t> &p_image, const uint8_t *p_data, int64_t p_size) {
	const uint8_t *at = p_image.ptr();
	const uint8_t *end = at + p_image.size();
	while (at && end - at >= p_size) {
		at = (const uint8_t *)memchr(at, p_data[0], end - at - p_size + 1);
		if (!at) {
			return false;
		}
		if (memcmp(at, p_data, p_size) == 0) {
			return true;
		}
		at++;
	}
	return false;
}

// COFF symbols, or the record with the path of a PDB file.
static bool _has_pe_symbols(const Vector<uint8_t> &p_image) {
	const uint8_t *data = p_image.ptr();
	const uint64_t size = p_image.size();
	if (size < 64 || data[0] != 'M' || data[1] != 'Z') {
		return false;
	}
	const uint64_t pe = decode_uint32(data + 60);
	if (pe + 24 + 176 > size || memcmp(data + pe, "PE\0\0", 4) != 0) {
		return false;
	}
	if (decode_uint32(data + pe + 12) != 0 || decode_uint32(data + pe + 16) != 0) {
		return true;
	}
	const uint64_t optional = pe + 24;
	const uint64_t directories = optional + (decode_uint16(data + optional) == 0x20b ? 112 : 96);
	const uint64_t debug_address = decode_uint32(data + directories + 48);
	const uint64_t debug_size = decode_uint32(data + directories + 52);
	const uint64_t sections = optional + decode_uint16(data + pe + 20);
	for (int i = 0; i < decode_uint16(data + pe + 6) && debug_size > 0; i++) {
		const uint64_t section = sections + i * 40;
		if (section + 40 > size) {
			break;
		}
		const uint64_t address = decode_uint32(data + section + 12);
		const uint64_t raw_size = decode_uint32(data + section + 16);
		if (debug_address < address || debug_address >= address + raw_size) {
			continue;
		}
		const uint64_t debug = decode_uint32(data + section + 20) + debug_address - address;
		for (uint64_t at = debug; at + 28 <= debug + debug_size && at + 28 <= size; at += 28) {
			if (decode_uint32(data + at + 12) == 2) { // IMAGE_DEBUG_TYPE_CODEVIEW
				return true;
			}
		}
	}
	return false;
}

void HEExportCheck::check_binary(const String &p_name, const Vector<uint8_t> &p_image, const Vector<uint8_t> &p_key, bool p_release, Result &r_result) {
	ERR_FAIL_COND(p_key.size() != HEPackProtection::KEY_SIZE);
	const String hex = String::hex_encode_buffer(p_key.ptr(), p_key.size());
	const CharString lower = hex.ascii();
	const CharString upper = hex.to_upper().ascii();
	if (_contains(p_image, p_key.ptr(), p_key.size()) || _contains(p_image, (const uint8_t *)lower.get_data(), lower.length()) || _contains(p_image, (const uint8_t *)upper.get_data(), upper.length())) {
		r_result.errors.push_back(vformat(TTR("\"%s\" has the protection key in clear."), p_name));
	}
	static const char debug_section[] = ".debug_info";
	const bool elf = p_image.size() > 4 && memcmp(p_image.ptr(), "\177ELF", 4) == 0;
	if (p_release && (_has_pe_symbols(p_image) || (elf && _contains(p_image, (const uint8_t *)debug_section, sizeof(debug_section))))) {
		r_result.warnings.push_back(vformat(TTR("\"%s\" has debug symbols, which make it easier to analyze."), p_name));
	}
}

int64_t HEExportCheck::check_pack(const String &p_path, const Vector<uint8_t> &p_key, bool p_embedded, Result &r_result) {
	// Enough to notice a broken export, without reading again all the data of big games.
	static constexpr uint64_t MAX_CONTENT = 128 * 1024 * 1024;

	const String name = p_path.get_file();
	const auto fail = [&](const String &p_message) {
		r_result.errors.push_back(vformat(p_message, name));
		return int64_t(-1);
	};
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::READ);
	if (file.is_null() || file->get_length() < 112) {
		return fail(TTR("Can't read \"%s\"."));
	}
	const uint64_t length = file->get_length();
	const uint32_t magic = HEPackProtection::get_magic(p_key);
	uint64_t start = 0;
	if (p_embedded) {
		file->seek(length - 12);
		const uint64_t size = file->get_64();
		if (file->get_32() != magic || size > length - 12) {
			return fail(TTR("The pack of \"%s\" is not protected."));
		}
		start = length - 12 - size;
	}
	file->seek(start);
	if (file->get_32() != magic) {
		return fail(TTR("The pack of \"%s\" is not protected."));
	}
	file->seek(start + 20); // After the versions.
	const uint32_t flags = file->get_32();
	if (!(flags & PACK_DIR_ENCRYPTED) || !(flags & PACK_HE_AUTHENTICATED)) {
		return fail(TTR("The pack of \"%s\" is not protected."));
	}
	const uint64_t files_start = start + file->get_64();
	const uint64_t directory_start = start + file->get_64();
	if (directory_start + 4 > length) {
		return fail(TTR("The pack of \"%s\" is damaged."));
	}
	file->seek(directory_start);
	const uint32_t count = file->get_32();
	Ref<FileAccessEncrypted> directory;
	directory.instantiate();
	directory->set_authenticated("directory");
	if (directory->open_and_parse(file, p_key, FileAccessEncrypted::MODE_READ, false) != OK) {
		return fail(TTR("The key of the project doesn't open the pack of \"%s\"."));
	}

	uint64_t content = 0;
	for (uint32_t i = 0; i < count; i++) {
		const uint32_t path_size = directory->get_32();
		if (path_size > directory->get_length()) {
			return fail(TTR("The pack of \"%s\" is damaged."));
		}
		Vector<uint8_t> path_data;
		path_data.resize(path_size);
		directory->get_buffer(path_data.ptrw(), path_size);
		const String path = String::utf8((const char *)path_data.ptr(), path_size).trim_prefix("res://");
		const uint64_t offset = directory->get_64();
		const uint64_t size = directory->get_64();
		uint8_t md5[16];
		directory->get_buffer(md5, sizeof(md5));
		const uint32_t file_flags = directory->get_32();
		if (directory->eof_reached()) {
			return fail(TTR("The pack of \"%s\" is damaged."));
		}
		if (file_flags & PACK_FILE_REMOVAL) {
			continue;
		}
		if (!(file_flags & PACK_FILE_ENCRYPTED)) {
			r_result.errors.push_back(vformat(TTR("\"%s\" is not encrypted."), path));
			continue;
		}
		const String file_name = path.get_file();
		if (path.begins_with(".godot/he/") || path.has_extension("pdb") || file_name == "export_presets.cfg" || file_name == "export_credentials.cfg") {
			r_result.warnings.push_back(vformat(TTR("\"%s\" is a development file, but the game includes it."), path));
		}
		if (content + size > MAX_CONTENT) {
			continue;
		}
		content += size;
		file->seek(files_start + offset);
		Ref<FileAccessEncrypted> packed;
		packed.instantiate();
		packed->set_authenticated(path);
		if (packed->open_and_parse(file, p_key, FileAccessEncrypted::MODE_READ, false) != OK || packed->get_length() != size) {
			r_result.errors.push_back(vformat(TTR("\"%s\" can't be read from the pack."), path));
		}
	}
	return start;
}

HEExportCheck::Result HEExportCheck::check_export(const String &p_executable, const String &p_pack, const Vector<uint8_t> &p_key, bool p_release) {
	Result result;
	const bool embedded = p_executable == p_pack;
	const int64_t pack_start = check_pack(p_pack, p_key, embedded, result);

	Ref<FileAccess> file = FileAccess::open(p_executable, FileAccess::READ);
	if (file.is_null()) {
		result.errors.push_back(vformat(TTR("Can't read \"%s\"."), p_executable.get_file()));
		return result;
	}
	Vector<uint8_t> image = file->get_buffer(embedded && pack_start > 0 ? pack_start : file->get_length());
	check_binary(p_executable.get_file(), image, p_key, p_release, result);
	// It only finds the slot of templates without a key.
	if (HEPackProtection::provision(image.ptrw(), image.size(), p_key) != 0) {
		result.errors.push_back(vformat(TTR("\"%s\" doesn't have the key of the project."), p_executable.get_file()));
	}

	for (const char *extension : { ".scripts.dll", ".scripts.so" }) {
		const String library = p_executable.get_basename() + extension;
		if (FileAccess::exists(library)) {
			check_binary(library.get_file(), FileAccess::get_file_as_bytes(library), p_key, p_release, result);
		}
	}
	return result;
}
