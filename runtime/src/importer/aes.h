// aes.h — AES-128 core + CTR/XTS for the NSP importer.
// Ports of tools/import_nsp.py §1 (byte-verified against hactool on JP 16.0.1 data):
//   - CTR: keystream = ECB-encrypt(counter), counter = BE128(iv_base + block_index)
//   - XTS: IEEE 1619 with tweak = 16-byte big-endian data-unit number
//     (NCA header: 0x200-byte units, key32 = data_key || tweak_key).
#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

namespace nsp {
namespace aes {

// AES-128 context: holds a tiny-AES AES_ctx (see tiny_aes.h).
struct Aes128 {
    uint8_t storage[288];  // AES_keyExpSize (176) + Iv (16) + alignment slack
};

// One-block ECB primitives.
void aes128_init_encrypt(Aes128& ctx, const uint8_t key[16]);
void aes128_init_decrypt(Aes128& ctx, const uint8_t key[16]);
void aes128_encrypt_block(const Aes128& ctx, const uint8_t in[16], uint8_t out[16]);
void aes128_decrypt_block(const Aes128& ctx, const uint8_t in[16], uint8_t out[16]);

// CTR "decrypt" == XOR with ECB keystream (import_nsp.py aes_ctr_decrypt).
std::vector<uint8_t> aes_ctr_decrypt(const Aes128& ctx, const uint8_t iv[16], const uint8_t* data, size_t n);

// XTS decrypt with 32-byte key (data||tweak), sector = BE128 data-unit number,
// 0x200-byte units (import_nsp.py aes_xts_decrypt). len must be a multiple of 16.
std::vector<uint8_t> aes_xts_decrypt(const uint8_t key32[32], uint64_t sector, const uint8_t* data, size_t len);

}  // namespace aes
}  // namespace nsp
