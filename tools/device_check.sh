#!/usr/bin/env bash
# 手机上线后的一键状态核查（只读，不修改任何手机文件）。
# 用法：tools/device_check.sh  [ssh 别名，默认 op13]
set -u
HOST="${1:-op13}"
REMOTE=/storage/emulated/0/MHRise

ssh -o ConnectTimeout=8 -o BatchMode=yes "$HOST" "REMOTE=$REMOTE bash -s" <<'EOS'
set -u
echo "=== 1. 设备 ==="
getprop ro.product.model 2>/dev/null; getprop ro.build.version.sdk 2>/dev/null

echo
echo "=== 2. romfs 清单 ==="
if [ -d "$REMOTE/romfs" ]; then
  ls -la "$REMOTE/romfs" | head -30
else
  echo "romfs 目录不存在"; exit 1
fi

echo
echo "=== 3. 更新层判定（16.0.1 需要 patch_001~015）==="
miss=0
for i in 001 002 003 004 005 006 007 008 009 010 011 012 013 014 015; do
  f="$REMOTE/romfs/re_chunk_000.pak.patch_$i.pak"
  if [ -f "$f" ]; then
    printf "  OK   patch_%s  %s\n" "$i" "$(stat -c %s "$f")"
  else
    printf "  MISS patch_%s\n" "$i"; miss=$((miss+1))
  fi
done
echo "  缺失数: $miss"

echo
echo "=== 4. 存储空间 ==="
df -h /storage/emulated/0 2>/dev/null | tail -2

echo
echo "=== 5. 上次运行关键日志 ==="
LOG="$REMOTE/log.txt"
if [ -f "$LOG" ]; then
  ls -la "$LOG"
  grep -aE "reloj del juego|resolucion dinamica|ritmo de presentacion|NvnSubmit|draws omitidos|no existe|Player probe|RomFS" "$LOG" | tail -25
else
  echo "  无 log.txt"
fi

echo
echo "=== 6. 画质设置落盘 ==="
cat "$REMOTE/game_settings.txt" 2>/dev/null || echo "  无 game_settings.txt"
EOS
