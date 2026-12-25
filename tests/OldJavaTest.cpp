// Java 版 1.12 及以前的文件：方块是编号加数据值（.schematic），或者那时的名字；一部分状态要看周围的方块和方块实体。
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "nbt/Nbt.h"
#include "schematic/BlockEntities.h"
#include "schematic/JavaBlocks.h"
#include "schematic/JavaStructure.h"
#include "schematic/Neighbours.h"
#include "schematic/OldJava.h"

namespace {

using namespace lamium;
using namespace lamium::schematic;
using nbt::Compound;
using nbt::TagType;

int failures = 0;
#define CHECK(...)                                                                                                     \
  do {                                                                                                                 \
    if (!(__VA_ARGS__)) {                                                                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__);                                               \
      failures++;                                                                                                      \
    }                                                                                                                  \
  } while (0)

using Fill = std::function<void(nbt::Writer &)>;

struct OldCell {
  int x, y, z, id, data = 0;
  Fill entity = {};
};

nbt::Tag bytesTag(std::vector<std::int8_t> v) {
  nbt::Tag t;
  t.type = TagType::ByteArray;
  t.value = std::move(v);
  return t;
}

/** A .schematic of 1.12: numbers and data values, the rest of it air. */
McStructure numbered(Size size, const std::vector<OldCell> &cells, const Fill &rest = {}) {
  std::vector<std::int8_t> ids(std::size_t(size.volume())), data(ids.size());
  for (const auto &c : cells) {
    const auto i = std::size_t((c.y * size.z + c.z) * size.x + c.x);
    ids[i] = std::int8_t(c.id), data[i] = std::int8_t(c.data);
  }
  nbt::Writer w(nbt::Endian::Big);
  w.shortTag("Width", std::int16_t(size.x)), w.shortTag("Height", std::int16_t(size.y)), w.shortTag("Length", std::int16_t(size.z));
  w.stringTag("Materials", "Alpha");
  w.tag("Blocks", bytesTag(ids)), w.tag("Data", bytesTag(data));
  w.beginList("TileEntities", TagType::Compound);
  for (const auto &c : cells)
    if (c.entity) {
      w.beginCompound({});
      w.intTag("x", c.x), w.intTag("y", c.y), w.intTag("z", c.z);
      c.entity(w);
      w.endCompound();
    }
  w.endList();
  if (rest) rest(w);
  const std::string bytes = std::string("\x0a\0\0", 3) + w.finish();
  auto s = parseSpongeSchematic({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()});
  joinDoorHalves(s), fillStairCorners(s), splitByBlockEntity(s); // as loadStructure does
  return s;
}

const BlockSpec &blockAt(const McStructure &s, int x, int y = 0, int z = 0) {
  static const BlockSpec kNothing;
  const auto i = s.at(x, y, z);
  return i < 0 ? kNothing : s.palette[std::size_t(i)];
}

std::string state(const BlockSpec &b, std::string_view key) {
  const auto it = b.states.find(key);
  if (it == b.states.end()) return "-";
  const auto *text = std::get_if<std::string>(&it->second);
  return text ? *text : std::to_string(std::get<std::int32_t>(it->second));
}

/** What the game would be given for a cell. */
nbt::NamedRoot loaded(const McStructure &s, int x, int y = 0, int z = 0) {
  const auto it = s.blockExtras.find(s.index(x, y, z));
  const std::string entries = it == s.blockExtras.end() || !it->second.nbt ? std::string() : *it->second.nbt;
  const std::string bytes = std::string("\x0a\0\0", 3) + entries + std::string(1, '\0');
  return nbt::parse({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()});
}

const Compound &in(const nbt::NamedRoot &root) { return *root.tag->asCompound(); }

const Compound &in(const Compound &c, const char *key) {
  static const Compound kNone;
  const auto *t = c.find(key);
  return t && t->asCompound() ? *t->asCompound() : kNone;
}

std::string str(const Compound &c, const char *key) {
  const auto *t = c.find(key);
  return t && t->asString() ? *t->asString() : "-";
}

std::int64_t num(const Compound &c, const char *key) {
  const auto *t = c.find(key);
  return t ? t->asInt(-1) : -1;
}

