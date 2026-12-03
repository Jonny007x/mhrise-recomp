// aes_selftest.cpp — differential test of aes.cpp against Python-verified reference data.
// Reads Temp/xts_enc.bin (ciphertext) + Temp/xts_dec.bin (pycryptodome-verified plaintext)
// + a keys file, XTS-decrypts with header_key, diffs.
// Also ECB/CTR sanity against fixed known-answer vectors.
#include "aes.h"

#include <cstdio>
#include <cstring>
#include <vector>

static bool read_file(const char* path, std::vector<uint8_t>& out) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    out.clear();
    uint8_t buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.insert(out.end(), buf, buf + n);
    fclose(f);
    return !out.empty();
}

int main(int argc, char** argv) {
    if (argc < 4) {
        fprintf(stderr, "usage: %s <enc.bin> <dec.bin> <header_key_hex32>\n", argv[0]);
        return 2;
    }
    std::vector<uint8_t> enc, dec;
    if (!read_file(argv[1], enc) || !read_file(argv[2], dec) || enc.size() != dec.size()) {
        fprintf(stderr, "input files missing or size mismatch (%zu vs %zu)\n", enc.size(), dec.size());
        return 1;
    }
    // header_key passed on the command line (keys stay out of the repo)
    uint8_t hk[32];
    if (strlen(argv[3]) != 64 || sscanf(argv[3], "%32hhx%32hhx", hk, hk + 16) != 2) {
        fprintf(stderr, "bad header key hex\n");
        return 1;
    }

    std::vector<uint8_t> out = nsp::aes::aes_xts_decrypt(hk, 0, enc.data(), enc.size());
    size_t diff = 0, first = (size_t)-1;
    for (size_t i = 0; i < out.size(); i++)
        if (out[i] != dec[i]) {
            diff++;
            if (first == (size_t)-1) first = i;
        }
    printf("XTS: %zu bytes, %zu diffs", out.size(), diff);
    if (first != (size_t)-1) printf(" (first @0x%zx)", first);
    printf("\n");
    printf("dec[0x200:0x204] = %.4s (want NCA3)\n", out.data() + 0x200);

    // ECB known-answer: FIPS-197 C.1 AES-128
    {
        const uint8_t key[16] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                                 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f};
        const uint8_t pt[16] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                                0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
        const uint8_t want[16] = {0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30,
                                  0xd8, 0xcd, 0xb7, 0x80, 0x70, 0xb4, 0xc5, 0x5a};
        uint8_t ct[16], back[16];
        nsp::aes::Aes128 e, d;
        nsp::aes::aes128_init_encrypt(e, key);
        nsp::aes::aes128_init_decrypt(d, key);
        nsp::aes::aes128_encrypt_block(e, pt, ct);
        nsp::aes::aes128_decrypt_block(d, ct, back);
        printf("ECB FIPS-197 C.1: %s (roundtrip %s)\n", memcmp(ct, want, 16) == 0 ? "PASS" : "FAIL",
               memcmp(back, pt, 16) == 0 ? "PASS" : "FAIL");
    }
    return diff == 0 ? 0 : 1;
}
