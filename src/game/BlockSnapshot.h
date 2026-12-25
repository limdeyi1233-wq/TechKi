// What was read of the world at a list of positions: the list with its look-up table is made once (on the thread that
// chooses the positions), a reading of it is one array. Reading 60,000 cells a second on the render thread this way
// allocates nothing for the single cells.
#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <utility>
#include <vector>

#include "game/BlockTag.h"
#include "schematic/Placement.h"

namespace lamium::game {

inline std::uint64_t packPos(int x, int y, int z) {
  return (std::uint64_t(std::uint32_t(x + (1 << 25)) & 0x3FFFFFF) << 38) |
         (std::uint64_t(std::uint32_t(y + 2048) & 0xFFF) << 26) | (std::uint64_t(std::uint32_t(z + (1 << 25)) & 0x3FFFFFF));
}

/** Positions to read, never changed once made. */
class CellList {
public:
  explicit CellList(std::vector<schematic::Vec3i> cells = {}) : mCells(std::move(cells)) {
    mTable.assign(std::bit_ceil(mCells.size() * 2 + 2), 0);
    for (std::size_t i = 0; i < mCells.size(); i++) {
      auto &entry = mTable[place(packed(i))];
      if (!entry) entry = std::uint32_t(i) + 1; // the first of the same ones
    }
  }

  [[nodiscard]] std::size_t size() const { return mCells.size(); }
  const schematic::Vec3i &operator[](std::size_t i) const { return mCells[i]; }

  /** Where the position (packPos) is in the list; size() if it is not. */
  [[nodiscard]] std::size_t find(std::uint64_t pos) const {
    const auto entry = mTable[place(pos)];
    return entry ? entry - 1 : mCells.size();
  }

private:
  [[nodiscard]] std::uint64_t packed(std::size_t i) const { return packPos(mCells[i].x, mCells[i].y, mCells[i].z); }
  /** The entry of the table that has the position, or the free one it would go into. */
  [[nodiscard]] std::size_t place(std::uint64_t pos) const {
    const auto mask = mTable.size() - 1;
    auto at = std::size_t((pos ^ pos >> 29) * 0x9E3779B97F4A7C15ull >> 32) & mask;
    while (mTable[at] && packed(mTable[at] - 1) != pos) at = (at + 1) & mask;
    return at;
  }

  std::vector<schematic::Vec3i> mCells;
  std::vector<std::uint32_t> mTable; // place in mCells + 1; 0: free. At least half of it is
};

/** The blocks one round of reading a list saw. BlockInfo pointers stay valid for the session. */
class BlockSnapshot {
public:
  /** `blocks`: one for each position of the list; null: not known. */
  BlockSnapshot(std::shared_ptr<const CellList> cells, std::vector<const BlockInfo *> blocks)
      : mCells(std::move(cells)), mBlocks(std::move(blocks)) {
    mBlocks.resize(mCells->size());
  }

  /** The block at a position (packPos); null: not known, or not one of the list. */
  [[nodiscard]] const BlockInfo *at(std::uint64_t pos) const {
    const auto i = mCells->find(pos);
    return i < mBlocks.size() ? mBlocks[i] : nullptr;
  }
  [[nodiscard]] const BlockInfo *at(int x, int y, int z) const { return at(packPos(x, y, z)); }

  /** Of how many positions the block is known. */
  [[nodiscard]] std::size_t known() const { return mBlocks.size() - std::size_t(std::count(mBlocks.begin(), mBlocks.end(), nullptr)); }

  [[nodiscard]] const std::shared_ptr<const CellList> &cells() const { return mCells; }
  /** The block at the i-th position of cells(). */
  const BlockInfo *operator[](std::size_t i) const { return mBlocks[i]; }

private:
  std::shared_ptr<const CellList> mCells;
  std::vector<const BlockInfo *> mBlocks;
};

/** The block at a position by the first of the snapshots that knows it; null ones are passed over. */
inline const BlockInfo *seenIn(std::initializer_list<const BlockSnapshot *> snapshots, std::uint64_t pos) {
  for (const auto *s : snapshots)
    if (const auto *info = s ? s->at(pos) : nullptr) return info;
  return nullptr;
}

} // namespace lamium::game
