// 要好几个叠成一格的方块（双层半砖、蜡烛、雪层、藤蔓……）：材料数量和物品名、放了一半算什么、轻松放置点哪里、什么时候算放够了；
// 投影里自己会长的草、雪不挡着放方块。
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "schematic/EasyPlace.h"
#include "schematic/Materials.h"
#include "schematic/Verify.h"

namespace {

using namespace lamium::schematic;
using namespace lamium::schematic::easy;
using std::string_literals::operator""s;

int failures = 0;
#define CHECK(...)                                                                                                     \
  do {                                                                                                                 \
    if (!(__VA_ARGS__)) {                                                                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__);                                               \
      failures++;                                                                                                      \
    }                                                                                                                  \
  } while (0)

BlockSpec block(const char *name, StateMap states = {}) { return {"minecraft:"s + name, std::move(states)}; }
using Item = std::pair<std::string, int>;
Item item(const char *name, int n = 1) { return {"minecraft:"s + name, n}; }

void items() {
  const std::pair<BlockSpec, Item> kItems[] = {
      {block("oak_double_slab"), item("oak_slab", 2)},
      {block("double_cut_copper_slab"), item("cut_copper_slab", 2)},
      {block("waxed_weathered_double_cut_copper_slab"), item("waxed_weathered_cut_copper_slab", 2)},
      {block("double_stone_block_slab"), item("stone_block_slab", 2)},
      {block("oak_slab"), item("oak_slab")},
      {block("candle", {{"candles", 0}}), item("candle")},
      {block("red_candle", {{"candles", 3}, {"lit", 1}}), item("red_candle", 4)},
      {block("sea_pickle", {{"cluster_count", 2}, {"dead_bit", 0}}), item("sea_pickle", 3)},
      {block("turtle_egg", {{"turtle_egg_count", "four_egg"s}}), item("turtle_egg", 4)},
      {block("turtle_egg", {{"turtle_egg_count", "one_egg"s}}), item("turtle_egg")},
      {block("snow_layer", {{"height", 6}, {"covered_bit", 0}}), item("snow_layer", 7)},
      {block("snow_layer", {{"height", 99}}), item("snow_layer", 8)},
      {block("pink_petals", {{"growth", 3}}), item("pink_petals", 4)},
      {block("pink_petals", {{"growth", 7}}), item("pink_petals", 4)},
      {block("leaf_litter", {{"growth", 1}}), item("leaf_litter", 2)},
      {block("vine", {{"vine_direction_bits", 5}}), item("vine", 2)},
      {block("vine", {{"vine_direction_bits", 0}}), item("vine")},
      {block("glow_lichen", {{"multi_face_direction_bits", 63}}), item("glow_lichen", 6)},
      {block("tube_coral_wall_fan"), item("tube_coral_fan")},
      {block("dead_fire_coral_wall_fan"), item("dead_fire_coral_fan")},
      {block("darkoak_standing_sign"), item("dark_oak_sign")},
      {block("darkoak_wall_sign"), item("dark_oak_sign")},
      {block("spruce_wall_sign"), item("spruce_sign")},
      {block("dark_oak_hanging_sign"), item("dark_oak_hanging_sign")},
      {block("candle_cake"), item("cake")},
      {block("light_blue_candle_cake"), item("cake")},
      {block("cake"), item("cake")},
      {block("farmland", {{"moisturized_amount", 7}}), item("farmland")},
      {block("light_block_15"), {{}, 0}},
      {block("portal"), {{}, 0}},
      {block("powered_repeater"), item("repeater")},
      {{"addon:oak_double_slab", {}}, {"addon:oak_double_slab", 1}},
  };
  for (const auto &[b, want] : kItems) {
    const auto got = heldItemFor(b);
    if (got != want) std::printf("  %s -> %s x%d\n", b.name.c_str(), got.first.c_str(), got.second), failures++;
  }
  CHECK(heldItemFor(block("farmland"), false) == item("dirt") && heldItemFor(block("grass_path"), false) == item("dirt"));
  CHECK(itemFor(block("light_block_15")) == item("light_block_15") && itemFor(block("barrier")) == item("barrier"));
  CHECK(itemFor(block("portal")).second == 0 && itemFor(block("piston_arm_collision")).second == 0);

  struct Case {
    BlockSpec want, have;
    int left;
  };
  const Case kLeft[] = {
      {block("oak_double_slab"), block("oak_slab", {{"minecraft:vertical_half", "top"s}}), 1},
      {block("oak_double_slab"), block("spruce_slab"), 0},
      {block("oak_double_slab"), block("oak_double_slab"), 0},
      {block("oak_slab"), block("oak_double_slab"), 0},
      {block("exposed_double_cut_copper_slab"), block("exposed_cut_copper_slab"), 1},
      {block("exposed_double_cut_copper_slab"), block("cut_copper_slab"), 0},
      {block("double_stone_block_slab"), block("stone_block_slab"), 1},
      {block("candle", {{"candles", 3}}), block("candle", {{"candles", 0}}), 3},
      {block("candle", {{"candles", 1}}), block("candle", {{"candles", 3}}), 0},
      {block("red_candle", {{"candles", 3}}), block("candle", {{"candles", 0}}), 0},
      {block("turtle_egg", {{"turtle_egg_count", "three_egg"s}}), block("turtle_egg", {{"turtle_egg_count", "one_egg"s}}), 2},
      {block("snow_layer", {{"height", 7}}), block("snow_layer", {{"height", 2}}), 5},
      {block("vine", {{"vine_direction_bits", 7}}), block("vine", {{"vine_direction_bits", 2}}), 2},
      {block("vine", {{"vine_direction_bits", 3}}), block("vine", {{"vine_direction_bits", 6}}), 0}, // one too many
      {block("glow_lichen", {{"multi_face_direction_bits", 33}}), block("glow_lichen", {{"multi_face_direction_bits", 1}}), 1},
      {block("red_candle_cake"), block("cake", {{"bite_counter", 0}}), 1},
      {block("red_candle_cake"), block("cake", {{"bite_counter", 2}}), 0},
      {block("cake"), block("cake"), 0},
      {block("stone"), block("air"), 0},
  };
  for (const auto &[want, have, left] : kLeft)
    if (const int n = piecesLeft(want, have.name, have.states); n != left)
      std::printf("  %s <- %s: %d\n", want.name.c_str(), have.name.c_str(), n), failures++;
  CHECK(nextItemFor(block("red_candle_cake"), "minecraft:cake", {}) == item("red_candle"));
  CHECK(nextItemFor(block("oak_double_slab"), "minecraft:oak_slab", {}) == item("oak_slab"));

  // What is still to draw of it.
  const auto up = "top"s, low = "bottom"s;
  const auto half = [&](const std::string &h) { return block("oak_slab", {{"minecraft:vertical_half", h}}); };
  auto rest = restOf(block("oak_double_slab"), half(low).name, half(low).states);
  CHECK(rest && rest->name == "minecraft:oak_slab" && rest->states == half(up).states);
  rest = restOf(block("oak_double_slab"), half(up).name, half(up).states);
  CHECK(rest && rest->states == half(low).states);
  rest = restOf(block("vine", {{"vine_direction_bits", 7}}), "minecraft:vine", {{"vine_direction_bits", 2}});
  CHECK(rest && rest->states == StateMap{{"vine_direction_bits", 5}});
  CHECK(!restOf(block("candle", {{"candles", 3}}), "minecraft:candle", {{"candles", 1}}));
  CHECK(!restOf(block("oak_double_slab"), "minecraft:air", {}) && !restOf(block("stone"), "minecraft:stone", {}));
  CHECK(itemsFor(block("red_candle_cake")) == std::vector<Item>{item("cake"), item("red_candle")});
  CHECK(itemsFor(block("cauldron", {{"cauldron_liquid", std::string("water")}, {"fill_level", 0}})) == std::vector<Item>{item("cauldron")});
  for (const char *in : {"water", "lava", "powder_snow"})
    CHECK(itemsFor(block("cauldron", {{"cauldron_liquid", std::string(in)}, {"fill_level", 6}})) ==
          std::vector<Item>{item("cauldron"), item((std::string(in) + "_bucket").c_str())});
  CHECK(itemsFor(block("oak_double_slab")) == std::vector<Item>{item("oak_slab", 2)} && itemsFor(block("air")).empty());

  CHECK(stackSize("minecraft:bucket") == 16 && stackSize("minecraft:lava_bucket") == 1 && stackSize("minecraft:cake") == 64);
  CHECK(stackSize("minecraft:armor_stand") == 64 && stackSize("minecraft:straw_bed") == 16 && stackSize("minecraft:bed") == 1);
  CHECK(stackSize("minecraft:red_cushion") == 16 && stackSize("minecraft:glow_stick") == 1);
  CHECK(stackSize("minecraft:red_shulker_box") == 1 && stackSize("minecraft:diamond_pickaxe") == 1);
  CHECK(stackSize("minecraft:red_banner") == 16 && stackSize("minecraft:bedrock") == 64 && stackSize("minecraft:shovel_x") == 64);
  CHECK(stackSize("minecraft:oak_chest_boat") == 1 && stackSize("minecraft:bamboo_raft") == 1 && stackSize("minecraft:egg") == 16);
}

