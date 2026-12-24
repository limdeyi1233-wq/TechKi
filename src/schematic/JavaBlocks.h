// Java edition block states -> Bedrock blocks, from the table in JavaBlocksData.cpp (minecraft-data, MIT).
#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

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
 * A block of Java's own ("minecraft:") that the table does not know, so a newer one. Both editions get those under the
 * same name, with the states their kind always had: "snow_brick_stairs" turn like "tuff_stairs".
 */
std::optional<Converted> newerJavaBlock(const JavaBlock &java);

/**
 * The item puts a block down ("minecraft:stone", "minecraft:redstone", "minecraft:repeater"…): by the table, and by the
 * blocks the game itself has once learnBlockItems was told of them (those Java does not have, those of newer versions).
 */
bool isBlockItem(std::string_view item);
/** The names of all blocks of the game that runs. */
void learnBlockItems(const std::vector<std::string> &blocks);

namespace detail {
extern const unsigned char kJavaBlocksDeflated[];
extern const unsigned long kJavaBlocksDeflatedSize;
extern const unsigned long kJavaBlocksSize;
} // namespace detail

} // namespace lamium::schematic
