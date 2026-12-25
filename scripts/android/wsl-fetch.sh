#!/bin/bash
set -e
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
recipes_commit=d36e3ce544d43d109941bccb61ba1b132676baf2
ndk_url=https://dl.google.com/android/repository/android-ndk-r30-linux.zip
ndk_bytes=738633529
meson_version=1.12.1

work="$HOME/playtube-deps"
tools="$work/tools"
mkdir -p "$work" "$tools/bin"
cd "$work"
if [ ! -f "$tools/meson-$meson_version/meson.py" ]; then
  wget -nv -O - "https://github.com/mesonbuild/meson/releases/download/$meson_version/meson-$meson_version.tar.gz" | tar -xz -C "$tools"
  printf '#!/bin/sh\nexec python3 %s/meson-%s/meson.py "$@"\n' "$tools" "$meson_version" > "$tools/bin/meson"
  chmod +x "$tools/bin/meson"
fi
echo "meson $("$tools/bin/meson" --version)"
[ -d libmpv-android ] || git clone --quiet https://github.com/jarnedemeulemeester/libmpv-android.git
git -C libmpv-android checkout --quiet "$recipes_commit"
cd libmpv-android/buildscripts
. ./include/depinfo.sh

cp "$here/recipes/mbedtls.sh" scripts/mbedtls.sh
chmod +x scripts/mbedtls.sh

ndk_dir="sdk/android-sdk-linux/ndk/$v_ndk"
if [ ! -d "$ndk_dir" ]; then
  mkdir -p sdk/android-sdk-linux/ndk
  wget -nv -O sdk/ndk.zip "$ndk_url"
  got=$(stat -c %s sdk/ndk.zip)
  if [ "$got" != "$ndk_bytes" ]; then
    echo "NDK download is $got bytes, expected $ndk_bytes"
    exit 1
  fi
  unzip -q sdk/ndk.zip -d sdk/ndk-unpack
  mv sdk/ndk-unpack/android-ndk-r30 "$ndk_dir"
  rmdir sdk/ndk-unpack
  rm sdk/ndk.zip
fi
grep -q "Pkg.Revision = $v_ndk" "$ndk_dir/source.properties"
echo "NDK $v_ndk ready"

mkdir -p sdk/bin
if [ ! -f sdk/bin/gas-preprocessor.pl ]; then
  wget -nv -O sdk/bin/gas-preprocessor.pl https://github.com/FFmpeg/gas-preprocessor/raw/master/gas-preprocessor.pl
  chmod +x sdk/bin/gas-preprocessor.pl
fi

./include/download-deps.sh
echo "sources:"
ls deps
du -sh deps sdk
