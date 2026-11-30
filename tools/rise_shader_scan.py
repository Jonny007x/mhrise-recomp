#!/usr/bin/env python3
"""Finds the files in Rise's paks that hold NVN shaders, for building the shader cache ahead of time.

The game's files are in re_chunk_000.pak and its patch paks, stored by name hash and compressed. Shaders are found by
their content instead of their names: every NVN program has a control section that starts with 0x98761234 (what the
runtime dumps as *_ctrl.code), and graphics code starts with 0x12345678.

  python rise_shader_scan.py ROMFS_FOLDER [DLC_ROMFS_FOLDER ...] [--out FOLDER] [--deep] [--samples N]

First pass: the start of every file (its type tag and the two magics in its first 64 KB). --deep also reads every file
whole where the first pass saw neither magic but its type had hits, slower. --samples writes the N files with the most
control sections, whole, for a closer look. The report, rise_shader_scan.txt, goes in --out (the current folder by
default) and is what to send back.

zstd: Python 3.14's compression.zstd, the zstandard module (pip install zstandard) or the zstd program (pkg install zstd).
"""

import argparse
import collections
import os
import shutil
import struct
import subprocess
import sys
import threading
import time
import zlib

CONTROL_MAGIC = struct.pack("<I", 0x98761234)
CODE_MAGIC = struct.pack("<I", 0x12345678)
HEAD_BYTES = 64 * 1024

try:  # Python 3.14
    from compression import zstd as _zstd_std
except ImportError:
    _zstd_std = None
try:
    import zstandard as _zstd_mod
except ImportError:
    _zstd_mod = None
_zstd_cli = shutil.which("zstd")