/** Every number there was turns into a block of the game, its state found exactly. */
void everyNumber() {
  std::vector<OldCell> cells;
  for (int id = 0; id < 256; id++)
    for (int d = 0; d < 16; d++) cells.push_back({d * 2, 0, id * 2, id, d});
  const auto s = numbered({32, 1, 512}, cells);
  CHECK(s.javaUnknown == std::vector<std::string>{"编号 253 的方块", "编号 254 的方块"}); // no block had those
  CHECK(s.javaInexact == 0);
  int empty = 0;
  for (const auto &c : cells) empty += blockAt(s, c.x, 0, c.z).name.empty();
  CHECK(empty == 32);
  const auto of = [&](int id, int d) -> const BlockSpec & { return blockAt(s, d * 2, 0, id * 2); };
  CHECK(of(1, 3).name == "minecraft:diorite" && of(5, 4).name == "minecraft:acacia_planks");
  CHECK(of(35, 14).name == "minecraft:red_wool" && of(44, 0).name == "minecraft:smooth_stone_slab");
  CHECK(of(17, 5).name == "minecraft:spruce_log" && state(of(17, 5), "pillar_axis") == "x");
  CHECK(state(of(69, 5), "lever_direction") == "up_north_south" && state(of(69, 6), "lever_direction") == "up_east_west");
  CHECK(state(of(69, 0), "lever_direction") == "down_east_west" && state(of(69, 15), "lever_direction") == "down_north_south");
  CHECK(state(of(69, 9), "lever_direction") == "east" && state(of(69, 9), "open_bit") == "1");
  CHECK(of(54, 0).name == "minecraft:chest" && of(50, 0).name == "minecraft:torch");
  CHECK(state(of(50, 0), "torch_facing_direction") == "top");
  CHECK(state(of(53, 1), "minecraft:corner") == "none"); // worked out from the structure
  CHECK(!of(85, 0).states.count("minecraft:connection_north")); // the game does when it sets the block
}

