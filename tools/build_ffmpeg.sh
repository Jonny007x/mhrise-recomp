#!/usr/bin/env bash
# Builds a minimal static FFmpeg (MP4 demuxer + H.264/AAC parsers, LGPL only) for arm64 Android into
# third_party/ffmpeg-android/. Only libavformat is used at run time (to read the game's videos when Android's own
# extractor finds no tracks); decoding stays in MediaCodec. Run once, before tools/build_apk.sh. If this folder is
# missing the APK still builds, just without the FFmpeg fallback.
# Construye un FFmpeg mínimo y estático (demuxer MP4, LGPL) para arm64 en third_party/ffmpeg-android/.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}}"
NDK="${NDK_DIR:-$SDK/ndk/28.2.13676358}"
WIN=0
case "$(uname -s)" in
  Darwin) HOST_TAG=darwin-x86_64 ;;
  MINGW*|MSYS*|CYGWIN*) HOST_TAG=windows-x86_64; WIN=1 ;;
  *) HOST_TAG=linux-x86_64 ;;
esac
TCB="$NDK/toolchains/llvm/prebuilt/$HOST_TAG"
[ -d "$TCB" ] || { echo "NDK not found: $NDK" >&2; exit 1; }

VER=9.0.2  # same as gu-native
SHA=8c3850283eb25fa026482078a04051e0be17347b09ef81a0849bec15a96e002e
TP="$ROOT/third_party"
SRC="$TP/ffmpeg-src"
OUT="$TP/ffmpeg-android"
BUILD="$TP/ffmpeg-build"
API=30
JOBS="${JOBS:-$(getconf _NPROCESSORS_ONLN 2> /dev/null || echo 4)}"

[ -f "$OUT/lib/libavformat.a" ] && { echo "ffmpeg: already built ($OUT)"; exit 0; }

mkdir -p "$TP"
if [ ! -d "$SRC" ]; then
  tmp="$TP/ffmpeg-dl"
  mkdir -p "$tmp"
  curl -fsSL -o "$tmp/ffmpeg.tar.xz" "https://ffmpeg.org/releases/ffmpeg-$VER.tar.xz"
  echo "$SHA  $tmp/ffmpeg.tar.xz" | (shasum -a 256 -c - 2> /dev/null || sha256sum -c -)
  if [ "$WIN" = 1 ]; then
    # Git Bash's tar cannot read xz; Python's tarfile can.
    python - "$tmp" "$SRC" "$VER" <<'PY'
import os, sys, tarfile
tmp, src, ver = sys.argv[1:4]
with tarfile.open(os.path.join(tmp, 'ffmpeg.tar.xz'), 'r:xz') as t:
    t.extractall(tmp)
os.rename(os.path.join(tmp, 'ffmpeg-' + ver), src)
PY
  else
    tar xf "$tmp/ffmpeg.tar.xz" -C "$tmp"
    mv "$tmp/ffmpeg-$VER" "$SRC"
  fi
  rm -rf "$tmp"
fi

export PATH="$TCB/bin:$PATH"
# On Windows there is rarely a host C compiler (no cc/gcc in Git Bash) and configure dies with "Host compiler lacks
# C11 support" on the host-cc probe. Nothing host-side is built (--disable-programs), and the probe only compiles and
# links, so the NDK cross compiler is a valid stand-in for that check.
HOSTCC_ARGS=()
case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*) HOSTCC_ARGS+=(--host-cc="aarch64-linux-android$API-clang") ;;
esac
rm -rf "$BUILD" "$OUT"
mkdir -p "$BUILD" "$OUT"
cd "$BUILD"
"$SRC/configure" --prefix="$OUT" \
  --enable-cross-compile --target-os=android --arch=aarch64 \
  --cc="aarch64-linux-android$API-clang" --cxx="aarch64-linux-android$API-clang++" \
  --ar=llvm-ar --nm=llvm-nm --ranlib=llvm-ranlib --strip=llvm-strip \
  --sysroot="$TCB/sysroot" --enable-pic "${HOSTCC_ARGS[@]}" \
  --disable-everything --disable-programs --disable-doc --disable-network --disable-autodetect \
  --disable-debug --disable-avdevice --disable-avfilter --disable-swscale --disable-swresample \
  --enable-static --disable-shared --enable-protocol=file --enable-demuxer=mov \
  --enable-parser=h264,aac --enable-decoder=h264,aac > configure.log 2>&1 \
  || { tail -30 configure.log; exit 1; }
if [ "$WIN" = 1 ]; then
  # make.exe is native and comes from the NDK (Git Bash ships none), and it cannot follow the POSIX absolute paths
  # configure wrote into the generated Makefile and ffbuild/config.mak: rewrite them as c:/... first.
  export PATH="$NDK/prebuilt/windows-x86_64/bin:$PATH"
  sed -i -E '1s|^include /([a-zA-Z])/|include \1:/|' Makefile
  sed -i -E 's|^(SRC_PATH|prefix)=/([a-zA-Z])/|\1=\2:/|' ffbuild/config.mak
fi
make -j"$JOBS" install-libs install-headers > build.log 2>&1 || { tail -40 build.log; exit 1; }
if [ "$WIN" = 1 ]; then
  # On Windows install-headers leaves libavutil out and does not copy the generated avconfig.h/config.h; without them
  # libavcodec/avcodec.h fails on libavutil/samplefmt.h when nnsdk is compiled.
  cp "$SRC"/libavutil/*.h "$OUT/include/libavutil/"
  cp "$SRC"/libavcodec/*.h "$OUT/include/libavcodec/"
  cp "$SRC"/libavformat/*.h "$OUT/include/libavformat/"
  cp "$BUILD"/config.h "$OUT/include/"
  cp "$BUILD"/libavutil/avconfig.h "$OUT/include/libavutil/"
fi
echo "ffmpeg: ok -> $OUT"