/** One line per item, whatever its blocks are called; a candle for a cake with a candle. */
void materials() {
  McStructure s;
  s.size = {7, 1, 1};
  s.palette = {block("powered_repeater"), block("unpowered_repeater"), block("candle", {{"candles", 2}}),
               block("candle_cake"),      block("farmland"),           block("dirt"),
               block("light_block_3")};
  s.blocks = {0, 1, 2, 3, 4, 5, 6};
  std::map<std::string, std::int64_t> n;
  for (const auto &l : countMaterials(s, 0, 0)) {
    CHECK(n.emplace(l.name, l.count).second);
    CHECK(!l.block.empty());
  }
  CHECK(n["minecraft:repeater"] == 2 && n["minecraft:candle"] == 4 && n["minecraft:cake"] == 1);
  CHECK(n["minecraft:farmland"] == 1 && n["minecraft:dirt"] == 1 && n["minecraft:light_block_3"] == 1);
  n.clear();
  for (const auto &l : countMaterials(s, 0, 0, nullptr, false)) n[l.name] = l.count;
  CHECK(n["minecraft:dirt"] == 2 && !n.contains("minecraft:farmland")); // survival: hoe the dirt
}

/** What a cell with only some of its pieces counts as, and what may be there without harm. */
void status() {
  auto is = [](const BlockSpec &want, const BlockSpec &have) { return compareBlock(want, have.name, have.states); };
  using enum CellStatus;
  const auto low = "bottom"s;
  CHECK(is(block("oak_double_slab"), block("oak_slab", {{"minecraft:vertical_half", low}})) == Missing);
  CHECK(is(block("oak_double_slab"), block("spruce_slab", {{"minecraft:vertical_half", low}})) == WrongBlock);
  CHECK(is(block("oak_slab", {{"minecraft:vertical_half", low}}), block("oak_double_slab")) == WrongBlock);
  CHECK(is(block("candle", {{"candles", 2}}), block("candle", {{"candles", 1}})) == Missing);
  CHECK(is(block("candle", {{"candles", 2}}), block("candle", {{"candles", 3}})) == WrongState);
  CHECK(is(block("candle", {{"candles", 2}}), block("candle", {{"candles", 2}})) == Correct);
  CHECK(is(block("vine", {{"vine_direction_bits", 3}}), block("vine", {{"vine_direction_bits", 1}})) == Missing);
  CHECK(is(block("vine", {{"vine_direction_bits", 3}}), block("vine", {{"vine_direction_bits", 4}})) == WrongState);
  CHECK(is(block("vine", {{"vine_direction_bits", 3}}), block("air")) == Missing);
  CHECK(is(block("candle_cake"), block("cake", {{"bite_counter", 0}})) == Missing);
  CHECK(is(block("stone"), block("snow_layer", {{"height", 0}})) == Missing);    // one places right into it
  CHECK(is(block("stone"), block("snow_layer", {{"height", 6}})) == Missing);
  CHECK(is(block("stone"), block("snow_layer", {{"height", 7}})) == WrongBlock); // not into a full one
  // What the game makes of a block by itself is not a block put wrong…
  CHECK(is(block("dirt"), block("grass_block")) == Correct && is(block("dirt"), block("mycelium")) == Correct);
  CHECK(is(block("dirt"), block("coarse_dirt")) == WrongBlock && is(block("coarse_dirt"), block("grass_block")) == WrongBlock);
  CHECK(is(block("bamboo"), block("bamboo_sapling")) == Correct && is(block("bamboo_sapling"), block("bamboo")) == Correct);
  CHECK(is(block("copper_block"), block("oxidized_copper")) == Correct && is(block("waxed_copper"), block("exposed_copper")) == WrongBlock);
  CHECK(is(block("copper_block"), block("waxed_exposed_copper")) == WrongBlock && is(block("copper_block"), block("exposed_cut_copper")) == WrongBlock);
  const auto stairs = [](const char *name, int way) { return block(name, {{"weirdo_direction", way}, {"upside_down_bit", 0}}); };
  CHECK(is(stairs("cut_copper_stairs", 2), stairs("weathered_cut_copper_stairs", 2)) == Correct);
  CHECK(is(stairs("cut_copper_stairs", 2), stairs("weathered_cut_copper_stairs", 3)) == WrongState);
  CHECK(is(stairs("exposed_cut_copper_stairs", 2), stairs("cut_copper_stairs", 2)) == WrongState);
  const auto bud = [](const char *name, const char *face) { return block(name, {{"minecraft:block_face", std::string(face)}}); };
  CHECK(is(bud("small_amethyst_bud", "up"), bud("amethyst_cluster", "up")) == Correct);
  CHECK(is(bud("small_amethyst_bud", "up"), bud("amethyst_cluster", "down")) == WrongState);
  CHECK(is(bud("amethyst_cluster", "up"), bud("small_amethyst_bud", "up")) == WrongBlock);
  // …and one that needs no other block put there, only a hoe, a shovel or time, is not either.
  CHECK(is(block("farmland"), block("dirt")) == WrongState && is(block("farmland"), block("grass_block")) == WrongState);
  CHECK(is(block("grass_path"), block("dirt")) == WrongState && is(block("grass_block"), block("dirt")) == WrongState);
  CHECK(is(block("farmland"), block("sand")) == WrongBlock && is(block("grass_block"), block("podzol")) == WrongBlock);
  CHECK(stepLeft("minecraft:farmland", "minecraft:dirt") == Step::Hoe && stepLeft("minecraft:grass_path", "minecraft:grass_block") == Step::Shovel);
  CHECK(stepLeft("minecraft:grass_block", "minecraft:dirt") == Step::Grass && stepLeft("minecraft:dirt", "minecraft:grass_block") == Step::None);
  CHECK(stepLeft("minecraft:oxidized_copper", "minecraft:copper_block") == Step::Oxidise && stepLeft("minecraft:copper_block", "minecraft:copper_block") == Step::None);
  for (const char *wild : {"short_grass", "fern", "snow_layer", "tall_dry_grass", "crimson_roots", "water"}) {
    CHECK(is(block(wild), block("air")) == (wild == "water"s ? Missing : Correct)); // water comes with a bucket
    CHECK(is(block("air"), block(wild)) == Correct);
    CHECK(is(block("stone"), block(wild)) == Missing);
    CHECK(is(block(wild), block("stone")) == WrongBlock);
  }
  for (const char *grown : {"vine", "glow_lichen", "sculk_vein", "resin_clump", "fire"}) {
    CHECK(is(block(grown), block("air")) == Missing); // built on purpose
    CHECK(is(block("air"), block(grown)) == Extra);
    CHECK(is(block("stone"), block(grown)) == Missing); // but no need to break it first
  }
  CHECK(is(block("air"), block("leaf_litter")) == Correct && is(block("leaf_litter"), block("air")) == Missing);
}