/** 1.12's own names of the states and the data values they had. */
void names() {
  const struct {
    const char *state;
    int id, data;
  } kStates[] = {
      {"minecraft:stone[variant=andesite]", 1, 5},
      {"minecraft:dirt[snowy=false,variant=podzol]", 3, 2},
      {"minecraft:sapling[stage=1,type=acacia]", 6, 12},
      {"minecraft:flowing_water[level=3]", 8, 3},
      {"minecraft:log[axis=z,variant=jungle]", 17, 11},
      {"minecraft:log[axis=none,variant=birch]", 17, 14},
      {"minecraft:log2[axis=x,variant=dark_oak]", 162, 5},
      {"minecraft:leaves2[check_decay=true,decayable=false,variant=dark_oak]", 161, 13},
      {"minecraft:stone_slab[half=top,variant=quartz]", 44, 15},
      {"minecraft:double_stone_slab[seamless=true,variant=stone]", 43, 8},
      {"minecraft:wooden_slab[half=bottom,variant=acacia]", 126, 4},
      {"minecraft:purpur_slab[half=top,variant=default]", 205, 8},
      {"minecraft:stone_slab2[half=top,variant=red_sandstone]", 182, 8},
      {"minecraft:wool[color=silver]", 35, 8},
      {"minecraft:stained_glass_pane[color=lime,east=false,north=false,south=false,west=false]", 160, 5},
      {"minecraft:stone_stairs[facing=north,half=top,shape=outer_left]", 67, 7},
      {"minecraft:wooden_door[facing=south,half=lower,hinge=left,open=true,powered=false]", 64, 5},
      {"minecraft:wooden_door[facing=north,half=upper,hinge=right,open=false,powered=true]", 64, 11},
      {"minecraft:iron_door[facing=north,half=upper,hinge=left,open=false,powered=false]", 71, 8},
      {"minecraft:lever[facing=up_z,powered=true]", 69, 13},
      {"minecraft:lever[facing=down_x,powered=false]", 69, 0},
      {"minecraft:lever[facing=west,powered=false]", 69, 2},
      {"minecraft:stone_button[facing=up,powered=false]", 77, 5},
      {"minecraft:wooden_button[facing=north,powered=true]", 143, 12},
      {"minecraft:torch[facing=up]", 50, 5},
      {"minecraft:torch[facing=south]", 50, 3},
      {"minecraft:redstone_torch[facing=west]", 76, 2},
      {"minecraft:unlit_redstone_torch[facing=up]", 75, 5},
      {"minecraft:unpowered_repeater[delay=3,facing=west,locked=false]", 93, 9},
      {"minecraft:unpowered_comparator[facing=east,mode=subtract,powered=false]", 149, 7},
      {"minecraft:piston[extended=true,facing=up]", 33, 9},
      {"minecraft:piston_head[facing=north,short=false,type=sticky]", 34, 10},
      {"minecraft:hopper[enabled=false,facing=east]", 154, 13},
      {"minecraft:dispenser[facing=down,triggered=true]", 23, 8},
      {"minecraft:trapdoor[facing=west,half=top,open=true]", 96, 14},
      {"minecraft:fence_gate[facing=north,in_wall=false,open=true,powered=true]", 107, 14},
      {"minecraft:bed[facing=west,occupied=false,part=head]", 26, 9},
      {"minecraft:rail[shape=north_east]", 66, 9},
      {"minecraft:golden_rail[powered=true,shape=ascending_west]", 27, 11},
      {"minecraft:vine[east=true,north=true,south=false,up=false,west=false]", 106, 12},
      {"minecraft:cocoa[age=2,facing=east]", 127, 11},
      {"minecraft:anvil[damage=1,facing=west]", 145, 5},
      {"minecraft:skull[facing=south,nodrop=false]", 144, 3},
      {"minecraft:quartz_block[variant=lines_x]", 155, 3},
      {"minecraft:prismarine[variant=dark_prismarine]", 168, 2},
      {"minecraft:double_plant[facing=north,half=lower,variant=double_rose]", 175, 4},
      {"minecraft:brown_mushroom_block[variant=all_outside]", 99, 14},
      {"minecraft:red_mushroom_block[variant=south_east]", 100, 9},
      {"minecraft:monster_egg[variant=cracked_brick]", 97, 4},
      {"minecraft:stonebrick[variant=chiseled_stonebrick]", 98, 3},
      {"minecraft:snow_layer[layers=5]", 78, 4},
      {"minecraft:chest[facing=east]", 54, 5},
      {"minecraft:silver_shulker_box[facing=up]", 227, 1},
      {"minecraft:tripwire[attached=true,disarmed=false,east=false,north=false,powered=true,south=false,west=false]", 132, 5},
      {"minecraft:end_portal_frame[eye=true,facing=west]", 120, 5},
      {"minecraft:portal[axis=z]", 90, 2},
      {"minecraft:standing_sign[rotation=11]", 63, 11},
      {"minecraft:command_block[conditional=true,facing=south]", 137, 11},
      {"minecraft:observer[facing=up,powered=false]", 218, 1},
      {"minecraft:farmland[moisture=7]", 60, 7},
      {"minecraft:cobblestone_wall[east=false,north=false,south=false,up=true,variant=mossy_cobblestone,west=false]", 139, 1},
      {"minecraft:redstone_wire[east=none,north=none,power=12,south=none,west=none]", 55, 12},
      {"minecraft:sponge[wet=true]", 19, 1},
      {"minecraft:hay_block[axis=x]", 170, 4},
      {"minecraft:cauldron[level=2]", 118, 2},
  };
  for (const auto &k : kStates) {
    const auto old = oldJavaBlock(parseJavaState(k.state));
    CHECK(old.has_value());
    if (!old) continue;
    const auto got = todaysJavaBlock(*old), want = todaysJavaBlock(k.id * 16 + k.data);
    if (!got || !want || got->name != want->name || got->props != want->props) {
      std::printf("FAIL %s 读成 %d:%d，应该是 %d:%d\n", k.state, *old >> 4, *old & 15, k.id, k.data);
      failures++;
    }
  }
  CHECK(!oldJavaBlock(parseJavaState("mod:stone")) && !oldJavaBlock(parseJavaState("minecraft:deepslate")));
  CHECK(haveOldNames({parseJavaState("minecraft:stone[variant=stone]")}) && haveOldNames({parseJavaState("minecraft:planks")}));
  CHECK(!haveOldNames({parseJavaState("minecraft:stone"), parseJavaState("minecraft:oak_log[axis=y]"), parseJavaState("minecraft:air"),
                       parseJavaState("minecraft:wall_sign[facing=north]"), parseJavaState("mod:thing")}));
}

