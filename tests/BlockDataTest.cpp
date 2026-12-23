// 只有方块实体（方块的附加数据）里才有的方向和内容：潜影盒、头颅、音符盒、花盆、伸出的活塞、旗帜图案、合成器、书架、讲台……
// Java 写在方块状态里的换到基岩版的附加数据里，跟着摆放旋转、镜像，画法和轻松放置点哪一面也跟着它。
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "nbt/Nbt.h"
#include "render/Shapes.h"
#include "schematic/BlockEntities.h"
#include "schematic/EasyPlace.h"
#include "schematic/Entities.h"
#include "schematic/JavaBlocks.h"
#include "schematic/JavaStructure.h"
#include "schematic/Verify.h"
#include "schematic/Materials.h"
#include "schematic/Placement.h"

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

struct JavaCell {
  const char *state;
  Fill entity = {}; // empty: the file has none for it
};

/** A Java structure block file with these blocks in a row along x. */
McStructure javaRow(const std::vector<JavaCell> &cells) {
  nbt::Writer w(nbt::Endian::Big);
  w.beginList("size", TagType::Int);
  for (const int v : {int(cells.size()), 1, 1}) w.intTag({}, v);
  w.endList();
  w.beginList("palette", TagType::Compound);
  for (const auto &c : cells) {
    const auto java = parseJavaState(c.state);
    w.beginCompound({});
    w.stringTag("Name", java.name);
    w.beginCompound("Properties");
    for (const auto &[k, v] : java.props) w.stringTag(k, v);
    w.endCompound();
    w.endCompound();
  }
  w.endList();
  w.beginList("blocks", TagType::Compound);
  for (std::size_t i = 0; i < cells.size(); i++) {
    w.beginCompound({});
    w.beginList("pos", TagType::Int);
    for (const int v : {int(i), 0, 0}) w.intTag({}, v);
    w.endList();
    w.intTag("state", int(i));
    if (cells[i].entity) {
      w.beginCompound("nbt");
      cells[i].entity(w);
      w.endCompound();
    }
    w.endCompound();
  }
  w.endList();
  const std::string bytes = std::string("\x0a\0\0", 3) + w.finish();
  auto s = parseJavaNbtStructure({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()});
  splitByBlockEntity(s);
  return s;
}

nbt::NamedRoot little(const std::string &entries) {
  const std::string bytes = std::string("\x0a\0\0", 3) + entries;
  return nbt::parse({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()});
}

/** What the game would be given for a cell; its root stays alive in keep. */
const Compound &loaded(const McStructure &s, int x, nbt::NamedRoot &keep) {
  static const Compound kNone;
  const auto it = s.blockExtras.find(s.index(x, 0, 0));
  if (it == s.blockExtras.end() || !it->second.nbt) return kNone;
  keep = little(*it->second.nbt + std::string(1, '\0'));
  return *keep.tag->asCompound();
}

const BlockSpec &blockAt(const McStructure &s, int x) { return s.palette[std::size_t(s.at(x, 0, 0))]; }

std::int64_t num(const Compound &c, const char *key) {
  const auto *t = c.find(key);
  return t ? t->asInt(-1000) : -999;
}
std::string str(const Compound &c, const char *key) {
  const auto *t = c.find(key);
  return t && t->asString() ? *t->asString() : "?";
}
bool is(const Compound &c, const char *key, TagType type) { return c.find(key) && c.find(key)->type == type; }

void item(nbt::Writer &w, const char *id, int count, int slot = -1) {
  if (slot >= 0) w.byteTag("Slot", std::int8_t(slot));
  w.stringTag("id", id);
  w.intTag("count", count);
}

