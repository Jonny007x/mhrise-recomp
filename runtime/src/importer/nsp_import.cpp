// nsp_import.cpp — C++ port of tools/import_nsp.py (§2 keys, §3 PFS0, §4 NCA, §5 BKTR,
// §6 RomFS, §7 ExeFS/NSO, §8 CNMT, §9 pipeline). Line-for-line where practical; the
// Python file carries the authoritative citation for every constant and layout field.
//
// Known-path anchors used verbatim:
//   * keygen        = max(crypto1@0x206, crypto2@0x220) - 1          (hactool nca.c L424-429)
//   * key area path = ECB-dec(kaek_{fam@0x207}_{keygen}, EKA[2]@0x320)
//   * titlekey path = ECB-dec(titlekek_{keygen}, tik[0x180]); titlekek index = keygen
//                     (NOT the rid tail byte — measured 2026-12-03)
//   * CTR IV        = sc(@FsHeader+0x140, reversed) || BE64((section_start + off) >> 4)
//   * BKTR data IV  = sc_rev[0:4] || BE32(ctr_val) || BE64((section_start + aligned) >> 4)
//                     (hactool nca.c L25-37); ctr_val 在 subsec entry @0xC
//                     （曾误读 @8 恒 0 而走 plain-CTR 特判 → patch 区全坏 → 黑屏，2026-12-04 修复）
//   * BKTR base     = is_patch 0 → base NCA's own romfs section (nca.c L232-240)
//   * PFS0 layout   = hash table first; PFS0 offset/size at FsHeader+0x40/+0x48
//   * RomFS         = levels[5].logical_offset is the volume header; header_size == 0x50
//   * content_type  = NCA header 0x205 (rebuilt NSP CNMT type bytes are unreliable)
#include "nsp_import.h"

#include "aes.h"
#include "dlc_markers.h"

#if !defined(_FILE_OFFSET_BITS)
#define _FILE_OFFSET_BITS 64
#endif

#include <array>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <ctime>
#include <map>
#include <set>
#include <memory>

#if defined(_WIN32)
#include <direct.h>
#define NSP_MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define NSP_MKDIR(p) mkdir(p, 0777)
#endif

namespace nsp {

namespace {

// ---------------------------------------------------------------- helpers
inline uint16_t u16(const uint8_t* b, size_t o) { return (uint16_t)(b[o] | (b[o + 1] << 8)); }
inline uint32_t u32(const uint8_t* b, size_t o) {
    return (uint32_t)b[o] | ((uint32_t)b[o + 1] << 8) | ((uint32_t)b[o + 2] << 16) | ((uint32_t)b[o + 3] << 24);
}
inline uint64_t u64(const uint8_t* b, size_t o) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) v = (v << 8) | b[o + i];
    return v;
}
inline uint64_t u48(const uint8_t* b, size_t o) { return u64(b, o) & 0xFFFFFFFFFFFFull; }

struct File {
    FILE* f = nullptr;
    std::string path;
    ~File() {
        if (f) fclose(f);
    }
    bool open(const std::string& p) {
        path = p;
        f = fopen(p.c_str(), "rb");
        return f != nullptr;
    }
    bool seek(uint64_t off) const {
#if defined(_WIN32)
        return _fseeki64(f, (long long)off, SEEK_SET) == 0;
#else
        return fseeko(f, (off_t)off, SEEK_SET) == 0;
#endif
    }
    bool read(uint8_t* dst, size_t n) const { return n == 0 || fread(dst, 1, n, f) == n; }
    bool read_at(uint8_t* dst, uint64_t off, size_t n) const { return seek(off) && read(dst, n); }
    std::vector<uint8_t> read_vec(uint64_t off, size_t n) const {
        std::vector<uint8_t> v(n);
        if (!read_at(v.data(), off, n)) v.clear();
        return v;
    }
};

std::vector<uint8_t> hex_to_bytes(const std::string& s) {
    std::vector<uint8_t> out;
    int hi = -1;
    for (char c : s) {
        int v;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
        else continue;
        if (hi < 0) hi = v;
        else { out.push_back((uint8_t)((hi << 4) | v)); hi = -1; }
    }
    return out;
}

std::string bytes_to_hex(const uint8_t* b, size_t n) {
    static const char* d = "0123456789abcdef";
    std::string s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; i++) { s += d[b[i] >> 4]; s += d[b[i] & 15]; }
    return s;
}

void mkdirs(const std::string& path) {
    std::string cur;
    for (size_t i = 0; i <= path.size(); i++) {
        if (i == path.size() || path[i] == '/' || path[i] == '\\') {
            cur = path.substr(0, i);
            if (!cur.empty() && cur != "/" && cur.back() != ':') NSP_MKDIR(cur.c_str());
        }
    }
}

