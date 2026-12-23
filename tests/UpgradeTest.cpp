// 旧版本 Bedrock 文件里的方块换成现在的名字和状态。
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include "schematic/BlockEntities.h"
#include "schematic/BlockUpgrade.h"
#include "schematic/JavaStructure.h"

namespace {

using namespace lamium;
using schematic::BlockSpec;
using schematic::StateMap;
using std::string_literals::operator""s;

int gFailed = 0;

#define CHECK(...)                                                                                                     \
  do {                                                                                                                 \
    if (!(__VA_ARGS__)) gFailed++, std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__);                  \
  } while (0)

constexpr std::int32_t version(int minor, int patch, int revision) { return 1 << 24 | minor << 16 | patch << 8 | revision; }

/** 状态换过以后是什么；version 0 = 文件里没写版本。 */
StateMap after(const char *name, StateMap states, std::int32_t version) {
  BlockSpec b{"minecraft:"s + name, std::move(states), version};
  schematic::upgradeBedrockBlock(b);
  CHECK(b.name == "minecraft:"s + name);
  return b.states;
}

/** "chest|facing_direction=i4" */
BlockSpec parse(const std::string &text) {
  const auto bar = text.find('|');
  BlockSpec b{"minecraft:" + text.substr(0, bar), {}};
  std::istringstream in(text.substr(bar + 1));
  for (std::string part; std::getline(in, part, ',');) {
    const auto eq = part.find('=');
    const auto value = part.substr(eq + 2);
    if (part[eq + 1] == 's') b.states[part.substr(0, eq)] = value;
    else b.states[part.substr(0, eq)] = std::int32_t(std::stoi(value));
  }
  return b;
}

void testBeehive() {
  // 1.16.100 以前蜂箱、蜂巢的朝向叫 facing_direction（2 北、3 南、4 西、5 东），现在叫 direction（0 南、1 西、2 北、3 东）
  constexpr int kNow[6] = {0, 0, 2, 0, 1, 3};
  for (const char *hive : {"beehive", "bee_nest"})
    for (int f = 2; f < 6; f++)
      for (const auto from : {version(14, 0, 3), version(16, 0, 14), 0})
        CHECK(after(hive, {{"facing_direction", f}, {"honey_level", 5}}, from) ==
              StateMap{{"direction", kNow[f]}, {"honey_level", 5}});
  CHECK(after("beehive", {{"direction", 1}, {"honey_level", 0}}, version(16, 100, 0)) == StateMap{{"direction", 1}, {"honey_level", 0}});
}

void testSameVersion() {
  // 发光地衣的方向位在 1.18.10 换过；写着 1.18.10.1 的文件已经是新的，那之后没改版本号的改动（换名字）还要换
  const StateMap north{{"multi_face_direction_bits", 16}}, old{{"multi_face_direction_bits", 4}};
  CHECK(after("glow_lichen", old, version(17, 10, 0)) == north && after("glow_lichen", old, version(18, 10, 1)) == old);
  CHECK(after("glow_lichen", old, version(21, 60, 33)) == old && after("glow_lichen", old, 0) == old);
  BlockSpec egg{"minecraft:frog_egg", {}, version(18, 10, 1)};
  CHECK(schematic::upgradeBedrockBlock(egg) && egg.name == "minecraft:frog_spawn");
}

/** 从 1.16.201 到 1.26.40 每个版本的方块里挑的：版本、旧的、现在的（照公开的升级表一步步换出来的）。 */
void testOldBlocks(const std::string &dir) {
  std::ifstream in(dir + "/old_blocks.txt.gz", std::ios::binary);
  const auto text = schematic::gunzipIfNeeded({std::istreambuf_iterator<char>(in), {}});
  std::istringstream lines(std::string(text.begin(), text.end()));
  int count = 0, wrong = 0;
  for (std::string line; std::getline(lines, line); count++) {
    const auto a = line.find('\t'), b = line.find('\t', a + 1);
    const auto old = parse(line.substr(a + 1, b - a - 1)), now = parse(line.substr(b + 1));
    auto got = old;
    got.version = std::stoi(line.substr(0, a));
    schematic::upgradeBedrockBlock(got);
    bool ok = got.name == now.name && got.states == now.states;
    // 没写版本：不加新状态，改了含义但没改名字的不动，别的一样
    got = old;
    schematic::upgradeBedrockBlock(got);
    const bool ambiguous = old.states.contains("multi_face_direction_bits") || old.states == StateMap{{"facing_direction", 0}};
    ok &= got.name == now.name;
    for (const auto &[key, value] : got.states)
      if (const auto it = now.states.find(key); it == now.states.end() || it->second != value) ok &= ambiguous;
    if (!ok && wrong++ < 5) std::printf("  换错了：%s\n", line.c_str());
  }
  CHECK(count > 1000 && wrong == 0);
}

