// 轻松放置点哪一面：哪几面游戏收、放出来朝哪边、要靠着哪边的方块、能不能对着空气点。
// 期望值是在电脑上跑 1.26.66 自己放方块的代码（Item::useOn）得到的，每种方块挑了几个状态。
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include "schematic/EasyPlace.h"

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
  CHECK((reactsTo({&shelf, &north}, 2) && !reactsTo({&shelf, &north}, 3) && !reactsTo({&shelf, &north}, 1)));
  CHECK((reactsTo({&shelf}, 1)));
  const std::string chest = "minecraft:chest";
  CHECK((reactsTo({&chest, &north}, 1) && !reactsTo({}, 1)));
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

} // namespace

int testPlaceRules() {
  faces();
  beside();
  reacting();
  reasons();
  return failures;
}
