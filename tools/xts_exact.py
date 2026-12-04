#!/usr/bin/env python3
# 严格逐块复刻 v4.7.0 raw_xts.c 的 next_tweaks + process_batch，与本地 pycryptodome 对拍。
from Crypto.Cipher import AES

dk = bytes(range(16))
tk = bytes(range(16, 32))
tweak = bytes(16)
pt = bytes(32)

ref = AES.new(dk + tk, AES.MODE_XTS, tweak=tweak).encrypt(pt)
E = lambda b: AES.new(dk, AES.MODE_ECB).encrypt(b)

# XTS_start_operation: state->tweak = LE u64 pair of ENC(tk, tweak)
enc_tweak = AES.new(tk, AES.MODE_ECB).encrypt(tweak)
lo = int.from_bytes(enc_tweak[0:8], 'little')
hi = int.from_bytes(enc_tweak[8:16], 'little')
print('T0 bytes =', enc_tweak.hex())

# process_batch: xor_blocks(in, tweaks) → ECB → xor_blocks(out, tweaks)
out = bytearray()
for blk in range(2):
    # 先用当前 (lo,hi) 作为本块 tweak
    T = lo.to_bytes(8, 'little') + hi.to_bytes(8, 'little')
    x = bytes(a ^ b for a, b in zip(pt[blk * 16:(blk + 1) * 16], T))
    y = E(x)
    out += bytes(a ^ b for a, b in zip(y, T))
    # next_tweaks 更新（供下一块）
    carry = hi >> 63
    hi = (hi << 1) | (lo >> 63)
    lo = (lo << 1) ^ (0x87 & (0 - carry))
print('模型输出 =', bytes(out).hex())
print('pycr输出 =', ref.hex())
print('块0 一致:', out[0:16] == ref[0:16])
print('块1 一致:', out[16:32] == ref[16:32])
