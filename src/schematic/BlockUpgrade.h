// Blocks and items of files from older Bedrock versions, in the names and states the game has today.
#pragma once

#include "schematic/McStructure.h"

namespace lamium::schematic {

/**
 * Takes a block of a Bedrock file through what each version since b.version changed ("wool" + color to "white_wool", a
 * beehive's facing_direction to its direction…), as the game does with its own files. Version 0, for formats that do
 * not keep it: every change is looked for, but none that a block of today could be taken for. True when it changed.
 */
bool upgradeBedrockBlock(BlockSpec &b);

/** An item's name today: "minecraft:wool" with Damage 14 is "minecraft:red_wool". Without a namespace it gets the game's. */
std::string upgradeBedrockItem(std::string id, std::int64_t damage);

namespace detail { // BlockUpgradeData.cpp
extern const unsigned char kBlockUpgradesDeflated[];
extern const unsigned long kBlockUpgradesDeflatedSize;
extern const unsigned long kBlockUpgradesSize;
} // namespace detail

} // namespace lamium::schematic
