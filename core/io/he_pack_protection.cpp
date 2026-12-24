/**************************************************************************/
/*  he_pack_protection.cpp                                                */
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

#include "he_pack_protection.h"

#include "core/crypto/crypto_core.h"
#include "core/error/error_macros.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/he_crypto.h"
#include "core/io/marshalls.h"
#include "core/os/os.h"

#ifdef WINDOWS_ENABLED
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#if defined(MACOS_ENABLED) || defined(APPLE_EMBEDDED_ENABLED)
#include <sys/sysctl.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace {

constexpr int MARKER_SIZE = 32;
constexpr int MARKER_VERSION_AT = 14;
constexpr uint8_t SLOT_SPLIT = 1; // In the first byte of a filled slot, the rest of its marker is random.

struct KeySlot {
	uint8_t marker[MARKER_SIZE];
	uint8_t mask_a[32];
	uint8_t mask_b[32];
	uint8_t wrapped[32];
};

// Volatile, so the empty slot is never folded into the code that reads it.
// The exporter replaces the marker too: a protected game does not contain it.
// Its first bytes are a text that ends in a version. Change the version (byte 14) when protected games
// made by the editor can't be opened by the templates built before.
volatile KeySlot key_slot = {
	{ 0x9d, 0x48, 0x45, 0x2d, 0x4b, 0x45, 0x59, 0x2d, 0x53, 0x4c, 0x4f, 0x54, 0x2d, 0x76, 0x32, 0xe3,
			0x51, 0xc7, 0x0e, 0xa2, 0x7f, 0x16, 0xd8, 0x3b, 0x94, 0x6a, 0xf5, 0x20, 0xbc, 0x83, 0x4e, 0x17 },
	{},
	{},
	{},
};

// Marks the share slot of a native scripts library. Unlike the key slot, the marker stays after the exporter
// fills it, because the game finds the slot by scanning the library file, where it has no address for it.
const uint8_t share_marker[MARKER_SIZE] = {
	0x5f, 0x48, 0x45, 0x2d, 0x53, 0x48, 0x41, 0x52, 0x45, 0x2d, 0x53, 0x4c, 0x4f, 0x54, 0x2d, 0x76,
	0x31, 0x2a, 0xd1, 0x6b, 0x08, 0xbf, 0x93, 0x57, 0xe4, 0x12, 0x7c, 0xaa, 0x39, 0xd5, 0x60, 0x8e
};

void wipe_memory(void *p_data, size_t p_size) {
	volatile uint8_t *data = (volatile uint8_t *)p_data;
	for (size_t i = 0; i < p_size; i++) {
		data[i] = 0;
	}
}

void derive_wrap(const uint8_t *p_mask_a, const uint8_t *p_mask_b, uint8_t r_wrap[32]) {
	uint8_t material[64];
	for (int i = 0; i < 32; i++) {
		material[i] = p_mask_a[i] ^ p_mask_b[31 - i];
		material[32 + i] = p_mask_b[i];
	}
	CryptoCore::sha256(material, sizeof(material), r_wrap);
	wipe_memory(material, sizeof(material));
}

// Reads the first filled share slot of a native scripts library image, false if there is none.
bool read_share_slot(const uint8_t *p_image, uint64_t p_size, uint8_t r_share[32]) {
	for (uint64_t at = 0; at + sizeof(KeySlot) <= p_size;) {
		const uint8_t *found = (const uint8_t *)memchr(p_image + at, share_marker[0], p_size - sizeof(KeySlot) - at + 1);
		if (!found) {
			return false;
		}
		at = found - p_image;
		if (memcmp(found, share_marker, MARKER_SIZE) != 0) {
			at++;
			continue;
		}
		const KeySlot *slot = reinterpret_cast<const KeySlot *>(found);
		uint8_t filled = 0;
		for (int i = 0; i < 32; i++) {
			filled |= slot->mask_a[i] | slot->mask_b[i];
		}
		if (filled) {
			uint8_t wrap[32];
			derive_wrap(slot->mask_a, slot->mask_b, wrap);
			for (int i = 0; i < 32; i++) {
				r_share[i] = slot->wrapped[i] ^ wrap[i];
			}
			wipe_memory(wrap, sizeof(wrap));
			return true;
		}
		at += sizeof(KeySlot);
	}
	return false;
}

} // namespace

