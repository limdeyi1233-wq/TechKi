// 轻松放置点哪一面：哪几面游戏收、放出来朝哪边、要靠着哪边的方块、能不能对着空气点。
// 期望值是在电脑上跑 1.26.66 自己放方块的代码（Item::useOn）得到的，每种方块挑了几个状态。
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include "schematic/EasyPlace.h"
#include "schematic/JavaBlocks.h"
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

// 旁边哪几面后面有石头，按点的面记：kD 上面那块（点它的底面），kU 下面那块（点它的顶面），kN……点那块朝北的面
constexpr int kD = 1, kU = 2, kN = 4, kS = 8, kW = 16, kE = 32;
constexpr int kNone = -1, kAir = 6;

struct Case {
  BlockSpec want;
  int stones;
  int face;          // 该点哪一面；kNone 不点，kAir 对着这格的空气
  bool exact = true; // 点了放出来和投影一样
};

/** 四面八方（stones）有石头时点哪里：面，exact 写进 *exact。 */
int faceOf(const BlockSpec &want, int stones, bool &exact, const std::string &beside = "minecraft:stone") {
  std::map<Vec3i, std::string, bool (*)(const Vec3i &, const Vec3i &)> world([](const Vec3i &a, const Vec3i &b) {
    return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z);
  });
  for (int f = 0; f < 6; f++)
    if (stones >> f & 1) world[{-kFaceDir[f][0], -kFaceDir[f][1], -kFaceDir[f][2]}] = beside;
  static const std::string kAirName = "minecraft:air";
  static const StateMap kNoStates;
  Query q;
  q.airPlace = true;
  const Need need = needAt(want, {&kAirName, &kNoStates}, "", true);
  q.held = need.item;
  const auto c = clickInto(q, want, {0, 0, 0}, [&](int x, int y, int z) -> WorldBlock {
    const auto it = world.find({x, y, z});
    return {it == world.end() ? &kAirName : &it->second, &kNoStates};
  });
  if (!c) return kNone;
  exact = c->exact;
  if (c->air) return kAir;
  // 点的那格真的在那一边
  CHECK((c->support.x == -kFaceDir[c->face][0] && c->support.y == -kFaceDir[c->face][1] &&
         c->support.z == -kFaceDir[c->face][2]));
  return c->face;
}

void faces() {
  const StateMap kHung{{"hanging", 1}}, kStood{{"hanging", 0}};
  const Case kCases[] = {
      // 灯笼、石锥：吊着的只有点上面那块的底面才吊着；下面没有方块时点哪面都吊着
      {block("lantern", kHung), kD | kU, 0},
      {block("lantern", kHung), kD | kN, 2},
      {block("lantern", kHung), kU | kN, kNone}, // 上面没有方块，挂不住
      {block("lantern", kStood), kD | kU, 1},
      {block("lantern", kStood), kD, kNone},
      {block("soul_lantern", kStood), kU | kE, 1},
      {block("waxed_copper_lantern", kHung), kD, 0},
      {block("pointed_dripstone", kHung), kD | kU, 0},
      {block("pointed_dripstone", kStood), kU, 1},
      {block("icicle", kHung), kD | kU, 0},
      {block("sulfur_spike", kStood), kD, kNone},
      // 只能吊着的
      {block("spore_blossom"), kD, 0},
      {block("hanging_roots"), kU | kN, kNone},
      {block("weeping_vines"), kD | kE, 5},
      {block("cave_vines_body_with_berries"), kD, 0},
      {block("cave_vines"), kU | kN, kNone},
      // 贴墙的：direction 每种方块的顺序都不一样
      {block("tripwire_hook", {{"direction", 0}}), kN | kS | kW | kE | kU, 3},
      {block("tripwire_hook", {{"direction", 1}}), kN | kS | kW | kE | kU, 4},
      {block("tripwire_hook", {{"direction", 2}}), kN | kS | kW | kE | kU, 2},
      {block("tripwire_hook", {{"direction", 3}}), kN | kS | kW | kE | kU, 5},
      {block("tripwire_hook", {{"direction", 3}}), kU, kNone}, // 点地的顶面放不下
      {block("cocoa", {{"direction", 0}, {"age", 2}}), kN | kS | kW | kE | kU, 2},
      {block("cocoa", {{"direction", 1}}), kN | kS | kW | kE | kU, 5},
      {block("cocoa", {{"direction", 2}}), kN | kS | kW | kE | kU, 3},
      {block("cocoa", {{"direction", 3}}), kN | kS | kW | kE | kU, 4},
      {block("tube_coral_wall_fan", {{"coral_direction", 0}}), kN | kS | kW | kE | kU, 4},
      {block("tube_coral_wall_fan", {{"coral_direction", 1}}), kN | kS | kW | kE | kU, 5},
      {block("tube_coral_wall_fan", {{"coral_direction", 2}}), kN | kS | kW | kE | kU, 2},
      {block("dead_fire_coral_wall_fan", {{"coral_direction", 3}}), kN | kS | kW | kE | kU, 3},
      {block("tube_coral_wall_fan", {{"coral_direction", 3}}), kU, kNone}, // 点地面放出来是另一种（立着的）
      {block("tube_coral_fan", {{"coral_fan_direction", 1}}), kN | kU, 1},
      {block("tube_coral_fan"), kN | kD, kNone},
      {block("bell", {{"attachment", "side"s}, {"direction", 0}}), kN | kS | kU | kD, 3},
      {block("bell", {{"attachment", "side"s}, {"direction", 1}}), kW | kE | kU, 4},
      {block("bell", {{"attachment", "multiple"s}, {"direction", 2}}), kN | kS | kU, 2},
      {block("bell", {{"attachment", "hanging"s}, {"direction", 2}}), kD | kU | kN, 0},
      {block("bell", {{"attachment", "standing"s}, {"direction", 2}}), kD | kU | kN, 1},
      {block("grindstone", {{"attachment", "side"s}, {"direction", 3}}), 0x3f, 5},
      {block("grindstone", {{"attachment", "hanging"s}, {"direction", 3}}), 0x3f, 0},
      {block("grindstone", {{"attachment", "standing"s}, {"direction", 3}}), 0x3f, 1},
      {block("frame", {{"facing_direction", 0}}), 0x3f, 0},
      {block("frame", {{"facing_direction", 4}}), 0x3f, 4},
      {block("glow_frame", {{"facing_direction", 1}}), 0x3f, 1},
      {block("ice_crystal", {{"minecraft:block_face", "west"s}}), 0x3f, 4},
      {block("amethyst_cluster", {{"minecraft:block_face", "down"s}}), 0x3f, 0},
      // 挂着的告示牌：吊在上面；靠在旁边的话牌面和那个方块垂直
      {block("oak_hanging_sign", {{"hanging", 1}, {"facing_direction", 2}}), 0x3f, 0},
      {block("oak_hanging_sign", {{"hanging", 0}, {"facing_direction", 2}}), kN | kE | kU, 5},
      {block("oak_hanging_sign", {{"hanging", 0}, {"facing_direction", 5}}), kW | kS | kU, 3},
      {block("oak_hanging_sign", {{"hanging", 0}, {"facing_direction", 5}}), kU, kNone},
      // 立着的和贴墙的是两种方块：不拿错面凑数
      {block("standing_sign", {{"ground_sign_direction", 3}}), kU | kN, 1},
      {block("standing_sign", {{"ground_sign_direction", 3}}), kN | kD, kNone},
      {block("wall_sign", {{"facing_direction", 2}}), kU, kNone},
      {block("wall_banner", {{"facing_direction", 3}}), kU | kS, 3},
      {block("standing_banner"), kS, kNone},
      // 头颅点哪面都收，除了上面那块的底面
      {block("skeleton_skull", {{"facing_direction", 1}}), 0x3f, 1},
      {block("skeleton_skull", {{"facing_direction", 4}}), kU | kW, 4},
      {block("skeleton_skull", {{"facing_direction", 4}}), kD, kNone},
      {block("skeleton_skull", {{"facing_direction", 4}}), kU, 1, false},
      // 火把：没有合适的墙时先立着
      {block("torch", {{"torch_facing_direction", "west"s}}), kE | kU, 5},
      {block("torch", {{"torch_facing_direction", "west"s}}), kU, 1, false},
      {block("torch", {{"torch_facing_direction", "top"s}}), kD, kNone},
      {block("torch", {{"torch_facing_direction", "unknown"s}}), kU | kN, 1},
      {block("redstone_torch", {{"torch_facing_direction", "top"s}}), kU | kN, 1},
      // 种下去的、门、潮涌核心：只能点下面方块的顶
      {block("wheat", {{"growth", 3}}), kU | kN, 1},
      {block("wheat"), kN, kNone},
      {block("nether_wart"), kU, 1},
      {block("oak_door", {{"upper_block_bit", 0}}), kU | kN, 1},
      {block("oak_door", {{"upper_block_bit", 0}}), kN, kNone},
      {block("conduit"), kU | kN, 1},
      {block("conduit"), kN, kNone},
      // 下面要有方块，点哪面都行
      {block("tube_coral_block"), kN, kNone},
      {block("tube_coral_block"), kU | kN, 1},
      {block("dead_brain_coral"), kE, kNone},
      {block("turtle_egg"), kE, kNone},
      {block("bed", {{"direction", 0}, {"head_piece_bit", 0}}), kE, kNone},
      {block("bed", {{"direction", 0}, {"head_piece_bit", 0}}), kE | kU, 1},
      // 石英块、紫珀块点哪面都竖着，石英柱、紫珀柱跟着点的面
      {block("quartz_block", {{"pillar_axis", "y"s}}), kN, 2},
      {block("purpur_block", {{"pillar_axis", "y"s}}), kE, 5},
      {block("quartz_pillar", {{"pillar_axis", "y"s}}), kN | kD, 0},
      {block("purpur_pillar", {{"pillar_axis", "x"s}}), kN | kU | kW, 4},
      {block("hopper", {{"facing_direction", 0}}), kD | kN, 0},
      {block("hopper", {{"facing_direction", 4}}), kU | kE, 5},
      // 活板门朝哪边看人面朝哪边，点的面只管上下
      {block("trapdoor", {{"direction", 2}, {"upside_down_bit", 1}}), kU | kE, 5},
      {block("trapdoor", {{"direction", 2}, {"upside_down_bit", 0}}), kU | kE, 1},
      {block("iron_trapdoor", {{"direction", 1}, {"upside_down_bit", 0}}), kN, 2},
      // 旁边什么都没有：能单独放在空中的才对着空气点
      {block("stone"), 0, kAir},
      {block("oak_log", {{"pillar_axis", "y"s}}), 0, kAir},
      {block("oak_log", {{"pillar_axis", "x"s}}), 0, kAir, false},
      {block("grindstone", {{"attachment", "standing"s}}), 0, kAir},
      {block("torch", {{"torch_facing_direction", "top"s}}), 0, kNone},
      {block("stone_button", {{"facing_direction", 2}}), 0, kNone},
      {block("frame", {{"facing_direction", 2}}), 0, kNone},
      {block("ladder", {{"facing_direction", 2}}), 0, kNone},
      {block("tripwire_hook", {{"direction", 0}}), 0, kNone},
      {block("oak_hanging_sign", {{"hanging", 1}}), 0, kNone},
      {block("wall_sign", {{"facing_direction", 2}}), 0, kNone},
      {block("skeleton_skull", {{"facing_direction", 1}}), 0, kNone},
      {block("lantern", kHung), 0, kNone},
      {block("spore_blossom"), 0, kNone},
      {block("rail"), 0, kNone},
  };
  int i = 0;
  for (const auto &c : kCases) {
    bool exact = true;
    const int face = faceOf(c.want, c.stones, exact);
    if (face != c.face || (face != kNone && exact != c.exact)) {
      std::printf("FAIL %s: 第 %d 个 %s（旁边 %x）：点 %d%s，该点 %d%s\n", __FILE__, i, c.want.name.c_str(), c.stones, face,
                  exact ? "" : "（方向不对）", c.face, c.exact ? "" : "（方向不对）");
      failures++;
    }
    i++;
  }
}

