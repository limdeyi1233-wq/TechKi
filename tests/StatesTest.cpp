// 方块状态：哪些算「放错方向」、放下时哪些要回到平常的样子、楼梯拐角、门的两半、Java 文件里的状态、虚影的形状和状态转得一不一致。
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <vector>

#include "assets/Image.h"
#include "game/BlockReader.h"
#include "render/Shapes.h"
#include "render/TextureVariant.h"
#include "schematic/JavaBlocks.h"
#include "schematic/Neighbours.h"
#include "schematic/PaletteIndex.h"
#include "schematic/Placement.h"
#include "schematic/StateWords.h"
#include "schematic/Verify.h"

namespace {

using namespace lamium;
using schematic::BlockSpec;
using schematic::CellStatus;
using schematic::StateMap;
using std::string_literals::operator""s;

int gFailed = 0;

#define CHECK(...)                                                                                                     \
  do {                                                                                                                 \
    if (!(__VA_ARGS__)) gFailed++, std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__);                  \
  } while (0)

BlockSpec block(std::string name, StateMap states) { return {"minecraft:" + name, std::move(states)}; }

/** 要的和世界里的同一种方块，比出来对不对。 */
bool right(const BlockSpec &want, const StateMap &have) {
  const bool ok = schematic::compareBlock(want, want.name, have) == CellStatus::Correct;
  CHECK(ok == schematic::wrongStates(want, have).empty()); // 列出来的和判断的一致
  return ok;
}

void testCompared() {
  // 门：游戏手放时下半扇的合页总是 0、上半扇的开关总是 0，只看各自管的那半
  const StateMap lower{{"minecraft:cardinal_direction", "south"s}, {"door_hinge_bit", 1}, {"open_bit", 1}, {"upper_block_bit", 0}};
  StateMap upper = lower;
  upper["upper_block_bit"] = 1;
  StateMap world = lower;
  world["door_hinge_bit"] = 0;
  CHECK(right(block("oak_door", lower), world));
  world["open_bit"] = 0;
  CHECK(!right(block("oak_door", lower), world));
  world = upper;
  world["open_bit"] = 0;
  world["minecraft:cardinal_direction"] = "north"s;
  CHECK(right(block("oak_door", upper), world));
  world["door_hinge_bit"] = 0;
  CHECK(schematic::wrongStates(block("oak_door", upper), world) == std::vector<std::string>{"door_hinge_bit"});
  // 新版本文件里有、老版本方块上没有的状态不算；连接、拐角是游戏自己算的
  CHECK(right(block("oak_stairs", {{"weirdo_direction", 1}, {"upside_down_bit", 0}, {"minecraft:corner", "outer_left"s}}),
              {{"weirdo_direction", 1}, {"upside_down_bit", 0}}));
  CHECK(right(block("oak_stairs", {{"weirdo_direction", 1}, {"minecraft:corner", "outer_left"s}}),
              {{"weirdo_direction", 1}, {"minecraft:corner", "none"s}}));
  CHECK(!right(block("oak_stairs", {{"weirdo_direction", 1}, {"minecraft:corner", "none"s}}),
               {{"weirdo_direction", 2}, {"minecraft:corner", "none"s}}));
  CHECK(right(block("oak_fence", {{"minecraft:connection_north", 1}}), {}));
  CHECK(right(block("cobblestone_wall", {{"wall_connection_type_north", "tall"s}, {"wall_post_bit", 1}}),
              {{"wall_connection_type_north", "none"s}, {"wall_post_bit", 0}}));
  CHECK(right(block("redstone_wire", {{"redstone_north", "up"s}, {"redstone_signal", 7}}),
              {{"redstone_north", "none"s}, {"redstone_signal", 0}}));
  // 自己长的不算，铺了几片花算
  CHECK(right(block("wheat", {{"growth", 7}}), {{"growth", 0}}));
  CHECK(right(block("reeds", {{"age", 3}}), {{"age", 12}}));
  CHECK(!right(block("pink_petals", {{"growth", 3}}), {{"growth", 0}}));
  // 看不出来的不算
  CHECK(right(block("quartz_block", {{"pillar_axis", "y"s}}), {{"pillar_axis", "x"s}}));
  CHECK(!right(block("quartz_pillar", {{"pillar_axis", "y"s}}), {{"pillar_axis", "x"s}}));
  CHECK(right(block("oak_double_slab", {{"minecraft:vertical_half", "bottom"s}}), {{"minecraft:vertical_half", "top"s}}));
  CHECK(!right(block("oak_slab", {{"minecraft:vertical_half", "bottom"s}}), {{"minecraft:vertical_half", "top"s}}));
  CHECK(right(block("pumpkin", {{"minecraft:cardinal_direction", "north"s}}), {{"minecraft:cardinal_direction", "east"s}}));
  CHECK(!right(block("carved_pumpkin", {{"minecraft:cardinal_direction", "north"s}}), {{"minecraft:cardinal_direction", "east"s}}));
  CHECK(right(block("barrel", {{"facing_direction", 1}, {"open_bit", 0}}), {{"facing_direction", 1}, {"open_bit", 1}}));
  CHECK(!right(block("oak_trapdoor", {{"direction", 1}, {"open_bit", 0}}), {{"direction", 1}, {"open_bit", 1}}));
  CHECK(right(block("torch", {{"torch_facing_direction", "top"s}}), {{"torch_facing_direction", "unknown"s}}));
  CHECK(!right(block("torch", {{"torch_facing_direction", "top"s}}), {{"torch_facing_direction", "west"s}}));
  CHECK(right(block("cauldron", {{"cauldron_liquid", "water"s}, {"fill_level", 0}}), {{"cauldron_liquid", "lava"s}, {"fill_level", 0}}));
  CHECK(!right(block("cauldron", {{"cauldron_liquid", "water"s}, {"fill_level", 6}}), {{"cauldron_liquid", "lava"s}, {"fill_level", 6}}));
  CHECK(!right(block("lever", {{"lever_direction", "north"s}, {"open_bit", 1}}), {{"lever_direction", "north"s}, {"open_bit", 0}}));
  // 转半圈一样的：铁砧、关着的栅栏门、立着的钟；转四分之一圈就不一样。吊着的钟四个方向都一样
  const auto turned = [](const char *name, StateMap states, const char *key, schematic::StateValue to) {
    const auto b = block(name, states);
    states[key] = std::move(to);
    return right(b, states);
  };
  CHECK(turned("anvil", {{"minecraft:cardinal_direction", "north"s}}, "minecraft:cardinal_direction", "south"s));
  CHECK(!turned("chipped_anvil", {{"minecraft:cardinal_direction", "north"s}}, "minecraft:cardinal_direction", "east"s));
  CHECK(turned("oak_fence_gate", {{"minecraft:cardinal_direction", "west"s}, {"open_bit", 0}}, "minecraft:cardinal_direction", "east"s));
  CHECK(!turned("oak_fence_gate", {{"minecraft:cardinal_direction", "west"s}, {"open_bit", 1}}, "minecraft:cardinal_direction", "east"s));
  CHECK(turned("fence_gate", {{"direction", 1}, {"open_bit", 0}}, "direction", 3) && !turned("fence_gate", {{"direction", 1}, {"open_bit", 0}}, "direction", 2));
  for (const char *on : {"standing", "multiple"})
    CHECK(turned("bell", {{"attachment", std::string(on)}, {"direction", 0}}, "direction", 2) &&
          !turned("bell", {{"attachment", std::string(on)}, {"direction", 0}}, "direction", 1));
  CHECK(turned("bell", {{"attachment", "hanging"s}, {"direction", 0}}, "direction", 1));
  CHECK(!turned("bell", {{"attachment", "side"s}, {"direction", 0}}, "direction", 2) && !turned("bell", {{"attachment", "side"s}}, "attachment", "standing"s));
  CHECK(!turned("chest", {{"minecraft:cardinal_direction", "north"s}}, "minecraft:cardinal_direction", "south"s));
  // 流着的水：多深不算；要一格水源的地方是流水，就是还没放
  CHECK(right(block("flowing_water", {{"liquid_depth", 3}}), {{"liquid_depth", 5}}));
  CHECK(schematic::compareBlock(block("water", {{"liquid_depth", 0}}), "minecraft:water", {{"liquid_depth", 4}}) == schematic::CellStatus::Missing);
  // 悬挂告示牌：两根链子的看朝向，吊在一点上的看转了几格
  const StateMap chains{{"hanging", 1}, {"attached_bit", 0}, {"facing_direction", 2}, {"ground_sign_direction", 0}};
  const StateMap point{{"hanging", 1}, {"attached_bit", 1}, {"facing_direction", 2}, {"ground_sign_direction", 5}};
  StateMap other = chains;
  other["ground_sign_direction"] = 9;
  CHECK(right(block("oak_hanging_sign", chains), other));
  other["facing_direction"] = 4;
  CHECK(!right(block("oak_hanging_sign", chains), other));
  other = point;
  other["facing_direction"] = 5;
  CHECK(right(block("oak_hanging_sign", point), other));
  other["ground_sign_direction"] = 6;
  CHECK(!right(block("oak_hanging_sign", point), other));
  // 结了果、到了晚上，名字会变
  CHECK(schematic::compareBlock(block("cave_vines_body_with_berries", {{"growing_plant_age", 0}}), "minecraft:cave_vines",
                                {{"growing_plant_age", 9}}) == CellStatus::Correct);
  CHECK(schematic::compareBlock(block("open_eyeblossom", {}), "minecraft:closed_eyeblossom", {}) == CellStatus::Correct);
}

