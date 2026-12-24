#include "schematic/OldJava.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <climits>
#include <memory>
#include <span>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "assets/Image.h"

namespace lamium::schematic {

using nbt::Compound;
using nbt::List;
using nbt::Tag;
using nbt::TagType;

namespace {

constexpr std::string_view kNs = "minecraft:";

std::string_view shortOf(std::string_view n) { return n.starts_with(kNs) ? n.substr(kNs.size()) : n; }

struct OldId {
  std::uint16_t full = 0, cover = 0, post = 0; // by data value: a whole cube; what its underside covers of the cell below
  std::array<std::string_view, 16> states{};   // today's, empty where the data value stood for nothing
};

struct Table {
  std::string text; // what the views below point into
  std::array<OldId, 256> ids;
  std::unordered_map<std::string_view, int> blocks;                 // name in 1.12 -> number
  std::unordered_map<std::string_view, std::pair<int, bool>> items; // name in 1.12 -> number, whether it stacks
  std::unordered_map<int, std::string_view> itemNames;              // number * 65536 + damage -> name today
  std::unordered_map<int, bool> stacks;                             // by item number
};

int numberIn(std::string_view s, int base = 10) {
  int v = 0;
  std::from_chars(s.data(), s.data() + s.size(), v, base);
  return v;
}

const Table &table() {
  static const Table made = [] {
    Table t;
    const auto raw = assets::inflateRaw(std::span(detail::kOldJavaDeflated, detail::kOldJavaDeflatedSize), detail::kOldJavaSize);
    if (!raw) return t;
    t.text.assign(raw->begin(), raw->end());
    std::string_view rest = t.text;
    const auto until = [&](char end) {
      const auto at = std::min(rest.find(end), rest.size());
      const auto word = rest.substr(0, at);
      rest.remove_prefix(std::min(at + 1, rest.size()));
      return word;
    };
    while (!rest.empty()) {
      const char kind = rest.front();
      if (kind == 'N' || kind == 'M' || kind == 'I') rest.remove_prefix(2);
      const int number = numberIn(until(kind == 'N' || kind == 'M' ? ' ' : ':'));
      if (kind == 'N') {
        t.blocks.emplace(until(' '), number);
        auto &id = t.ids[std::size_t(number & 255)];
        id.full = std::uint16_t(numberIn(until(' '), 16)), id.cover = std::uint16_t(numberIn(until(' '), 16));
        id.post = std::uint16_t(numberIn(until('\n'), 16));
      } else if (kind == 'M') {
        const auto name = until(' ');
        const bool stacks = numberIn(until('\n')) > 1;
        t.items.emplace(name, std::pair(number, stacks));
        t.stacks.emplace(number, stacks);
      } else if (kind == 'I') {
        const int damage = numberIn(until(' '));
        t.itemNames.emplace(number * 65536 + damage, until('\n'));
      } else {
        const int data = numberIn(until(' '));
        t.ids[std::size_t(number & 255)].states[std::size_t(data & 15)] = until('\n');
      }
    }
    return t;
  }();
  return made;
}

// Numbers of the blocks that take more than their data value says.
enum : int {
  kNote = 25, kBed = 26, kTorch = 50, kChest = 54, kSign = 63, kWallSign = 68, kLever = 69, kStonePlate = 70, kWoodPlate = 72,
  kTorchOff = 75, kRedTorch = 76, kPumpkin = 86, kLitPumpkin = 91, kMelon = 103, kPumpkinStem = 104, kMelonStem = 105,
  kGate = 107, kTripwire = 132, kWall = 139, kPot = 140, kSkull = 144, kTrappedChest = 146, kLightPlate = 147, kHeavyPlate = 148,
  kBarrier = 166, kIronTrapdoor = 167, kPlant = 175, kBanner = 176, kWallBanner = 177, kGateFirst = 183, kGateLast = 187, kBoxFirst = 219, kBoxLast = 234
};

bool isGate(int id) { return id == kGate || (id >= kGateFirst && id <= kGateLast); }
bool isPane(int id) { return id == 101 || id == 102 || id == 160; }
bool isFence(int id) { return id == 85 || id == 113 || (id >= 188 && id <= 192); }

// Sides clockwise from north, as data values count them: 2 north, 3 south, 4 west, 5 east.
constexpr int kDx[4] = {0, 1, 0, -1}, kDz[4] = {-1, 0, 1, 0};
constexpr std::array<const char *, 4> kSides = {"north", "east", "south", "west"};
int sideOf(int data) { return data == 3 ? 2 : data == 4 ? 3 : data == 5 ? 1 : 0; }

/** Whether a wall (a fence, a pane) holds on to the block on that side of it. */
bool joins(int id, int other, int side) {
  if (other < 0) return false;
  const int o = other >> 4, d = other & 15;
  if (o == id || (isFence(id) && isFence(o) && (id == 113) == (o == 113))) return true;
  if (isGate(o)) return !isPane(id) && ((d & 1) == 0) == (side & 1); // at its two ends
  if (isPane(o)) return id == kWall || isPane(id);
  if (o == kWall) return isPane(id);
  const auto &state = table().ids[std::size_t(o)].states[std::size_t(d)];
  if (state.find("_stairs[") != std::string_view::npos) { // its high side: east, west, south, north
    constexpr int kHigh[4] = {1, 3, 2, 0};
    return kHigh[d & 3] == (side + 2) % 4;
  }
  if (o == 18 || o == 161 || o == kPumpkin || o == kLitPumpkin || o == kMelon || o == kBarrier || (o >= kBoxFirst && o <= kBoxLast))
    return false; // whole cubes, but not held on to
  return table().ids[std::size_t(o)].full >> d & 1;
}

struct WallShape {
  std::array<int, 4> sides{}; // 0 none, 1 low, 2 tall
  bool post = true;
};

/** The wall that many blocks above the cell. */
WallShape wallAt(const OldAround &around, int up) {
  WallShape w;
  const int above = around(0, up + 1, 0), a = above >> 4;
  const auto covers = [&](std::uint16_t OldId::*what) {
    return above >= 0 && (table().ids[std::size_t(a)].*what >> (above & 15) & 1);
  };
  for (int s = 0; s < 4; s++) {
    if (!joins(kWall, around(kDx[s], up, kDz[s]), s)) continue;
    const bool arm = above >= 0 && (a == kWall || isFence(a) || isPane(a)) && joins(a, around(kDx[s], up + 1, kDz[s]), s);
    w.sides[std::size_t(s)] = arm || covers(&OldId::cover) ? 2 : 1;
  }
  const auto &[n, e, s, west] = w.sides;
  const bool straight = !n == !s && !e == !west && (n || e);
  if (above >= 0 && a == kWall && (up > 300 || wallAt(around, up + 1).post)) return w;
  if (!straight) return w;
  if ((n == 2 && s == 2) || (e == 2 && west == 2)) {
    w.post = false;
    return w;
  }
  const bool holdsUp = a == kTorch || a == kTorchOff || a == kRedTorch || a == kTripwire || a == kSign || a == kWallSign ||
                       a == kBanner || a == kWallBanner || a == kStonePlate || a == kWoodPlate || a == kLightPlate || a == kHeavyPlate;
  w.post = above >= 0 && (holdsUp || (a != kWall && covers(&OldId::post)));
  return w;
}

constexpr std::array<std::string_view, 16> kDyes = {"white",      "orange", "magenta", "light_blue", "yellow", "lime",  "pink", "gray",
                                                    "light_gray", "cyan",   "purple",  "blue",       "brown",  "green", "red",  "black"};

/** A property of 1.12 whose values are data values, in their order, in the bits from `shift` on. */
struct Kind {
  std::initializer_list<int> ids;
  std::string_view prop;
  int shift;
  std::string_view values;
};
constexpr std::string_view kWoods = "oak,spruce,birch,jungle,acacia,dark_oak";
const std::initializer_list<Kind> kKinds = {
    {{1}, "variant", 0, "stone,granite,smooth_granite,diorite,smooth_diorite,andesite,smooth_andesite"},
    {{3}, "variant", 0, "dirt,coarse_dirt,podzol"},
    {{5, 125, 126}, "variant", 0, kWoods},
    {{6}, "type", 0, kWoods},
    {{6}, "stage", 3, "0,1"},
    {{12}, "variant", 0, "sand,red_sand"},
    {{17, 18}, "variant", 0, "oak,spruce,birch,jungle"},
    {{161, 162}, "variant", 0, "acacia,dark_oak"},
    {{17, 162}, "axis", 2, "y,x,z,none"},
    {{18, 161}, "decayable", 2, "true,false"},
    {{18, 161}, "check_decay", 3, "false,true"},
    {{19}, "wet", 0, "false,true"},
    {{24}, "type", 0, "sandstone,chiseled_sandstone,smooth_sandstone"},
    {{179}, "type", 0, "red_sandstone,chiseled_red_sandstone,smooth_red_sandstone"},
    {{31}, "type", 0, "dead_bush,tall_grass,fern"},
    {{38}, "type", 0, "poppy,blue_orchid,allium,houstonia,red_tulip,orange_tulip,white_tulip,pink_tulip,oxeye_daisy"},
    {{35, 95, 159, 160, 171, 251, 252}, "color", 0,
     "white,orange,magenta,light_blue,yellow,lime,pink,gray,silver,cyan,purple,blue,brown,green,red,black"},
    {{43, 44}, "variant", 0, "stone,sandstone,wood_old,cobblestone,brick,stone_brick,nether_brick,quartz"},
    {{44, 126, 182, 205}, "half", 3, "bottom,top"},
    {{43, 181}, "seamless", 3, "false,true"},
    {{97}, "variant", 0, "stone,cobblestone,stone_brick,mossy_brick,cracked_brick,chiseled_brick"},
    {{98}, "variant", 0, "stonebrick,mossy_stonebrick,cracked_stonebrick,chiseled_stonebrick"},
    {{99, 100}, "variant", 0,
     "all_inside,north_west,north,north_east,west,center,east,south_west,south,south_east,stem,,,,all_outside,all_stem"},
    {{139}, "variant", 0, "cobblestone,mossy_cobblestone"},
    {{155}, "variant", 0, "default,chiseled,lines_y,lines_x,lines_z"},
    {{168}, "variant", 0, "prismarine,prismarine_bricks,dark_prismarine"},
    {{kPlant}, "variant", 0, "sunflower,syringa,double_grass,double_fern,double_rose,paeonia"},
    {{kPlant}, "half", 3, "lower,upper"},
    {{145}, "damage", 2, "0,1,2"},
    {{kSkull}, "facing", 0, "down,up,north,south,west,east"},
    {{kLever}, "facing", 0, "down_x,east,west,south,north,up_z,up_x,down_z"},
    {{77, 143}, "facing", 0, "down,east,west,south,north,up"},
    {{kLever, 77, 143}, "powered", 3, "false,true"},
};

/** The place of a word in a list with commas, -1 when it is not in it. */
int placeIn(std::string_view list, std::string_view word) {
  for (int i = 0;; i++) {
    const auto comma = list.find(',');
    if (list.substr(0, comma) == word) return i;
    if (comma == std::string_view::npos) return -1;
    list.remove_prefix(comma + 1);
  }
}

int blockNumber(std::string_view name) {
  const auto &blocks = table().blocks;
  const auto it = blocks.find(shortOf(name));
  return it == blocks.end() ? -1 : it->second;
}

/** The state a data value stands for; one that stood for nothing is read as the game did, more or less. */
std::string_view stateOf(int id, int data) {
  const auto &states = table().ids[std::size_t(id)].states;
  for (const int d : {data, data & 7, data & 3, id == kTorch || id == kTorchOff || id == kRedTorch ? 5 : 0})
    if (!states[std::size_t(d)].empty()) return states[std::size_t(d)];
  for (const auto &s : states)
    if (!s.empty()) return s;
  return {};
}

std::int64_t intAt(const Compound &c, std::string_view name, std::int64_t fallback) {
  const Tag *t = c.find(name);
  return t ? t->asInt(fallback) : fallback;
}

Compound *compoundIn(Compound &c, std::string_view name) {
  const auto it = c.entries.find(name);
  return it == c.entries.end() ? nullptr : std::get_if<Compound>(&it->second->value);
}

List *listIn(Compound &c, std::string_view name) {
  const auto it = c.entries.find(name);
  return it == c.entries.end() ? nullptr : std::get_if<List>(&it->second->value);
}

template <class T> void put(Compound &c, const char *name, TagType type, T value) {
  auto tag = std::make_unique<Tag>();
  tag->type = type;
  tag->value = std::move(value);
  c.entries.insert_or_assign(name, std::move(tag));
}

/** The number of an item as old files name it: by number (before 1.8) or by name. */
int itemNumber(const Tag &id) {
  const auto *name = id.asString();
  if (!name) return int(std::clamp<std::int64_t>(id.asInt(-1), -1, 0x7FFF)); // a damaged file may have any number
  const auto &items = table().items;
  const auto it = items.find(shortOf(*name));
  return it == items.end() ? -1 : it->second.first;
}

void upgradeEnchantments(Compound &tag, const char *from, const char *to) {
  static constexpr std::pair<int, const char *> kNames[] = {
      {0, "protection"},       {1, "fire_protection"}, {2, "feather_falling"}, {3, "blast_protection"}, {4, "projectile_protection"},
      {5, "respiration"},      {6, "aqua_affinity"},   {7, "thorns"},          {8, "depth_strider"},    {9, "frost_walker"},
      {10, "binding_curse"},   {16, "sharpness"},      {17, "smite"},          {18, "bane_of_arthropods"}, {19, "knockback"},
      {20, "fire_aspect"},     {21, "looting"},        {22, "sweeping"},       {32, "efficiency"},      {33, "silk_touch"},
      {34, "unbreaking"},      {35, "fortune"},        {48, "power"},          {49, "punch"},           {50, "flame"},
      {51, "infinity"},        {61, "luck_of_the_sea"}, {62, "lure"},          {70, "mending"},         {71, "vanishing_curse"}};
  const auto it = tag.entries.find(from);
  if (it == tag.entries.end()) return;
  if (auto *list = std::get_if<List>(&it->second->value))
    for (auto &e : list->items)
      if (auto *c = std::get_if<Compound>(&e->value))
        for (const auto &[number, name] : kNames)
          if (const Tag *id = c->find("id"); id && !id->asString() && id->asInt(-1) == number) {
            put(*c, "id", TagType::String, std::string(kNs) + name);
            break;
          }
  if (std::string_view(from) == to) return;
  auto moved = std::move(it->second);
  tag.entries.erase(it);
  tag.entries.insert_or_assign(to, std::move(moved));
}

void upgradeItem(Compound &item) {
  const Tag *id = item.find("id");
  if (!id) return;
  const int number = itemNumber(*id), damage = int(std::clamp<std::int64_t>(intAt(item, "Damage", 0), 0, 0xFFFF));
  if (number >= 0) {
    const auto &names = table().itemNames;
    auto now = names.find(number * 65536 + damage);
    const auto stacks = table().stacks.find(number);
    const bool worn = damage && now == names.end() && stacks != table().stacks.end() && !stacks->second;
    if (now == names.end()) now = names.find(number * 65536);
    if (now != names.end()) put(item, "id", TagType::String, std::string(kNs) + std::string(now->second));
    if (worn && number != 373) { // a tool or a piece of armour, not one of the old potions
      if (!compoundIn(item, "tag")) put(item, "tag", TagType::Compound, Compound());
      put(*compoundIn(item, "tag"), "Damage", TagType::Int, std::int32_t(damage));
    }
  }
  item.entries.erase("Damage");
  if (auto *tag = compoundIn(item, "tag")) {
    upgradeEnchantments(*tag, "ench", "Enchantments");
    upgradeEnchantments(*tag, "StoredEnchantments", "StoredEnchantments");
    if (auto *inside = compoundIn(*tag, "BlockEntityTag")) upgradeOldData(*inside);
  }
}

/** What stands in a flower pot by its block entity: "potted_poppy", empty for nothing. */
std::string potted(const Compound &data) {
  const Tag *item = data.find("Item");
  if (!item) return {};
  const int id = item->asString() ? blockNumber(*item->asString()) : int(item->asInt(0));
  if (id != 6 && (id < 31 || id > 40 || (id > 32 && id < 37)) && id != 81) return {};
  const auto plant = stateOf(id, int(intAt(data, "Data", 0)) & 15);
  return "potted_" + std::string(plant.substr(0, plant.find('[')));
}

} // namespace

std::optional<int> oldJavaBlock(const JavaBlock &named) {
  const int id = blockNumber(named.name);
  if (id < 0) return std::nullopt;
  int bits = 0, mask = 0;
  std::vector<std::string_view> read; // the properties that were data values as they are
  for (const auto &kind : kKinds) {
    if (std::find(kind.ids.begin(), kind.ids.end(), id) == kind.ids.end()) continue;
    const int of = int(std::count(kind.values.begin(), kind.values.end(), ','));
    mask |= ((of < 2 ? 1 : of < 4 ? 3 : of < 8 ? 7 : 15) << kind.shift) & 15;
    read.push_back(kind.prop);
    const auto it = named.props.find(kind.prop);
    if (const int at = it == named.props.end() ? 0 : placeIn(kind.values, it->second); at > 0) bits |= at << kind.shift;
  }
  // The others have kept their names: the data value whose state of today has most of them.
  int best = id * 16 + (bits & 15), most = INT_MIN;
  const auto &states = table().ids[std::size_t(id)].states;
  for (int d = 0; d < 16; d++) {
    if ((d & mask) != (bits & 15) || states[std::size_t(d)].empty()) continue;
    const auto today = parseJavaState(states[std::size_t(d)]);
    int score = 0;
    for (const auto &[key, value] : named.props) {
      if (std::find(read.begin(), read.end(), key) != read.end()) continue;
      const auto it = today.props.find(key);
      if (it == today.props.end()) continue; // a torch on the floor has no side
      const int counts = key == "half" ? 8 : 1; // a door's halves hold different things
      score += it->second == value ? counts : -counts;
    }
    if (score > most) best = id * 16 + d, most = score;
  }
  return best;
}

bool haveOldNames(const std::vector<JavaBlock> &blocks) {
  return std::any_of(blocks.begin(), blocks.end(), [](const JavaBlock &b) {
    const int id = blockNumber(b.name);
    if (id < 0 || id == kWallSign) return false; // 1.13 still had those two
    return b.props.count("variant") || b.props.count("color") || !javaToBedrock({b.name, {}});
  });
}

int oldVariant(int old, const OldAround &around) {
  const int id = old >> 4, data = old & 15;
  if (id == kChest || id == kTrappedChest) { // 1.12 joined any two side by side; today both look the same way
    const int side = sideOf(data & 7);
    for (const int turn : {1, 3})
      if (around(kDx[(side + turn) % 4], 0, kDz[(side + turn) % 4]) == old) return turn == 1 ? 1 : 2;
  } else if (id == kPumpkinStem || id == kMelonStem) {
    if (data < 7) return 0;
    for (int s = 0; s < 4; s++)
      if (around(kDx[s], 0, kDz[s]) >> 4 == (id == kPumpkinStem ? kPumpkin : kMelon)) return s + 1;
  } else if (isGate(id)) {
    for (const int s : data & 1 ? std::array{0, 2} : std::array{1, 3})
      if (around(kDx[s], 0, kDz[s]) >> 4 == kWall) return 1;
  } else if (id == kPlant && data & 8) {
    if (const int below = around(0, -1, 0); below >> 4 == kPlant && !(below & 8)) return (below & 7) + 1;
  } else if (id == kWall) {
    const auto w = wallAt(around, 0);
    int v = w.post;
    for (const int s : w.sides) v = v * 3 + s;
    return v;
  }
  return 0;
}

bool isKeptInData(int old) {
  const int id = old >> 4;
  return id == kNote || id == kBed || id == kPot || id == kSkull || id == kBanner || id == kWallBanner;
}

std::optional<JavaBlock> todaysJavaBlock(int old, int variant, const Compound *data) {
  if (old < 0 || old >= kOldBlocks) return std::nullopt;
  const int id = old >> 4, d = old & 15;
  const auto state = stateOf(id, d);
  if (state.empty()) return std::nullopt;
  auto b = parseJavaState(state);
  const auto number = [&](const char *name, int least, int most) {
    return int(data ? std::clamp<std::int64_t>(intAt(*data, name, 0), least, most) : 0);
  };
  const auto named = [&](std::string name) { b.name = std::string(kNs) + std::move(name); };
  if (id == kNote) {
    b.props = {{"instrument", "harp"}, {"note", std::to_string(number("note", 0, 24))}, {"powered", "false"}};
  } else if (id == kBed && data && data->find("color")) {
    named(std::string(kDyes[std::size_t(number("color", 0, 15))]) + "_bed");
  } else if ((id == kChest || id == kTrappedChest) && variant) {
    b.props["type"] = variant == 1 ? "left" : "right";
  } else if (id == kLever && ((d & 7) == 0 || (d & 7) > 4)) { // not on a wall: the table has these turned by a quarter
    b.props["facing"] = (d & 7) == 0 || (d & 7) == 6 ? "east" : "north";
  } else if ((id == 17 || id == 162) && d >= 12) {
    b.props["axis"] = "y"; // bark all around
  } else if (id == kIronTrapdoor) {
    b.props["powered"] = b.props["open"]; // only redstone opens it
  } else if ((id == kPumpkinStem || id == kMelonStem) && variant) {
    named(id == kPumpkinStem ? "attached_pumpkin_stem" : "attached_melon_stem");
    b.props = {{"facing", kSides[std::size_t(variant - 1) & 3]}};
  } else if (isGate(id)) {
    b.props["in_wall"] = variant ? "true" : "false";
  } else if (id == kPlant && variant) {
    b = parseJavaState(stateOf(kPlant, variant - 1));
    b.props["half"] = "upper";
  } else if (id == kWall) {
    for (int s = 3, v = variant; s >= 0; s--, v /= 3) b.props[kSides[std::size_t(s)]] = std::array{"none", "low", "tall"}[std::size_t(v % 3)];
    b.props["up"] = variant >= 81 ? "true" : "false";
  } else if (id == kPot && data && data->find("Item")) {
    const auto plant = potted(*data);
    named(plant.empty() ? "flower_pot" : plant);
  } else if (id == kSkull) {
    static constexpr std::array<std::string_view, 6> kHeads = {"skeleton", "wither_skeleton", "zombie", "player", "creeper", "dragon"};
    const auto kind = std::size_t(number("SkullType", 0, 5));
    const bool wall = (d & 7) >= 2 && (d & 7) <= 5;
    named(std::string(kHeads[kind]) + (wall ? "_wall" : "") + (kind < 2 ? "_skull" : "_head"));
    if (wall) b.props = {{"facing", kSides[std::size_t(sideOf(d & 7))]}};
    else b.props = {{"rotation", std::to_string(number("Rot", 0, 15))}};
  } else if ((id == kBanner || id == kWallBanner) && data) {
    named(std::string(kDyes[std::size_t(15 - number("Base", 0, 15))]) + (id == kBanner ? "_banner" : "_wall_banner"));
  }
  return b;
}

void upgradeOldData(Compound &data) {
  for (const char *name : {"Items", "ArmorItems", "HandItems", "Equipment"})
    if (auto *list = listIn(data, name))
      for (auto &t : list->items)
        if (auto *item = std::get_if<Compound>(&t->value)) upgradeItem(*item);
  for (const char *name : {"RecordItem", "Item"})
    if (auto *item = compoundIn(data, name)) upgradeItem(*item);
  if (auto *patterns = listIn(data, "Patterns")) // the dyes counted from black
    for (auto &t : patterns->items)
      if (auto *p = std::get_if<Compound>(&t->value))
        put(*p, "Color", TagType::Int, std::int32_t(15 - std::clamp<std::int64_t>(intAt(*p, "Color", 0), 0, 15)));
}

void upgradeOldEntity(Compound &entity) {
  upgradeOldData(entity);
  static const std::unordered_map<std::string_view, std::string_view> kNames = {
      {"MinecartRideable", "minecart"},          {"MinecartChest", "chest_minecart"},     {"MinecartFurnace", "furnace_minecart"},
      {"MinecartTNT", "tnt_minecart"},           {"MinecartHopper", "hopper_minecart"},   {"MinecartSpawner", "spawner_minecart"},
      {"MinecartCommandBlock", "command_block_minecart"}, {"commandblock_minecart", "command_block_minecart"},
      {"EnderCrystal", "end_crystal"},           {"ender_crystal", "end_crystal"},        {"PrimedTnt", "tnt"},
      {"FallingSand", "falling_block"},          {"VillagerGolem", "iron_golem"},         {"villager_golem", "iron_golem"},
      {"SnowMan", "snow_golem"},                 {"snowman", "snow_golem"},               {"EntityHorse", "horse"},
      {"LavaSlime", "magma_cube"},               {"Ozelot", "ocelot"},                    {"MushroomCow", "mooshroom"},
      {"WitherBoss", "wither"},                  {"PigZombie", "zombie_pigman"},          {"evocation_illager", "evoker"},
      {"vindication_illager", "vindicator"},     {"illusion_illager", "illusioner"}};
  const Tag *id = entity.find("id");
  const auto *old = id ? id->asString() : nullptr;
  if (!old || old->empty()) return;
  std::string now;
  if (const auto it = kNames.find(shortOf(*old)); it != kNames.end()) {
    now = it->second;
  } else { // "ItemFrame" -> "item_frame"
    for (const char c : shortOf(*old)) {
      const bool capital = c >= 'A' && c <= 'Z';
      if (capital && !now.empty()) now += '_';
      now += capital ? char(c - 'A' + 'a') : c;
    }
  }
  put(entity, "id", TagType::String, std::string(kNs) + now);
}

} // namespace lamium::schematic