/** 下面、旁边的方块点了会打开，贴不了：对着这格的空气点，要靠着的方块在就行。 */
void beside() {
  bool exact = false;
  auto over = [&](const BlockSpec &want, int stones) { return faceOf(want, stones, exact, "minecraft:chest"); };
  CHECK(over(block("torch", {{"torch_facing_direction", "top"s}}), kU) == kAir && exact);
  CHECK(over(block("rail"), kU) == kAir && exact);
  CHECK(over(block("lantern", {{"hanging", 1}}), kD) == kAir && exact);
  CHECK(over(block("lantern", {{"hanging", 1}}), kD | kU) == kAir && !exact); // 上下都有：放出来立着
  CHECK(over(block("lantern", {{"hanging", 0}}), kD | kU) == kAir && exact);
  CHECK(over(block("stone_button", {{"facing_direction", 1}}), kU) == kAir && exact);
  CHECK(over(block("wheat"), kU) == kNone);            // 种子要点地
  CHECK(over(block("standing_sign"), kU) == kNone);    // 告示牌对着空气点不出来
  CHECK(over(block("ladder", {{"facing_direction", 2}}), kN) == kNone);
}

/** 点了会打开、触发的方块（1.26.66 里会响应点击的那些）。 */
void reacting() {
  for (const char *n : {"chest", "waxed_copper_chest", "bed", "bell", "frame", "oak_hanging_sign", "wall_sign", "stonecutter_block",
                        "chiseled_bookshelf", "oak_shelf", "warped_shelf", "copper_golem_statue",
                        "waxed_oxidized_copper_golem_statue", "jigsaw", "lab_table", "soul_campfire", "candle_cake",
                        "crimson_fence_gate", "polished_blackstone_button", "undyed_shulker_box", "chipped_anvil"})
    CHECK(isInteractive("minecraft:"s + n));
  for (const char *n : {"stone", "bedrock", "invisible_bedrock", "bookshelf", "trial_spawner", "stonecutter", "oak_planks",
                        "end_portal_frame", "beehive", "sniffer_egg", "bone_block", "oak_fence", "redstone_ore"})
    CHECK(!isInteractive("minecraft:"s + n));
  CHECK(canSupport("minecraft:bookshelf") && canSupport("minecraft:tube_coral_block") && !canSupport("minecraft:tube_coral"));
  CHECK(sneakClickable("minecraft:copper_golem_statue") && !sneakClickable("minecraft:oak_shelf")); // 架子要放东西进去
  // 架子只有正面会把东西放进去
  const std::string shelf = "minecraft:oak_shelf";
  const StateMap north{{"minecraft:cardinal_direction", "north"s}};
  CHECK((reactsTo({&shelf, &north}, 2, "") == Reacts::Yes && reactsTo({&shelf, &north}, 3, "") == Reacts::No &&
         reactsTo({&shelf, &north}, 1, "") == Reacts::No));
  CHECK((reactsTo({&shelf}, 1, "") == Reacts::Yes));
  const std::string chest = "minecraft:chest";
  CHECK((reactsTo({&chest, &north}, 1, "") == Reacts::Yes && reactsTo({}, 1, "") == Reacts::No));
}