/** Plants of the projection that got longer, bore fruit or branched into places it has empty. */
void grown() {
  std::map<std::vector<int>, BlockSpec> cells; // the projection: a box 7 x 40 x 7 round (0, 0, 0), air unless put there
  const BlockSpec air = block("air");
  const auto grew = [&](const char *actual, int x, int y, int z) {
    return grewThere("minecraft:"s + actual, [&, x, y, z](int dx, int dy, int dz) -> const BlockSpec * {
      const int cx = x + dx, cy = y + dy, cz = z + dz;
      if (cx < -3 || cx > 3 || cz < -3 || cz > 3 || cy < 0 || cy >= 40) return nullptr;
      const auto it = cells.find({cx, cy, cz});
      return it == cells.end() ? &air : &it->second;
    });
  };
  const auto put = [&](int x, int y, int z, const char *name) { cells[{x, y, z}] = block(name); };
  put(0, 1, 0, "reeds"), put(1, 1, 0, "cactus"), put(2, 1, 0, "bamboo_sapling"), put(3, 1, 0, "stone");
  CHECK(grew("reeds", 0, 2, 0) && grew("reeds", 0, 3, 0) && !grew("reeds", 0, 0, 0) && !grew("reeds", 3, 2, 0) && !grew("reeds", -1, 2, 0));
  CHECK(grew("cactus", 1, 3, 0) && grew("cactus_flower", 1, 2, 0) && !grew("cactus", 0, 2, 0) && !grew("stone", 0, 2, 0));
  CHECK(grew("bamboo", 2, 16, 0) && !grew("bamboo", 3, 2, 0));
  put(0, 5, 0, "stone");
  CHECK(!grew("reeds", 0, 6, 0)); // something of the projection's own between
  put(0, 1, 2, "kelp"), put(0, 2, 2, "water"), put(0, 3, 2, "flowing_water");
  CHECK(grew("kelp", 0, 2, 2) && grew("kelp", 0, 4, 2));
  put(1, 30, 1, "cave_vines"), put(2, 30, 1, "weeping_vines"), put(3, 30, 1, "vine"), put(3, 1, 1, "twisting_vines");
  CHECK(grew("cave_vines_head_with_berries", 1, 29, 1) && grew("cave_vines_body_with_berries", 1, 20, 1) && !grew("cave_vines", 1, 31, 1));
  CHECK(grew("weeping_vines", 2, 29, 1) && grew("vine", 3, 28, 1) && grew("twisting_vines", 3, 2, 1) && !grew("twisting_vines", 2, 29, 1));
  put(-1, 30, 1, "pointed_dripstone"), put(-1, 1, 1, "pointed_dripstone");
  CHECK(grew("pointed_dripstone", -1, 28, 1) && grew("pointed_dripstone", -1, 2, 1) && !grew("pointed_dripstone", -2, 2, 1));
  put(-2, 1, -2, "melon_stem"), put(-2, 1, 2, "pumpkin_stem"), put(-2, 10, 0, "budding_amethyst");
  CHECK(grew("melon_block", -1, 1, -2) && grew("melon_block", -2, 1, -3) && !grew("melon_block", -1, 1, 2) && !grew("melon_block", -2, 2, -2));
  CHECK(grew("pumpkin", -2, 1, 3) && grew("pumpkin", -3, 1, 2) && !grew("pumpkin", -1, 1, -2) && !grew("carved_pumpkin", -2, 1, 3));
  CHECK(grew("small_amethyst_bud", -2, 11, 0) && grew("amethyst_cluster", -3, 10, 0) && !grew("small_amethyst_bud", -3, 11, 0));
  put(0, 1, -3, "chorus_flower");
  CHECK(grew("chorus_plant", 0, 5, -3) && grew("chorus_flower", 3, 9, 0) && !grew("chorus_plant", -3, 0, 3) && !grew("chorus_plant", 0, 30, -3));
  CHECK(compareBlock(block("chorus_flower"), "minecraft:chorus_plant", {}) == CellStatus::Correct);
  const std::vector<BlockSpec> garden{block("dirt"), block("reeds"), block("cactus"), block("cave_vines"), block("melon_stem")};
  for (const char *there : {"reeds", "cactus", "cactus_flower", "cave_vines_body_with_berries", "melon_block"})
    CHECK(canHaveGrown("minecraft:"s + there, garden));
  for (const char *not_there : {"dirt", "bamboo", "pumpkin", "melon_stem", "chorus_plant", "small_amethyst_bud", "oak_log"})
    CHECK(!canHaveGrown("minecraft:"s + not_there, garden));
}

