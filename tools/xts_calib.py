#!/usr/bin/env python3
"""校准 NCA header 的 XTS 参数：加密起始偏移、sector 起始编号、unit 大小。"""
from Crypto.Cipher import AES

KEYS = r"H:/nsz_tool/hb.keys"

def load_key(name):
    for line in open(KEYS, "r", errors="ignore"):
        if "=" in line:
            k, v = line.split("=", 1)
            if k.strip() == name:
                return bytes.fromhex(v.strip().replace(" ", ""))
    return None

def gf_alpha(t):
    t = bytearray(t)
    carry = t[15] & 0x80
    v = (int.from_bytes(t, "little") << 1) & ((1 << 128) - 1)
    out = bytearray(v.to_bytes(16, "little"))
    if carry:
        out[0] ^= 0x87
    return bytes(out)

def xts_dec(key, data, sector_size, start_sector):
    k1, k2 = key[:16], key[16:32]
    dec, enc = AES.new(k1, AES.MODE_ECB), AES.new(k2, AES.MODE_ECB)
    out = bytearray()
    nsec = len(data) // sector_size
    for s in range(nsec):
        unit = data[s*sector_size:(s+1)*sector_size]
        T = enc.encrypt((start_sector + s).to_bytes(16, "little"))
        for j in range(0, len(unit), 16):
            blk = unit[j:j+16]
            pp = bytes(a ^ b for a, b in zip(blk, T))
            p = dec.decrypt(pp)
            out += bytes(a ^ b for a, b in zip(p, T))
            T = gf_alpha(T)
    return bytes(out)

hk = load_key("header_key")
with open(r"H:/nsz_tool/patch_prog.nca", "rb") as f:
    raw = f.read(0x600)

# 方案矩阵：(加密区起点, 长度, unit, 起始 sector)
cases = [
    (0x200, 0x200, 0x200, 0),
    (0x000, 0x400, 0x200, 0),
    (0x200, 0x200, 0x200, 1),
    (0x100, 0x300, 0x200, 0),
    (0x200, 0x200, 0x400, 0),
    (0x400, 0x200, 0x200, 0),
    (0x400, 0x200, 0x200, 2),
]
for off, ln, unit, ss in cases:
    d = xts_dec(hk, raw[off:off+ln], unit, ss)
    tags = []
    for m in (b"NCA3", b"NCA2", b"NCA0"):
        p = d.find(m)
        if p >= 0:
            tags.append(f"{m.decode()}@0x{off+p:x}")
    print(f"off=0x{off:03x} len=0x{ln:03x} unit=0x{unit:03x} sec={ss} -> {d[:16].hex()} {' '.join(tags) if tags else ''}")
