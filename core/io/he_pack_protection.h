/**************************************************************************/
/*  he_pack_protection.h                                                  */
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

#include "core/string/ustring.h"
#include "core/templates/vector.h"

// Key slot of the Godot HE export templates. The exporter fills it, so projects get their own key
// without compiling a template. While it is empty the template behaves like the official one.
class HEPackProtection {
	static bool _read_key(uint8_t *r_key);

public:
	static constexpr int KEY_SIZE = 32;
	static constexpr int TAG_SIZE = 32;

	// True in a protected game: only authenticated packs load and settings can't be overridden.
	static bool is_active();
	static bool is_debugger_attached();
	// The pack key: the master key of the slot, combined with the share of the native library if the slot says
	// that it is split, so the executable alone can't open the pack.
	static Vector<uint8_t> get_key();

	// The pack key of a master key and a library share. The share, when present, is in the native scripts library,
	// which is a separate file: an attacker then needs the executable and the library, not just one of them.
	static Vector<uint8_t> combine_with_share(const Vector<uint8_t> &p_master, const Vector<uint8_t> &p_share);
	// The share stored in a native scripts library, or empty if it has none. Reads the file, never runs it.
	static Vector<uint8_t> read_library_share(const String &p_path);
	// Where the native scripts library of a game should be, next to its executable, or empty if there is none.
	static String guess_library_path();

	// Separate keys for encryption and authentication, derived from the project key.
	static Vector<uint8_t> derive_key(const Vector<uint8_t> &p_key, const char *p_purpose, const CharString &p_context = CharString());
	// Replaces "GDPC" in protected packs, so tools can't even locate them.
	static uint32_t get_magic(const Vector<uint8_t> &p_key);
	static void wipe(Vector<uint8_t> &r_data);
	static void hmac_sha256(const Vector<uint8_t> &p_key, const Vector<const uint8_t *> &p_parts, const Vector<uint64_t> &p_sizes, uint8_t r_tag[TAG_SIZE]);

#ifdef TOOLS_ENABLED
	enum TemplateKind {
		TEMPLATE_UNKNOWN, // It couldn't be read.
		TEMPLATE_NOT_HE,
		TEMPLATE_OTHER_VERSION, // It has a slot, but reads the key in another way.
		TEMPLATE_COMPATIBLE,
	};
	static TemplateKind identify_template(const uint8_t *p_image, uint64_t p_size);

	static Vector<uint8_t> generate_key();
	// Fills every slot found in a template (universal binaries have one per architecture) and returns how many there were.
	static int provision(uint8_t *p_image, uint64_t p_size, const Vector<uint8_t> &p_key, bool p_split = false);
	static Error provision_file(const String &p_path, const Vector<uint8_t> &p_key, bool p_split = false);

	// The bytes the generated native library carries, so the exporter can find the empty share slot to fill.
	static void get_library_share_marker(uint8_t r_marker[KEY_SIZE]);
	// Fills the share slots of a native scripts library file. Returns how many there were.
	static int provision_library_share(uint8_t *p_image, uint64_t p_size, const Vector<uint8_t> &p_share);
	static Error provision_library_share_file(const String &p_path, const Vector<uint8_t> &p_share);
#endif
};