void testHeads() {
  // 1.21.40 以前七种头颅都是 skull，种类只在方块实体里
  schematic::McStructure s;
  s.size = {4, 1, 1};
  s.blocks = {0, 0, 0, 0};
  s.palette = {{"minecraft:skull", {{"facing_direction", 1}}, version(20, 0, 33)}};
  for (int i = 0; i < 3; i++) s.blockExtras[std::size_t(i)].head = i == 2 ? 6 : i * 2; // 骷髅、僵尸、猪灵；第四个没有数据
  for (auto &b : s.palette) schematic::upgradeBedrockBlock(b);
  schematic::splitByBlockEntity(s);
  const auto at = [&](std::size_t i) { return s.palette[std::size_t(s.blocks[i])]; };
  CHECK(at(0).name == "minecraft:skeleton_skull" && at(1).name == "minecraft:zombie_head" &&
        at(2).name == "minecraft:piglin_head" && at(3).name == "minecraft:skeleton_skull");
  CHECK(at(2).states == StateMap{{"facing_direction", 1}});
}

/** 容器里的物品：没有版本号，旧名字加数据值直接换成现在的名字；现在的物品数据值是 0，不能换错。 */
void testItems() {
  using schematic::upgradeBedrockItem;
  CHECK(upgradeBedrockItem("minecraft:skull", 0) == "minecraft:skeleton_skull");
  CHECK(upgradeBedrockItem("minecraft:skull", 6) == "minecraft:piglin_head");
  CHECK(upgradeBedrockItem("wool", 14) == "minecraft:red_wool");
  CHECK(upgradeBedrockItem("minecraft:dye", 4) == "minecraft:lapis_lazuli"); // 两步：染料拆开以后才有的名字
  CHECK(upgradeBedrockItem("minecraft:stone_slab", 3) == "minecraft:cobblestone_slab");
  CHECK(upgradeBedrockItem("minecraft:nametag", 5) == "minecraft:name_tag");
  CHECK(upgradeBedrockItem("minecraft:log", 1) == "minecraft:spruce_log");
  // 名字现在还在用、数据值 0 就是它自己的
  for (const char *same : {"stone", "sand", "dirt", "coal", "bucket", "sandstone", "sponge", "anvil", "tnt", "prismarine",
                           "quartz_block", "purpur_block", "cobblestone_wall", "red_sandstone", "redstone", "hopper"})
    CHECK(upgradeBedrockItem("minecraft:"s + same, 0) == "minecraft:"s + same);
  CHECK(upgradeBedrockItem("minecraft:stone", 1) == "minecraft:granite");
  CHECK(upgradeBedrockItem("minecraft:bucket", 10) == "minecraft:lava_bucket");
  CHECK(upgradeBedrockItem("minecraft:bed", 14) == "minecraft:bed"); // 床、旗帜、药水现在也靠数据值分
  CHECK(upgradeBedrockItem("minecraft:diamond_pickaxe", 300) == "minecraft:diamond_pickaxe"); // 1.16 以前是损耗
  CHECK(upgradeBedrockItem("my:wool", 3) == "my:wool"); // 模组的物品不动
}

} // namespace

int testBlockUpgrade(const std::string &dir) {
  gFailed = 0;
  testBeehive();
  testSameVersion();
  testOldBlocks(dir);
  testHeads();
  testItems();
  return gFailed;
}
