#include "schematic/Materials.h"

#include "schematic/Entities.h"
#include "schematic/ItemKinds.h"
#include "schematic/Verify.h"

#include <algorithm>
#include <array>
#include <bit>
#include <optional>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace lamium::schematic {

namespace {

constexpr std::string_view kNs = "minecraft:";

std::string_view shortName(std::string_view n) { return n.starts_with(kNs) ? n.substr(kNs.size()) : n; }

const std::int32_t *number(const StateMap &states, std::string_view key) {
  const auto it = states.find(key);
  return it == states.end() ? nullptr : std::get_if<std::int32_t>(&it->second);
}

bool stateIs(const BlockSpec &b, std::string_view key, std::int32_t value) {
  const auto *v = number(b.states, key);
  return v && *v == value;
}

/** One more than a state that counts from 0, at most `most`. */
int counted(const StateMap &states, std::string_view key, int most) {
  const auto *v = number(states, key);
  return v ? std::clamp(*v, 0, most - 1) + 1 : 1;
}

/** Vines, lichen, sculk veins, resin: the sides of their cell they are on, one bit each. */
std::optional<std::uint32_t> sidesOf(std::string_view n, const StateMap &states) {
  const bool vine = n == "vine";
  if (!vine && n != "glow_lichen" && n != "sculk_vein" && n != "resin_clump") return std::nullopt;
  const auto *v = number(states, vine ? "vine_direction_bits" : "multi_face_direction_bits");
  return v ? std::uint32_t(*v) & (vine ? 15u : 63u) : 0;
}

/** Where "double_" stands in a double slab's name (oak_double_slab, double_cut_copper_slab), or npos. */
std::size_t doubleAt(std::string_view n) {
  return n.find("slab") == std::string_view::npos ? std::string_view::npos : n.find("double_");
}
constexpr std::size_t kDouble = 7; // letters in "double_"

/** The candle of a cake with a candle on it: "white_candle" of white_candle_cake; "" for other blocks. */
std::string_view candleOfCake(std::string_view n) {
  constexpr std::string_view kCake = "candle_cake";
  return n.ends_with(kCake) ? n.substr(0, n.size() - 5) : std::string_view();
}

} // namespace

int piecesOf(std::string_view name, const StateMap &states) {
  const auto n = shortName(name);
  if (doubleAt(n) != std::string_view::npos) return 2;
  if (n.ends_with("candle")) return counted(states, "candles", 4);
  if (n == "sea_pickle") return counted(states, "cluster_count", 4);
  if (n == "snow_layer") return counted(states, "height", 8);
  if (n == "pink_petals" || n == "wildflowers" || n == "leaf_litter") return counted(states, "growth", 4);
  if (n == "turtle_egg") {
    const auto it = states.find("turtle_egg_count");
    const auto *v = it == states.end() ? nullptr : std::get_if<std::string>(&it->second);
    return !v ? 1 : *v == "two_egg" ? 2 : *v == "three_egg" ? 3 : *v == "four_egg" ? 4 : 1;
  }
  if (const auto sides = sidesOf(n, states)) return std::max(1, std::popcount(*sides));
  return 1;
}

int piecesLeft(const BlockSpec &want, std::string_view have, const StateMap &haveStates) {
  const auto w = shortName(want.name), h = shortName(have);
  if (w == h) {
    if (const auto wanted = sidesOf(w, want.states)) {
      const auto there = sidesOf(h, haveStates).value_or(0);
      return there & ~*wanted ? 0 : std::popcount(*wanted & ~there);
    }
    return std::max(0, piecesOf(w, want.states) - piecesOf(h, haveStates));
  }
  if (const auto at = doubleAt(w); at != std::string_view::npos)
    return h.size() + kDouble == w.size() && h.substr(0, at) == w.substr(0, at) && h.substr(at) == w.substr(at + kDouble);
  if (h == "cake" && !candleOfCake(w).empty()) {
    const auto *eaten = number(haveStates, "bite_counter");
    return !eaten || *eaten == 0;
  }
  return 0;
}

std::optional<BlockSpec> restOf(const BlockSpec &want, std::string_view have, const StateMap &haveStates) {
  if (!piecesLeft(want, have, haveStates)) return std::nullopt;
  const auto w = shortName(want.name);
  if (doubleAt(w) != std::string_view::npos) {
    BlockSpec half{std::string(have), haveStates};
    for (auto &[key, value] : half.states) {
      if (auto *v = std::get_if<std::string>(&value); v && key == "minecraft:vertical_half") *v = *v == "top" ? "bottom" : "top";
      if (auto *v = std::get_if<std::int32_t>(&value); v && key == "top_slot_bit") *v = !*v;
    }
    return half;
  }
  if (const auto wanted = sidesOf(w, want.states)) {
    auto rest = want;
    rest.states[w == "vine" ? "vine_direction_bits" : "multi_face_direction_bits"] =
        std::int32_t(*wanted & ~sidesOf(w, haveStates).value_or(0));
    return rest;
  }
  return std::nullopt;
}