/** Java states that go into the block entity, with and without one in the file. */
void javaStates() {
  const auto chest = [](nbt::Writer &w) {
    w.beginList("Items", TagType::Compound);
    w.beginCompound({});
    item(w, "minecraft:dirt", 3, 5);
    w.endCompound();
    w.endList();
  };
  const auto s = javaRow({{"minecraft:shulker_box[facing=east]"},
                          {"minecraft:red_shulker_box[facing=down]", chest},
                          {"minecraft:creeper_head[powered=false,rotation=6]"},
                          {"minecraft:creeper_wall_head[facing=north,powered=false]", [](nbt::Writer &w) { w.stringTag("CustomName", "x"); }},
                          {"minecraft:note_block[instrument=harp,note=7,powered=false]"},
                          {"minecraft:note_block[instrument=harp,note=0,powered=false]"},
                          {"minecraft:potted_oak_sapling"},
                          {"minecraft:potted_flowering_azalea_bush"},
                          {"minecraft:flower_pot"},
                          {"minecraft:sticky_piston[extended=true,facing=up]"},
                          {"minecraft:piston[extended=false,facing=up]"},
                          {"minecraft:chest[facing=north,type=left,waterlogged=false]"},
                          {"minecraft:chest[facing=north,type=right,waterlogged=false]"},
                          {"minecraft:red_bed[facing=north,occupied=false,part=foot]"},
                          {"minecraft:waxed_copper_chest[facing=south,type=right,waterlogged=false]"},
                          {"minecraft:waxed_copper_chest[facing=south,type=left,waterlogged=false]"}});
  nbt::NamedRoot k;
  const auto extra = [&](int x) -> const BlockExtra & {
    static const BlockExtra kNone;
    const auto it = s.blockExtras.find(s.index(x, 0, 0));
    return it == s.blockExtras.end() ? kNone : it->second;
  };
  CHECK(extra(0).facing == 5 && blockAt(s, 0).turn == 5 && blockAt(s, 0).name == "minecraft:undyed_shulker_box");
  CHECK(extra(1).facing == 0 && blockAt(s, 1).turn == 0 && extra(1).slots.size() == 1);
  CHECK(!loaded(s, 1, k).find("facing") && is(loaded(s, 1, k), "Items", TagType::List)); // the way is added when placed
  CHECK(extra(2).yaw && *extra(2).yaw == 135 && blockAt(s, 2).turn == 6 && num(loaded(s, 2, k), "SkullType") == -1);
  CHECK(!extra(3).yaw && blockAt(s, 3).turn == -1 && num(loaded(s, 3, k), "SkullType") == -1);
  CHECK(extra(4).note == 7 && num(loaded(s, 4, k), "note") == 7 && is(loaded(s, 4, k), "note", TagType::Byte));
  CHECK(extra(5).empty()); // as the game makes it
  {
    const auto &pot = loaded(s, 6, k);
    const auto *plant = pot.find("PlantBlock") ? pot.find("PlantBlock")->asCompound() : nullptr;
    CHECK(plant && str(*plant, "name") == "minecraft:oak_sapling" && is(*plant, "version", TagType::Int));
    const auto *states = plant && plant->find("states") ? plant->find("states")->asCompound() : nullptr;
    CHECK(states && is(*states, "age_bit", TagType::Byte) && num(*states, "age_bit") == 0);
    CHECK(extra(6).items.size() == 1 && extra(6).items[0].first == "minecraft:oak_sapling");
    CHECK(extra(7).items.size() == 1 && extra(7).items[0].first == "minecraft:flowering_azalea");
    CHECK(extra(8).empty());
  }
  CHECK(num(loaded(s, 9, k), "State") == 2 && num(loaded(s, 9, k), "NewState") == 2 && num(loaded(s, 9, k), "Sticky") == 1 &&
        is(loaded(s, 9, k), "Progress", TagType::Float) && !loaded(s, 9, k).find("isMovable"));
  CHECK(extra(10).empty());
  // A double chest saved without its block entities still joins.
  CHECK(extra(11).pairDx == 1 && extra(12).pairDx == -1 && num(loaded(s, 11, k), "pairlead") == 1 &&
        num(loaded(s, 12, k), "pairlead") == 0);
  CHECK(blockAt(s, 14).name == "minecraft:waxed_copper_chest" && extra(14).pairDx == 1 && extra(15).pairDx == -1);
  CHECK(blockAt(s, 13).color == 14 && num(loaded(s, 13, k), "color") == 14);
  // The sapling and the azalea are needed too.
  int saplings = 0;
  for (const auto &line : countMaterials(s, 0, 0)) saplings += line.name == "minecraft:oak_sapling" ? int(line.count) : 0;
  CHECK(saplings == 1);
}