void testJavaStates() {
  auto from = [](const char *java) {
    const auto c = schematic::javaToBedrock(schematic::parseJavaState(java));
    CHECK(c && c->exact);
    return c ? c->block : BlockSpec{};
  };
  auto has = [](const BlockSpec &b, const char *key, const schematic::StateValue &v) {
    const auto it = b.states.find(key);
    return it != b.states.end() && it->second == v;
  };
  // 拉杆：开没开照着 Java 的，贴墙的、放地上的、挂顶上的都是
  for (const std::string face : {"floor", "wall", "ceiling"})
    for (const std::string facing : {"north", "east", "south", "west"})
      for (const bool on : {false, true})
        CHECK(has(from(("minecraft:lever[face=" + face + ",facing=" + facing + ",powered=" + (on ? "true]" : "false]")).c_str()),
                  "open_bit", on ? 1 : 0));
  const auto stairs = from("minecraft:oak_stairs[facing=east,half=top,shape=inner_right,waterlogged=false]");
  CHECK(has(stairs, "minecraft:corner", "inner_right"s) && has(stairs, "weirdo_direction", 0));
  const auto fence = from("minecraft:oak_fence[east=true,north=false,south=false,waterlogged=false,west=true]");
  CHECK(has(fence, "minecraft:connection_east", 1) && has(fence, "minecraft:connection_north", 0) &&
        has(fence, "minecraft:connection_west", 1) && !fence.states.contains("minecraft:connection_up"));
  const auto wire = from("minecraft:redstone_wire[east=side,north=up,power=4,south=none,west=none]");
  CHECK(has(wire, "redstone_east", "side"s) && has(wire, "redstone_north", "up"s) && has(wire, "redstone_south", "none"s) &&
        has(wire, "redstone_signal", 4));
  CHECK(!from("minecraft:cobblestone_wall[east=low,north=none,south=none,up=true,waterlogged=false,west=none]")
             .states.contains("minecraft:connection_east"));
}

/** 楼梯朝高的那边：0 北、1 东、2 南、3 西 → weirdo_direction。 */
constexpr int kWeirdo[4] = {3, 0, 2, 1};

/** Java 的 StairBlock.getStairsShape，照着写一份来对。type 0 没有楼梯，否则 1 + 朝向 + 4 * 倒放。 */
std::string javaCorner(const std::map<std::pair<int, int>, int> &grid, int x, int z) {
  constexpr int dx[4] = {0, 1, 0, -1}, dz[4] = {-1, 0, 1, 0};
  auto at = [&](int d) {
    const auto it = grid.find({x + dx[d], z + dz[d]});
    return it == grid.end() ? 0 : it->second;
  };
  const int me = grid.at({x, z}) - 1, facing = me % 4, half = me / 4;
  auto blocked = [&](int d) { return at(d) == me + 1; };
  if (const int f = at(facing); f && (f - 1) / 4 == half && ((f - 1) % 4) % 2 != facing % 2 && !blocked(((f - 1) % 4 + 2) % 4))
    return (f - 1) % 4 == (facing + 3) % 4 ? "outer_left" : "outer_right";
  if (const int b = at((facing + 2) % 4); b && (b - 1) / 4 == half && ((b - 1) % 4) % 2 != facing % 2 && !blocked((b - 1) % 4))
    return (b - 1) % 4 == (facing + 3) % 4 ? "inner_left" : "inner_right";
  return "none";
}

void testStairCorners() {
  std::mt19937 rng(7);
  constexpr int N = 40;
  schematic::McStructure s;
  s.size = {N, 2, N};
  s.palette.push_back(block("air", {}));
  for (int i = 0; i < 8; i++) s.palette.push_back(block("oak_stairs", {{"weirdo_direction", kWeirdo[i % 4]}, {"upside_down_bit", i / 4}}));
  s.blocks.assign(std::size_t(s.size.volume()), 0);
  std::array<std::map<std::pair<int, int>, int>, 2> grid;
  for (int y = 0; y < 2; y++)
    for (int x = 0; x < N; x++)
      for (int z = 0; z < N; z++) {
        const int t = rng() % 5 ? 1 + int(rng() % 4) + (y && rng() % 4 == 0 ? 4 : 0) : 0;
        s.blocks[s.index(x, y, z)] = t;
        if (t) grid[std::size_t(y)][{x, z}] = t;
      }
  auto file = s;
  schematic::fillStairCorners(s);
  std::map<std::string, int> seen;
  int wrong = 0;
  for (int y = 0; y < 2; y++)
    for (const auto &[at, t] : grid[std::size_t(y)]) {
      const auto &b = s.palette[std::size_t(s.at(at.first, y, at.second))];
      auto states = b.states;
      const auto got = std::get<std::string>(states.at("minecraft:corner"));
      states.erase("minecraft:corner");
      wrong += got != javaCorner(grid[std::size_t(y)], at.first, at.second) || states != s.palette[std::size_t(t)].states;
      seen[got]++;
    }
  CHECK(wrong == 0);
  CHECK(seen.size() == 5 && s.palette.size() <= 9 + 8 * 5);
  const auto again = s.palette.size();
  schematic::fillStairCorners(s); // 已经有了：不动
  CHECK(s.palette.size() == again);
  // 文件里本来就有的不改；旁边那块换成别的木头时，游戏里挡不住拐角（Java 里挡得住）
  file.size = {3, 1, 2};
  file.palette = {block("air", {}), block("oak_stairs", {{"weirdo_direction", 3}, {"upside_down_bit", 0}}),
                  block("oak_stairs", {{"weirdo_direction", 0}, {"upside_down_bit", 0}}),
                  block("birch_stairs", {{"weirdo_direction", 3}, {"upside_down_bit", 0}}),
                  block("oak_stairs", {{"weirdo_direction", 0}, {"upside_down_bit", 0}, {"minecraft:corner", "inner_left"s}})};
  // z=1 排三块朝北，中间那块前面（z=0）一块朝东：左边（西）那块同样的就挡住
  file.blocks.assign(6, 0);
  auto put = [&](int x, int z, int i) { file.blocks[file.index(x, 0, z)] = i; };
  put(1, 0, 2), put(1, 1, 1), put(0, 1, 1);
  auto t = file;
  schematic::fillStairCorners(t);
  auto cornerAt = [&](int x, int z) { return std::get<std::string>(t.palette[std::size_t(t.at(x, 0, z))].states.at("minecraft:corner")); };
  CHECK(cornerAt(1, 1) == "none");
  put(0, 1, 3);
  t = file;
  schematic::fillStairCorners(t);
  CHECK(cornerAt(1, 1) == "outer_right");
  put(1, 0, 4);
  t = file;
  schematic::fillStairCorners(t);
  CHECK(cornerAt(1, 0) == "inner_left" && t.at(1, 0, 0) == 4 && cornerAt(1, 1) == "outer_right");
}

void testDoorHalves() {
  schematic::McStructure s;
  s.size = {2, 3, 1};
  auto half = [](int upper, int hinge, int open, const char *dir) {
    return block("oak_door", {{"upper_block_bit", upper}, {"door_hinge_bit", hinge}, {"open_bit", open}, {"minecraft:cardinal_direction", std::string(dir)}});
  };
  s.palette = {half(0, 0, 1, "east"), half(1, 1, 0, "north"), half(1, 0, 1, "east")};
  s.blocks = {0, 1, -1, 0, 2, -1}; // 左边：手放的右开门开着；右边：两半本来就一样
  schematic::joinDoorHalves(s);
  CHECK(s.palette.size() == 5);
  CHECK(s.palette[std::size_t(s.at(0, 0, 0))].states == half(0, 1, 1, "east").states);
  CHECK(s.palette[std::size_t(s.at(0, 1, 0))].states == half(1, 1, 1, "east").states);
  CHECK(s.at(1, 0, 0) == 0 && s.at(1, 1, 0) == 2 && s.at(0, 2, 0) == -1);
}

void testPaletteOrder() {
  schematic::PaletteIndex index;
  std::uintptr_t h = 1;
  for (const char *corner : {"none", "inner_left", "outer_right"})
    for (int d = 0; d < 4; d++)
      index.add("minecraft:oak_stairs", {{"weirdo_direction", d}, {"minecraft:corner", std::string(corner)}}, h++);
  index.add("minecraft:stone", {}, h);
  const auto bare = index.find(block("oak_stairs", {{"weirdo_direction", 2}}));
  CHECK(bare && bare->exact && bare->handle == 3); // 没写拐角：直的那个
  const auto turned = index.find(block("oak_stairs", {{"weirdo_direction", 2}, {"minecraft:corner", "outer_right"s}}));
  CHECK(turned && turned->exact && turned->handle == 11);
  const auto odd = index.find(block("oak_stairs", {{"weirdo_direction", 1}, {"minecraft:corner", "someday"s}}));
  CHECK(odd && odd->exact && odd->handle == 2);
  const auto newer = index.find(block("oak_stairs", {{"weirdo_direction", 9}}));
  CHECK(newer && !newer->exact);
  CHECK(index.handlesWithState(&schematic::isFittedState).size() == 12);
}

/** 贴哪张图；固定朝东南西北的（工作台）不跟着转，都算侧面；躺着的原木两头是同一张图。 */
int picture(const render::Quad &q) {
  if (q.tex == render::TexFace::Down && std::abs(q.n.y) < 0.5) return int(render::TexFace::Up);
  const bool fixed = q.tex == render::TexFace::North || q.tex == render::TexFace::South || q.tex == render::TexFace::East ||
                     q.tex == render::TexFace::West;
  return int(fixed ? render::TexFace::Side : q.tex);
}