std::pair<std::string, int> nextItemFor(const BlockSpec &want, std::string_view have, const StateMap &haveStates,
                                        bool creative) {
  const int left = piecesLeft(want, have, haveStates);
  if (!left) return {{}, 0};
  if (const auto candle = candleOfCake(shortName(want.name)); !candle.empty()) return {std::string(kNs) + std::string(candle), left};
  return {heldItemFor(want, creative).first, left};
}

std::pair<std::string, int> heldItemFor(const BlockSpec &b, bool creative) {
  if (b.isAir() || b.isVoid() || comesByItself(b.name)) return {{}, 0};
  if (stateIs(b, "upper_block_bit", 1) || stateIs(b, "head_piece_bit", 1)) return {{}, 0};
  if (const auto liquid = liquidFamily(b.name); !liquid.empty()) { // a bucket for still liquid; flowing comes by itself
    if (!isLiquidSource(b)) return {{}, 0};
    return {std::string(kNs) + std::string(liquid) + "_bucket", 1};
  }
  if (!b.name.starts_with(kNs)) return {b.name, 1}; // an add-on's
  const auto n = shortName(b.name);
  static constexpr std::array<std::string_view, 5> kNone = {"portal", "end_portal", "end_gateway", "frosted_ice", "barrier"};
  if (std::find(kNone.begin(), kNone.end(), n) != kNone.end() || n.starts_with("light_block")) return {{}, 0};
  static const std::unordered_map<std::string_view, std::string_view> kItems = {
      {"fire", "flint_and_steel"}, // lit on the block under it; on soul sand or soul soil it is soul fire
      {"soul_fire", "flint_and_steel"},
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
      {"darkoak_standing_sign", "dark_oak_sign"},
      {"darkoak_wall_sign", "dark_oak_sign"},
      {"lava_cauldron", "cauldron"},
      {"powder_snow", "powder_snow_bucket"},
  };
  const int count = piecesOf(n, b.states);
  auto named = [&](std::string item) { return std::pair{std::string(kNs) + std::move(item), count}; };
  if (auto it = kItems.find(n); it != kItems.end()) return named(std::string(it->second));
  if (n == "standing_banner" || n == "wall_banner") return {withKind("minecraft:banner", bannerNumber(b.color)), count};
  if (n == "bed") return {shownAs(b), count};
  if (!creative && (n == "farmland" || n == "grass_path")) return named("dirt");
  std::string id(n);
  if (const auto at = doubleAt(n); at != std::string_view::npos) return named(id.erase(at, kDouble));
  if (!candleOfCake(n).empty()) return named("cake"); // and the candle, once it stands
  if (const auto at = n.find("coral_wall_fan"); at != std::string_view::npos) return named(id.erase(at + 6, 5));
  // spruce_standing_sign / spruce_wall_sign -> spruce_sign (hanging signs keep their name)
  if (n.find("hanging") == std::string_view::npos)
    for (const std::string_view suffix : {"_standing_sign", "_wall_sign"})
      if (n.ends_with(suffix)) return named(id.substr(0, id.size() - suffix.size()) + "_sign");
  return named(std::move(id));
}

std::string shownAs(const BlockSpec &b) {
  if (b.color < 0) return b.name;
  if (b.name == "minecraft:bed") return withKind(b.name, bedNumber(b.color));
  if (b.name == "minecraft:standing_banner" || b.name == "minecraft:wall_banner")
    return withKind("minecraft:banner", bannerNumber(b.color));
  return b.name;
}

std::pair<std::string, int> itemAtHandFor(const BlockSpec &b, bool creative, std::string_view held) {
  auto [item, n] = heldItemFor(b, creative);
  return {atHand(std::move(item), held), n};
}

std::string blockForItem(std::string_view item, std::string_view from, const std::vector<std::string> &blocks) {
  item = idOf(item);
  if (item.empty()) return {};
  const auto form = [](std::string_view n) -> std::string_view {
    for (const std::string_view f : {"double_slab", "wall_sign", "standing_sign", "wall_banner", "standing_banner", "wall_fan"})
      if (n.ends_with(f)) return f;
    return {};
  };
  const auto rank = [&](std::string_view n) {
    const auto bare = n.substr(std::min(n.size(), n.find(':') + 1));
    const bool later = bare.starts_with("powered_") || bare.starts_with("flowing_") || bare == "bubble_column";
    return std::tuple(form(n) != form(from), n != item, later, n);
  };
  const std::string *best = nullptr;
  for (const auto &n : blocks) {
    const auto by = heldItemFor(BlockSpec{n, {}}).first; // "": of its own name (a barrier); the item wheat plants no wheat
    if ((by == item || (by.empty() && n == item)) && (!best || rank(n) < rank(*best))) best = &n;
  }
  return best ? *best : std::string();
}

std::pair<std::string, int> itemFor(const BlockSpec &b, bool creative) {
  if (auto held = heldItemFor(b, creative); held.second) return held;
  const auto n = shortName(b.name);
  if (n == "barrier" || n.starts_with("light_block")) return {b.name, 1};
  return {{}, 0};
}

