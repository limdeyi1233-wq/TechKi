#!/usr/bin/env bash
# Runs the three mods' own checks on real game libraries, on this computer: maps each libminecraftpe.so as the loader
# would and calls the code that finds and hooks the game's functions (the hooks are only recorded). For a new game
# version, and after changing anything that depends on the version. Run tools/build.sh once before: it fetches the
# preloader's headers. Nothing of the game runs: that a feature works still has to be tried on a phone.
# Usage: tools/check_game.sh <libminecraftpe.so>…
set -euo pipefail
if [[ $# -eq 0 ]]; then
  sed -n '2,/^set /{/^set /d;s/^# \{0,1\}//;p}' "$0"
  exit 2
fi
root="$(cd "$(dirname "$0")/.." && pwd)"
cmake -S "$root" -B "$root/build-check" -G Ninja -DCMAKE_BUILD_TYPE=Release > /dev/null
cmake --build "$root/build-check" --target techki_realcheck
bad=0
for lib in "$@"; do
  "$root/build-check/techki_realcheck" "$lib" || bad=1
  echo
done
exit $bad