bool ends_with(const std::string& s, const char* suffix) {
    size_t n = strlen(suffix);
    return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

// 单行进度文件（SetupActivity 的导入进度条每 500ms 读它）：覆盖写，行格式
//   nsp_idx|nsp_total|nsp_name|phase|item_idx|item_total|bytes_done|bytes_total
// 与 import_log.txt 分开，避免让 Java 去解析逐文件的长日志。
struct ProgressWriter {
    std::string path;
    bool armed = false;
    size_t last_idx = 0;
    uint64_t last_bytes = 0;
    time_t last_sec = 0;
    void begin(const std::string& dir) {
        path = dir + "/import_progress.txt";
        armed = true;
        last_idx = 0;
        last_bytes = 0;
        last_sec = 0;
    }
    void write(const std::string& nsp_name, int nsp_idx, int nsp_total, const char* phase,
               size_t idx, size_t total, uint64_t done, uint64_t total_bytes) {
        if (!armed) return;
        char buf[512];
        snprintf(buf, sizeof buf, "%d|%d|%s|%s|%zu|%zu|%llu|%llu", nsp_idx, nsp_total,
                 nsp_name.c_str(), phase, idx, total, (unsigned long long)done,
                 (unsigned long long)total_bytes);
        FILE* f = fopen(path.c_str(), "wb");
        if (f) {
            fwrite(buf, 1, strlen(buf), f);
            fclose(f);
        }
    }
    // 逐条目调用时的节流包装：每 64 个条目、每 64MB 或每 1 秒落一次盘（用户要求 1s 刷新）
    void maybe(const std::string& nsp_name, int nsp_idx, int nsp_total, const char* phase,
               size_t idx, size_t total, uint64_t done, uint64_t total_bytes) {
        if (!armed) return;
        time_t now = time(nullptr);
        if (idx == total || idx - last_idx >= 64 || done - last_bytes >= (64ull << 20) ||
            last_bytes == 0 || now - last_sec >= 1) {
            write(nsp_name, nsp_idx, nsp_total, phase, idx, total, done, total_bytes);
            last_idx = idx;
            last_bytes = done;
            last_sec = now;
        }
    }
};

std::string parent_dir(const std::string& p) {
    size_t pos = p.find_last_of("/\\");
    return pos == std::string::npos ? std::string() : p.substr(0, pos);
}

// ---------------------------------------------------------------- §2 keys
struct Keys {
    std::map<std::string, std::vector<uint8_t>> map;
    bool load(const std::string& path, std::string& err) {
        FILE* f = fopen(path.c_str(), "rb");
        if (!f) { err = "keys file unreadable: " + path; return false; }
        std::string content;
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0) content.append(buf, n);
        fclose(f);
        size_t pos = 0;
        while (pos < content.size()) {
            size_t eol = content.find('\n', pos);
            if (eol == std::string::npos) eol = content.size();
            std::string line = content.substr(pos, eol - pos);
            pos = eol + 1;
            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = line.substr(0, eq), v = line.substr(eq + 1);
            while (!k.empty() && (k.back() == ' ' || k.back() == '\t' || k.back() == '\r')) k.pop_back();
            while (!v.empty() && (v.back() == ' ' || v.back() == '\t' || v.back() == '\r' || v.back() == '\n'))
                v.pop_back();
            if (!k.empty() && !v.empty()) map[k] = hex_to_bytes(v);
        }
        if (!map.count("header_key")) { err = "keys missing header_key"; return false; }
        return true;
    }
    const std::vector<uint8_t>* get(const std::string& k) const {
        auto it = map.find(k);
        return it == map.end() ? nullptr : &it->second;
    }
};

const char* FAM[3] = {"application", "ocean", "system"};

uint8_t nca_keygen(const uint8_t* hdr) { return (uint8_t)(hdr[0x206] > hdr[0x220] ? hdr[0x206] : hdr[0x220]) - 1; }

// ---------------------------------------------------------------- §3 PFS0
struct Pfs0Entry {
    std::string name;
    uint64_t off = 0, size = 0;  // off relative to end of header
};

// data: full PFS0 header table (import_nsp.py pfs0_parse)
bool pfs0_parse(const std::vector<uint8_t>& d, std::vector<Pfs0Entry>& out, std::string& err) {
    if (d.size() < 0x10 || memcmp(d.data(), "PFS0", 4) != 0) { err = "PFS0 magic"; return false; }
    uint32_t n = u32(d.data(), 4), stab = u32(d.data(), 8);
    if (0x10ull + 0x18ull * n + stab > d.size()) { err = "PFS0 header truncated"; return false; }
    uint64_t base = 0x10ull + 0x18ull * n + stab;
    for (uint32_t i = 0; i < n; i++) {
        size_t e = 0x10 + i * 0x18;
        Pfs0Entry ent;
        ent.off = base + u64(d.data(), e);
        ent.size = u64(d.data(), e + 8);
        uint32_t name_off = u32(d.data(), e + 0x10);
        size_t ns = 0x10 + 0x18ull * n + name_off;
        if (ns < d.size()) {
            size_t end = (uint8_t*)memchr(d.data() + ns, 0, d.size() - ns) - d.data();
            ent.name.assign((const char*)d.data() + ns, end - ns);
        }
        out.push_back(std::move(ent));
    }
    return true;
}

// ---------------------------------------------------------------- §4 NCA
struct Section {
    int idx = -1;
    std::vector<uint8_t> fh;  // FsHeader, 0x200 bytes
    uint64_t start = 0, size = 0;
    uint8_t enc = 0, fs_type = 0;
    uint8_t sc[8];
};

std::string get_kaek_name(const Keys& K, uint8_t fam_idx, uint8_t kg, std::string& err) {
    const char* fam = fam_idx < 3 ? FAM[fam_idx] : FAM[0];
    char name[64];
    snprintf(name, sizeof name, "key_area_key_%s_%02x", fam, kg);
    if (!K.get(name)) { err = std::string("keys missing ") + name; return std::string(); }
    return std::string(name);
}

struct Nca {
    File* f = nullptr;
    uint64_t base = 0, size = 0;
    std::vector<uint8_t> hdr;  // 0xC00, decrypted
    uint64_t tid = 0;
    uint8_t kg = 0;
    uint8_t rid[16] = {};
    std::vector<uint8_t> key;  // 16B section key
    std::vector<Section> sections;

    bool init(File* file, uint64_t offset, uint64_t sz, const Keys& K,
              const std::map<std::string, std::vector<uint8_t>>* tiks, std::string& err) {
        f = file;
        base = offset;
        size = sz;
        std::vector<uint8_t> enc_hdr = f->read_vec(offset, 0xC00);
        if (enc_hdr.size() != 0xC00) { err = "NCA header short read"; return false; }
        const std::vector<uint8_t>* hk = K.get("header_key");
        if (!hk || hk->size() != 32) { err = "keys missing 32-byte header_key"; return false; }
        hdr = aes::aes_xts_decrypt(hk->data(), 0, enc_hdr.data(), 0xC00);
        if (memcmp(hdr.data() + 0x200, "NCA3", 4) != 0) { err = "NCA3 magic"; return false; }
        tid = u64(hdr.data(), 0x210);
        kg = nca_keygen(hdr.data());
        memcpy(rid, hdr.data() + 0x230, 16);
        bool has_rid = false;
        for (int i = 0; i < 16; i++) has_rid |= rid[i] != 0;
        aes::Aes128 a;
        if (!has_rid) {
            // key area: dk2 = ECB-dec(kaek_{fam}_{keygen}, EKA[2]@0x320)
            std::string name = get_kaek_name(K, hdr[0x207], kg, err);
            if (name.empty()) return false;
            aes::aes128_init_decrypt(a, K.get(name)->data());
            key.resize(16);
            aes::aes128_decrypt_block(a, hdr.data() + 0x320, key.data());
        } else {
            // titlekey: ECB-dec(titlekek_{keygen}, tik[0x180]); titlekek index = NCA keygen
            if (!tiks) { err = "rightsId present but no tickets supplied"; return false; }
            auto it = tiks->find(bytes_to_hex(rid, 16));
            if (it == tiks->end()) { err = "no ticket for rightsId " + bytes_to_hex(rid, 16); return false; }
            char name[32];
            snprintf(name, sizeof name, "titlekek_%02x", kg);
            const std::vector<uint8_t>* tkek = K.get(name);
            if (!tkek) { err = std::string("keys missing ") + name; return false; }
            aes::aes128_init_decrypt(a, tkek->data());
            key.resize(16);
            aes::aes128_decrypt_block(a, it->second.data(), key.data());
        }
        for (int si = 0; si < 4; si++) {
            const uint8_t* fh = hdr.data() + 0x400 + si * 0x200;
            if (u16(fh, 0) != 2) continue;
            Section s;
            s.idx = si;
            s.fh.assign(fh, fh + 0x200);
            s.start = u32(hdr.data(), 0x240 + si * 0x10) * 0x200ull;
            uint64_t en = u32(hdr.data(), 0x244 + si * 0x10) * 0x200ull;
            s.size = en - s.start;
            s.enc = fh[4];
            s.fs_type = fh[2];
            memcpy(s.sc, fh + 0x140, 8);
            sections.push_back(s);
        }
        return true;
    }

