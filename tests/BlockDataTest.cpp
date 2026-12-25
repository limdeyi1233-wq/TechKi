// 只有方块实体（方块的附加数据）里才有的方向和内容：潜影盒、头颅、音符盒、花盆、伸出的活塞、旗帜图案、合成器、书架、讲台……
// Java 写在方块状态里的换到基岩版的附加数据里，跟着摆放旋转、镜像，画法和轻松放置点哪一面也跟着它。
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "nbt/Nbt.h"
#include "render/Shapes.h"
#include "render/TextureVariant.h"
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
                          {"minecraft:waxed_copper_chest[facing=south,type=left,waterlogged=false]"},
                          {"minecraft:trapped_chest[facing=south,type=single,waterlogged=false]"}});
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
  // Open, the right half's slots come first.
  CHECK(extra(11).pairDx == 1 && extra(12).pairDx == -1 && !extra(11).pairLead && extra(12).pairLead &&
        !loaded(s, 12, k).find("pairlead"));
  CHECK(blockAt(s, 14).name == "minecraft:waxed_copper_chest" && extra(14).pairDx == 1 && extra(15).pairDx == -1);
  CHECK(extra(16).nbt && !extra(16).pairDx && !extra(16).pairDz); // and one on its own is known to be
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
/** A WorldEdit file of version 1, 2 or 3 with these blocks in a row along x; rest: more at the top of it. */
McStructure schemRow(int version, const std::vector<JavaCell> &cells, int dataVersion, const Fill &rest = {}) {
  nbt::Writer w(nbt::Endian::Big);
  if (version == 3) w.beginCompound("Schematic");
  w.intTag("Version", version);
  w.intTag("DataVersion", dataVersion);
  w.shortTag("Width", std::int16_t(cells.size())), w.shortTag("Height", 1), w.shortTag("Length", 1);
  if (version == 3) w.beginCompound("Blocks");
  nbt::Tag data;
  data.type = TagType::ByteArray;
  auto &ids = data.value.emplace<std::vector<std::int8_t>>();
  w.beginCompound("Palette");
  for (std::size_t i = 0; i < cells.size(); i++) w.intTag(cells[i].state, std::int32_t(i)), ids.push_back(std::int8_t(i));
  w.endCompound();
  w.tag(version == 3 ? "Data" : "BlockData", data);
  w.beginList(version == 1 ? "TileEntities" : "BlockEntities", TagType::Compound);
  for (std::size_t i = 0; i < cells.size(); i++) {
    if (!cells[i].entity) continue;
    w.beginCompound({});
    nbt::Tag pos;
    pos.type = TagType::IntArray;
    pos.value = std::vector<std::int32_t>{int(i), 0, 0};
    w.tag("Pos", pos);
    w.stringTag("Id", "minecraft:some");
    if (version == 3) w.beginCompound("Data");
    cells[i].entity(w);
    if (version == 3) w.endCompound();
    w.endCompound();
  }
  w.endList();
  if (version == 3) w.endCompound();
  if (rest) rest(w);
  if (version == 3) w.endCompound();
  const std::string bytes = std::string("\x0a\0\0", 3) + w.finish();
  return parseSpongeSchematic({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()});
}

void stand(nbt::Writer &w, double x, double y, double z) {
  w.beginCompound({});
  w.stringTag("Id", "minecraft:armor_stand");
  w.beginList("Pos", TagType::Double);
  for (const double v : {x, y, z}) {
    nbt::Tag t;
    t.type = TagType::Double;
    t.value = v;
    w.tag({}, t);
  }
  w.endList();
  w.endCompound();
}