/** States that come from the blocks around. */
void around() {
  { // two chests side by side
    const auto s = numbered({4, 1, 1}, {{0, 0, 0, 54, 2}, {1, 0, 0, 54, 2}, {3, 0, 0, 146, 2}});
    const auto &a = s.blockExtras.at(s.index(0, 0, 0)), &b = s.blockExtras.at(s.index(1, 0, 0));
    CHECK(a.pairDx == 1 && a.pairDz == 0 && b.pairDx == -1 && b.pairDz == 0);
    CHECK(a.nbt && b.nbt && a.pairLead && !b.pairLead);
    const auto single = [](const McStructure &st, int x) { // and known to be one
      const auto &e = st.blockExtras.at(st.index(x, 0, 0));
      return e.nbt && !e.pairDx && !e.pairDz;
    };
    CHECK(single(s, 3));
    for (const int data : {4, 5}) { // whichever way they face, the northern one's slots come first
      const auto row = numbered({1, 1, 2}, {{0, 0, 0, 54, data}, {0, 0, 1, 54, data}});
      CHECK(row.blockExtras.at(row.index(0, 0, 0)).pairLead && !row.blockExtras.at(row.index(0, 0, 1)).pairLead);
    }
    const auto side = numbered({2, 1, 1}, {{0, 0, 0, 54, 5}, {1, 0, 0, 54, 5}}); // one behind the other
    CHECK(single(side, 0) && single(side, 1));
  }
  { // a door's halves, a tall plant's, a gate and a stem
    const auto s = numbered({5, 2, 3}, {{0, 0, 0, 64, 5},   {0, 1, 0, 64, 9},  {1, 0, 0, 175, 4}, {1, 1, 0, 175, 8},
                                        {2, 0, 0, 107, 0},  {3, 0, 0, 139, 0}, {4, 0, 1, 105, 7}, {4, 0, 2, 103},
                                        {0, 0, 2, 107, 0},  {2, 0, 2, 105, 7}});
    for (const int y : {0, 1})
      CHECK(state(blockAt(s, 0, y), "minecraft:cardinal_direction") == "west" && state(blockAt(s, 0, y), "open_bit") == "1" &&
            state(blockAt(s, 0, y), "door_hinge_bit") == "1");
    CHECK(blockAt(s, 1, 0).name == "minecraft:rose_bush" && blockAt(s, 1, 1).name == "minecraft:rose_bush");
    CHECK(state(blockAt(s, 1, 1), "upper_block_bit") == "1");
    CHECK(state(blockAt(s, 2), "in_wall_bit") == "1" && state(blockAt(s, 0, 0, 2), "in_wall_bit") == "0");
    CHECK(blockAt(s, 4, 0, 1).name == "minecraft:melon_stem" && state(blockAt(s, 4, 0, 1), "facing_direction") == "3");
    CHECK(state(blockAt(s, 2, 0, 2), "growth") == "7" && state(blockAt(s, 2, 0, 2), "facing_direction") == "0");
  }
  { // stairs around a corner
    const auto s = numbered({2, 1, 2}, {{0, 0, 0, 53, 0}, {1, 0, 0, 53, 2}});
    CHECK(state(blockAt(s, 0), "minecraft:corner").starts_with("outer") && state(blockAt(s, 1), "minecraft:corner") == "none");
  }
  { // walls: a straight piece has no post while nothing stands on it; under a block its sides are tall
    std::vector<OldCell> cells;
    for (int x = 0; x < 6; x++) cells.push_back({x, 0, 0, 139, 0});
    cells.push_back({2, 1, 0, 50, 5}), cells.push_back({3, 1, 0, 1, 0}), cells.push_back({5, 0, 1, 85, 0});
    const auto s = numbered({6, 2, 2}, cells);
    const auto wall = [&](int x) {
      const auto &b = blockAt(s, x);
      std::string t;
      for (const char *side : {"north", "east", "south", "west"}) t += state(b, std::string("wall_connection_type_") + side).substr(0, 1);
      return t + state(b, "wall_post_bit");
    };
    CHECK(wall(0) == "nsnn1" && wall(1) == "nsns0");
    CHECK(wall(2) == "nsns1"); // a torch on it
    CHECK(wall(3) == "ntnt0" && wall(4) == "nsns0" && wall(5) == "nnns1"); // a fence is not held on to
    const auto two = numbered({3, 2, 1}, {{0, 0, 0, 139}, {1, 0, 0, 139}, {2, 0, 0, 139}, {0, 1, 0, 139}, {1, 1, 0, 139}});
    CHECK(state(blockAt(two, 1), "wall_connection_type_west") == "tall" && state(blockAt(two, 1), "wall_connection_type_east") == "short");
    CHECK(state(blockAt(two, 1), "wall_post_bit") == "1"); // the one above ends there: it has a post
  }
}

