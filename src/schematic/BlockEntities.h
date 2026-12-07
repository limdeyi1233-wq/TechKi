// What block entities add to a structure that TechKi shows: container contents (counted in the materials),
// sign text (drawn on the projection) and the colour of beds and banners (the ghost blocks' colour).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "nbt/Nbt.h"
#include "schematic/McStructure.h"

namespace lamium::schematic {

/** Reads a block entity in Bedrock (Name, Count, FrontText, color) or Java (id, count, front_text) form. */
BlockExtra readBlockEntity(const nbt::Compound &c);

/** Dye colour of a Java block name ("minecraft:red_bed" -> 14), 0..15 in Java order; -1 if none. */
int dyeFromName(std::string_view javaName);

/** 0xRRGGBB of a dye, 0..15 in Java order (0 white .. 15 black). */
std::uint32_t dyeRgb(int dye);

/** True for blocks whose colour comes from a block entity: beds and banners. */
bool takesColor(std::string_view bedrockName);

/** Text of a Java JSON text component ("\"hi\"", {"text":"hi","extra":[...]}); plain text as it is. */
std::string plainText(std::string_view json);

/**
 * Gives coloured beds and banners palette entries of their own (BlockSpec::color), from blockExtras. Called
 * by loadStructure for every format.
 */
void applyBlockColors(McStructure &s);

} // namespace lamium::schematic