/** WorldEdit's files: block entities under two names and in two forms, entities where they stood in the world. */
void worldEdit() {
  const auto chest = [](nbt::Writer &w) {
    w.beginList("Items", TagType::Compound);
    w.beginCompound({});
    item(w, "minecraft:dirt", 3, 5);
    w.endCompound();
    w.endList();
  };
  for (const int version : {1, 2, 3}) {
    const auto s = schemRow(version, {{"minecraft:stone"}, {"minecraft:chest[facing=north,type=single,waterlogged=false]", chest}}, 2586);
    nbt::NamedRoot keep;
    const auto &c = loaded(s, 1, keep);
    const auto *items = c.find("Items");
    CHECK(blockAt(s, 1).name == "minecraft:chest" && s.blockExtras.size() == 1);
    CHECK(items && items->asList() && items->asList()->items.size() == 1 && num(*items->asList()->items[0]->asCompound(), "Slot") == 5);
  }
  const auto corner = [](nbt::Writer &w, int x, int y, int z) {
    nbt::Tag t;
    t.type = TagType::IntArray;
    t.value = std::vector<std::int32_t>{x, y, z};
    w.tag("Offset", t);
  };
  for (const bool inWorld : {true, false}) { // as WorldEdit writes version 2, and as the format has it
    const auto s = schemRow(2, {{"minecraft:stone"}, {"minecraft:dirt"}}, 2586, [&](nbt::Writer &w) {
      corner(w, -120, 63, 4000);
      w.beginList("Entities", TagType::Compound);
      if (inWorld) stand(w, -119.5, 64, 4000.25), stand(w, -118.5, 64, 4000.5), stand(w, 5, 5, 5);
      else stand(w, 0.5, 1, 0.25), stand(w, 1.5, 1, 0.5), stand(w, -119.5, 64, 4000.25);
      w.endList();
    });
    CHECK(s.entities.size() == 2 && s.entities[0].x == 0.5 && s.entities[0].y == 1 && s.entities[0].z == 0.25);
  }
}

/** Item frames, entities in Java: blocks here, where nothing else is; the others stay entities. */
void frames() {
  const auto frame = [](nbt::Writer &w, const char *id, double x, double y, double z, int facing, const char *what, int rotation) {
    w.beginCompound({});
    w.stringTag("id", id);
    w.beginList("Pos", TagType::Double);
    for (const double v : {x, y, z}) {
      nbt::Tag t;
      t.type = TagType::Double;
      t.value = v;
      w.tag({}, t);
    }
    w.endList();
    w.byteTag("Facing", std::int8_t(facing));
    if (what) {
      w.beginCompound("Item");
      item(w, what, 1);
      w.endCompound();
      w.byteTag("ItemRotation", std::int8_t(rotation));
    }
    w.endCompound();
  };
  const auto state = [](const BlockSpec &b, const char *key) { return std::get<std::int32_t>(b.states.at(key)); };
  const auto of = [&](int dataVersion, int east) {
    return schemRow(2, {{"minecraft:stone"}, {"minecraft:air"}, {"minecraft:air"}, {"minecraft:air"}}, dataVersion, [&](nbt::Writer &w) {
      w.beginList("Entities", TagType::Compound);
      frame(w, "minecraft:item_frame", 1.03125, 0.5, 0.5, east, "minecraft:diamond", 3);
      frame(w, "minecraft:item_frame", 1.5, 0.5, 0.96875, 2, nullptr, 0); // the cell is taken
      frame(w, "minecraft:glow_item_frame", 2.5, 0.03125, 0.5, 1, "minecraft:filled_map", 1);
      frame(w, "minecraft:item_frame", 0.5, 0.5, 0.5, 5, nullptr, 0);  // in the stone
      frame(w, "minecraft:item_frame", 3.5, 0.5, 0.5, 77, nullptr, 0); // no way it could face
      w.endList();
    });
  };
  const auto s = of(3465, 5);
  CHECK(blockAt(s, 0).name == "minecraft:stone" && blockAt(s, 3).isAir());
  CHECK(blockAt(s, 1).name == "minecraft:frame" && state(blockAt(s, 1), "facing_direction") == 5);
  CHECK(blockAt(s, 2).name == "minecraft:glow_frame" && state(blockAt(s, 2), "facing_direction") == 1 &&
        state(blockAt(s, 2), "item_frame_map_bit") == 0);
  CHECK(s.entities.size() == 3);
  nbt::NamedRoot k;
  const auto &b = loaded(s, 1, k);
  const auto *in = b.find("Item") ? b.find("Item")->asCompound() : nullptr;
  CHECK(in && str(*in, "Name") == "minecraft:diamond" && num(*in, "Count") == 1 && !in->find("Slot"));
  CHECK(is(b, "ItemRotation", TagType::Float) && std::get<float>(b.find("ItemRotation")->value) == 135);
  CHECK(!loaded(s, 2, k).find("Item"));
  int frames = 0, diamonds = 0;
  for (const auto &line : countMaterials(s, 0, 0)) {
    if (line.name == "minecraft:frame" || line.name == "minecraft:glow_frame") frames += int(line.count);
    if (line.name == "minecraft:diamond") diamonds += int(line.count);
  }
  CHECK(frames == 2 && diamonds == 1);
  CHECK(state(blockAt(of(1343, 3), 1), "facing_direction") == 5); // 1.12 counted them another way

  // What is in it is drawn: half a block wide, before the leather, to be read from where the frame looks to.
  auto shown = s;
  splitByBlockEntity(shown); // as loadStructure does
  CHECK(blockAt(shown, 1).inside == "minecraft:diamond" && blockAt(shown, 1).spin == 3);
  CHECK(blockAt(shown, 2).inside == "minecraft:filled_map" && blockAt(shown, 2).spin == 1);
  const auto drawn = [](const BlockSpec &b) {
    std::vector<render::Quad> out;
    for (const auto &q : render::blockShape(b).quads)
      if (q.tex == render::TexFace::Beside) out.push_back(q);
    return out;
  };
  const auto near = [](const render::Vec3 &a, const render::Vec3 &b) {
    return std::abs(a.x - b.x) + std::abs(a.y - b.y) + std::abs(a.z - b.z) < 1e-9;
  };
  constexpr render::Vec3 kOut[6] = {{0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}};
  for (int face = 0; face < 6; face++) {
    BlockSpec b{"minecraft:frame", {{"facing_direction", std::int32_t(face)}, {"item_frame_map_bit", 0}, {"item_frame_photo_bit", 0}}};
    CHECK(drawn(b).empty());
    b.inside = "minecraft:diamond";
    const auto one = drawn(b);
    CHECK(one.size() == 1);
    const auto &q = one[0];
    const auto &n = kOut[face];
    CHECK(near(q.n, n) && q.twoSided && !q.alike && !q.onSide);
    CHECK(near({q.o.x + (q.u.x + q.v.x) / 2, q.o.y + (q.u.y + q.v.y) / 2, q.o.z + (q.u.z + q.v.z) / 2},
               {0.5 - n.x * 7 / 16, 0.5 - n.y * 7 / 16, 0.5 - n.z * 7 / 16}));
    // down x right looks out of the frame: not mirrored; on a wall it stands upright
    CHECK(near({(q.v.y * q.u.z - q.v.z * q.u.y) * 4, (q.v.z * q.u.x - q.v.x * q.u.z) * 4, (q.v.x * q.u.y - q.v.y * q.u.x) * 4}, n));
    CHECK(face < 2 || near(q.v, {0, -0.5, 0}));
    b.spin = 2; // a quarter turn clockwise: what was its right side is down
    const auto turned = drawn(b);
    CHECK(near(turned[0].u, q.v) && near(turned[0].v, {-q.u.x, -q.u.y, -q.u.z}));
    b.states["item_frame_map_bit"] = 1;
    CHECK(drawn(b).empty());
  }
}

