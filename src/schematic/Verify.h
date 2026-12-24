// Compares the block the structure expects with the block in the world.
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "schematic/McStructure.h"
#include "schematic/Placement.h"

namespace lamium::schematic {

enum class CellStatus {
  Unknown,    // not read yet
  Correct,    // right block, right states
  Missing,    // nothing there yet (air, water, grass and other blocks you can build over), or only a part of it
  WrongBlock, // a different block
  WrongState, // right block, wrong direction / half / other state; or one that still has to become it (stepLeft)
  Extra,      // the structure wants air here, the world has a block
};

/**
 * Blocks one places another right into, as the game does it: air, liquids, grass, vines, lichen, fire, a first layer of
 * snow (states: null when not known)… They count as "nothing placed yet".
 */
bool isReplaceable(std::string_view name, const StateMap *states = nullptr);

/**
 * What grows, falls or flows there by itself: grass, ferns, snow, water… (and air). Where the projection has it, nothing
 * is missing without it; where it wants air, it is not in the way.
 */
bool isWild(std::string_view name);

/** Rails: the game turns them toward their neighbours when it places them, so they may need setting again. */
bool isRail(std::string_view name);

/**
 * Piston heads and blocks being pushed: there only while a piston is out, never placed. Empty counts as right, no
 * item places them, and they are not drawn as missing.
 */
bool comesByItself(std::string_view name);

/** "water" for water, flowing_water and bubble_column, "lava" for lava and flowing_lava, else empty. */
std::string_view liquidFamily(std::string_view name);

/** A block that can hold water (kelp and the like, always in water, aside): a water bucket used on it pours into the block
 * itself, whichever side is clicked. */
bool holdsWater(std::string_view name);

/** A still liquid block (liquid_depth 0): what a bucket places. */
bool isLiquidSource(const BlockSpec &b);

/** Palette index of the water a waterlogged block holds (second layer, structure coordinates), or -1. */
std::int32_t waterIn(const McStructure &s, int x, int y, int z);

/** Where the arm of the piston in this cell of the structure is: the cell in front of it, if the piston is out there.
 *  Empty when it is not, when the arm is cut off, and for any other block. */
std::optional<Vec3i> pistonArm(const McStructure &s, int x, int y, int z);

/**
 * Whether placing a block decides this state of it: its direction, half, whether it is open, how many candles… Only
 * these are compared and shown. The rest comes by itself: redstone and machines, growth, and what the game works out
 * from the blocks around (stair corners, the sides fences and walls join); or it is not to be seen (which way a plain
 * quartz block lies, the hinge in a door's lower half).
 */
bool isPlacedState(const BlockSpec &b, std::string_view key);

/**
 * The block as it is once what was going on when the file was saved is over: a button let go, a pressure plate with
 * nobody on it, an observer between two pulses, a bed nobody sleeps in… In the game only a tick queued by the event itself
 * ends these states: put down with them, a block keeps them for good (a button that stays pressed, a bed that is always
 * occupied). What the redstone around decides (levers, rails, dispensers…) stays as it is.
 */
BlockSpec atRest(BlockSpec b);

/** Turned that far round a block is still the same: an anvil half way, a bell hanging from above any way. */
enum class Turns { All, Half, None }; // every direction differs; opposite ones do not; none do
Turns turnsThatCount(const BlockSpec &b);

/**
 * The block's name with what the redstone or the machine running changes taken off: a lit furnace is a furnace,
 * an unlit redstone torch a redstone torch, a powered repeater an unpowered one (without "minecraft:"). So is what is
 * planted as one block and grows into another: a bamboo shoot is bamboo.
 */
std::string_view runningName(std::string_view name);

/**
 * Whether the game itself made the world's block of the expected one, with nobody touching it: grass or mycelium spread
 * to the dirt, copper went on oxidising, an amethyst bud grew.
 */
bool becameByItself(std::string_view expected, std::string_view actual);

/**
 * Whether the world's block grew into a place that is empty in the projection (or has only water) out of what the
 * projection has near there: sugar cane, cactus, bamboo, kelp and vines get longer, melons and pumpkins come off their
 * stems, a chorus plant branches, amethyst buds come out of budding amethyst. `at` tells what the projection has that
 * far from the place, nullptr outside of it.
 */
bool grewThere(std::string_view actual, const std::function<const BlockSpec *(int dx, int dy, int dz)> &at);
/** Whether grewThere() can be true of this block at all in a projection of these: one of them is what it grows out of. */
bool canHaveGrown(std::string_view actual, const std::vector<BlockSpec> &palette);

/** What the world's block still needs to be the expected one, when that is not another block. */
enum class Step { None, Hoe, Shovel, Grass, Oxidise }; // dirt for farmland, for a path; grass or mycelium not there yet; fresher copper
Step stepLeft(std::string_view expected, std::string_view actual);

/**
 * The states placing decides (isPlacedState) that the world's block of the same kind has otherwise; expected must
 * already carry the placement's transform (transformStates). States this game version's block does not have, from a
 * file saved in a newer or older game, do not count.
 */
std::vector<std::string> wrongStates(const BlockSpec &expected, const StateMap &actualStates);

/**
 * expected must already carry the placement's transformed states. Which states count: wrongStates. A block that is only
 * begun (one slab of a double slab, one of three candles) is Missing: piecesLeft in Materials.h says how much of it.
 */
CellStatus compareBlock(const BlockSpec &expected, std::string_view actualName, const StateMap &actualStates);

} // namespace lamium::schematic