bool HEPackProtection::_read_key(uint8_t *r_key) {
	uint8_t mask_a[32];
	uint8_t mask_b[32];
	uint8_t filled = 0;
	for (int i = 0; i < 32; i++) {
		mask_a[i] = key_slot.mask_a[i];
		mask_b[i] = key_slot.mask_b[i];
		filled |= mask_a[i] | mask_b[i];
	}
	if (!filled) {
		return false;
	}
	if (r_key) {
		uint8_t wrap[32];
		derive_wrap(mask_a, mask_b, wrap);
		for (int i = 0; i < 32; i++) {
			r_key[i] = key_slot.wrapped[i] ^ wrap[i];
		}
		wipe_memory(wrap, sizeof(wrap));
	}
	wipe_memory(mask_a, sizeof(mask_a));
	wipe_memory(mask_b, sizeof(mask_b));
	return true;
}

bool HEPackProtection::is_active() {
	// Volatile reads and this result never change while running.
	static const bool active = _read_key(nullptr);
	return active;
}

bool HEPackProtection::is_debugger_attached() {
#if defined(WINDOWS_ENABLED)
	BOOL remote = FALSE;
	return IsDebuggerPresent() || (CheckRemoteDebuggerPresent(GetCurrentProcess(), &remote) && remote);
#elif defined(LINUXBSD_ENABLED)
	Ref<FileAccess> status = FileAccess::open("/proc/self/status", FileAccess::READ);
	while (status.is_valid() && !status->eof_reached()) {
		const String line = status->get_line();
		if (line.begins_with("TracerPid:")) {
			return line.trim_prefix("TracerPid:").strip_edges().to_int() != 0;
		}
	}
	return false;
#elif defined(MACOS_ENABLED) || defined(APPLE_EMBEDDED_ENABLED)
	int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid() };
	struct kinfo_proc info = {};
	size_t size = sizeof(info);
	if (sysctl(mib, sizeof(mib) / sizeof(*mib), &info, &size, nullptr, 0) != 0) {
		return false;
	}
	return (info.kp_proc.p_flag & P_TRACED) != 0;
#else
	return false;
#endif
}

Vector<uint8_t> HEPackProtection::get_key() {
	Vector<uint8_t> key;
#ifndef DEBUG_ENABLED
	ERR_FAIL_COND_V_MSG(is_debugger_attached(), key, "This game does not run under a debugger.");
#endif
	key.resize(KEY_SIZE);
	if (!_read_key(key.ptrw())) {
		key.clear();
		return key;
	}
	if (!(key_slot.marker[0] & SLOT_SPLIT)) {
		return key;
	}
	// The library file doesn't change while the game runs, so its share is read only once.
	static const Vector<uint8_t> share = read_library_share(guess_library_path());
	Vector<uint8_t> combined;
	if (!share.is_empty()) {
		combined = combine_with_share(key, share);
	}
	wipe(key);
	ERR_FAIL_COND_V_MSG(combined.is_empty(), combined, "The library with the scripts of the game is missing or damaged.");
	return combined;
}

Vector<uint8_t> HEPackProtection::combine_with_share(const Vector<uint8_t> &p_master, const Vector<uint8_t> &p_share) {
	if (p_master.size() != KEY_SIZE || p_share.size() != KEY_SIZE) {
		return p_master;
	}
	uint8_t tag[TAG_SIZE];
	hmac_sha256(p_master, { (const uint8_t *)"he-library-split", p_share.ptr() }, { 16, (uint64_t)p_share.size() }, tag);
	Vector<uint8_t> key;
	key.resize(KEY_SIZE);
	for (int i = 0; i < KEY_SIZE; i++) {
		key.write[i] = tag[i];
	}
	return key;
}

Vector<uint8_t> HEPackProtection::read_library_share(const String &p_path) {
	Vector<uint8_t> share;
	if (p_path.is_empty()) {
		return share;
	}
	const Vector<uint8_t> image = FileAccess::get_file_as_bytes(p_path);
	if ((uint64_t)image.size() < sizeof(KeySlot)) {
		return share;
	}
	uint8_t bytes[32];
	if (read_share_slot(image.ptr(), image.size(), bytes)) {
		share.resize(KEY_SIZE);
		memcpy(share.ptrw(), bytes, KEY_SIZE);
	}
	wipe_memory(bytes, sizeof(bytes));
	return share;
}

String HEPackProtection::guess_library_path() {
	const String exe = OS::get_singleton()->get_executable_path();
	if (exe.is_empty()) {
		return String();
	}
#if defined(MACOS_ENABLED)
	const String folder = exe.get_base_dir().path_join("../Frameworks").simplify_path();
	const String suffix = ".scripts.dylib";
#elif defined(WINDOWS_ENABLED)
	const String folder = exe.get_base_dir();
	const String suffix = ".scripts.dll";
#else
	const String folder = exe.get_base_dir();
	const String suffix = ".scripts.so";
#endif
	const String expected = folder.path_join(exe.get_file().get_basename() + suffix);
	if (FileAccess::exists(expected)) {
		return expected;
	}
	// The library is named after the exported file. The executable isn't on macOS, nor when somebody renames it.
	String found;
	for (const String &file : DirAccess::get_files_at(folder)) {
		if (file.ends_with(suffix)) {
			if (!found.is_empty()) {
				return String();
			}
			found = folder.path_join(file);
		}
	}
	return found;
}