/** Blocks and items under the names Java had for them before. */
void oldNames() {
  const auto s = schemRow(2, {{"minecraft:sign[rotation=4,waterlogged=false]"},
                              {"minecraft:wall_sign[facing=east,waterlogged=false]"},
                              {"minecraft:stone_slab[type=bottom,waterlogged=false]"},
                              {"minecraft:cauldron[level=0]"},
                              {"minecraft:cauldron[level=3]"},
                              {"minecraft:cobblestone_wall[east=true,north=false,south=false,up=true,waterlogged=false,west=false]"},
                              {"minecraft:grass_path"},
                              {"minecraft:grass"}}, 1631);
  CHECK(s.javaUnknown.empty());
  CHECK(blockAt(s, 0).name == "minecraft:standing_sign" && blockAt(s, 1).name == "minecraft:wall_sign");
  CHECK(blockAt(s, 2).name == "minecraft:smooth_stone_slab");
  const auto level = [&](int x) { return std::get<std::int32_t>(blockAt(s, x).states.at("fill_level")); };
  CHECK(blockAt(s, 3).name == "minecraft:cauldron" && level(3) == 0);
  CHECK(blockAt(s, 4).name == "minecraft:cauldron" && level(4) == 6);
  const auto side = [&](const char *key) { return std::get<std::string>(blockAt(s, 5).states.at(key)); };
  CHECK(side("wall_connection_type_east") == "short" && side("wall_connection_type_north") == "none");
  CHECK(blockAt(s, 6).name == "minecraft:grass_path" && blockAt(s, 7).name == "minecraft:short_grass");
  const auto now = schemRow(2, {{"minecraft:stone_slab[type=bottom,waterlogged=false]"}}, 3465);
  CHECK(blockAt(now, 0).name == "minecraft:normal_stone_slab" || blockAt(now, 0).name == "minecraft:stone_block_slab4");
}