/** Kinds and states in the block entities, and the items in them. */
void contents() {
  const auto item = [](nbt::Writer &w, int slot, const Fill &id, int count, int damage) {
    w.beginCompound({});
    id(w);
    w.byteTag("Slot", std::int8_t(slot)), w.byteTag("Count", std::int8_t(count)), w.shortTag("Damage", std::int16_t(damage));
  };
  const auto numberId = [](int id) { return Fill([id](nbt::Writer &w) { w.shortTag("id", std::int16_t(id)); }); };
  const auto nameId = [](const char *id) { return Fill([id](nbt::Writer &w) { w.stringTag("id", id); }); };
  const auto s = numbered({9, 1, 1}, {
      {0, 0, 0, 140, 0, [](nbt::Writer &w) { w.stringTag("Item", "minecraft:red_flower"), w.intTag("Data", 3); }},
      {1, 0, 0, 140, 0, [](nbt::Writer &w) { w.intTag("Item", 81), w.intTag("Data", 0); }},
      {2, 0, 0, 144, 1, [](nbt::Writer &w) { w.byteTag("SkullType", 4), w.byteTag("Rot", 4); }},
      {3, 0, 0, 144, 5, [](nbt::Writer &w) { w.byteTag("SkullType", 1), w.byteTag("Rot", 0); }},
      {4, 0, 0, 26, 8, [](nbt::Writer &w) { w.intTag("color", 11); }},
      {5, 0, 0, 176, 4, [](nbt::Writer &w) {
         w.intTag("Base", 1); // red, counted from black
         w.beginList("Patterns", TagType::Compound);
         w.beginCompound({});
         w.stringTag("Pattern", "ts"), w.intTag("Color", 15); // white
         w.endCompound();
         w.endList();
       }},
      {6, 0, 0, 25, 0, [](nbt::Writer &w) { w.byteTag("note", 7); }},
      {7, 0, 0, 54, 3, [&](nbt::Writer &w) {
         w.beginList("Items", TagType::Compound);
         item(w, 0, numberId(5), 3, 1);
         w.endCompound();
         item(w, 1, nameId("minecraft:dye"), 9, 15);
         w.endCompound();
         item(w, 2, nameId("minecraft:diamond_sword"), 1, 100);
         w.beginCompound("tag");
         w.beginList("ench", TagType::Compound);
         w.beginCompound({});
         w.shortTag("id", 16), w.shortTag("lvl", 5);
         w.endCompound();
         w.endList();
         w.endCompound();
         w.endCompound();
         item(w, 3, nameId("minecraft:red_shulker_box"), 1, 0);
         w.beginCompound("tag");
         w.beginCompound("BlockEntityTag");
         w.beginList("Items", TagType::Compound);
         item(w, 4, nameId("minecraft:wool"), 64, 14);
         w.endCompound();
         w.endList();
         w.endCompound();
         w.endCompound();
         w.endCompound();
         w.endList();
       }},
      {8, 0, 0, 63, 2, [](nbt::Writer &w) {
         w.stringTag("Text1", "{\"text\":\"one\"}"), w.stringTag("Text2", "two"), w.stringTag("Text3", ""), w.stringTag("Text4", "");
       }}});
  CHECK(s.javaUnknown.empty() && s.javaInexact == 0);
  CHECK(str(in(in(loaded(s, 0)), "PlantBlock"), "name") == "minecraft:azure_bluet");
  CHECK(str(in(in(loaded(s, 1)), "PlantBlock"), "name") == "minecraft:cactus");
  CHECK(blockAt(s, 2).name == "minecraft:creeper_head" && state(blockAt(s, 2), "facing_direction") == "1");
  CHECK(s.blockExtras.at(s.index(2, 0, 0)).yaw == 90.0f);
  CHECK(blockAt(s, 3).name == "minecraft:wither_skeleton_skull" && state(blockAt(s, 3), "facing_direction") == "5");
  CHECK(blockAt(s, 4).name == "minecraft:bed" && blockAt(s, 4).color == 11 && num(in(loaded(s, 4)), "color") == 11);
  CHECK(blockAt(s, 5).name == "minecraft:standing_banner" && blockAt(s, 5).color == 14 && num(in(loaded(s, 5)), "Base") == 1);
  {
    const auto root = loaded(s, 5);
    const auto *l = in(root).find("Patterns") ? in(root).find("Patterns")->asList() : nullptr;
    CHECK(l && l->items.size() == 1 && num(*l->items[0]->asCompound(), "Color") == 15);
  }
  CHECK(s.blockExtras.at(s.index(6, 0, 0)).note == 7);
  {
    const auto &chest = s.blockExtras.at(s.index(7, 0, 0));
    CHECK(chest.slots.size() == 4 && chest.slots[0].id == "minecraft:spruce_planks" && chest.slots[1].id == "minecraft:bone_meal");
    CHECK(chest.slots[2].id == "minecraft:diamond_sword" && chest.slots[3].id == "minecraft:red_shulker_box");
    int wool = 0;
    for (const auto &[name, n] : chest.items) wool += name == "minecraft:red_wool" ? int(n) : 0;
    CHECK(wool == 64);
    const auto root = loaded(s, 7);
    const auto *l = in(root).find("Items") ? in(root).find("Items")->asList() : nullptr;
    CHECK(l && l->items.size() == 4);
    if (l && l->items.size() == 4) {
      const auto &sword = in(*l->items[2]->asCompound(), "tag");
      CHECK(num(sword, "Damage") == 100);
      const auto *ench = sword.find("ench") ? sword.find("ench")->asList() : nullptr;
      CHECK(ench && ench->items.size() == 1 && num(*ench->items[0]->asCompound(), "id") == 9 && num(*ench->items[0]->asCompound(), "lvl") == 5);
    }
  }
  CHECK(s.blockExtras.at(s.index(8, 0, 0)).text == "one\ntwo" && blockAt(s, 8).name == "minecraft:standing_sign");
}

