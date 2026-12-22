// What a block takes from the blocks around it: the sides fences and panes join, the corners stairs turn, and the
// half of a door that holds what the other half does not.
#pragma once

#include <string_view>

#include "schematic/McStructure.h"

namespace lamium::schematic {

/** Fences (not gates), glass panes, iron and copper bars: blocks with arms toward the blocks around them. */
bool joinsSides(std::string_view name);

/**
 * A state the game works out from the blocks around when it sets the block, since 1.26.51 (stair corners, the sides
 * fences and panes join) and 1.26.60 (redstone dust). Set before their neighbours are, such blocks end up half joined.
 */
bool isFittedState(std::string_view key);

/**
 * Stairs' "minecraft:corner" where the file does not have it (saved before 1.26.51), worked out from the structure's
 * blocks as the game does. One palette entry more for each way a stair is turned.
 */
void fillStairCorners(McStructure &s);

/**
 * Doors: a half as the game places it holds only part of the door (the lower one its direction and whether it is open,
 * the upper one its hinge). Gives each half what the other one holds.
 */
void joinDoorHalves(McStructure &s);

} // namespace lamium::schematic