/** 手上拿着什么点，才是打开、切换它；别的是贴着它放。 */
void reactingTo() {
  const auto is = [](const BlockSpec &b, const char *held, int face = 2) {
    const std::string item = *held ? "minecraft:"s + held : "";
    const auto r = reactsTo({&b.name, &b.states}, face, item);
    return r == Reacts::Yes ? 'y' : r == Reacts::No ? 'n' : '?';
  };
  const auto all = [&](const BlockSpec &b, std::vector<const char *> items, int face = 2) {
    std::string s;
    for (const auto *i : items) s += is(b, i, face);
    return s;
  };
  // 门、箱子、按钮：拿什么都一样；铁的门手点没反应
  for (const char *n : {"oak_door", "copper_trapdoor", "chest", "lever", "stone_button", "hopper", "noteblock", "flower_pot", "bed"})
    CHECK(all(block(n), {"", "stone", "bread", "diamond_sword"}) == "yyyy");
  for (const char *n : {"iron_door", "iron_trapdoor"}) CHECK(all(block(n), {"", "stone", "bread", "diamond_sword"}) == "nnnn");
  // 炼药锅、营火：方块里只有几样有反应；不是方块的放不出来，交给游戏
  CHECK(all(block("cauldron", {{"fill_level", 6}}), {"", "stone", "oak_planks", "water_bucket", "red_shulker_box", "white_banner", "leather_boots"}) == "nnnyyyy");
  CHECK(all(block("campfire"), {"", "stone", "kelp", "potato", "porkchop", "iron_shovel"}) == "nnyyyy");
  CHECK(all(block("soul_campfire"), {"", "stone"}) == "nn");
  // 堆肥桶：满了一点就出骨粉；没满只收能堆肥的
  const std::vector<const char *> compost{"", "stone", "mossy_cobblestone", "oak_leaves", "moss_block", "cherry_sapling", "hay_block", "bread"};
  CHECK(all(block("composter", {{"composter_fill_level", 0}}), compost) == "nnnyyyyy");
  CHECK(all(block("composter", {{"composter_fill_level", 7}}), compost) == "nnnyyyyy");
  CHECK(all(block("composter", {{"composter_fill_level", 8}}), compost) == "yyyyyyyy");
  CHECK(all(block("composter"), compost) == "???yyyyy"); // 不知道多满
  // 重生锚：没充能时只认萤石；充了一点就会炸、会记住
  CHECK(all(block("respawn_anchor", {{"respawn_anchor_charge", 0}}), {"", "stone", "glowstone"}) == "nny");
  CHECK(all(block("respawn_anchor", {{"respawn_anchor_charge", 1}}), {"", "stone", "glowstone"}) == "yyy");
  CHECK(all(block("respawn_anchor"), {"", "stone", "glowstone"}) == "??y");
  // 里面有没有书、唱片，人饿不饿：看不出来
  for (const char *n : {"lectern", "jukebox", "cake"}) CHECK(all(block(n), {"", "stone", "written_book", "bread"}) == "y?yy");
  CHECK(all(block("vault", {{"vault_state", "active"s}}), {"", "stone", "trial_key"}) == "nyy");
  CHECK(all(block("vault", {{"vault_state", "inactive"s}}), {"", "stone", "trial_key"}) == "nnn");
  // 雕纹书架：正面才放书（direction：0 南 1 西 2 北 3 东）
  for (int dir = 0; dir < 4; dir++)
    for (int f = 0; f < 6; f++)
      CHECK(is(block("chiseled_bookshelf", {{"direction", dir}}), "stone", f) == (f == (int[]){3, 4, 2, 5}[dir] ? 'y' : 'n'));
  // 点着的蜡烛会熄灭，长好的浆果丛会掉果子
  CHECK(is(block("candle", {{"lit", 1}}), "stone") == 'y' && is(block("red_candle", {{"lit", 0}}), "stone") == 'n');
  CHECK(is(block("sweet_berry_bush", {{"growth", 1}}), "") == 'n' && is(block("sweet_berry_bush", {{"growth", 2}}), "") == 'y');

  // 能堆肥的方块：1.26.66 自己的表
  for (const char *n : {"oak_leaves", "dark_oak_leaves", "mangrove_leaves", "red_poplar_leaves", "azalea_leaves", "azalea_leaves_flowered", "oak_sapling",
                        "poplar_sapling", "mangrove_propagule", "seagrass", "grass_block", "kelp", "dried_kelp_block", "beetroot_seeds", "melon_seeds",
                        "torchflower_seeds", "short_grass", "fern", "cactus", "vine", "weeping_vines", "twisting_vines", "sugar_cane", "nether_sprouts",
                        "sea_pickle", "waterlily", "pumpkin", "carved_pumpkin", "melon_block", "red_mushroom", "crimson_fungus", "warped_fungus",
                        "nether_wart", "cocoa_beans", "poppy", "blue_orchid", "allium", "azure_bluet", "red_tulip", "oxeye_daisy", "cornflower",
                        "lily_of_the_valley", "dandelion", "crimson_roots", "warped_roots", "sunflower", "lilac", "tall_grass", "large_fern", "rose_bush",
                        "peony", "carrot", "potato", "wheat", "beetroot", "wither_rose", "shroomlight", "hay_block", "brown_mushroom_block",
                        "red_mushroom_block", "mushroom_stem", "nether_wart_block", "warped_wart_block", "cake", "glow_berries", "sweet_berries",
                        "moss_carpet", "moss_block", "pale_moss_block", "pale_moss_carpet", "pale_hanging_moss", "hanging_roots", "azalea",
                        "flowering_azalea", "spore_blossom", "small_dripleaf_block", "big_dripleaf", "glow_lichen", "mangrove_roots", "pink_petals",
                        "pitcher_plant", "pitcher_pod", "torchflower", "open_eyeblossom", "closed_eyeblossom", "wildflowers", "firefly_bush", "bush",
                        "leaf_litter", "cactus_flower", "short_dry_grass", "tall_dry_grass", "straw_bed"})
    CHECK((composts("minecraft:"s + n)));
  for (const char *n : {"stone", "mossy_cobblestone", "mossy_stone_bricks", "oak_planks", "oak_log", "dirt", "dirt_with_roots", "podzol", "mud",
                        "muddy_mangrove_roots", "bookshelf", "red_wool", "red_bed", "lit_pumpkin", "bamboo", "deadbush", "sponge", "beehive",
                        "crimson_nylium", "warped_stem", "brown_carpet", "scaffolding", "honeycomb_block", "sniffer_egg", ""})
    CHECK((!composts("minecraft:"s + n)));
}

