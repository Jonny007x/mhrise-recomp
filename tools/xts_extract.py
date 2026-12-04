#!/usr/bin/env python3
# 直接提取 pycryptodome XTS 每块实际用的 T：C_j = ENC(P_j ^ T_j) ^ T_j
#   → 若 P_j 全部相同，则 ENC 相同 → T_j = C_j ^ ENC(P)。
from Crypto.Cipher import AES

key = bytes.fromhex('1111111111111111111111111111111122222222222222222222222222222222')
tweak = bytes.fromhex('33333333330000000000000000000000')
pt = bytes.fromhex('44' * 32)
ct = bytes.fromhex('c454185e6a16936e39334038acef838bfb186fff7480adc4289382ecd6d394f0')
dk, tk = key[:16], key[16:]
E = lambda b: AES.new(dk, AES.MODE_ECB).encrypt(b)

q = E(pt[:16])  # P 全为 0x44 → 每块 ENC 相同
T0 = AES.new(tk, AES.MODE_ECB).encrypt(tweak)
print('T0(公式)   =', T0.hex())
print('T0(提取)   =', bytes(a ^ b for a, b in zip(ct[:16], q)).hex())
T1 = bytes(a ^ b for a, b in zip(ct[16:32], q))
print('T1(提取)   =', T1.hex())
# 对照各候选
def mul(t, direction, rv, redpos):
    t = bytearray(t)
    if direction == 'up':
        cc = 0
        for i in range(16):
            nc = t[i] & 0x80
            t[i] = ((t[i] << 1) | cc) & 0xFF
            cc = nc
        if cc:
            t[0 if redpos == 'first' else 15] ^= rv
    else:
        cc = t[0] & 0x80
        for i in range(15, 0, -1):
            t[i] = ((t[i] << 1) | (t[i - 1] >> 7)) & 0xFF
        t[0] = (t[0] << 1) & 0xFF
        if cc:
            t[15] ^= rv
        # down 未实现完整，先看 up
    return bytes(t)

for d in ('up', 'down'):
    pass
# 手工算 α·T0 两种位序
up = mul(T0, 'up', 0x87, 'first')
print('α·T0 (LE up, 0x87@first) =', up.hex(), up == T1)

# 直接 diff T1 与 T0 看位移动向
print('T0 =', T0.hex())
print('T1 =', T1.hex())
b0, b1 = bytearray(T0), bytearray(T1)
for i in range(16):
    print('byte%02d: %02x -> %02x  %s' % (i, b0[i], b1[i], bin(b0[i]).rjust(10, '0')[:0]))