/** Two regions of a Litematica file over the same cells: nothing of the lower one is left, its chest's things included. */
void regionsOverlap() {
  nbt::Writer w(nbt::Endian::Big);
  w.beginCompound("Regions");
  for (const char *region : {"a", "b"}) { // read in the order of their names
    const bool upper = *region == 'b';
    w.beginCompound(region);
    for (const char *where : {"Position", "Size"}) {
      w.beginCompound(where);
      for (const char *axis : {"x", "y", "z"}) w.intTag(axis, *where == 'P' ? 0 : *axis == 'x' && !upper ? 2 : 1);
      w.endCompound();
    }
    w.beginList("BlockStatePalette", TagType::Compound);
    w.beginCompound({});
    w.stringTag("Name", upper ? "minecraft:stone" : "minecraft:chest");
    if (!upper) {
      w.beginCompound("Properties");
      for (const auto &[k, v] : {std::pair("facing", "north"), std::pair("type", "single"), std::pair("waterlogged", "true")}) w.stringTag(k, v);
      w.endCompound();
    }
    w.endCompound();
    w.endList();
    nbt::Tag states;
    states.type = TagType::LongArray;
    states.value = std::vector<std::int64_t>{0};
    w.tag("BlockStates", states);
    if (!upper) {
      w.beginList("TileEntities", TagType::Compound);
      for (const int x : {0, 1}) {
        w.beginCompound({});
        w.intTag("x", x), w.intTag("y", 0), w.intTag("z", 0);
        w.stringTag("CustomName", "宝箱");
        w.endCompound();
      }
      w.endList();
    }
    w.endCompound();
  }
  w.endCompound();
  const std::string bytes = std::string("\x0a\0\0", 3) + w.finish();
  const auto s = parseLitematic({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()});
  CHECK(blockAt(s, 0).name == "minecraft:stone" && blockAt(s, 1).name == "minecraft:chest");
  CHECK(s.blockExtras.size() == 1 && s.blockExtras.count(s.index(1, 0, 0)));
  CHECK(waterIn(s, 0, 0, 0) < 0 && waterIn(s, 1, 0, 0) >= 0);
}

