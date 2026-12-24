/**************************************************************************/
/*  he_crypto.cpp                                                         */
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

#include "he_crypto.h"

#include <cstring>

#if defined(__x86_64__) || defined(__i386__) || (defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86)))
#define HE_CRYPTO_X86
#include <immintrin.h>
#ifdef _MSC_VER
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#elif (defined(__aarch64__) || defined(_M_ARM64)) && (defined(__APPLE__) || defined(__linux__) || defined(_WIN32))
#define HE_CRYPTO_ARM
#include <arm_neon.h>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif defined(__linux__)
#include <asm/hwcap.h>
#include <sys/auxv.h>
#endif
#endif

#if defined(HE_CRYPTO_X86) && (defined(__GNUC__) || defined(__clang__))
#define HE_CRYPTO_TARGET __attribute__((target("aes,sha,sse4.1,ssse3")))
#elif defined(HE_CRYPTO_ARM) && defined(__clang__)
#define HE_CRYPTO_TARGET __attribute__((target("aes,sha2")))
#elif defined(HE_CRYPTO_ARM) && defined(__GNUC__)
#define HE_CRYPTO_TARGET __attribute__((target("+crypto")))
#else
#define HE_CRYPTO_TARGET
#endif

namespace {

struct Features {
	bool aes = false;
	bool sha256 = false;

