#include "game/Memory.h"

#include "game/KnownVtables.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <memory>
#include <mutex>
#include <string_view>

namespace lamium::game {

namespace {

std::atomic<std::uint64_t> gGeneration{0};
std::atomic_bool gWanted{false};
std::mutex gNewestMutex;
std::shared_ptr<const ReadableMap> gNewest;

/** One line of /proc/self/maps ("7f00-8f00 r--p 00000000 fd:00 123   /path"): a readable range, or nothing. */
bool readableRange(std::string_view line, std::uintptr_t &lo, std::uintptr_t &hi) {
  std::size_t i = 0;
  const auto hex = [&](std::uintptr_t &v) {
    const std::size_t from = i;
    for (v = 0; i < line.size(); i++) {
      const char c = line[i];
      const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
      if (d < 0) break;
      v = v << 4 | std::uintptr_t(d);
    }
    return i > from;
  };
  if (!hex(lo) || i >= line.size() || line[i++] != '-' || !hex(hi) || i + 1 >= line.size() || line[i] != ' ') return false;
  if (line[i + 1] != 'r') return false;
  const auto has = [&](std::string_view what) { return line.find(what, i) != std::string_view::npos; };
  // Skip device mappings (GPU buffers etc.), where reads can fault or have side effects.
  if (has("/dev/") && !has("/dev/ashmem")) return false;
  return !has("[vvar") && !has("[vsyscall");
}

} // namespace

void ReadableMap::load() {
  mRanges.clear();
  mGeneration = ++gGeneration;
  const int fd = ::open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
  if (fd < 0) return;
  std::vector<char> buf(64 * 1024);
  std::size_t kept = 0; // the start of a line whose end was not read yet
  while (true) {
    const ssize_t n = ::read(fd, buf.data() + kept, buf.size() - kept);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    const std::string_view text(buf.data(), kept + std::size_t(n));
    std::size_t from = 0;
    for (std::size_t end; (end = text.find('\n', from)) != std::string_view::npos; from = end + 1) {
      std::uintptr_t lo, hi;
      if (!readableRange(text.substr(from, end - from), lo, hi)) continue;
      if (!mRanges.empty() && mRanges.back().second == lo) mRanges.back().second = hi;
      else mRanges.emplace_back(lo, hi);
    }
    kept = text.size() - from;
    if (kept == buf.size()) kept = 0; // no path is that long
    else std::memmove(buf.data(), buf.data() + from, kept);
  }
  ::close(fd);
}

bool ReadableMap::takeNewer() {
  std::shared_ptr<const ReadableMap> newest;
  {
    std::lock_guard lock(gNewestMutex);
    newest = gNewest;
  }
  if (!newest || newest->mGeneration <= mGeneration) return false;
  *this = *newest;
  return true;
}

void requestMap() { gWanted.store(true, std::memory_order_relaxed); }

void refreshMap() {
  static std::chrono::steady_clock::time_point next{}; // worker thread
  const auto now = std::chrono::steady_clock::now();
  if (now < next || !gWanted.exchange(false, std::memory_order_relaxed)) return;
  auto map = std::make_shared<ReadableMap>();
  map->load();
  next = std::chrono::steady_clock::now() + std::chrono::seconds(1);
  std::lock_guard lock(gNewestMutex);
  gNewest = std::move(map);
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
