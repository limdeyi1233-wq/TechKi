#include "schematic/Materials.h"

#include "schematic/Entities.h"
#include "schematic/Verify.h"

#include <algorithm>
#include <string_view>
#include <unordered_map>

namespace lamium::schematic {

namespace {

bool stateIs(const BlockSpec &b, const char *key, std::int32_t value) {
  auto it = b.states.find(key);
  if (it == b.states.end()) return false;
  const auto *v = std::get_if<std::int32_t>(&it->second);
  return v && *v == value;
}

} // namespace

std::pair<std::string, int> itemFor(const BlockSpec &b) {
  if (b.isAir() || b.isVoid() || comesByItself(b.name)) return {{}, 0};
  if (stateIs(b, "upper_block_bit", 1) || stateIs(b, "head_piece_bit", 1)) return {{}, 0};
  if (const auto liquid = liquidFamily(b.name); !liquid.empty()) { // a bucket for still liquid; flowing comes by itself
    if (!isLiquidSource(b)) return {{}, 0};
    return {"minecraft:" + std::string(liquid) + "_bucket", 1};
  }
  std::string name = b.name;
  // Fire: lit with flint and steel on the block under it (on soul sand or soul soil it is soul fire)
  if (name == "minecraft:fire" || name == "minecraft:soul_fire") return {"minecraft:flint_and_steel", 1};
  // minecraft:double_stone_block_slab -> minecraft:stone_block_slab, minecraft:oak_double_slab -> minecraft:oak_slab
  if (auto p = name.find("double_stone_block_slab"); p != std::string::npos) {
    name.erase(p, 7);
    return {name, 2};
  }
  if (auto p = name.find("_double_slab"); p != std::string::npos) {
    name.replace(p, 12, "_slab");
    return {name, 2};
  }
  if (auto p = name.find("double_slab"); p != std::string::npos) {
    name.replace(p, 11, "slab");
    return {name, 2};
  }
  return {name, 1};
}

std::pair<std::string, int> heldItemFor(const BlockSpec &b) {
  auto [name, n] = itemFor(b);
  if (name.empty()) return {name, n};
  constexpr std::string_view kNs = "minecraft:";
  if (name.compare(0, kNs.size(), kNs) != 0) return {name, n};
  std::string id = name.substr(kNs.size());
  static const std::unordered_map<std::string_view, std::string_view> kItems = {
      {"redstone_wire", "redstone"},
      {"unpowered_repeater", "repeater"},
      {"powered_repeater", "repeater"},
      {"unpowered_comparator", "comparator"},
      {"powered_comparator", "comparator"},
      {"lit_redstone_lamp", "redstone_lamp"},
      {"unlit_redstone_torch", "redstone_torch"},
      {"lit_furnace", "furnace"},
      {"lit_blast_furnace", "blast_furnace"},
      {"lit_smoker", "smoker"},
      {"lit_redstone_ore", "redstone_ore"},
      {"lit_deepslate_redstone_ore", "deepslate_redstone_ore"},
      {"daylight_detector_inverted", "daylight_detector"},
      {"tripwire", "string"},
      {"trip_wire", "string"},
      {"wheat", "wheat_seeds"},
      {"carrots", "carrot"},
      {"potatoes", "potato"},
      {"beetroot", "beetroot_seeds"},
      {"pumpkin_stem", "pumpkin_seeds"},
      {"melon_stem", "melon_seeds"},
      {"cocoa", "cocoa_beans"},
      {"sweet_berry_bush", "sweet_berries"},
      {"reeds", "sugar_cane"},
      {"cave_vines", "glow_berries"},
      {"cave_vines_head_with_berries", "glow_berries"},
      {"cave_vines_body_with_berries", "glow_berries"},
      {"bamboo_sapling", "bamboo"},
      {"pitcher_crop", "pitcher_pod"},
      {"torchflower_crop", "torchflower_seeds"},
      {"standing_sign", "oak_sign"},
      {"wall_sign", "oak_sign"},
      {"standing_banner", "banner"},
      {"wall_banner", "banner"},
      {"lava_cauldron", "cauldron"},
      {"powder_snow", "powder_snow_bucket"},
  };
  if (!liquidFamily(b.name).empty()) return {name, n}; // the bucket
  static const std::string_view kNone[] = {
      "portal", "end_portal",
      "end_gateway", "piston_arm_collision", "sticky_piston_arm_collision", "moving_block",
      "frosted_ice", "light_block", "barrier", "structure_void", "air"};
  for (auto k : kNone)
    if (id == k) return {{}, 0};
  if (auto it = kItems.find(id); it != kItems.end()) return {std::string(kNs) + std::string(it->second), n};
  // spruce_standing_sign / spruce_wall_sign -> spruce_sign (hanging signs keep their name)
  for (std::string_view suffix : {std::string_view("_standing_sign"), std::string_view("_wall_sign")})
    if (id.size() > suffix.size() && id.compare(id.size() - suffix.size(), suffix.size(), suffix) == 0 &&
        id.find("hanging") == std::string::npos)
      return {std::string(kNs) + id.substr(0, id.size() - suffix.size()) + "_sign", n};
  return {name, n};
}

std::vector<MaterialLine> countMaterials(const McStructure &s, int yMin, int yMax, const std::vector<BlockSpec> *palette) {
  if (!palette || palette->size() != s.palette.size()) palette = &s.palette;
  yMin = std::max(yMin, 0);
  yMax = std::min(yMax, s.size.y - 1);
  std::vector<std::int64_t> perPalette(s.palette.size(), 0);
  for (int x = 0; x < s.size.x; x++)
    for (int y = yMin; y <= yMax; y++)
      for (int z = 0; z < s.size.z; z++) {
        const auto i = s.at(x, y, z);
        if (i >= 0 && std::size_t(i) < perPalette.size()) perPalette[std::size_t(i)]++;
      }
  std::unordered_map<std::string, std::int64_t> byName;
  for (std::size_t i = 0; i < perPalette.size(); i++) {
    if (!perPalette[i]) continue;
    auto [name, n] = itemFor((*palette)[i]);
    if (n) byName[name] += perPalette[i] * n;
  }
  for (auto &[name, count] : byName)
    if (keptItem(name)) count = 1; // one flint and steel lights them all
  // The water of waterlogged blocks: a bucket each.
  if (!s.waterLayer.empty())
    for (int x = 0; x < s.size.x; x++)
      for (int y = yMin; y <= yMax; y++)
        for (int z = 0; z < s.size.z; z++) {
          if (waterIn(s, x, y, z) >= 0) byName["minecraft:water_bucket"]++;
        }
  // Entities put down with an item (minecarts, armour stands, end crystals): one each.
  for (const auto &e : s.entities) {
    const int y = std::clamp(entityCell(e)[1], 0, s.size.y - 1);
    if (y < yMin || y > yMax) continue;
    if (const auto place = entityPlacement(e.id)) byName[place->item]++;
  }
  // What containers in those layers hold (and the boxes inside them).
  for (const auto &[cell, extra] : s.blockExtras) {
    const int y = s.position(cell)[1];
    if (y < yMin || y > yMax) continue;
    for (const auto &[item, n] : extra.items) byName[item] += n;
  }
  std::vector<MaterialLine> out;
  out.reserve(byName.size());
  for (auto &[name, count] : byName) out.push_back({name, count});
  std::sort(out.begin(), out.end(), [](const MaterialLine &a, const MaterialLine &b) {
    return a.count != b.count ? a.count > b.count : a.name < b.name;
  });
  return out;
}

bool keptItem(std::string_view item) { return item == "minecraft:flint_and_steel" || item == "flint_and_steel"; }

int stackSize(std::string_view item) {
  auto ends = [&](std::string_view s) { return item.size() >= s.size() && item.substr(item.size() - s.size()) == s; };
  if (ends("_bucket") || ends(":bed") || ends("_bed") || ends(":cake") || ends("minecart")) return 1;
  if (ends(":armor_stand")) return 16;
  if (ends("_sign") || ends(":banner") || ends("_banner")) return 16;
  return 64;
}

std::string stacksText(std::int64_t count, int stack) {
  stack = std::max(stack, 1);
  const std::int64_t box = 27LL * stack; // a shulker box: 27 slots
  if (count < stack || (stack == 1 && count < box)) return std::to_string(count);
  std::string out;
  auto add = [&](std::int64_t n, const char *unit) {
    if (!n) return;
    if (!out.empty()) out += " + ";
    out += std::to_string(n) + unit;
  };
  add(count / box, " 潜影盒");
  if (stack > 1) add(count % box / stack, " 组");
  add(count % (stack > 1 ? stack : box), "");
  return out;
}

} // namespace lamium::schematic