/** 点着没反应的（铁门、炼药锅、讲台……）旁边：和点石头一样，投影里不要的拦下，要的放上去；会打开的交给游戏。 */
void besideReacting() {
  static const std::string kAirName = "minecraft:air";
  static const StateMap kNoStates;
  const std::vector<BlockSpec> pal{block("stone"), block("air")};
  int what = 0;
  BlockSpec hit = block("chest");
  Query q;
  q.hitBlock = true, q.hit = {0, 0, 0}, q.hitFace = 5, q.ray = {{0, 0, 0}};
  const auto run = [&](const BlockSpec &there, const char *held) {
    hit = there, q.held = *held ? "minecraft:"s + held : "";
    const auto d = decide(q, pal, [&](int x, int y, int z) { return Vec3i{x, y, z} == Vec3i{1, 0, 0} ? what : -1; },
                          [&](int x, int y, int z) -> WorldBlock {
                            if (Vec3i{x, y, z} == Vec3i{0, 0, 0}) return {&hit.name, &hit.states};
                            return {&kAirName, &kNoStates};
                          });
    if (d.openable) return d.action == Action::Block ? 'o' : '!';
    return d.action == Action::Vanilla ? 'v' : d.action == Action::Block ? 'b' : d.click.support == Vec3i{0, 0, 0} ? 'r' : '!';
  };
  const auto cauldron = block("cauldron", {{"fill_level", 0}}), composter = block("composter", {{"composter_fill_level", 3}});
  const auto anchor = block("respawn_anchor", {{"respawn_anchor_charge", 0}});
  for (int i = 0; i < 2; i++) { // 投影那格要石头；要空着
    what = i;
    const char right = i ? 'b' : 'r';
    for (const auto &b : {cauldron, composter, anchor, block("campfire")}) CHECK((run(b, "stone") == right && run(b, "dirt") == 'b' && run(b, "") == 'v'));
    CHECK((run(block("iron_door"), "dirt") == 'b' && run(block("oak_door"), "dirt") == 'v' && run(block("chest"), "stone") == 'v'));
    CHECK((run(composter, "oak_leaves") == 'v' && run(anchor, "glowstone") == 'v'));
    for (const char *n : {"lectern", "jukebox", "cake"}) CHECK((run(block(n), "dirt") == 'b' && run(block(n), "") == 'v' && run(block(n), "written_book") == 'v'));
  }
  what = 0;
  CHECK(run(block("lectern"), "stone") == 'v'); // 只能贴着讲台放：里面有没有书看不出来，不替人点，交给游戏
  // 「站立不互动」：拿着方块点箱子当作要贴着放，不该放的拦下时说一声空手点就打开；拿着食物、真的蹲着的不用说
  q.sneakClicks = true;
  CHECK((run(block("chest"), "dirt") == 'o' && run(block("hopper"), "dirt") == 'o' && run(block("chest"), "bread") == 'v'));
  CHECK((run(block("oak_door"), "dirt") == 'v' && run(block("iron_door"), "dirt") == 'b' && run(cauldron, "dirt") == 'b'));
  q.sneaking = true;
  CHECK((run(block("chest"), "dirt") == 'b' && run(block("oak_door"), "dirt") == 'b'));
}

/** 拦下时说的原因：下面、上面还没有方块；要贴着的那格还没放时先放那格。 */
void reasons() {
  static const std::string kAirName = "minecraft:air", kStone = "minecraft:stone";
  static const StateMap kNoStates;
  const std::vector<BlockSpec> pal = {block("lantern", {{"hanging", 1}}), block("stone"), block("rail")};
  Query q;
  q.held = "minecraft:lantern";
  q.ray = {{0, 0, 0}};
  bool above = false;
  const ExpectedFn expected = [&](int x, int y, int z) { return x || z ? -1 : y == 0 ? 0 : y == 1 && above ? 1 : -1; };
  const WorldFn world = [&](int, int y, int) -> WorldBlock { return {y == -1 ? &kStone : &kAirName, &kNoStates}; };
  auto d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Block && d.why == Why::NoCeiling);
  above = true; // 上面那块投影里有，还没放
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Block && d.why == Why::WaitSupport && d.hasFirst && d.first.y == 1);
  q.held = "minecraft:rail";
  d = decide(q, pal, [](int x, int y, int z) { return x || y || z ? -1 : 2; },
             [&](int, int, int) -> WorldBlock { return {&kAirName, &kNoStates}; });
  CHECK(d.action == Action::Block && d.why == Why::NoFloor);
  // 该贴的那面后面有没有方块
  const auto hook = block("tripwire_hook", {{"direction", 2}}); // 贴着南边那格朝北的面
  auto at = [&](int bx, int by, int bz) {
    return leansThere(hook, {0, 0, 0}, [&, bx, by, bz](int x, int y, int z) -> WorldBlock {
      return {x == bx && y == by && z == bz ? &kStone : &kAirName, &kNoStates};
    });
  };
  CHECK(at(0, 0, 1) && !at(0, 0, -1) && !at(0, -1, 0));
}

/** 人站在 (x, z)、脚在 feet 高、面朝 yaw。 */
Stance standAt(float x, float feet, float z, float yaw) {
  Stance s;
  s.known = true;
  s.yaw = yaw;
  const float box[6] = {x - 0.3f, feet, z - 0.3f, x + 0.3f, feet + 1.8f, z + 0.3f};
  std::copy(box, box + 6, s.box);
  return s;
}