/** A small world: air unless put there. */
struct World {
  std::map<std::vector<int>, BlockSpec> cells;
  BlockSpec air = block("air");
  WorldFn fn() const {
    return [this](int x, int y, int z) {
      const auto it = cells.find({x, y, z});
      const auto &b = it == cells.end() ? air : it->second;
      return WorldBlock(&b.name, &b.states);
    };
  }
  BlockSpec &operator[](Vec3i c) { return cells[{c.x, c.y, c.z}]; }
};

/** The projection wants `want` at (0,0,0) and nothing around it; the player looks through that cell onto the floor. */
struct Scene {
  std::vector<BlockSpec> palette;
  World world;
  Query q;
  ExpectedFn expected = [](int x, int y, int z) { return x == 0 && y == 0 && z == 0 ? 0 : -1; };
  Scene(BlockSpec want, const char *held) : palette{std::move(want)} {
    world[{0, -1, 0}] = block("stone");
    q.ray = {{0, 1, 0}, {0, 0, 0}, {0, -1, 0}};
    q.hitBlock = true;
    q.hit = {0, -1, 0};
    q.hitFace = 1;
    q.held = "minecraft:"s + held;
  }
  Decision run() { return decide(q, palette, expected, world.fn()); }
};

bool onto(const Decision &d, int face, int rest) {
  return d.action == Action::Redirect && d.click.onto && d.click.support == Vec3i{0, 0, 0} && d.click.face == face &&
         d.click.rest == rest;
}