    uint8_t content_type() const { return hdr[0x205]; }
    bool has_titlekey() const {
        for (int i = 0; i < 16; i++)
            if (rid[i]) return true;
        return false;
    }

    std::vector<uint8_t> sec_read_raw(const Section& s, uint64_t off, size_t n) const {
        return f->read_vec(base + s.start + off, n);
    }

    // §4: plain CTR section read (nca.c nca_update_ctr)
    std::vector<uint8_t> sec_read_ctr(const Section& s, uint64_t off, size_t n) const {
        uint8_t iv[16];
        for (int i = 0; i < 8; i++) iv[i] = s.sc[7 - i];
        uint64_t blk = (s.start + off) >> 4;
        for (int i = 0; i < 8; i++) iv[8 + i] = (uint8_t)(blk >> (56 - 8 * i));
        std::vector<uint8_t> ct = sec_read_raw(s, off, n);
        aes::Aes128 a;
        aes::aes128_init_encrypt(a, key.data());  // keystream = ECB-encrypt
        return aes::aes_ctr_decrypt(a, iv, ct.data(), ct.size());
    }

    // ---------- PFS0 section (CNMT / exefs / logo) — §4 read_pfs0
    bool read_pfs0(const Section& s, std::vector<Pfs0Entry>& entries, std::vector<uint8_t>& raw,
                   std::string& err) const {
        uint32_t pfsoff = u32(s.fh.data(), 0x40);
        uint32_t sz = u32(s.fh.data(), 0x48);
        if (s.enc == 1) {  // plaintext (logo)
            raw = sec_read_raw(s, pfsoff, sz);
        } else {
            raw = sec_read_ctr(s, pfsoff, sz);
        }
        return pfs0_parse(raw, entries, err);
    }

    // ---------- RomFS levels — §4 romfs_levels
    std::vector<std::pair<uint64_t, uint64_t>> romfs_levels(const Section& s) const {
        std::vector<std::pair<uint64_t, uint64_t>> out;
        for (int i = 0; i < 6; i++)
            out.emplace_back(u64(s.fh.data(), 0x18 + i * 0x18), u64(s.fh.data(), 0x20 + i * 0x18));
        return out;
    }

    // ---------- §5 BKTR
    struct Bktr {
        std::vector<std::array<uint64_t, 3>> rel;  // virt, phys, is_patch
        std::vector<std::array<uint64_t, 2>> sub;  // offset, ctr_val
        uint64_t rel_off = 0;
        std::vector<std::pair<uint64_t, uint64_t>> levels;  // 6 x (logical_offset, size)
    };
    std::map<int, Bktr> bktr;

    // base romfs section for BKTR is_patch=0 areas (nca.c L232-240). Nca-level so the
    // seeding in import_nsp doesn't need to touch the bktr map (operator[] would insert
    // an empty entry and make romfs_files skip bktr_init).
    File* base_file = nullptr;
    uint64_t base_nca_off = 0;  // base NCA 在宿主文件内的起点（base_st 是 NCA 内偏移，读取时必须加上）
    uint64_t base_st = 0;
    uint8_t base_sc[8] = {};
    std::vector<uint8_t> base_key;

    bool bktr_init(const Section& s, std::string& err) {
        const uint8_t* fh = s.fh.data();
        if (u32(fh, 8) != 0x43465649 || u32(fh, 0x110) != 0x52544B42 || u32(fh, 0x130) != 0x52544B42) {
            err = "BKTR superblock magic";
            return false;
        }
        uint64_t rel_off = u64(fh, 0x100), rel_size = u64(fh, 0x108);
        uint64_t sub_off = u64(fh, 0x120), sub_size = u64(fh, 0x128);
        if (rel_off + rel_size != sub_off || sub_off + sub_size != s.size) {
            err = "BKTR layout self-check failed";
            return false;
        }
        Bktr b;
        b.rel_off = rel_off;
        std::vector<uint8_t> reloc_raw = sec_read_ctr(s, rel_off, (size_t)rel_size);
        std::vector<uint8_t> subsec_raw = sec_read_ctr(s, sub_off, (size_t)sub_size);
        // bucket layout (bktr.h): nb@+4; bucket bi at 0x4000 + bi*0x4000; count@+4; entries@+0x10
        // reloc entry 0x14: virt u64, phys u64, is_patch u32
        {
            const std::vector<uint8_t>& raw = reloc_raw;
            if (raw.size() >= 8) {
                uint32_t nb = u32(raw.data(), 4);
                for (uint32_t bi = 0; bi < nb; bi++) {
                    size_t bkt = 0x4000ull + bi * 0x4000ull;
                    if (bkt + 8 > raw.size()) break;
                    uint32_t ne = u32(raw.data(), bkt + 4);
                    for (uint32_t ei = 0; ei < ne; ei++) {
                        size_t o = bkt + 0x10 + ei * 0x14;
                        if (o + 0x14 > raw.size()) break;
                        b.rel.push_back({u64(raw.data(), o), u64(raw.data(), o + 8), u32(raw.data(), o + 0x10)});
                    }
                }
            }
        }
        // subsec entry 0x10: offset u64 @0, ctr_val u32 @0xC（2026-12-04 实测一加13 真机数据校准）
        {
            const std::vector<uint8_t>& raw = subsec_raw;
            if (raw.size() >= 8) {
                uint32_t nb = u32(raw.data(), 4);
                for (uint32_t bi = 0; bi < nb; bi++) {
                    size_t bkt = 0x4000ull + bi * 0x4000ull;
                    if (bkt + 8 > raw.size()) break;
                    uint32_t ne = u32(raw.data(), bkt + 4);
                    for (uint32_t ei = 0; ei < ne; ei++) {
                        size_t o = bkt + 0x10 + ei * 0x10;
                        if (o + 0x10 > raw.size()) break;
                        b.sub.push_back({u64(raw.data(), o), u32(raw.data(), o + 0xC)});
                    }
                }
            }
        }
        if (b.rel.empty() || b.sub.empty()) { err = "BKTR tables empty"; return false; }
        b.levels = romfs_levels(s);
        bktr[s.idx] = std::move(b);
        return true;
    }

