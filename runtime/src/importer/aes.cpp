// aes.cpp — CTR/XTS modes on top of tiny-AES-c (public domain, kokke/tiny-AES-c) for
// the ECB core. A first hand-rolled FIPS-197 core had a broken MixColumns and failed
// the FIPS-197 C.1 known-answer test on-device; replaced wholesale with the proven
// implementation (known-path rule). CTR/XTS semantics remain byte-verified against
// hactool via tools/import_nsp.py on JP 16.0.1 data (see §1 there).
#include "aes.h"

#include <cstring>

extern "C" {
#include "tiny_aes.h"
}

namespace nsp {
namespace aes {

struct AesCtx {
    AES_ctx ctx;
};

// Opaque alias: Aes128 (header type) is a placeholder; we use an internal map from
// Aes128 to AES_ctx storage.
static_assert(sizeof(Aes128) >= sizeof(AES_ctx), "Aes128 must hold AES_ctx");

static inline AES_ctx* to_ctx(Aes128& a) { return reinterpret_cast<AES_ctx*>(a.storage); }
static inline const AES_ctx* to_ctx(const Aes128& a) { return reinterpret_cast<const AES_ctx*>(a.storage); }

void aes128_init_encrypt(Aes128& ctx, const uint8_t key[16]) {
    AES_init_ctx(to_ctx(ctx), key);
}

void aes128_init_decrypt(Aes128& ctx, const uint8_t key[16]) {
    AES_init_ctx(to_ctx(ctx), key);  // tiny-AES round keys serve both directions
}

void aes128_encrypt_block(const Aes128& ctx, const uint8_t in[16], uint8_t out[16]) {
    memcpy(out, in, 16);
    AES_ECB_encrypt(to_ctx(ctx), out);
}

void aes128_decrypt_block(const Aes128& ctx, const uint8_t in[16], uint8_t out[16]) {
    memcpy(out, in, 16);
    AES_ECB_decrypt(to_ctx(ctx), out);
}

std::vector<uint8_t> aes_ctr_decrypt(const Aes128& ctx, const uint8_t iv[16], const uint8_t* data, size_t n) {
    // import_nsp.py: base = BE128(iv); keystream block i = ECB_enc(BE128(base+i)).
    uint64_t hi = 0, lo = 0;
    for (int i = 0; i < 8; i++) hi = (hi << 8) | iv[i];
    for (int i = 0; i < 8; i++) lo = (lo << 8) | iv[8 + i];
    std::vector<uint8_t> out(n);
    uint8_t ctr[16], ks[16];
    for (size_t off = 0; off < n; off += 16) {
        uint64_t idx = off / 16;
        uint64_t l = lo + idx;
        uint64_t h = hi + (l < lo ? 1 : 0);
        for (int i = 0; i < 8; i++) ctr[i] = (uint8_t)(h >> (56 - 8 * i));
        for (int i = 0; i < 8; i++) ctr[8 + i] = (uint8_t)(l >> (56 - 8 * i));
        aes128_encrypt_block(ctx, ctr, ks);
        size_t take = n - off < 16 ? n - off : 16;
        for (size_t i = 0; i < take; i++) out[off + i] = data[off + i] ^ ks[i];
    }
    return out;
}

std::vector<uint8_t> aes_xts_decrypt(const uint8_t key32[32], uint64_t sector, const uint8_t* data, size_t len) {
    // import_nsp.py aes_xts_decrypt: tweak = BE128(sector + unit_index), 0x200-byte units,
    // standard GF(2^128) multiply-by-2 per 16B block (pycryptodome MODE_XTS semantics).
    Aes128 data_ctx, tweak_ctx;
    aes128_init_decrypt(data_ctx, key32);
    aes128_init_encrypt(tweak_ctx, key32 + 16);

    std::vector<uint8_t> out(len);
    for (size_t u = 0; u < len; u += 0x200) {
        size_t unit = len - u < 0x200 ? len - u : 0x200;
        uint64_t num = sector + u / 0x200;
        uint8_t tweak[16];
        for (int i = 0; i < 8; i++) tweak[i] = 0;
        for (int i = 0; i < 8; i++) tweak[8 + i] = (uint8_t)(num >> (56 - 8 * i));
        uint8_t T[16];
        aes128_encrypt_block(tweak_ctx, tweak, T);
        for (size_t o = 0; o + 16 <= unit; o += 16) {
            uint8_t pp[16], cc[16];
            for (int i = 0; i < 16; i++) pp[i] = data[u + o + i] ^ T[i];
            aes128_decrypt_block(data_ctx, pp, cc);
            for (int i = 0; i < 16; i++) out[u + o + i] = cc[i] ^ T[i];
            // T = T * x in GF(2^128), IEEE 1619 little-endian convention (byte[0] is the
            // least-significant byte): bits shift toward higher indices, the carry into
            // the next byte is 1 (NOT the 0x80 mask!), and overflow of b[15] XORs 0x87
            // into b[0]. Verified against pycryptodome v4.7 raw_xts.c next_tweaks.
            uint8_t carry = 0;
            for (int i = 0; i < 16; i++) {
                uint8_t nc = T[i] & 0x80;
                T[i] = (uint8_t)((T[i] << 1) | (carry ? 1 : 0));
                carry = nc;
            }
            if (carry) T[0] ^= 0x87;
        }
    }
    return out;
}

}  // namespace aes
}  // namespace nsp
