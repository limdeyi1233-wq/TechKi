// Java edition block states -> Bedrock blocks, from the table in JavaBlocksData.cpp (minecraft-data, MIT).
#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "schematic/McStructure.h"

namespace lamium::schematic {

using JavaProps = std::map<std::string, std::string, std::less<>>;

struct JavaBlock {
  std::string name; // "minecraft:oak_stairs"
  JavaProps props;  // facing=north, half=top, ...
};

/** Splits "minecraft:oak_stairs[facing=north,half=top]" into a name and its properties. */
JavaBlock parseJavaState(std::string_view text);

struct Converted {
  BlockSpec block;
  bool waterlogged = false; // also needs water in the second layer
  bool exact = true;        // false when the properties did not all match and the closest state was taken
};

/**
 * The Bedrock block for a Java block state, or nullopt when the block is unknown. Properties the table does not
 * have (a newer or older Java version) fall back to the state of that block sharing the most of them.
 */
std::optional<Converted> javaToBedrock(const JavaBlock &java);

/**
 * A block of an older Bedrock file under the names this game version uses, as the table's Bedrock side has them:
 * "wool" + color as "white_wool" (planks, logs, slabs, stone… the same way), "direction" as
 * "minecraft:cardinal_direction", "facing_direction" as "minecraft:facing_direction" / "minecraft:cardinal_direction"
 * / "minecraft:block_face", "top_slot_bit" as "minecraft:vertical_half". Only into names the table has; anything
 * else stays. True when something changed.
 */
bool upgradeBedrockBlock(BlockSpec &b);

/** The item puts a block down ("minecraft:stone", "minecraft:redstone", "minecraft:repeater"…), by the table. */
bool isBlockItem(std::string_view item);

namespace detail {
extern const unsigned char kJavaBlocksDeflated[];
extern const unsigned long kJavaBlocksDeflatedSize;
extern const unsigned long kJavaBlocksSize;
} // namespace detail

} // namespace lamium::schematic
