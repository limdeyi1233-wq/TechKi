#include "game/Memory.h"

#include "game/KnownVtables.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>

namespace lamium::game {

void ReadableMap::load() {
  mRanges.clear();
  FILE *f = std::fopen("/proc/self/maps", "re");
  if (!f) return;
  char line[512];
  while (std::fgets(line, sizeof(line), f)) {
    std::uintptr_t lo = 0, hi = 0;
    char perms[5] = {};
    if (std::sscanf(line, "%" SCNxPTR "-%" SCNxPTR " %4s", &lo, &hi, perms) != 3) continue;
    if (perms[0] != 'r') continue;
    // Skip device mappings (GPU buffers etc.), where reads can fault or have side effects.
    if (std::strstr(line, "/dev/") && !std::strstr(line, "/dev/ashmem")) continue;
    if (std::strstr(line, "[vvar") || std::strstr(line, "[vsyscall")) continue;
    if (!mRanges.empty() && mRanges.back().second == lo) mRanges.back().second = hi;
    else mRanges.emplace_back(lo, hi);
  }
  std::fclose(f);
}

std::size_t ReadableMap::span(std::uintptr_t addr, std::size_t want) const {
  addr = untag(addr);
  auto it = std::upper_bound(mRanges.begin(), mRanges.end(), addr,
                             [](std::uintptr_t a, const auto &r) { return a < r.first; });
  if (it == mRanges.begin()) return 0;
  --it;
  if (addr >= it->second) return 0;
  return std::min<std::size_t>(it->second - addr, want);
}

std::string typeNameOf(const ReadableMap &map, std::uintptr_t object) {
  auto vptr = map.read<std::uintptr_t>(object);
  if (!vptr || (*vptr & 7)) return {};
  auto typeinfo = map.read<std::uintptr_t>(*vptr - 8);
  if (typeinfo && !*typeinfo) return std::string(knownTypeName(*vptr)); // no RTTI in this build: the known tables
  if (!typeinfo || (*typeinfo & 7)) return {};
  auto name = map.read<std::uintptr_t>(*typeinfo + 8);
  if (!name) return {};
  const std::uintptr_t p = *name & ~(std::uintptr_t(1) << 63); // non-unique RTTI flag on some ABIs
  const std::size_t n = map.span(p, 128);
  std::string out;
  for (std::size_t i = 0; i < n; i++) {
    const char c = reinterpret_cast<const char *>(p)[i];
    if (!c) return out;
    if (c < 0x20 || c > 0x7e) return {};
    out += c;
  }
  return {};
}

std::optional<std::string> readCxxString(const ReadableMap &map, std::uintptr_t addr) {
  if (!map.readable(addr, 24)) return std::nullopt;
  const auto *b = reinterpret_cast<const std::uint8_t *>(addr);
  auto printable = [](const char *s, std::size_t n) {
    for (std::size_t i = 0; i < n; i++)
      if (s[i] < 0x20 || s[i] > 0x7e) return false;
    return true;
  };
  if ((b[0] & 1) == 0) { // short: size << 1 in the first byte, characters follow
    const std::size_t n = b[0] >> 1;
    if (n > 22) return std::nullopt;
    const char *s = reinterpret_cast<const char *>(b + 1);
    if (s[n] != 0 || !printable(s, n)) return std::nullopt;
    return std::string(s, n);
  }
  std::uint64_t cap, size;
  std::uintptr_t data;
  std::memcpy(&cap, b, 8);
  std::memcpy(&size, b + 8, 8);
  std::memcpy(&data, b + 16, 8);
  (void)cap; // its encoding differs between libc++ versions
  if (size > 256 || size < 23 || !map.readable(data, size + 1)) return std::nullopt;
  const char *s = reinterpret_cast<const char *>(data);
  if (s[size] != 0 || !printable(s, size)) return std::nullopt;
  return std::string(s, size);
}

} // namespace lamium::game
