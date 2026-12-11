// A Bedrock world, as a .mcworld or a world template (.mctemplate): a zip with the world's LevelDB in db/. The
// build in its overworld is read as a structure.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "schematic/McStructure.h"

namespace lamium::schematic {

/**
 * The live entries of a LevelDB whose key passes want: the tables (.ldb, .sst) and the logs (.log), by file name,
 * the newest write of each key (deleted keys left out). Blocks compressed with zlib (Bedrock) or not at all.
 * Throws LoadError.
 */
std::map<std::string, std::string> readLevelDb(const std::map<std::string, std::vector<std::uint8_t>> &files,
                                               const std::function<bool(std::string_view)> &want);

/** True for the keys structureFromWorld reads: the overworld's sub-chunks and block entities. */
bool isBuildKey(std::string_view key);

/**
 * The overworld's build: the blocks that are not natural ground (bedrock, dirt, grass, stone…, trees and plants)
 * in the group of chunks with the most of them, in the box around those, ground and air included.
 */
McStructure structureFromWorld(const std::map<std::string, std::string> &db);

/** A .mcworld or .mctemplate file. Throws LoadError. */
McStructure loadBedrockWorld(const std::filesystem::path &path);

} // namespace lamium::schematic
