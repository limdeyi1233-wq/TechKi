// What block entities add to a structure that TechKi shows: container contents (counted in the materials),
// sign text (drawn on the projection) and the colour of beds and banners (the ghost blocks' colour).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "nbt/Nbt.h"
#include "schematic/McStructure.h"

namespace lamium::schematic {

/**
 * Reads a block entity of a Bedrock file (Name, Count, FrontText, color): what it shows, and all of it for pasting
 * (BlockExtra::nbt), except piston arms and moving blocks, which hold world positions.
 */
BlockExtra readBlockEntity(const nbt::Compound &c);

/**
 * Reads a block entity of a Java file (id, count, front_text) at a cell holding `block` (already in Bedrock form).
 * BlockExtra::nbt gets what converts: containers' items (Bedrock ids, counts, names, enchantments, damage, boxes'
 * contents), container names, sign text, bed and banner colours; pairDx / pairDz say where a double chest's other
 * half is (0, 0: a single chest), and lead which half leads.
 */
BlockExtra readJavaBlockEntity(const nbt::Compound &c, const BlockSpec &block, int pairDx = 0, int pairDz = 0,
                               bool lead = false);

/** The Bedrock item for a Java item id ("minecraft:oak_door" -> "minecraft:wooden_door"), and its aux value. */
std::string javaItemToBedrock(std::string_view javaId, int *aux = nullptr);

/** Bedrock enchantment id for a Java enchantment ("minecraft:sharpness" -> 9), or -1. */
int bedrockEnchantment(std::string_view javaId);

/** Dye colour of a Java block name ("minecraft:red_bed" -> 14), 0..15 in Java order; -1 if none. */
int dyeFromName(std::string_view javaName);

/** 0xRRGGBB of a dye, 0..15 in Java order (0 white .. 15 black). */
std::uint32_t dyeRgb(int dye);

/** True for blocks whose colour comes from a block entity: beds and banners. */
bool takesColor(std::string_view bedrockName);

/** Text of a Java JSON text component ("\"hi\"", {"text":"hi","extra":[...]}); plain text as it is. */
std::string plainText(std::string_view json);

/**
 * What a block is that only its block entity tells (blockExtras): beds and banners get a palette entry for each colour
 * (BlockSpec::color), the heads of files from before 1.21.40, all one block there, one for each kind. Called by
 * loadStructure for every format.
 */
void splitByBlockEntity(McStructure &s);

} // namespace lamium::schematic
