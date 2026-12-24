// 一个物品名下有好几种的（床、旗帜按颜色，药水、药箭按里面的药）：名字后面带的号码、怎么叫、材料清单分开算、
// 身上没有那种颜色时拿哪一个。
#include <cstdio>
#include <map>
#include <string>

#include "nbt/Nbt.h"
#include "schematic/BlockEntities.h"
#include "schematic/EasyPlace.h"
#include "schematic/ItemKinds.h"
#include "schematic/JavaBlocks.h"
#include "schematic/Materials.h"
#include "schematic/McStructure.h"
#include "schematic/Names.h"

namespace {

using namespace lamium;
using namespace lamium::schematic;
using std::string_literals::operator""s;

int failures = 0;
#define CHECK(...)                                                                                                     \
  do {                                                                                                                 \
    if (!(__VA_ARGS__)) {                                                                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__);                                               \
      failures++;                                                                                                      \
    }                                                                                                                  \
  } while (0)

BlockSpec coloured(const char *name, int color, StateMap states = {}) {
  BlockSpec b{"minecraft:"s + name, std::move(states)};
  b.color = color;
  return b;
}

void names() {
  CHECK(withKind("minecraft:bed", 11) == "minecraft:bed#11" && withKind("minecraft:bed", 0) == "minecraft:bed#0");
  CHECK(withKind("minecraft:bed", -1) == "minecraft:bed" && withKind("minecraft:bed", 16) == "minecraft:bed");
  CHECK(withKind("minecraft:stone", 3) == "minecraft:stone" && withKind("minecraft:diamond_sword", 700) == "minecraft:diamond_sword");
  CHECK(withKind("minecraft:arrow", 0) == "minecraft:arrow" && withKind("minecraft:arrow", 6) == "minecraft:arrow#6");
  CHECK(withKind("minecraft:potion", 60) == "minecraft:potion#60"); // a newer one than here
  CHECK(splitKind("minecraft:bed#11") == std::pair{std::string_view("minecraft:bed"), 11});
  CHECK(splitKind("minecraft:bed") == std::pair{std::string_view("minecraft:bed"), -1});
  CHECK(splitKind("minecraft:bed#").second == -1 && splitKind("minecraft:bed#1x").second == -1 && splitKind("").second == -1);
  CHECK(idOf("minecraft:potion#7") == "minecraft:potion" && idOf("minecraft:stone") == "minecraft:stone");
  CHECK(anyKind("minecraft:bed") && anyKind("minecraft:banner") && !anyKind("minecraft:bed#3") && !anyKind("minecraft:potion"));

  const std::map<std::string, std::pair<const char *, const char *>> kNames = {
      {"minecraft:bed#0", {"白床", "white_bed"}},
      {"minecraft:bed#11", {"蓝床", "blue_bed"}},
      {"minecraft:bed#14", {"红床", "red_bed"}},
      {"minecraft:banner#0", {"黑色旗帜", "black_banner"}},
      {"minecraft:banner#15", {"白色旗帜", "white_banner"}},
      {"minecraft:banner#9", {"粉红色旗帜", "pink_banner"}},
      {"minecraft:potion#0", {"水瓶", "water_potion"}},
      {"minecraft:potion#21", {"治疗药水", "healing_potion"}},
      {"minecraft:potion#22", {"治疗药水 II", "strong_healing_potion"}},
      {"minecraft:potion#6", {"夜视药水（长效）", "long_night_vision_potion"}},
      {"minecraft:splash_potion#23", {"喷溅型伤害药水", "harming_splash_potion"}},
      {"minecraft:lingering_potion#0", {"滞留水瓶", "water_lingering_potion"}},
      {"minecraft:arrow#6", {"夜视之箭", "night_vision_arrow"}},
      {"minecraft:arrow#23", {"治疗之箭 II", "strong_healing_arrow"}},
  };
  for (const auto &[item, name] : kNames) {
    if (displayName(item, true) == name.first && displayName(item, false) == name.second) continue;
    std::printf("FAIL %s: %s / %s\n", item.c_str(), displayName(item, true).c_str(), displayName(item, false).c_str());
    failures++;
  }
  CHECK(displayName("minecraft:potion#99", true) == displayName("minecraft:potion", true) && displayName("minecraft:potion#99", false) == "potion");
  CHECK(potionNumber("minecraft:strong_healing") == 22 && potionNumber("water") == 0 && potionNumber("minecraft:luck") == 0);
  for (int c = 0; c < 16; c++) CHECK(bedNumber(c) == c && bannerNumber(c) == 15 - c);
  CHECK(bedNumber(-1) == -1 && bannerNumber(-1) == -1);
}