/** 形状的样子，不管一个面切成几块：每个面盖住的十六分之一格小方块（朝向和贴图、小方块的位置）。 */
std::set<std::array<int, 4>> outline(const render::Shape &s, bool pictures) {
  std::set<std::array<int, 4>> out;
  for (const auto &q : s.quads) {
    auto length = [](const render::Vec3 &v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); };
    // 两面都看得见的（藤蔓、花）不分正反
    const double sign = q.twoSided && (q.n.x + q.n.y * 1.1 + q.n.z * 1.3) < 0 ? -1 : 1;
    const int way = (int(std::lround(q.n.x * sign * 2)) * 25 + int(std::lround(q.n.y * sign * 2)) * 5 + int(std::lround(q.n.z * sign * 2))) * 16 +
                    (pictures ? picture(q) : 0);
    const int nu = std::max(1, int(std::lround(length(q.u) * 16))), nv = std::max(1, int(std::lround(length(q.v) * 16)));
    for (int i = 0; i < nu; i++)
      for (int j = 0; j < nv; j++) {
        const double fu = (i + 0.5) / nu, fv = (j + 0.5) / nv;
        auto at = [&](double o, double u, double v) { return int(std::lround((o + u * fu + v * fv) * 320)); };
        out.insert({way, at(q.o.x, q.u.x, q.v.x), at(q.o.y, q.u.y, q.v.y), at(q.o.z, q.u.z, q.v.z)});
      }
  }
  return out;
}

/** 每个面一条：范围、朝向和贴图。一样就不用细比了。 */
std::multiset<std::array<int, 10>> faces(const render::Shape &s) {
  std::multiset<std::array<int, 10>> out;
  auto r = [](double v) { return int(std::lround(v * 320)); };
  for (const auto &q : s.quads) {
    const render::Vec3 a = q.o, b{q.o.x + q.u.x + q.v.x, q.o.y + q.u.y + q.v.y, q.o.z + q.u.z + q.v.z};
    out.insert({r(std::min(a.x, b.x)), r(std::min(a.y, b.y)), r(std::min(a.z, b.z)), r(std::max(a.x, b.x)), r(std::max(a.y, b.y)),
                r(std::max(a.z, b.z)), r(q.n.x), r(q.n.y), r(q.n.z), picture(q)});
  }
  return out;
}

/** 游戏里就没有方向的方块：转了还是原来的样子。 */
bool hasNoDirection(const BlockSpec &b) {
  const std::string_view n = b.name;
  for (const char *one : {"candle", ":sea_pickle", ":turtle_egg", ":sniffer_egg", ":brewing_stand", ":cake", "lantern", ":bamboo", ":fire",
                          ":soul_fire", "_coral_fan", ":seagrass", ":sunflower"})
    if (n.ends_with(one)) return true;
  if (!n.ends_with("_button") && !n.ends_with(":observer")) return false; // 朝上、朝下的只有一种摆法
  for (const auto &[key, value] : b.states)
    if (key.ends_with("facing_direction"))
      return value == schematic::StateValue(0) || value == schematic::StateValue(1) || value == schematic::StateValue("down"s) ||
             value == schematic::StateValue("up"s);
  return false;
}

/** 状态写不全方向的：地上、天花板上的拉杆只分南北和东西；花瓣、小垂滴叶左右翻时只换朝向，位置对不上（游戏自己也一样）。 */
bool turnsOnlyRoughly(const BlockSpec &b, int k) {
  const std::string_view n = b.name;
  if (n.ends_with(":lever")) {
    const auto it = b.states.find("lever_direction");
    return it != b.states.end() && (it->second == schematic::StateValue("up_north_south"s) || it->second == schematic::StateValue("up_east_west"s) ||
                                    it->second == schematic::StateValue("down_north_south"s) || it->second == schematic::StateValue("down_east_west"s));
  }
  return ((k >> 2) ^ (k >> 3)) & 1 && (n.ends_with(":pink_petals") || n.ends_with(":wildflowers") || n.ends_with(":leaf_litter") ||
                                        n.ends_with(":small_dripleaf_block"));
}

/** 状态转了再画，和画好再转，应当是同一个样子。分成 parts 份，这是第 part 份。 */
void testShapesTurn(int part, int parts) {
  int nth = 0;
  const auto raw = assets::inflateRaw(std::span(schematic::detail::kJavaBlocksDeflated, schematic::detail::kJavaBlocksDeflatedSize),
                                      schematic::detail::kJavaBlocksSize);
  CHECK(raw.has_value());
  if (!raw) return;
  std::set<std::pair<std::string, StateMap>> done;
  std::map<std::string, std::string> wrong;
  const std::string_view text(reinterpret_cast<const char *>(raw->data()), raw->size());
  for (std::size_t pos = 0; pos < text.size();) {
    const auto end = std::min(text.find('\n', pos), text.size());
    const auto line = text.substr(pos, end - pos);
    pos = end + 1;
    const auto tab = line.find('\t');
    if (line.starts_with("B ") || tab == std::string_view::npos || nth++ % parts != part) continue;
    const auto c = schematic::javaToBedrock(schematic::parseJavaState(line.substr(0, tab)));
    if (!c || !done.insert({c->block.name, c->block.states}).second || hasNoDirection(c->block)) continue;
    for (int k : {1, 4, 8, 13}) {
      if (turnsOnlyRoughly(c->block, k)) continue;
      const schematic::Transform t{k & 3, (k & 4) != 0, (k & 8) != 0};
      auto drawn = render::blockShape(c->block);
      render::transformShape(drawn, t.mirrorX, t.mirrorZ, t.rot);
      auto turned = c->block;
      turned.states = schematic::transformStates(turned.states, t);
      const auto redrawn = render::blockShape(turned);
      // 锁链交叉的两片各有一张图，转了会换过来，看不出来；书架镜像时书还在原来的格子里；红石线十字上的斑点不跟着转
      const bool pictures = !c->block.name.ends_with("chain") && !c->block.name.ends_with("redstone_wire") &&
                            !(c->block.name.ends_with("chiseled_bookshelf") && (k & 12));
      if (faces(drawn) != faces(redrawn) && outline(drawn, pictures) != outline(redrawn, pictures))
        wrong.try_emplace(c->block.name, std::string(line.substr(0, tab)) + " 转 " + std::to_string(k));
    }
  }
  for (const auto &[name, example] : wrong) std::printf("  形状转得不一致：%s（%s）\n", name.c_str(), example.c_str());
  CHECK(wrong.empty());
  CHECK(int(done.size()) > 5000 / parts);
}

void testCornerShapes() {
  // 朝东的楼梯，顶上那层占哪几块：西北 1、东北 2、西南 4、东南 8
  auto top = [](const char *corner) {
    int bits = 0;
    for (const auto &q : render::blockShape(block("oak_stairs", {{"weirdo_direction", 0}, {"minecraft:corner", std::string(corner)}})).quads)
      if (q.n.y > 0.5 && q.o.y > 0.9)
        for (int i = 0; i < 4; i++) {
          const double x = i & 1 ? 0.75 : 0.25, z = i & 2 ? 0.75 : 0.25;
          if (x > q.o.x && x < q.o.x + q.u.x && z > q.o.z && z < q.o.z + q.v.z) bits |= 1 << i;
        }
    return bits;
  };
  CHECK(top("none") == 10 && top("outer_left") == 2 && top("outer_right") == 8 && top("inner_left") == 11 && top("inner_right") == 14);
}

void testFill() {
  using render::Fill;
  const auto fill = [](const char *name, StateMap states = {}) { return render::fillOf(block(name, std::move(states))); };
  // 花名里带着别的方块的字（allium、wheat、azalea_leaves_flowered…）也不会认错
  for (const char *n : {"air", "allium", "wheat", "poppy", "torch", "redstone_torch", "wall_sign", "oak_standing_sign", "stone_button",
                        "rail", "redstone_wire", "lever", "vine", "frame", "wall_banner", "wooden_pressure_plate", "nether_wart", "web"})
    CHECK(fill(n) == Fill::None);
  for (const char *n : {"azalea_leaves_flowered", "oak_leaves", "glass", "red_stained_glass", "ice", "water", "lava", "oak_stairs",
                        "chest", "hopper", "fence_gate", "oak_fence", "iron_bars", "scaffolding", "oak_hanging_sign", "mob_spawner"})
    CHECK(fill(n) == Fill::Part);
  for (const char *n : {"stone", "grass_block", "oak_log", "beehive", "redstone_block", "packed_ice", "melon_block", "hay_block"})
    CHECK(fill(n) == Fill::Full);
  CHECK(fill("snow_layer", {{"height", 0}}) == Fill::None && fill("snow_layer", {{"height", 2}}) == Fill::Part);
}