/** Java block entities whose contents have another form. */
void javaContents() {
  nbt::Tag slots;
  slots.type = TagType::IntArray;
  slots.value = std::vector<std::int32_t>{0, 4, 8, 77};
  const auto s = javaRow(
      {{"minecraft:white_banner[rotation=4]",
        [](nbt::Writer &w) {
          w.beginList("patterns", TagType::Compound);
          for (const auto &[p, c] : {std::pair{"minecraft:stripe_bottom", "red"}, {"minecraft:diagonal_right", "light_blue"},
                                     {"minecraft:not_there", "red"}}) {
            w.beginCompound({});
            w.stringTag("pattern", p);
            w.stringTag("color", c);
            w.endCompound();
          }
          w.endList();
        }},
       {"minecraft:black_wall_banner[facing=north]",
        [](nbt::Writer &w) {
          w.beginList("Patterns", TagType::Compound);
          w.beginCompound({});
          w.stringTag("Pattern", "cre");
          w.intTag("Color", 4);
          w.endCompound();
          w.endList();
        }},
       {"minecraft:crafter[crafting=false,orientation=north_up,triggered=false]",
        [&](nbt::Writer &w) { w.tag("disabled_slots", slots); }},
       {"minecraft:chiseled_bookshelf[facing=north,slot_0_occupied=false,slot_1_occupied=false,slot_2_occupied=true,"
        "slot_3_occupied=false,slot_4_occupied=true,slot_5_occupied=false]",
        [](nbt::Writer &w) {
          w.intTag("last_interacted_slot", 4);
          w.beginList("Items", TagType::Compound);
          for (const int slot : {4, 2}) {
            w.beginCompound({});
            item(w, slot == 2 ? "minecraft:book" : "minecraft:enchanted_book", 1, slot);
            w.endCompound();
          }
          w.endList();
        }},
       {"minecraft:decorated_pot[cracked=false,facing=north,waterlogged=false]",
        [](nbt::Writer &w) {
          w.beginList("sherds", TagType::String);
          for (const char *n : {"minecraft:brick", "minecraft:arms_up_pottery_sherd", "minecraft:brick", "minecraft:brick"})
            w.stringTag({}, n);
          w.endList();
          w.beginCompound("item");
          item(w, "minecraft:diamond", 12);
          w.endCompound();
        }},
       {"minecraft:lectern[facing=north,has_book=true,powered=false]",
        [](nbt::Writer &w) {
          w.intTag("Page", 2);
          w.beginCompound("Book");
          item(w, "minecraft:written_book", 1);
          w.beginCompound("components");
          w.beginCompound("minecraft:written_book_content");
          w.stringTag("author", "Me");
          w.beginCompound("title");
          w.stringTag("raw", "Plan");
          w.endCompound();
          w.beginList("pages", TagType::Compound);
          for (const char *page : {"\"one\"", "{\"text\":\"two\"}", "three"}) {
            w.beginCompound({});
            w.stringTag("raw", page);
            w.endCompound();
          }
          w.endList();
          w.endCompound();
          w.endCompound();
          w.endCompound();
        }},
       {"minecraft:brewing_stand[has_bottle_0=true,has_bottle_1=false,has_bottle_2=false]", [](nbt::Writer &w) {
          w.beginList("Items", TagType::Compound);
          w.beginCompound({});
          item(w, "minecraft:nether_wart", 2, 3);
          w.endCompound();
          w.endList();
        }}});
  nbt::NamedRoot k;
  {
    const auto &b = loaded(s, 0, k);
    const auto *l = b.find("Patterns") ? b.find("Patterns")->asList() : nullptr;
    CHECK(num(b, "Base") == 15 && l && l->items.size() == 2);
    if (l && l->items.size() == 2) {
      const auto &p0 = *l->items[0]->asCompound(), &p1 = *l->items[1]->asCompound();
      CHECK(str(p0, "Pattern") == "bs" && num(p0, "Color") == 1 && is(p0, "Color", TagType::Int));
      CHECK(str(p1, "Pattern") == "rud" && num(p1, "Color") == 12);
    }
  }
  {
    const auto &b = loaded(s, 1, k);
    const auto *l = b.find("Patterns") ? b.find("Patterns")->asList() : nullptr;
    CHECK(num(b, "Base") == 0 && l && l->items.size() == 1 && str(*l->items[0]->asCompound(), "Pattern") == "cre" &&
          num(*l->items[0]->asCompound(), "Color") == 11);
  }
  CHECK(num(loaded(s, 2, k), "disabled_slots") == 0x111 && is(loaded(s, 2, k), "disabled_slots", TagType::Short));
  {
    const auto &b = loaded(s, 3, k); // slot by place in the list
    const auto *l = b.find("Items") ? b.find("Items")->asList() : nullptr;
    CHECK(num(b, "LastInteractedSlot") == 5 && l && l->items.size() == 5);
    if (l && l->items.size() == 5) {
      const char *kNames[5] = {"", "", "minecraft:book", "", "minecraft:enchanted_book"};
      for (std::size_t i = 0; i < 5; i++) {
        const auto &c = *l->items[i]->asCompound();
        CHECK(str(c, "Name") == kNames[i] && num(c, "Count") == (kNames[i][0] ? 1 : 0) && !c.find("Slot"));
      }
    }
  }
  {
    const auto &b = loaded(s, 4, k);
    const auto *l = b.find("sherds") ? b.find("sherds")->asList() : nullptr;
    CHECK(l && l->elementType == TagType::String && l->items.size() == 4 && *l->items[1]->asString() == "minecraft:arms_up_pottery_sherd");
    CHECK(b.find("item") && str(*b.find("item")->asCompound(), "Name") == "minecraft:diamond" &&
          num(*b.find("item")->asCompound(), "Count") == 12);
  }
  {
    const auto &b = loaded(s, 5, k);
    CHECK(num(b, "hasBook") == 1 && num(b, "page") == 2 && num(b, "totalPages") == 3);
    const auto *book = b.find("book") ? b.find("book")->asCompound() : nullptr;
    const auto *tag = book && book->find("tag") ? book->find("tag")->asCompound() : nullptr;
    const auto *pages = tag && tag->find("pages") ? tag->find("pages")->asList() : nullptr;
    CHECK(book && str(*book, "Name") == "minecraft:written_book" && tag && str(*tag, "title") == "Plan" && str(*tag, "author") == "Me");
    CHECK(pages && pages->items.size() == 3 && str(*pages->items[1]->asCompound(), "text") == "two" &&
          str(*pages->items[2]->asCompound(), "text") == "three");
  }
  CHECK(s.blockExtras.at(s.index(6, 0, 0)).slots.at(0).slot == 0); // the ingredient, as the labels and the game count
}