void materials() {
  const StateMap head{{"direction", 0}, {"head_piece_bit", 1}, {"occupied_bit", 0}}, foot{{"direction", 0}, {"head_piece_bit", 0}, {"occupied_bit", 0}};
  CHECK(heldItemFor(coloured("bed", 11, foot)) == std::pair{"minecraft:bed#11"s, 1} && heldItemFor(coloured("bed", -1, foot)).first == "minecraft:bed");
  CHECK(heldItemFor(coloured("standing_banner", 0)).first == "minecraft:banner#15" && heldItemFor(coloured("wall_banner", 15)).first == "minecraft:banner#0");
  CHECK(shownAs(coloured("wall_banner", 14)) == "minecraft:banner#1" && shownAs(coloured("bed", 3)) == "minecraft:bed#3" && shownAs(coloured("bed", -1)) == "minecraft:bed");
  CHECK(shownAs(BlockSpec{"minecraft:stone", {}}) == "minecraft:stone");
  CHECK(stackSize("minecraft:bed#3") == stackSize("minecraft:bed") && stackSize("minecraft:banner#3") == 16 && stackSize("minecraft:potion#5") == stackSize("minecraft:potion"));
  CHECK(isBlockItem("minecraft:bed#3") && isBlockItem("minecraft:banner#3") && !isBlockItem("minecraft:potion#3"));

  McStructure s;
  s.size = {6, 1, 1};
  s.palette = {coloured("bed", 11, foot), coloured("bed", 11, head), coloured("bed", 14, foot), coloured("bed", 14, head), coloured("standing_banner", 0), coloured("bed", -1, foot)};
  s.blocks = {0, 1, 2, 3, 4, 5};
  std::map<std::string, std::int64_t> n;
  for (const auto &m : countMaterials(s, 0, 0)) n[m.name] += m.count;
  CHECK(n == std::map<std::string, std::int64_t>{{"minecraft:bed#11", 1}, {"minecraft:bed#14", 1}, {"minecraft:banner#15", 1}, {"minecraft:bed", 1}});
}

void hand() {
  const auto take = [](const char *item, const char *held = "") { return atHand("minecraft:"s + item, *held ? "minecraft:"s + held : ""s); };
  const auto have = [](std::uint32_t beds, std::uint32_t wanted = 0) { setAtHand("minecraft:bed", beds), setWanted("minecraft:bed", wanted); };
  have(0);
  CHECK(take("bed#11") == "minecraft:bed#11" && take("bed") == "minecraft:bed" && take("stone") == "minecraft:stone"); // none carried
  CHECK(take("bed#11", "bed#3") == "minecraft:bed#3" && take("bed#11", "bed") == "minecraft:bed" && take("bed#11", "banner#3") == "minecraft:bed#11"); // on somebody's server
  have(1u << 11 | 1u << 4 | 1u << 2);
  CHECK(take("bed#11", "bed#4") == "minecraft:bed#11"); // its own colour first
  CHECK(take("bed#7") == "minecraft:bed#2" && take("bed#7", "bed#4") == "minecraft:bed#4"); // another one, the held one first
  CHECK(take("bed") == "minecraft:bed#2" && take("bed", "bed#4") == "minecraft:bed#4");
  have(1u << 14 | 1u << 4);
  CHECK(take("bed") == "minecraft:bed#14"); // no colour told: the usual one
  // Colours the projection asks for are kept for their places.
  have(1u << 11 | 1u << 4, 1u << 11 | 1u << 7);
  CHECK(take("bed#7") == "minecraft:bed#4" && take("bed#7", "bed#11") == "minecraft:bed#4" && take("bed#7", "bed#4") == "minecraft:bed#4");
  have(1u << 11, 1u << 11 | 1u << 7);
  CHECK(take("bed#7") == "minecraft:bed#7" && take("bed#7", "bed#11") == "minecraft:bed#7" && take("bed") == "minecraft:bed#11");
  have(0xFFFF, 0xFFFF);
  for (int i = 0; i < 16; i++) CHECK(atHand(withKind("minecraft:bed", i), "minecraft:bed#3") == withKind("minecraft:bed", i)); // creative
  setAtHand("minecraft:banner", 1u << 15);
  CHECK(take("banner#1") == "minecraft:banner#15" && take("banner") == "minecraft:banner#15");
  setAtHand("minecraft:banner", 1u << 15 | 1u);
  CHECK(take("banner") == "minecraft:banner#0");
  CHECK(itemAtHandFor(coloured("standing_banner", 3), false, "minecraft:banner#5") == std::pair{"minecraft:banner#5"s, 1});
  have(0);
  setAtHand("minecraft:banner", 0);
}

