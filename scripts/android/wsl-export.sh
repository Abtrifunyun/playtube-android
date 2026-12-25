#!/bin/bash
set -e
scripts="$HOME/playtube-deps/libmpv-android/buildscripts"
dst="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)/deps"
. "$scripts/include/depinfo.sh"
readelf=$(echo "$scripts/sdk/android-sdk-linux/ndk/$v_ndk/toolchains/llvm/prebuilt/"*/bin/llvm-readelf)

for abi in "$@"; do
  p="$scripts/prefix/$abi"
  if [ ! -f "$p/lib/libmpv.so" ]; then
    echo "no finished build for $abi"
    exit 1
  fi
  mkdir -p "$dst/$abi/lib" "$dst/$abi/include" "$dst/jniLibs/$abi"
  for name in mpv libavcodec libavutil libswscale libavformat libswresample libavfilter curl mbedtls psa fribidi; do
    if [ -d "$p/include/$name" ]; then
      cp -rL "$p/include/$name" "$dst/$abi/include/"
    fi
  done
  for lib in libcurl.a libmbedtls.a libmbedx509.a libmbedcrypto.a libfribidi.a; do
    cp -L "$p/lib/$lib" "$dst/$abi/lib/"
  done
  for so in "$p"/lib/libmpv.so "$p"/lib/libav*.so "$p"/lib/libsw*.so "$p"/lib/libpostproc.so; do
    [ -f "$so" ] || continue
    out="$dst/$abi/lib/$(basename "$so")"
    cp -L "$so" "$out"
    HIDE="$HOME" perl -pi -e 'BEGIN { binmode STDIN; $h = $ENV{HIDE}; $r = "/" . ("x" x (length($h) - 1)); } s/\Q$h\E/$r/g' "$out"
    cp "$out" "$dst/jniLibs/$abi/"
  done
  echo "=== $abi"
  ls -l "$dst/jniLibs/$abi" | awk 'NR>1 {printf "%12d  %s\n", $5, $9}'
  for so in "$dst/jniLibs/$abi"/*.so; do
    echo "--- $(basename "$so")"
    "$readelf" -d "$so" | grep -E 'SONAME|NEEDED' | sed 's/.*\(SONAME\|NEEDED\)[^[]*/  \1 /'
  done
done