/** Bedrock block entities: the ways they face are taken out of the data, to be turned. */
void bedrock() {
  const auto read = [](const Fill &fill) {
    nbt::Writer w;
    fill(w);
    const auto root = little(w.finish());
    return readBlockEntity(*root.tag->asCompound());
  };
  const auto nbtOf = [](const BlockExtra &e) { return little((e.nbt ? *e.nbt : std::string()) + std::string(1, '\0')); };
  const auto box = read([](nbt::Writer &w) { w.stringTag("id", "ShulkerBox"), w.byteTag("facing", 4), w.byteTag("Findable", 1); });
  CHECK(box.facing == 4 && !nbtOf(box).tag->asCompound()->find("facing") && nbtOf(box).tag->asCompound()->find("Findable"));
  const auto head = read([](nbt::Writer &w) { w.stringTag("id", "Skull"), w.byteTag("SkullType", 4), w.floatTag("Rotation", -45); });
  CHECK(head.head == 4 && head.yaw && *head.yaw == -45 && !nbtOf(head).tag->asCompound()->find("Rotation"));
  const auto old = read([](nbt::Writer &w) { w.stringTag("id", "Skull"), w.byteTag("Rot", 5); });
  CHECK(old.yaw && *old.yaw == 112.5f && !nbtOf(old).tag->asCompound()->find("Rot"));
  const auto note = read([](nbt::Writer &w) { w.stringTag("id", "Music"), w.byteTag("note", 24); });
  CHECK(note.note == 24 && note.nbt);
  const auto pot = read([](nbt::Writer &w) {
    w.stringTag("id", "FlowerPot");
    w.beginCompound("PlantBlock");
    w.stringTag("name", "minecraft:sapling"); // from before 1.20.80
    w.intTag("version", 17959425);
    w.beginCompound("states");
    w.stringTag("sapling_type", "birch");
    w.byteTag("age_bit", 0);
    w.endCompound();
    w.endCompound();
  });
  CHECK(pot.items.size() == 1 && pot.items[0].first == "minecraft:birch_sapling" && nbtOf(pot).tag->asCompound()->find("PlantBlock"));
  const auto arm = [&](int state, int next) {
    return read([&](nbt::Writer &w) {
      w.stringTag("id", "PistonArm");
      w.byteTag("State", std::int8_t(state));
      w.byteTag("NewState", std::int8_t(next));
      w.beginList("AttachedBlocks", TagType::Int);
      for (const int v : {1, 64, 1}) w.intTag({}, v);
      w.endList();
    });
  };
  CHECK(arm(2, 2).nbt && !nbtOf(arm(2, 2)).tag->asCompound()->find("AttachedBlocks") && num(*nbtOf(arm(2, 2)).tag->asCompound(), "State") == 2);
  CHECK(arm(0, 0).empty() && arm(1, 2).empty());
  // One palette entry for each way.
  McStructure s;
  s.size = {4, 1, 1};
  s.palette = {{"minecraft:undyed_shulker_box", {}}, {"minecraft:skeleton_skull", {{"facing_direction", 1}}}};
  s.blocks = {0, 0, 1, 1};
  s.blockExtras[0] = box;
  s.blockExtras[2] = head;
  s.blockExtras[3] = old;
  splitByBlockEntity(s);
  CHECK(blockAt(s, 0).turn == 4 && blockAt(s, 1).turn == -1 && s.at(0, 0, 0) != s.at(1, 0, 0));
  CHECK(blockAt(s, 2).turn == 14 && blockAt(s, 2).name == "minecraft:creeper_head" && blockAt(s, 3).turn == 5);
}

