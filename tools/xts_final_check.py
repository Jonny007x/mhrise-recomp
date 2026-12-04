#!/usr/bin/env python3
# 用已证明正确的严格复刻模型回验 IEEE 官方向量（非零 tweak）。
from Crypto.Cipher import AES

key = bytes.fromhex('1111111111111111111111111111111122222222222222222222222222222222')
tweak = bytes.fromhex('33333333330000000000000000000000')
pt = bytes.fromhex('44' * 32)
ct = bytes.fromhex('c454185e6a16936e39334038acef838bfb186fff7480adc4289382ecd6d394f0')

dk, tk = key[:16], key[16:]
E = lambda b: AES.new(dk, AES.MODE_ECB).encrypt(b)
D = lambda b: AES.new(dk, AES.MODE_ECB).decrypt(b)

enc_tweak = AES.new(tk, AES.MODE_ECB).encrypt(tweak)
lo = int.from_bytes(enc_tweak[0:8], 'little')
hi = int.from_bytes(enc_tweak[8:16], 'little')

out = bytearray()
for blk in range(2):
    T = lo.to_bytes(8, 'little') + hi.to_bytes(8, 'little')
    x = bytes(a ^ b for a, b in zip(ct[blk * 16:(blk + 1) * 16], T))
    y = D(x)
    out += bytes(a ^ b for a, b in zip(y, T))
    carry = hi >> 63
    hi = ((hi << 1) | (lo >> 63)) & 0xFFFFFFFFFFFFFFFF
    lo = ((lo << 1) ^ (0x87 & (0 - carry))) & 0xFFFFFFFFFFFFFFFF

print('解密一致:', bytes(out) == pt)
# 再对拍 NCA unit0 数据
hk = bytes.fromhex('aeaab1ca08adf9bef12991f369e3c567d6881e4e4a6a47a51f6e4877062d542d')
hd, ht = hk[:16], hk[16:]
enc = open('Temp/xts_enc.bin', 'rb').read()
dec = open('Temp/xts_dec.bin', 'rb').read()
ok = True
for unit in range(2):
    et = AES.new(ht, AES.MODE_ECB).encrypt((unit).to_bytes(16, 'little'))
    lo = int.from_bytes(et[0:8], 'little')
    hi = int.from_bytes(et[8:16], 'little')
    for blk in range(16):
        off = unit * 0x200 + blk * 16
        T = lo.to_bytes(8, 'little') + hi.to_bytes(8, 'little')
        x = bytes(a ^ b for a, b in zip(enc[off:off + 16], T))
        y = AES.new(hd, AES.MODE_ECB).decrypt(x)
        if bytes(a ^ b for a, b in zip(y, T)) != dec[off:off + 16]:
            ok = False
            print('unit%d block%d 不匹配' % (unit, blk))
            break
        carry = hi >> 63
        hi = ((hi << 1) | (lo >> 63)) & 0xFFFFFFFFFFFFFFFF
        lo = ((lo << 1) ^ (0x87 & (0 - carry))) & 0xFFFFFFFFFFFFFFFF
print('NCA 头 0x400 (LE tweak + LE 乘法):', ok)
