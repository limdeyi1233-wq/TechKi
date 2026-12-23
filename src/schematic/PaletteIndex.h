// Every block state the game knows, by name, for finding the exact one a structure cell needs.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "schematic/McStructure.h"

namespace lamium::schematic {

class PaletteIndex {
public:
  /** handle: the game's Block object (opaque here). */
  void add(std::string name, StateMap states, std::uintptr_t handle);

  struct Match {
    std::uintptr_t handle = 0;
    bool exact = false; // every state of the structure matched (else: the closest one, state names differ)
  };

  /**
   * The permutation with all of want's states. Those that placing does not decide (isPlacedState) are matched when
   * possible but not required; those want does not name are the block's first ones. nullopt when the game has no block
   * of that name.
   */
  [[nodiscard]] std::optional<Match> find(const BlockSpec &want) const;

  /** Another for each index: the one of the next world may come to the address this one had. */
  [[nodiscard]] std::uint64_t serial() const { return mSerial; }
  [[nodiscard]] std::size_t size() const { return mCount; }
  [[nodiscard]] std::size_t names() const { return mByName.size(); }

  /** Handles of blocks that count as nothing placed yet (air, water, grass…). */
  [[nodiscard]] std::vector<std::uintptr_t> replaceable() const;

  /** Handles of every state of the blocks whose name passes keep. */
  [[nodiscard]] std::vector<std::uintptr_t> handlesWhere(bool (*keep)(std::string_view name)) const;
  /** Handles of every state of the blocks that have a state whose name passes keep. */
  [[nodiscard]] std::vector<std::uintptr_t> handlesWithState(bool (*keep)(std::string_view key)) const;
  [[nodiscard]] bool contains(std::uintptr_t handle) const { return mByHandle.contains(handle); }
  /** The names of all blocks, in no order. */
  [[nodiscard]] std::vector<std::string> allNames() const;
  /** The name of the block with this handle ("" if not one of them). */
  [[nodiscard]] const std::string &nameOf(std::uintptr_t handle) const;
  /**
   * The same block in another state, one that placing does not decide where there is one (a bed taken, a pot's update
   * bit); 0 when it has only one.
   */
  [[nodiscard]] std::uintptr_t anotherState(std::uintptr_t handle) const;
  /** The block with this handle, as a spec; nullopt if not one of them. */
  [[nodiscard]] std::optional<BlockSpec> specOf(std::uintptr_t handle) const;

private:
  struct Entry {
    StateMap states;
    std::uintptr_t handle;
  };
  std::unordered_map<std::string, std::vector<Entry>> mByName;
  // handle -> its node in mByName (nodes stay put when the map grows) and its index there
  std::unordered_map<std::uintptr_t, std::pair<const std::pair<const std::string, std::vector<Entry>> *, std::size_t>>
      mByHandle;
  std::size_t mCount = 0;
  static inline std::atomic<std::uint64_t> sIndexes = 0;
  std::uint64_t mSerial = ++sIndexes;
};

} // namespace lamium::schematic
