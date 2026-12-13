// Java edition structure files, converted to Bedrock blocks: Litematica (.litematic), Sponge / WorldEdit
// (.schem, and .schematic files in that format), the structure block's .nbt, and StructGenPack's .sgpk.
#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include "schematic/McStructure.h"

namespace lamium::schematic {

/** True for the file extensions loadStructure reads (lower case, with the dot). */
bool isStructureFile(const std::filesystem::path &path);

/**
 * True for a structure file or another file whose first bytes look like one (NBT, gzip, SGPK): a download saved
 * as .bin or "x.litematic (1)" is still read. Hidden files are not.
 */
bool looksLikeStructure(const std::filesystem::path &path);

/** Undoes gzip when the data has a gzip header; otherwise returns it unchanged. Throws LoadError. */
std::vector<std::uint8_t> gunzipIfNeeded(std::vector<std::uint8_t> data);

McStructure parseLitematic(std::span<const std::uint8_t> nbt);
McStructure parseSpongeSchematic(std::span<const std::uint8_t> nbt);
McStructure parseJavaNbtStructure(std::span<const std::uint8_t> nbt);
/**
 * A header flag of .sgpk files TechKi writes (a bit the format leaves free; other readers skip flags): the palette is
 * Bedrock's, names and states as the game keeps them, even where no state has a number to tell.
 */
inline constexpr std::uint32_t kSgpkBedrockPalette = 1u << 16;
/** StructGenPack (.sgpk): Bedrock or Java palettes, several structures merged at their corners. */
McStructure parseSgpk(std::span<const std::uint8_t> data);

/** Reads any supported structure file, by its extension or else by its content. Throws LoadError. */
McStructure loadStructure(const std::filesystem::path &path);

} // namespace lamium::schematic
