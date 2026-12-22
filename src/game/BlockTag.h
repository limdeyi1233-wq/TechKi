// Reads a game Block's name and states from its serialization tag (a CompoundTag inside the Block).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "game/Memory.h"
#include "schematic/McStructure.h"

namespace lamium::game {

/** A block as the game describes it: full name and states, from its serialization tag. */
struct BlockInfo {
  std::string name; // "minecraft:oak_stairs"
  schematic::StateMap states;
};

/** Tells the Block at an address from another one there later: its tag's entries and the hash of what they say. */
struct BlockMark {
  std::uintptr_t entries = 0;
  std::uint64_t hash = 0;
  bool operator==(const BlockMark &) const = default;
};

/** Finds where Block keeps its tag on first use, then reads blocks. One per thread. */
class BlockTagReader {
public:
  bool read(const ReadableMap &map, std::uintptr_t block, BlockInfo &out);
  [[nodiscard]] std::size_t tagOffset() const { return mOffset; }
  /** Of a Block that is alive, once one was read. The hash is right behind the tag, in every version (checked in code). */
  [[nodiscard]] BlockMark markOf(std::uintptr_t block) const;

private:
  std::size_t mOffset = SIZE_MAX;
};

} // namespace lamium::game