/** 防掉边：每种方块站上去多高，一排两格时脚在左边一格上，右边一格还站不站得住。 */
void testStanding() {
  const auto height = [](const char *name, StateMap states = {}) { return int(render::standingOn(block(name, std::move(states))).height); };
  CHECK(height("stone") == 16 && height("glass") == 16 && height("oak_slab") == 8 && height("white_carpet") == 1 && height("bed") == 9);
  CHECK(height("oak_slab", {{"minecraft:vertical_half", "top"s}}) == 16 && height("waterlily") == 2 && height("soul_sand") == 14);
  CHECK(height("oak_fence") == 24 && height("fence_gate") == 24 && height("cobblestone_wall") == 24 && height("iron_bars") == 16);
  CHECK(height("snow_layer", {{"height", 0}}) == 0 && height("snow_layer", {{"height", 1}}) == 2 && height("snow_layer", {{"height", 7}}) == 14);
  CHECK(height("chest") == 15 && height("lantern", {{"hanging", 0}}) == 8 && height("sea_lantern") == 16 && height("candle_cake") == 8);
  CHECK(height("big_dripleaf") == 0 && height("big_dripleaf", {{"big_dripleaf_head", 1}, {"big_dripleaf_tilt", "none"s}}) == 15);
  for (const char *n : {"air", "water", "flowing_lava", "powder_snow", "torch", "colored_torch_red", "poppy", "wall_sign", "ladder", "rail",
                        "oak_door", "sea_pickle", "end_portal", "pink_petals"})
    CHECK(height(n) == 0);
  CHECK(height("trapdoor") == 3 && height("trapdoor", {{"open_bit", 1}}) == 16 && height("fence_gate", {{"open_bit", 1}}) == 0);

  game::SupportGrid g;
  g.oz = 0, g.ox = 0, g.ly = 63;
  const auto holds = [&](double feet) { return g.holds(0.2, 0.2, 0.8, 0.8, feet); };
  const auto next = [&](double feet, const char *here, const char *under) {
    g.here[0] = render::standingOn(block(here, {})), g.under[0] = render::standingOn(block(under, {}));
    return holds(feet);
  };
  CHECK(next(64, "stone", "air") && !next(64, "air", "stone") && !next(64, "air", "air"));        // 平地；低一格；悬空
  CHECK(!next(64, "lava", "stone") && !next(64, "water", "stone") && !next(64, "powder_snow", "stone")); // 同一层的岩浆、水、细雪
  CHECK(!next(64, "torch", "stone") && !next(64, "wall_sign", "air") && next(64, "oak_slab", "air"));    // 火把；半格高的台阶能下去
  CHECK(next(63.5, "air", "stone") && !next(63.5, "air", "oak_slab"));                             // 站在半砖上
  g.ly = 64; // 站在地毯上：地毯在 64 层，玻璃在下面；站在围墙上：墙在 63 层，高一格半
  CHECK(next(64.0625, "air", "glass") && next(64.0625, "white_carpet", "air") && !next(64.0625, "air", "torch"));
  CHECK(next(64.5, "air", "cobblestone_wall") && next(64.5, "air", "oak_fence") && !next(64.5, "air", "oak_slab"));
  CHECK(g.holds(9, 0, 9.6, 0.6, 64)); // 没读到的地方不拦

  // 窄的方块只在自己那一块上站得住：栅栏柱子占中间四格，连着东边的那根横杆伸到格子边上
  g.under[0] = render::standingOn(block("oak_fence", {}));
  CHECK(g.holds(0.5, 0.5, 1.1, 1.1, 64.5) && !g.holds(0.65, 0.2, 1.25, 0.8, 64.5));
  g.under[0] = render::standingOn(block("oak_fence", {}), 2);
  CHECK(g.holds(0.65, 0.2, 1.25, 0.8, 64.5) && !g.holds(0.2, 0.65, 0.8, 1.25, 64.5) && !g.holds(0, 0.2, 0.3, 0.8, 64.5));
  const auto arms = [](StateMap states) { return render::standingOn(block("oak_fence", std::move(states)), 15); };
  CHECK(render::armsFromNeighbours(block("oak_fence", {})) && !render::armsFromNeighbours(block("oak_fence", {{"minecraft:connection_north", 0}})));
  const auto told = arms({{"minecraft:connection_north", 1}, {"minecraft:connection_east", 0}, {"minecraft:connection_south", 0}, {"minecraft:connection_west", 0}});
  CHECK(told.part[0].x0 == 6 && told.part[0].x1 == 10 && told.part[1].z0 == 0 && told.part[1].z1 == 10); // 方块自己写着的算数

  // 下面这些照游戏自己的碰撞箱：玻璃板的一根横杆从格子中间开始，没有连着的才有柱子；围墙是一整块，直着过去、没有柱子的薄一点
  const auto at = [](const render::Standing &s, double x, double z) { // x、z 是一格的十六分之几
    for (int p = 0; p < s.parts; p++)
      if (x > s.part[p].x0 && x < s.part[p].x1 && z > s.part[p].z0 && z < s.part[p].z1) return true;
    return false;
  };
  const auto pane = [](unsigned to) { return render::standingOn(block("glass_pane", {}), to); };
  CHECK(at(pane(0), 8.5, 8.5) && !at(pane(0), 8.5, 5) && at(pane(1), 8.5, 7.5) && !at(pane(1), 8.5, 8.5));
  CHECK(at(pane(3), 12, 8.5) && at(pane(3), 8.5, 3) && !at(pane(3), 7.5, 8.5) && at(pane(10), 1, 8) && at(pane(10), 15, 8) && !at(pane(10), 8, 3));
  const auto wall = [](const char *east, const char *south, const char *west, int post) {
    return render::standingOn(block("cobblestone_wall", {{"wall_connection_type_east", std::string(east)},
                                                          {"wall_connection_type_south", std::string(south)},
                                                          {"wall_connection_type_west", std::string(west)},
                                                          {"wall_connection_type_north", "none"s},
                                                          {"wall_post_bit", post}}));
  };
  CHECK(at(wall("short", "none", "short", 1), 1, 4.5) && !at(wall("short", "none", "short", 0), 1, 4.5) && at(wall("short", "none", "short", 0), 1, 5.5));
  CHECK(at(wall("tall", "short", "none", 1), 15, 15) && !at(wall("tall", "short", "none", 1), 3, 8) && !at(wall("none", "none", "none", 1), 3, 8));
  CHECK(!at(render::standingOn(block("honey_block", {})), 0.5, 8) && !at(render::standingOn(block("waterlily", {})), 8, 15.5));
  CHECK(at(render::standingOn(block("dragon_egg", {})), 0.5, 0.5) && at(render::standingOn(block("conduit", {})), 4.5, 4.5));
}

/**
 * 防掉边：在随便铺的地面上乱走，脚下一直要有东西（走法照游戏：速度每刻留 0.546，再加上按键的）。看到的地面、速度比真的
 * 晚一刻，和游戏里一样。
 */
void testEdgeGuard() {
  std::mt19937 rng(7);
  const auto unit = [&] { return double(rng() % 10001) / 10000; };
  const char *kFloor[] = {"stone", "stone", "stone", "oak_slab", "glass", "oak_fence", "cobblestone_wall", "chest", "lantern", "air", "torch"};
  int fell = 0, stuck = 0, moved = 0;
  for (int round = 0; round < 400; round++) {
    constexpr int kWide = 24;
    std::vector<render::Standing> ground(kWide * kWide);
    const int gaps = int(rng() % 60);
    const char *odd = kFloor[rng() % std::size(kFloor)];
    const auto stone = render::standingOn(block("stone", {}));
    for (auto &g : ground) g = int(rng() % 100) < gaps ? render::standingOn(block(odd, {})) : stone;
    const double feet = 64, margin = 0.02 + 0.28 * unit(), accel = round % 2 ? 0.13 : 0.1;
    double x = kWide / 2 + unit(), z = kWide / 2 + unit(), vx = 0, vz = 0, shownX = 0, shownZ = 0, way = unit() * 6.28;
    const auto around = [&](double px, double pz) {
      game::EdgeGuard g;
      g.grid.valid = true, g.grid.ly = 63;
      g.grid.ox = int(std::floor(px)) - 3, g.grid.oz = int(std::floor(pz)) - 3;
      for (int i = 0; i < 7; i++)
        for (int k = 0; k < 7; k++) {
          const int cx = g.grid.ox + i, cz = g.grid.oz + k;
          if (cx >= 0 && cz >= 0 && cx < kWide && cz < kWide) g.grid.here[i * 7 + k] = ground[std::size_t(cx * kWide + cz)];
        }
      g.x = px, g.z = pz, g.feet = feet, g.margin = margin;
      return g;
    };
    if (!around(x, z).supported(0, 0, 0)) continue; // 一开始脚下就是空的
    for (int tick = 0; tick < 300; tick++) {
      if (rng() % 20 == 0) way = unit() * 6.28;
      const bool walking = rng() % 40 != 0;
      const double wx = walking ? std::cos(way) : 0, wz = walking ? std::sin(way) : 0;
      auto g = around(x, z);
      double gx = wx, gz = wz;
      if (g.settle()) std::tie(gx, gz) = g.input(wx, wz, shownX, shownZ, accel * 1.4);
      vx = vx * game::kGroundFriction + gx * accel, vz = vz * game::kGroundFriction + gz * accel;
      x += vx, z += vz;
      shownX = vx, shownZ = vz;
      moved += std::hypot(vx, vz) > 0.05;
      stuck += walking && std::hypot(vx, vz) < 0.001;
      if (!around(x, z).supported(0, 0, 0)) {
        fell++;
        break;
      }
    }
  }
  std::printf("  防掉边：走动 %d 刻，停住 %d 刻，掉下去 %d 次\n", moved, stuck, fell);
  CHECK(fell == 0 && moved > 20000);
}

