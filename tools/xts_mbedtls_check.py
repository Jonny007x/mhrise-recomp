#!/usr/bin/env python3
# 验证 12-01 已匹配的 gfmul_mbedtls 变体在 IEEE 1619 官方向量 + 本地 pycryptodome 上的一致性。
from Crypto.Cipher import AES


def gfmul_mbedtls(t):
    tmp = (t[15] >> 7) & 1
    dst = bytearray(16)
    for i in range(15):
        dst[i] = ((t[i] << 1) | (t[i + 1] >> 7)) & 0xFF
    dst[15] = ((t[15] << 1) & 0xFF) ^ (0x87 if tmp else 0)
    return bytes(dst)


key = bytes.fromhex('1111111111111111111111111111111122222222222222222222222222222222')
tweak = bytes.fromhex('33333333330000000000000000000000')
pt = bytes.fromhex('44' * 32)
ct = bytes.fromhex('c454185e6a16936e39334038acef838bfb186fff7480adc4289382ecd6d394f0')
dk, tk = key[:16], key[16:]
D = lambda b: AES.new(dk, AES.MODE_ECB).decrypt(b)
T0 = AES.new(tk, AES.MODE_ECB).encrypt(tweak)

T1 = gfmul_mbedtls(T0)
p1 = bytes(a ^ b for a, b in zip(D(bytes(a ^ b for a, b in zip(ct[16:32], T1))), T1))
print('官方向量块1 (gfmul_mbedtls):', p1 == pt[16:32], 'T1 =', T1.hex())

# 本地 NCA unit0 数据交叉验证
hk = bytes.fromhex('aeaab1ca08adf9bef12991f369e3c567d6881e4e4a6a47a51f6e4877062d542d')
enc = open('Temp/xts_enc.bin', 'rb').read()
dec = open('Temp/xts_dec.bin', 'rb').read()
hd, ht = hk[:16], hk[16:]
T0n = AES.new(ht, AES.MODE_ECB).encrypt(bytes(16))
ok_all = True
for j in range(1, 32):
    Tj = T0n
    for _ in range(j):
        Tj = gfmul_mbedtls(Tj)
    p = bytes(a ^ b for a, b in zip(AES.new(hd, AES.MODE_ECB).decrypt(bytes(a ^ b for a, b in zip(enc[j * 16:(j + 1) * 16], Tj))), Tj))
    if p != dec[j * 16:(j + 1) * 16]:
        ok_all = False
        print('NCA unit0 块%d 不匹配' % j)
        break
print('NCA unit0 全部 32 块 (gfmul_mbedtls):', ok_all)
