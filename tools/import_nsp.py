#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
import_nsp.py — NSP→部署结构 参考实现（C++ 移植蓝图）
========================================================
输入: 本体 NSP [更新 NSP] [DLC NSP...]
输出: {romfs/, exefs/, aoc/<tid>/re_dlc_000.pak}

全部公式均有权威来源（hactool 源码逐行号 / switchbrew / 本项目实测锚点），见各节注释。
C++ 移植映射：
  §1 AES     → runtime/src/importer/crypto.cpp（ECB 核 + CTR/XTS 组合）
  §2 keys    → runtime/src/importer/keys.cpp
  §3 PFS0    → runtime/src/importer/pfs0.cpp（NSP 与 ExeFS 共用）
  §4 NCA     → runtime/src/importer/nca.cpp
  §5 BKTR    → runtime/src/importer/bktr.cpp
  §6 RomFS   → runtime/src/importer/romfs.cpp
  §7 ExeFS   → loader/nso.cpp 已有 NSO 解析，仅补 LZ4 解压
  §8 CNMT    → runtime/src/importer/cnmt.cpp
  §9 pipeline→ runtime/src/importer/importer.cpp + JNI
"""
import struct, sys, os, io, re, bisect
from Crypto.Cipher import AES

u16 = lambda b, o: struct.unpack_from('<H', b, o)[0]
u32 = lambda b, o: struct.unpack_from('<I', b, o)[0]
u48 = lambda b, o: struct.unpack_from('<Q', b, o)[0] & 0xFFFFFFFFFFFF
u64 = lambda b, o: struct.unpack_from('<Q', b, o)[0]

# =====================================================================
# §1 AES 核心（C++: crypto.cpp — AES-128 ECB 查表核 + 模式组合）
#   - XTS: IEEE 1619，tweak=16B BE 数据单元号（NCA 头 0x200 单元）
#   - CTR: counter 初值 16B，每块 BE128+1
# =====================================================================
def aes_ecb_decrypt(key, data): return AES.new(key, AES.MODE_ECB).decrypt(data)
def aes_ecb_encrypt(key, data): return AES.new(key, AES.MODE_ECB).encrypt(data)

def aes_ctr_decrypt(key, iv, data):
    base = int.from_bytes(iv, 'big')
    ecb = AES.new(key, AES.MODE_ECB)
    out = bytearray()
    for i in range(0, len(data), 16):
        ks = ecb.encrypt(((base + i // 16) % (1 << 128)).to_bytes(16, 'big'))
        out += bytes(a ^ b for a, b in zip(data[i:i + 16], ks))
    return bytes(out)

def aes_xts_decrypt(key32, sector, data):
    """key32 = 32B (data_key||tweak_key)，sector = 数据单元号"""
    out = bytearray()
    for i in range(0, len(data), 0x200):
        tweak = struct.pack('>QQ', 0, sector + i // 0x200)
        blk = AES.new(key32, AES.MODE_XTS, tweak=tweak)
        out += blk.decrypt(data[i:i + 0x200])
    return bytes(out)

# =====================================================================
# §2 keys（C++: keys.cpp）— prod.keys 格式 name=hex
# =====================================================================
def load_keys(path):
    K = {}
    for line in open(path, encoding='utf-8', errors='ignore'):
        if '=' in line:
            k, v = line.split('=', 1)
            try: K[k.strip()] = bytes.fromhex(v.strip())
            except: pass
    return K

FAM = {0: 'application', 1: 'ocean', 2: 'system'}

def nca_keygen(hdr):
    """hactool nca.c L424-429: crypto_type = max(crypto1, crypto2) - 1"""
    return max(hdr[0x206], hdr[0x220]) - 1

def nca_section_key(hdr, K, titlekey_enc=None):
    """返回 (section_key, rid)。
    rid=0 → key area: dk2 = ECB-dec(kaek_{fam}_{keygen}, EKA[2]@0x320)
    rid≠0 → titlekey: key = ECB-dec(titlekek_{keygen}, tik[0x180])
      titlekek 索引 = NCA keygen（实测锚点 2026-12-03：rid 尾 0x0B 实用 titlekek_0a）"""
    rid = hdr[0x230:0x240]
    kg = nca_keygen(hdr)
    if not any(rid):
        fam = FAM[hdr[0x207]] if hdr[0x207] < 3 else 'application'
        kaek = K['key_area_key_%s_%02x' % (fam, kg)]
        return AES.new(kaek, AES.MODE_ECB).decrypt(hdr[0x320:0x330]), rid
    return AES.new(K['titlekek_%02x' % kg], AES.MODE_ECB).decrypt(titlekey_enc), rid

# =====================================================================
# §3 PFS0（C++: pfs0.cpp）— NSP 与 ExeFS 共用
#   头: magic,count,strtab_size u32；entry 0x18: off,size u64 + name_off u32
#   数据偏移相对头结束处（实测锚点）
# =====================================================================
def pfs0_parse(data):
    if data[:4] != b'PFS0':
        raise ValueError('PFS0 magic')
    n = u32(data, 4); stab = u32(data, 8)
    base = 0x10 + 0x18 * n + stab
    out = []
    for i in range(n):
        e = 0x10 + i * 0x18
        off = base + u64(data, e); size = u64(data, e + 8)
        name = data[0x10 + 0x18 * n + u32(data, e + 0x10):].split(b'\x00')[0].decode('utf-8', 'replace')
        out.append((name, off, size))
    return out

def pfs0_read(f):
    """流式读 PFS0 头表（先读 0x10 头，再按 count+strtab 读全表）"""
    hdr = f_read(f, 0, 0x10)
    if hdr[:4] != b'PFS0':
        raise ValueError('PFS0 magic')
    n = u32(hdr, 4); stab = u32(hdr, 8)
    return pfs0_parse(f_read(f, 0, 0x10 + 0x18 * n + stab))

# =====================================================================
# §4 NCA（C++: nca.cpp）
#   头 XTS 解密 0xC00；FsHeader 0x200/个 @0x400；FsEntry@0x240 (start/end media)
#   section 布局字段（FsHeader 内，实测+hactool 双重吻合）：
#     +0x8 superblock；+0x140 section_ctr(8B)
#     PFS0 类: BlockSize@+0x28 HashTableSize@+0x38 PFS0off@+0x40
#     IVFC 类: level 描述符@+0x18 stride 0x18
# =====================================================================
class Nca:
    def __init__(self, f, offset, size, K, tiks=None):
        """tiks: {rightsId_hex: titlekey_enc_16B}（NSP 内 .tik，文件名=rightsId.hex()）"""
        self.f = f; self.base = offset; self.size = size; self.K = K
        hdr = aes_xts_decrypt(K['header_key'], 0, f_read(f, offset, 0xC00))
        if hdr[0x200:0x204] != b'NCA3':
            raise ValueError('NCA3 magic @%#x' % offset)
        self.hdr = hdr
        self.tid = u64(hdr, 0x210)
        self.kg = nca_keygen(hdr)
        self.rid = hdr[0x230:0x240]
        tk_enc = tiks.get(self.rid.hex()) if tiks else None
        self.key, _ = nca_section_key(hdr, K, tk_enc)
        self.sections = []
        for si in range(4):
            fh = hdr[0x400 + si * 0x200: 0x400 + (si + 1) * 0x200]
            if u16(fh, 0) != 2: continue
            st = u32(hdr, 0x240 + si * 0x10) * 0x200
            en = u32(hdr, 0x244 + si * 0x10) * 0x200
            self.sections.append(dict(
                idx=si, fh=fh, start=st, size=en - st,
                enc=fh[4], fs_type=fh[2], sc=fh[0x140:0x148]))
        self._bktr = {}

    def sec_read_raw(self, st, off, n):
        self.f.seek(self.base + st + off)
        return self.f.read(n)

    def sec_read_ctr(self, sec, off, n):
        """普通 CTR section 读（nca.c nca_update_ctr: iv=sc_rev||BE64((sec_abs+off)>>4)）"""
        st = sec['start']
        iv = sec['sc'][::-1] + struct.pack('>Q', (st + off) >> 4)
        return aes_ctr_decrypt(self.key, iv, self.sec_read_raw(st, off, n))

    # ---------- PFS0 section（CNMT/exefs）----------
    def read_pfs0(self, sec):
        hts = u32(sec['fh'], 0x38)          # 哈希表在前
        pfsoff = u32(sec['fh'], 0x40)
        sz = u32(sec['fh'], 0x48)
        if sec['enc'] == 1:                 # 明文（logo）
            raw = self.sec_read_raw(sec['start'], pfsoff, sz)
        else:
            raw = self.sec_read_ctr(sec, pfsoff, sz)
        return pfs0_parse(raw), raw

    # ---------- RomFS section（普通 IVFC）----------
    def romfs_levels(self, sec):
        """FsHeader+0x18 stride 0x18 ×6；卷头@levels[5].logical_offset（nca.c L1070）"""
        return [(u64(sec['fh'], 0x18 + i * 0x18), u64(sec['fh'], 0x20 + i * 0x18)) for i in range(6)]

    def read_romfs_header(self, sec):
        vo = self.romfs_levels(sec)[5][0]
        return self.sec_read_ctr(sec, vo, 0x50), vo

    # ---------- BKTR section（更新包 romfs）----------
    def bktr_init(self, sec):
        fh = sec['fh']
        assert u32(fh, 8) == 0x43465649 and u32(fh, 0x110) == 0x52544B42 and u32(fh, 0x130) == 0x52544B42
        rel = dict(off=u64(fh, 0x100), size=u64(fh, 0x108))
        sub = dict(off=u64(fh, 0x120), size=u64(fh, 0x128))
        assert rel['off'] + rel['size'] == sub['off'] and sub['off'] + sub['size'] == sec['size']
        reloc_raw = self.sec_read_ctr(sec, rel['off'], rel['size'])
        subsec_raw = self.sec_read_ctr(sec, sub['off'], sub['size'])
        def buckets(raw, stride, fields):
            nb = u32(raw, 4); out = []
            for bi in range(nb):
                b = 0x4000 + bi * 0x4000
                ne = u32(raw, b + 4)
                out += [tuple(fields(raw, b + 0x10 + ei * stride)) for ei in range(ne)]
            return out
        # bktr.h: reloc entry 0x14 (virt,phys,is_patch) / subsec entry 0x10 (offset,ctr_val@0xC)
        self._bktr[sec['idx']] = dict(
            rel=buckets(reloc_raw, 0x14, lambda r, o: (u64(r, o), u64(r, o + 8), u32(r, o + 0x10))),
            sub=buckets(subsec_raw, 0x10, lambda r, o: (u64(r, o), u32(r, o + 0xC))),
            rel_off=rel['off'])
        self._bktr[sec['idx']]['rel_offs'] = [e[0] for e in self._bktr[sec['idx']]['rel']]
        self._bktr[sec['idx']]['sub_offs'] = [e[0] for e in self._bktr[sec['idx']]['sub']]
        self._bktr[sec['idx']]['levels'] = self.romfs_levels(sec)

    def _find_le(self, entries, off):
        lo, hi, ans = 0, len(entries) - 1, 0
        while lo <= hi:
            m = (lo + hi) // 2
            if entries[m][0] <= off: ans = m; lo = m + 1
            else: hi = m - 1
        return entries[ans]

    def bktr_read(self, sec, virt, n):
        """BKTR 虚拟读。is_patch=1 → patch 物理区 + subsection counter；
        is_patch=0 → base NCA 自己的 romfs section（nca.c L232-240）
        每次迭代在 reloc 条目边界与 subsection 边界处截断（2026-12-04 修复：
        之前 0x10000 块跨界时整块沿用起点的映射/ctr_val → patch 区损坏）"""
        b = self._bktr[sec['idx']]
        out = bytearray()
        while n > 0:
            ri = bisect.bisect_right(b['rel_offs'], virt) - 1
            rv, rp, ip = b['rel'][ri]
            next_rv = b['rel'][ri + 1][0] if ri + 1 < len(b['rel']) else None
            phys = rp + (virt - rv)
            aligned = phys & ~0xF; r = phys - aligned
            want = min(0x10000, n + r)
            if next_rv is not None:
                want = min(want, next_rv - virt)          # 不跨 reloc 条目
            if ip == 0:
                # base 数据：base 的 key/sc/section 起点（base 须为同 title 本体 program NCA）
                iv = self.base_sc[::-1] + struct.pack('>Q', (self.base_st + aligned) >> 4)
                data = base_read(self, self.base_st + aligned, want)
                pt = aes_ctr_decrypt(self.base_key, iv, data)[r:]
            else:
                si = bisect.bisect_right(b['sub_offs'], phys) - 1
                _, cval = b['sub'][si]
                sub_end = b['sub'][si + 1][0] if si + 1 < len(b['sub']) else None
                if sub_end is not None:
                    want = min(want, sub_end - aligned)   # 不跨 subsection（ctr_val 会变）
                if phys >= b['rel_off']:
                    # 表区伪条目 → 普通 CTR
                    iv = sec['sc'][::-1] + struct.pack('>Q', (sec['start'] + aligned) >> 4)
                else:
                    # 标准 Nintendo BKTR（ctr_val 在 subsec entry @0xC，实测一加13 真机数据验证）
                    iv = sec['sc'][::-1][0:4] + struct.pack('>I', cval) + struct.pack('>Q', (sec['start'] + aligned) >> 4)
                pt = aes_ctr_decrypt(self.key, iv, self.sec_read_raw(sec['start'], aligned, want))[r:]
            take = min(n, len(pt))
            out += pt[:take]
            virt += take; n -= take
        return bytes(out)

    def romfs_files(self, sec, merge_base=None):
        """解析 RomFS 卷（普通 IVFC 或 BKTR 合并视图），返回 [(path, virt_off, size)]
        表区在卷尾（BKTR 特征）；offset 相对卷头；文件数据 = 卷头+data_off+off"""
        if sec['enc'] == 4:
            if sec['idx'] not in self._bktr: self.bktr_init(sec)
            if merge_base is not None:
                self.base_st, self.base_sc, self.base_key = merge_base
            lvl = self._bktr[sec['idx']]['levels']
            rread = lambda vo, n: self.bktr_read(sec, vo, n)
        else:
            lvl = self.romfs_levels(sec)
            rread = lambda vo, n: self.sec_read_ctr(sec, vo, n)
        ro = lvl[5][0]
        rh = rread(ro, 0x50)
        assert u64(rh, 0) == 0x50, 'romfs header_size'
        data_off = u64(rh, 0x48)
        dmo, dms, fmo, fms = (u64(rh, 0x18), u64(rh, 0x20), u64(rh, 0x38), u64(rh, 0x40))
        dirs = rread(ro + dmo, dms)
        files = rread(ro + fmo, fms)

        def name_at(raw, off, is_dir):
            ns_off, nm_off = (0x14, 0x18) if is_dir else (0x1C, 0x20)
            ns = u32(raw, off + ns_off)
            return raw[off + nm_off: off + nm_off + ns].decode('utf-8', 'replace') if 0 < ns < 0x300 else ''

        out = []
        def walk_dir(doff, path):
            while doff != 0xFFFFFFFF and doff < len(dirs):
                full = path + '/' + name_at(dirs, doff, True)
                child = u32(dirs, doff + 8)
                if child != 0xFFFFFFFF: walk_dir(child, full)
                fn = u32(dirs, doff + 0xC)
                while fn != 0xFFFFFFFF and fn < len(files):
                    fo = u64(files, fn + 8); fs = u64(files, fn + 0x10)
                    nm = name_at(files, fn, False)
                    out.append(((full + '/' + nm).lstrip('/') or nm, fo, fs))
                    fn = u32(files, fn + 4)
                doff = u32(dirs, doff + 4)
        walk_dir(0, '')
        return dict(root_vo=ro, data_off=data_off, files=out, read=rread)

# base 文件读取辅助（C++ 端：直接 open 第二个文件）
def base_read(nca, abs_off, n):
    # abs_off 相对 base NCA 起点；base NCA 若嵌在 NSP 内需加上其宿主偏移
    nca.f.seek(getattr(nca, 'base_nca_off', 0) + abs_off)
    return nca.f.read(n)

def f_read(f, off, n):
    f.seek(off); return f.read(n)

# =====================================================================
# §8 CNMT（C++: cnmt.cpp）— switchbrew CNMT 权威布局
#   header 0x20: Id u64@0 Type u8@0xC ContentCount u16@0x10
#   PackagedContentInfo 0x38: Hash32+Id16+Size6+Type u8@0x36
#   ContentMetaType: 0x80=Application 0x81=Patch 0x82=AddOnContent
#   ContentType: 0=Program 1=Meta 2=Control 4=Data
# =====================================================================
CNMT_TYPE = {0x80: 'application', 0x81: 'patch', 0x82: 'addon'}
NCA_CTYPE = {0: 'program', 1: 'meta', 2: 'control', 3: 'manual', 4: 'data', 5: 'legal'}

def parse_cnmt(cdata):
    tid = u64(cdata, 0)
    ver = u32(cdata, 8)
    mt = cdata[0xC]
    n = u16(cdata, 0x10)
    ext = u16(cdata, 0xE)              # ExtendedHeaderSize（patch 类含 ApplicationId 等）
    entries = []
    for i in range(n):
        e = 0x20 + ext + i * 0x38      # entries 跟在 extended header 之后
        cid = cdata[e + 0x20:e + 0x30].hex()
        size = u48(cdata, e + 0x30)
        # type 字节不可信（SAK 重建 NSP 实测为垃圾值）；权威分类用 NCA 头 0x205（hactool nca.h 枚举）
        entries.append(dict(cid=cid, size=size))
    return dict(tid=tid, version=ver, meta_type=CNMT_TYPE.get(mt, hex(mt)),
                app_id=u64(cdata, 0x20) if mt == 0x81 else tid,  # patch ext header @0x20 = ApplicationId
                entries=entries)

def extract_cnmt(nsp, K):
    """从 NSP 里解出 cnmt.cnmt 内容"""
    f = open(nsp, 'rb')
    entries = pfs0_read(f)
    for name, off, size in entries:
        if name.endswith('.cnmt.nca'):
            nca_off, nca_size = off, size
    assert nca_off is not None, 'NSP 中无 cnmt.nca'
    nca = Nca(f, nca_off, nca_size, K)
    sec = [s for s in nca.sections if s['fs_type'] == 1][0]
    files, raw = nca.read_pfs0(sec)
    for name, off, size in files:
        if name.endswith('.cnmt'):
            cdata = raw[off:off + size]
            f.close()
            return parse_cnmt(cdata)
    f.close()
    raise ValueError('cnmt.cnmt 未找到')

# =====================================================================
# §7 ExeFS → NSO（loader/nso.cpp 已有解析；此处补 LZ4 解压验证）
#   nso.h: flags@0xC bit0-2=段压缩, build_id@0x40(0x20), compressed_sizes@0x60
# =====================================================================
# 日版 16.0.1 main 的 build ID（JP_PORT.md L35 方法实测：main NSO 0x40-0x53；
# WW 版 55d50ca1... 与日版不同，勿混用）
NSO_BUILD_ID = '92df51d37268a38cb6ddb55d01aca7c02ae5a587'

def decompress_nso(data):
    import lz4.block
    magic, flags = u32(data, 0), u32(data, 0xC)
    assert data[:4] == b'NSO0', 'NSO0 magic'
    build_id = data[0x40:0x60].hex().rstrip('0')  # 20B build ID + 零填充
    out = bytearray(data[:0x100])
    for seg in range(3):
        # nso0_segment_t (0x10B): file_off@0 dst_off@4 decomp_size@8
        fo, ds = u32(data, 0x10 + seg * 0x10), u32(data, 0x18 + seg * 0x10)
        csz_off = 0x60 + seg * 4
        if (flags >> seg) & 1:
            csz = u32(data, csz_off)
            comp = data[fo:fo + csz]
            dec = lz4.block.decompress(comp, uncompressed_size=ds)
        else:
            dec = data[fo:fo + ds]
        out += dec
    return bytes(out), build_id

def extract_exefs(nca, sec, outdir):
    files, raw = nca.read_pfs0(sec)
    names = [f[0] for f in files]
    print('  ExeFS 文件: %s' % names)
    for name, off, size in files:
        blob = raw[off:off + size]
        with open(os.path.join(outdir, name), 'wb') as g:
            g.write(blob)
        if name.startswith('main.') is False or name == 'main':
            pass
    # main NSO 解压 + build ID 校验（仅验证，不覆盖 main：decompress_nso 的输出是"旧头+解压段拼接"
    # 的验证视图，不可被 loader 加载；loader 需要上面写盘的原始压缩 NSO）
    main = [f for f in files if f[0] == 'main']
    if main:
        name, off, size = main[0]
        blob = raw[off:off + size]
        dec, bid = decompress_nso(blob)
        ok = '★PASS' if bid == NSO_BUILD_ID else 'MISMATCH(期望 %s)' % NSO_BUILD_ID
        print('  main NSO: 压缩=%d 解压=%d build_id=%s %s' % (size, len(dec), bid, ok))

# =====================================================================
# §9 Pipeline（C++: importer.cpp + JNI）
# =====================================================================
def extract_romfs(nca, sec, outdir, merge_base=None, big_limit=None):
    """提取 RomFS。big_limit=测试模式: 超过该字节的文件只抽头验证不落盘"""
    info = nca.romfs_files(sec, merge_base)
    ro, data_off = info['root_vo'], info['data_off']
    total = 0; skipped = 0
    for path, off, size in info['files']:
        dst = os.path.join(outdir, path.replace('/', os.sep))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if big_limit and size > big_limit:
            head = info['read'](ro + data_off + off, 0x20)
            print('    [test] %-52s size=%#x head=%s' % (path, size, head[:8].hex()))
            skipped += size
            continue
        # 分块提取（20GB pak 级文件）
        CH = 0x1000000
        with open(dst, 'wb') as g:
            left = size
            while left > 0:
                chunk = info['read'](ro + data_off + off + (size - left), min(CH, left))
                g.write(chunk); left -= len(chunk)
        total += size
        print('    %-52s size=%#x' % (path, size))
    return total, skipped

def import_nsp2(keys_path, outdir, nsp_paths, test=False):
    """正式入口（含 ExeFS）"""
    K = load_keys(keys_path)
    os.makedirs(outdir, exist_ok=True)
    base = {}      # application: (nca, romfs_sec)
    patch = {}     # patch: dict(nca=, romfs=, exefs=)
    dlcs = []
    big = 16 * 1024 * 1024 if test else None

    handles = []
    tiks_global = {}   # 裸 tik 输入: {rid_hex: titlekey_enc}（ticket 内 0x2A0 = rightsId）
    rest = []
    for nsp_path in nsp_paths:
        if nsp_path.endswith('.tik'):
            tiks_global[f_read(open(nsp_path, 'rb'), 0x2A0, 0x10).hex()] = f_read(open(nsp_path, 'rb'), 0x180, 0x10)
        else:
            rest.append(nsp_path)
    for nsp_path in rest:
        if nsp_path.endswith('.nca'):
            # 裸 NCA 输入（本体 program NCA 等）：按 NCA 头分类
            f = open(nsp_path, 'rb')
            handles.append(f)
            nca = Nca(f, 0, os.path.getsize(nsp_path), K, tiks_global)
            ct = NCA_CTYPE.get(nca.hdr[0x205], '?')
            print('\nNCA: %s  →  tid=%016x %s enc=%s' % (os.path.basename(nsp_path), nca.tid, ct,
                  'titlekey' if any(nca.rid) else 'keyarea'))
            if ct == 'program':
                base['romfs'] = (nca, [x for x in nca.sections if x['fs_type'] == 0 and x['enc'] == 3][0])
            continue
        cm = extract_cnmt(nsp_path, K)
        print('\nNSP: %s  →  tid=%016x  %s v%d.%d.%d' %
              (os.path.basename(nsp_path), cm['tid'], cm['meta_type'],
               cm['version'] >> 16, (cm['version'] >> 8) & 0xFF, cm['version'] & 0xFF))
        f = open(nsp_path, 'rb')
        handles.append(f)
        entries = pfs0_read(f)
        nca_map = {n[:-4]: (o, s) for n, o, s in entries if n.endswith('.nca') and not n.endswith('.cnmt.nca')}
        tiks = {}
        for n, o, s in entries:
            if n.endswith('.tik'):
                tiks[n[:-4]] = f_read(f, o + 0x180, 0x10)  # tik[0x180] = 包裹态 titlekey
        tiks.update(tiks_global)  # 全局 tik 可兜底
        for e in cm['entries']:
            if e['cid'] not in nca_map: continue
            o, s = nca_map[e['cid']]
            nca = Nca(f, o, s, K, tiks)
            ct = NCA_CTYPE.get(nca.hdr[0x205], hex(nca.hdr[0x205]))  # NCA 头 0x205 = 权威 content_type
            print('    %-16s %-8s %#018x enc=%s' % (e['cid'][:16], ct, s,
                  'titlekey' if any(nca.rid) else 'keyarea'))
            if ct == 'program':
                if cm['meta_type'] == 'application':
                    base['romfs'] = (nca, [x for x in nca.sections if x['fs_type'] == 0 and x['enc'] == 3][0])
                elif cm['meta_type'] == 'patch':
                    patch['romfs'] = (nca, [x for x in nca.sections if x['fs_type'] == 0 and x['enc'] == 4][0])
                    exs = [x for x in nca.sections if x['fs_type'] == 1 and x['enc'] == 3]
                    if exs: patch['exefs'] = (nca, exs[0])
                elif cm['meta_type'] == 'addon':
                    dlcs.append((cm['tid'], nca))

    # ---- 1) RomFS ----
    romfs_out = os.path.join(outdir, 'romfs'); os.makedirs(romfs_out, exist_ok=True)
    total = skipped = 0
    if 'romfs' in patch:
        nca, sec = patch['romfs']
        if 'romfs' in base:
            bnca, bsec = base['romfs']
            nca.base_st = bsec['start']; nca.base_sc = bsec['sc']; nca.base_key = bnca.key
            nca.base_nca_off = bnca.base  # base NCA 在宿主文件（NSP）内的起点
        print('\n[1/3] RomFS = BKTR 合并视图提取 → %s' % romfs_out)
        total, skipped = extract_romfs(nca, sec, romfs_out, big_limit=big)
    elif base:
        nca, sec = base['romfs']
        print('\n[1/3] RomFS = 本体 IVFC 提取 → %s' % romfs_out)
        total, skipped = extract_romfs(nca, sec, romfs_out, big_limit=big)
    else:
        print('\n[1/3] 无 program NCA，跳过 RomFS')
    print('  已提取 %#x bytes%s' % (total, ('；测试模式跳过大文件 %#x bytes' % skipped) if skipped else ''))

    # ---- 2) ExeFS ----
    if 'exefs' in patch:
        exefs_out = os.path.join(outdir, 'exefs'); os.makedirs(exefs_out, exist_ok=True)
        print('\n[2/3] ExeFS 提取 → %s' % exefs_out)
        nca, sec = patch['exefs']
        extract_exefs(nca, sec, exefs_out)

    # ---- 3) DLC ----
    aoc_out = os.path.join(outdir, 'aoc'); os.makedirs(aoc_out, exist_ok=True)
    if dlcs:
        print('\n[3/3] DLC ×%d → %s' % (len(dlcs), aoc_out))
        for tid, nca in dlcs:
            ddir = os.path.join(aoc_out, '%016x' % tid)
            os.makedirs(ddir, exist_ok=True)
            rom_sec = [x for x in nca.sections if x['fs_type'] == 0]
            if not rom_sec: continue
            try:
                t, sk = extract_romfs(nca, rom_sec[0], ddir, big_limit=big)
                print('    %016x: %#x bytes' % (tid, t))
            except Exception as ex:
                print('    %016x: FAIL %s' % (tid, ex))
    for h in handles: h.close()
    print('\n===== 导入完成 =====')
    return outdir

if __name__ == '__main__':
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument('--keys', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--test', action='store_true', help='大文件只抽头验证（不落盘 20GB）')
    ap.add_argument('nsps', nargs='+')
    a = ap.parse_args()
    import_nsp2(a.keys, a.out, a.nsps, a.test)
