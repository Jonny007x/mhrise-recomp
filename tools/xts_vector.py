#!/usr/bin/env python3
# 用 IEEE 1619 官方向量（pycryptodome test_XTS.py Vector 2）裁决 GF 乘法约定。
# 同时用该约定复核 NCA unit0 的块1。
import struct
from Crypto.Cipher import AES

key = bytes.fromhex('1111111111111111111111111111111122222222222222222222222222222222')
tweak = bytes.fromhex('33333333330000000000000000000000')
pt = bytes.fromhex('44' * 64)
ct = bytes.fromhex('c454185e6a16936e39334038acef838bfb186fff7480adc4289382ecd6d394f0')

dk, tk = key[:16], key[16:]
E = lambda b: AES.new(dk, AES.MODE_ECB).encrypt(b)
D = lambda b: AES.new(dk, AES.MODE_ECB).decrypt(b)
ENC_T = lambda t: AES.new(tk, AES.MODE_ECB).encrypt(t)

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

T0 = ENC_T(tweak)
print('T0 =', T0.hex())
# 块0 恒等: DEC(C0^T0)^T0 == P0 ?
p0 = bytes(a ^ b for a, b in zip(D(bytes(a ^ b for a, b in zip(ct[:16], T0))), T0))
print('块0 恒等:', p0 == pt[:16], p0[:8].hex())

# 找块1的 T1: 枚举约定
cands = {'be': mult_be(T0), 'le': mult_le(T0)}
for name, T1 in cands.items():
    p1 = bytes(a ^ b for a, b in zip(D(bytes(a ^ b for a, b in zip(ct[16:32], T1))), T1))
    print(f'块1 {name}: T1={T1.hex()} → {p1 == pt[16:32]}')
