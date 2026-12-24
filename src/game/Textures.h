// Block textures from the game's own resource pack (inside the APK the launcher runs), as overlay images.
#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <cstdint>
#include <string>
#include <vector>

#include "assets/Image.h"
#include "schematic/McStructure.h"

namespace lamium::game {

/**
 * Image id registered with the overlay for a block's side texture ("minecraft:oak_planks"); empty if
 * it cannot be found. The first call reads the game's resource lists (a few hundred ms): worker thread.
 */
std::string blockIcon(const std::string &blockName);

/**
 * Image id of an item as the inventory shows it ("minecraft:diamond_sword"; blocks as small 3D pictures), for TechKi's
 * own drawing only; empty if no picture was found. The damage value tells potions, arrows, beds and banners apart.
 */
std::string itemIcon(const std::string &itemName, int damage = 0);

/**
 * Folder where the user can put textures: .zip/.mcpack resource packs or loose .png/.tga files, in any
 * layout; they are matched by file name ("glass_white.png") and win over the game's own.
 */
void setTextureImportDir(const std::filesystem::path &dir);

/** Read the game's and the imported textures again on the next icon request. */
void reloadTextures();

/**
 * Counts how often textures were found only on a later look, after there were none (looked for again every 20 s): what
 * was made without them is worth making again when it changes. Worker thread.
 */
int texturesFoundLater();

/** Same order as render::TexFace: blocks.json up / down / side, a side by name, and front / back / beside it. */
enum class BlockFace { Up, Down, Side, North, South, East, West, Front, Back, Beside };

/**
 * A block face's texture averaged to detail x detail colours (0xAARRGGBB, rows from the top-left); empty if
 * the block has no texture. Cached per block, picture, face and detail.
 */
std::vector<std::uint32_t> blockFaceColors(const schematic::BlockSpec &block, BlockFace face, int detail);

/** A block face's texture in the block's state (the top square of animated strips); nullopt if the block has none. */
std::optional<assets::Image> blockFaceImage(const schematic::BlockSpec &block, BlockFace face);

/** A file of the game's own packs: which pack ("vanilla", "vanilla_1.21.0") and where in it. */
struct PackFile {
  std::string pack, path; // path: "models/entity/cow.geo.json"
  std::vector<std::uint8_t> data;
};

/**
 * Entity definitions and models of the game's packs (path containing "entity/" or starting with "models/", .json)
 * that pass want: plain APK entries and .brarchive entries, "vanilla" first, then the version overlays. Slow (reads
 * the files): worker thread.
 */
std::vector<PackFile> packFiles(const std::function<bool(const std::string &path)> &want);

/** A text file of the game's packs ("texts/zh_CN.lang"), of every pack that has it: the newest one's first. Worker thread. */
std::vector<std::string> packTexts(const std::string &path);

/** An image by its place in the packs ("textures/entity/cow/cow"): the newest pack's, else by file name. */
std::optional<assets::Image> packImage(const std::string &path);

/** One line about where textures come from, for the debug text. */
std::string texturesStatus();

/** Which APKs were looked at and what was in them, for the debug file. */
std::string texturesReport();

} // namespace lamium::game
