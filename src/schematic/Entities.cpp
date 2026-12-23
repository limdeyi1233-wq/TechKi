#include "schematic/Entities.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

#include "schematic/BlockEntities.h"
#include "schematic/BlockUpgrade.h"
#include "schematic/Names.h"
#include "schematic/Verify.h"

namespace lamium::schematic {

namespace {

using nbt::Compound;
using nbt::Tag;

constexpr std::size_t kMaxEntities = 4096;

std::string_view shortOf(std::string_view id) {
  if (const auto colon = id.find(':'); colon != std::string_view::npos) id.remove_prefix(colon + 1);
  return id;
}

const std::string *stringAt(const Compound &c, std::string_view name) {
  const Tag *t = c.find(name);
  return t ? t->asString() : nullptr;
}

bool number(const Tag &t, double &out) {
  if (const auto *f = std::get_if<float>(&t.value)) out = *f;
  else if (const auto *d = std::get_if<double>(&t.value)) out = *d;
  else if (const auto *i = std::get_if<std::int32_t>(&t.value)) out = *i;
  else return false;
  return std::isfinite(out);
}

/** The id of an item or block compound: Name / name (Bedrock), id / Name (Java). */
std::string idIn(const Compound *c) {
  if (!c) return {};
  for (std::string_view k : {"Name", "name", "id"})
    if (const auto *s = stringAt(*c, k); s && !s->empty()) return *s;
  return {};
}

} // namespace

void addEntity(McStructure &s, const Compound &c, const std::array<double, 3> &origin, const nbt::List *pos) {
  if (s.entities.size() >= kMaxEntities) return;
  const Compound *data = &c;
  if (const Tag *d = c.find("Data"); d && d->asCompound()) data = d->asCompound(); // WorldEdit 3: Id, Pos, Data{…}
  EntityInfo e;
  for (std::string_view k : {"identifier", "id", "Id"})
    if (const auto *id = stringAt(c, k); id && !id->empty()) {
      e.id = *id;
      break;
    }
  if (e.id.empty())
    if (const auto *id = stringAt(*data, "id")) e.id = *id;
  if (!pos)
    for (const Compound *holder : {&c, data})
      if (const Tag *t = holder->find("Pos"); t && !pos) pos = t->asList();
  if (e.id.empty() || !pos || pos->items.size() != 3) return;
  double p[3];
  for (int a = 0; a < 3; a++)
    if (!number(*pos->items[std::size_t(a)], p[a])) return;
  e.x = p[0] - origin[0], e.y = p[1] - origin[1], e.z = p[2] - origin[2];
  if (e.x < -1 || e.y < -1 || e.z < -1 || e.x > s.size.x + 1 || e.y > s.size.y + 1 || e.z > s.size.z + 1) return;
  if (const Tag *r = data->find("Rotation"))
    if (const nbt::List *l = r->asList(); l && !l->items.empty()) {
      double yaw = 0;
      if (number(*l->items[0], yaw)) e.yaw = float(yaw);
    }
  e.customName = textOf(data->find("CustomName"));
  const auto kind = shortOf(e.id);
  if (kind == "item" || kind == "item_frame" || kind == "glow_item_frame") {
    if (const Tag *t = data->find("Item"); t && t->asCompound()) {
      e.carries = idIn(t->asCompound());
      if (const Tag *damage = t->asCompound()->find("Damage"); damage && !e.carries.empty()) // Java's is in tag, or none
        e.carries = upgradeBedrockItem(std::move(e.carries), damage->asInt(0));
    }
  } else if (kind == "falling_block") {
    for (std::string_view k : {"FallingBlock", "Block", "BlockState"})
      if (const Tag *t = data->find(k); t && e.carries.empty()) e.carries = idIn(t->asCompound());
  }
  s.entities.push_back(std::move(e));
}

std::string entityName(const EntityInfo &e) {
  std::string kind(shortOf(e.id));
  static const std::unordered_map<std::string_view, std::string_view> kAlias = {
      {"villager_v2", "villager"}, {"zombie_villager_v2", "zombie_villager"}, {"ender_crystal", "end_crystal"},
      {"zombie_pigman", "zombified_piglin"}, {"evocation_illager", "evoker"}, {"fireworks_rocket", "firework_rocket"},
      {"chest_boat", "oak_chest_boat"}, {"boat", "oak_boat"}};
  if (const auto it = kAlias.find(kind); it != kAlias.end()) kind = std::string(it->second);
  static const std::unordered_map<std::string_view, std::string_view> kFixed = {
      {"item", "掉落物"},           {"xp_orb", "经验球"},         {"experience_orb", "经验球"},
      {"falling_block", "下落的方块"}, {"leash_knot", "拴绳结"},   {"area_effect_cloud", "药水云"},
      {"lightning_bolt", "闪电"},     {"npc", "NPC"},               {"tripod_camera", "相机"},
      {"oak_boat", "船"},             {"oak_chest_boat", "运输船"}, {"interaction", "交互实体"},
      {"marker", "标记"},             {"block_display", "方块展示实体"}, {"item_display", "物品展示实体"},
      {"text_display", "文本展示实体"}};
  std::string name;
  if (const auto it = kFixed.find(kind); it != kFixed.end()) name = std::string(it->second);
  // Mobs: the spawn egg's name without 「生成蛋」 (the item of the same id can be something else: chicken is 生鸡肉).
  if (name.empty())
    if (auto egg = zhName(kind + "_spawn_egg"); egg.ends_with("生成蛋"))
      name = std::string(egg.substr(0, egg.size() - std::string_view("生成蛋").size()));
  if (name.empty()) name = std::string(zhName(kind)); // minecarts, armour stands, boats, paintings, TNT…
  if (name.empty()) name = kind;
  if (!e.carries.empty()) name += "（" + displayName(e.carries) + "）";
  if (!e.customName.empty()) name += "「" + e.customName + "」";
  return name;
}

std::optional<EntityPlace> entityPlacement(std::string_view id) {
  const auto kind = shortOf(id);
  if (kind == "minecart" || kind == "hopper_minecart" || kind == "chest_minecart" || kind == "tnt_minecart" ||
      kind == "command_block_minecart")
    return EntityPlace{"minecraft:" + std::string(kind), true};
  if (kind == "armor_stand") return EntityPlace{"minecraft:armor_stand", false};
  if (kind == "ender_crystal" || kind == "end_crystal") return EntityPlace{"minecraft:end_crystal", false};
  return std::nullopt;
}

bool isEntityItem(std::string_view item) {
  const auto kind = shortOf(item);
  return kind.ends_with("minecart") || kind == "armor_stand" || kind == "end_crystal";
}

std::array<int, 3> entitySupport(const McStructure &s, const EntityInfo &e, bool onRail) {
  auto c = entityCell(e);
  c[0] = std::clamp(c[0], 0, s.size.x - 1);
  c[1] = std::clamp(c[1], 0, s.size.y - 1);
  c[2] = std::clamp(c[2], 0, s.size.z - 1);
  const auto blockAt = [&](int y) -> const BlockSpec * {
    const auto i = y >= 0 ? s.at(c[0], y, c[2]) : -1;
    return i >= 0 && std::size_t(i) < s.palette.size() ? &s.palette[std::size_t(i)] : nullptr;
  };
  const auto *in = blockAt(c[1]), *below = blockAt(c[1] - 1);
  if (onRail) { // on a slope it is up to a block higher than its rail
    if (!(in && isRail(in->name)) && below && isRail(below->name)) c[1]--;
  } else if (e.y - c[1] < 0.04 || !in || isReplaceable(in->name, &in->states)) {
    c[1]--;
  }
  return c;
}

std::string bedrockEntityId(std::string_view id) {
  const auto kind = shortOf(id);
  static const std::unordered_map<std::string_view, std::string_view> kJava = {
      {"villager", "villager_v2"},         {"zombie_villager", "zombie_villager_v2"},
      {"end_crystal", "ender_crystal"},    {"zombified_piglin", "zombie_pigman"},
      {"evoker", "evocation_illager"},     {"experience_orb", "xp_orb"},
      {"firework_rocket", "fireworks_rocket"}, {"snow_golem", "snow_golem"}};
  if (const auto it = kJava.find(kind); it != kJava.end()) return "minecraft:" + std::string(it->second);
  if (kind.ends_with("_chest_boat") || kind.ends_with("_chest_raft")) return "minecraft:chest_boat";
  if (kind.ends_with("_boat") || kind.ends_with("_raft")) return "minecraft:boat";
  return "minecraft:" + std::string(kind);
}

float placedYaw(float yaw, bool mirrorX, bool mirrorZ, int rot) {
  if (mirrorX) yaw = -yaw;
  if (mirrorZ) yaw = 180 - yaw;
  return yaw + 90.0f * float(rot & 3);
}

std::pair<double, double> entitySize(std::string_view id) {
  const auto kind = shortOf(id);
  if (kind.ends_with("minecart")) return {0.98, 0.7};
  if (kind.ends_with("boat") || kind.ends_with("raft")) return {1.4, 0.455};
  static const std::unordered_map<std::string_view, std::pair<double, double>> kSize = {
      {"armor_stand", {0.5, 1.975}},  {"allay", {0.35, 0.6}},        {"vex", {0.4, 0.8}},
      {"item", {0.25, 0.25}},          {"xp_orb", {0.25, 0.25}},      {"experience_orb", {0.25, 0.25}},
      {"falling_block", {0.98, 0.98}}, {"tnt", {0.98, 0.98}},         {"iron_golem", {1.4, 2.9}},
      {"snow_golem", {0.7, 1.9}},      {"enderman", {0.6, 2.9}},      {"endermite", {0.4, 0.3}},
      {"silverfish", {0.4, 0.3}},      {"shulker", {1.0, 1.0}},       {"ender_crystal", {2.0, 2.0}},
      {"end_crystal", {2.0, 2.0}},     {"chicken", {0.4, 0.7}},       {"cow", {0.9, 1.4}},
      {"mooshroom", {0.9, 1.4}},       {"pig", {0.9, 0.9}},           {"sheep", {0.9, 1.3}},
      {"horse", {1.4, 1.6}},           {"donkey", {1.4, 1.6}},        {"mule", {1.4, 1.6}},
      {"llama", {0.9, 1.87}},          {"goat", {0.9, 1.3}},          {"cat", {0.6, 0.7}},
      {"ocelot", {0.6, 0.7}},          {"wolf", {0.6, 0.85}},         {"fox", {0.6, 0.7}},
      {"rabbit", {0.4, 0.5}},          {"bee", {0.55, 0.5}},          {"frog", {0.5, 0.5}},
      {"axolotl", {0.75, 0.42}},       {"turtle", {1.2, 0.4}},        {"parrot", {0.5, 0.9}},
      {"bat", {0.5, 0.9}},             {"slime", {1.04, 1.04}},       {"magma_cube", {1.04, 1.04}},
      {"creeper", {0.6, 1.7}},         {"spider", {1.4, 0.9}},        {"cave_spider", {0.7, 0.5}},
      {"wither_skeleton", {0.7, 2.4}}, {"ghast", {4.0, 4.0}},         {"guardian", {0.85, 0.85}},
      {"elder_guardian", {2.0, 2.0}},  {"squid", {0.8, 0.8}},         {"glow_squid", {0.8, 0.8}},
      {"dolphin", {0.9, 0.6}},         {"cod", {0.5, 0.3}},           {"salmon", {0.7, 0.4}},
      {"tropical_fish", {0.5, 0.5}},   {"pufferfish", {0.5, 0.5}},    {"strider", {0.9, 1.7}},
      {"hoglin", {1.4, 1.4}},          {"warden", {0.9, 2.9}},        {"camel", {1.7, 2.375}},
      {"sniffer", {1.9, 1.75}},        {"panda", {1.3, 1.25}},        {"polar_bear", {1.4, 1.4}},
      {"armadillo", {0.7, 0.65}},      {"painting", {0.5, 0.5}},      {"item_frame", {0.75, 0.75}},
      {"glow_item_frame", {0.75, 0.75}}, {"leash_knot", {0.375, 0.5}}, {"wither", {0.9, 3.5}},
      {"ender_dragon", {16.0, 8.0}},   {"happy_ghast", {4.0, 4.0}},   {"copper_golem", {0.49, 0.98}}};
  if (const auto it = kSize.find(kind); it != kSize.end()) return it->second;
  return {0.6, 1.8};
}

} // namespace lamium::schematic