void testJoins() {
  using render::Family;
  using render::joins;
  CHECK(render::connectFamily("minecraft:nether_brick_fence") == Family::BrickFence);
  CHECK(render::connectFamily("minecraft:copper_bars") == Family::Pane);
  CHECK(!joins(Family::Fence, block("nether_brick_fence", {}), 1, 0) && joins(Family::Fence, block("birch_fence", {}), 0, 1));
  const auto gate = block("oak_fence_gate", {{"minecraft:cardinal_direction", "north"s}, {"open_bit", 0}});
  CHECK(joins(Family::Fence, gate, 1, 0) && !joins(Family::Fence, gate, 0, 1) && !joins(Family::Pane, gate, 1, 0));
  const auto stairs = block("oak_stairs", {{"weirdo_direction", 0}, {"upside_down_bit", 0}}); // 高的在东：从东边挨着它才连
  CHECK(joins(Family::Pane, stairs, -1, 0) && !joins(Family::Pane, stairs, 1, 0) && !joins(Family::Pane, stairs, 0, 1));
  CHECK(joins(Family::Pane, block("cobblestone_wall", {}), 1, 0) && !joins(Family::Fence, block("cobblestone_wall", {}), 1, 0));
  CHECK(!joins(Family::Fence, block("oak_leaves", {}), 1, 0) && !joins(Family::Fence, block("pumpkin", {}), 1, 0));
  // 只有一面是平的：打开的活板门、展示架的背面、伸出去的活塞头；看着是整块却不连的
  const auto trapdoor = [](int direction, int open) { return block("oak_trapdoor", {{"direction", direction}, {"open_bit", open}, {"upside_down_bit", 0}}); };
  CHECK(joins(Family::Fence, trapdoor(1, 1), -1, 0) && !joins(Family::Fence, trapdoor(1, 1), 1, 0) && !joins(Family::Fence, trapdoor(1, 0), -1, 0));
  CHECK(joins(Family::Pane, trapdoor(3, 1), 0, -1) && !joins(Family::Pane, trapdoor(2, 1), 0, -1));
  // 绊线连绊线，和朝着它的绊线钩；紫颂茎连茎和花
  const auto hook = [](int direction) { return block("tripwire_hook", {{"direction", direction}}); };
  CHECK(joins(Family::Wire, block("trip_wire", {}), 1, 0) && !joins(Family::Wire, block("stone", {}), 1, 0));
  CHECK(joins(Family::Wire, hook(0), 0, -1) && !joins(Family::Wire, hook(0), 0, 1) && !joins(Family::Wire, hook(0), -1, 0));
  CHECK(joins(Family::Wire, hook(3), -1, 0) && joins(Family::Wire, hook(1), 1, 0) && joins(Family::Wire, hook(2), 0, 1));
  CHECK(joins(Family::Chorus, block("chorus_flower", {}), 1, 0) && !joins(Family::Chorus, block("end_stone", {}), 1, 0));
  const auto shelf = block("oak_shelf", {{"minecraft:cardinal_direction", "west"s}});
  CHECK(joins(Family::Fence, shelf, -1, 0) && !joins(Family::Fence, shelf, 1, 0) && !joins(Family::Pane, shelf, 0, 1));
  CHECK(joins(Family::Pane, block("piston_arm_collision", {{"facing_direction", 2}}), 0, -1) &&
        !joins(Family::Pane, block("piston_arm_collision", {{"facing_direction", 2}}), 0, 1));
  CHECK(joins(Family::Fence, block("composter", {}), 1, 0) && joins(Family::Fence, block("glass", {}), 1, 0));
  for (const char *n : {"white_shulker_box", "undyed_shulker_box", "barrier", "powder_snow", "water", "light_block_15", "structure_block", "chorus_flower"})
    CHECK(!joins(Family::Fence, block(n, {}), 1, 0) && !joins(Family::Pane, block(n, {}), 1, 0));
}

/** 挡不挡得住后面的实体：附加包、服务器自己加的方块样子不知道，看不见的基岩看得穿。 */
void testHides() {
  using render::Fill;
  for (const char *n : {"stone", "bedrock", "oak_planks", "obsidian"})
    CHECK(render::fillOf(block(n, {})) == Fill::Full && render::hidesEntities("minecraft:" + std::string(n)));
  for (const char *n : {"invisible_bedrock", "barrier", "glass"}) CHECK(render::fillOf(block(n, {})) == Fill::Part);
  CHECK(render::hidesEntities("stone") && !render::hidesEntities("minecraft:moving_block"));
  CHECK(!render::hidesEntities("server:chair") && !render::hidesEntities("addon:stone"));
}

/** 红石线伸向哪几边：和游戏自己的规则逐条对过（22295 种状态、一万五千种周围环境）。 */
void testDust() {
  using render::Reach;
  using At = std::map<std::array<int, 3>, BlockSpec>;
  const auto dust = block("redstone_wire", {{"redstone_signal", 0}}), stone = block("stone", {});
  const auto reaches = [](const At &at) { // 北东南西各一个字：. 不连，s 平着连，u 往上爬
    std::string out;
    for (const auto r : render::dustReaches([&](int x, int y, int z) -> const BlockSpec * {
           const auto it = at.find({x, y, z});
           return it == at.end() ? nullptr : &it->second;
         }))
      out += r == Reach::Up ? 'u' : r == Reach::Side ? 's' : '.';
    return out;
  };
  CHECK(render::reachesFromNeighbours(dust) && !render::reachesFromNeighbours(block("redstone_wire", {{"redstone_north", "none"s}})));
  CHECK(reaches({}) == "ssss" && reaches({{{0, 0, -1}, stone}}) == "ssss"); // 单独一格：十字
  CHECK(reaches({{{-1, 0, 0}, dust}}) == ".s.s" && reaches({{{0, 0, 1}, dust}}) == "s.s."); // 只连一边：直线
  CHECK(reaches({{{-1, 0, 0}, dust}, {{0, 0, 1}, dust}}) == "..ss");
  CHECK(reaches({{{1, 0, 0}, stone}, {{1, 1, 0}, dust}, {{0, 0, -1}, dust}}) == "su.."); // 爬上旁边的方块
  CHECK(reaches({{{1, 0, 0}, stone}, {{1, 1, 0}, dust}, {{0, 0, -1}, dust}, {{0, 1, 0}, stone}}) == "s.s."); // 头顶压着就爬不上去
  CHECK(reaches({{{1, 0, 0}, block("oak_slab", {{"minecraft:vertical_half", "top"s}})}, {{1, 1, 0}, dust}, {{0, 0, -1}, dust}}) == "ss..");
  CHECK(reaches({{{1, -1, 0}, dust}, {{0, 0, -1}, dust}}) == "ss.." && reaches({{{1, 0, 0}, stone}, {{1, -1, 0}, dust}, {{0, 0, -1}, dust}}) == "s.s.");
  const auto repeater = [](const char *way) { return block("unpowered_repeater", {{"minecraft:cardinal_direction", std::string(way)}}); };
  CHECK(reaches({{{1, 0, 0}, repeater("west")}, {{0, 0, -1}, dust}}) == "ss.." && reaches({{{1, 0, 0}, repeater("north")}, {{0, 0, -1}, dust}}) == "s.s.");
  const auto observer = [](const char *way) { return block("observer", {{"minecraft:facing_direction", std::string(way)}}); };
  CHECK(reaches({{{1, 0, 0}, observer("east")}, {{0, 0, -1}, dust}}) == "ss.." && reaches({{{1, 0, 0}, observer("west")}, {{0, 0, -1}, dust}}) == "s.s.");
  CHECK(reaches({{{1, 0, 0}, block("piston", {{"facing_direction", 5}})}, {{0, 0, -1}, dust}}) == "s.s." &&
        reaches({{{1, 0, 0}, block("piston", {{"facing_direction", 4}})}, {{0, 0, -1}, dust}}) == "ss..");
  // 画出来：直线用直线的图，拐角裁掉不连的两边，往上爬的另立一片
  const auto line = render::dustShape({Reach::None, Reach::Side, Reach::None, Reach::Side});
  CHECK(line.quads.size() == 1 && line.quads[0].tex == render::TexFace::Side);
  const auto corner = render::dustShape({Reach::None, Reach::None, Reach::Side, Reach::Up});
  CHECK(corner.quads.size() == 2 && corner.quads[0].tex == render::TexFace::Up && corner.quads[0].o.x == 0 && corner.quads[0].u.x == 11.0 / 16 &&
        corner.quads[0].o.z == 5.0 / 16 && corner.quads[1].u.y == 1);
  CHECK(render::dustShape({}).quads[0].u.x == 1); // 旧文件里没写往哪连，又没有周围可看：整个十字
}

/** 存的时候正按着的按钮、有人躺的床：放下去要是平常的样子，不然没有东西让它们松开。 */
/** For each side (down up north south west east) which way the top of its picture points, and the picture's name. */
std::pair<std::string, std::string> picturesOf(const BlockSpec &b) {
  std::string tops(6, '-'), names(6, '-');
  constexpr const char *kUp = "snuuuu", *kRight = "eewesn", *kDown = "nsdddd", *kLeft = "wwewns";
  for (const auto &q : render::blockShape(b).quads) {
    const std::size_t f = q.n.y < -0.9 ? 0 : q.n.y > 0.9 ? 1 : q.n.z < -0.9 ? 2 : q.n.z > 0.9 ? 3 : q.n.x < -0.9 ? 4 : 5;
    tops[f] = (q.texRot == 0 ? kUp : q.texRot == 1 ? kRight : q.texRot == 2 ? kDown : kLeft)[f];
    using render::TexFace;
    names[f] = q.tex == TexFace::Up ? 'u' : q.tex == TexFace::Down ? 'd' : q.tex == TexFace::North ? 'n' : q.tex == TexFace::South ? 's' :
               q.tex == TexFace::West ? 'w' : q.tex == TexFace::East ? 'e' : '?';
  }
  return {tops, names};
}