    static const std::array<uint64_t, 3>* rel_le(const std::vector<std::array<uint64_t, 3>>& rel, uint64_t virt) {
        const std::array<uint64_t, 3>* ans = &rel[0];
        for (const auto& e : rel)
            if (e[0] <= virt) ans = &e;  // tables are small (hundreds); linear scan is fine
        return ans;
    }
    static const std::array<uint64_t, 2>* sub_le(const std::vector<std::array<uint64_t, 2>>& sub, uint64_t phys) {
        const std::array<uint64_t, 2>* ans = &sub[0];
        for (const auto& e : sub)
            if (e[0] <= phys) ans = &e;
        return ans;
    }

    // §5 bktr_read: virtual-space read over the merged (base + patch) RomFS.
    bool bktr_read(const Section& s, uint64_t virt, size_t n, std::vector<uint8_t>& out, std::string& err) {
        Bktr& b = bktr[s.idx];
        out.clear();
        while (n > 0) {
            const auto* e = rel_le(b.rel, virt);
            uint64_t rv = (*e)[0], rp = (*e)[1], ip = (*e)[2];
            bool has_next_rel = (e + 1) != (b.rel.data() + b.rel.size());
            uint64_t next_rv = has_next_rel ? (*(e + 1))[0] : 0;
            uint64_t phys = rp + (virt - rv);
            uint64_t aligned = phys & ~(uint64_t)0xF;
            size_t r = (size_t)(phys - aligned);
            // 2026-12-04 修复：块在 reloc 条目边界处截断（之前跨界沿用起点映射 → 数据损坏）
            size_t want = n + r < 0x10000 ? n + r : 0x10000;
            if (has_next_rel && next_rv - virt < (uint64_t)want) want = (size_t)(next_rv - virt);
            std::vector<uint8_t> ct;
            std::vector<uint8_t> pt;
            aes::Aes128 a;
            if (ip == 0) {
                // base data: base NCA's own romfs section key/sc/start (nca.c L232-240)
                if (!base_file || base_key.empty()) { err = "BKTR base section not set"; return false; }
                uint8_t iv[16];
                for (int i = 0; i < 8; i++) iv[i] = base_sc[7 - i];
                uint64_t blk = (base_st + aligned) >> 4;
                for (int i = 0; i < 8; i++) iv[8 + i] = (uint8_t)(blk >> (56 - 8 * i));
                ct = base_file->read_vec(base_nca_off + base_st + aligned, want);
                aes::aes128_init_encrypt(a, base_key.data());
                pt = aes::aes_ctr_decrypt(a, iv, ct.data(), ct.size());
            } else {
                const auto* se = sub_le(b.sub, phys);
                uint32_t cval = (uint32_t)(*se)[1];
                bool has_next_sub = (se + 1) != (b.sub.data() + b.sub.size());
                if (has_next_sub) {
                    // 2026-12-04 修复：块在 subsection 边界处截断（ctr_val 会变）
                    uint64_t sub_end = (*(se + 1))[0];
                    if (sub_end - aligned < (uint64_t)want) want = (size_t)(sub_end - aligned);
                }
                uint8_t iv[16];
                uint64_t blk = (s.start + aligned) >> 4;
                for (int i = 0; i < 8; i++) iv[8 + i] = (uint8_t)(blk >> (56 - 8 * i));
                for (int i = 0; i < 4; i++) iv[i] = s.sc[7 - i];  // sc_rev[0:4]
                // standard Nintendo BKTR counter:
                // sc_rev[0:4] || BE32(ctr_val) || BE64(blk)
                // （ctr_val 在 subsec entry @0xC；此前读 @8 得 0 误入 plain-CTR 特判，
                //   导致 patch 区解密全错、导出数据损坏 → 黑屏。2026-12-04 修复）
                for (int i = 0; i < 4; i++) iv[4 + i] = (uint8_t)(cval >> (24 - 8 * i));
                ct = sec_read_raw(s, aligned, want);
                aes::aes128_init_encrypt(a, key.data());
                pt = aes::aes_ctr_decrypt(a, iv, ct.data(), ct.size());
            }
            if (r >= pt.size()) { err = "BKTR read misalignment"; return false; }
            pt.erase(pt.begin(), pt.begin() + r);
            size_t take = n < pt.size() ? n : pt.size();
            out.insert(out.end(), pt.begin(), pt.begin() + take);
            virt += take;
            n -= take;
        }
        return true;
    }

    // ---------- §6 RomFS walk
    struct RomfsFile {
        std::string path;
        uint64_t off = 0, size = 0;
    };

