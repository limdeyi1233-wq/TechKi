// What block entities add to a structure that TechKi shows: container contents (counted in the materials), sign text
// (drawn on the projection), the colour of beds and banners and the way shulker boxes and heads face; and all of it as
// the game loads it, for pasting.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "nbt/Nbt.h"
#include "schematic/McStructure.h"

namespace lamium::schematic {

struct JavaBlock;

/**
 * Reads a block entity of a Bedrock file (Name, Count, FrontText, color): what it shows, and all of it for pasting
 * (BlockExtra::nbt), except moving blocks and pistons on their way, which hold world positions.
 */
BlockExtra readBlockEntity(const nbt::Compound &c);

/**
 * Reads a block entity of a Java file (id, count, front_text) at a cell holding `block` (already in Bedrock form).
 * BlockExtra::nbt gets what converts: containers' items (Bedrock ids, counts, names, enchantments, damage, boxes'
 * contents), container names, sign text, bed and banner colours, banner patterns, a crafter's slots switched off…;
 * pairDx / pairDz say where a double chest's other half is (0, 0: a single chest), and lead which half leads. With
 * java, the block as the file has it, also what Java keeps in its state (stateInBlockEntity).
 */
BlockExtra readJavaBlockEntity(const nbt::Compound &c, const BlockSpec &block, int pairDx = 0, int pairDz = 0,
                               bool lead = false, const JavaBlock *java = nullptr);

/**
 * True when Bedrock keeps part of this Java state in the block entity: the way a shulker box or a head on the floor
 * faces, a note block's pitch, the plant in a pot, a piston that is out, the colour of beds and banners, whether a
 * chest is half of a double one.
 */
bool stateInBlockEntity(const JavaBlock &java);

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
std::string plainText(std::string_view text);

/** Text of a name or a sign's line: a string as plainText takes it, or a text compound (Java 1.21.5+). */
std::string textOf(const nbt::Tag *t);

/**
 * What a block is that only its block entity tells (blockExtras): beds and banners get a palette entry for each colour
 * (BlockSpec::color), shulker boxes and heads on the floor one for each way they face (BlockSpec::turn), flower pots one
 * for each plant in them (BlockSpec::inside), the heads of files from before 1.21.40, all one block there, one for each
 * kind. Called by loadStructure for every format.
 */
void splitByBlockEntity(McStructure &s);

} // namespace lamium::schematic
