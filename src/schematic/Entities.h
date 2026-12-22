// Entities saved with a structure (mobs, minecarts, armour stands…): read from the file, named and sized for the
// projection. They are only shown: the printer and the paste never make them.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <cmath>
#include <utility>

#include "nbt/Nbt.h"
#include "schematic/McStructure.h"

namespace lamium::schematic {

/**
 * Adds one saved entity to s: id from "identifier" (Bedrock) / "id" (Java) / "Id" (WorldEdit), feet from "Pos" minus
 * origin (or from pos when given). Skipped without an id or a position, or more than a block outside the structure.
 */
void addEntity(McStructure &s, const nbt::Compound &c, const std::array<double, 3> &origin,
               const nbt::List *pos = nullptr);

/** What to call an entity: "悦灵", "漏斗矿车", "掉落物（钻石）", "盔甲架「门卫」". */
std::string entityName(const EntityInfo &e);

/** The Bedrock id of an entity, for its model ("minecraft:villager" from a Java file -> "minecraft:villager_v2"). */
std::string bedrockEntityId(std::string_view id);

/** Which way an entity faces once the structure is mirrored, then turned clockwise rot quarters (like toPlaced). */
float placedYaw(float yaw, bool mirrorX, bool mirrorZ, int rot);

/**
 * How Easy Place puts an entity down, as a player would: with this item, clicking the rail it is on (minecarts) or the
 * top of the block under it (armour stands, end crystals), see entitySupport. nullopt for the rest.
 */
struct EntityPlace {
  std::string item; // "minecraft:hopper_minecart"
  bool onRail = false;
};
std::optional<EntityPlace> entityPlacement(std::string_view id);

/** Whether an item is one entityPlacement uses. */
bool isEntityItem(std::string_view item);

/** The cell an entity stands in (its feet, a hair up so a stand on a block top is in the cell above). */
inline std::array<int, 3> entityCell(const EntityInfo &e) {
  return {int(std::floor(e.x)), int(std::floor(e.y + 0.01)), int(std::floor(e.z))};
}

/**
 * What an entity (one that entityPlacement knows) is put on, as a cell of the structure: the rail a minecart is on, or
 * the block a stand or a crystal stands on. That is the one below its cell, or the one in it when that does not fill
 * it: a slab, a carpet, a chest.
 */
std::array<int, 3> entitySupport(const McStructure &s, const EntityInfo &e, bool onRail);

/** Width and height of an entity's box, in blocks. */
std::pair<double, double> entitySize(std::string_view id);

} // namespace lamium::schematic