/** 方向看人怎么站的方块（数字是 1.26.66 自己算出来的）：该面朝哪边、站在上面还是下面。 */
void stances() {
  // 面朝南、西、北、东时哪几个放得对（离得远，不算上面下面）
  const auto sides = [](const BlockSpec &b) {
    std::string out;
    for (int q = 0; q < 4; q++)
      if (looksRight(lookFor(b), standAt(5, 0, 0.5f, float(q * 90)), {0, 0, 0})) out += "SWNE"[q];
    return out;
  };
  using St = StateMap;
  const auto card = [](const char *side) { return St{{"minecraft:cardinal_direction", std::string(side)}}; };
  CHECK(sides(block("stone")) == "SWNE" && sides(block("oak_log", {{"pillar_axis", "x"s}})) == "SWNE");
  CHECK(sides(block("chest", card("north"))) == "S" && sides(block("furnace", card("east"))) == "W");
  CHECK(sides(block("campfire", card("north"))) == "SN" && sides(block("calibrated_sculk_sensor", card("east"))) == "E");
  CHECK(sides(block("anvil", card("east"))) == "SN" && sides(block("damaged_anvil", card("north"))) == "WE"); // 转半圈还是一样
  CHECK(sides(block("oak_door", card("west"))) == "S" && sides(block("wooden_door", card("south"))) == "E");
  CHECK(sides(block("oak_fence_gate", card("west"))) == "WE" && sides(block("unpowered_repeater", card("south"))) == "N");
  CHECK(sides(block("oak_stairs", {{"weirdo_direction", 2}, {"upside_down_bit", 0}})) == "S");
  CHECK(sides(block("oak_stairs", {{"weirdo_direction", 0}, {"upside_down_bit", 1}})) == "E");
  CHECK(sides(block("oak_trapdoor", {{"direction", 3}, {"upside_down_bit", 0}})) == "S");
  CHECK(sides(block("beehive", {{"direction", 2}})) == "S" && sides(block("lab_table", {{"direction", 1}})) == "W");
  CHECK(sides(block("grindstone", {{"attachment", "standing"s}, {"direction", 2}})) == "SN");
  CHECK(sides(block("bell", {{"attachment", "hanging"s}, {"direction", 2}})) == "SWNE");
  CHECK(sides(block("grindstone", {{"attachment", "side"s}, {"direction", 2}})) == "SWNE"); // 看点的是哪面墙
  CHECK(sides(block("cocoa", {{"direction", 2}})) == "SWNE" && sides(block("tripwire_hook", {{"direction", 2}})) == "SWNE");
  CHECK(sides(block("barrel", {{"facing_direction", 2}})) == "S" && sides(block("piston", {{"facing_direction", 2}})) == "N");
  CHECK(sides(block("observer", {{"minecraft:facing_direction", "south"s}})) == "S");
  CHECK(sides(block("hopper", {{"facing_direction", 2}})) == "SWNE" && sides(block("ladder", {{"facing_direction", 2}})) == "SWNE");
  CHECK(sides(block("red_glazed_terracotta", {{"facing_direction", 3}})) == "N");
  CHECK(sides(block("crafter", {{"orientation", "north_up"s}})) == "S" && sides(block("crafter", {{"orientation", "up_north"s}})) == "");
  CHECK(sides(block("lever", {{"lever_direction", "up_north_south"s}})) == "SN" &&
        sides(block("lever", {{"lever_direction", "down_east_west"s}})) == "WE" && sides(block("lever", {{"lever_direction", "north"s}})) == "SWNE");
  CHECK(sides(block("standing_sign", {{"ground_sign_direction", 8}})) == "S" && sides(block("standing_sign", {{"ground_sign_direction", 9}})) == "");
  CHECK(sides(block("oak_hanging_sign", {{"hanging", 1}, {"attached_bit", 0}, {"facing_direction", 2}})) == "S" &&
        sides(block("oak_hanging_sign", {{"hanging", 0}, {"attached_bit", 0}, {"facing_direction", 3}})) == "SWNE");
  CHECK(sides(block("oak_hanging_sign", {{"hanging", 1}, {"attached_bit", 1}, {"ground_sign_direction", 4}, {"facing_direction", 2}})) == "E");

  // 四十五度那条线：两边各留两度
  const auto south = lookFor(block("chest", card("north")));
  CHECK(looksRight(south, standAt(5, 0, 5, 42), {0, 0, 0}) && !looksRight(south, standAt(5, 0, 5, 44), {0, 0, 0}) &&
        !looksRight(south, standAt(5, 0, 5, 46), {0, 0, 0}) && looksRight(south, standAt(5, 0, 5, -42), {0, 0, 0}) &&
        looksRight(south, standAt(5, 0, 5, 360), {0, 0, 0}) && looksRight(south, standAt(5, 0, 5, -722), {0, 0, 0}));
  CHECK(looksRight(south, Stance{}, {0, 0, 0})); // 不知道怎么站的：不拦

  // 朝上、朝下的：站在它上面、下面（离它一格半以内）；朝旁边的反过来，不能站在上面、下面
  const auto up = lookFor(block("piston", {{"facing_direction", 1}})), down = lookFor(block("barrel", {{"facing_direction", 0}}));
  const auto side = lookFor(block("dropper", {{"facing_direction", 2}}));
  const Vec3i t{0, 0, 0};
  CHECK(looksRight(up, standAt(1.9f, 0.5f, 0.5f, 77), t) && !looksRight(up, standAt(2.1f, 0.5f, 0.5f, 77), t) &&
        !looksRight(up, standAt(1.0f, 0.0f, 0.5f, 77), t));
  CHECK(looksRight(down, standAt(0.5f, -2, 0.5f, 0), t) && !looksRight(down, standAt(0.5f, -1.8f, 0.5f, 0), t) &&
        !looksRight(down, standAt(0.5f, 1, 0.5f, 0), t));
  CHECK(looksRight(side, standAt(0.5f, 0, -1, 0), t) && !looksRight(side, standAt(0.5f, 1, -0.5f, 0), t) &&
        looksRight(side, standAt(0.5f, 1, -1.2f, 0), t) && !looksRight(side, standAt(0.5f, 0, -1, 90), t));
  CHECK((looksRight(lookFor(block("observer", {{"minecraft:facing_direction", "down"s}})), standAt(0.5f, 1, 0.5f, 0), t)));
  CHECK((looksRight(lookFor(block("observer", {{"minecraft:facing_direction", "up"s}})), standAt(0.5f, -3, 0.5f, 0), t)));
  CHECK((looksRight(lookFor(block("crafter", {{"orientation", "up_north"s}})), standAt(0.5f, 1, 0.5f, 0), t)));

  CHECK((sideHint(block("oak_stairs", {{"weirdo_direction", 2}, {"upside_down_bit", 1}})) == "上面或旁边"));
  CHECK((sideHint(block("torch", {{"torch_facing_direction", "west"s}})) == "西边"));
  CHECK((sideHint(block("stone_button", {{"facing_direction", 1}})) == "下面" && sideHint(block("stone_button", {{"facing_direction", 4}})) == "东边"));
  CHECK((sideHint(block("oak_log", {{"pillar_axis", "y"s}})) == "上面或下面"));

  // 该怎么站的话
  CHECK(standHint(south, standAt(5, 0, 5, 90), t) == "面朝南");
  CHECK(standHint(up, standAt(5, 0, 5, 90), t) == "站到它上面（离它一格以内）" && standHint(down, standAt(5, 0, 5, 90), t).starts_with("从它下面"));
  CHECK(standHint(side, standAt(0.5f, 1, 0.5f, 90), t) == "面朝南，离它两格远（太近会朝上、朝下）");
  CHECK((standHint(lookFor(block("lever", {{"lever_direction", "up_north_south"s}})), standAt(5, 0, 5, 90), t) == "面朝南或北"));
  CHECK((standHint(lookFor(block("standing_sign", {{"ground_sign_direction", 9}})), standAt(5, 0, 5, 90), t) == "面朝南偏西"));

  // 放的时候：服务器上（改不了方向）站得不对就先不放，说该怎么站；单人会替人改，照放；「防止放错」关着也照放
  static const std::string kAirName = "minecraft:air", kStone = "minecraft:stone";
  static const StateMap kNoStates;
  const std::vector<BlockSpec> pal = {block("chest", card("north")), block("oak_log", {{"pillar_axis", "x"s}}), block("stone")};
  Query q;
  q.held = "minecraft:chest";
  q.ray = {{0, 0, 0}};
  int what = 0;
  const ExpectedFn expected = [&](int x, int y, int z) { return x || y || z ? -1 : what; };
  const WorldFn world = [&](int, int y, int) -> WorldBlock { return {y == -1 ? &kStone : &kAirName, &kNoStates}; };
  q.stance = standAt(0.5f, 0, 3, 180); // 面朝北
  q.canFix = false;
  auto d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Block && d.why == Why::Stand && d.hint == "面朝南");
  q.canFix = true;
  CHECK(decide(q, pal, expected, world).action == Action::Redirect);
  q.canFix = false, q.protect = false;
  CHECK(decide(q, pal, expected, world).action == Action::Redirect);
  q.protect = true, q.redirectOnly = true; // 对着空中点的：不拦，只是不替人放
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Vanilla && d.why == Why::Stand);
  q.stance.yaw = 5;
  CHECK(decide(q, pal, expected, world).action == Action::Redirect);
  // 横着的原木，旁边没有能贴的：不放一个竖着的，说哪边要先有方块；关着「防止放错」时自己点的照放，看着就放的还是不放
  what = 1, q.held = "minecraft:oak_log", q.redirectOnly = false;
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Block && d.why == Why::NoFace && d.hint == "东边或西边");
  q.protect = false;
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Redirect && !d.click.exact);
  q.untapped = q.redirectOnly = true;
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Vanilla && d.why == Why::NoFace);
  q.canFix = true;
  CHECK(decide(q, pal, expected, world).action == Action::Redirect);
}

/** 漏斗朝着箱子：站着点箱子会打开它，要蹲下；服务器上站着时不放一个朝下的。 */
void crouching() {
  static const std::string kAirName = "minecraft:air", kStone = "minecraft:stone", kChest = "minecraft:chest";
  static const StateMap kNoStates;
  const std::vector<BlockSpec> pal = {block("hopper", {{"facing_direction", 5}}), block("stone_button", {{"facing_direction", 4}}), block("air")};
  int what = 0;
  const ExpectedFn expected = [&](int x, int y, int z) { return x || y || z ? -1 : what; };
  const WorldFn world = [&](int x, int y, int z) -> WorldBlock {
    return {y == -1 ? &kStone : x == 1 && !y && !z ? &kChest : &kAirName, &kNoStates}; // 东边是箱子
  };
  Query q;
  q.held = "minecraft:hopper";
  q.ray = {{0, 0, 0}};
  q.canFix = false;
  auto d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Block && d.why == Why::Sneak);
  q.sneaking = true;
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Redirect && d.click.exact && d.click.support.x == 1 && d.click.face == 4);
  q.sneaking = false, q.sneakClicks = true; // 「站立不互动」：当作蹲着
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Redirect && d.click.exact && d.click.support.x == 1);
  q.held.clear(); // 空手：先换成漏斗，不说「旁边没有能贴着放的」
  q.airPlace = false;
  CHECK(decide(q, pal, expected, world).wantsItem());
  q.sneakClicks = false, q.canFix = true, q.held = "minecraft:hopper"; // 单人放好了能改：站着也放
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Redirect && !d.click.exact);
  q.canFix = false, q.protect = false; // 不拦放错的：照放
  CHECK(decide(q, pal, expected, world).action == Action::Redirect);
  // 蹲着正对箱子点、那格投影里是空的：会放进去，拦下；站着点是开箱子，不拦
  what = 2;
  q.protect = true, q.held = "minecraft:stone", q.hitBlock = true, q.hit = {1, 0, 0}, q.hitFace = 4;
  CHECK(decide(q, pal, expected, world).action == Action::Vanilla);
  q.sneaking = true;
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Block && d.why == Why::WantsAir);
}