std::vector<std::pair<std::string, int>> itemsFor(const BlockSpec &b, bool creative) {
  std::vector<std::pair<std::string, int>> out;
  if (auto item = itemFor(b, creative); item.second) out.push_back(std::move(item));
  if (const auto candle = candleOfCake(shortName(b.name)); !candle.empty() && b.name.starts_with(kNs))
    out.emplace_back(std::string(kNs) + std::string(candle), 1);
  if (const auto n = shortName(b.name); n == "cauldron" || n == "lava_cauldron")
    if (const auto *level = number(b.states, "fill_level"); level && *level > 0) { // what is in it: a bucket of it
      const auto it = b.states.find("cauldron_liquid");
      const auto *liquid = it == b.states.end() ? nullptr : std::get_if<std::string>(&it->second);
      out.emplace_back(std::string(kNs) + (n == "lava_cauldron" ? "lava" : liquid ? *liquid : "water") + "_bucket", 1);
    }
  return out;
}

std::vector<MaterialLine> countMaterials(const McStructure &s, int yMin, int yMax, const std::vector<BlockSpec> *palette,
                                        bool creative) {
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
  struct Line {
    std::int64_t count = 0;
    std::string block;
  };
  std::unordered_map<std::string, Line> byName;
  auto add = [&](const std::string &item, std::int64_t n, const std::string &block) {
    auto &line = byName[item];
    line.count += n;
    if (line.block.empty()) line.block = block;
  };
  for (std::size_t i = 0; i < perPalette.size(); i++) {
    if (!perPalette[i]) continue;
    const auto &block = (*palette)[i];
    for (const auto &[item, n] : itemsFor(block, creative)) {
      constexpr std::string_view kBucket = "_bucket";
      add(item, perPalette[i] * n,
          item.ends_with("candle") ? item : item.ends_with(kBucket) ? item.substr(0, item.size() - kBucket.size()) : block.name);
    }
  }
  for (auto &[name, line] : byName)
    if (keptItem(name)) line.count = 1; // one flint and steel lights them all
  // The water of waterlogged blocks: a bucket each.
  if (!s.waterLayer.empty())
    for (int x = 0; x < s.size.x; x++)
      for (int y = yMin; y <= yMax; y++)
        for (int z = 0; z < s.size.z; z++)
          if (waterIn(s, x, y, z) >= 0) add("minecraft:water_bucket", 1, "minecraft:water");
  // Entities put down with an item (minecarts, armour stands, end crystals): one each.
  for (const auto &e : s.entities) {
    const int y = std::clamp(entityCell(e)[1], 0, s.size.y - 1);
    if (y < yMin || y > yMax) continue;
    if (const auto place = entityPlacement(e.id)) add(place->item, 1, {});
  }
  // What containers in those layers hold (and the boxes inside them).
  for (const auto &[cell, extra] : s.blockExtras) {
    const int y = s.position(cell)[1];
    if (y < yMin || y > yMax) continue;
    for (const auto &[item, n] : extra.items) add(item, n, {});
  }
  std::vector<MaterialLine> out;
  out.reserve(byName.size());
  for (auto &[name, line] : byName) out.push_back({name, line.count, std::move(line.block)});
  std::sort(out.begin(), out.end(), [](const MaterialLine &a, const MaterialLine &b) {
    return a.count != b.count ? a.count > b.count : a.name < b.name;
  });
  return out;
}

bool keptItem(std::string_view item) { return shortName(item) == "flint_and_steel"; }

int stackSize(std::string_view item) {
  const auto n = shortName(idOf(item));
  // 照 1.26.66 的 Item::getMaxStackSize 和 minecraft-data 的物品表核对过：基岩版的蛋糕、盔甲架是 64，草床、坐垫是 16
  static const std::unordered_set<std::string_view> kSixteen = {
      "banner",      "bucket",       "snowball",     "egg",       "blue_egg", "brown_egg",
      "ender_pearl", "honey_bottle", "written_book", "straw_bed", "board",    "ice_bomb"};
  if (n.ends_with("_sign") || n.ends_with("_banner") || n.ends_with("_cushion") || kSixteen.contains(n)) return 16;
  static constexpr std::string_view kOne[] = {
      "_bucket",    "bed",      "glow_stick", "minecart",     "shulker_box", "potion",   "_boat",       "_raft",
      "_sword",     "_pickaxe", "_axe",       "_shovel",      "_hoe",        "_spear",   "_helmet",     "_chestplate",
      "_leggings",  "_boots",   "_horse_armor", "_nautilus_armor", "elytra", "bow",      "trident",     "mace",
      "shield",     "shears",   "fishing_rod", "flint_and_steel", "brush",   "_on_a_stick", "spyglass", "totem_of_undying",
      "saddle",     "_harness", "writable_book", "enchanted_book", "_banner_pattern", "mushroom_stew", "beetroot_soup",
      "rabbit_stew", "suspicious_stew", "bundle", "goat_horn", "wolf_armor", "sparkler", "medicine", "photo_item", "portfolio"};
  for (const auto end : kOne)
    if (n.ends_with(end)) return 1;
  if (n.starts_with("music_disc_")) return 1;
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