	Features() {
#if defined(HE_CRYPTO_X86)
		uint32_t basic[4] = {};
		uint32_t extended[4] = {};
#ifdef _MSC_VER
		__cpuid((int *)basic, 0);
		const uint32_t last = basic[0];
		__cpuid((int *)basic, 1);
		if (last >= 7) {
			__cpuidex((int *)extended, 7, 0);
		}
#else
		__get_cpuid(1, &basic[0], &basic[1], &basic[2], &basic[3]);
		__get_cpuid_count(7, 0, &extended[0], &extended[1], &extended[2], &extended[3]);
#endif
		const bool sse = (basic[2] & (1u << 9)) && (basic[2] & (1u << 19)); // SSSE3 and SSE4.1.
		aes = sse && (basic[2] & (1u << 25));
		sha256 = sse && (extended[1] & (1u << 29));
#elif defined(HE_CRYPTO_ARM)
#if defined(__APPLE__)
		aes = true;
		sha256 = true;
#elif defined(_WIN32)
		aes = IsProcessorFeaturePresent(PF_ARM_V8_CRYPTO_INSTRUCTIONS_AVAILABLE);
		sha256 = aes;
#else
		const unsigned long capabilities = getauxval(AT_HWCAP);
		aes = capabilities & HWCAP_AES;
		sha256 = capabilities & HWCAP_SHA2;
#endif
#endif
	}
};

const Features &get_features() {
	static const Features features;
	return features;
}

#if defined(HE_CRYPTO_X86) || defined(HE_CRYPTO_ARM)

constexpr int AES_ROUNDS = 14;
constexpr int AES_BLOCK = 16;
constexpr int AES_LANES = 8;

alignas(16) const uint32_t sha256_constants[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
	0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
	0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
	0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
	0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
	0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

#ifdef HE_CRYPTO_X86

using Block = __m128i;

HE_CRYPTO_TARGET inline Block load_block(const void *p_data) {
	return _mm_loadu_si128((const __m128i *)p_data);
}

HE_CRYPTO_TARGET inline void store_block(void *r_data, Block p_block) {
	_mm_storeu_si128((__m128i *)r_data, p_block);
}

HE_CRYPTO_TARGET inline Block xor_blocks(Block p_a, Block p_b) {
	return _mm_xor_si128(p_a, p_b);
}

HE_CRYPTO_TARGET inline uint32_t substitute_word(uint32_t p_word) {
	return _mm_cvtsi128_si32(_mm_aeskeygenassist_si128(_mm_set1_epi32(p_word), 0));
}

HE_CRYPTO_TARGET inline void encrypt_blocks(const Block *p_round_keys, Block *r_blocks, int p_count) {
	for (int i = 0; i < p_count; i++) {
		r_blocks[i] = _mm_xor_si128(r_blocks[i], p_round_keys[0]);
	}
	for (int round = 1; round < AES_ROUNDS; round++) {
		for (int i = 0; i < p_count; i++) {
			r_blocks[i] = _mm_aesenc_si128(r_blocks[i], p_round_keys[round]);
		}
	}
	for (int i = 0; i < p_count; i++) {
		r_blocks[i] = _mm_aesenclast_si128(r_blocks[i], p_round_keys[AES_ROUNDS]);
	}
}

HE_CRYPTO_TARGET void compress_sha256(uint32_t r_state[8], const uint8_t *p_data, uint64_t p_blocks) {
	const __m128i swap = _mm_set_epi64x(0x0c0d0e0f08090a0bLL, 0x0405060700010203LL);
	const __m128i cdab = _mm_shuffle_epi32(load_block(r_state), 0xb1);
	const __m128i efgh = _mm_shuffle_epi32(load_block(r_state + 4), 0x1b);
	__m128i abef = _mm_alignr_epi8(cdab, efgh, 8);
	__m128i cdgh = _mm_blend_epi16(efgh, cdab, 0xf0);

	for (; p_blocks > 0; p_blocks--, p_data += 64) {
		const __m128i last_abef = abef;
		const __m128i last_cdgh = cdgh;
		__m128i words[4];
		for (int i = 0; i < 16; i++) {
			__m128i &word = words[i & 3];
			if (i < 4) {
				word = _mm_shuffle_epi8(load_block(p_data + i * 16), swap);
			} else {
				const __m128i previous = words[(i + 3) & 3];
				word = _mm_add_epi32(_mm_sha256msg1_epu32(word, words[(i + 1) & 3]), _mm_alignr_epi8(previous, words[(i + 2) & 3], 4));
				word = _mm_sha256msg2_epu32(word, previous);
			}
			const __m128i sum = _mm_add_epi32(word, _mm_load_si128((const __m128i *)(sha256_constants + i * 4)));
			cdgh = _mm_sha256rnds2_epu32(cdgh, abef, sum);
			abef = _mm_sha256rnds2_epu32(abef, cdgh, _mm_shuffle_epi32(sum, 0x0e));
		}
		abef = _mm_add_epi32(abef, last_abef);
		cdgh = _mm_add_epi32(cdgh, last_cdgh);
	}

	const __m128i feba = _mm_shuffle_epi32(abef, 0x1b);
	const __m128i dchg = _mm_shuffle_epi32(cdgh, 0xb1);
	store_block(r_state, _mm_blend_epi16(feba, dchg, 0xf0));
	store_block(r_state + 4, _mm_alignr_epi8(dchg, feba, 8));
}

#else // HE_CRYPTO_ARM

using Block = uint8x16_t;

HE_CRYPTO_TARGET inline Block load_block(const void *p_data) {
	return vld1q_u8((const uint8_t *)p_data);
}

HE_CRYPTO_TARGET inline void store_block(void *r_data, Block p_block) {
	vst1q_u8((uint8_t *)r_data, p_block);
}

HE_CRYPTO_TARGET inline Block xor_blocks(Block p_a, Block p_b) {
	return veorq_u8(p_a, p_b);
}

HE_CRYPTO_TARGET inline uint32_t substitute_word(uint32_t p_word) {
	// With the four columns equal, the instruction only substitutes.
	return vgetq_lane_u32(vreinterpretq_u32_u8(vaeseq_u8(vreinterpretq_u8_u32(vdupq_n_u32(p_word)), vdupq_n_u8(0))), 0);
}

HE_CRYPTO_TARGET inline void encrypt_blocks(const Block *p_round_keys, Block *r_blocks, int p_count) {
	for (int round = 0; round < AES_ROUNDS - 1; round++) {
		for (int i = 0; i < p_count; i++) {
			r_blocks[i] = vaesmcq_u8(vaeseq_u8(r_blocks[i], p_round_keys[round]));
		}
	}
	for (int i = 0; i < p_count; i++) {
		r_blocks[i] = veorq_u8(vaeseq_u8(r_blocks[i], p_round_keys[AES_ROUNDS - 1]), p_round_keys[AES_ROUNDS]);
	}
}

HE_CRYPTO_TARGET void compress_sha256(uint32_t r_state[8], const uint8_t *p_data, uint64_t p_blocks) {
	uint32x4_t abcd = vld1q_u32(r_state);
	uint32x4_t efgh = vld1q_u32(r_state + 4);

	for (; p_blocks > 0; p_blocks--, p_data += 64) {
		const uint32x4_t last_abcd = abcd;
		const uint32x4_t last_efgh = efgh;
		uint32x4_t words[4];
		for (int i = 0; i < 16; i++) {
			uint32x4_t &word = words[i & 3];
			if (i < 4) {
				word = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p_data + i * 16)));
			} else {
				word = vsha256su1q_u32(vsha256su0q_u32(word, words[(i + 1) & 3]), words[(i + 2) & 3], words[(i + 3) & 3]);
			}
			const uint32x4_t sum = vaddq_u32(word, vld1q_u32(sha256_constants + i * 4));
			const uint32x4_t before = abcd;
			abcd = vsha256hq_u32(abcd, efgh, sum);
			efgh = vsha256h2q_u32(efgh, before, sum);
		}
		abcd = vaddq_u32(abcd, last_abcd);
		efgh = vaddq_u32(efgh, last_efgh);
	}

	vst1q_u32(r_state, abcd);
	vst1q_u32(r_state + 4, efgh);
}

