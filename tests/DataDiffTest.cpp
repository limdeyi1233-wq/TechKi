// 只写在方块实体里的（颜色、开口、朝向、音高、花盆里的）对不对，箱子该和哪边的连，说成什么话。
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "nbt/Nbt.h"
#include "schematic/BlockEntities.h"
#include "schematic/Chests.h"
#include "schematic/DataDiff.h"
#include "schematic/Placement.h"

namespace {

using namespace lamium;
using namespace lamium::schematic;
using What = DataDiff::What;

int failures = 0;
#define CHECK(...)                                                                                                     \
  do {                                                                                                                 \
    if (!(__VA_ARGS__)) {                                                                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__);                                               \
      failures++;                                                                                                      \
    }                                                                                                                  \
  } while (0)

/** 世界里的方块实体，照游戏存的读（id、坐标和 fill 写的）。 */
BlockExtra saved(const std::string &id, const std::function<void(nbt::Writer &)> &fill = {}) {
  nbt::Writer w;
  w.stringTag("id", id);
  w.intTag("x", 10), w.intTag("y", 64), w.intTag("z", -3);
  if (fill) fill(w);
  const std::string bytes = std::string("\x0a\0\0", 3) + w.finish();
  const auto root = nbt::parse({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()});
  return readBlockEntity(*root.tag->asCompound());
}

BlockSpec block(const std::string &name, int facing = -1) {
  BlockSpec b;
  b.name = "minecraft:" + name;
  if (facing >= 0) b.states["facing_direction"] = facing;
  return b;
}

/** 投影里是 want（方块实体 file 补全过），世界里同样的方块、方块实体是 world。 */
DataDiff between(const BlockSpec &b, const BlockExtra &file, const BlockExtra &world) {
  return dataDiff(withData(b, file), &file, withData(b, world), world);
}

void colours() {
  const auto bed = [](int c) { return saved("Bed", [c](nbt::Writer &w) { w.byteTag("color", std::int8_t(c)); }); };
  const auto want = withData(block("bed"), bed(14));
  CHECK(want.color == 14 && mayHaveData(want) && hasData(want, nullptr));
  CHECK(!between(block("bed"), bed(14), bed(14)));
  const auto d = between(block("bed"), bed(14), bed(0));
  CHECK((d.what == What::Colour && d.want == 14 && d.have == 0));
  CHECK(dataWord(want, d) == "颜色不对");
  CHECK(dataChange(want, d, true) == "白床 → 红床");
  CHECK(dataLine(want, d, true) == "颜色不对：应该是红床，现在是白床");
  // 旗帜的 Base 从黑色数起
  const auto banner = [](int base) { return saved("Banner", [base](nbt::Writer &w) { w.intTag("Base", base); }); };
  const auto b = between(block("wall_banner", 3), banner(15), banner(1));
  CHECK((b.what == What::Colour && b.want == 0 && b.have == 14));
  CHECK(dataChange(withData(block("wall_banner", 3), banner(15)), b, true) == "红色旗帜 → 白色旗帜");
  // 文件没写颜色（或者换成了别的方块）：不比
  CHECK(!mayHaveData(block("bed")) && !dataDiff(block("bed"), nullptr, withData(block("bed"), bed(3)), bed(3)));
}

void turns() {
  const auto box = [](int f) { return saved("ShulkerBox", [f](nbt::Writer &w) { w.byteTag("facing", std::int8_t(f)); }); };
  const auto want = withData(block("red_shulker_box"), box(2));
  const auto d = between(block("red_shulker_box"), box(2), box(1));
  CHECK((d.what == What::Turn && d.want == 2 && d.have == 1));
  CHECK(!between(block("red_shulker_box"), box(5), box(5)));
  CHECK(dataWord(want, d) == "开口不对" && dataLine(want, d, true) == "开口不对：应该朝北，现在朝上");
  CHECK(turnWords(want) == "朝北" && turnWords(block("red_shulker_box")).empty());

  const auto head = [](float yaw) { return saved("Skull", [yaw](nbt::Writer &w) { w.floatTag("Rotation", yaw); }); };
  const auto floor = block("creeper_head", 1);
  CHECK(!between(floor, head(-90), head(270)) && !between(floor, head(-180), head(180)) && !between(floor, head(0), head(359.9f)));
  const auto h = between(floor, head(112.5f), head(0));
  CHECK((h.what == What::Turn && h.want == 5 && h.have == 0));
  CHECK(dataLine(withData(floor, head(112.5f)), h, true) == "朝向不对：应该朝东偏南，现在朝北");
  CHECK(!between(block("creeper_head", 4), head(90), head(0))); // 挂在墙上的：朝哪边在方块状态里
  // 投影转了、翻了：want 是转过的
  const auto turned = transformBlock(withData(floor, head(0)), {1, false, false});
  CHECK((turned.turn == 4 && !dataDiff(turned, nullptr, withData(floor, head(90)), head(90))));
}

