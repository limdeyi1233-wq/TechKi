#include "schematic/ItemPictures.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace lamium::schematic {

namespace {

struct Row {
  std::string_view item, key;
  int index;
};
constexpr Row kRows[] = { // sorted by item
#include "schematic/ItemPictures.inc"
};

/** A potion's place in the lists of the bottles one drinks or throws, and in those of clouds and arrows. */
constexpr std::pair<int, int> potionPicture(int potion) {
  if (potion < 5) return {0, 0};           // water and the ones without an effect
  if (potion <= 6) return {16, 11};        // night vision
  if (potion <= 8) return {14, 10};        // invisibility
  if (potion <= 11) return {8, 6};         // leaping
  if (potion <= 13) return {12, 8};        // fire resistance
  if (potion <= 16) return {1, 1};         // swiftness
  if (potion <= 18) return {2, 2};         // slowness
  if (potion <= 20) return {13, 9};        // water breathing
  if (potion <= 22) return {6, 4};         // healing
  if (potion <= 24) return {7, 5};         // harming
  if (potion <= 27) return {19, 13};       // poison
  if (potion <= 30) return {10, 7};        // regeneration
  if (potion <= 33) return {5, 3};         // strength
  if (potion <= 35) return {18, 12};       // weakness
  if (potion == 36) return {20, 14};       // decay
  if (potion <= 39) return {25, 15};       // turtle master
  if (potion <= 41) return {26, 16};       // slow falling
  if (potion == 42) return {2, 2};         // slowness IV
  if (potion <= 46) return {potion - 16, potion - 26}; // wind charged, weaving, oozing, infested
  return {0, 0};
}

bool cut(std::string_view &s, std::string_view head) {
  if (!s.starts_with(head)) return false;
  s.remove_prefix(head.size());
  return true;
}

} // namespace

std::vector<ItemPicture> itemPictures(std::string_view item, int damage) {
  if (const auto c = item.find(':'); c != std::string_view::npos) item.remove_prefix(c + 1);
  std::vector<ItemPicture> out;
  if (item.empty()) return out;
  const auto add = [&](std::string key, int index = 0) {
    ItemPicture p{std::move(key), index};
    if (std::find(out.begin(), out.end(), p) == out.end()) out.push_back(std::move(p));
  };
  const std::string name(item);
  if (item == "potion") add("potion_bottle_drinkable", potionPicture(damage).first);
  else if (item == "splash_potion") add("potion_bottle_splash", potionPicture(damage).first);
  else if (item == "lingering_potion") add("potion_bottle_lingering", potionPicture(damage).second);
  else if (item == "arrow" && damage > 0) add("tipped_arrow", potionPicture(damage - 1).second);
  else if (item == "bed") add("bed", damage & 15);
  const auto row = std::lower_bound(std::begin(kRows), std::end(kRows), item,
                                    [](const Row &r, std::string_view n) { return r.item < n; });
  if (row != std::end(kRows) && row->item == item) add(std::string(row->key), row->index);
  add(name);
  // Items described by files instead of code: the pictures kept the names they had when these were made.
  auto rest = item;
  if (item.ends_with("_spawn_egg")) {
    rest.remove_suffix(10);
    if (rest == "tropical_fish") rest = "tropicalfish";
    if (rest == "zombie_pigman") rest = "zombified_piglin";
    add("spawn_egg_" + std::string(rest));
    add("egg_" + std::string(rest));
  } else if (cut(rest, "music_disc_")) {
    add("record_" + std::string(rest));
  } else if (cut(rest, "cooked_")) {
    add(std::string(rest) + "_cooked");
    add("fish_" + std::string(rest) + "_cooked");
  } else if (cut(rest, "golden_")) {
    add(std::string(rest) + "_golden");
    add("gold_" + std::string(rest));
  } else if (cut(rest, "wooden_")) {
    add("wood_" + std::string(rest));
  } else if (cut(rest, "baked_")) {
    add(std::string(rest) + "_baked");
  } else if (cut(rest, "poisonous_")) {
    add(std::string(rest) + "_poisonous");
  } else if (item.ends_with("_seeds")) {
    rest.remove_suffix(6);
    add("seeds_" + std::string(rest));
  } else {
    add(name + "_raw");
  }
  return out;
}

int itemDurability(std::string_view item) {
  if (const auto c = item.find(':'); c != std::string_view::npos) item.remove_prefix(c + 1);
  struct Made {
    std::string_view of;
    int tool, armour; // uses of a tool; what a piece of armour's number is multiplied with
  };
  static constexpr Made kOf[] = {{"wooden_", 59, 0},     {"stone_", 131, 0},    {"copper_", 190, 11},
                                 {"iron_", 250, 15},     {"golden_", 32, 7},    {"diamond_", 1561, 33},
                                 {"netherite_", 2031, 37}, {"leather_", 0, 5}, {"chainmail_", 0, 15}};
  for (const auto &m : kOf) {
    auto what = item;
    if (!cut(what, m.of)) continue;
    for (const std::string_view tool : {"sword", "pickaxe", "axe", "shovel", "hoe", "spear"})
      if (what == tool) return m.tool;
    static constexpr std::pair<std::string_view, int> kPieces[] = {{"helmet", 11}, {"chestplate", 16}, {"leggings", 15}, {"boots", 13}};
    for (const auto &[piece, n] : kPieces)
      if (what == piece) return m.armour * n;
    return 0;
  }
  static constexpr std::pair<std::string_view, int> kOthers[] = {
      {"bow", 384},          {"crossbow", 464}, {"trident", 250}, {"mace", 500},          {"shield", 336},
      {"elytra", 432},       {"shears", 238},   {"fishing_rod", 384}, {"flint_and_steel", 64}, {"brush", 64},
      {"turtle_helmet", 275}, {"wolf_armor", 64}, {"carrot_on_a_stick", 26}, {"warped_fungus_on_a_stick", 100},
      {"sparkler", 100},     {"glow_stick", 100}};
  for (const auto &[n, uses] : kOthers)
    if (item == n) return uses;
  return 0;
}

} // namespace lamium::schematic
