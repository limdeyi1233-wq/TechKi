// Bill of materials for a structure: how many of each block (as items) it needs.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "schematic/McStructure.h"

namespace lamium::schematic {

struct MaterialLine {
  std::string name;     // "minecraft:stone"
  std::int64_t count = 0;
};

/**
 * Counts the blocks in structure layers yMin..yMax (inclusive, local y), the way they are placed as items:
 * the upper half of doors and tall plants and the head of beds are not counted, a double slab counts as
 * two slabs. Air, structure_void and empty cells are skipped. What containers hold is added (boxes in them
 * too). Sorted by count, most first.
 */
std::vector<MaterialLine> countMaterials(const McStructure &s, int yMin, int yMax,
                                        const std::vector<BlockSpec> *palette = nullptr);

/** Item a block is placed with and how many it takes ({"", 0} for air, upper halves, bed heads). */
std::pair<std::string, int> itemFor(const BlockSpec &block);

/**
 * Item the player holds to place a block, by game id: like itemFor, but with the item's own id where it
 * differs from the block's ("minecraft:redstone" for redstone_wire). {"", 0} also for blocks no item places
 * (flowing liquids, portals, piston heads). Still water and lava: their buckets. Fire and soul fire: flint and
 * steel (on the block under them).
 */
std::pair<std::string, int> heldItemFor(const BlockSpec &block);

/**
 * Items used to place a block but not used up (flint and steel lights fire and soul fire): one is enough, however
 * many blocks need it.
 */
bool keptItem(std::string_view item);

/** How many of an item make a stack: 64, 16 for signs and banners, 1 for buckets and beds. */
int stackSize(std::string_view item);

/**
 * "1 潜影盒 + 3 组 + 18" for 1938 of an item stacking to 64: a shulker box holds 27 stacks (1728), a stack
 * `stack` items; just the number below one stack. Items that do not stack count in boxes and single items.
 */
std::string stacksText(std::int64_t count, int stack = 64);

} // namespace lamium::schematic
