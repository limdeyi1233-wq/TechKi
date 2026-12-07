#!/usr/bin/env bash
# Builds libtechki.so / libtechki_bot.so / libtechki_itemflat.so for arm64-v8a and packs dist/techki.levipack,
# dist/techki-bot.levipack and dist/techki-itemflat.levipack.
# Usage: tools/build.sh [path-to-android-ndk]
set -euo pipefail
cd "$(dirname "$0")/.."

NDK="${1:-${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-${ANDROID_NDK_LATEST_HOME:-}}}}"
if [[ -z "$NDK" || ! -f "$NDK/build/cmake/android.toolchain.cmake" ]]; then
  echo "Android NDK not found: pass its path or set ANDROID_NDK_HOME" >&2
  exit 1
fi

cmake -S . -B build-android -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-28 \
  -DANDROID_STL=c++_shared \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-android --target techki techki_bot techki_itemflat

rm -rf dist/pack && mkdir -p dist/pack
cp manifest.json dist/pack/
cp build-android/libtechki.so dist/pack/
"$NDK"/toolchains/llvm/prebuilt/*/bin/llvm-strip --strip-unneeded dist/pack/libtechki.so
rm -f dist/techki.levipack
(cd dist/pack && python3 -c "import zipfile,sys; z=zipfile.ZipFile('../techki.levipack','w',zipfile.ZIP_DEFLATED); [z.write(f) for f in sys.argv[1:]]; z.close()" manifest.json libtechki.so)
echo "Built dist/techki.levipack"

# 假人模组
rm -rf dist/pack-bot && mkdir -p dist/pack-bot
cp bot/manifest.json dist/pack-bot/
cp build-android/libtechki_bot.so dist/pack-bot/
"$NDK"/toolchains/llvm/prebuilt/*/bin/llvm-strip --strip-unneeded dist/pack-bot/libtechki_bot.so
rm -f dist/techki-bot.levipack
(cd dist/pack-bot && python3 -c "import zipfile,sys; z=zipfile.ZipFile('../techki-bot.levipack','w',zipfile.ZIP_DEFLATED); [z.write(f) for f in sys.argv[1:]]; z.close()" manifest.json libtechki_bot.so)
echo "Built dist/techki-bot.levipack"

# 平躺掉落物模组
rm -rf dist/pack-itemflat && mkdir -p dist/pack-itemflat
cp itemflat/manifest.json dist/pack-itemflat/
cp build-android/libtechki_itemflat.so dist/pack-itemflat/
"$NDK"/toolchains/llvm/prebuilt/*/bin/llvm-strip --strip-unneeded dist/pack-itemflat/libtechki_itemflat.so
rm -f dist/techki-itemflat.levipack
(cd dist/pack-itemflat && python3 -c "import zipfile,sys; z=zipfile.ZipFile('../techki-itemflat.levipack','w',zipfile.ZIP_DEFLATED); [z.write(f) for f in sys.argv[1:]]; z.close()" manifest.json libtechki_itemflat.so)
echo "Built dist/techki-itemflat.levipack"
