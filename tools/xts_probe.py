#!/usr/bin/env python3
# 定量解剖 pycryptodome XTS 的每块 tweak 约定。
# 已知: unit0 (0x200B, tweak=全零) 的 pt(dec.bin) 与 ct(enc.bin)，data_key/tweak_key。
# 对块 j: ct_j = ENC(pt_j ^ T_j) ^ T_j  →  对候选 T_j 约定算 ENC(pt_j^T_j)^T_j 比对。
import struct
from Crypto.Cipher import AES

hk = bytes.fromhex('aeaab1ca08adf9bef12991f369e3c567d6881e4e4a6a47a51f6e4877062d542d')
dk, tk = hk[:16], hk[16:]
enc = open('Temp/xts_enc.bin', 'rb').read()
dec = open('Temp/xts_dec.bin', 'rb').read()
E = lambda b: AES.new(dk, AES.MODE_ECB).encrypt(b)

# T_0 = ENC(tk, 00..00)
T0 = AES.new(tk, AES.MODE_ECB).encrypt(b'\0' * 16)

def mult_be(t):  # BE: b[0]=MSB, shift left
    t = bytearray(t)
    c = t[0] & 0x80
    for i in range(15, 0, -1):
        t[i] = ((t[i] << 1) | (t[i - 1] >> 7)) & 0xFF
    t[0] = (t[0] << 1) & 0xFF
    if c:
        t[15] ^= 0x87
    return bytes(t)

def mult_le(t):  # LE: b[0]=LSB, carry 0→15
    t = bytearray(t)
    c = 0
    for i in range(16):
        nc = t[i] & 0x80
        t[i] = ((t[i] << 1) | c) & 0xFF
        c = nc
    if c:
        t[0] ^= 0x87
    return bytes(t)

print('T0 =', T0.hex())
for j in range(1, 8):
    pt = dec[j * 16:(j + 1) * 16]
    ct = enc[j * 16:(j + 1) * 16]
    # 反解: 遍历候选 —— 直接解方程 ENC(pt^T)=ct^T 需要 T 已知；改为验证候选。
    # 用恒等式: pt ^ ct = ENC(pt ^ T) ^ T  →  T 同时出现在两侧，无闭式。
    # 改用加密方向验证: 对候选 T_j 算 ENC(pt_j^T_j)^T_j 是否 == ct_j
    cands = {}
    t = T0
    for m in range(j):
        t = mult_be(t)
    cands['be' * j] = t
    t = T0
    for m in range(j):
        t = mult_le(t)
    cands['le' * j] = t
    # 还有一种: tweak 直接当 BE128 计数器 (T_j = ENC(tk, BE128(j)))
    cands['ctr'] = AES.new(tk, AES.MODE_ECB).encrypt(struct.pack('>QQ', 0, j))
    cands['ctr16'] = AES.new(tk, AES.MODE_ECB).encrypt(struct.pack('>16s', bytes([j])))
    for name, t in cands.items():
        got = (E(bytes(a ^ b for a, b in zip(pt, t))))
        got = bytes(a ^ b for a, b in zip(got, t))
        if got == ct:
            print(f'块{j}: 约定 {name} 命中  T_j={t.hex()}')
            break
    else:
        print(f'块{j}: 无候选命中 (试过 {list(cands)})')