void testPictures() { // against the game's own functions, which name the picture of each side and turn it
  using P = std::pair<std::string, std::string>;
  const std::tuple<const char *, const char *, const char *> kCrafter[] = {
      {"down_east", "eeeeuu", "nswedu"}, {"down_north", "nnuunn", "nsudwe"}, {"down_south", "ssuuss", "nsduew"}, {"down_west", "wwwwuu", "nsewud"},
      {"up_east", "wwwwdd", "snweud"},   {"up_north", "ssddss", "snduwe"},   {"up_south", "nnddnn", "snudew"},   {"up_west", "eeeedd", "snewdu"},
      {"west_up", "eeuuuu", "duewns"},   {"east_up", "wwuuuu", "duwesn"},    {"north_up", "ssuuuu", "dunswe"},   {"south_up", "nnuuuu", "dusnew"}};
  for (const auto &[way, tops, names] : kCrafter)
    CHECK(picturesOf({"minecraft:crafter", {{"orientation", std::string(way)}}}) == P(tops, names));
  constexpr const char *kJigsaw[4][6][2] = {
      {{"nndddd", "nsudwe"}, {"nnuuuu", "snudew"}, {"nnuunn", "dunswe"}, {"ssuuss", "dusnew"}, {"wwwwuu", "duewns"}, {"eeeeuu", "duwesn"}},
      {{"wwdddd", "nsewud"}, {"eeuuuu", "snewdu"}, {"nnwwnn", "wensud"}, {"sseess", "wesndu"}, {"wwwwss", "weduns"}, {"eeeenn", "weudsn"}},
      {{"ssdddd", "nsduew"}, {"ssuuuu", "snduwe"}, {"nnddnn", "udnsew"}, {"ssddss", "udsnwe"}, {"wwwwdd", "udwens"}, {"eeeedd", "udewsn"}},
      {{"eedddd", "nswedu"}, {"wwuuuu", "snweud"}, {"nneenn", "ewnsdu"}, {"sswwss", "ewsnud"}, {"wwwwnn", "ewudns"}, {"eeeess", "ewdusn"}}};
  for (int turn = 0; turn < 4; turn++)
    for (int facing = 0; facing < 6; facing++)
      CHECK(picturesOf({"minecraft:jigsaw", StateMap{{"facing_direction", facing}, {"rotation", turn}}}) ==
            P(kJigsaw[turn][facing][0], kJigsaw[turn][facing][1]));
  constexpr const char *kDirs[6] = {"down", "up", "north", "south", "west", "east"};
  constexpr const char *kObserver[6] = {"snuuns", "snddsn", "ssuuud", "nnuudu", "eeduuu", "wwuduu"};
  constexpr const char *kBarrel[6] = {"sndddd", "snuuuu", "nnuunn", "ssuuss", "wwwwuu", "eeeeuu"};
  constexpr const char *kGlazed[6] = {"snuuuu", "snuuuu", "nseedu", "snwwud", "eeudnn", "wwduss"};
  constexpr const char *kCommand[6] = {"sndddd", "weuuuu", "nnuunn", "ssuuss", "wwwwuu", "eeeeuu"};
  constexpr const char *kDropper[6] = {"euuuuu", "ueuuuu"}; // the round front is the picture of the east
  for (int f = 0; f < 6; f++) {
    CHECK(picturesOf({"minecraft:observer", {{"minecraft:facing_direction", std::string(kDirs[f])}}}).first == kObserver[f]);
    CHECK(picturesOf({"minecraft:barrel", StateMap{{"facing_direction", f}}}).first == kBarrel[f]);
    CHECK(picturesOf({"minecraft:white_glazed_terracotta", StateMap{{"facing_direction", f}}}).first == kGlazed[f]);
    CHECK(picturesOf({"minecraft:command_block", StateMap{{"facing_direction", f}}}).first == kCommand[f]);
    CHECK(picturesOf({"minecraft:dropper", StateMap{{"facing_direction", f}}}).first == "snuuuu");
    if (f < 2) CHECK(picturesOf({"minecraft:dropper", StateMap{{"facing_direction", f}}}).second == kDropper[f]);
    if (f < 2) continue;
    constexpr const char *kVault[6] = {"", "", "snuuuu", "nsuuuu", "ewuuuu", "weuuuu"};
    CHECK(picturesOf({"minecraft:vault", {{"minecraft:cardinal_direction", std::string(kDirs[f])}}}).first == kVault[f]);
    CHECK(picturesOf({"minecraft:furnace", {{"minecraft:cardinal_direction", std::string(kDirs[f])}}}).first == "snuuuu");
  }
  for (int d = 0; d < 4; d++) {
    constexpr const char *kTurned[4] = {"nnuuuu", "eeuuuu", "ssuuuu", "wwuuuu"};
    for (const char *name : {"minecraft:beehive", "minecraft:loom", "minecraft:chiseled_bookshelf"})
      CHECK(picturesOf({name, StateMap{{"direction", d}}}).first == kTurned[d]);
  }
  for (const auto &[name, axis, tops] : std::vector<std::tuple<const char *, const char *, const char *>>{
           {"oak_log", "x", "weeeuu"}, {"oak_log", "y", "snuuuu"}, {"oak_log", "z", "nsuuss"}, {"bamboo_block", "x", "eeweuu"}, {"bamboo_block", "z", "snuusn"}})
    CHECK(picturesOf({std::string("minecraft:") + name, {{"pillar_axis", std::string(axis)}}}).first == tops);
  for (int d = 0; d < 4; d++) {
    constexpr const char *kTops[4][4] = {{"wwdddd", "wwuuuu", "wwwwdd", "wwwwuu"}, {"eedddd", "eeuuuu", "eeeedd", "eeeeuu"},
                                         {"sndddd", "snuuuu", "nnddnn", "nnuunn"}, {"nsdddd", "nsuuuu", "ssddss", "ssuuss"}};
    for (int over = 0; over < 2; over++)
      for (int open = 0; open < 2; open++)
        CHECK(picturesOf({"minecraft:trapdoor", {{"direction", d}, {"upside_down_bit", over}, {"open_bit", open}}}).first == kTops[d][open * 2 + over]);
    CHECK(picturesOf({"minecraft:oak_stairs", {{"weirdo_direction", d}, {"upside_down_bit", d & 1}}}).first == "snuuuu"); // laid by their place
  }
  // Dried kelp has two pictures for its sides; a cake shows its inside where it is eaten.
  CHECK(picturesOf({"minecraft:dried_kelp_block", {}}).second == "dunswe");
  CHECK(picturesOf({"minecraft:cake", StateMap{{"bite_counter", 0}}}).second[4] == '?' && picturesOf({"minecraft:cake", StateMap{{"bite_counter", 2}}}).second[4] == 'w');
}

/** 方块由哪几块拼成：每个朝上的面的范围，十六分之一格。 */
std::set<std::array<int, 5>> topsOf(const render::Shape &s) {
  std::set<std::array<int, 5>> out;
  for (const auto &q : s.quads)
    if (q.n.y > 0.9)
      out.insert({int(std::lround(16 * std::min(q.o.x, q.o.x + q.u.x + q.v.x))), int(std::lround(16 * q.o.y)),
                  int(std::lround(16 * std::min(q.o.z, q.o.z + q.u.z + q.v.z))), int(std::lround(16 * std::max(q.o.x, q.o.x + q.u.x + q.v.x))),
                  int(std::lround(16 * std::max(q.o.z, q.o.z + q.u.z + q.v.z)))});
  return out;
}

/** 用的是哪几张图。 */
std::set<render::TexFace> picturesIn(const render::Shape &s) {
  std::set<render::TexFace> out;
  for (const auto &q : s.quads) out.insert(q.tex);
  return out;
}

void testChests() {
  using render::TexFace;
  const auto facing = [](const char *name, const char *way) { return BlockSpec{std::string("minecraft:") + name, {{"minecraft:cardinal_direction", std::string(way)}}}; };
  const auto wide = [](const render::Quad &q) { return std::abs(q.u.x) + std::abs(q.u.z); };
  CHECK(render::isPairedChest("minecraft:chest") && render::isPairedChest("minecraft:waxed_oxidized_copper_chest") && !render::isPairedChest("minecraft:ender_chest") &&
        !render::isPairedChest("minecraft:barrel"));
  // 单个的：每面是整张贴图，四周的深色边都在
  for (const auto &q : render::blockShape(facing("chest", "south")).quads) {
    CHECK(q.t0u == 0 && q.t1u == 1 && q.t0v == 0 && q.t1v == 1 && q.onSide == (q.n.y < 0));
  }
  struct Case {
    const char *way;
    int dx, dz; // 正对着它看，右边那一半在哪边
  };
  for (const Case &c : {Case{"south", 1, 0}, Case{"north", -1, 0}, Case{"east", 0, -1}, Case{"west", 0, 1}}) {
    const auto chest = facing("trapped_chest", c.way);
    const auto left = render::chestHalf(chest, c.dx, c.dz), right = render::chestHalf(chest, -c.dx, -c.dz);
    CHECK(left.quads.size() == 7 && right.quads.size() == 7);
    // 中间那一面互相挡住；没有另一半时（已经放好了）照样是关着的箱子
    for (const auto &[half, other, dx, dz] : {std::tuple(&left, &right, c.dx, c.dz), std::tuple(&right, &left, -c.dx, -c.dz)}) {
      int seams = 0;
      for (const auto &q : half->quads) {
        const bool seam = std::lround(q.n.x) == dx && std::lround(q.n.z) == dz;
        CHECK(q.onSide == (seam || q.n.y < 0)); // 底面贴着地
        if (!seam) continue;
        seams++;
        CHECK(render::hiddenBy(q, *other));
      }
      CHECK(seams == 1);
    }
    // 锁一边一半，在正面、挨着中间；别的地方和侧面一样，朝外那头有深色边
    for (const bool r : {false, true}) {
      const auto &half = r ? right : left;
      int locks = 0, fronts = 0;
      const auto way = render::blockShape(chest);
      render::Vec3 n{};
      for (const auto &q : way.quads)
        if (q.tex == TexFace::Front) n = q.n;
      for (const auto &q : half.quads) {
        if (std::lround(q.n.x) != std::lround(n.x) || std::lround(q.n.z) != std::lround(n.z) || q.n.y != 0) continue;
        if (q.tex == TexFace::Front) {
          locks++;
          CHECK(q.twoSided && std::abs(wide(q) - 2.0 / 16) < 1e-9 && q.t0u == (r ? 8 : 6) / 16.0f && q.t1u == (r ? 10 : 8) / 16.0f);
          // 从中间往外两格
          const double middle = (q.o.x + q.u.x * (r ? 0 : 1) - 0.5) * c.dx * (r ? -1 : 1) + (q.o.z + q.u.z * (r ? 0 : 1) - 0.5) * c.dz * (r ? -1 : 1);
          CHECK(std::abs(middle - 0.5) < 1e-9);
        } else {
          fronts++;
          CHECK(q.tex == TexFace::Beside && std::abs(wide(q) - 15.0 / 16) < 1e-9 && q.t0u == (r ? 1 : 0) / 16.0f && q.t1u == (r ? 16 : 15) / 16.0f);
        }
      }
      CHECK(locks == 1 && fronts == 1);
    }
    // 另一半不在旁边（坏文件）：当单个的画
    CHECK(render::chestHalf(chest, c.dz, c.dx).quads.size() == 6 && render::chestHalf(chest, 0, 0).quads.size() == 6 && render::chestHalf(chest, 2, 0).quads.size() == 6);
  }
  CHECK(render::chestHalf({"minecraft:chest", {}}, 1, 0).quads.size() == 6);
}

