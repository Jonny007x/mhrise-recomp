#!/usr/bin/env python3
"""用新的 classes.dex 替换 base.apk 中的旧 dex，其余条目原样保留（含压缩方式）。"""
import zipfile, shutil, sys
from pathlib import Path

stage = Path(r"C:/Users/Anubis/WorkBuddy/2026-12-01-13-11-13/mhrise-jp-1601/build/apk")
src = stage / "base.apk"
new_dex = stage / "classes.dex"
out = stage / "base_baseonly.apk"

if not src.exists() or not new_dex.exists():
    sys.exit("缺少输入文件")

replaced = False
with zipfile.ZipFile(src, "r") as zin, zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as zout:
    for info in zin.infolist():
        data = zin.read(info.filename)
        if info.filename == "classes.dex":
            data = new_dex.read_bytes()
            replaced = True
        zout.writestr(info, data)
    if not replaced:
        zi = zipfile.ZipInfo("classes.dex")
        zi.compress_type = zipfile.ZIP_DEFLATED
        zout.writestr(zi, new_dex.read_bytes())

print("输出:", out, out.stat().st_size, "字节")
with zipfile.ZipFile(out) as z:
    for n in ("classes.dex", "resources.arsc", "AndroidManifest.xml"):
        i = z.getinfo(n)
        print(f"  {n}: {i.file_size} bytes, compress={i.compress_type}")
