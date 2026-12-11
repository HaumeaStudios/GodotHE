/**************************************************************************/
/*  test_he_pack_protection.cpp                                           */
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

#include "tests/test_macros.h"

TEST_FORCE_LINK(test_he_pack_protection)

#include "core/io/file_access.h"
#include "core/io/file_access_encrypted.h"
#include "core/io/he_pack_protection.h"
#include "core/os/os.h"
#include "tests/test_utils.h"

namespace TestHEPackProtection {

static Vector<uint8_t> make_key(uint8_t p_first) {
	Vector<uint8_t> key;
	for (int i = 0; i < HEPackProtection::KEY_SIZE; i++) {
		key.push_back(uint8_t(p_first + i * 91) ^ 0xa7);
	}
	return key;
}

static void write_sealed(const String &p_path, const Vector<uint8_t> &p_key, const String &p_context, const Vector<uint8_t> &p_data) {
	Ref<FileAccessEncrypted> sealed;
	sealed.instantiate();
	sealed->set_authenticated(p_context);
	REQUIRE(sealed->open_and_parse(FileAccess::open(p_path, FileAccess::WRITE), p_key, FileAccessEncrypted::MODE_WRITE_AES256, false) == OK);
	sealed->store_buffer(p_data.ptr(), p_data.size());
	sealed->close();
}

static Error read_sealed(const String &p_path, const Vector<uint8_t> &p_key, const String &p_context, Vector<uint8_t> *r_data = nullptr) {
	Ref<FileAccessEncrypted> sealed;
	sealed.instantiate();
	sealed->set_authenticated(p_context);
	const Error err = sealed->open_and_parse(FileAccess::open(p_path, FileAccess::READ), p_key, FileAccessEncrypted::MODE_READ, false);
	if (err == OK && r_data) {
		r_data->resize(sealed->get_length());
		sealed->get_buffer(r_data->ptrw(), r_data->size());
	}
	return err;
}

TEST_CASE("[HEPackProtection] HMAC-SHA256 matches RFC 4231") {
	// Test case 1, its 20 byte key is padded with zeros as HMAC does.
	Vector<uint8_t> key;
	key.resize_initialized(HEPackProtection::KEY_SIZE);
	for (int i = 0; i < 20; i++) {
		key.write[i] = 0x0b;
	}
	uint8_t tag[HEPackProtection::TAG_SIZE];
	HEPackProtection::hmac_sha256(key, { (const uint8_t *)"Hi ", (const uint8_t *)"There" }, { 3, 5 }, tag);
	CHECK(String::hex_encode_buffer(tag, sizeof(tag)) == "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
}

TEST_CASE("[HEPackProtection] Authenticated files round trip") {
	const String path = TestUtils::get_temp_path("he_sealed.bin");
	const Vector<uint8_t> key = make_key(1);
	for (int size : { 0, 1, 15, 16, 17, 4096, 100003 }) {
		Vector<uint8_t> data;
		data.resize(size);
		for (int i = 0; i < size; i++) {
			data.write[i] = (i * 31) & 0xff;
		}
		write_sealed(path, key, "scenes/main.scn", data);
		Vector<uint8_t> result;
		CHECK(read_sealed(path, key, "scenes/main.scn", &result) == OK);
		CHECK(result == data);
	}
}

TEST_CASE("[HEPackProtection] Tampering, wrong keys and swapped files are rejected") {
	const String path = TestUtils::get_temp_path("he_sealed.bin");
	const Vector<uint8_t> key = make_key(1);
	Vector<uint8_t> data;
	data.resize_initialized(64);
	write_sealed(path, key, "a.res", data);

	ERR_PRINT_OFF;
	CHECK(read_sealed(path, make_key(2), "a.res") != OK);
	CHECK(read_sealed(path, key, "b.res") != OK);

	const Vector<uint8_t> original = FileAccess::get_file_as_bytes(path);
	bool all_rejected = true;
	for (int i = 0; i < original.size(); i++) {
		Vector<uint8_t> modified = original;
		modified.write[i] ^= 1;
		FileAccess::open(path, FileAccess::WRITE)->store_buffer(modified);
		all_rejected = all_rejected && read_sealed(path, key, "a.res") != OK;
	}
	CHECK(all_rejected);

	FileAccess::open(path, FileAccess::WRITE)->store_buffer(original.slice(0, original.size() - 1));
	CHECK(read_sealed(path, key, "a.res") != OK);
	ERR_PRINT_ON;
}

TEST_CASE("[HEPackProtection] Templates are provisioned without leaving the key or the marker") {
	CHECK_FALSE(HEPackProtection::is_active());
	const Vector<uint8_t> key = make_key(7);
	Vector<uint8_t> image = FileAccess::get_file_as_bytes(OS::get_singleton()->get_executable_path());
	REQUIRE(image.size() > 0);
	CHECK(HEPackProtection::provision(image.ptrw(), image.size(), key) == 1);
	// The marker is gone, so there is nothing left to provision.
	CHECK(HEPackProtection::provision(image.ptrw(), image.size(), key) == 0);
	bool key_found = false;
	for (int64_t i = 0; i + key.size() <= image.size() && !key_found; i++) {
		key_found = image[i] == key[0] && memcmp(image.ptr() + i, key.ptr(), key.size()) == 0;
	}
	CHECK_FALSE(key_found);
}

} // namespace TestHEPackProtection
