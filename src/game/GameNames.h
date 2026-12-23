// What the game's Block and Item objects are, remembered by their address. The game makes its blocks and items anew for
// every world it opens, so an address seen in one world may hold another block in the next: each look checks the object.
#pragma once

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <unordered_map>

#include "game/BlockTag.h"
#include "game/Memory.h"

namespace lamium::game {

/** One per thread (or lock). */
class BlockCache {
public:
  /**
   * The block at `block`, which the game has just given us (it is alive); null when it cannot be read. The BlockInfo
   * stays valid for good, and equal blocks are one BlockInfo, in every world.
   */
  const BlockInfo *get(const ReadableMap &map, std::uintptr_t block);
  /** How many different blocks were seen. */
  [[nodiscard]] std::size_t kinds() const { return mInfos.size(); }
  [[nodiscard]] std::size_t tagOffset() const { return mTags.tagOffset(); }

private:
  struct Less {
    bool operator()(const BlockInfo &a, const BlockInfo &b) const {
      return a.name != b.name ? a.name < b.name : a.states < b.states;
    }
  };
  struct Seen {
    BlockMark mark;
    const BlockInfo *info = nullptr;
  };
  BlockTagReader mTags;
  std::unordered_map<std::uintptr_t, Seen> mSeen;
  std::set<BlockInfo, Less> mInfos;
};

/** One per thread (or lock). */
class ItemNames {
public:
  /** "minecraft:stone" for the Item object at `item`; empty when none can be read (an old map: ask for a new one). */
  std::string get(const ReadableMap &map, std::uintptr_t item);

private:
  struct Seen {
    std::string name;
    std::size_t at = 0; // where in the Item it is
  };
  std::unordered_map<std::uintptr_t, Seen> mSeen;
  std::unordered_map<std::uintptr_t, std::uint64_t> mWaiting; // whose name was not in the map, and which map that was
};

} // namespace lamium::game
