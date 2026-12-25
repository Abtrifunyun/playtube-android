#!/bin/bash
set -e
export PATH="$HOME/playtube-deps/tools/bin:$PATH"
cd "$HOME/playtube-deps/libmpv-android/buildscripts"
for arch in "$@"; do
  log="$HOME/playtube-deps/build-$arch.log"
  echo "=== $arch start $(date +%T)"
  if ./build.sh ${CLEAN:+--clean} --arch "$arch" mpv >"$log" 2>&1; then
    echo "=== $arch done $(date +%T)"
  else
    echo "=== $arch FAILED $(date +%T), last lines of $log:"
    tail -40 "$log"
    exit 1
  fi
done