/** Items as they were kept before 1.20.5 (tag) and since (components). */
void javaItems() {
  const auto tagged = [](nbt::Writer &w, const char *id, int slot, const Fill &tag) {
    w.beginCompound({});
    w.byteTag("Slot", std::int8_t(slot));
    w.stringTag("id", id);
    w.byteTag("Count", 2);
    w.beginCompound("tag");
    tag(w);
    w.endCompound();
    w.endCompound();
  };
  const auto component = [](nbt::Writer &w, const char *id, int slot, const Fill &components) {
    w.beginCompound({});
    item(w, id, 1, slot);
    w.beginCompound("components");
    components(w);
    w.endCompound();
    w.endCompound();
  };
  const auto s = javaRow({{"minecraft:barrel[facing=up,open=false]", [&](nbt::Writer &w) {
    w.beginList("Items", TagType::Compound);
    tagged(w, "minecraft:diamond_sword", 0, [](nbt::Writer &t) {
      t.intTag("Damage", 7);
      t.beginCompound("display");
      t.stringTag("Name", "{\"text\":\"刀\"}");
      t.endCompound();
      t.beginList("Enchantments", TagType::Compound);
      t.beginCompound({});
      t.stringTag("id", "minecraft:sharpness");
      t.shortTag("lvl", 5);
      t.endCompound();
      t.endList();
    });
    tagged(w, "minecraft:potion", 1, [](nbt::Writer &t) { t.stringTag("Potion", "minecraft:strong_healing"); });
    tagged(w, "minecraft:shulker_box", 2, [&](nbt::Writer &t) {
      t.beginCompound("BlockEntityTag");
      t.beginList("Items", TagType::Compound);
      tagged(t, "minecraft:rose_red", 3, [](nbt::Writer &) {});
      t.endList();
      t.endCompound();
    });
    component(w, "minecraft:splash_potion", 3, [](nbt::Writer &c) {
      c.beginCompound("minecraft:potion_contents");
      c.stringTag("potion", "minecraft:strong_slowness");
      c.endCompound();
    });
    component(w, "minecraft:tipped_arrow", 4, [](nbt::Writer &c) { c.stringTag("minecraft:potion_contents", "minecraft:swiftness"); });
    component(w, "minecraft:tipped_arrow", 5, [](nbt::Writer &) {});
    component(w, "minecraft:goat_horn", 6, [](nbt::Writer &c) { c.stringTag("minecraft:instrument", "minecraft:dream_goat_horn"); });
    component(w, "minecraft:iron_spear", 7, [](nbt::Writer &c) {
      c.beginCompound("minecraft:enchantments");
      c.intTag("minecraft:lunge", 3);
      c.endCompound();
    });
    component(w, "minecraft:spectral_arrow", 8, [](nbt::Writer &) {});
    w.endList();
  }}});
  nbt::NamedRoot keep;
  const auto &c = loaded(s, 0, keep);
  CHECK(c.find("Items") && c.find("Items")->asList() && c.find("Items")->asList()->items.size() == 9);
  if (!c.find("Items") || !c.find("Items")->asList() || c.find("Items")->asList()->items.size() != 9) return;
  const auto at = [&](int i) -> const Compound & { return *c.find("Items")->asList()->items[std::size_t(i)]->asCompound(); };
  const auto tagOf = [&](const Compound &i) -> const Compound & {
    static const Compound none;
    return i.find("tag") && i.find("tag")->asCompound() ? *i.find("tag")->asCompound() : none;
  };
  const auto &sword = tagOf(at(0));
  CHECK(str(at(0), "Name") == "minecraft:diamond_sword" && num(at(0), "Count") == 2 && num(sword, "Damage") == 7);
  CHECK(sword.find("display") && str(*sword.find("display")->asCompound(), "Name") == "刀");
  const auto ench = [&](const Compound &t) {
    const auto *l = t.find("ench") ? t.find("ench")->asList() : nullptr;
    return l && l->items.size() == 1 ? std::pair(num(*l->items[0]->asCompound(), "id"), num(*l->items[0]->asCompound(), "lvl"))
                                     : std::pair<std::int64_t, std::int64_t>(-1, -1);
  };
  CHECK(ench(sword) == std::pair<std::int64_t, std::int64_t>(9, 5));
  CHECK(str(at(1), "Name") == "minecraft:potion" && num(at(1), "Damage") == 22);
  const auto *inside = tagOf(at(2)).find("Items");
  CHECK(inside && inside->asList() && inside->asList()->items.size() == 1);
  if (inside && inside->asList() && inside->asList()->items.size() == 1) {
    const auto &dye = *inside->asList()->items[0]->asCompound();
    CHECK(str(dye, "Name") == "minecraft:red_dye" && num(dye, "Slot") == 3 && num(dye, "Count") == 2);
  }
  CHECK(num(at(3), "Damage") == 42);
  CHECK(str(at(4), "Name") == "minecraft:arrow" && num(at(4), "Damage") == 15 && num(at(5), "Damage") == 0);
  CHECK(str(at(6), "Name") == "minecraft:goat_horn" && num(at(6), "Damage") == 7);
  CHECK(ench(tagOf(at(7))) == std::pair<std::int64_t, std::int64_t>(41, 3));
  CHECK(str(at(8), "Name") == "minecraft:arrow");
}

