// What a shulker box holds: read from the game's NBT, the items' pictures, the grid drawn beside the finger.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "assets/Image.h"
#include "game/ItemNbt.h"
#include "render/BlockIcon.h"
#include "render/TextureVariant.h"
#include "schematic/ItemPictures.h"
#include "ui/ItemGrid.h"
#include "ui/Panel.h"

// Stand-ins with the game's RTTI names (those Tests.cpp has too are the same).
struct CompoundTag { virtual ~CompoundTag() = default; };
struct ListTag { virtual ~ListTag() = default; };
struct StringTag { virtual ~StringTag() = default; };
struct ByteTag { virtual ~ByteTag() = default; };
struct ShortTag { virtual ~ShortTag() = default; };
struct IntTag { virtual ~IntTag() = default; };

namespace {

using namespace lamium;
using schematic::BlockSpec;

int gFailed = 0;

#define CHECK(...)                                                                                                     \
  do {                                                                                                                 \
    if (!(__VA_ARGS__)) gFailed++, std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__);                  \
  } while (0)

/** NBT objects laid out as the game's: libc++'s string, map and vector. */
class Nbt {
public:
  struct Value {
    std::uint64_t w[6]{}; // a Tag inside its variant
    [[nodiscard]] std::uintptr_t at() const { return reinterpret_cast<std::uintptr_t>(this); }
  };
  using Entries = std::vector<std::pair<std::string, Value>>;

