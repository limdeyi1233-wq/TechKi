// 方块状态：哪些算「放错方向」、楼梯拐角、门的两半、Java 文件里的状态、虚影的形状和状态转得一不一致。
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
#include <vector>

#include "assets/Image.h"
#include "game/BlockReader.h"
#include "render/Shapes.h"
#include "schematic/JavaBlocks.h"
#include "schematic/Neighbours.h"
#include "schematic/PaletteIndex.h"
#include "schematic/Placement.h"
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
  for (const char *one : {"candle", ":sea_pickle", ":turtle_egg", ":sniffer_egg", ":brewing_stand", ":cake", "lantern"})
    if (n.ends_with(one)) return true;
  if (!n.ends_with("_button") && !n.ends_with(":observer")) return false; // 朝上、朝下的只有一种摆法
  for (const auto &[key, value] : b.states)
    if (key.ends_with("facing_direction"))
      return value == schematic::StateValue(0) || value == schematic::StateValue(1) || value == schematic::StateValue("down"s) ||
             value == schematic::StateValue("up"s);
  return false;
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
      const schematic::Transform t{k & 3, (k & 4) != 0, (k & 8) != 0};
      auto drawn = render::blockShape(c->block);
      render::transformShape(drawn, t.mirrorX, t.mirrorZ, t.rot);
      auto turned = c->block;
      turned.states = schematic::transformStates(turned.states, t);
      const auto redrawn = render::blockShape(turned);
      // 锁链交叉的两片各有一张图，转了会换过来，看不出来；书架镜像时书还在原来的格子里
      const bool pictures = !c->block.name.ends_with("chain") && !(c->block.name.ends_with("chiseled_bookshelf") && (k & 12));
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

/** 防掉边：一排两格，脚在左边一格上，右边一格还站不站得住。 */
void testStanding() {
  const auto height = [](const char *name, StateMap states = {}) { return render::standingHeight(block(name, std::move(states))); };
  CHECK(height("stone") == 16 && height("glass") == 16 && height("oak_slab") == 8 && height("white_carpet") == 1 && height("bed") == 9);
  CHECK(height("oak_slab", {{"minecraft:vertical_half", "top"s}}) == 16 && height("waterlily") == 1 && height("oak_fence") == 16);
  for (const char *n : {"air", "water", "flowing_lava", "powder_snow", "torch", "poppy", "wall_sign", "ladder", "rail", "oak_door"})
    CHECK(height(n) == 0);
  CHECK(height("trapdoor") == 3 && height("trapdoor", {{"open_bit", 1}}) == 0 && height("fence_gate", {{"open_bit", 1}}) == 0);

  game::SupportGrid g;
  g.oz = 0, g.ox = 0, g.ly = 63;
  const auto next = [&](double feet, const char *here, const char *under) {
    g.here[0] = std::uint8_t(height(here)), g.under[0] = std::uint8_t(height(under));
    return g.holds(0, 0, feet);
  };
  CHECK(next(64, "stone", "air") && !next(64, "air", "stone") && !next(64, "air", "air"));        // 平地；低一格；悬空
  CHECK(!next(64, "lava", "stone") && !next(64, "water", "stone") && !next(64, "powder_snow", "stone")); // 同一层的岩浆、水、细雪
  CHECK(!next(64, "torch", "stone") && !next(64, "wall_sign", "air") && next(64, "oak_slab", "air"));    // 火把；半格高的台阶能下去
  CHECK(next(63.5, "air", "stone") && !next(63.5, "air", "oak_slab"));                             // 站在半砖上
  g.ly = 64; // 站在地毯上：地毯在 64 层，玻璃在下面
  CHECK(next(64.0625, "air", "glass") && next(64.0625, "white_carpet", "air") && !next(64.0625, "air", "torch"));
  CHECK(g.holds(9, 0, 64)); // 没读到的地方不拦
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
}

} // namespace

int testBlockStates() {
  gFailed = 0;
  std::printf("  block states\n");
  testCompared();
  testJavaStates();
  testStairCorners();
  testDoorHalves();
  testPaletteOrder();
  testFill();
  testStanding();
  testCornerShapes();
  testJoins();
  return gFailed;
}

int testShapesTurning(int part, int parts) {
  gFailed = 0;
  testShapesTurn(part, parts);
  return gFailed;
}
