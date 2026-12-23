// Safe-ish reads of game memory: readable ranges from /proc/self/maps, RTTI names, libc++ strings.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace lamium::game {

/** Android heap pointers carry a tag in the top byte (TBI / MTE); /proc/self/maps lists untagged addresses. */
inline std::uintptr_t untag(std::uintptr_t p) {
#ifdef __aarch64__
  return p & 0x00FFFFFFFFFFFFFFull;
#else
  return p; // the tests' computer looks at every bit: such an address is none there
#endif
}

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
  [[nodiscard]] bool readable(std::uintptr_t addr, std::size_t len) const {
    if (span(addr, len) == len) return true;
    mMissed = true;
    return false;
  }
  /** Whether something asked for since the last call was not in the map: in what is alive, memory newer than the map. */
  bool missed() const { return std::exchange(mMissed, false); }
  [[nodiscard]] bool empty() const { return mRanges.empty(); }

  /**
   * For looking through what another thread may be freeing just now (a world being left) and through words that may be
   * old pointers: from here on what is read are copies of whole pages, each made once, by the kernel, which tells where
   * nothing is any more instead of crashing. Memory that is still in use changes: off again when the search is done.
   */
  void careful(bool on);

  /** Copies n bytes at addr to to; false where they are not all readable. */
  bool copy(void *to, std::uintptr_t addr, std::size_t n) const { return readable(addr, n) && get(to, addr, n); }
  /** The text at addr up to the 0 at its end; empty when it is no plain text, or max or more long. */
  [[nodiscard]] std::string text(std::uintptr_t addr, std::size_t max) const;
  template <class T> [[nodiscard]] std::optional<T> read(std::uintptr_t addr) const {
    T v;
    if (!copy(&v, addr, sizeof(T))) return std::nullopt;
    return v;
  }

private:
  bool get(void *to, std::uintptr_t addr, std::size_t n) const; // of addresses in the map

  struct Pages;
  std::vector<std::pair<std::uintptr_t, std::uintptr_t>> mRanges; // sorted, merged
  std::uint64_t mGeneration = 0;
  mutable bool mMissed = false;
  std::shared_ptr<Pages> mPages; // while careful
};

/**
 * Reading the maps of a game with thousands of mappings takes tens of milliseconds. Threads that must not wait that
 * long (the server's, the renderer's) ask for a new map here and pick it up with takeNewer() when it is there. Any thread.
 */
void requestMap();
/** Worker thread, every round: reads a new map if one was asked for, at most once a second. */
void refreshMap();

/**
 * Copies n bytes at from to to by way of the kernel, which tells instead of crashing where nothing is any more: for
 * memory the game may have freed, and given back to the system, since any map was read. False when it is not all there.
 */
bool copyMemory(void *to, std::uintptr_t from, std::size_t n);

/** Mangled RTTI name of a polymorphic object ("5Block"), or empty if it does not look like one. */
std::string typeNameOf(const ReadableMap &map, std::uintptr_t object);

/**
 * Contents of a libc++ std::string at addr; nullopt if it does not look like one (max 256 chars; ASCII only, unless
 * what a player typed in any language is wanted).
 */
std::optional<std::string> readCxxString(const ReadableMap &map, std::uintptr_t addr, bool anyLanguage = false);

} // namespace lamium::game
