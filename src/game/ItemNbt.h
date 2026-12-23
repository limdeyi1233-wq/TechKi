// Reads the items inside a container item (a shulker box) from the game's own NBT objects in memory: the
// stack's CompoundTag user data, its "Items" list, and each entry's "Slot", "Name", "Count"… Every read is checked
// against the readable memory and the objects' RTTI names, so a layout that differs gives nothing, not a crash.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <string>
#include <unordered_map>
#include <vector>

#include "game/Memory.h"

namespace lamium::game {

/** One stack inside a container item. */
struct ContainedItem {
  int slot = 0;
  std::string name; // "minecraft:potion"
  int count = 0;
  int damage = 0; // which potion, bed, banner…
  int wear = 0;   // how much of a tool is used up
  bool enchanted = false;
};

/**
 * What a container item holds, in the order of the slots. `compoundTag` is the item's user data, a CompoundTag: a
 * polymorphic Tag whose std::map<std::string, CompoundTagVariant> follows the vtable pointer. Not everything: only
 * names and counts, one after the other.
 */
std::vector<ContainedItem> containedItems(const ReadableMap &map, std::uintptr_t compoundTag, bool everything = true);

/** Adds the items a container item holds to `out` (item name -> count). Returns how many entries were read. */
int addContainedItems(const ReadableMap &map, std::uintptr_t compoundTag, std::unordered_map<std::string, int> &out);

/** The name the player gave the item, with the game's colour codes; empty: none, or not readable. */
std::string customName(const ReadableMap &map, std::uintptr_t compoundTag);

/** An IntTag's value in a CompoundTag (the item's "Damage"); nullopt when missing or not an IntTag. */
std::optional<int> intTag(const ReadableMap &map, std::uintptr_t compoundTag, std::string_view key);

} // namespace lamium::game