void pitchesAndPlants() {
  const auto note = [](int n) { return saved("Music", [n](nbt::Writer &w) { w.byteTag("note", std::int8_t(n)); }); };
  const auto want = block("noteblock");
  auto d = between(want, note(7), note(3));
  CHECK((d.what == What::Pitch && dataLine(want, d, true) == "音高不对：应该是 7，现在是 3，再点 4 下"));
  d = between(want, note(1), note(24));
  CHECK((d.what == What::Pitch && dataLine(want, d, true) == "音高不对：应该是 1，现在是 24，再点 2 下"));
  CHECK(!between(want, note(0), note(0)));
  CHECK(mayHaveData(want) && !hasData(want, nullptr) && !dataDiff(want, nullptr, want, note(3))); // 文件里没有它的方块实体
  const BlockExtra bare;
  CHECK(!hasData(want, &bare) && !dataDiff(want, &bare, want, note(3)));

  const auto pot = [](const char *plant) {
    return saved("FlowerPot", [plant](nbt::Writer &w) {
      if (!*plant) return;
      w.beginCompound("PlantBlock");
      w.stringTag("name", std::string("minecraft:") + plant);
      w.beginCompound("states"), w.endCompound();
      w.intTag("version", 18168865);
      w.endCompound();
    });
  };
  const auto b = block("flower_pot");
  CHECK(!between(b, pot("poppy"), pot("poppy")) && !between(b, pot(""), pot("")));
  CHECK(!between(b, pot("open_eyeblossom"), pot("closed_eyeblossom"))); // 白天黑夜自己开合
  d = between(b, pot("poppy"), pot(""));
  CHECK((d.what == What::Plant && dataWord(b, d) == "没种" && dataLine(b, d, true).starts_with("还没种")));
  d = between(b, pot("poppy"), pot("dandelion"));
  CHECK((d.what == What::Plant && dataWord(b, d) == "种错了" && dataChange(b, d, true).find(" → ") != std::string::npos));
  d = between(b, pot(""), pot("dandelion")); // 文件说是空的
  CHECK((d.what == What::Plant && dataWord(b, d) == "多种了"));
  CHECK(!dataDiff(b, nullptr, withData(b, pot("dandelion")), pot("dandelion"))); // 文件没说
}

void chests() {
  McStructure s;
  s.size = {4, 1, 1};
  BlockSpec chest = block("chest");
  chest.states["minecraft:cardinal_direction"] = std::string("south");
  s.palette = {chest};
  s.blocks.assign(4, 0);
  const auto one = std::make_shared<const std::string>("x");
  s.blockExtras[0].nbt = s.blockExtras[1].nbt = s.blockExtras[2].nbt = one; // 0 和 1 是一对，2 单个的，3 文件里没有方块实体
  s.blockExtras[0].pairDx = 1, s.blockExtras[1].pairDx = -1;
  Placement p;
  p.origin = {100, 64, 200};
  using Side = std::optional<int>;
  CHECK((chestSide(s, p, {100, 64, 200}) == Side(5) && chestSide(s, p, {101, 64, 200}) == Side(4)));
  CHECK((chestSide(s, p, {102, 64, 200}) == Side(0) && !chestSide(s, p, {103, 64, 200}) && !chestSide(s, p, {104, 64, 200})));
  p.transform.rot = 1; // 顺时针转 90°：东变南
  CHECK((chestSide(s, p, {100, 64, 200}) == Side(3) && chestSide(s, p, {100, 64, 201}) == Side(2)));
  s.blockExtras[2].pairDx = 1, s.blockExtras[2].pairDz = 0; // 说和 3 连着，3 没说：照它说的
  p.transform.rot = 0;
  CHECK(chestSide(s, p, {102, 64, 200}) == Side(5));
  s.size = {3, 1, 1}, s.blocks.resize(3); // 另一半在文件外面
  CHECK(!chestSide(s, p, {102, 64, 200}));
  CHECK((sideOf(0, 0) == 0 && sideOf(0, -1) == 2 && sideOf(0, 1) == 3 && sideOf(-1, 0) == 4 && sideOf(1, 0) == 5));

  const auto pair = [](int want, int have) {
    DataDiff d;
    d.what = What::Pair, d.want = want, d.have = have;
    return d;
  };
  CHECK(dataWord(chest, pair(5, 0)) == "没连上" && dataLine(chest, pair(5, 0), true) == "还没和东边那个连成大箱子：拆掉这个再放");
  CHECK(dataWord(chest, pair(5, 4)) == "连错了" && dataWord(chest, pair(0, 2)) == "不该连");
  CHECK(mayHaveData(chest) && hasData(chest, &s.blockExtras[0]) && !hasData(chest, nullptr) && !mayHaveData(block("ender_chest")));
}

/** 旧文件的头颅：一样的方块按方块实体分成几种；和世界里比的时候照样。 */
void split() {
  McStructure s;
  s.size = {4, 1, 1};
  s.palette = {block("skeleton_skull", 1)};
  s.blocks.assign(4, 0);
  for (int i = 0; i < 3; i++)
    s.blockExtras[std::size_t(i)] = saved("Skull", [i](nbt::Writer &w) {
      w.byteTag("SkullType", std::int8_t(i == 2 ? 4 : 0));
      w.floatTag("Rotation", i == 1 ? 90.0f : 0.0f);
    });
  splitByBlockEntity(s);
  const auto at = [&](std::size_t c) -> const BlockSpec & { return s.palette[std::size_t(s.blocks[c])]; };
  CHECK(at(0).turn == 0 && at(1).turn == 4 && at(1).name == "minecraft:skeleton_skull");
  CHECK(at(2).name == "minecraft:creeper_head" && at(2).turn == 0 && at(3).turn == -1);
  CHECK(s.palette.size() == 4);
}

} // namespace

int testDataDiff() {
  colours();
  turns();
  pitchesAndPlants();
  chests();
  split();
  return failures;
}
