#include "game/Memory.h"

#include "game/KnownVtables.h"

#include <fcntl.h>
#include <sys/uio.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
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

struct ReadableMap::Pages {
  static constexpr std::size_t kSize = 4096; // a part of a page where those are larger
  struct Page {
    std::uintptr_t start = 1; // none
    bool there = false;
    std::array<std::uint8_t, kSize> bytes;
  };
  std::array<Page, 128> pages;
};

void ReadableMap::careful(bool on) { mPages = on ? std::make_shared<Pages>() : nullptr; }

bool ReadableMap::get(void *to, std::uintptr_t addr, std::size_t n) const {
  if (!mPages) {
    std::memcpy(to, reinterpret_cast<const void *>(addr), n);
    return true;
  }
  auto *out = static_cast<std::uint8_t *>(to);
  for (addr = untag(addr); n;) {
    const std::size_t at = addr % Pages::kSize, part = std::min(n, Pages::kSize - at);
    auto &page = mPages->pages[addr / Pages::kSize % mPages->pages.size()];
    if (page.start != addr - at) {
      page.start = addr - at;
      page.there = copyMemory(page.bytes.data(), page.start, Pages::kSize);
    }
    if (!page.there) return false;
    std::memcpy(out, page.bytes.data() + at, part);
    out += part, addr += part, n -= part;
  }
  return true;
}

std::string ReadableMap::text(std::uintptr_t addr, std::size_t max) const {
  std::string out;
  for (std::size_t n = span(addr, max); n; n--, addr++) {
    char c;
    if (!get(&c, addr, 1)) return {};
    if (!c) return out;
    if (c < 0x20 || c > 0x7e) return {};
    out += c;
  }
  return {};
}

bool copyMemory(void *to, std::uintptr_t from, std::size_t n) {
  from = untag(from);
  const iovec here{to, n}, game{reinterpret_cast<void *>(from), n};
  const auto got = ::process_vm_readv(::getpid(), &here, 1, &game, 1, 0);
  if (got >= 0 || errno == EFAULT) return got == ssize_t(n);
  // A phone whose kernel does not have it: through a pipe, a part at a time that it holds in any case.
  static std::mutex mutex;
  static int fds[2] = {-1, -1};
  std::lock_guard lock(mutex);
  if (fds[0] < 0 && ::pipe2(fds, O_CLOEXEC | O_NONBLOCK) != 0) return false;
  for (std::size_t at = 0; at < n;) {
    const auto in = ::write(fds[1], reinterpret_cast<const void *>(from + at), std::min<std::size_t>(n - at, 4096));
    if (in <= 0 || ::read(fds[0], static_cast<std::uint8_t *>(to) + at, std::size_t(in)) != in) return false;
    at += std::size_t(in);
  }
  return true;
}

std::string typeNameOf(const ReadableMap &map, std::uintptr_t object) {
  auto vptr = map.read<std::uintptr_t>(object);
  if (!vptr || (*vptr & 7)) return {};
  auto typeinfo = map.read<std::uintptr_t>(*vptr - 8);
  if (typeinfo && !*typeinfo) return std::string(knownTypeName(*vptr)); // no RTTI in this build: the known tables
  if (!typeinfo || (*typeinfo & 7)) return {};
  auto name = map.read<std::uintptr_t>(*typeinfo + 8);
  if (!name) return {};
  return map.text(*name & ~(std::uintptr_t(1) << 63), 128); // the bit: non-unique RTTI flag on some ABIs
}

std::optional<std::string> readCxxString(const ReadableMap &map, std::uintptr_t addr, bool anyLanguage) {
  std::array<std::uint8_t, 24> b;
  if (!map.copy(b.data(), addr, b.size())) return std::nullopt;
  const auto text = [&](const char *s, std::size_t n) -> std::optional<std::string> {
    if (s[n] != 0) return std::nullopt;
    for (std::size_t i = 0; i < n; i++)
      if (const auto c = static_cast<unsigned char>(s[i]); c < 0x20 || c == 0x7f || (c > 0x7f && !anyLanguage)) return std::nullopt;
    return std::string(s, n);
  };
  if ((b[0] & 1) == 0) { // short: size << 1 in the first byte, characters follow
    const std::size_t n = b[0] >> 1;
    if (n > 22) return std::nullopt;
    return text(reinterpret_cast<const char *>(b.data() + 1), n);
  }
  // Long: capacity (its encoding differs between libc++ versions), size, where the characters are.
  std::uint64_t size;
  std::uintptr_t data;
  std::memcpy(&size, b.data() + 8, 8);
  std::memcpy(&data, b.data() + 16, 8);
  std::array<char, 257> s;
  if (size > 256 || size < 23 || !map.copy(s.data(), data, size + 1)) return std::nullopt;
  return text(s.data(), size);
}

} // namespace lamium::game