void text() {
  const std::pair<const char *, const char *> kText[] = {
      {"plain", "plain"},
      {"\"a\\\"b\"", "a\"b"},
      {"{\"color\":\"red\",\"text\":\"x\"}", "x"},
      {"{\"text\":\"a\",\"extra\":[\"b\",{\"text\":\"c\",\"bold\":true}],\"hoverEvent\":{\"text\":\"no\"}}", "abc"},
      {"[\"a\",\"b\"]", "ab"},
      {"[\"\",{\"text\":\"c\"}]", "c"},
      {"[重要] 箱子", "[重要] 箱子"},
      {"{箱子}", "{箱子}"},
      {"[1]", "[1]"},
      {"[]", "[]"},
      {"\"half", "\"half"},
      {"\"\\ud83d\\ude00\\u4e16\"", "\xF0\x9F\x98\x80\xE4\xB8\x96"},
      {"\"\\ud83dx\"", "x"},
      {"\"a\\r\\b\\fb\\/\\\\\"", "ab/\\"},
      {"null", ""},
      {"  ", ""},
  };
  for (const auto &[in, want] : kText)
    if (const auto got = plainText(in); got != want) std::printf("FAIL text %s -> %s, not %s\n", in, got.c_str(), want), failures++;
  // Java writes an emoji as two halves of three bytes each.
  const auto s = javaRow({{"minecraft:chest[facing=north,type=single,waterlogged=false]", [](nbt::Writer &w) {
                             w.stringTag("CustomName", "{\"text\":\"\xED\xA0\xBD\xED\xB8\x80!\"}");
                           }}});
  nbt::NamedRoot k;
  CHECK(str(loaded(s, 0, k), "CustomName") == "\xF0\x9F\x98\x80!");
}

/** Turned with the placement as everything else is. */
void turning() {
  for (int i = 0; i < 16; i++) {
    const Transform t{i & 3, (i & 4) != 0, (i & 8) != 0};
    for (int f = 0; f < 6; f++) {
      BlockSpec box{"minecraft:red_shulker_box", {}};
      box.turn = std::int8_t(f);
      const auto button = transformStates({{"facing_direction", f}}, t);
      CHECK(transformBlock(box, t).turn == std::get<std::int32_t>(button.at("facing_direction")));
    }
    for (int q = 0; q < 16; q++) {
      BlockSpec head{"minecraft:piglin_head", {{"facing_direction", 1}}};
      head.turn = std::int8_t(q);
      const float yaw = std::remainder(placedYaw(float(q) * 22.5f, t.mirrorX, t.mirrorZ, t.rot), 360.0f);
      CHECK(transformBlock(head, t).turn == (int(std::lround(yaw / 22.5f)) & 15));
    }
  }
}