    bool romfs_files(const Section& s, std::vector<RomfsFile>& files, uint64_t& root_vo, uint64_t& data_off,
                     std::string& err) {
        std::vector<std::pair<uint64_t, uint64_t>> lvl;
        bool is_bktr = s.enc == 4;
        if (is_bktr) {
            if (!bktr.count(s.idx) && !bktr_init(s, err)) return false;
            lvl = bktr[s.idx].levels;
        } else {
            lvl = romfs_levels(s);
        }
        root_vo = lvl[5].first;
        auto read = [&](uint64_t vo, size_t n, std::vector<uint8_t>& out) -> bool {
            if (is_bktr) return bktr_read(s, vo, n, out, err);
            out = sec_read_ctr(s, vo, n);
            return true;
        };
        std::vector<uint8_t> rh;
        if (!read(root_vo, 0x50, rh)) return false;
        if (rh.size() != 0x50 || u64(rh.data(), 0) != 0x50) { err = "romfs header_size != 0x50"; return false; }
        data_off = u64(rh.data(), 0x48);
        uint64_t dmo = u64(rh.data(), 0x18), dms = u64(rh.data(), 0x20);
        uint64_t fmo = u64(rh.data(), 0x38), fms = u64(rh.data(), 0x40);
        std::vector<uint8_t> dirs, fils;
        if (!read(root_vo + dmo, (size_t)dms, dirs)) return false;
        if (!read(root_vo + fmo, (size_t)fms, fils)) return false;

        auto name_at = [](const std::vector<uint8_t>& raw, uint32_t off, bool is_dir) -> std::string {
            size_t ns_off = is_dir ? 0x14 : 0x1C, nm_off = is_dir ? 0x18 : 0x20;
            if (off + nm_off + 4 > raw.size()) return std::string();
            uint32_t ns = u32(raw.data(), off + ns_off);
            if (ns == 0 || ns >= 0x300 || off + nm_off + ns > raw.size()) return std::string();
            return std::string((const char*)raw.data() + off + nm_off, ns);
        };

        // walk_dir(0, "") — iterative stack to avoid deep recursion on big trees
        struct Frame {
            uint32_t doff;
            std::string path;
        };
        std::vector<Frame> stack{{0, std::string()}};
        while (!stack.empty()) {
            Frame fr = stack.back();
            stack.pop_back();
            uint32_t doff = fr.doff;
            std::string path = fr.path;
            while (doff != 0xFFFFFFFF && doff < dirs.size()) {
                std::string full = path + "/" + name_at(dirs, doff, true);
                uint32_t child = u32(dirs.data(), doff + 8);
                if (child != 0xFFFFFFFF && child < dirs.size()) stack.push_back({child, full});
                uint32_t fn = u32(dirs.data(), doff + 0xC);
                while (fn != 0xFFFFFFFF && fn < fils.size()) {
                    RomfsFile rf;
                    rf.off = u64(fils.data(), fn + 8);
                    rf.size = u64(fils.data(), fn + 0x10);
                    std::string nm = name_at(fils, fn, false);
                    rf.path = full + "/" + nm;
                    if (!rf.path.empty() && rf.path[0] == '/') rf.path = rf.path.substr(1);
                    files.push_back(std::move(rf));
                    fn = u32(fils.data(), fn + 4);
                }
                doff = u32(dirs.data(), doff + 4);
            }
        }
        return true;
    }
};

// ---------------------------------------------------------------- §7 NSO/LZ4
// Raw LZ4 block decompression — same algorithm as loader/nso.cpp (that copy lives in an
// anonymous namespace there; duplicated here so the importer builds standalone).
bool lz4_block(const uint8_t* src, size_t n, uint8_t* dst, size_t size) {
    size_t i = 0, o = 0;
    auto extend = [&](size_t& len) {
        uint8_t b;
        do {
            if (i >= n) return false;
            b = src[i++];
            len += b;
        } while (b == 255);
        return true;
    };
    while (i < n) {
        uint8_t token = src[i++];
        size_t lit = token >> 4;
        if (lit == 15 && !extend(lit)) return false;
        if (i + lit > n || o + lit > size) return false;
        memcpy(dst + o, src + i, lit);
        i += lit;
        o += lit;
        if (i >= n) break;
        if (i + 2 > n) return false;
        size_t dist = src[i] | (src[i + 1] << 8);
        i += 2;
        size_t len = token & 15;
        if (len == 15 && !extend(len)) return false;
        len += 4;
        if (dist == 0 || dist > o || o + len > size) return false;
        for (size_t k = 0; k < len; k++) dst[o + k] = dst[o + k - dist];
        o += len;
    }
    return true;
}

// import_nsp.py decompress_nso: NSO0 header, segments at +0x10 stride 0x10,
// compressed sizes at +0x60, build id at +0x40 (20 bytes, zero padded).
bool decompress_nso(const std::vector<uint8_t>& data, std::vector<uint8_t>& out, std::string& build_id,
                    std::string& err) {
    if (data.size() < 0x100 || memcmp(data.data(), "NSO0", 4) != 0) { err = "NSO0 magic"; return false; }
    uint32_t flags = u32(data.data(), 0xC);
    build_id = bytes_to_hex(data.data() + 0x40, 0x20);
    while (!build_id.empty() && build_id.back() == '0') build_id.pop_back();  // zero padding strip
    out.assign(data.begin(), data.begin() + 0x100);
    for (int seg = 0; seg < 3; seg++) {
        uint32_t fo = u32(data.data(), 0x10 + seg * 0x10);
        uint32_t ds = u32(data.data(), 0x18 + seg * 0x10);
        if ((flags >> seg) & 1) {
            uint32_t csz = u32(data.data(), 0x60 + seg * 4);
            if (fo + (uint64_t)csz > data.size()) { err = "NSO segment out of range"; return false; }
            std::vector<uint8_t> dec(ds);
            if (!lz4_block(data.data() + fo, csz, dec.data(), ds)) { err = "LZ4 corrupt in segment"; return false; }
            out.insert(out.end(), dec.begin(), dec.end());
        } else {
            if (fo + (uint64_t)ds > data.size()) { err = "NSO segment out of range"; return false; }
            out.insert(out.end(), data.begin() + fo, data.begin() + fo + ds);
        }
    }
    return true;
}

bool extract_exefs(const Nca& nca, const Section& s, const std::string& outdir, bool test_mode,
                   const std::function<void(const std::string&)>& log, std::string& err) {
    std::vector<Pfs0Entry> entries;
    std::vector<uint8_t> raw;
    if (!nca.read_pfs0(s, entries, raw, err)) return false;
    if (!test_mode) {
        mkdirs(outdir);
        for (const auto& e : entries) {
            if (e.off + e.size > raw.size()) { err = "ExeFS entry out of range: " + e.name; return false; }
            FILE* g = fopen((outdir + "/" + e.name).c_str(), "wb");
            if (!g) { err = "cannot write " + e.name; return false; }
            fwrite(raw.data() + e.off, 1, e.size, g);
            fclose(g);
        }
    }
    // main NSO decompress + build ID report (verification only: decompress_nso's output is a
    // verification view - old header, concatenated segments - NOT loadable; the loader needs the
    // original compressed NSO, which stays in place from the loop above)
    for (const auto& e : entries) {
        if (e.name != "main") continue;
        std::vector<uint8_t> blob(raw.begin() + e.off, raw.begin() + e.off + e.size);
        std::vector<uint8_t> dec;
        std::string bid;
        if (!decompress_nso(blob, dec, bid, err)) return false;
        bool match = bid == kJp1601BuildId;
        char msg[160];
        snprintf(msg, sizeof msg, "main NSO: %llu -> %zu bytes, build_id=%s %s", (unsigned long long)e.size,
                 dec.size(), bid.c_str(),
                 match ? "PASS" : "MISMATCH");
        log(msg);
        if (!match) {
            err = std::string("build ID mismatch: got ") + bid + ", want " + kJp1601BuildId;
            return false;
        }
        break;
    }
    return true;
}