void HEPackProtection::wipe(Vector<uint8_t> &r_data) {
	if (!r_data.is_empty()) {
		wipe_memory(r_data.ptrw(), r_data.size());
	}
	r_data.clear();
}

uint32_t HEPackProtection::get_magic(const Vector<uint8_t> &p_key) {
	const Vector<uint8_t> derived = derive_key(p_key, "he-pack-magic");
	ERR_FAIL_COND_V(derived.is_empty(), 0);
	return decode_uint32(derived.ptr());
}

Vector<uint8_t> HEPackProtection::derive_key(const Vector<uint8_t> &p_key, const char *p_purpose, const CharString &p_context) {
	Vector<uint8_t> derived;
	ERR_FAIL_COND_V(p_key.size() != KEY_SIZE, derived);
	derived.resize(KEY_SIZE);
	hmac_sha256(p_key, { (const uint8_t *)p_purpose, (const uint8_t *)p_context.get_data() }, { strlen(p_purpose) + 1, (uint64_t)p_context.length() }, derived.ptrw());
	return derived;
}

template <typename T>
static void _hash_parts(const uint8_t p_pad[64], const Vector<const uint8_t *> &p_parts, const Vector<uint64_t> &p_sizes, uint8_t r_hash[32]) {
	T context;
	if constexpr (std::is_same_v<T, CryptoCore::SHA256Context>) {
		context.start();
	}
	context.update(p_pad, 64);
	for (int i = 0; i < p_parts.size(); i++) {
		if (p_sizes[i] > 0) {
			context.update(p_parts[i], p_sizes[i]);
		}
	}
	context.finish(r_hash);
}

void HEPackProtection::hmac_sha256(const Vector<uint8_t> &p_key, const Vector<const uint8_t *> &p_parts, const Vector<uint64_t> &p_sizes, uint8_t r_tag[TAG_SIZE]) {
	ERR_FAIL_COND(p_key.size() != KEY_SIZE || p_parts.size() != p_sizes.size());
	constexpr int BLOCK_SIZE = 64;
	uint8_t inner_pad[BLOCK_SIZE];
	uint8_t outer_pad[BLOCK_SIZE];
	for (int i = 0; i < BLOCK_SIZE; i++) {
		const uint8_t byte = i < KEY_SIZE ? p_key[i] : 0;
		inner_pad[i] = byte ^ 0x36;
		outer_pad[i] = byte ^ 0x5c;
	}

	uint8_t inner[32];
	const auto hash_parts = HECrypto::has_sha256() ? _hash_parts<HECrypto::SHA256> : _hash_parts<CryptoCore::SHA256Context>;
	hash_parts(inner_pad, p_parts, p_sizes, inner);
	hash_parts(outer_pad, { inner }, { sizeof(inner) }, r_tag);
	wipe_memory(inner_pad, sizeof(inner_pad));
	wipe_memory(outer_pad, sizeof(outer_pad));
}

#ifdef TOOLS_ENABLED

Vector<uint8_t> HEPackProtection::generate_key() {
	Vector<uint8_t> key;
	key.resize(KEY_SIZE);
	if (CryptoCore::generate_random(key.ptrw(), KEY_SIZE) != OK) {
		key.clear();
	}
	return key;
}

HEPackProtection::TemplateKind HEPackProtection::identify_template(const uint8_t *p_image, uint64_t p_size) {
	uint8_t marker[MARKER_SIZE];
	for (int i = 0; i < MARKER_SIZE; i++) {
		marker[i] = key_slot.marker[i];
	}
	TemplateKind kind = TEMPLATE_NOT_HE;
	for (uint64_t at = 0; at + sizeof(KeySlot) <= p_size; at++) {
		const uint8_t *found = (const uint8_t *)memchr(p_image + at, marker[0], p_size - sizeof(KeySlot) - at + 1);
		if (!found) {
			break;
		}
		at = found - p_image;
		if (memcmp(found, marker, MARKER_SIZE) == 0) {
			return TEMPLATE_COMPATIBLE;
		}
		if (memcmp(found, marker, MARKER_VERSION_AT) == 0) {
			kind = TEMPLATE_OTHER_VERSION;
		}
	}
	return kind;
}