void placing() {
  const auto low = "bottom"s, high = "top"s;
  { // 双层半砖：先贴着地放一块，再点它空着的那一面
    Scene s(block("oak_double_slab", {{"minecraft:vertical_half", low}}), "oak_slab");
    auto d = s.run();
    CHECK(d.action == Action::Redirect && !d.click.onto && d.click.support == Vec3i{0, -1, 0} && d.click.rest == 1);
    s.world[{0, 0, 0}] = block("oak_slab", {{"minecraft:vertical_half", low}});
    CHECK(onto(s.run(), 1, 0) && s.run().item == "minecraft:oak_slab");
    s.world[{0, 0, 0}] = block("oak_slab", {{"minecraft:vertical_half", high}});
    CHECK(onto(s.run(), 0, 0));
    s.q.held = "minecraft:stone"; // 手上不对：说清楚要什么
    d = s.run();
    CHECK(d.action == Action::Block && d.why == Why::WrongItem && d.item == "minecraft:oak_slab");
    s.world[{0, 0, 0}] = block("oak_double_slab");
    s.q.held = "minecraft:oak_slab";
    CHECK(s.run().action == Action::Vanilla); // 放好了，点的是投影外面的
    s.world[{0, 0, 0}] = block("spruce_slab", {{"minecraft:vertical_half", low}});
    CHECK(s.run().palette < 0); // 别的半砖：不往上叠
  }
  { // 单层的放好了，再点会变成双层：拦下；拿别的方块放到它上面（投影外面）不拦
    Scene s(block("oak_slab", {{"minecraft:vertical_half", low}}), "oak_slab");
    s.world[{0, 0, 0}] = block("oak_slab", {{"minecraft:vertical_half", low}});
    s.q.hit = {0, 0, 0};
    auto d = s.run();
    CHECK(d.action == Action::Block && d.why == Why::Full);
    s.q.held = "minecraft:stone";
    CHECK(s.run().action == Action::Vanilla);
    s.q.held = "minecraft:oak_slab";
    s.q.protect = false;
    CHECK(s.run().action == Action::Vanilla);
    s.q.protect = true;
    s.world[{0, 0, 1}] = block("stone"); // 点后面的墙，外面那格就是这块半砖：一样会并进去
    s.q.hit = {0, 0, 1};
    s.q.hitFace = 2;
    CHECK(s.run().why == Why::Full);
  }
  { // 上下叠着的半砖：不点下面那块的顶（会并进去），换一面；没有别的面就不放，也不对着空气放
    Scene s(block("oak_slab", {{"minecraft:vertical_half", low}}), "oak_slab");
    s.world[{0, -1, 0}] = block("oak_slab", {{"minecraft:vertical_half", low}});
    s.q.airPlace = true;
    CHECK(s.run().why == Why::NoSupport);
    s.world[{1, 0, 0}] = block("stone");
    auto d = s.run();
    CHECK(d.action == Action::Redirect && d.click.support == Vec3i{1, 0, 0} && d.click.face == 4);
    s.world[{0, -1, 0}] = block("spruce_slab", {{"minecraft:vertical_half", low}}); // 别的半砖不会并
    s.world.cells.erase({1, 0, 0});
    CHECK(s.run().click.support == Vec3i{0, -1, 0});
    s.world[{0, -1, 0}] = block("air");
    s.world[{0, 1, 0}] = block("oak_slab", {{"minecraft:vertical_half", high}}); // 上面那块上半砖的底也一样
    s.q.airPlace = false;
    s.q.ray = {{0, 0, 0}};
    s.q.hitBlock = false;
    CHECK(s.run().why == Why::NoSupport);
  }
  { // 蜡烛：点它自己，一根一根加；够了再点就拦下
    Scene s(block("red_candle", {{"candles", 2}, {"lit", 0}}), "red_candle");
    CHECK(s.run().click.rest == 2);
    s.world[{0, 0, 0}] = block("red_candle", {{"candles", 0}});
    CHECK(onto(s.run(), 1, 1));
    s.world[{0, 0, 0}] = block("red_candle", {{"candles", 1}});
    CHECK(onto(s.run(), 1, 0));
    s.q.skip = [](int, int, int) { return true; }; // 刚点过、还没看到结果：照原样，不拦
    s.q.hit = {0, 0, 0};
    CHECK(s.run().action == Action::Vanilla);
    s.q.skip = {};
    s.world[{0, 0, 0}] = block("red_candle", {{"candles", 2}});
    CHECK(s.run().why == Why::Full);
    s.q.avoid = {{0, 0, 0}};
    s.world[{0, 0, 0}] = block("red_candle", {{"candles", 1}});
    CHECK(s.run().why == Why::NoSupport); // 点过几次都没加上
  }
  { // 有蜡烛的蛋糕：先蛋糕，再要蜡烛
    Scene s(block("white_candle_cake", {{"lit", 0}}), "cake");
    CHECK(s.run().action == Action::Redirect && s.run().click.rest == 1);
    s.world[{0, 0, 0}] = block("cake", {{"bite_counter", 0}});
    CHECK(s.run().why == Why::WrongItem && s.run().item == "minecraft:white_candle");
    s.q.held = "minecraft:white_candle";
    CHECK(onto(s.run(), 1, 0));
  }
  { // 藤蔓：一边一边贴，点那边的墙
    Scene s(block("vine", {{"vine_direction_bits", 1 | 8}}), "vine"); // 南、东
    s.world[{0, 0, 1}] = block("stone");
    s.world[{1, 0, 0}] = block("stone");
    auto d = s.run();
    CHECK(d.action == Action::Redirect && d.click.exact && d.click.rest == 1 &&
          (d.click.face == 2 || d.click.face == 4));
    s.world[{0, 0, 0}] = block("vine", {{"vine_direction_bits", 1}});
    d = s.run();
    CHECK(d.action == Action::Redirect && d.click.support == Vec3i{1, 0, 0} && d.click.face == 4 && d.click.rest == 0);
    s.world[{1, 0, 0}] = block("air"); // 东边没墙：不乱贴
    CHECK(s.run().why == Why::NoSupport);
  }
  { // 藤蔓要贴的墙投影里有、还没放：先放那格；只有别的面能贴时不贴
    Scene s(block("vine", {{"vine_direction_bits", 8}}), "vine"); // 东
    s.palette.push_back(block("stone"));
    s.expected = [](int x, int y, int z) { return y || z ? -1 : x == 0 ? 0 : x == 1 ? 1 : -1; };
    s.q.airPlace = true;
    auto d = s.run();
    CHECK(d.action == Action::Block && d.why == Why::WaitSupport && d.hasFirst && d.first == Vec3i{1, 0, 0});
    s.expected = [](int x, int y, int z) { return y || z || x ? -1 : 0; };
    CHECK(s.run().why == Why::NoSupport);
    CHECK(attaches(s.palette[0]) && !attaches(s.palette[1]));
  }
  { // 火把旁边什么都没有、不许空中放：要贴的那格投影里有，先放它
    Scene s(block("torch", {{"torch_facing_direction", "west"s}}), "torch");
    s.palette.push_back(block("stone"));
    s.expected = [](int x, int y, int z) { return y || z ? -1 : x == 0 ? 0 : x == -1 ? 1 : -1; };
    s.world[{0, -1, 0}] = block("air");
    s.q.ray = {{0, 0, 0}};
    s.q.hitBlock = false;
    CHECK(s.run().why == Why::WaitSupport && s.run().first == Vec3i{-1, 0, 0});
  }
  { // 荧光地衣贴在底下和顶上
    Scene s(block("glow_lichen", {{"multi_face_direction_bits", 1 | 2}}), "glow_lichen");
    CHECK(s.run().click.face == 1);
    s.world[{0, 0, 0}] = block("glow_lichen", {{"multi_face_direction_bits", 1}});
    s.world[{0, 1, 0}] = block("stone");
    s.q.ray = {{0, 0, 0}, {0, -1, 0}};
    auto d = s.run();
    CHECK(d.action == Action::Redirect && d.click.support == Vec3i{0, 1, 0} && d.click.face == 0 && d.click.rest == 0);
  }
  { // 雪：手上拿着雪才放，一层层加，够了就不再加
    Scene s(block("snow_layer", {{"height", 2}}), "snow_layer");
    CHECK(s.run().action == Action::Redirect && s.run().click.rest == 2);
    s.world[{0, 0, 0}] = block("snow_layer", {{"height", 0}});
    CHECK(onto(s.run(), 1, 1));
    s.world[{0, 0, 0}] = block("snow_layer", {{"height", 2}});
    CHECK(s.run().why == Why::Full);
    s.q.hit = {0, 0, 0};
    CHECK(s.run().why == Why::Full);
  }
  { // 投影里存下的草：看得穿、不要物品、不拦后面的；往那里放别的方块要拦
    Scene s(block("short_grass"), "stone");
    s.palette.push_back(block("stone"));
    s.expected = [](int x, int y, int z) { return x || z ? -1 : y == 0 ? 0 : y == -1 ? 1 : -1; };
    s.world[{0, -1, 0}] = block("air");
    s.world[{0, -2, 0}] = block("stone");
    s.q.ray = {{0, 1, 0}, {0, 0, 0}, {0, -1, 0}, {0, -2, 0}};
    s.q.hit = {0, -2, 0};
    auto d = s.run();
    CHECK(d.action == Action::Redirect && d.target == Vec3i{0, -1, 0});
    s.world[{0, -1, 0}] = block("stone");
    s.q.ray.pop_back();
    s.q.hit = {0, -1, 0};
    d = s.run();
    CHECK(d.action == Action::Block && d.why == Why::WantsAir && d.target == Vec3i{0, 0, 0});
    s.q.held = "minecraft:short_grass"; // 就是要种草：照放
    CHECK(s.run().action == Action::Redirect);
  }
  { // 耕地：生存里放泥土（草方块也行），放好就不再管它
    Scene s(block("farmland", {{"moisturized_amount", 0}}), "dirt");
    s.q.creative = false;
    CHECK(s.run().action == Action::Redirect);
    s.q.held = "minecraft:grass_block";
    CHECK(s.run().action == Action::Redirect);
    s.q.held = "minecraft:stone";
    CHECK(s.run().item == "minecraft:dirt" && s.run().action == Action::Block);
    s.world[{0, 0, 0}] = block("dirt");
    CHECK(s.run().palette < 0);
  }
  { // 点歪了：旁边那格只放了一半
    Scene s(block("oak_double_slab"), "oak_slab");
    s.world[{0, 0, 0}] = block("oak_slab", {{"minecraft:vertical_half", low}});
    s.q.ray = {{1, 1, 0}, {1, 0, 0}, {1, -1, 0}};
    s.q.from[0] = 1.1f, s.q.from[1] = 2.5f, s.q.from[2] = 0.5f;
    s.q.dir[1] = -1;
    s.world[{1, -1, 0}] = block("stone");
    s.expected = [](int x, int y, int z) { return x == 0 && y == 0 && z == 0 ? 0 : -1; };
    s.q.hitBlock = false;
    s.q.tolerance = 0.9f;
    auto d = s.run();
    CHECK(onto(d, 1, 0) && d.near);
  }
  { // 下半砖只挡下半格：从它上面过去，后面的格子照样对得着
    const auto half = StateMap{{"minecraft:vertical_half", low}};
    const auto high = [](const char *n, const StateMap *s = nullptr) { return int(sightOf(n, s).hi[1]); };
    CHECK(high("minecraft:oak_slab", &half) == 8 && high("minecraft:oak_slab") == 16);
    const auto snow = StateMap{{"height", 3}};
    CHECK(high("minecraft:snow_layer", &snow) == 8);
    const auto trapdoor = [](int open, int top) {
      const auto s = StateMap{{"open_bit", open}, {"upside_down_bit", top}, {"direction", 1}};
      return sightOf("minecraft:spruce_trapdoor", &s);
    };
    CHECK((trapdoor(0, 0) == Sight{{0, 0, 0}, {16, 3, 16}} && trapdoor(0, 1) == Sight{{0, 13, 0}, {16, 16, 16}} &&
           trapdoor(1, 0) == Sight{{13, 0, 0}, {16, 16, 16}} && trapdoor(1, 1) == trapdoor(1, 0)));
    // 门：朝向、开关看下半，合页看上半；另一半不知道就当作一整格
    const auto door = [](int upper, int open, int hinge, const char *way) {
      return StateMap{{"upper_block_bit", upper}, {"open_bit", open}, {"door_hinge_bit", hinge}, {"minecraft:cardinal_direction", std::string(way)}};
    };
    const auto low0 = door(0, 0, 0, "south"), low1 = door(0, 1, 0, "south"), up0 = door(1, 0, 0, "north"), up1 = door(1, 0, 1, "north");
    const std::string d = "minecraft:oak_door"; // 上半自己的朝向、开关是旧的
    CHECK((otherHalf(d, &low0) == 1 && otherHalf(d, &up0) == -1 && otherHalf(d, nullptr) == 0 && otherHalf("minecraft:oak_trapdoor", &low0) == 0));
    CHECK((sightOf(d, &low0) == Sight{{0, 0, 0}, {3, 16, 16}} && sightOf(d, &up0, &low0) == sightOf(d, &low0) && sightOf(d, &up0) == Sight{}));
    CHECK((sightOf(d, &low1, &up0) == Sight{{0, 0, 0}, {16, 16, 3}} && sightOf(d, &low1, &up1) == Sight{{0, 0, 13}, {16, 16, 16}} &&
           sightOf(d, &up1, &low1) == sightOf(d, &low1, &up1) && sightOf(d, &low1) == Sight{}));
    const auto up = StateMap{{"rail_direction", 4}}, flat = StateMap{{"rail_direction", 1}};
    CHECK(high("minecraft:rail", &up) == 8 && high("minecraft:golden_rail", &flat) == 1);
    CHECK(high("minecraft:campfire") == 7 && high("minecraft:enchanting_table") == 12 && high("minecraft:cake") == 8 &&
          high("minecraft:red_candle_cake") == 8 && high("minecraft:crafting_table") == 16);
    // 栅栏、玻璃板、墙：往接着的那几边伸到头
    const auto arms = [](int north, int east) {
      return StateMap{{"minecraft:connection_north", north}, {"minecraft:connection_south", 0}, {"minecraft:connection_west", 0}, {"minecraft:connection_east", east}};
    };
    const auto lone = arms(0, 0), corner = arms(1, 1);
    CHECK((sightOf("minecraft:oak_fence", &lone) == Sight{{6, 0, 6}, {10, 16, 10}} && sightOf("minecraft:oak_fence", &corner) == Sight{{6, 0, 0}, {16, 16, 10}} &&
           sightOf("minecraft:iron_bars", &corner) == Sight{{7, 0, 0}, {16, 16, 9}} && sightOf("minecraft:oak_fence") == Sight{}));
    const auto wall = [](int pole, const char *north, const char *south, const char *west) {
      return StateMap{{"wall_post_bit", pole}, {"wall_connection_type_north", std::string(north)}, {"wall_connection_type_south", std::string(south)},
                      {"wall_connection_type_west", std::string(west)}, {"wall_connection_type_east", "none"s}};
    };
    const auto strip = wall(0, "short", "short", "none"), tall = wall(0, "tall", "short", "none"), pole = wall(1, "none", "none", "short");
    CHECK((sightOf("minecraft:cobblestone_wall", &strip) == Sight{{5, 0, 0}, {11, 13, 16}} && sightOf("minecraft:cobblestone_wall", &tall) == Sight{{5, 0, 0}, {11, 16, 16}} &&
           sightOf("minecraft:cobblestone_wall", &pole) == Sight{{0, 0, 4}, {12, 16, 12}}));
    { // 看穿开着的门：上半那格自己写着关着，照下半的开关看。缺的石头在 (0,0,0)，门在它前面 (0,0,1)、(0,-1,1)
      Scene t(block("stone"), "stone");
      t.world[{0, 0, 1}] = block("oak_door", up0), t.world[{0, -1, 1}] = block("oak_door", door(0, 0, 0, "west"));
      t.q.ray = {{0, 0, 2}, {0, 0, 1}, {0, 0, 0}, {0, 0, -1}};
      t.q.hitBlock = false, t.q.redirectOnly = true;
      t.q.from[0] = 0.5f, t.q.from[1] = 0.5f, t.q.from[2] = 2.5f, t.q.dir[2] = -1;
      CHECK(t.run().palette < 0); // 关着：挡住
      t.world[{0, -1, 1}] = block("oak_door", door(0, 1, 0, "west"));
      const auto through = t.run();
      CHECK((through.action == Action::Redirect && through.target == Vec3i{0, 0, 0}));
      t.q.from[0] = 0.9f; // 正对着打开的门板
      CHECK(t.run().palette < 0);
    }
  }
}

} // namespace

int testPieces() {
  items();
  materials();
  status();
  grown();
  placing();
  return failures;
}