// ---------------------------------------------------------------- §8 CNMT
enum CnmtMeta { META_APPLICATION = 0x80, META_PATCH = 0x81, META_ADDON = 0x82 };
enum NcaCtype { NCA_PROGRAM = 0, NCA_META = 1, NCA_CONTROL = 2, NCA_MANUAL = 3, NCA_DATA = 4, NCA_LEGAL = 5 };

struct Cnmt {
    uint64_t tid = 0;
    uint32_t version = 0;
    uint8_t meta_type = 0;
    std::vector<std::pair<std::string, uint64_t>> entries;  // cid hex, size
};

bool parse_cnmt(const std::vector<uint8_t>& c, Cnmt& out, std::string& err) {
    if (c.size() < 0x20) { err = "CNMT too small"; return false; }
    out.tid = u64(c.data(), 0);
    out.version = u32(c.data(), 8);
    out.meta_type = c[0xC];
    uint16_t n = u16(c.data(), 0x10);
    uint16_t ext = u16(c.data(), 0xE);  // extended header size (patch: ApplicationId etc.)
    for (uint16_t i = 0; i < n; i++) {
        size_t e = 0x20ull + ext + i * 0x38ull;
        if (e + 0x38 > c.size()) { err = "CNMT entry out of range"; return false; }
        out.entries.emplace_back(bytes_to_hex(c.data() + e + 0x20, 16), u48(c.data(), e + 0x30));
    }
    return true;
}

// ---------------------------------------------------------------- §9 pipeline
bool extract_cnmt(const std::string& nsp_path, const Keys& K, Cnmt& out, std::string& err) {
    File f;
    if (!f.open(nsp_path)) { err = "NSP 打不开: " + nsp_path; return false; }
    std::vector<Pfs0Entry> entries;
    {
        std::vector<uint8_t> hdr = f.read_vec(0, 0x10);
        if (hdr.size() < 0x10 || memcmp(hdr.data(), "PFS0", 4) != 0) { err = "NSP PFS0 magic"; return false; }
        uint32_t n = u32(hdr.data(), 4), stab = u32(hdr.data(), 8);
        std::vector<uint8_t> table = f.read_vec(0, 0x10 + 0x18ull * n + stab);
        if (!pfs0_parse(table, entries, err)) return false;
    }
    bool found = false;
    uint64_t nca_off = 0, nca_size = 0;
    for (const auto& e : entries)
        if (ends_with(e.name, ".cnmt.nca")) { nca_off = e.off; nca_size = e.size; found = true; }
    if (!found) { err = "no cnmt.nca in NSP"; return false; }
    Nca nca;
    if (!nca.init(&f, nca_off, nca_size, K, nullptr, err)) return false;
    const Section* sec = nullptr;
    for (const auto& s : nca.sections)
        if (s.fs_type == 1) sec = &s;
    if (!sec) { err = "cnmt.nca has no PFS0 section"; return false; }
    std::vector<Pfs0Entry> f2;
    std::vector<uint8_t> raw;
    if (!nca.read_pfs0(*sec, f2, raw, err)) return false;
    for (const auto& e : f2) {
        if (!ends_with(e.name, ".cnmt")) continue;
        std::vector<uint8_t> c(raw.begin() + e.off, raw.begin() + e.off + e.size);
        return parse_cnmt(c, out, err);
    }
    err = "cnmt.cnmt not found";
    return false;
}

struct RomfsView {
    Nca* nca = nullptr;
    const Section* sec = nullptr;
    std::vector<Nca::RomfsFile> files;
    uint64_t root_vo = 0, data_off = 0;
};

bool extract_romfs(Nca& nca, const Section& s, const std::string& outdir, bool test_mode,
                   ProgressWriter& pw, const std::string& nsp_name, int nsp_idx, int nsp_total,
                   const char* phase,
                   const std::function<void(const std::string&)>& log, std::string& err) {
    RomfsView v;
    v.nca = &nca;
    v.sec = &s;
    if (!nca.romfs_files(s, v.files, v.root_vo, v.data_off, err)) return false;
    if (!test_mode) mkdirs(outdir);
    uint64_t total = 0, grand_total = 0;
    for (const auto& rf : v.files) grand_total += rf.size;
    size_t done_idx = 0;
    pw.write(nsp_name, nsp_idx, nsp_total, phase, 0, v.files.size(), 0, grand_total);
    for (const auto& rf : v.files) {
        std::string dst = outdir + "/" + rf.path;
        if (!test_mode) mkdirs(parent_dir(dst));
        if (test_mode) {
            // test mode: decrypt + verify head only, write nothing (any file size)
            std::vector<uint8_t> head;
            uint64_t abs = v.root_vo + v.data_off + rf.off;
            if (s.enc == 4) {
                if (!nca.bktr_read(s, abs, 0x20, head, err)) return false;
            } else {
                head = nca.sec_read_ctr(s, abs, 0x20);
            }
            char msg[256];
            snprintf(msg, sizeof msg, "[test] %-52s size=%#llx head=%s", rf.path.c_str(),
                     (unsigned long long)rf.size, bytes_to_hex(head.data(), head.size() < 8 ? head.size() : 8).c_str());
            log(msg);
            done_idx++;
            total += rf.size;
            pw.maybe(nsp_name, nsp_idx, nsp_total, phase, done_idx, v.files.size(), total, grand_total);
            continue;
        }
        FILE* g = fopen(dst.c_str(), "wb");
        if (!g) { err = "cannot write " + dst; return false; }
        const uint64_t CH = 0x1000000;
        for (uint64_t left = rf.size; left > 0;) {
            uint64_t rel = rf.size - left;
            size_t want = left < CH ? (size_t)left : CH;
            std::vector<uint8_t> chunk;
            uint64_t abs = v.root_vo + v.data_off + rf.off + rel;
            if (s.enc == 4) {
                if (!nca.bktr_read(s, abs, want, chunk, err)) { fclose(g); return false; }
            } else {
                chunk = nca.sec_read_ctr(s, abs, want);
            }
            if (fwrite(chunk.data(), 1, chunk.size(), g) != chunk.size()) {
                fclose(g);
                err = "write failed " + dst;
                return false;
            }
            left -= chunk.size();
            // report mid-file too: re_chunk_000.pak alone is ~7 GB, per-file-only
            // updates would freeze the progress bar for minutes on big paks
            pw.maybe(nsp_name, nsp_idx, nsp_total, phase, done_idx, v.files.size(),
                     total + (rf.size - left), grand_total);
        }
        fclose(g);
        total += rf.size;
        done_idx++;
        pw.maybe(nsp_name, nsp_idx, nsp_total, phase, done_idx, v.files.size(), total, grand_total);
        char msg[192];
        snprintf(msg, sizeof msg, "    %-52s size=%#llx", rf.path.c_str(), (unsigned long long)rf.size);
        log(msg);
    }
    char msg[96];
    snprintf(msg, sizeof msg, "extracted %#llx bytes from %zu files", (unsigned long long)total, v.files.size());
    log(msg);
    return true;
}

}  // namespace