#endif // HE_CRYPTO_X86

HE_CRYPTO_TARGET void decrypt_cfb(const uint8_t p_key[32], const uint8_t p_iv[16], const uint8_t *p_src, uint8_t *r_dst, uint64_t p_size) {
	// These processors are little endian.
	uint32_t words[4 * (AES_ROUNDS + 1)];
	memcpy(words, p_key, 32);
	uint32_t constant = 1;
	for (int i = 8; i < 4 * (AES_ROUNDS + 1); i++) {
		uint32_t word = words[i - 1];
		if (i % 8 == 0) {
			word = substitute_word((word >> 8) | (word << 24)) ^ constant;
			constant <<= 1;
		} else if (i % 8 == 4) {
			word = substitute_word(word);
		}
		words[i] = words[i - 8] ^ word;
	}
	Block round_keys[AES_ROUNDS + 1];
	for (int i = 0; i <= AES_ROUNDS; i++) {
		round_keys[i] = load_block(words + i * 4);
	}

	Block previous = load_block(p_iv);
	uint64_t blocks = p_size / AES_BLOCK;
	while (blocks > 0) {
		const int count = blocks < AES_LANES ? int(blocks) : AES_LANES;
		Block source[AES_LANES];
		Block stream[AES_LANES];
		for (int i = 0; i < count; i++) {
			source[i] = load_block(p_src + i * AES_BLOCK);
			stream[i] = i == 0 ? previous : source[i - 1];
		}
		previous = source[count - 1];
		if (count == AES_LANES) {
			encrypt_blocks(round_keys, stream, AES_LANES);
		} else {
			encrypt_blocks(round_keys, stream, count);
		}
		for (int i = 0; i < count; i++) {
			store_block(r_dst + i * AES_BLOCK, xor_blocks(source[i], stream[i]));
		}
		p_src += count * AES_BLOCK;
		r_dst += count * AES_BLOCK;
		blocks -= count;
	}
	HECrypto::wipe_memory(words, sizeof(words));
	HECrypto::wipe_memory(round_keys, sizeof(round_keys));
}

#else

void compress_sha256(uint32_t *, const uint8_t *, uint64_t) {}
void decrypt_cfb(const uint8_t *, const uint8_t *, const uint8_t *, uint8_t *, uint64_t) {}

#endif // HE_CRYPTO_X86 || HE_CRYPTO_ARM

} // namespace

void HECrypto::wipe_memory(void *p_data, size_t p_size) {
	volatile uint8_t *data = (volatile uint8_t *)p_data;
	for (size_t i = 0; i < p_size; i++) {
		data[i] = 0;
	}
}

bool HECrypto::has_aes() {
	return get_features().aes;
}

bool HECrypto::has_sha256() {
	return get_features().sha256;
}

void HECrypto::decrypt_cfb_aes256(const uint8_t p_key[32], const uint8_t p_iv[16], const uint8_t *p_src, uint8_t *r_dst, uint64_t p_size) {
	decrypt_cfb(p_key, p_iv, p_src, r_dst, p_size);
}

void HECrypto::SHA256::update(const uint8_t *p_data, uint64_t p_size) {
	const uint64_t used = length % sizeof(pending);
	length += p_size;
	if (used > 0) {
		const uint64_t count = MIN(p_size, sizeof(pending) - used);
		memcpy(pending + used, p_data, count);
		if (used + count < sizeof(pending)) {
			return;
		}
		compress_sha256(state, pending, 1);
		p_data += count;
		p_size -= count;
	}
	compress_sha256(state, p_data, p_size / sizeof(pending));
	const uint64_t rest = p_size % sizeof(pending);
	if (rest > 0) {
		memcpy(pending, p_data + p_size - rest, rest);
	}
}

void HECrypto::SHA256::finish(uint8_t r_hash[32]) {
	const uint64_t bits = length * 8;
	uint8_t padding[72] = { 0x80 };
	const uint64_t used = length % sizeof(pending);
	const uint64_t zeros_end = (used < 56 ? 56 : 120) - used;
	for (int i = 0; i < 8; i++) {
		padding[zeros_end + i] = uint8_t(bits >> (56 - i * 8));
	}
	update(padding, zeros_end + 8);
	for (int i = 0; i < 32; i++) {
		r_hash[i] = uint8_t(state[i / 4] >> (24 - (i % 4) * 8));
	}
}

HECrypto::SHA256::~SHA256() {
	wipe_memory(state, sizeof(state));
	wipe_memory(pending, sizeof(pending));
}