/** 服务器不收离人太远的点击：挑近的那块点，都太远就说走近一点；要放在哪面的（楼梯、按钮）只有远的那面对时也是。 */
void farAway() {
  static const std::string kAirName = "minecraft:air", kStone = "minecraft:stone";
  static const StateMap kNoStates;
  const std::vector<BlockSpec> pal = {block("planks"), block("stone_button", {{"facing_direction", 5}}), block("air")};
  int what = 0;
  const ExpectedFn expected = [&](int x, int y, int z) { return x || y || z ? -1 : what; };
  bool floor = true;
  const WorldFn world = [&](int x, int y, int) -> WorldBlock {
    return {(floor && y == -1) || x == -1 ? &kStone : &kAirName, &kNoStates}; // 西边是墙
  };
  Query q;
  q.held = "minecraft:planks";
  q.ray = {{0, 0, 0}};
  q.hitBlock = true, q.hit = {-1, 0, 0}, q.hitFace = 5; // 对着墙
  q.body[0] = 6.5f, q.body[1] = 0.6f, q.body[2] = 0.5f; // 人在东边，往西看
  auto d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Redirect && d.click.support == Vec3i{-1, 0, 0}); // 不管远近
  q.range = 7;
  CHECK(tooFar(q, {-1, 0, 0}) && !tooFar(q, {0, -1, 0}));
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Redirect && d.click.support == Vec3i{0, -1, 0}); // 墙太远：点地上那块
  floor = false;
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Block && d.why == Why::TooFar);
  q.body[0] = 5.5f;
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Redirect && d.click.support == Vec3i{-1, 0, 0});
  // 按钮贴着墙才对：墙太远时不改贴地上（放下后改不了方向的）
  floor = true, what = 1, q.held = "minecraft:stone_button", q.canFix = false, q.body[0] = 6.5f;
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Block && d.why == Why::TooFar);
}

/** 刚放下、服务器那边可能已经改过的方块（Query::early）：先点别的、对着空气放；只有它能点时说一声早不早。 */
void stillChanging() {
  static const std::string kAirName = "minecraft:air", kStone = "minecraft:stone", kLog = "minecraft:oak_log";
  static const StateMap kNoStates, kAcross = {{"pillar_axis", std::string("x")}};
  const std::vector<BlockSpec> pal = {block("planks"), block("stone_button", {{"facing_direction", 5}}),
                                      block("oak_log", {{"pillar_axis", std::string("y")}}), block("air")};
  int what = 0;
  const ExpectedFn expected = [&](int x, int y, int z) { return x || y || z ? -1 : what; };
  bool floor = true;
  const WorldFn world = [&](int x, int y, int z) -> WorldBlock {
    if (x == -1 && y == 0 && z == 0) return {&kLog, &kAcross}; // 西边是刚放的原木
    return {floor && y == -1 ? &kStone : &kAirName, &kNoStates};
  };
  Query q;
  q.held = "minecraft:planks";
  q.ray = {{0, 0, 0}};
  q.hitBlock = true, q.hit = {-1, 0, 0}, q.hitFace = 5; // 对着它
  auto d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Redirect && d.click.support == Vec3i{-1, 0, 0} && !d.click.early);
  bool changing = true;
  q.early = [&](const Vec3i &c) { return changing && c == Vec3i{-1, 0, 0}; };
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Redirect && d.click.support == Vec3i{0, -1, 0} && !d.click.early); // 地上那块不会变
  floor = false, q.airPlace = true;
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Redirect && d.click.air && !d.click.early); // 直接放在这一格
  q.canFix = false; // 别人的服务器上：旁边有能点的就不对着空气放，等它
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Redirect && d.click.support == Vec3i{-1, 0, 0} && d.click.early);
  changing = false;
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Redirect && d.click.support == Vec3i{-1, 0, 0} && !d.click.early);
  changing = true, q.canFix = true, q.airPlace = false;
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Redirect && d.click.support == Vec3i{-1, 0, 0} && d.click.early);
  // 按钮要贴着它：等它，不改贴地上
  floor = true, what = 1, q.held = "minecraft:stone_button", q.canFix = false;
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Redirect && d.click.support == Vec3i{-1, 0, 0} && d.click.early);
  // 放下后能改方向的：不等，贴着地放了再改
  what = 2, q.held = "minecraft:oak_log", q.canFix = true;
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Redirect && d.click.support == Vec3i{0, -1, 0} && !d.click.early);
  // 射线没穿过、旁边差一点的：先放不用等的；都要等时才给等的
  q.tolerance = 0.5f, q.hitBlock = false, q.ray = {{0, 2, 3}, {0, 1, 0}, {0, 0, 0}};
  what = 0, q.held = "minecraft:planks";
  d = decide(q, pal, expected, world);
  CHECK(d.action == Action::Redirect && d.target == Vec3i{0, 0, 0});
}

/** 按着扫过去会点开的：箱子、活板门、拉杆；蹲着、「站立不互动」、不是朝着打开的那一面，就只是往旁边放。 */
void openings() {
  static const std::string kChest = "minecraft:chest", kStone = "minecraft:stone", kTrap = "minecraft:cherry_trapdoor";
  static const StateMap kNoStates;
  Query q;
  q.held = "minecraft:pink_wool_stairs", q.hitFace = 1;
  const WorldBlock chest{&kChest, &kNoStates}, trap{&kTrap, &kNoStates}, stone{&kStone, &kNoStates};
  const auto yes = [&](const WorldBlock &b) { return opens(q, b) == Reacts::Yes; };
  const auto no = [&](const WorldBlock &b) { return opens(q, b) == Reacts::No; };
  CHECK((yes(chest) && yes(trap) && no(stone) && no({})));
  q.sneaking = true;
  CHECK((no(chest) && no(trap)));
  q.held.clear(); // 蹲着空手：照样打开
  CHECK(yes(chest));
  // 「站立不互动」：手上是方块才当作蹲着。Java 里没有的方块（化学的、羊毛楼梯、白杨木）要从游戏自己的表里认
  q.sneaking = false, q.sneakClicks = true, q.held = "minecraft:pink_wool_stairs";
  CHECK(yes(chest));
  lamium::schematic::learnBlockItems({"minecraft:pink_wool_stairs", "minecraft:poplar_door", "minecraft:chalkboard"});
  CHECK((no(chest) && yes(trap) && lamium::schematic::isBlockItem("minecraft:poplar_door") &&
         lamium::schematic::isBlockItem("minecraft:stone") && !lamium::schematic::isBlockItem("minecraft:bread")));
  q.held = "minecraft:bread";
  CHECK(yes(chest));
  q.held = "minecraft:water_bucket";
  CHECK(yes(chest));
  lamium::schematic::learnBlockItems({});
}

