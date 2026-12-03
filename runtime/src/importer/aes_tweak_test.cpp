// aes_tweak_test.cpp — print unit-0 tweak chain for the NCA header key, compare with Python.
#include "aes.h"

#include <cstdio>

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <header_key_hex32>\n", argv[0]);
        return 2;
    }
    uint8_t hk[32];
    if (strlen(argv[1]) != 64 || sscanf(argv[1], "%32hhx%32hhx", hk, hk + 16) != 2) {
        fprintf(stderr, "bad header key hex\n");
        return 1;
    }
    nsp::aes::Aes128 tctx;
    nsp::aes::aes128_init_encrypt(tctx, hk + 16);
    uint8_t tweak[16] = {0}, T[16];
    nsp::aes::aes128_encrypt_block(tctx, tweak, T);
    auto pr = [](const char* tag, const uint8_t* t) {
        printf("%s = ", tag);
        for (int i = 0; i < 16; i++) printf("%02x", t[i]);
        printf("\n");
    };
    pr("T0", T);
    for (int j = 1; j <= 3; j++) {
        uint8_t carry = 0;
        for (int i = 0; i < 16; i++) {
            uint8_t nc = T[i] & 0x80;
            T[i] = (uint8_t)((T[i] << 1) | carry);
            carry = nc;
        }
        if (carry) T[0] ^= 0x87;
        char tag[8];
        snprintf(tag, sizeof tag, "T%d", j);
        pr(tag, T);
    }
    return 0;
}