void shapes() {
  const render::Vec3 kOut[6] = {{0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}};
  for (int f = 0; f < 6; f++) {
    BlockSpec box{"minecraft:undyed_shulker_box", {}};
    box.turn = std::int8_t(f);
    const auto shape = render::blockShape(box);
    CHECK(shape.full && shape.quads.size() == 10 && render::isFullCube(box));
    // The dark stripe is at the side it does not open to.
    double along = 0, dark = 1;
    for (const auto &q : shape.quads) {
      const auto top = std::max({std::abs(q.n.x) * 0.6, std::abs(q.n.z) * 0.8, q.n.y > 0 ? 1.0 : q.n.y < 0 ? 0.5 : 0.0});
      if (q.shade > top * 0.9) continue;
      const render::Vec3 mid{q.o.x + (q.u.x + q.v.x) / 2 - 0.5, q.o.y + (q.u.y + q.v.y) / 2 - 0.5, q.o.z + (q.u.z + q.v.z) / 2 - 0.5};
      along = mid.x * kOut[f].x + mid.y * kOut[f].y + mid.z * kOut[f].z;
      dark = std::min(dark, -along);
    }
    CHECK(dark > 0.3 && dark < 0.6);
  }
  CHECK(render::blockShape({"minecraft:undyed_shulker_box", {}}).quads.size() == 6);
  for (int q = 0; q < 16; q++) {
    BlockSpec head{"minecraft:zombie_head", {{"facing_direction", 1}}};
    head.turn = std::int8_t(q);
    const auto shape = render::blockShape(head);
    // What reaches out furthest from the middle, among the last five quads: the nose.
    double x = 0, z = 0;
    for (std::size_t i = shape.quads.size() - 5; i < shape.quads.size(); i++) {
      const auto &n = shape.quads[i];
      x += n.o.x + (n.u.x + n.v.x) / 2 - 0.5, z += n.o.z + (n.u.z + n.v.z) / 2 - 0.5;
    }
    const double angle = q * 22.5 * M_PI / 180; // clockwise from north, seen from above
    const double len = std::hypot(x, z);
    CHECK(!shape.full && len > 0.1 && std::abs(x / len - std::sin(angle)) < 0.02 && std::abs(z / len + std::cos(angle)) < 0.02);
  }
}

/** Shulker boxes: the side they open to is the one clicked; in survival it cannot be put right afterwards. */
void placing() {
  using namespace easy;
  BlockSpec box{"minecraft:undyed_shulker_box", {}};
  CHECK(ruleFor(box).faces == 0x3f && turnsLater(box, false));
  box.turn = 5;
  CHECK(ruleFor(box).faces == 1 << 5 && !turnsLater(box, false) && turnsLater(box, true));
  BlockSpec head{"minecraft:zombie_head", {{"facing_direction", 1}}};
  head.turn = 3;
  CHECK(turnsLater(head, false));
  // Its cell with stone below; to the west the structure has stone that is not there yet: that first, then the box on it.
  const std::vector<BlockSpec> palette{box, {"minecraft:stone", {}}};
  const std::string kStone = "minecraft:stone", kAir = "minecraft:air";
  static const StateMap kNone;
  const auto expected = [](int x, int y, int z) { return y == 1 && z == 0 && (x == 0 || x == -1) ? (x == 0 ? 0 : 1) : -1; };
  bool west = false;
  const auto world = [&](int x, int y, int z) -> WorldBlock {
    return {y == 0 || (west && x == -1 && y == 1 && z == 0) ? &kStone : &kAir, &kNone};
  };
  Query q;
  q.held = "minecraft:undyed_shulker_box";
  q.ray = {{0, 1, 0}, {0, 0, 0}};
  q.hitBlock = true;
  q.hit = {0, 0, 0};
  q.hitFace = 1;
  q.airPlace = false;
  for (const bool creative : {false, true}) {
    q.creative = creative;
    west = false;
    auto d = decide(q, palette, expected, world);
    if (creative) CHECK(d.action == Action::Redirect && !d.click.exact); // turned afterwards
    else CHECK(d.why == Why::WaitSupport && d.first == Vec3i{-1, 1, 0});
    west = true;
    d = decide(q, palette, expected, world);
    CHECK(d.action == Action::Redirect && d.click.exact && d.click.face == 5 && d.click.support == Vec3i{-1, 1, 0});
  }
}

} // namespace

int testBlockData() {
  javaStates();
  javaContents();
  regionsOverlap();
  bedrock();
  text();
  turning();
  shapes();
  placing();
  return failures;
}