/** 旁边的架子刚放下、方向马上会被改过来：改完是正面的那一面也不点（点到时物品会放进架子里）。 */
void turnedShelf() {
  static const std::string kAirName = "minecraft:air", kShelf = "minecraft:acacia_shelf";
  static const StateMap kNoStates, kNorth{{"minecraft:cardinal_direction", "north"s}}, kSouth{{"minecraft:cardinal_direction", "south"s}};
  const auto want = block("stone");
  const StateMap *is = &kNorth;
  const WorldFn world = [&](int x, int y, int z) -> WorldBlock { // 只有北边有架子，朝着 is
    return !x && !y && z == -1 ? WorldBlock(&kShelf, is) : WorldBlock(&kAirName, &kNoStates);
  };
  Query q;
  q.held = "minecraft:stone";
  auto c = clickInto(q, want, {0, 0, 0}, world);
  CHECK(c && c->support.z == -1 && c->face == 3);
  q.turned = [&](int, int, int z) { return z == -1 ? WorldBlock(&kShelf, &kSouth) : WorldBlock(); };
  CHECK(!clickInto(q, want, {0, 0, 0}, world));
  q.sneaking = true; // 蹲着：放不进去，照点
  CHECK(clickInto(q, want, {0, 0, 0}, world));
  q.sneaking = false, q.turned = nullptr, is = &kSouth;
  CHECK(!clickInto(q, want, {0, 0, 0}, world));
  // 下面那块同样的半砖现在是上半、马上会改成下半：点它的顶面会并成双层
  static const std::string kSlab = "minecraft:oak_slab";
  static const StateMap kTop{{"minecraft:vertical_half", "top"s}}, kBottom{{"minecraft:vertical_half", "bottom"s}};
  const StateMap *half = &kTop;
  const WorldFn over = [&](int x, int y, int z) -> WorldBlock { // 只有下面有半砖
    return !x && y == -1 && !z ? WorldBlock(&kSlab, half) : WorldBlock(&kAirName, &kNoStates);
  };
  const auto slab = block("oak_slab", {{"minecraft:vertical_half", "bottom"s}});
  Query s;
  s.held = "minecraft:oak_slab";
  c = clickInto(s, slab, {0, 0, 0}, over); // 下面是上半砖：点它的顶面
  CHECK(c && c->support.y == -1 && c->face == 1);
  s.turned = [&](int, int y, int) { return y == -1 ? WorldBlock(&kSlab, &kBottom) : WorldBlock(); };
  CHECK(!clickInto(s, slab, {0, 0, 0}, over));
  s.turned = nullptr, half = &kBottom;
  CHECK(!clickInto(s, slab, {0, 0, 0}, over));
}

/** 手上不对的时候：放不下的说原因，不说要换物品；拿对了就能放的才说。 */
void otherItem() {
  static const std::string kAirName = "minecraft:air", kStone = "minecraft:stone";
  static const StateMap kNoStates;
  const std::vector<BlockSpec> pal = {block("rail"), block("stone")};
  int what = 0;
  const ExpectedFn expected = [&](int x, int y, int z) { return x || y || z ? -1 : what; };
  const WorldFn none = [&](int, int, int) -> WorldBlock { return {&kAirName, &kNoStates}; };
  const WorldFn floor = [&](int, int y, int) -> WorldBlock { return {y == -1 ? &kStone : &kAirName, &kNoStates}; };
  Query q;
  q.ray = {{0, 0, 0}};
  q.held = "minecraft:dirt";
  auto d = decide(q, pal, expected, none);
  CHECK(d.action == Action::Block && d.why == Why::NoFloor && !d.wantsItem() && d.item == "minecraft:rail");
  d = decide(q, pal, expected, floor);
  CHECK(d.action == Action::Block && d.why == Why::WrongItem && d.wantsItem());
  q.held.clear(); // 空手：照原样（推门、开箱子），只说要什么
  CHECK(decide(q, pal, expected, none).action == Action::Vanilla && !decide(q, pal, expected, none).wantsItem());
  d = decide(q, pal, expected, floor);
  CHECK(d.action == Action::Vanilla && d.wantsItem() && d.item == "minecraft:rail");
  // 锄头、打火石、剑、食物这些是去用的；方块、种子、装着东西的桶、画和船（会占地方）不是
  for (const char *n : {"iron_hoe", "golden_axe", "flint_and_steel", "bone_meal", "shears", "red_dye", "bucket", "honeycomb", "diamond_sword",
                        "bread", "apple", "enchanted_golden_apple", "cooked_beef", "mushroom_stew", "melon_slice", "baked_potato", "dried_kelp",
                        "beetroot", "milk_bucket", "firework_rocket", "ender_pearl", "splash_potion", "netherite_boots", "bundle", "red_bundle",
                        "recovery_compass", "trial_key"})
    CHECK((usedOnBlocks("minecraft:"s + n) && !isBlockItem("minecraft:"s + n)));
  for (const char *n : {"stone", "water_bucket", "cod_bucket", "wheat_seeds", "redstone", "oak_door", "element_1", "painting", "oak_boat", "kelp",
                        "carrot", "potato", "sweet_berries", "glow_berries", "cake", "turtle_egg", "sniffer_egg", "dragon_egg", "bookshelf", "?", ""})
    CHECK(!usedOnBlocks("minecraft:"s + n));
}

/** 一排横着的原木接在石头上：都还没放时从贴着石头的那格放起，不互相等。 */
void chains() {
  static const std::string kAirName = "minecraft:air", kStone = "minecraft:stone";
  static const StateMap kNoStates;
  const std::vector<BlockSpec> pal = {block("oak_log", {{"pillar_axis", "x"s}})};
  bool anchor = true;
  const ExpectedFn expected = [&](int x, int y, int z) { return y || z || x < 1 || x > 3 ? -1 : 0; };
  const WorldFn world = [&](int x, int y, int) -> WorldBlock {
    return {y == -1 || (x == 0 && y == 0 && anchor) ? &kStone : &kAirName, &kNoStates};
  };
  Query q;
  q.held = "minecraft:oak_log";
  q.airPlace = q.canFix = false;
  for (int x = 3; x >= 1; x--) {
    q.ray = {{x, 0, 0}};
    const auto d = decide(q, pal, expected, world);
    if (x == 1) CHECK(d.action == Action::Redirect && d.click.exact && d.click.support.x == 0);
    else CHECK(d.why == Why::WaitSupport && d.hasFirst && d.first == Vec3i{1, 0, 0});
  }
  anchor = false; // 哪里都没有能贴的：不等来等去，说哪边要先有方块；不拦放错的就先放一格出来，后面的跟着它
  for (int x = 3; x >= 1; x--) {
    q.ray = {{x, 0, 0}};
    CHECK(decide(q, pal, expected, world).why == Why::NoFace);
  }
  q.protect = false;
  CHECK(decide(q, pal, expected, world).action == Action::Redirect || decide(q, pal, expected, world).hasFirst);
  q.protect = q.canFix = true; // 单人：直接放，放好了改
  CHECK(decide(q, pal, expected, world).action == Action::Redirect);
}

/**
 * 一节接一节长的、长在水里浮在水上的、没东西托着就掉的、放进水里的。收不收是在电脑上跑 1.26.66 自己的代码问来的。
 */
