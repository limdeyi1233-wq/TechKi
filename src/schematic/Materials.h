// Bill of materials for a structure: how many of each block (as items) it needs.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "schematic/McStructure.h"

namespace lamium::schematic {

struct MaterialLine {
  std::string name;       // the item: "minecraft:redstone"
  std::int64_t count = 0;
  std::string block;      // a block it is for, "" for what containers hold
};

/**
 * Counts the blocks in structure layers yMin..yMax (inclusive, local y) as the items they are placed with (itemFor):
 * the upper half of doors and tall plants and the head of beds are not counted, a double slab counts as two slabs,
 * three candles as three. Air, structure_void and empty cells are skipped. What containers hold is added (boxes in
 * them too). Sorted by count, most first. creative: see heldItemFor.
 */
std::vector<MaterialLine> countMaterials(const McStructure &s, int yMin, int yMax,
                                        const std::vector<BlockSpec> *palette = nullptr, bool creative = true);

/**
 * Item the player holds to place a block, by game id ("minecraft:redstone" for redstone_wire), and how many it takes.
 * {"", 0} for air, upper halves, bed heads and blocks no item places (flowing liquids, portals, piston heads). Still
 * water and lava: their buckets. Fire and soul fire: flint and steel (on the block under them). Beds and banners are told
 * apart by colour ("minecraft:bed#11", see ItemKinds.h), without it when the structure does not say.
 * creative: farmland and dirt paths are items of their own; in survival they are made of dirt, with a hoe or a shovel.
 */
std::pair<std::string, int> heldItemFor(const BlockSpec &block, bool creative = true);

/** What a block is called and pictured as: a bed or banner whose colour is known as that item, others by their own name. */
std::string shownAs(const BlockSpec &block);

/** heldItemFor, but where a bed or banner of that colour is not there one of another colour (atHand): what to place now. */
std::pair<std::string, int> itemAtHandFor(const BlockSpec &block, bool creative, std::string_view held);

/**
 * The block (one of `blocks`, all the game has) that an item puts down, "" when it is none's. Where several are placed
 * with it: the kind like `from`, the block it is to stand in for (a double slab for a double slab, a wall sign for a
 * wall sign), and not one that only comes of it later (a powered repeater, flowing water).
 */
std::string blockForItem(std::string_view item, std::string_view from, const std::vector<std::string> &blocks);

/** Item to gather for a block and how many: heldItemFor, and the block's own name for barriers and light blocks. */
std::pair<std::string, int> itemFor(const BlockSpec &block, bool creative = true);

/** All the items a block takes: itemFor's, and the candle for a cake with a candle on it. */
std::vector<std::pair<std::string, int>> itemsFor(const BlockSpec &block, bool creative = true);

/** How many of its item a block is made of: a double slab two, candles, eggs and pickles up to four, snow up to eight… */
int piecesOf(std::string_view name, const StateMap &states);

/**
 * How many more pieces the world's block needs to become `want`: the second slab, more candles, eggs, layers of snow,
 * petals, the other sides of a vine, the candle on a cake. 0 when it is not a part of it: another block, whole already,
 * or with more than that.
 */
int piecesLeft(const BlockSpec &want, std::string_view have, const StateMap &haveStates);

/**
 * What of `want` is not there yet, to draw it: the other half of a double slab, the other sides of a vine. nullopt when
 * all of `want` may be drawn (more candles stand where the first ones do).
 */
std::optional<BlockSpec> restOf(const BlockSpec &want, std::string_view have, const StateMap &haveStates);

/** The item which those pieces are (piecesLeft), and how many. */
std::pair<std::string, int> nextItemFor(const BlockSpec &want, std::string_view have, const StateMap &haveStates,
                                        bool creative = true);

/**
 * Items used to place a block but not used up (flint and steel lights fire and soul fire): one is enough, however
 * many blocks need it.
 */
bool keptItem(std::string_view item);

/** How many of an item make a stack: 64, 16 for signs, banners and eggs, 1 for full buckets, beds, boxes and tools. */
int stackSize(std::string_view item);

/**
 * "1 潜影盒 + 3 组 + 18" for 1938 of an item stacking to 64: a shulker box holds 27 stacks (1728), a stack
 * `stack` items; just the number below one stack. Items that do not stack count in boxes and single items.
 */
std::string stacksText(std::int64_t count, int stack = 64);

} // namespace lamium::schematic