void testShapesAsTheGame() { // 从游戏自己的画法里读出来的
  using render::TexFace;
  const auto wall = [](const char *n, const char *s, const char *w, const char *e, int post) {
    return topsOf(render::blockShape({"minecraft:cobblestone_wall",
                                      {{"wall_connection_type_north", std::string(n)}, {"wall_connection_type_south", std::string(s)},
                                       {"wall_connection_type_west", std::string(w)}, {"wall_connection_type_east", std::string(e)}, {"wall_post_bit", post}}}));
  };
  using Tops = std::set<std::array<int, 5>>;
  CHECK((wall("short", "short", "none", "none", 0) == Tops{{5, 13, 0, 11, 16}})); // 只有直的一段没有柱子
  CHECK((wall("none", "none", "tall", "tall", 0) == Tops{{0, 16, 5, 16, 11}}));
  CHECK((wall("short", "none", "none", "none", 0) == Tops{{4, 16, 4, 12, 12}, {5, 13, 0, 11, 4}}));
  CHECK((wall("none", "none", "none", "none", 0) == Tops{{4, 16, 4, 12, 12}}));
  CHECK((wall("none", "tall", "none", "short", 1) == Tops{{4, 16, 4, 12, 12}, {5, 16, 12, 11, 16}, {12, 13, 5, 16, 11}}));

  // 比较器后面两支火把亮不亮看方块名，前面那支看减法模式；output_lit_bit 不画出来
  const auto comparator = [](const char *name, int lit, int subtracts) {
    return picturesIn(render::blockShape({std::string("minecraft:") + name, {{"output_lit_bit", lit}, {"output_subtract_bit", subtracts}}}));
  };
  CHECK(!comparator("unpowered_comparator", 1, 0).contains(TexFace::Back) && comparator("unpowered_comparator", 0, 1).contains(TexFace::Back));
  CHECK(comparator("powered_comparator", 0, 0).contains(TexFace::Back) && !comparator("powered_comparator", 0, 1).contains(TexFace::Front));

  // 海带、垂泪藤只有一头是尖
  const BlockSpec kelp{"minecraft:kelp", {{"kelp_age", 3}}}, vine{"minecraft:weeping_vines", {}}, berries{"minecraft:cave_vines_body_with_berries", {}},
      cave{"minecraft:cave_vines", {}}, stone{"minecraft:stone", {}};
  CHECK(render::growsTo(kelp) == 1 && render::growsTo(vine) == -1 && render::growsTo(cave) == -1 && render::growsTo(stone) == 0);
  CHECK((picturesIn(render::grownShape(kelp, nullptr)) == std::set{TexFace::East, TexFace::West}));
  CHECK((picturesIn(render::grownShape(kelp, &stone)) == std::set{TexFace::East, TexFace::West}));
  CHECK((picturesIn(render::grownShape(kelp, &kelp)) == std::set{TexFace::Down}));
  CHECK((picturesIn(render::grownShape(cave, &berries)) == std::set{TexFace::Up}) && (picturesIn(render::grownShape(cave, &vine)) == std::set{TexFace::Down}));

  // 瓜梗长到多高画多高；连着瓜的只有半格，另有一片弯向瓜
  const auto top = [](const render::Shape &s) {
    double y = 0;
    for (const auto &q : s.quads) y = std::max(y, q.o.y);
    return int(std::lround(16 * y));
  };
  for (int growth = 0; growth < 8; growth++)
    CHECK(top(render::blockShape({"minecraft:melon_stem", {{"growth", growth}, {"facing_direction", 0}}})) == 2 * growth + 1);
  const auto bent = render::blockShape({"minecraft:pumpkin_stem", {{"growth", 7}, {"facing_direction", 4}}});
  CHECK(bent.quads.size() == 3 && bent.quads.back().tex == TexFace::Back && render::textureVariant({"minecraft:pumpkin_stem", {}}, TexFace::Back) == 1);

  // 铁栏杆是中间的一片；花从背后看贴图也是正的
  const auto bars = render::blockShape({"minecraft:iron_bars", {}}, [](int dx, int) { return dx != 0; });
  int sheets = 0;
  for (const auto &q : bars.quads) sheets += q.n.y == 0;
  CHECK(sheets == 1 && std::all_of(bars.quads.begin(), bars.quads.end(), [](const auto &q) { return q.twoSided && !q.alike; }));
  const auto poppy = render::blockShape({"minecraft:poppy", {}});
  CHECK(poppy.quads.size() == 2 && poppy.quads[0].twoSided && poppy.quads[0].alike);
}

void testAtRest() {
  using schematic::atRest;
  const auto one = [](std::string name, std::string key, schematic::StateValue was, schematic::StateValue is) {
    const StateMap others{{"direction", 2}, {"facing_direction", 3}, {"minecraft:cardinal_direction", "west"s}};
    auto states = others;
    states[key] = std::move(was);
    const auto b = atRest(block(name, states));
    states[key] = std::move(is);
    CHECK(b.name == "minecraft:" + name && b.states == states);
    CHECK(atRest(b).states == states);
    CHECK(atRest(block(name, others)).states == others); // 没有的状态不加
  };
  for (const char *n : {"observer", "trip_wire", "tripwire_hook", "lectern", "lightning_rod", "waxed_oxidized_lightning_rod"})
    one(n, "powered_bit", 1, 0), one(n, "powered_bit", 0, 0);
  for (const char *n : {"stone_button", "wooden_button", "pale_oak_button", "polished_blackstone_button"})
    one(n, "button_pressed_bit", 1, 0);
  for (const char *n : {"stone_pressure_plate", "light_weighted_pressure_plate", "bamboo_pressure_plate"})
    one(n, "redstone_signal", 15, 0), one(n, "redstone_signal", 3, 0);
  one("detector_rail", "rail_data_bit", 1, 0);
  one("sculk_sensor", "sculk_sensor_phase", 2, 0), one("calibrated_sculk_sensor", "sculk_sensor_phase", 1, 0);
  one("sculk_shrieker", "active", 1, 0), one("sculk_catalyst", "bloom", 1, 0);
  one("big_dripleaf", "big_dripleaf_tilt", "full_tilt"s, "none"s), one("big_dripleaf", "big_dripleaf_tilt", "none"s, "none"s);
  one("crafter", "crafting", 1, 0), one("bed", "occupied_bit", 1, 0), one("barrel", "open_bit", 1, 0);
  one("suspicious_sand", "brushed_progress", 3, 0);
  one("composter", "composter_fill_level", 7, 8), one("composter", "composter_fill_level", 8, 8), one("composter", "composter_fill_level", 3, 3);
  // 跟着旁边的红石走的、放的人决定的、长出来的：不动
  one("lever", "open_bit", 1, 1), one("oak_door", "open_bit", 1, 1), one("iron_trapdoor", "open_bit", 1, 1);
  one("golden_rail", "rail_data_bit", 1, 1), one("activator_rail", "rail_data_bit", 1, 1);
  one("dispenser", "triggered_bit", 1, 1), one("crafter", "triggered_bit", 1, 1), one("copper_bulb", "powered_bit", 1, 1);
  one("copper_bulb", "lit", 1, 1), one("trip_wire", "attached_bit", 1, 1), one("tripwire_hook", "attached_bit", 1, 1);
  one("redstone_wire", "redstone_signal", 9, 9), one("daylight_detector", "redstone_signal", 9, 9), one("wheat", "growth", 5, 5);
  one("bed", "head_piece_bit", 1, 1), one("sculk_shrieker", "can_summon", 1, 1), one("snow_layer", "covered_bit", 1, 1);
  // 只改「不算放错」的状态：投影比对的结果不变
  for (const auto &[name, key] : std::vector<std::pair<const char *, const char *>>{
           {"observer", "powered_bit"}, {"stone_button", "button_pressed_bit"}, {"detector_rail", "rail_data_bit"}, {"bed", "occupied_bit"},
           {"barrel", "open_bit"}, {"crafter", "crafting"}, {"sculk_shrieker", "active"}, {"composter", "composter_fill_level"},
           {"big_dripleaf", "big_dripleaf_tilt"}, {"suspicious_gravel", "brushed_progress"}, {"stone_pressure_plate", "redstone_signal"}})
    CHECK(!schematic::isPlacedState(block(name, {{key, 1}}), key));
  // 类型不对的（坏文件）不动
  CHECK(std::get<std::string>(atRest(block("observer", {{"powered_bit", "1"s}})).states.at("powered_bit")) == "1");
}