/** Entities by their names then; an item frame is a block here. Blocks of mods by the name the file has for them. */
void others() {
  for (const int corner : {0, 1000}) { // from the lowest corner, or in the world as WorldEdit 6 wrote them
    const auto s = numbered({3, 1, 1}, {{0, 0, 0, 1}, {2, 0, 0, 1}}, [corner](nbt::Writer &w) {
      w.intTag("WEOriginX", 1000), w.intTag("WEOriginY", 0), w.intTag("WEOriginZ", 0);
      w.beginList("Entities", TagType::Compound);
      const auto one = [&](const char *id, double x, const Fill &more) {
        w.beginCompound({});
        w.stringTag("id", id);
        w.beginList("Pos", TagType::Double);
        for (const double v : {corner + x, 0.5, 0.97}) {
          nbt::Tag t;
          t.type = TagType::Double, t.value = v;
          w.tag({}, t);
        }
        w.endList();
        more(w);
        w.endCompound();
      };
      one("ItemFrame", 1.5, [](nbt::Writer &w) {
        w.byteTag("Facing", 2);
        w.beginCompound("Item");
        w.stringTag("id", "minecraft:wool"), w.byteTag("Count", 1), w.shortTag("Damage", 14);
        w.endCompound();
      });
      one("MinecartHopper", 0.5, [](nbt::Writer &) {});
      w.endList();
    });
    CHECK(blockAt(s, 1).name == "minecraft:frame" && state(blockAt(s, 1), "facing_direction") == "2");
    CHECK(str(in(in(loaded(s, 1)), "Item"), "Name") == "minecraft:red_wool");
    CHECK(s.entities.size() == 1 && s.entities[0].id == "minecraft:hopper_minecart" && s.entities[0].x == 0.5);
  }

  nbt::Writer w(nbt::Endian::Big);
  w.shortTag("Width", 3), w.shortTag("Height", 1), w.shortTag("Length", 1);
  w.stringTag("Materials", "Alpha");
  w.tag("Blocks", bytesTag({1, 44, 2})), w.tag("Data", bytesTag({0, 0, 0}));
  w.tag("AddBlocks", bytesTag({0x20, 0x00})); // the second: 0x200 + 44
  w.beginCompound("SchematicaMapping");
  w.shortTag("mod:lamp", 0x22C);
  w.endCompound();
  const std::string bytes = std::string("\x0a\0\0", 3) + w.finish();
  const auto modded = parseSpongeSchematic({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()});
  CHECK(modded.javaUnknown == std::vector<std::string>{"mod:lamp"} && modded.at(1, 0, 0) == McStructure::kVoid);
  CHECK(blockAt(modded, 0).name == "minecraft:stone" && blockAt(modded, 2).name == "minecraft:grass_block");
}

