#!/usr/bin/env python3
# 穷举 GF 乘法约定在 IEEE 1619 官方向量上裁决（pycryptodome 新版实现之谜）。
from Crypto.Cipher import AES

key = bytes.fromhex('1111111111111111111111111111111122222222222222222222222222222222')
tweak = bytes.fromhex('33333333330000000000000000000000')
pt = bytes.fromhex('44' * 32)
ct = bytes.fromhex('c454185e6a16936e39334038acef838bfb186fff7480adc4289382ecd6d394f0')
dk, tk = key[:16], key[16:]
D = lambda b: AES.new(dk, AES.MODE_ECB).decrypt(b)
T0 = AES.new(tk, AES.MODE_ECB).encrypt(tweak)


def shift_up_first(t, rv):   # 位向高索引，进位出 t[15]，XOR 进 t[0]
    t = bytearray(t)
    cc = 0
    for i in range(16):
        nc = t[i] & 0x80
        t[i] = ((t[i] << 1) | cc) & 0xFF
        cc = nc
    if cc:
        t[0] ^= rv
    return bytes(t)


def shift_up_last(t, rv):    # 位向高索引，进位出 t[0]，XOR 进 t[15]
    t = bytearray(t)
    cc = t[0] & 0x80
    for i in range(15, 0, -1):
        t[i] = ((t[i] << 1) | (t[i - 1] >> 7)) & 0xFF
    t[0] = (t[0] << 1) & 0xFF
    if cc:
        t[15] ^= rv
    return bytes(t)


def shift_down_first(t, rv):  # 位向低索引，进位出 t[15]，XOR 进 t[0]
    t = bytearray(t)
    cc = t[15] & 1
    for i in range(15, 0, -1):
        t[i] = ((t[i] >> 1) | ((t[i - 1] & 1) << 7)) & 0xFF
    t[0] = (t[0] >> 1) & 0xFF
    if cc:
        t[0] ^= rv
    return bytes(t)


def shift_down_last(t, rv):   # 位向低索引，进位出 t[0]，XOR 进 t[15]
    t = bytearray(t)
    cc = t[0] & 1
    for i in range(15):
        t[i] = ((t[i] >> 1) | ((t[i + 1] & 1) << 7)) & 0xFF
    t[15] = (t[15] >> 1) & 0xFF
    if cc:
        t[15] ^= rv
    return bytes(t)


tests = {}
for rv in (0x87, 0x43, 0xc3, 0x8d):
    tests['up-first-%02x' % rv] = lambda t, rv=rv: shift_up_first(t, rv)
    tests['up-last-%02x' % rv] = lambda t, rv=rv: shift_up_last(t, rv)
    tests['down-first-%02x' % rv] = lambda t, rv=rv: shift_down_first(t, rv)
    tests['down-last-%02x' % rv] = lambda t, rv=rv: shift_down_last(t, rv)

hits = []
for name, f in tests.items():
    T1 = f(T0)
    T2 = f(T1)
    p1 = bytes(a ^ b for a, b in zip(D(bytes(a ^ b for a, b in zip(ct[16:32], T1))), T1))
    p2 = bytes(a ^ b for a, b in zip(D(bytes(a ^ b for a, b in zip(ct[32:48], T2))), T2))
    ok = p1 == pt[16:32] and p2 == pt[32:48]
    print('%s: block1=%s block2=%s T1=%s' % (name, p1 == pt[16:32], p2 == pt[32:48], T1.hex()))
    if ok:
        hits.append(name)
print('HITS:', hits)
