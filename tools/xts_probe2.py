#!/usr/bin/env python3
# 扩大候选空间解 T_j
import struct
from Crypto.Cipher import AES

hk = bytes.fromhex('aeaab1ca08adf9bef12991f369e3c567d6881e4e4a6a47a51f6e4877062d542d')
dk, tk = hk[:16], hk[16:]
enc = open('Temp/xts_enc.bin', 'rb').read()
dec = open('Temp/xts_dec.bin', 'rb').read()
E = lambda b: AES.new(dk, AES.MODE_ECB).encrypt(b)
D = lambda b: AES.new(dk, AES.MODE_ECB).decrypt(b)

def mult_be(t):
    t = bytearray(t)
    c = t[0] & 0x80
    for i in range(15, 0, -1):
        t[i] = ((t[i] << 1) | (t[i - 1] >> 7)) & 0xFF
    t[0] = (t[0] << 1) & 0xFF
    if c:
        t[15] ^= 0x87
    return bytes(t)

def mult_le(t):
    t = bytearray(t)
    c = 0
    for i in range(16):
        nc = t[i] & 0x80
        t[i] = ((t[i] << 1) | c) & 0xFF
        c = nc
    if c:
        t[0] ^= 0x87
    return bytes(t)

def inv_le(t):  # α^-1: LE 右移
    t = bytearray(t)
    c = 0
    for i in range(15, -1, -1):
        nc = t[i] & 1
        t[i] = (t[i] >> 1) | (c << 7)
        c = nc
    if c:
        # x^-1 mod poly: 多项式 0x87 (LE) → XOR 到最高字节? α^{-1}·v = (v ^ 0x87)>>1 形式
        t[15] ^= 0x87
    return bytes(t)

# 单位0: tweak=0, T0 = ENC(tk, 0)
T0 = AES.new(tk, AES.MODE_ECB).encrypt(b'\0' * 16)

def test_T(pt, ct, T, tag, results):
    if bytes(a ^ b for a, b in zip(D(bytes(a ^ b for a, b in zip(ct, T))), T)) == pt:
        results.append((tag, T.hex()))

for j in range(1, 5):
    pt = dec[j * 16:(j + 1) * 16]
    ct = enc[j * 16:(j + 1) * 16]
    results = []
    # 族1: T_j = α^j · T0 (enc-tweak 乘法)
    t = T0
    for _ in range(j):
        t = mult_be(t)
    test_T(pt, ct, t, 'mult_be(T0)', results)
    t = T0
    for _ in range(j):
        t = mult_le(t)
    test_T(pt, ct, t, 'mult_le(T0)', results)
    t = T0
    for _ in range(j):
        t = inv_le(t)
    test_T(pt, ct, t, 'inv_le(T0)', results)
    # 族2: 常量 T（不更新）
    test_T(pt, ct, T0, 'const T0', results)
    # 族3: tweak 值先演化再加密: tweak_val = BE128(0) 乘 α^j
    tv = struct.pack('>QQ', 0, 0)
    for _ in range(j):
        tv = mult_be(tv)
    test_T(pt, ct, AES.new(tk, AES.MODE_ECB).encrypt(tv), 'enc(mult_be(tv))', results)
    tv = struct.pack('>QQ', 0, 0)
    for _ in range(j):
        tv = mult_le(tv)
    test_T(pt, ct, AES.new(tk, AES.MODE_ECB).encrypt(tv), 'enc(mult_le(tv))', results)
    # 族4: counter tweak: ENC(tk, BE128(j)) / LE128(j) / BE16(j)
    test_T(pt, ct, AES.new(tk, AES.MODE_ECB).encrypt(struct.pack('>QQ', 0, j)), 'enc(BE128(j))', results)
    test_T(pt, ct, AES.new(tk, AES.MODE_ECB).encrypt(struct.pack('<QQ', j, 0)), 'enc(LE128(j))', results)
    test_T(pt, ct, AES.new(tk, AES.MODE_ECB).encrypt(bytes([j]) + b'\0' * 15), 'enc(BEbyte(j))', results)
    # 族5: 逆序块（块 j 用 α^{-j}）
    t = T0
    for _ in range(j):
        t = inv_le(t)
    test_T(pt, ct, t, 'inv_le(T0) dup', results)
    print(f'块{j}:', results if results else '无命中')