/** What is in containers: Bedrock's numbers, Java's potions by name in a tag or a component. */
void contents() {
  const auto count = [](bool java, auto &&fill) {
    nbt::Writer w(nbt::Endian::Big);
    w.beginList("Items", nbt::TagType::Compound);
    int slot = 0;
    const auto item = [&](const char *id, int n, auto &&more) {
      w.beginCompound({});
      w.byteTag("Slot", std::int8_t(slot++));
      w.stringTag(java ? "id" : "Name", id);
      w.byteTag("Count", std::int8_t(n));
      more(w);
      w.endCompound();
    };
    fill(item);
    w.endList();
    const std::string bytes = std::string("\x0a\0\0", 3) + w.finish();
    const auto root = nbt::parse({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()}, nbt::Endian::Big);
    BlockSpec chest{"minecraft:chest", {}};
    const auto extra = java ? readJavaBlockEntity(*root.tag->asCompound(), chest) : readBlockEntity(*root.tag->asCompound());
    std::map<std::string, std::int64_t> n;
    for (const auto &[id, c] : extra.items) n[id] += c;
    return n;
  };
  const auto none = [](nbt::Writer &) {};
  const auto damage = [](int n) { return [n](nbt::Writer &w) { w.shortTag("Damage", std::int16_t(n)); }; };
  using Counts = std::map<std::string, std::int64_t>;
  CHECK(count(false, [&](auto &item) {
          item("minecraft:bed", 1, damage(11)), item("minecraft:bed", 1, damage(11)), item("minecraft:bed", 1, damage(0));
          item("minecraft:arrow", 64, damage(0)), item("minecraft:arrow", 5, damage(23)), item("minecraft:potion", 1, damage(22)), item("minecraft:stone", 7, damage(0));
        }) == Counts{{"minecraft:bed#11", 2}, {"minecraft:bed#0", 1}, {"minecraft:arrow", 64}, {"minecraft:arrow#23", 5}, {"minecraft:potion#22", 1}, {"minecraft:stone", 7}});
  const auto tagged = [](const char *potion) {
    return [potion](nbt::Writer &w) {
      w.beginCompound("tag");
      w.stringTag("Potion", potion);
      w.endCompound();
    };
  };
  const auto component = [](const char *potion) {
    return [potion](nbt::Writer &w) {
      w.beginCompound("components");
      w.beginCompound("minecraft:potion_contents");
      w.stringTag("potion", potion);
      w.endCompound();
      w.endCompound();
    };
  };
  CHECK(count(true, [&](auto &item) {
          item("minecraft:blue_bed", 1, none), item("minecraft:white_bed", 1, none), item("minecraft:white_banner", 3, none);
          item("minecraft:tipped_arrow", 8, tagged("minecraft:strong_healing")), item("minecraft:potion", 1, component("minecraft:strong_healing"));
          item("minecraft:splash_potion", 1, tagged("minecraft:water")), item("minecraft:arrow", 2, none);
        }) == Counts{{"minecraft:bed#11", 1}, {"minecraft:bed#0", 1}, {"minecraft:banner#15", 3}, {"minecraft:arrow#23", 8}, {"minecraft:potion#22", 1}, {"minecraft:splash_potion#0", 1}, {"minecraft:arrow", 2}});
}

} // namespace

int testKinds() {
  names();
  materials();
  hand();
  contents();
  return failures;
}