/** The same through the files that write blocks by name: a structure block's of 1.12, the first .schem. */
void byName() {
  nbt::Writer w(nbt::Endian::Big);
  w.intTag("DataVersion", 1343);
  w.beginList("size", TagType::Int);
  for (const int v : {3, 1, 1}) w.intTag({}, v);
  w.endList();
  w.beginList("palette", TagType::Compound);
  const auto entry = [&](const char *state) {
    const auto java = parseJavaState(state);
    w.beginCompound({});
    w.stringTag("Name", java.name);
    w.beginCompound("Properties");
    for (const auto &[k, v] : java.props) w.stringTag(k, v);
    w.endCompound();
    w.endCompound();
  };
  entry("minecraft:chest[facing=north]"), entry("minecraft:planks[variant=birch]");
  w.endList();
  w.beginList("blocks", TagType::Compound);
  for (int x = 0; x < 3; x++) {
    w.beginCompound({});
    w.beginList("pos", TagType::Int);
    for (const int v : {x, 0, 0}) w.intTag({}, v);
    w.endList();
    w.intTag("state", x == 2);
    if (!x) {
      w.beginCompound("nbt");
      w.beginList("Items", TagType::Compound);
      w.beginCompound({});
      w.stringTag("id", "minecraft:log"), w.byteTag("Slot", 5), w.byteTag("Count", 2), w.shortTag("Damage", 1);
      w.endCompound();
      w.endList();
      w.endCompound();
    }
    w.endCompound();
  }
  w.endList();
  std::string bytes = std::string("\x0a\0\0", 3) + w.finish();
  const auto s = parseJavaNbtStructure({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()});
  CHECK(s.javaUnknown.empty() && blockAt(s, 0).name == "minecraft:chest" && blockAt(s, 2).name == "minecraft:birch_planks");
  CHECK(s.blockExtras.at(0).pairDx == 1 && s.blockExtras.at(0).slots.at(0).id == "minecraft:spruce_log");

  nbt::Writer v(nbt::Endian::Big);
  v.intTag("Version", 1);
  v.shortTag("Width", 2), v.shortTag("Height", 1), v.shortTag("Length", 1);
  v.beginCompound("Palette");
  v.intTag("minecraft:stone[variant=granite]", 0), v.intTag("minecraft:wool[color=red]", 1);
  v.endCompound();
  v.tag("BlockData", bytesTag({0, 1}));
  bytes = std::string("\x0a\0\0", 3) + v.finish();
  const auto first = parseSpongeSchematic({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()});
  CHECK(blockAt(first, 0).name == "minecraft:granite" && blockAt(first, 1).name == "minecraft:red_wool");
}

} // namespace

int testOldJava() {
  everyNumber();
  names();
  around();
  contents();
  others();
  byName();
  return failures;
}
