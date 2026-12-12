// Compares the block the structure expects with the block in the world.
#pragma once

#include <string_view>

#include "schematic/McStructure.h"

namespace lamium::schematic {

enum class CellStatus {
  Unknown,    // not read yet
  Correct,    // right block, right states
  Missing,    // nothing there yet (air, water, grass and other blocks you can build over)
  WrongBlock, // a different block
  WrongState, // right block, wrong direction / half / other state
  Extra,      // the structure wants air here, the world has a block
};

/** Blocks that count as "nothing placed yet": air, liquids, short plants, snow layers. */
bool isReplaceable(std::string_view name);

/** Rails: the game turns them toward their neighbours when it places them, so they may need setting again. */
bool isRail(std::string_view name);

/**
 * Piston heads and blocks being pushed: there only while a piston is out, never placed. Empty counts as right, no
 * item places them, and they are not drawn as missing.
 */
bool comesByItself(std::string_view name);

/** "water" for water, flowing_water and bubble_column, "lava" for lava and flowing_lava, else empty. */
std::string_view liquidFamily(std::string_view name);

/** A still liquid block (liquid_depth 0): what a bucket places. */
bool isLiquidSource(const BlockSpec &b);

/** Palette index of the water a waterlogged block holds (second layer, structure coordinates), or -1. */
std::int32_t waterIn(const McStructure &s, int x, int y, int z);

/**
 * States that change by themselves in the world (leaf decay, updates) or with the redstone (power, a powered
 * rail, a locked hopper, an observer's pulse), never compared.
 */
bool isVolatileState(std::string_view key);

/**
 * The block's name with what the redstone or the machine running changes taken off: a lit furnace is a furnace,
 * an unlit redstone torch a redstone torch, a powered repeater an unpowered one (without "minecraft:").
 */
std::string_view runningName(std::string_view name);

/**
 * expected must already carry the placement's transformed states (transformStates).
 * Every state of the expected block must match; extra states in the world are ignored.
 */
CellStatus compareBlock(const BlockSpec &expected, std::string_view actualName, const StateMap &actualStates);

} // namespace lamium::schematic