/** 准星面板写的方向：和画出来的形状一致（形状另外核对过），其余的逐个核对。 */
void testStateWords() {
  const auto is = [](const BlockSpec &b, const char *key, const std::string &words) {
    const auto got = schematic::stateWords(b, key);
    if (!got || *got != words) std::printf("  %s %s: %s\n", b.name.c_str(), key, got ? got->c_str() : "(none)");
    CHECK(got && *got == words);
  };
  // 方块的中间偏向哪边（楼梯：满高的那几面）
  const auto lean = [](const BlockSpec &b) -> std::string {
    double x0 = 9, x1 = -9, z0 = 9, z1 = -9;
    for (const auto &q : render::blockShape(b).quads) {
      if (b.name.ends_with("stairs") && !(q.n.y > 0.5 && q.o.y > 0.9)) continue;
      for (int c = 0; c < 4; c++) {
        const double x = q.o.x + (c & 1 ? q.u.x : 0) + (c & 2 ? q.v.x : 0), z = q.o.z + (c & 1 ? q.u.z : 0) + (c & 2 ? q.v.z : 0);
        x0 = std::min(x0, x), x1 = std::max(x1, x), z0 = std::min(z0, z), z1 = std::max(z1, z);
      }
    }
    const double x = x0 + x1 - 1, z = z0 + z1 - 1;
    return std::max(std::abs(x), std::abs(z)) < 0.05 ? "" : std::abs(x) > std::abs(z) ? (x < 0 ? "西" : "东") : z < 0 ? "北" : "南";
  };
  const std::map<std::string, std::string> kOther{{"北", "南"}, {"南", "北"}, {"西", "东"}, {"东", "西"}};
  const auto at = [&](const char *name, const char *key, schematic::StateValue v, const char *before, const char *after, bool away = false, StateMap more = {}) {
    more[key] = std::move(v);
    const auto b = block(name, more);
    const auto side = lean(b);
    CHECK(!side.empty());
    if (!side.empty()) is(b, key, before + (away ? kOther.at(side) : side) + after);
  };
  for (const char *d : {"north", "south", "west", "east"}) {
    const std::string dir = d;
    at("oak_door", "minecraft:cardinal_direction", dir, "门板在", "边", false, {{"open_bit", 0}, {"door_hinge_bit", 0}, {"upper_block_bit", 0}});
    at("lever", "lever_direction", dir, "贴在", "边", false, {{"open_bit", 0}});
    is(block("furnace", {{"minecraft:cardinal_direction", dir}}), "minecraft:cardinal_direction",
       dir == "north" ? "朝北" : dir == "south" ? "朝南" : dir == "west" ? "朝西" : "朝东");
  }
  for (int d = 0; d < 4; d++) {
    at("oak_door", "direction", d, "门板在", "边", false, {{"open_bit", 0}, {"door_hinge_bit", 0}, {"upper_block_bit", 0}});
    at("trapdoor", "direction", d, "挂在", "边", false, {{"open_bit", 1}, {"upside_down_bit", 0}});
    at("oak_stairs", "weirdo_direction", d, "高的一边朝", "", false, {{"upside_down_bit", 0}, {"minecraft:corner", "none"s}});
    at("cocoa", "direction", d, "贴在", "边", false, {{"age", 0}});
    at("tripwire_hook", "direction", d, "贴在", "边");
    at("vine", "vine_direction_bits", 1 << d, "贴在", "边");
    at("glow_lichen", "multi_face_direction_bits", 4 << d, "贴在", "面");
  }
  for (int d = 2; d < 6; d++) {
    at("stone_button", "facing_direction", d, "贴在", "边", false, {{"button_pressed_bit", 0}});
    at("ladder", "facing_direction", d, "贴在", "边");
    at("oak_wall_sign", "facing_direction", d, "朝", "", true);
    at("wall_banner", "facing_direction", d, "朝", "", true);
    at("frame", "facing_direction", d, "朝", "", true);
  }
  is(block("hopper", {{"facing_direction", 0}}), "facing_direction", "口朝下");
  is(block("hopper", {{"facing_direction", 2}}), "facing_direction", "口朝北");
  is(block("piston", {{"facing_direction", 2}}), "facing_direction", "朝南"); // 存的是反的
  is(block("sticky_piston", {{"facing_direction", 1}}), "facing_direction", "朝上");
  is(block("observer", {{"minecraft:facing_direction", "up"s}}), "minecraft:facing_direction", "脸朝上");
  is(block("unpowered_repeater", {{"minecraft:cardinal_direction", "south"s}, {"repeater_delay", 2}}), "minecraft:cardinal_direction", "输出朝北");
  is(block("unpowered_repeater", {{"repeater_delay", 2}}), "repeater_delay", "3 档");
  is(block("oak_door", {{"minecraft:cardinal_direction", "south"s}, {"open_bit", 1}, {"door_hinge_bit", 1}}), "minecraft:cardinal_direction", "关上时门板在西边");
  is(block("fence_gate", {{"minecraft:cardinal_direction", "south"s}, {"open_bit", 0}}), "minecraft:cardinal_direction", "朝南北");
  is(block("fence_gate", {{"minecraft:cardinal_direction", "west"s}, {"open_bit", 1}}), "minecraft:cardinal_direction", "往西开");
  is(block("anvil", {{"minecraft:cardinal_direction", "west"s}}), "minecraft:cardinal_direction", "东西向");
  is(block("bell", {{"attachment", "side"s}, {"direction", 0}}), "direction", "贴在北边");
  is(block("bell", {{"attachment", "hanging"s}, {"direction", 0}}), "direction", "");
  is(block("bed", {{"direction", 1}, {"head_piece_bit", 1}}), "direction", "床头朝西");
  is(block("oak_log", {{"pillar_axis", "y"s}}), "pillar_axis", "竖着");
  is(block("oak_log", {{"pillar_axis", "x"s}}), "pillar_axis", "东西向");
  is(block("rail", {{"rail_direction", 8}}), "rail_direction", "弯：北和西");
  is(block("golden_rail", {{"rail_direction", 2}}), "rail_direction", "往东上坡");
  is(block("torch", {{"torch_facing_direction", "west"s}}), "torch_facing_direction", "插在西边的方块上");
  is(block("torch", {{"torch_facing_direction", "top"s}}), "torch_facing_direction", "插在地上");
  is(block("lever", {{"lever_direction", "down_east_west"s}}), "lever_direction", "贴在顶上、东西向");
  is(block("standing_sign", {{"ground_sign_direction", 6}}), "ground_sign_direction", "朝西北");
  is(block("crafter", {{"orientation", "up_east"s}}), "orientation", "朝上、上边朝东");
  is(block("oak_slab", {{"minecraft:vertical_half", "top"s}}), "minecraft:vertical_half", "在上半");
  is(block("oak_stairs", {{"upside_down_bit", 1}}), "upside_down_bit", "倒着放");
  is(block("trapdoor", {{"upside_down_bit", 1}}), "upside_down_bit", "在上半");
  is(block("candle", {{"candles", 3}, {"lit", 1}}), "candles", "4 根");
  is(block("candle", {{"candles", 3}, {"lit", 1}}), "lit", "点着");
  is(block("chiseled_bookshelf", {{"books_stored", 5}}), "books_stored", "第 1、3 格有书");
  is(block("cauldron", {{"fill_level", 6}, {"cauldron_liquid", "lava"s}}), "cauldron_liquid", "装岩浆");
  is(block("cauldron", {{"fill_level", 6}, {"cauldron_liquid", "lava"s}}), "fill_level", "满的");
  // 不认得的、没有的状态、写坏了的：没有说法，照原来的名字和数字写
  CHECK(!schematic::stateWords(block("stone", {}), "direction") && !schematic::stateWords(block("stone", {{"some_state", 3}}), "some_state"));
  for (const char *key : {"facing_direction", "direction", "minecraft:cardinal_direction", "weirdo_direction", "rail_direction", "ground_sign_direction",
                          "coral_direction", "minecraft:block_face", "orientation", "lever_direction", "pillar_axis"})
    for (const auto &v : {schematic::StateValue(99), schematic::StateValue(-7), schematic::StateValue("nonsense"s), schematic::StateValue(""s)})
      CHECK(!schematic::stateWords(block("furnace", {{key, v}}), key));
}

} // namespace

int testBlockStates() {
  gFailed = 0;
  std::printf("  block states\n");
  testCompared();
  testAtRest();
  testStateWords();
  testJavaStates();
  testStairCorners();
  testDoorHalves();
  testPaletteOrder();
  testFill();
  testStanding();
  testEdgeGuard();
  testCornerShapes();
  testJoins();
  testHides();
  testDust();
  testPictures();
  testChests();
  testShapesAsTheGame();
  return gFailed;
}

int testShapesTurning(int part, int parts) {
  gFailed = 0;
  testShapesTurn(part, parts);
  return gFailed;
}