void plants() {
  using Cells = std::vector<std::pair<Vec3i, BlockSpec>>;
  bool sneaking = false;
  Why why = Why::None;
  const auto click = [&](const BlockSpec &want, const Cells &cells, bool air = true) {
    const WorldFn world = [&](int x, int y, int z) -> WorldBlock {
      static const BlockSpec kNothing{"minecraft:air", {}};
      for (const auto &[at, b] : cells)
        if (at == Vec3i{x, y, z}) return {&b.name, &b.states};
      return {&kNothing.name, &kNothing.states};
    };
    Query q;
    q.airPlace = air, q.sneaking = sneaking;
    q.held = heldItemFor(want).first;
    q.ray = {{0, 0, 0}};
    why = decide(q, {want}, [](int x, int y, int z) { return x || y || z ? -1 : 0; }, world).why;
    return clickInto(q, want, {0, 0, 0}, world);
  };
  const auto on = [](const std::optional<Click> &c, const Vec3i &support, int face) {
    return c && !c->air && c->support == support && c->face == face;
  };
  const Vec3i own{0, 0, 0}, under{0, -1, 0}, over{0, 1, 0}, west{-1, 0, 0};
  const auto water = [](int depth) { return block("water", {{"liquid_depth", depth}}); };

  const auto kelp = block("kelp", {{"kelp_age", 4}});
  CHECK(on(click(kelp, {{own, water(0)}, {under, block("sand")}}), under, 1));
  CHECK(on(click(kelp, {{own, water(0)}, {under, kelp}}), under, 1));
  CHECK(on(click(kelp, {{own, water(8)}, {under, kelp}}), under, 1)); // 往下掉的水里也长
  CHECK((!click(kelp, {{own, water(3)}, {under, kelp}}) && why == Why::Dry));
  CHECK((!click(kelp, {{under, block("sand")}}) && why == Why::Dry));
  for (const char *n : {"reeds", "cactus", "twisting_vines"}) CHECK(on(click(block(n), {{under, block(n)}}), under, 1));
  CHECK(on(click(block("bamboo"), {{under, block("bamboo_sapling")}}), under, 1));
  CHECK(on(click(block("weeping_vines"), {{over, block("weeping_vines")}}), over, 0));
  CHECK((!click(block("weeping_vines"), {{under, block("stone")}}) && why == Why::NoCeiling));
  const auto vine = block("cave_vines", {{"growing_plant_age", 3}}), berries = block("cave_vines_head_with_berries");
  CHECK(on(click(vine, {{over, vine}}), over, 0));
  CHECK((!click(vine, {{over, berries}}) && why == Why::Sneak)); // 站着点，浆果就摘下来了
  sneaking = true;
  CHECK(on(click(vine, {{over, berries}}), over, 0));
  sneaking = false;

  for (const char *n : {"waterlily", "frog_spawn"}) { // 只能点水面，对着空气点不行
    CHECK(on(click(block(n), {{under, water(0)}}), under, 1));
    CHECK((!click(block(n), {{under, water(1)}}) && why == Why::Dry));
    CHECK((!click(block(n), {{under, water(8)}}) && why == Why::Dry));
    CHECK((!click(block(n), {}) && why == Why::Dry));
  }
  CHECK(on(click(block("waterlily"), {{under, block("ice")}}), under, 1));

  const auto pole = [](int stability) { return block("scaffolding", {{"stability", stability}, {"stability_check", 0}}); };
  CHECK((!click(pole(0), {}) && why == Why::NoFloor)); // 悬空放上去就掉了
  CHECK(on(click(pole(0), {{under, block("stone")}}, false), under, 1));
  CHECK(on(click(pole(0), {{under, pole(0)}, {west, block("stone")}}, false), under, 1));
  CHECK(on(click(pole(3), {{west, pole(2)}}, false), west, 5));
  CHECK((!click(pole(7), {{west, pole(6)}}) && why == Why::NoFloor)); // 离立着的那根太远
  CHECK(on(click(pole(0), {{over, pole(1)}, {under, block("stone")}}, false), under, 1)); // 点上面那个的底面，会加到最顶上
  CHECK((!click(block("chorus_flower"), {}) && why == Why::NoFloor));
  CHECK(on(click(block("chorus_plant"), {{under, block("chorus_plant")}}), under, 1));

  for (const char *n : {"sand", "white_concrete_powder", "anvil"}) {
    CHECK((!click(block(n), {{west, block("stone")}}) && why == Why::NoFloor)); // 放得上，马上就掉了
    CHECK(click(block(n), {{under, block("stone")}}).has_value());
  }

  // 静止的水里：先点旁边的方块，没有就点这格水；流着的水两边看到的常常不一样，不点
  const auto dry = click(block("planks"), {{own, water(0)}}), beside = click(block("planks"), {{own, water(0)}, {west, block("stone")}});
  CHECK((dry && dry->air && on(beside, west, 5)));
  CHECK((!click(block("planks"), {{own, water(0)}}, false) && !click(block("planks"), {{own, water(3)}})));
  CHECK(on(click(block("planks"), {{own, water(3)}, {west, block("stone")}}), west, 5));
}

/** 水桶点着投影里要带水的台阶：水灌进它里面，不拦（点的那一面外面，投影里是空的）。 */
void waterlogging() {
  static const std::string kAirName = "minecraft:air", kSlab = "minecraft:oak_slab";
  static const StateMap kNoStates;
  const std::vector<BlockSpec> pal = {block("oak_slab"), block("air")};
  const ExpectedFn expected = [](int x, int y, int z) { return x || z || y < 0 || y > 1 ? -1 : y; };
  bool there = true;
  const WorldFn world = [&](int x, int y, int z) -> WorldBlock { return {there && !x && !y && !z ? &kSlab : &kAirName, &kNoStates}; };
  Query q;
  q.held = "minecraft:water_bucket";
  q.hitBlock = true, q.hit = {0, 0, 0}, q.hitFace = 1;
  CHECK((decide(q, pal, expected, world).action == Action::Block)); // 投影里它是干的：上面那格是空的，拦
  q.wet = [](const Vec3i &c) { return c == Vec3i{0, 0, 0}; };
  CHECK((decide(q, pal, expected, world).action == Action::Vanilla));
  q.held = "minecraft:lava_bucket";
  CHECK((decide(q, pal, expected, world).action == Action::Block));
  q.held = "minecraft:water_bucket", there = false;
  CHECK((decide(q, pal, expected, world).action != Action::Redirect)); // 台阶还没放
  // 干的台阶旁边是水池：点台阶朝水池的那一面，水灌进台阶里，不进水池，拦下；点石头的那一面就倒进水池
  BlockSpec water = block("water");
  water.states["liquid_depth"] = 0;
  const std::vector<BlockSpec> pool = {block("oak_slab"), water, block("stone")};
  const ExpectedFn row = [](int x, int y, int z) { return y || z || x < 0 || x > 2 ? -1 : x; };
  const std::string kStone = "minecraft:stone";
  const WorldFn built = [&](int x, int y, int z) -> WorldBlock {
    return {y || z || x < 0 || x > 2 || x == 1 ? &kAirName : x ? &kStone : &kSlab, &kNoStates};
  };
  q.wet = [](const Vec3i &) { return false; };
  q.hit = {0, 0, 0}, q.hitFace = 5;
  auto d = decide(q, pool, row, built);
  CHECK((d.action == Action::Block && d.why == Why::Soaks && d.target == Vec3i{0, 0, 0}));
  q.hit = {2, 0, 0}, q.hitFace = 4;
  CHECK((decide(q, pool, row, built).action == Action::Vanilla));
  q.ray = {{1, 0, 0}, {2, 0, 0}};
  CHECK((decide(q, pool, row, built).action == Action::Vanilla));
  q.ray.clear();
  q.hit = {0, 0, 0}, q.hitFace = 5, q.protect = false; // 不拦下放错的：照原样
  CHECK((decide(q, pool, row, built).action == Action::Vanilla));
  for (const char *n : {"oak_slab", "cut_copper_slab", "oak_fence_gate", "chest", "red_shulker_box", "oak_leaves", "lantern", "glass_pane",
                        "light_block_7", "azalea_leaves_flowered", "daylight_detector_inverted", "sticky_piston", "bed", "end_portal_frame"})
    CHECK((holdsWater(std::string("minecraft:") + n)));
  for (const char *n : {"stone", "oak_double_slab", "waxed_double_cut_copper_slab", "sea_lantern", "glass", "bookshelf", "furnace", "torch",
                        "redstone_wire", "water", "mud", "grass_block", "observer", "beehive", "crafting_table", "farmland"})
    CHECK((!holdsWater(std::string("minecraft:") + n)));
}

} // namespace

int testPlaceRules() {
  faces();
  beside();
  reacting();
  reactingTo();
  besideReacting();
  reasons();
  stances();
  crouching();
  farAway();
  stillChanging();
  openings();
  turnedShelf();
  otherItem();
  chains();
  plants();
  waterlogging();
  return failures;
}
