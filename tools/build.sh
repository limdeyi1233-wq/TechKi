#!/usr/bin/env bash
# Builds TechKi, TechKi 假人 and TechKi 平躺掉落物 for arm64-v8a: a package of each for every game version, with only that
# version's addresses (versions/<version>/) in it. The .levipack files go to dist/ (names: see tools/pack.py).
# Usage: tools/build.sh [path-to-android-ndk] [package…]
#   package: a game version (1.21.130), or all = one TechKi with every version in it; none given: all of these
set -euo pipefail
cd "$(dirname "$0")/.."

NDK="${1:-${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-${ANDROID_NDK_LATEST_HOME:-}}}}"
if [[ -z "$NDK" || ! -f "$NDK/build/cmake/android.toolchain.cmake" ]]; then
  echo "Android NDK not found: pass its path or set ANDROID_NDK_HOME" >&2
  exit 1
fi
packages=("${@:2}")
if [[ ${#packages[@]} -eq 0 ]]; then
  for dir in versions/*/; do packages+=("$(basename "$dir")"); done
  packages+=(all)
fi

cmake -S . -B build-android -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-28 \
  -DANDROID_STL=c++_shared \
  -DCMAKE_BUILD_TYPE=Release
targets=()
for p in "${packages[@]}"; do
  targets+=("techki_${p//./_}")
  [[ "$p" == all ]] || targets+=("techki_bot_${p//./_}" "techki_itemflat_${p//./_}")
done
cmake --build build-android --target "${targets[@]}"

python3 tools/pack.py "$(echo "$NDK"/toolchains/llvm/prebuilt/*/bin/llvm-strip)" build-android dist "${packages[@]}"