bool import_nsp(const std::string& keys_path, const std::string& out_dir,
                const std::vector<std::string>& inputs, bool test_mode,
                const std::function<void(const std::string&)>& log, std::string& err) {
    Keys K;
    if (!K.load(keys_path, err)) return false;
    mkdirs(out_dir);

    // global tickets: bare .tik files (rightsId inside ticket at 0x2A0)
    std::map<std::string, std::vector<uint8_t>> tiks_global;
    std::vector<std::string> rest;
    for (const auto& p : inputs) {
        if (ends_with(p, ".tik")) {
            File tf;
            if (!tf.open(p)) { err = "tik 打不开: " + p; return false; }
            std::vector<uint8_t> rid = tf.read_vec(0x2A0, 0x10);
            std::vector<uint8_t> tk = tf.read_vec(0x180, 0x10);
            if (rid.size() == 16 && tk.size() == 16) tiks_global[bytes_to_hex(rid.data(), 16)] = tk;
        } else {
            rest.push_back(p);
        }
    }

    Nca base_prog;  // application program NCA
    bool has_base = false;
    Nca patch_prog;  // patch program NCA
    bool has_patch = false;
    uint64_t base_tid = 0;  // application CNMT tid (DLC index = dlc_tid - base_tid - 0x1000)
    const Section* base_romfs = nullptr;
    const Section* patch_romfs = nullptr;
    const Section* patch_exefs = nullptr;
    struct Dlc {
        uint64_t tid = 0;
        std::unique_ptr<Nca> nca;
        std::string path;  // 来源 NSP（进度显示用）
        int serial = 0;    // 来源 NSP 的 1-based 序号
    };
    std::vector<Dlc> dlcs;
    std::vector<std::unique_ptr<File>> handles;
    ProgressWriter pw;  // 导入进度条的数据源（Java 读 <out_dir>/import_progress.txt）
    pw.begin(out_dir);
    std::string base_path, patch_path;  // 本体 / 更新 NSP 的输入路径（进度显示用）
    int base_serial = 0, patch_serial = 0;  // 它们在输入列表中的 1-based 序号
    int nsp_total = 0;                  // 输入 NSP 总数（.tik / .nca 直输入不占号）
    for (const auto& p : rest)
        if (!ends_with(p, ".nca")) nsp_total++;

    int nsp_serial = 0;  // 当前 NSP 在输入列表中的序号（1-based）

    for (const auto& path : rest) {
        if (ends_with(path, ".nca")) {
            auto f = std::make_unique<File>();
            if (!f->open(path)) { err = "NCA 打不开: " + path; return false; }
            handles.push_back(std::move(f));
            auto nca = std::make_unique<Nca>();
            File* fp = handles.back().get();
            if (!nca->init(fp, 0, 0, K, &tiks_global, err)) {
                err = path + ": " + err;
                return false;
            }
            uint8_t ct = nca->content_type();
            char msg[320];
            snprintf(msg, sizeof msg, "NCA %s tid=%016llx ctype=%d %s", path.c_str(),
                     (unsigned long long)nca->tid, ct, nca->has_titlekey() ? "titlekey" : "keyarea");
            log(msg);
            if (ct == NCA_PROGRAM) {
                base_prog = std::move(*nca);
                has_base = true;
                base_path = path;
                base_romfs = nullptr;
                for (auto& s : base_prog.sections)
                    if (s.fs_type == 0 && s.enc == 3) { base_romfs = &s; break; }
            }
            continue;
        }
        // ---- NSP
        nsp_serial++;
        Cnmt cm;
        if (!extract_cnmt(path, K, cm, err)) { err = path + ": " + err; return false; }
        char hdr[192];
        snprintf(hdr, sizeof hdr, "NSP %s tid=%016llx version=%u.%u.%u", path.c_str(),
                 (unsigned long long)cm.tid, cm.version >> 16, (cm.version >> 8) & 0xFF, cm.version & 0xFF);
        log(hdr);
        auto f = std::make_unique<File>();
        if (!f->open(path)) { err = "NSP 打不开: " + path; return false; }
        File* fp = f.get();
        handles.push_back(std::move(f));
        // full pfs0 table
        std::vector<Pfs0Entry> entries;
        {
            std::vector<uint8_t> thdr = fp->read_vec(0, 0x10);
            if (thdr.size() < 0x10 || memcmp(thdr.data(), "PFS0", 4) != 0) { err = "NSP PFS0 magic"; return false; }
            uint32_t n = u32(thdr.data(), 4), stab = u32(thdr.data(), 8);
            std::vector<uint8_t> table = fp->read_vec(0, 0x10 + 0x18ull * n + stab);
            if (!pfs0_parse(table, entries, err)) return false;
        }
        std::map<std::string, std::vector<uint8_t>> tiks;
        for (const auto& e : entries)
            if (ends_with(e.name, ".tik")) {
                std::vector<uint8_t> tk = fp->read_vec(e.off + 0x180, 0x10);
                if (tk.size() == 16) tiks[e.name.substr(0, e.name.size() - 4)] = tk;
            }
        for (const auto& kv : tiks_global) tiks[kv.first] = kv.second;
        std::map<std::string, std::pair<uint64_t, uint64_t>> nca_map;
        for (const auto& e : entries)
            if (ends_with(e.name, ".nca") && !ends_with(e.name, ".cnmt.nca"))
                nca_map[e.name.substr(0, e.name.size() - 4)] = {e.off, e.size};

        for (const auto& e : cm.entries) {
            auto it = nca_map.find(e.first);
            if (it == nca_map.end()) continue;
            auto nca = std::make_unique<Nca>();
            if (!nca->init(fp, it->second.first, it->second.second, K, &tiks, err)) {
                err = path + ": " + err;
                return false;
            }
            uint8_t ct = nca->content_type();
            char msg[160];
            snprintf(msg, sizeof msg, "  %.16s ctype=%d %#llx %s", e.first.c_str(), ct,
                     (unsigned long long)it->second.second, nca->has_titlekey() ? "titlekey" : "keyarea");
            log(msg);
            if (ct == NCA_PROGRAM) {
                if (cm.meta_type == META_APPLICATION) {
                    base_tid = cm.tid;
                    base_prog = std::move(*nca);
                    has_base = true;
                    base_path = path;
                    base_serial = nsp_serial;
                    for (auto& s : base_prog.sections)
                        if (s.fs_type == 0 && s.enc == 3) { base_romfs = &s; break; }
                } else if (cm.meta_type == META_PATCH) {
                    patch_prog = std::move(*nca);
                    has_patch = true;
                    patch_path = path;
                    patch_serial = nsp_serial;
                    for (auto& s : patch_prog.sections) {
                        if (s.fs_type == 0 && s.enc == 4 && !patch_romfs) patch_romfs = &s;
                        if (s.fs_type == 1 && s.enc == 3 && !patch_exefs) patch_exefs = &s;
                    }
                } else if (cm.meta_type == META_ADDON) {
                    Dlc d;
                    d.tid = cm.tid;
                    d.path = path;
                    d.serial = nsp_serial;
                    d.nca = std::make_unique<Nca>(std::move(*nca));
                    dlcs.push_back(std::move(d));
                }
            }
        }
    }

    // ---- 1) RomFS
    std::string romfs_out = out_dir + "/romfs";
    if (has_patch && patch_romfs) {
        if (has_base && base_romfs) {
            patch_prog.base_st = base_romfs->start;
            patch_prog.base_nca_off = base_prog.base;
            memcpy(patch_prog.base_sc, base_romfs->sc, 8);
            patch_prog.base_key = base_prog.key;
            patch_prog.base_file = base_prog.f;
        }
        log("[1/3] RomFS = BKTR merged view -> " + romfs_out);
        if (!extract_romfs(patch_prog, *patch_romfs, romfs_out, test_mode, pw, patch_path,
                           patch_serial, nsp_total, "romfs", log, err))
            return false;
    } else if (has_base && base_romfs) {
        log("[1/3] RomFS = base IVFC -> " + romfs_out);
        if (!extract_romfs(base_prog, *base_romfs, romfs_out, test_mode, pw, base_path, base_serial,
                           nsp_total, "romfs", log, err))
            return false;
    } else {
        log("[1/3] no program NCA, RomFS skipped");
    }

    // ---- 2) ExeFS
    if (has_patch && patch_exefs) {
        std::string exefs_out = out_dir + "/exefs";
        log("[2/3] ExeFS -> " + exefs_out);
        pw.write(patch_path, patch_serial, nsp_total, "exefs", 0, 1, 0, 1);
        if (!extract_exefs(patch_prog, *patch_exefs, exefs_out, test_mode, log, err)) return false;
        pw.write(patch_path, patch_serial, nsp_total, "exefs", 1, 1, 1, 1);
    }

    // ---- 3) DLC
    if (!dlcs.empty()) {
        char msg[128];
        snprintf(msg, sizeof msg, "[3/3] DLC x%zu -> %s/aoc", dlcs.size(), out_dir.c_str());
        log(msg);
        for (auto& d : dlcs) {
            char tids[32];
            snprintf(tids, sizeof tids, "%016llx", (unsigned long long)d.tid);
            std::string ddir = out_dir + "/aoc/" + tids;
            if (!test_mode) mkdirs(ddir);
            bool done = false;
            for (auto& s : d.nca->sections) {
                if (s.fs_type != 0) continue;
                char msg2[128];
                snprintf(msg2, sizeof msg2, "  aoc %s romfs (enc=%d)", tids, s.enc);
                log(msg2);
                done = extract_romfs(*d.nca, s, ddir, test_mode, pw, d.path, d.serial, nsp_total,
                                     "aoc", log, err);
                break;
            }
            if (!done) log("  aoc " + std::string(tids) + ": FAILED " + err);
        }
    }

    // ---- 4) DLC 存在性标记（Sunbreak 解锁）
    // 只给本体+更新 NSP 时没有任何 DLC 来源，游戏 CountAddOnContent=0 判曙光未购买。
    // 这 264 个 89 字节 KPKA pak 是 RE Engine 的"已安装"存在性标记（不含内容数据，
    // 曙光 10.7GB 真数据在更新包 re_chunk_000.pak.patch_001.pak 里），这里按
    // dlc_markers.h 的真身表逐字节复刻写入 aoc/<index>/re_dlc_000.pak；
    // DumpScanner 重扫后写进 rutas.txt 的 aoc 行，fs.cpp 挂载为 aoc:。
    {
        std::set<uint64_t> provided;
        if (base_tid)
            for (const auto& d : dlcs) provided.insert(d.tid - base_tid - 0x1000);
        char msg[96];
        snprintf(msg, sizeof msg, "[4/4] DLC markers x%d -> %s/aoc", DLC_MARKER_COUNT, out_dir.c_str());
        log(msg);
        pw.write(has_patch ? patch_path : base_path, has_patch ? patch_serial : base_serial,
                 nsp_total, "markers", 0, 1, 0, 1);
        if (!test_mode) {
            int written = 0;
            for (const auto& m : DLC_MARKERS) {
                if (provided.count(m.index)) continue;  // 真 DLC NSP 已给过的 index 不重复放
                std::string ddir = out_dir + "/aoc/" + std::to_string(m.index);
                mkdirs(ddir);
                uint8_t pak[89];
                memcpy(pak, DLC_PAK_TEMPLATE, 89);
                memcpy(pak + 12, &m.pad, 4);
                memcpy(pak + 16, &m.hash, 8);
                memcpy(pak + 56, &m.tail, 8);
                FILE* g = fopen((ddir + "/re_dlc_000.pak").c_str(), "wb");
                if (!g) { err = "cannot write aoc/" + std::to_string(m.index) + "/re_dlc_000.pak"; return false; }
                fwrite(pak, 1, 89, g);
                fclose(g);
                written++;
            }
            snprintf(msg, sizeof msg, "  markers written: %d (of %d; real DLC NSPs covered %zu)",
                     written, DLC_MARKER_COUNT, provided.size());
            log(msg);
        } else {
            log("  test mode: nothing written");
        }
    }

    log("===== import done =====");
    return true;
}

}  // namespace nsp
