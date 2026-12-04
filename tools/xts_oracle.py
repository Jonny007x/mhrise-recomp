#!/usr/bin/env python3
# Oracle 实验：pycryptodome 加密全零明文 → C_j = ENC(T_j) ^ T_j。
# 对候选演化函数 F：T_j = F^j(T0)，验证 ENC(T_j) ^ T_j == C_j。命中即破译。
from Crypto.Cipher import AES

dk = bytes(range(16))
tk = bytes(range(16, 32))
tweak = bytes(16)  # 全零 tweak → T0 = ENC(tk, 0) = AES 零密钥零块著名值
pt = bytes(32)
ref = AES.new(dk + tk, AES.MODE_XTS, tweak=tweak).encrypt(pt)
E = lambda b: AES.new(dk, AES.MODE_ECB).encrypt(b)
T0 = E(bytes(16))
print('T0 =', T0.hex(), '(应为 66e94bd4ef8a2c3b884cfa59cac34fba)')
print('C1 =', ref[16:32].hex())

R1 = ref[16:32]

def test(T1, tag):
    if bytes(a ^ b for a, b in zip(E(T1), T1)) == R1:
        print('★命中:', tag, 'T1 =', T1.hex())
        return True
    return False

def le2int(t):
    return int.from_bytes(t, 'little')

def int2le(v):
    return (v & ((1 << 128) - 1)).to_bytes(16, 'little')

def int2be(v):
    return (v & ((1 << 128) - 1)).to_bytes(16, 'big')

hits = 0
# 族A: LE 整数域乘 α（标准 IEEE）
v = le2int(T0)
T1 = int2le(v << 1)
hits += test(T1, 'LE shl1')
T1 = int2le((v << 1) ^ 0x87)
hits += test(T1, 'LE shl1 xor87@LSB')
# 族B: BE 整数域
vb = int.from_bytes(T0, 'big')
T1 = int2be((vb << 1) & ((1 << 128) - 1))
hits += test(T1, 'BE shl1')
T1 = int2be(((vb << 1) & ((1 << 128) - 1)) ^ 0x87)
hits += test(T1, 'BE shl1 xor87')
# 族C: mbedtls 字节版（位向低索引，carry 取 t[15] XOR 回 t[15]）
def gfmul_mbedtls(t):
    tmp = (t[15] >> 7) & 1
    dst = bytearray(16)
    for i in range(15):
        dst[i] = ((t[i] << 1) | (t[i + 1] >> 7)) & 0xFF
    dst[15] = ((t[15] << 1) & 0xFF) ^ (0x87 if tmp else 0)
    return bytes(dst)
hits += test(gfmul_mbedtls(T0), 'mbedtls字节版')
# 族D: 反向位移（右移）
t = bytearray(T0)
cc = t[0] & 1
for i in range(15):
    t[i] = ((t[i] >> 1) | ((t[i + 1] & 1) << 7)) & 0xFF
t[15] = (t[15] >> 1) & 0xFF
if cc:
    t[15] ^= 0x87
hits += test(bytes(t), '右移 carry t[0] xor@t[15]')
t = bytearray(T0)
cc = t[15] & 1
for i in range(15, 0, -1):
    t[i] = ((t[i] >> 1) | ((t[i - 1] & 1) << 7)) & 0xFF
t[0] = (t[0] >> 1) & 0xFF
if cc:
    t[0] ^= 0x87
hits += test(bytes(t), '右移 carry t[15] xor@t[0]')
# 族E: T1 = ENC(tk, X) 族 —— X = α·tweak_raw / counter
for name, X in [('enc(BE128(1))', (1).to_bytes(16, 'big')),
                ('enc(LE128(1))', (1).to_bytes(16, 'little')),
                ('enc(tweak shl LE)', int2le(le2int(tweak) << 1))]:
    hits += test(E(X), '族E ' + name)
# 族F: 常量 T
hits += test(T0, '常量T0')
print('命中数:', hits)