def zstd_decompress(data, limit=None):
    """At most `limit` bytes of a zstd frame (all of it with None)."""
    if _zstd_std is not None:
        d = _zstd_std.ZstdDecompressor()
        return d.decompress(data, max_length=limit if limit else -1)
    if _zstd_mod is not None:
        reader = _zstd_mod.ZstdDecompressor().stream_reader(data)
        if limit:
            return reader.read(limit)
        out = bytearray()
        while chunk := reader.read(1 << 20):
            out += chunk
        return bytes(out)
    if _zstd_cli:
        p = subprocess.Popen([_zstd_cli, "-dc", "-q"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                             stderr=subprocess.DEVNULL)
        def feed():  # (from its own thread: with both pipes full, writing and then reading would hang)
            try:
                p.stdin.write(data)
                p.stdin.close()
            except (BrokenPipeError, ValueError, OSError):
                pass
        writer = threading.Thread(target=feed, daemon=True)
        writer.start()
        out = p.stdout.read(limit) if limit else p.stdout.read()
        p.kill()
        p.wait()
        return out
    raise RuntimeError("no zstd: pkg install zstd, or pip install zstandard")


def inflate(data, limit=None):
    for wbits in (-15, 15):  # raw deflate first, as RE Engine stores it
        try:
            d = zlib.decompressobj(wbits)
            return d.decompress(data, limit or 0)
        except zlib.error:
            continue
    raise zlib.error("not deflate")


class Entry:
    __slots__ = ("pak", "hash", "offset", "packed", "size", "codec")


def read_pak(path):
    """The entries of one pak (RE Engine KPKA, versions 2 and 4)."""
    entries = []
    with open(path, "rb") as f:
        head = f.read(16)
        magic, major, minor, features, count, _ = struct.unpack("<4sBBHII", head)
        if magic != b"KPKA":
            raise ValueError(f"{path}: not a pak ({magic!r})")
        if features & 0x8:
            raise ValueError(f"{path}: encrypted entry table (features {features:#x}), not handled")
        if major == 4:
            table = f.read(48 * count)
            for k in range(count):
                lo, hi, off, packed, size, attr, _ = struct.unpack_from("<IIQQQQQ", table, 48 * k)
                e = Entry()
                e.pak, e.hash, e.offset, e.packed, e.size = path, (hi << 32) | lo, off, packed, size
                e.codec = attr & 0xF
                entries.append(e)
        elif major == 2:
            table = f.read(24 * count)
            for k in range(count):
                off, size, lo, hi = struct.unpack_from("<QQII", table, 24 * k)
                e = Entry()
                e.pak, e.hash, e.offset, e.packed, e.size, e.codec = path, (hi << 32) | lo, off, size, size, 0
                entries.append(e)
        else:
            raise ValueError(f"{path}: pak version {major}.{minor} not handled")
    return entries, (major, minor, features)


def unpack(data, codec, limit):
    if codec == 0:
        return data[:limit] if limit else data
    if codec == 1:
        return inflate(data, limit)
    if codec == 2:
        return zstd_decompress(data, limit)
    raise ValueError(f"codec {codec}")


def read_entry(f, e, limit=None):
    # For the start of a file only the start of its compressed bytes (a big texture is hundreds of MB); if that isn't
    # enough to give `limit` bytes, all of it
    f.seek(e.offset)
    if limit and e.packed > 4 * limit + (1 << 20):
        try:
            out = unpack(f.read(4 * limit + (1 << 20)), e.codec, limit)
            if len(out) >= min(limit, e.size):
                return out
        except Exception:
            pass
        f.seek(e.offset)
    return unpack(f.read(e.packed), e.codec, limit)


def type_tag(data):
    tag = data[:4]
    if len(tag) < 4:
        return "(short)"
    if all(32 <= b < 127 or b == 0 for b in tag):
        return tag.rstrip(b"\0").decode("ascii") or "(zero)"
    return "0x" + tag[::-1].hex()


def find_paks(folders):
    """The paks of the game and of each DLC folder (its romfs), in the order they apply: a later one replaces a file
    an earlier one has."""
    if isinstance(folders, str):
        folders = [folders]
    paks = []
    for folder in folders:
        names = sorted(p for p in os.listdir(folder) if p.endswith(".pak"))
        if "re_chunk_000.pak" in names:  # the base game: the pak, then its patches in order
            names.remove("re_chunk_000.pak")
            names.insert(0, "re_chunk_000.pak")
        paks += [os.path.join(folder, p) for p in names]
    if not paks:
        sys.exit(f"no paks in {', '.join(folders)}")
    return paks


def control_offsets(data, most=8):
    out, at = [], data.find(CONTROL_MAGIC)
    while at >= 0 and len(out) < most:
        if at % 4 == 0:
            out.append(at)
        at = data.find(CONTROL_MAGIC, at + 4)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("romfs", nargs="+")
    ap.add_argument("--out", default=".")
    ap.add_argument("--deep", action="store_true")
    ap.add_argument("--samples", type=int, default=3)
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    report_path = os.path.join(args.out, "rise_shader_scan.txt")
    lines = []

    def say(text=""):
        print(text)
        lines.append(text)

    say(f"zstd: {'compression.zstd' if _zstd_std else 'zstandard' if _zstd_mod else _zstd_cli or 'none'}")
    files = {}
    for path in find_paks(args.romfs):
        entries, (major, minor, features) = read_pak(path)
        say(f"{os.path.basename(path)}: version {major}.{minor}, features {features:#x}, {len(entries)} files")
        for e in entries:
            files[e.hash] = e
    say(f"{len(files)} files once the patches are applied")

    by_type = collections.defaultdict(lambda: [0, 0, 0, 0])  # files, bytes, with a control section, with code
    hits, errors = [], collections.Counter()
    handles, start = {}, time.time()
    for n, e in enumerate(files.values(), 1):
        f = handles.get(e.pak) or handles.setdefault(e.pak, open(e.pak, "rb"))
        try:
            head = read_entry(f, e, HEAD_BYTES)
        except Exception as ex:
            errors[type(ex).__name__ + f" (codec {e.codec})"] += 1
            continue
        tag = type_tag(head)
        t = by_type[tag]
        t[0] += 1
        t[1] += e.size
        controls, code = head.count(CONTROL_MAGIC), CODE_MAGIC in head
        t[2] += controls > 0
        t[3] += code
        if controls or code:
            hits.append((e, tag, controls))
        if n % 2000 == 0:
            print(f"  {n}/{len(files)} files, {time.time() - start:.0f} s", file=sys.stderr)

    if args.deep:
        deep_types = {tag for _, tag, _ in hits}
        seen = {e.hash for e, _, _ in hits}
        for e in files.values():
            if e.hash in seen or e.size <= HEAD_BYTES:
                continue
            f = handles[e.pak]
            try:
                head = read_entry(f, e, 16)
                if type_tag(head) not in deep_types:
                    continue
                data = read_entry(f, e)
            except Exception:
                continue
            controls = data.count(CONTROL_MAGIC)
            if controls or CODE_MAGIC in data:
                hits.append((e, type_tag(data), controls))

    say()
    say("File types (files, MB, with a control section in the first 64 KB, with graphics code):")
    for tag, (count, size, controls, code) in sorted(by_type.items(), key=lambda kv: -kv[1][1]):
        mark = "  <--" if controls or code else ""
        say(f"  {tag:<12} {count:7} {size / 2**20:10.1f} {controls:7} {code:7}{mark}")
    if errors:
        say(f"Not read: {dict(errors)}")

    say()
    say(f"{len(hits)} files with shaders in them; the ones with the most control sections:")
    hits.sort(key=lambda h: -h[2])
    for e, tag, controls in hits[:40]:
        say(f"  {e.hash:016x} {tag:<10} {e.size:>10} bytes  {controls} control sections  ({os.path.basename(e.pak)})")

    for e, tag, _ in hits[:args.samples]:
        data = read_entry(handles[e.pak], e)
        offsets = control_offsets(data)
        say()
        say(f"{e.hash:016x} ({tag}, {len(data)} bytes): {data.count(CONTROL_MAGIC)} control sections, at {offsets}")
        say("  its first 128 bytes:")
        for k in range(0, min(128, len(data)), 16):
            say(f"    {k:06x}  {data[k:k + 16].hex(' ', 4)}")
        if offsets:
            at = offsets[0]
            say(f"  the 64 bytes before the first control section and its own first 32:")
            for k in range(max(0, at - 64), at + 32, 16):
                say(f"    {k:06x}  {data[k:k + 16].hex(' ', 4)}")
        name = os.path.join(args.out, f"shaders_{e.hash:016x}.bin")
        with open(name, "wb") as out:
            out.write(data[:64 << 20])
        say(f"  written to {name}")

    for h in handles.values():
        h.close()
    with open(report_path, "w") as f:
        f.write("\n".join(lines) + "\n")
    print(f"\nReport: {report_path} ({time.time() - start:.0f} s)")


if __name__ == "__main__":
    main()
