/**************************************************************************/
/*  he_crypto.h                                                           */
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

#include "core/typedefs.h"

// AES and SHA-256 with the instructions of the processor, which the bundled mbedTLS is built without.
// The results are the same, so files don't depend on what wrote them.
class HECrypto {
public:
	// The compiler never removes it, unlike `memset()`.
	static void wipe_memory(void *p_data, size_t p_size);

	static bool has_aes();
	static bool has_sha256();

	// Only when `has_aes()`. `p_size` is a multiple of 16, and both buffers can be the same.
	static void decrypt_cfb_aes256(const uint8_t p_key[32], const uint8_t p_iv[16], const uint8_t *p_src, uint8_t *r_dst, uint64_t p_size);

	// Only when `has_sha256()`.
	class SHA256 {
		uint32_t state[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
		uint8_t pending[64];
		uint64_t length = 0;

	public:
		void update(const uint8_t *p_data, uint64_t p_size);
		void finish(uint8_t r_hash[32]);
		~SHA256();
	};
};
