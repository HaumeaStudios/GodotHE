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

#include "core/crypto/crypto_core.h"
#include "core/io/file_access.h"
#include "core/io/file_access_encrypted.h"
#include "core/io/he_crypto.h"
#include "core/io/he_pack_protection.h"
#include "core/os/os.h"
#include "tests/test_utils.h"

#ifdef TOOLS_ENABLED
#include "core/io/file_access_pack.h"
#include "core/io/pck_packer.h"
#include "editor/export/he_export_check.h"
#endif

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

TEST_CASE("[HEPackProtection] The instructions of the processor give the same results") {
	Vector<uint8_t> source;
	source.resize(1 << 20);
	uint32_t value = 1;
	uint8_t *source_ptr = source.ptrw();
	for (int i = 0; i < source.size(); i++) {
		value = value * 1103515245 + 12345;
		source_ptr[i] = value >> 16;
	}
	const uint8_t *key = source.ptr() + 100;
	const uint8_t *iv = source.ptr() + 200;
	const uint64_t sizes[] = { 0, 16, 48, 112, 128, 144, 272, 4096, uint64_t(source.size()) };

	if (HECrypto::has_aes()) {
		for (const uint64_t size : sizes) {
			Vector<uint8_t> expected = source;
			REQUIRE(CryptoCore::decrypt_cfb(source.ptr(), expected.ptrw(), size, key, 32, iv) == OK);
			Vector<uint8_t> result = source;
			HECrypto::decrypt_cfb_aes256(key, iv, result.ptr(), result.ptrw(), size);
			CHECK(result == expected);
		}
	} else {
		MESSAGE("No AES instructions, skipping.");
	}

	if (HECrypto::has_sha256()) {
		LocalVector<uint64_t> lengths;
		for (uint64_t i = 0; i < 200; i++) {
			lengths.push_back(i);
		}
		lengths.push_back(source.size() - 1);
		bool same = true;
		for (const uint64_t length : lengths) {
			uint8_t expected[32];
			REQUIRE(CryptoCore::sha256(source.ptr(), length, expected) == OK);
			for (const uint64_t first : { uint64_t(0), length / 3, length }) {
				uint8_t result[32];
				HECrypto::SHA256 context;
				context.update(source.ptr(), first);
				context.update(source.ptr() + first, length - first);
				context.finish(result);
				same = same && memcmp(result, expected, 32) == 0;
			}
		}
		CHECK(same);
	} else {
		MESSAGE("No SHA-256 instructions, skipping.");
	}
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

#ifdef TOOLS_ENABLED
TEST_CASE("[HEPackProtection] Templates are provisioned without leaving the key or the marker") {
	CHECK_FALSE(HEPackProtection::is_active());
	const Vector<uint8_t> key = make_key(7);
	Vector<uint8_t> image = FileAccess::get_file_as_bytes(OS::get_singleton()->get_executable_path());
	REQUIRE(image.size() > 0);
	CHECK(HEPackProtection::identify_template(image.ptr(), image.size()) == HEPackProtection::TEMPLATE_COMPATIBLE);
	// Universal programs have one for each architecture.
	CHECK(HEPackProtection::provision(image.ptrw(), image.size(), key) >= 1);
	CHECK(HEPackProtection::identify_template(image.ptr(), image.size()) == HEPackProtection::TEMPLATE_NOT_HE);
	// The marker is gone, so there is nothing left to provision.
	CHECK(HEPackProtection::provision(image.ptrw(), image.size(), key) == 0);
	bool key_found = false;
	for (int64_t i = 0; i + key.size() <= image.size() && !key_found; i++) {
		key_found = image[i] == key[0] && memcmp(image.ptr() + i, key.ptr(), key.size()) == 0;
	}
	CHECK_FALSE(key_found);
}

// A pack with one file, like the ones of the exporter.
static void write_pack(const String &p_path, const Vector<uint8_t> &p_key, uint32_t p_file_flags, const String &p_name) {
	const String part = TestUtils::get_temp_path("he_part.bin");
	const Vector<uint8_t> data = { 1, 2, 3, 4, 5 };
	write_sealed(part, p_key, p_name, data);
	const Vector<uint8_t> content = FileAccess::get_file_as_bytes(part);

	Ref<FileAccessEncrypted> directory;
	directory.instantiate();
	directory->set_authenticated("directory");
	REQUIRE(directory->open_and_parse(FileAccess::open(part, FileAccess::WRITE), p_key, FileAccessEncrypted::MODE_WRITE_AES256, false) == OK);
	const CharString name = p_name.utf8();
	directory->store_32(name.length());
	directory->store_buffer((const uint8_t *)name.get_data(), name.length());
	directory->store_64(0);
	directory->store_64(data.size());
	for (int i = 0; i < 16; i++) {
		directory->store_8(0);
	}
	directory->store_32(p_file_flags);
	directory->close();

	Ref<FileAccess> pack = FileAccess::open(p_path, FileAccess::WRITE);
	for (const uint32_t value : { HEPackProtection::get_magic(p_key), uint32_t(PACK_FORMAT_VERSION), 4u, 8u, 0u, uint32_t(PACK_DIR_ENCRYPTED | PACK_REL_FILEBASE | PACK_HE_AUTHENTICATED) }) {
		pack->store_32(value);
	}
	pack->store_64(104);
	pack->store_64(104 + content.size());
	for (int i = 0; i < 16; i++) {
		pack->store_32(0);
	}
	pack->store_buffer(content);
	pack->store_32(1);
	pack->store_buffer(FileAccess::get_file_as_bytes(part));
}

TEST_CASE("[HEPackProtection] The check of the exports finds packs that aren't protected") {
	const String path = TestUtils::get_temp_path("he_check.pck");
	const Vector<uint8_t> key = make_key(3);
	const auto check = [&](const Vector<uint8_t> &p_key) {
		HEExportCheck::Result result;
		HEExportCheck::check_pack(path, p_key, false, result);
		return result;
	};

	write_pack(path, key, PACK_FILE_ENCRYPTED, "main.scn");
	CHECK(check(key).errors.is_empty());
	CHECK(check(key).warnings.is_empty());

	ERR_PRINT_OFF;
	CHECK_FALSE(check(make_key(4)).errors.is_empty());

	Vector<uint8_t> modified = FileAccess::get_file_as_bytes(path);
	modified.write[104 + 60] ^= 1;
	FileAccess::open(path, FileAccess::WRITE)->store_buffer(modified);
	CHECK_FALSE(check(key).errors.is_empty());

	write_pack(path, key, 0, "main.scn");
	CHECK_FALSE(check(key).errors.is_empty());
	write_pack(path, key, PACK_FILE_ENCRYPTED, ".godot/he/export.cfg");
	CHECK(check(key).warnings.size() == 1);

	Ref<PCKPacker> packer;
	packer.instantiate();
	const String plain = TestUtils::get_temp_path("he_plain.txt");
	FileAccess::open(plain, FileAccess::WRITE)->store_string("text");
	REQUIRE(packer->pck_start(path) == OK);
	packer->add_file("text.txt", plain);
	packer->flush();
	CHECK_FALSE(check(key).errors.is_empty());
	ERR_PRINT_ON;
}

TEST_CASE("[HEPackProtection] The check of the exports finds keys and symbols in binaries") {
	const Vector<uint8_t> key = make_key(5);
	const auto check = [&](const Vector<uint8_t> &p_image, bool p_release) {
		HEExportCheck::Result result;
		HEExportCheck::check_binary("game", p_image, key, p_release, result);
		return result;
	};
	Vector<uint8_t> image;
	image.resize_initialized(1024);
	CHECK(check(image, true).errors.is_empty());

	Vector<uint8_t> with_key = image;
	memcpy(with_key.ptrw() + image.size() - key.size(), key.ptr(), key.size());
	CHECK(check(with_key, true).errors.size() == 1);
	Vector<uint8_t> with_text = image;
	const CharString text = String::hex_encode_buffer(key.ptr(), key.size()).ascii();
	memcpy(with_text.ptrw() + 100, text.get_data(), text.length());
	CHECK(check(with_text, true).errors.size() == 1);

	Vector<uint8_t> elf = image;
	memcpy(elf.ptrw(), "\177ELF", 4);
	CHECK(check(elf, true).warnings.is_empty());
	memcpy(elf.ptrw() + 500, ".debug_info", 11);
	CHECK(check(elf, true).warnings.size() == 1);
	CHECK(check(elf, false).warnings.is_empty());

	Vector<uint8_t> pe = image;
	pe.write[0] = 'M';
	pe.write[1] = 'Z';
	pe.write[60] = 128;
	memcpy(pe.ptrw() + 128, "PE\0\0", 4);
	CHECK(check(pe, true).warnings.is_empty());
	pe.write[128 + 16] = 1;
	CHECK(check(pe, true).warnings.size() == 1);
}

TEST_CASE("[HEPackProtection] The pack key can be split between the game and its native library") {
	const Vector<uint8_t> master = make_key(9);
	const Vector<uint8_t> share = make_key(10);
	const Vector<uint8_t> combined = HEPackProtection::combine_with_share(master, share);
	CHECK(combined.size() == HEPackProtection::KEY_SIZE);
	CHECK(combined != master);
	CHECK(combined != share);
	CHECK(HEPackProtection::combine_with_share(master, share) == combined); // Same halves, same key.
	CHECK(HEPackProtection::combine_with_share(make_key(11), share) != combined); // The master is needed.
	CHECK(HEPackProtection::combine_with_share(master, make_key(12)) != combined); // The share is needed.

	uint8_t marker[HEPackProtection::KEY_SIZE];
	HEPackProtection::get_library_share_marker(marker);
	Vector<uint8_t> image;
	for (int i = 0; i < 200; i++) {
		image.push_back(uint8_t(i * 7));
	}
	const int slot_at = image.size();
	for (int i = 0; i < HEPackProtection::KEY_SIZE; i++) {
		image.push_back(marker[i]);
	}
	for (int i = 0; i < 96; i++) {
		image.push_back(0);
	}
	for (int i = 0; i < 200; i++) {
		image.push_back(uint8_t(i * 3));
	}

	const String path = TestUtils::get_temp_path("he_library.bin");
	FileAccess::open(path, FileAccess::WRITE)->store_buffer(image);
	CHECK(HEPackProtection::read_library_share(path).is_empty()); // Not filled yet.

	CHECK(HEPackProtection::provision_library_share(image.ptrw(), image.size(), share) == 1);
	CHECK(memcmp(image.ptr() + slot_at, marker, HEPackProtection::KEY_SIZE) == 0); // The marker stays.
	FileAccess::open(path, FileAccess::WRITE)->store_buffer(image);
	CHECK(HEPackProtection::read_library_share(path) == share);

	Vector<uint8_t> without_slot;
	without_slot.resize_initialized(300);
	CHECK(HEPackProtection::provision_library_share(without_slot.ptrw(), without_slot.size(), share) == 0);
}
#endif // TOOLS_ENABLED

} // namespace TestHEPackProtection