  Value byte(int v) { return number<std::uint8_t>(mByte, v); }
  Value shortTag(int v) { return number<std::int16_t>(mShort, v); }
  Value intTag(int v) { return number<std::int32_t>(mInt, v); }
  Value string(const std::string &s) {
    Value v;
    v.w[0] = vptrOf(mString);
    text(&v.w[1], s);
    return v;
  }
  Value compound(Entries entries) {
    std::sort(entries.begin(), entries.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    Value v;
    v.w[0] = vptrOf(mCompound);
    v.w[2] = tree(entries, 0, entries.size());
    v.w[3] = entries.size();
    return v;
  }
  Value list(const std::vector<Value> &of) {
    auto *held = take(of.size() * 7);
    for (std::size_t i = 0; i < of.size(); i++) {
      auto *o = held + of.size() + i * 6;
      std::memcpy(o, of[i].w, sizeof(of[i].w));
      held[i] = reinterpret_cast<std::uint64_t>(o);
    }
    Value v;
    v.w[0] = vptrOf(mList);
    v.w[1] = reinterpret_cast<std::uint64_t>(held);
    v.w[2] = reinterpret_cast<std::uint64_t>(held + of.size());
    return v;
  }

private:
  const CompoundTag mCompound;
  const ListTag mList;
  const StringTag mString;
  const ByteTag mByte;
  const ShortTag mShort;
  const IntTag mInt;
  std::deque<std::vector<std::uint64_t>> mHeld;

  std::uint64_t *take(std::size_t words) { return mHeld.emplace_back(words + 1).data(); }
  template <class T> static std::uint64_t vptrOf(const T &o) {
    std::uint64_t v;
    std::memcpy(&v, &o, 8);
    return v;
  }
  template <class V, class T> static Value number(const T &tag, int n) {
    Value v;
    v.w[0] = vptrOf(tag);
    const V value = V(n);
    std::memcpy(&v.w[1], &value, sizeof(value));
    return v;
  }
  void text(std::uint64_t *to, const std::string &s) {
    if (s.size() <= 22) {
      auto *b = reinterpret_cast<unsigned char *>(to);
      b[0] = static_cast<unsigned char>(s.size() << 1);
      std::memcpy(b + 1, s.c_str(), s.size() + 1);
      return;
    }
    auto *p = take(s.size() / 8 + 1);
    std::memcpy(p, s.c_str(), s.size() + 1);
    to[0] = (s.size() + 16) | 1, to[1] = s.size(), to[2] = reinterpret_cast<std::uint64_t>(p);
  }
  /** A node: left, right, parent, colour, the key, the value. */
  std::uint64_t tree(const Entries &e, std::size_t from, std::size_t to) {
    if (from >= to) return 0;
    const auto mid = (from + to) / 2;
    auto *n = take(13);
    n[0] = tree(e, from, mid);
    n[1] = tree(e, mid + 1, to);
    text(n + 4, e[mid].first);
    std::memcpy(n + 7, e[mid].second.w, sizeof(e[mid].second.w));
    return reinterpret_cast<std::uint64_t>(n);
  }
};

void testContained() {
  Nbt n;
  const auto worn = n.compound({{"Damage", n.intTag(700)},
                                {"ench", n.list({n.compound({{"id", n.shortTag(9)}, {"lvl", n.shortTag(5)}})})},
                                {"RepairCost", n.intTag(1)}});
  const auto box = n.compound(
      {{"Items", n.list({
                     n.compound({{"Slot", n.byte(13)}, {"Name", n.string("minecraft:stone")}, {"Count", n.byte(64)}, {"Damage", n.shortTag(0)}, {"WasPickedUp", n.byte(0)}}),
                     n.compound({{"Slot", n.byte(2)}, {"Name", n.string("minecraft:diamond_sword")}, {"Count", n.byte(1)}, {"Damage", n.shortTag(0)}, {"tag", worn}}),
                     n.compound({{"Slot", n.byte(26)}, {"Name", n.string("potion")}, {"Count", n.byte(1)}, {"Damage", n.shortTag(25)}}),
                     n.compound({{"Slot", n.byte(3)}, {"Name", n.string("minecraft:stone")}, {"Count", n.byte(0)}}), // nothing
                     n.compound({{"Slot", n.byte(4)}, {"Count", n.byte(3)}}),                                       // no name
                     n.compound({{"Slot", n.byte(0)}, {"Name", n.string("minecraft:waxed_weathered_cut_copper_stairs")}, {"Count", n.byte(12)}, {"tag", n.compound({{"ench", n.list({})}})}}),
                 })},
       {"display", n.compound({{"Name", n.string("\xC2\xA7" "6我的红石零件盒，别乱动")}})}});
  game::ReadableMap map;
  map.load();
  const auto got = game::containedItems(map, box.at());
  CHECK(got.size() == 4);
  if (got.size() == 4) {
    CHECK(got[0].slot == 0 && got[0].name == "minecraft:waxed_weathered_cut_copper_stairs" && got[0].count == 12 && !got[0].enchanted);
    CHECK(got[1].slot == 2 && got[1].name == "minecraft:diamond_sword" && got[1].enchanted && got[1].wear == 700);
    CHECK(got[2].slot == 13 && got[2].count == 64 && got[2].damage == 0 && got[2].wear == 0 && !got[2].enchanted);
    CHECK(got[3].slot == 26 && got[3].name == "minecraft:potion" && got[3].damage == 25);
  }
  CHECK(game::customName(map, box.at()) == "\xC2\xA7" "6我的红石零件盒，别乱动");
  const auto names = game::containedItems(map, box.at(), false); // names and counts only, one after the other
  CHECK(names.size() == 4 && names[0].name == "minecraft:stone" && names[1].slot == 1 && names[1].wear == 0);
  // No name, no "Items", something else altogether.
  const auto plain = n.compound({{"Items", n.list({n.compound({{"Name", n.string("dirt")}, {"Count", n.byte(1)}})})}});
  CHECK(game::customName(map, plain.at()).empty());
  CHECK(game::containedItems(map, plain.at()).size() == 1);
  CHECK(game::containedItems(map, worn.at()).empty());
  CHECK(game::containedItems(map, n.string("Items").at()).empty() && game::containedItems(map, 0).empty() && game::containedItems(map, 8).empty());
}

/** The keys looked for, in order: "boat:4,oak_boat:0". */
std::string pictures(std::string_view item, int damage = 0) {
  std::string s;
  for (const auto &p : schematic::itemPictures(item, damage)) s += (s.empty() ? "" : ",") + p.key + ":" + std::to_string(p.index);
  return s;
}

void testPictures() {
  CHECK(pictures("").empty() && pictures("minecraft:").empty());
  CHECK(pictures("minecraft:acacia_boat").starts_with("boat:4"));
  CHECK(pictures("axolotl_bucket").starts_with("bucket:9"));
  CHECK(pictures("minecraft:potion", 0).starts_with("potion_bottle_drinkable:0"));
  CHECK(pictures("minecraft:splash_potion", 25).starts_with("potion_bottle_splash:19")); // poison
  CHECK(pictures("minecraft:lingering_potion", 22).starts_with("potion_bottle_lingering:4"));
  CHECK(pictures("minecraft:arrow", 0).starts_with("arrow:0") && pictures("minecraft:arrow", 23).starts_with("tipped_arrow:4"));
  CHECK(pictures("minecraft:bed", 14).starts_with("bed:14"));
  CHECK(pictures("minecraft:cow_spawn_egg").find("spawn_egg_cow:0") != std::string::npos);
  CHECK(pictures("minecraft:potion", -1).starts_with("potion_bottle_drinkable:0") && pictures("minecraft:potion", 9999).starts_with("potion_bottle_drinkable:0"));
  for (int d = 0; d < 60; d++)
    for (const auto *item : {"potion", "splash_potion", "lingering_potion", "arrow"})
      for (const auto &p : schematic::itemPictures(item, d)) CHECK(p.index >= 0 && p.index < 32);
  CHECK(schematic::itemDurability("minecraft:diamond_pickaxe") == 1561 && schematic::itemDurability("golden_boots") == 7 * 13);
  CHECK(schematic::itemDurability("minecraft:elytra") == 432 && schematic::itemDurability("minecraft:turtle_helmet") == 275);
  CHECK(schematic::itemDurability("minecraft:stone") == 0 && schematic::itemDurability("minecraft:stone_bricks") == 0 &&
        schematic::itemDurability("minecraft:diamond_block") == 0 && schematic::itemDurability("minecraft:wooden_door") == 0);
}

/** A block's picture with every face in one colour of its own; which of the colours are in it. */
std::set<std::uint32_t> facesSeen(std::string_view name, assets::Image *out = nullptr) {
  static const std::vector<assets::Image> kPlain = [] {
    std::vector<assets::Image> v(6);
    for (std::size_t f = 0; f < v.size(); f++) {
      v[f].width = v[f].height = 16;
      for (int i = 0; i < 256; i++) v[f].rgba.insert(v[f].rgba.end(), {std::uint8_t(f & 1 ? 255 : 0), std::uint8_t(f & 2 ? 255 : 0), std::uint8_t(f & 4 ? 255 : 0), 255});
    }
    return v;
  }();
  const auto shape = render::iconShape(render::iconBlock(name));
  auto img = render::blockPicture(shape, [&](render::TexFace f) { return std::size_t(f) < kPlain.size() ? &kPlain[std::size_t(f)] : nullptr; }, 32);
  std::set<std::uint32_t> seen;
  for (std::size_t i = 0; i + 3 < img.rgba.size(); i += 4)
    if (img.rgba[i + 3] > 200) seen.insert(std::uint32_t(img.rgba[i] > 0) | std::uint32_t(img.rgba[i + 1] > 0) << 1 | std::uint32_t(img.rgba[i + 2] > 0) << 2);
  if (out) *out = std::move(img);
  return seen;
}

void testBlockPictures() {
  assets::Image img;
  CHECK(facesSeen("minecraft:stone", &img).size() == 2); // the top and the sides
  CHECK(img.width == 32 && img.height == 32 && img.rgba.size() == 32 * 32 * 4);
  CHECK(img.rgba[(16 * 32 + 16) * 4 + 3] == 255 && img.rgba[3] == 0); // the middle, and nothing in the corner
  for (const auto *n : {"oak_stairs", "stone_block_slab", "hopper", "chest", "anvil", "oak_fence", "cobblestone_wall", "lantern", "cauldron", "piston", "white_carpet", "campfire", "no_such_block"})
    CHECK(!facesSeen(n).empty());
  // Nothing to draw it with: no picture, and nothing read that is not there.
  const auto shape = render::iconShape(render::iconBlock("stone"));
  CHECK(render::blockPicture(shape, [](render::TexFace) { return nullptr; }, 32).rgba.empty());
  // What has a front shows it, at the lower right.
  for (const auto *n : {"furnace", "smoker", "blast_furnace", "chest", "trapped_chest", "ender_chest", "waxed_copper_chest", "carved_pumpkin", "lit_pumpkin",
                        "beehive", "bee_nest", "loom", "vault", "observer", "dispenser", "dropper"}) {
    int fronts = 0;
    for (const auto &q : render::iconShape(render::iconBlock(n)).quads) fronts += q.tex == render::TexFace::Front && q.n.z < -0.9;
    CHECK(fronts == 1);
  }
  int shelves = 0; // a chiseled bookshelf's places for books are at its front only
  for (const auto &q : render::iconShape(render::iconBlock("chiseled_bookshelf")).quads) shelves += q.tex == render::TexFace::North && q.n.z < -0.9;
  CHECK(shelves == 6);
  CHECK(render::flatIcon("torch", render::iconShape(render::iconBlock("torch"))) && render::flatIcon("rail", render::iconShape(render::iconBlock("rail"))));
  CHECK(!render::flatIcon("stone", shape) && !render::flatIcon("oak_stairs", render::iconShape(render::iconBlock("oak_stairs"))));
}

void testVariants() {
  using render::TexFace;
  const auto variant = [](const char *name, schematic::StateMap states, TexFace f = TexFace::Side) {
    return render::textureVariant({std::string("minecraft:") + name, std::move(states)}, f);
  };
  CHECK(variant("stone", {}) == 0 && variant("wheat", {{"growth", 7}}) == 7 && variant("wheat", {{"growth", -3}}) == 0);
  CHECK(variant("carrots", {{"growth", 7}}) == 3 && variant("carrots", {{"growth", 4}}) == 2 && variant("potatoes", {{"growth", 0}}) == 0);
  CHECK(variant("wooden_door", {}) == 0 && variant("dark_oak_door", {}) == 5 && variant("iron_door", {}) == 6 && variant("crimson_door", {}) == 0);
  CHECK(variant("farmland", {{"moisturized_amount", 0}}) == 1 && variant("farmland", {{"moisturized_amount", 7}}) == 0);
  CHECK(variant("redstone_lamp", {}) == 0 && variant("oxidized_copper_bulb", {{"lit", std::int32_t(1)}, {"powered_bit", std::int32_t(1)}}) == 3);
  CHECK(variant("pumpkin", {}, TexFace::Front) == 2 && variant("lit_pumpkin", {}, TexFace::Front) == 1);
  CHECK(!render::textureTint({"minecraft:stone", {}}) && render::textureTint({"minecraft:water", {}}));
  CHECK(render::textureTint({"minecraft:melon_stem", {{"growth", 0}}}) == 0x00FF00u && render::textureTint({"minecraft:melon_stem", {{"growth", 7}}}) == 0xE0C71Cu);
  BlockSpec bed{"minecraft:bed", {}};
  bed.color = 11;
  BlockSpec banner{"minecraft:standing_banner", {}};
  banner.color = 11;
  CHECK(render::textureDye(bed) == -1 && render::textureDye(banner) == 11);
}

void testGrid() {
  std::vector<ui::GridItem> items;
  for (int i = 0; i < 27; i++) items.push_back({i, i % 4 ? "icon" + std::to_string(i) : "", "一个名字很长很长的东西", i % 5 ? 64 : 1, i % 7 ? -1.0f : 0.3f, i % 3 == 0});
  items.push_back({-1, "outside", "", 1});
  items.push_back({500, "outside", "", 1});
  const float sizes[][2] = {{2800, 1980}, {1280, 576}, {1600, 720}, {576, 1280}, {854, 480}, {320, 200}};
  for (const auto &[W, H] : sizes)
    for (int px = 0; px <= 10; px++)
      for (int py = 0; py <= 10; py++) {
        const float x = W * float(px) / 10, y = H * float(py) / 10;
        const auto g = ui::itemGrid(items, "名字很长很长很长很长很长很长很长很长很长很长的潜影盒", "27 种 1234 个", W, H, x, y);
        CHECK(g.x >= 0 && g.y >= 0 && g.x + g.w <= W + 0.5f && g.y + g.h <= H + 0.5f && g.w > 0 && g.h > 0);
        int icons = 0, cells = 0;
        for (const auto &c : g.cmds) {
          if (c.type == render::CmdType::Text) {
            CHECK(c.x >= g.x - 0.5f && c.x + ui::textWidth(c.text, c.size) <= g.x + g.w + 0.5f && c.y > g.y && c.y <= g.y + g.h);
          } else {
            CHECK(c.x >= g.x - 0.5f && c.y >= g.y - 0.5f && c.x + c.w <= g.x + g.w + 0.5f && c.y + c.h <= g.y + g.h + 0.5f);
          }
          CHECK(c.imageId != "outside");
          icons += c.type == render::CmdType::Image;
          cells += c.type == render::CmdType::RectFilled && c.w == g.cmds[2 + 2].w && c.h == c.w;
        }
        CHECK(icons == 20 && cells >= 27);
        // Beside the finger, not under it, where the screen has the room.
        if (H >= 480 && W >= 854) CHECK(!(x > g.x && x < g.x + g.w && y > g.y && y < g.y + g.h));
      }
  // Fewer things: still three rows; a bigger box: more of them.
  const auto one = ui::itemGrid({{0, "a", "", 1}}, "潜影盒", "1 种 1 个", 1600, 720, 800, 400);
  const auto big = ui::itemGrid({{53, "a", "", 1}}, "箱子", "1 种 1 个", 1600, 720, 800, 400);
  CHECK(one.w == big.w && big.h > one.h);
}

void testFingers() {
  using P = ui::Panel;
  ui::Fingers f;
  CHECK(!f.take(P::kMove, 0, false) && !f.take(P::kUp, 0, false));
  CHECK(f.take(P::kDown, 0, true) && !f.take(P::kPointerDown | 1 << 8, 1, false)); // the first ours, the second the game's
  CHECK(f.take(P::kMove, 0, false) && !f.take(P::kMove, 1, false));
  CHECK(f.take(P::kPointerUp, 0, false) && !f.take(P::kMove, 0, false) && !f.take(P::kUp, 1, false));
  CHECK(f.take(P::kDown, 3, true) && !f.take(P::kCancel, 3, false) && !f.take(P::kUp, 3, false));
  CHECK(f.take(P::kDown, 2, true) && !f.take(P::kDown, 0, false) && !f.take(P::kUp, 2, false)); // a new gesture: nothing held
  CHECK(f.take(P::kDown, 40, true) && !f.take(P::kUp, 40, false)); // more fingers than there are bits: the game's
}

} // namespace

int testItems() {
  testContained();
  testPictures();
  testBlockPictures();
  testVariants();
  testGrid();
  testFingers();
  return gFailed;
}