int HEPackProtection::provision(uint8_t *p_image, uint64_t p_size, const Vector<uint8_t> &p_key, bool p_split) {
	ERR_FAIL_COND_V(p_key.size() != KEY_SIZE, 0);
	uint8_t marker[MARKER_SIZE];
	for (int i = 0; i < MARKER_SIZE; i++) {
		marker[i] = key_slot.marker[i];
	}

	int count = 0;
	for (uint64_t at = 0; at + sizeof(KeySlot) <= p_size;) {
		const uint8_t *found = (const uint8_t *)memchr(p_image + at, marker[0], p_size - sizeof(KeySlot) - at + 1);
		if (!found) {
			break;
		}
		at = found - p_image;
		if (memcmp(found, marker, MARKER_SIZE) != 0) {
			at++;
			continue;
		}

		KeySlot slot;
		// Fresh masks each time: two exports of a project do not share these bytes.
		ERR_FAIL_COND_V(CryptoCore::generate_random((uint8_t *)&slot, sizeof(slot)) != OK, 0);
		slot.marker[0] = p_split ? (slot.marker[0] | SLOT_SPLIT) : (slot.marker[0] & ~SLOT_SPLIT);
		uint8_t wrap[32];
		derive_wrap(slot.mask_a, slot.mask_b, wrap);
		for (int i = 0; i < 32; i++) {
			slot.wrapped[i] = p_key[i] ^ wrap[i];
		}
		memcpy(p_image + at, &slot, sizeof(slot));
		at += sizeof(KeySlot);
		count++;
	}
	return count;
}

Error HEPackProtection::provision_file(const String &p_path, const Vector<uint8_t> &p_key, bool p_split) {
	Error err = OK;
	Vector<uint8_t> image = FileAccess::get_file_as_bytes(p_path, &err);
	if (err != OK) {
		return err;
	}
	if (provision(image.ptrw(), image.size(), p_key, p_split) == 0) {
		return ERR_FILE_UNRECOGNIZED;
	}
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::READ_WRITE, &err);
	if (err != OK) {
		return err;
	}
	return file->store_buffer(image.ptr(), image.size()) ? OK : ERR_FILE_CANT_WRITE;
}

void HEPackProtection::get_library_share_marker(uint8_t r_marker[KEY_SIZE]) {
	memcpy(r_marker, share_marker, MARKER_SIZE);
}

int HEPackProtection::provision_library_share(uint8_t *p_image, uint64_t p_size, const Vector<uint8_t> &p_share) {
	ERR_FAIL_COND_V(p_share.size() != KEY_SIZE, 0);
	int count = 0;
	for (uint64_t at = 0; at + sizeof(KeySlot) <= p_size;) {
		const uint8_t *found = (const uint8_t *)memchr(p_image + at, share_marker[0], p_size - sizeof(KeySlot) - at + 1);
		if (!found) {
			break;
		}
		at = found - p_image;
		if (memcmp(found, share_marker, MARKER_SIZE) != 0) {
			at++;
			continue;
		}
		KeySlot *slot = reinterpret_cast<KeySlot *>(p_image + at);
		// The marker stays: the game finds the slot by scanning the file. Only the masks and the wrapped share change.
		uint8_t masks[64];
		ERR_FAIL_COND_V(CryptoCore::generate_random(masks, sizeof(masks)) != OK, 0);
		memcpy(slot->mask_a, masks, 32);
		memcpy(slot->mask_b, masks + 32, 32);
		uint8_t wrap[32];
		derive_wrap(slot->mask_a, slot->mask_b, wrap);
		for (int i = 0; i < 32; i++) {
			slot->wrapped[i] = p_share[i] ^ wrap[i];
		}
		wipe_memory(wrap, sizeof(wrap));
		wipe_memory(masks, sizeof(masks));
		at += sizeof(KeySlot);
		count++;
	}
	return count;
}

Error HEPackProtection::provision_library_share_file(const String &p_path, const Vector<uint8_t> &p_share) {
	Error err = OK;
	Vector<uint8_t> image = FileAccess::get_file_as_bytes(p_path, &err);
	if (err != OK) {
		return err;
	}
	if (provision_library_share(image.ptrw(), image.size(), p_share) == 0) {
		return ERR_FILE_UNRECOGNIZED;
	}
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::READ_WRITE, &err);
	if (err != OK) {
		return err;
	}
	return file->store_buffer(image.ptr(), image.size()) ? OK : ERR_FILE_CANT_WRITE;
}

#endif // TOOLS_ENABLED
