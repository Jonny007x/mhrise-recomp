#!/usr/bin/env python3
"""以已知 ProgID (0x0100559011740000) 作为成功判据，穷举 XTS 参数。"""
from Crypto.Cipher import AES

KEYS = r"H:/nsz_tool/hb.keys"
PROGID_LE = (0x0100559011740000).to_bytes(8, "little")
PROGID_BE = (0x0100559011740000).to_bytes(8, "big")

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

def xts_dec(key, data, unit, ss, swap=False):
    k1, k2 = (key[16:32], key[:16]) if swap else (key[:16], key[16:32])
    dec, enc = AES.new(k1, AES.MODE_ECB), AES.new(k2, AES.MODE_ECB)
    out = bytearray()
    for s in range(len(data) // unit):
        seg = data[s*unit:(s+1)*unit]
        T = enc.encrypt((ss + s).to_bytes(16, "little"))
        for j in range(0, len(seg), 16):
            blk = seg[j:j+16]
            p = dec.decrypt(bytes(a ^ b for a, b in zip(blk, T)))
            out += bytes(a ^ b for a, b in zip(p, T))
            T = gf_alpha(T)
    return bytes(out)

hk = load_key("header_key")
with open(r"H:/nsz_tool/patch_prog.nca", "rb") as f:
    raw = f.read(0xC00)

found = False
for swap in (False, True):
    for off, ln in [(0x000, 0x400), (0x200, 0x200), (0x000, 0x200), (0x100, 0x300), (0x000, 0xC00), (0x400, 0x800)]:
        for unit in (0x200, 0x400, 0x1000):
            for ss in (0, 1, 2):
                try:
                    d = xts_dec(hk, raw[off:off+ln], unit, ss, swap)
                except Exception:
                    continue
                hits = []
                for name, pat in (("progid_LE", PROGID_LE), ("progid_BE", PROGID_BE), ("NCA3", b"NCA3")):
                    p = d.find(pat)
                    if p >= 0:
                        hits.append(f"{name}@0x{off+p:x}")
                if hits:
                    print(f"swap={swap} off=0x{off:x} len=0x{ln:x} unit=0x{unit:x} ss={ss} -> {' '.join(hits)}")
                    found = True
print("完成，命中" if found else "全部无命中")