/** Food on a campfire: a list in Java, a tag for each place in Bedrock. */
void campfires() {
  const auto s = javaRow({{"minecraft:campfire[facing=north,lit=true,signal_fire=false,waterlogged=false]", [](nbt::Writer &w) {
                             w.beginList("Items", TagType::Compound);
                             for (const int slot : {0, 2, 9}) {
                               w.beginCompound({});
                               item(w, slot ? "minecraft:cod" : "minecraft:beef", 1, slot);
                               w.endCompound();
                             }
                             w.endList();
                           }}});
  nbt::NamedRoot k;
  const auto &b = loaded(s, 0, k);
  const auto name = [&](const char *key) {
    const auto *t = b.find(key);
    return t && t->asCompound() ? str(*t->asCompound(), "Name") : std::string();
  };
  CHECK(name("Item1") == "minecraft:beef" && name("Item3") == "minecraft:cod" && !b.find("Item2") && !b.find("Item10") && !b.find("Items"));
  CHECK(is(b, "ItemTime1", TagType::Int) && num(b, "ItemTime3") == 0);
  const auto back = readBlockEntity(b);
  CHECK(back.slots.size() == 2 && back.items.size() == 2);
  if (back.slots.size() == 2)
    CHECK(back.slots[0].slot == 0 && back.slots[0].id == "minecraft:beef" && back.slots[1].slot == 2 && back.slots[1].count == 1);
}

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
  const auto found = read([](nbt::Writer &w) { w.stringTag("id", "Chest"), w.stringTag("LootTable", "loot_tables/chests/simple_dungeon.json"); });
  CHECK(found.loot == "loot_tables/chests/simple_dungeon.json" && nbtOf(found).tag->asCompound()->find("LootTable") && box.loot.empty());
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

/** Flower pots: what stands in them is drawn in its own pictures, and tells their palette entries apart. */
void pots() {
  const auto s = javaRow({{"minecraft:potted_poppy"}, {"minecraft:flower_pot"}, {"minecraft:potted_cactus"},
                          {"minecraft:potted_poppy"}, {"minecraft:potted_azalea_bush"}, {"minecraft:potted_bamboo"},
                          {"minecraft:potted_crimson_roots"}});
  const std::array<const char *, 7> kInside = {"minecraft:poppy", "", "minecraft:cactus", "minecraft:poppy", "minecraft:azalea",
                                               "minecraft:bamboo", "minecraft:crimson_roots"};
  const auto empty = render::blockShape(blockAt(s, 1)).quads.size();
  for (int x = 0; x < 7; x++) {
    const auto &pot = blockAt(s, x);
    CHECK(pot.name == "minecraft:flower_pot" && pot.inside == kInside[std::size_t(x)]);
    const auto shape = render::blockShape(pot);
    CHECK((shape.quads.size() > empty) == !pot.inside.empty() && !shape.full);
    double top = 0;
    int plants = 0;
    for (const auto &q : shape.quads) {
      const auto other = render::pictureInside(pot, q.tex);
      CHECK(!other || other->first.name == pot.inside);
      plants += other.has_value();
      for (const double y : {q.o.y, q.o.y + q.v.y, q.o.y + q.u.y}) {
        CHECK(y >= -1e-9 && y <= 1 + 1e-9);
        if (other) top = std::max(top, y);
      }
    }
    CHECK(pot.inside.empty() ? !plants : plants >= 2 && top == 1);
  }
  CHECK(render::pictureInside({"minecraft:stone", {}}, render::TexFace::Beside) == std::nullopt);
  BlockSpec frame{"minecraft:frame", {}};
  frame.inside = "minecraft:diamond";
  CHECK(render::pictureInside(frame, render::TexFace::Beside) == std::nullopt); // an item, no block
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
  campfires();
  worldEdit();
  frames();
  oldNames();
  javaItems();
  regionsOverlap();
  bedrock();
  text();
  turning();
  shapes();
  pots();
  placing();
  return failures;
}
