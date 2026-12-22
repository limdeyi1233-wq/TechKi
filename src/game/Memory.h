// Safe-ish reads of game memory: readable ranges from /proc/self/maps, RTTI names, libc++ strings.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace lamium::game {

/** Android heap pointers carry a tag in the top byte (TBI / MTE); /proc/self/maps lists untagged addresses. */
inline std::uintptr_t untag(std::uintptr_t p) { return p & 0x00FFFFFFFFFFFFFFull; }

/** Readable ranges of the process, from /proc/self/maps. */
class ReadableMap {
public:
  void load();
  /** Takes the newest map refreshMap() has read, if it is newer than this one; true if it did. */
  bool takeNewer();
  /** Larger for a map read later (0: never read). */
  [[nodiscard]] std::uint64_t generation() const { return mGeneration; }
  /** Contiguous readable bytes from addr, at most want. */
  [[nodiscard]] std::size_t span(std::uintptr_t addr, std::size_t want) const;
  [[nodiscard]] bool readable(std::uintptr_t addr, std::size_t len) const { return span(addr, len) == len; }
  [[nodiscard]] bool empty() const { return mRanges.empty(); }

  template <class T> [[nodiscard]] std::optional<T> read(std::uintptr_t addr) const {
    if (!readable(addr, sizeof(T))) return std::nullopt;
    T v;
    std::memcpy(&v, reinterpret_cast<const void *>(addr), sizeof(T));
    return v;
  }

private:
  std::vector<std::pair<std::uintptr_t, std::uintptr_t>> mRanges; // sorted, merged
  std::uint64_t mGeneration = 0;
};

/**
 * Reading the maps of a game with thousands of mappings takes tens of milliseconds. Threads that must not wait that
 * long (the server's, the renderer's) ask for a new map here and pick it up with takeNewer() when it is there. Any thread.
 */
void requestMap();
/** Worker thread, every round: reads a new map if one was asked for, at most once a second. */
void refreshMap();

/** Mangled RTTI name of a polymorphic object ("5Block"), or empty if it does not look like one. */
std::string typeNameOf(const ReadableMap &map, std::uintptr_t object);

/** Contents of a libc++ std::string at addr; nullopt if it does not look like one (max 256 chars). */
std::optional<std::string> readCxxString(const ReadableMap &map, std::uintptr_t addr);

} // namespace lamium::game
