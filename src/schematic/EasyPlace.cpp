#include "schematic/EasyPlace.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <optional>
#include <string_view>
#include <variant>

#include "schematic/Chests.h"
#include "schematic/ItemKinds.h"
#include "schematic/JavaBlocks.h"
#include "schematic/Materials.h"
#include "schematic/Neighbours.h"
#include "schematic/Verify.h"

namespace lamium::schematic::easy {

namespace {

constexpr std::string_view kNs = "minecraft:";

std::string_view shortOf(std::string_view n) { return idOf(n.starts_with(kNs) ? n.substr(kNs.size()) : n); }

/** 门（不是活板门）：wooden_door、iron_door、spruce_door、copper_door…… */
bool isDoorName(std::string_view n) { return n.ends_with("door") && !n.ends_with("trapdoor"); }

const std::string *strState(const BlockSpec &b, std::string_view key) {
  auto it = b.states.find(key);
  return it == b.states.end() ? nullptr : std::get_if<std::string>(&it->second);
}

std::optional<int> numState(const BlockSpec &b, std::string_view key) {
  auto it = b.states.find(key);
  if (it == b.states.end()) return std::nullopt;
  if (const auto *v = std::get_if<std::int32_t>(&it->second)) return std::clamp(*v, -1000, 1000); // a damaged file may have any number
  return std::nullopt;
}

int faceByName(std::string_view s) {
  constexpr std::array<std::string_view, 6> kNames{"down", "up", "north", "south", "west", "east"};
  for (int i = 0; i < 6; i++)
    if (s == kNames[std::size_t(i)]) return i;
  return -1;
}

constexpr std::uint8_t bit(int f) { return std::uint8_t(1u << f); }
constexpr std::uint8_t kSides = 0x3c;

/** 单层半砖空着的那一面：下半砖是顶（1），上半砖是底（0）。不是单层半砖、不知道上下：-1。 */
int openFace(std::string_view n, const StateMap *states) {
  if (!states || n.find("slab") == std::string_view::npos || n.find("double_") != std::string_view::npos) return -1;
  if (const auto it = states->find("minecraft:vertical_half"); it != states->end())
    if (const auto *half = std::get_if<std::string>(&it->second)) return *half == "top" ? 0 : 1;
  if (const auto it = states->find("top_slot_bit"); it != states->end())
    if (const auto *top = std::get_if<std::int32_t>(&it->second)) return *top ? 0 : 1;
  return -1;
}

/** 头颅（世界里的名字：skull、skeleton_skull、creeper_head……）。 */
bool isSkull(std::string_view n) { return n.find("skull") != std::string_view::npos || n.ends_with("_head"); }

bool isTorch(std::string_view n) { return n.find("torch") != std::string_view::npos && !n.starts_with("torchflower"); }

/** 灯笼、滴水石锥这类：立在下面的方块上，或者吊在上面的方块下（hanging）。两边都有方块时，只有点上面那块的底面才吊着。 */
bool standsOrHangs(std::string_view n) {
  return (n.ends_with("lantern") && n != "sea_lantern" && n.find("jack_o") == std::string_view::npos) ||
         n == "pointed_dripstone" || n == "icicle" || n == "sulfur_spike";
}

/** 只能吊在上面的方块下的（发光浆果的藤要点那块的底面，别的点哪面都行）。 */
bool hangsOnly(std::string_view n) {
  return n == "spore_blossom" || n == "hanging_roots" || n == "pale_hanging_moss" || n == "weeping_vines" ||
         n.starts_with("cave_vines");
}

/** 用种子、根茎种下去的：只有点地的顶面才种得下。 */
bool isPlanted(std::string_view n) {
  static constexpr std::array<std::string_view, 10> kCrops = {
      "wheat",       "carrots",     "potatoes",         "beetroot",     "melon_stem",
      "pumpkin_stem", "nether_wart", "torchflower_crop", "pitcher_crop", "sweet_berry_bush"};
  for (auto k : kCrops)
    if (n == k) return true;
  return false;
}

/** 藤蔓、荧光地衣这些：记着贴了哪几边的状态名；别的方块 null。 */
const std::string *sidesKey(std::string_view n) {
  static const std::string kVine = "vine_direction_bits", kFaces = "multi_face_direction_bits";
  return n == "vine" ? &kVine : n == "glow_lichen" || n == "sculk_vein" || n == "resin_clump" ? &kFaces : nullptr;
}

} // namespace

Rule ruleFor(const BlockSpec &want) {
  Rule r;
  const auto n = shortOf(want.name);
  if (const auto *a = strState(want, "pillar_axis"))
    r.faces = *a == "y" ? bit(0) | bit(1) : *a == "x" ? bit(4) | bit(5) : *a == "z" ? bit(2) | bit(3) : r.faces;
  // 石英块、平滑石英、錾制石英、紫珀块也有轴向，不过点哪面都是竖着的（石英柱、紫珀柱才跟着点的面）
  if (n == "quartz_block" || n == "smooth_quartz" || n == "chiseled_quartz_block" || n == "purpur_block") r.faces = 0x3f;
  if (const auto *h = strState(want, "minecraft:vertical_half"); h && n.find("double_") == std::string_view::npos)
    r.half = *h == "top" ? Half::Top : Half::Bottom;
  if (const auto u = numState(want, "upside_down_bit")) r.half = *u ? Half::Top : Half::Bottom;
  // 火把：值是它贴着的那一面（west = 贴在西边的方块上），所以点那个方块朝向火把的面。
  if (const auto *t = strState(want, "torch_facing_direction")) {
    if (*t == "top" || *t == "unknown") r.faces = bit(1); // 立在地上的，有两个名字
    else if (const int f = faceByName(*t); f >= 0) r.faces = bit(oppositeFace(f));
  }
  if (const auto fd = numState(want, "facing_direction"); fd && *fd >= 0 && *fd <= 5) {
    // 朝外的方向就是点的面：梯子、按钮、墙上的告示牌和旗帜、避雷针、头颅、展示框，立着和倒挂的末地烛。
    const bool attached = n == "ladder" || n.ends_with("_button") || n.ends_with("wall_sign") ||
                          n == "wall_banner" || n.ends_with("lightning_rod") || isSkull(n) || n == "frame" ||
                          n == "glow_frame" || (n == "end_rod" && *fd < 2);
    // 指向点的方块：横着的末地烛（基岩版存的是反的）、漏斗（朝点的方块出货；点上下两面都朝下）。
    if (attached) r.faces = bit(*fd);
    else if (n == "end_rod") r.faces = bit(oppositeFace(*fd));
    else if (n == "hopper") r.faces = *fd < 2 ? bit(0) | bit(1) : bit(oppositeFace(*fd));
    // 挂着的告示牌靠在旁边的方块上，牌面和它垂直：朝南北的挂在东西两边，朝东西的挂在南北两边
    if (n.ends_with("hanging_sign")) r.faces = *fd < 2 ? kSides : *fd < 4 ? bit(4) | bit(5) : bit(2) | bit(3);
  }
  if (n.ends_with("hanging_sign") && numState(want, "hanging").value_or(0)) r.faces = bit(0);
  if (want.turn >= 0 && want.turn < 6 && n.ends_with("shulker_box")) r.faces = bit(want.turn); // 盖子朝点的那一面
  if (const auto *bf = strState(want, "minecraft:block_face")) // 紫水晶芽、冰晶：朝外的方向就是点的面
    if (const int f = faceByName(*bf); f >= 0) r.faces = bit(f);
  if (n == "fire" || n == "soul_fire") r.faces = bit(1);
  // 藤蔓、荧光地衣这些：每一位是贴着的一边，点那边的方块朝着这格的面
  auto sides = [&](std::string_view key, std::initializer_list<int> faces) {
    const auto v = numState(want, key);
    if (!v) return;
    std::uint8_t all = 0;
    int k = 0;
    for (const int f : faces)
      if (*v >> k++ & 1) all |= bit(f);
    if (all) r.faces = all;
  };
  sides("vine_direction_bits", {2, 5, 3, 4});             // 南、西、北、东
  sides("multi_face_direction_bits", {1, 0, 2, 5, 3, 4}); // 下、上、南、西、北、东
  if (const auto *l = strState(want, "lever_direction")) {
    if (l->starts_with("up")) r.faces = bit(1);
    else if (l->starts_with("down")) r.faces = bit(0);
    else if (const int f = faceByName(*l); f >= 0) r.faces = bit(f);
  }
  if (n.ends_with("standing_sign") || n == "standing_banner") r.faces = bit(1);
  // 门：基岩版只能点下面方块的顶放（DoorItem 点别的面不放）
  if (isDoorName(n)) r.faces = bit(1);
  // 贴在旁边方块上的，direction（0..3）按种类各有各的顺序：点旁边那个方块的哪一面
  auto turned = [&](std::string_view key, std::array<int, 4> face) {
    if (const auto dir = numState(want, key); dir && *dir >= 0 && *dir <= 3) r.faces = bit(face[std::size_t(*dir)]);
  };
  if (n == "tripwire_hook") turned("direction", {3, 4, 2, 5});
  if (n == "cocoa") turned("direction", {2, 5, 3, 4});
  if (n.ends_with("_coral_wall_fan")) turned("coral_direction", {4, 5, 2, 3});
  if (n == "bell" || n == "grindstone")
    if (const auto *a = strState(want, "attachment")) {
      r.faces = *a == "standing" ? bit(1) : *a == "hanging" ? bit(0) : kSides;
      if (r.faces == kSides) turned("direction", {3, 4, 2, 5});
    }
  // 下面、上面哪边有方块也有关系，chooseClick 知道了再放宽
  if (standsOrHangs(n)) r.faces = numState(want, "hanging").value_or(0) ? bit(0) : bit(1);
  if (n.ends_with("_coral_fan")) r.faces = bit(1);
  if (hangsOnly(n) && n.starts_with("cave_vines")) r.faces = bit(0);
  if (isPlanted(n) || n == "conduit") r.faces = bit(1);
  return r;
}

Fit fitOf(const BlockSpec &want) {
  constexpr std::uint8_t kFloor = bit(1), kCeiling = bit(0);
  const auto n = shortOf(want.name);
  // 只能点下面方块的顶：火、种下去的（对着空气点不行），门、潮涌核心（可以点这格本身）
  if (n == "fire" || n == "soul_fire" || isPlanted(n)) return {kFloor, kFloor, 0};
  if (isDoorName(n)) return {kFloor, needsFloor(want) ? kFloor : std::uint8_t(0), kFloor};
  if (n == "conduit") return {kFloor, kFloor, kFloor};
  if (n == "waterlily" || n == "frog_spawn") return {0x3f, kFloor, 0}; // 浮在水上：点水面（clickAmong 把下面的水当作有东西）
  if (hangsOnly(n)) return n.starts_with("cave_vines") ? Fit{kCeiling, kCeiling, 0} : Fit{0x3f, kCeiling, kCeiling};
  if (standsOrHangs(n)) // 没有另一边的方块也能先放再改，不过改好了没东西挂着，一碰就掉：一样不放
    return numState(want, "hanging").value_or(0) ? Fit{0x3f, kCeiling, kCeiling} : Fit{0x3f, kFloor, kFloor};
  if (n == "ladder" || n == "cocoa" || n == "tripwire_hook" || n == "vine") return {kSides, 0, 0};
  // 立着的和贴墙的是两种方块：点错面出来的是另一种，改不过来
  if (n.ends_with("standing_sign") || n == "standing_banner") return {kFloor, kFloor, 0};
  if (n.ends_with("hanging_sign")) return {std::uint8_t(0x3f & ~kFloor), 0, 0};
  if (n.ends_with("wall_sign") || n == "wall_banner" || n.ends_with("_coral_wall_fan")) return {kSides, 0, 0};
  if (n.ends_with("_coral_fan")) return {kFloor, kFloor, kFloor};
  if (isSkull(n)) return {std::uint8_t(0x3f & ~kCeiling), 0, 0};
  if (isTorch(n)) return {std::uint8_t(0x3f & ~kCeiling), 0, kFloor};
  if (n.ends_with("button") || n == "lever" || n == "frame" || n == "glow_frame" || n == "bell" ||
      want.states.count("minecraft:block_face"))
    return {0x3f, 0, kFloor};
  if (needsFloor(want) || fallsDown(n)) return {0x3f, kFloor, kFloor}; // 沙子放得上，不过马上就掉走了
  return {};
}

bool turnsLater(const BlockSpec &want, bool creative) {
  return creative || want.turn < 0 || !shortOf(want.name).ends_with("shulker_box");
}

bool isInteractive(std::string_view name) {
  static constexpr std::array<std::string_view, 37> kParts = {
      "chest",          "barrel",          "shulker_box",     "furnace",       "smoker",
      "crafting_table", "door",            "fence_gate",      "button",        "lever",
      "hopper",         "dispenser",       "dropper",         "anvil",         "enchanting_table",
      "brewing_stand",  "beacon",          "repeater",        "comparator",    "noteblock",
      "jukebox",        "loom",            "cartography_table", "grindstone",  "smithing_table",
      "lectern",        "cake",            "daylight_detector", "crafter",     "respawn_anchor",
      "chiseled_bookshelf", "decorated_pot", "command_block", "structure_block", "dragon_egg",
      "sign",           "copper_golem_statue"};
  // 名字短的、和别的方块名字有重叠的：整个名字对上才算
  static constexpr std::array<std::string_view, 17> kNames = {
      "bed",        "straw_bed", "bell",      "stonecutter_block", "frame",    "glow_frame",
      "flower_pot", "cauldron",  "composter", "vault",             "jigsaw",   "chalkboard",
      "lab_table",  "compound_creator", "element_constructor", "material_reducer", "disc_press"};
  const auto n = shortOf(name);
  for (auto p : kParts)
    if (n.find(p) != std::string_view::npos) return true;
  for (auto k : kNames)
    if (n == k) return true;
  return n.ends_with("campfire") || n.ends_with("_shelf") || n.ends_with("_with_berries"); // 洞穴藤蔓上的发光浆果：摘下来
}

bool composts(std::string_view item) {
  const auto n = shortOf(item);
  if (n.find("leaves") != std::string_view::npos || n.ends_with("_sapling") || n.ends_with("_tulip") ||
      n.ends_with("eyeblossom") || n.find("dripleaf") != std::string_view::npos || n.find("moss") != std::string_view::npos ||
      n.ends_with("_wart_block") || n.ends_with("_mushroom_block") || n.ends_with("_seeds"))
    return n.find("mossy") == std::string_view::npos; // 苔石
  static constexpr std::array<std::string_view, 69> kNames = {
      "mangrove_propagule", "seagrass",       "grass_block",      "kelp",           "dried_kelp_block",   "short_grass",
      "fern",               "cactus",         "vine",             "weeping_vines",  "twisting_vines",     "sugar_cane",
      "nether_sprouts",     "sea_pickle",     "waterlily",        "pumpkin",        "carved_pumpkin",     "melon_block",
      "red_mushroom",       "brown_mushroom", "mushroom_stem",    "crimson_fungus", "warped_fungus",      "nether_wart",
      "cocoa_beans",        "poppy",          "blue_orchid",      "allium",         "azure_bluet",        "oxeye_daisy",
      "cornflower",         "dandelion",      "lily_of_the_valley", "wither_rose",  "crimson_roots",      "warped_roots",
      "hanging_roots",      "mangrove_roots", "sunflower",        "lilac",          "rose_bush",          "peony",
      "tall_grass",         "large_fern",     "carrot",           "potato",         "wheat",              "beetroot",
      "shroomlight",        "hay_block",      "cake",             "azalea",         "flowering_azalea",   "spore_blossom",
      "glow_lichen",        "glow_berries",   "sweet_berries",    "pink_petals",    "wildflowers",        "leaf_litter",
      "pitcher_plant",      "pitcher_pod",    "torchflower",      "bush",           "firefly_bush",       "cactus_flower",
      "short_dry_grass",    "tall_dry_grass", "straw_bed"};
  return std::find(kNames.begin(), kNames.end(), n) != kNames.end();
}

Reacts reactsTo(const WorldBlock &b, int face, std::string_view held) {
  if (!b) return Reacts::No;
  const auto n = shortOf(*b), h = shortOf(held);
  const auto num = [&](std::string_view key) -> std::optional<std::int32_t> { // 状态不知道、没有这一项的空
    const auto it = b.states ? b.states->find(std::string(key)) : StateMap::const_iterator{};
    const auto *v = !b.states || it == b.states->end() ? nullptr : std::get_if<std::int32_t>(&it->second);
    return v ? std::optional(*v) : std::nullopt;
  };
  const auto text = [&](std::string_view key) -> std::string_view {
    const auto it = b.states ? b.states->find(std::string(key)) : StateMap::const_iterator{};
    const auto *v = !b.states || it == b.states->end() ? nullptr : std::get_if<std::string>(&it->second);
    return v ? std::string_view(*v) : std::string_view{};
  };
  // 点着的蜡烛：点一下熄灭；长好的浆果丛：摘果子
  if (n.ends_with("candle")) return num("lit").value_or(0) ? Reacts::Yes : Reacts::No;
  if (n == "sweet_berry_bush") return num("growth").value_or(0) >= 2 ? Reacts::Yes : Reacts::No;
  if (!isInteractive(*b) || n == "iron_door" || n == "iron_trapdoor") return Reacts::No;
  if (n.ends_with("_shelf")) {
    const auto front = text("minecraft:cardinal_direction");
    return front.empty() || faceByName(front) == face ? Reacts::Yes : Reacts::No;
  }
  if (n == "chiseled_bookshelf") {
    constexpr int kFront[4] = {3, 4, 2, 5};
    const auto dir = num("direction");
    return !dir || *dir < 0 || *dir > 3 || kFront[*dir] == face ? Reacts::Yes : Reacts::No;
  }
  const bool places = h.empty() || isBlockItem(held); // 空手，或者放得出方块的（水桶、岩浆桶也是）
  const bool bucket = h.find("bucket") != std::string_view::npos;
  if (n == "cauldron") // 桶、瓶子、皮革……；方块里是能洗掉颜色的潜影盒、旗帜
    return places && !bucket && !h.ends_with("shulker_box") && !h.ends_with("banner") ? Reacts::No : Reacts::Yes;
  if (n.ends_with("campfire")) return places && !bucket && h != "kelp" && h != "potato" ? Reacts::No : Reacts::Yes;
  if (n == "composter") {
    const auto level = num("composter_fill_level");
    if (!places || (level && *level >= 8) || (!h.empty() && composts(held))) return Reacts::Yes;
    return level ? Reacts::No : Reacts::Maybe;
  }
  if (n == "respawn_anchor") {
    const auto charge = num("respawn_anchor_charge");
    if (!places || (charge && *charge > 0) || h == "glowstone") return Reacts::Yes;
    return charge ? Reacts::No : Reacts::Maybe;
  }
  if (n == "vault") { // 空手没反应；没在等钥匙的也没反应
    const auto state = text("vault_state");
    return h.empty() || !(state.empty() || state == "active") ? Reacts::No : Reacts::Yes;
  }
  if (n == "lectern" || n == "jukebox" || n.ends_with("cake")) return !h.empty() && isBlockItem(held) ? Reacts::Maybe : Reacts::Yes;
  return Reacts::Yes;
}

bool sneakClickable(std::string_view name) {
  if (!isInteractive(name)) return false;
  const auto n = shortOf(name);
  for (std::string_view keep : {"door", "fence_gate", "button", "lever", "flower_pot", "composter", "cauldron",
                                "campfire", "decorated_pot", "frame", "chiseled_bookshelf", "_shelf", "cake",
                                "respawn_anchor", "vault", "lectern", "jukebox"})
    if (n.find(keep) != std::string_view::npos) return false;
  return true;
}

/** 床头在床脚的哪一边（面号 2..5；两半的状态里写的一样），不是床 -1。 */
static int headSide(const BlockSpec &bed) {
  if (shortOf(bed.name) != "bed") return -1;
  const auto dir = numState(bed, "direction"); // 0 南、1 西、2 北、3 东
  constexpr int kFace[4] = {3, 4, 2, 5};
  return dir && *dir >= 0 && *dir <= 3 ? kFace[*dir] : -1;
}

int bedFacing(const BlockSpec &want) { return numState(want, "head_piece_bit").value_or(0) ? -1 : headSide(want); }

namespace {

/** 面朝 q（0 南、1 西、2 北、3 东）那一边，左右各 45°。 */
constexpr std::uint32_t quarter(int q) { return std::rotl(std::uint32_t(0xff), (q & 3) * 8 - 4); }
/** 十六个方向里的第 k 个（从正南顺时针），左右各 11.25°。 */
constexpr std::uint32_t sixteenth(int k) { return std::rotl(std::uint32_t(3), (k & 15) * 2 - 1); }
int quarterOf(std::string_view side) { return side == "south" ? 0 : side == "west" ? 1 : side == "north" ? 2 : side == "east" ? 3 : -1; }

} // namespace

Look lookFor(const BlockSpec &want) {
  Look l;
  const auto n = shortOf(want.name);
  const auto way = [&](int q) { l.yaws = quarter(q); };
  // 朝上、朝下的也有：人（离它一格半以内）整个在它底面以上就是上，以下就是下
  const bool six = n == "piston" || n == "sticky_piston" || n == "observer" || n == "barrel" || n == "dispenser" ||
                   n == "dropper" || n == "crafter" || n == "jigsaw" || n.ends_with("command_block");
  const bool hanging = numState(want, "hanging").value_or(0), attached = numState(want, "attached_bit").value_or(0);
  if (const auto fd = numState(want, "facing_direction"); fd && *fd >= 0 && *fd <= 5) {
    constexpr int kQuarter[6] = {-1, -1, 2, 0, 1, 3};
    if (*fd < 2) {
      if (six) l.level = *fd ? 1 : -1;
    } else if (six || n.ends_with("glazed_terracotta") || (n.ends_with("hanging_sign") && hanging && !attached)) {
      if (six) l.level = 0;
      way(kQuarter[*fd] + (n.ends_with("piston") ? 0 : 2)); // 活塞存的是反的
    }
  }
  if (const auto *side = strState(want, "minecraft:facing_direction"); side && six) { // 侦测器：脸朝着人面朝的那边
    if (const int q = quarterOf(*side); q >= 0) way(q), l.level = 0;
    else l.level = *side == "down" ? 1 : -1;
  }
  if (const auto *o = strState(want, "orientation"); o && n == "crafter") { // north_up、up_north、down_north……
    const auto cut = o->find('_');
    const auto a = o->substr(0, cut), b = cut == std::string::npos ? std::string() : o->substr(cut + 1);
    l.level = a == "up" ? 1 : a == "down" ? -1 : 0;
    if (const int q = std::max(quarterOf(a), quarterOf(b)); q >= 0) way(q + 2);
  }
  if (const auto *side = strState(want, "minecraft:cardinal_direction"))
    if (const int q = quarterOf(*side); q >= 0) {
      const bool ahead = n.ends_with("campfire") || n == "calibrated_sculk_sensor" || n == "disc_press"; // 和人面朝的一样
      way(isDoorName(n) ? q + 3 : n.ends_with("anvil") ? q + 1 : ahead ? q : q + 2); // 别的都朝着人
    }
  if (const auto w = numState(want, "weirdo_direction"); w && *w >= 0 && *w <= 3) {
    constexpr int kStairs[4] = {3, 1, 0, 2};
    way(kStairs[*w]);
  }
  if (const auto dir = numState(want, "direction"); dir && *dir >= 0 && *dir <= 3) {
    constexpr int kTrapdoor[4] = {1, 3, 2, 0};
    const auto *a = strState(want, "attachment"); // 钟、砂轮：贴着墙的看点的是哪一面
    if (n.ends_with("trapdoor")) way(kTrapdoor[*dir]);
    else if (n == "lab_table" || n == "compound_creator" || n == "element_constructor" || n == "material_reducer") way(*dir);
    else if (n == "bee_nest" || n == "beehive" || n == "chiseled_bookshelf" || n == "decorated_pot" || n == "loom" ||
             (a && (*a == "standing" || *a == "hanging")))
      way(*dir + 2);
  }
  if (const auto g = numState(want, "ground_sign_direction"); g && (n.starts_with("standing") || n.ends_with("standing_sign") || attached))
    l.yaws = sixteenth(*g + 8);
  if (const auto *lever = strState(want, "lever_direction")) {
    if (lever->ends_with("north_south")) l.yaws = quarter(0) | quarter(2);
    else if (lever->ends_with("east_west")) l.yaws = quarter(1) | quarter(3);
  }
  if (const auto turns = turnsThatCount(want); turns == Turns::Half) l.yaws |= std::rotl(l.yaws, 16); // 转半圈还是一样：铁砧、关着的栅栏门
  else if (turns == Turns::None) l.yaws = ~std::uint32_t(0);
  return l;
}

namespace {

int yawBit(float yaw) { return int(std::floor(double(yaw) / 11.25)) & 31; }
bool yawRight(const Look &l, float yaw) { // 离分界太近的不算：服务器上收到的朝向可能晚一刻
  for (const float off : {-2.0f, 0.0f, 2.0f})
    if (!(l.yaws >> yawBit(yaw + off) & 1)) return false;
  return true;
}
int levelAt(const Stance &s, const Vec3i &t, float within) {
  const float dx = (s.box[0] + s.box[3]) / 2 - float(t.x) - 0.5f, dz = (s.box[2] + s.box[5]) / 2 - float(t.z) - 0.5f;
  if (std::fabs(dx) >= within || std::fabs(dz) >= within) return 0;
  return s.box[1] > float(t.y) ? 1 : s.box[4] < float(t.y) ? -1 : 0;
}
bool levelRight(const Look &l, const Stance &s, const Vec3i &t) {
  return l.level == Look::kAnyLevel || (levelAt(s, t, 1.45f) == l.level && levelAt(s, t, 1.55f) == l.level);
}

} // namespace

bool looksRight(const Look &l, const Stance &s, const Vec3i &t) {
  return !s.known || (levelRight(l, s, t) && yawRight(l, s.yaw));
}

std::string standHint(const Look &l, const Stance &s, const Vec3i &t) {
  std::string out;
  if (!yawRight(l, s.yaw)) {
    static constexpr std::array<const char *, 16> kWays = {"南", "南偏西", "西南", "西偏南", "西", "西偏北", "西北", "北偏西",
                                                           "北", "北偏东", "东北", "东偏北", "东", "东偏南", "东南", "南偏东"};
    static constexpr std::array<const char *, 4> kSides = {"南", "西", "北", "东"};
    std::string ways;
    for (int q = 0; q < 4; q++)
      if ((l.yaws & quarter(q)) == quarter(q)) ways += (ways.empty() ? "" : "或") + std::string(kSides[std::size_t(q)]);
    for (int k = 0; k < 16 && ways.empty(); k++)
      if (l.yaws == sixteenth(k)) ways = kWays[std::size_t(k)];
    out = "面朝" + ways;
  }
  if (!levelRight(l, s, t)) {
    if (!out.empty()) out += "，";
    out += l.level > 0 ? "站到它上面（离它一格以内）" : l.level < 0 ? "从它下面（离它一格以内）" : "离它两格远（太近会朝上、朝下）";
  }
  return out;
}

bool usedOnBlocks(std::string_view item) {
  const auto n = shortOf(item);
  for (const std::string_view end : {"_hoe", "_shovel", "_axe", "_pickaxe", "_sword", "_spear", "_dye", "_spawn_egg", "_helmet",
                                     "_chestplate", "_leggings", "_boots", "_apple", "_stew", "_soup", "_potion", "_compass", "bundle"})
    if (n.ends_with(end)) return true;
  if (n.starts_with("cooked_")) return true;
  static constexpr std::array<std::string_view, 71> kNames = {
      "shears", "flint_and_steel", "fire_charge", "bone_meal", "brush", "honeycomb", "ink_sac", "glow_ink_sac", "bucket",
      "glass_bottle", "potion", "ender_eye", "lead", "name_tag", "trident", "mace", "writable_book", "written_book", "compass",
      "empty_map", "filled_map", "stick", "debug_stick", "clock", "bow", "crossbow", "shield", "elytra", "fishing_rod", "spyglass",
      "goat_horn", "totem_of_undying", "carrot_on_a_stick", "warped_fungus_on_a_stick", "saddle",
      // 扔的、放的
      "firework_rocket", "ender_pearl", "snowball", "egg", "blue_egg", "brown_egg", "wind_charge", "experience_bottle",
      // 吃的、喝的（胡萝卜、马铃薯、浆果、海带这些种得下去的不算）
      "apple", "bread", "cookie", "beef", "porkchop", "chicken", "mutton", "rabbit", "cod", "salmon", "tropical_fish", "pufferfish",
      "baked_potato", "poisonous_potato", "golden_carrot", "melon_slice", "pumpkin_pie", "beetroot", "spider_eye", "rotten_flesh",
      "chorus_fruit", "dried_kelp", "honey_bottle", "ominous_bottle", "milk_bucket", "trial_key", "ominous_trial_key", "book"};
  return std::find(kNames.begin(), kNames.end(), n) != kNames.end();
}

bool attaches(const BlockSpec &want) {
  const auto n = shortOf(want.name);
  if (isTorch(n) || n.ends_with("button") || n == "lever" || n == "ladder" || n == "tripwire_hook" ||
      n.ends_with("wall_sign") || n == "wall_banner" || n.ends_with("amethyst_bud") || n == "amethyst_cluster" ||
      n == "ice_crystal" || n == "cocoa" || n == "frame" || n == "glow_frame" || n.ends_with("_coral_wall_fan") ||
      n == "end_rod" || n.ends_with("lightning_rod") || sidesKey(n))
    return true;
  // 看状态的（canSupport、sightOf 只知道名字，不到这里）：挂着的告示牌、吊着的灯笼和石锥、贴墙和吊着的钟
  if (n.ends_with("hanging_sign")) return want.states.count("hanging") > 0;
  if (standsOrHangs(n)) return numState(want, "hanging").value_or(0) != 0;
  const auto *a = n == "bell" ? strState(want, "attachment") : nullptr;
  return a && *a != "standing";
}

namespace {

/** 立在地上的小东西（铁轨、地毯、花草、灯笼、珊瑚……）：要站在方块上，准星从旁边看得过去，也不拿来贴着放。 */
bool smallOnFloor(const BlockSpec &want) {
  const auto n = shortOf(want.name);
  if (isRail(n) || n == "redstone_wire" || n.ends_with("repeater") || n.ends_with("comparator") ||
      n.ends_with("carpet") || n.ends_with("pressure_plate") || n.ends_with("standing_sign") ||
      n == "standing_banner" || n.ends_with("candle") || n.ends_with("cake") || n == "snow_layer" ||
      n == "flower_pot" || n == "sea_pickle" || n.ends_with("sapling") || n.ends_with("_tulip") ||
      n == "cactus" || n == "reeds" || n == "sugar_cane" || n == "kelp" || n == "seagrass" || isPlanted(n) ||
      n.ends_with("_coral") || n.ends_with("_coral_fan"))
    return true;
  if (n.ends_with("_door")) return !numState(want, "upper_block_bit").value_or(0); // 下半
  if (standsOrHangs(n) || n == "mangrove_propagule") return !numState(want, "hanging").value_or(0);
  static constexpr std::array<std::string_view, 49> kSmall = {
      "dandelion", "poppy", "blue_orchid", "allium", "azure_bluet", "oxeye_daisy", "cornflower",
      "lily_of_the_valley", "wither_rose", "torchflower", "closed_eyeblossom", "open_eyeblossom", "red_flower",
      "yellow_flower", "golden_dandelion", "short_grass", "tallgrass", "fern", "deadbush", "short_dry_grass",
      "tall_dry_grass", "bush", "firefly_bush", "brown_mushroom", "red_mushroom", "crimson_fungus", "warped_fungus",
      "crimson_roots", "warped_roots", "nether_sprouts", "double_plant", "tall_grass", "large_fern", "pink_petals",
      "wildflowers", "leaf_litter", "sunflower", "lilac", "rose_bush", "peony", "pitcher_plant",
      "small_dripleaf_block", "cactus_flower", "twisting_vines", "turtle_egg", "conduit", "bamboo", "azalea",
      "flowering_azalea"};
  for (auto k : kSmall)
    if (n == k) return true;
  return false;
}

} // namespace

bool canSupport(std::string_view name) {
  if (isReplaceable(name)) return false;
  const auto n = shortOf(name);
  BlockSpec b;
  b.name = std::string(name);
  if (smallOnFloor(b) || attaches(b) || isSkull(n) || hangsOnly(n) || standsOrHangs(n) || n.ends_with("door") ||
      n.ends_with("_sign") || n.ends_with("banner"))
    return false;
  static constexpr std::array<std::string_view, 13> kNot = {
      "vine",       "web",          "fire",      "soul_fire", "piston_arm_collision", "sticky_piston_arm_collision",
      "moving_block", "portal",     "end_portal", "end_gateway", "waterlily",         "frog_spawn",
      "chorus_plant"};
  for (auto k : kNot)
    if (n == k) return false;
  return true;
}

bool needsFloor(const BlockSpec &want) {
  if (smallOnFloor(want)) return true;
  // 一整格的里面，下面没有方块也放不下的：珊瑚块、床、大垂滴叶
  const auto n = shortOf(want.name);
  return n.ends_with("_coral_block") || n == "bed" || n == "straw_bed" || n == "big_dripleaf";
}

namespace {

/** 点这一面放下去，方向（贴哪面、轴、上下半）和投影一样。 */
bool faceAllowed(const Rule &r, int f) {
  if (!(r.faces >> f & 1)) return false;
  if (r.half == Half::Top && f == 1) return false;    // 点下面方块的顶 = 下半
  if (r.half == Half::Bottom && f == 0) return false; // 点上面方块的底 = 上半
  return true;
}

} // namespace

std::string sideHint(const BlockSpec &want) {
  static constexpr std::array<const char *, 6> kBeside = {"上面", "下面", "南边", "北边", "东边", "西边"}; // 点第 f 面：贴着的在反面
  const Rule r = ruleFor(want);
  const bool around = faceAllowed(r, 2) && faceAllowed(r, 3) && faceAllowed(r, 4) && faceAllowed(r, 5);
  std::vector<std::string> sides;
  for (int f = 0; f < (around ? 2 : 6); f++)
    if (faceAllowed(r, f)) sides.emplace_back(kBeside[std::size_t(f)]);
  if (around) sides.emplace_back("旁边");
  std::string out;
  for (std::size_t i = 0; i < sides.size(); i++) out += (i == 0 ? "" : i + 1 == sides.size() ? "或" : "、") + sides[i];
  return out;
}

std::optional<Click> chooseClick(const BlockSpec &want, const Vec3i &target,
                                 const std::function<bool(int, int, int)> &canClick, int preferFace,
                                 bool allowAir, const std::function<bool(int, int, int)> &hasBlock) {
  Rule r = ruleFor(want);
  const Fit fit = fitOf(want);
  // 点 f 面时被点的是哪格
  auto behind = [&](int f) { return Vec3i{target.x - kFaceDir[f][0], target.y - kFaceDir[f][1], target.z - kFaceDir[f][2]}; };
  // faces 里有一面后面有方块（没给 hasBlock 时不知道，当作有）
  auto leans = [&](std::uint8_t faces) {
    for (int f = 0; f < 6; f++)
      if (const auto s = behind(f); (faces >> f & 1) && (!hasBlock || hasBlock(s.x, s.y, s.z))) return true;
    return false;
  };
  if (fit.needs && !leans(fit.needs)) return std::nullopt; // 点哪里游戏都不放
  if (hasBlock && standsOrHangs(shortOf(want.name))) {
    // 灯笼这类：下面有方块时，只有点上面那块的底面才吊着，点别处都立着；下面没有时点哪面都吊着
    if (!numState(want, "hanging").value_or(0)) r.faces = 0x3f & ~bit(0);
    else if (!leans(bit(1))) r.faces = 0x3f;
  }
  auto allowed = [&](int f) { return faceAllowed(r, f); };
  int order[7], n = 0;
  if (preferFace >= 0 && preferFace < 6) order[n++] = preferFace;
  for (int f : {1, 2, 3, 4, 5, 0})
    if (f != preferFace) order[n++] = f;
  for (const bool strict : {true, false}) {
    for (int i = 0; i < n; i++) {
      const int f = order[i];
      if (!(fit.faces >> f & 1) || (strict && !allowed(f))) continue;
      const Vec3i s = behind(f);
      if (!canClick(s.x, s.y, s.z)) continue;
      Click c;
      c.support = s;
      c.face = f;
      c.exact = allowed(f);
      const int base[3] = {s.x, s.y, s.z};
      for (int k = 0; k < 3; k++) c.hit[k] = float(base[k]) + 0.5f + 0.5f * float(kFaceDir[f][k]);
      if (f >= 2) c.hit[1] = float(s.y) + (r.half == Half::Top ? 0.75f : r.half == Half::Bottom ? 0.25f : 0.5f);
      return c;
    }
  }
  if (allowAir && fit.air && (fit.air == Fit::kAlways || leans(fit.air))) {
    // 游戏（BlockItem::calculatePlacePos）发现被点的格子能被替换（空气）时，就放在这一格，面当作顶面。
    Click c;
    c.support = target;
    c.face = 1;
    c.air = true;
    c.exact = allowed(1);
    c.hit[0] = float(target.x) + 0.5f;
    c.hit[1] = float(target.y) + 1.0f;
    c.hit[2] = float(target.z) + 0.5f;
    return c;
  }
  return std::nullopt;
}

bool fallsDown(std::string_view name) {
  const auto n = shortOf(name);
  return n == "sand" || n == "red_sand" || n == "gravel" || n == "suspicious_sand" || n == "suspicious_gravel" ||
         n.ends_with("concrete_powder") || n.ends_with("anvil") || n == "dragon_egg";
}

namespace {

/** 一格连一格搭出去的：下面有东西，或者旁边有同一种（紫颂花靠紫颂植株）。别的方块空。 */
std::string_view spreadsFrom(std::string_view n) {
  return n == "scaffolding" ? n : n.starts_with("chorus_") ? std::string_view("chorus_plant") : std::string_view();
}

} // namespace

Leans leansOn(const BlockSpec &want, const Vec3i &at, const Asked &asked, bool floats) {
  const auto n = shortOf(want.name);
  if (fallsDown(n)) return {0, bit(1)};
  if (n == "end_rod" || n.ends_with("lightning_rod")) return {}; // 方向跟着点的面，不过悬空也站得住
  const auto beside = spreadsFrom(n);
  Leans l;
  if (attaches(want)) l.any = ruleFor(want).faces;
  else if (hangsOnly(n) || (n == "mangrove_propagule" && numState(want, "hanging").value_or(0))) l.any = bit(0);
  else if (!beside.empty()) l.any = bit(1) | kSides;
  else if (needsFloor(want) || n == "bell" || n == "fire" || n == "soul_fire") l.any = bit(1);
  // 斜着的铁轨还要靠着高的那一边：2 东、3 西、4 北、5 南
  if (const auto way = isRail(n) ? numState(want, "rail_direction") : std::nullopt; way && *way >= 2 && *way <= 5) {
    constexpr int kUphill[4] = {4, 5, 3, 2};
    l = {0, std::uint8_t(bit(1) | bit(kUphill[*way - 2]))};
  }
  // 手放的时候才要靠着，放好了悬空也不掉的；藤蔓可以挂在上面的藤蔓下，火可以烧在旁边的木头上：都只等投影里有的
  if (n == "conduit" || n == "bed" || n == "straw_bed" || n.ends_with("_coral_block") || n == "turtle_egg" || n == "flower_pot" ||
      n == "vine" || n == "fire" || (n.ends_with("hanging_sign") && !numState(want, "hanging").value_or(0)))
    floats = true;
  for (int f = 0; f < 6; f++) {
    if (!((l.any | l.all) >> f & 1)) continue;
    const auto *b = asked({at.x - kFaceDir[f][0], at.y - kFaceDir[f][1], at.z - kFaceDir[f][2]});
    const bool holds = b && !isReplaceable(b->name, &b->states);
    if (f == 1 || beside.empty() ? holds || !floats : holds && shortOf(b->name) == beside) continue;
    l.any &= std::uint8_t(~bit(f));
    l.all &= std::uint8_t(~bit(f));
  }
  return l;
}

bool isHeld(const Leans &l, const Vec3i &at, const std::function<bool(const Vec3i &)> &there) {
  bool any = !l.any;
  for (int f = 0; f < 6; f++) {
    if (!((l.any | l.all) >> f & 1)) continue;
    if (there({at.x - kFaceDir[f][0], at.y - kFaceDir[f][1], at.z - kFaceDir[f][2]})) any = true;
    else if (l.all >> f & 1) return false;
  }
  return any;
}

std::span<const Vec3i> waterCells(std::string_view name) {
  static constexpr Vec3i kOwn[] = {{0, 0, 0}}, kUnder[] = {{0, -1, 0}},
                         kBeside[] = {{1, -1, 0}, {-1, -1, 0}, {0, -1, 1}, {0, -1, -1}},
                         kTouching[] = {{0, 0, 0}, {0, 1, 0}, {0, -1, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
  const auto n = shortOf(name);
  if (n == "kelp" || n == "seagrass") return kOwn;
  if (n == "waterlily" || n == "frog_spawn") return kUnder;
  if (n == "reeds") return kBeside;
  if (n.find("_coral") != std::string_view::npos && !n.starts_with("dead_")) return kTouching; // 块、珊瑚、珊瑚扇一样
  return {};
}

int otherHalf(std::string_view name, const StateMap *states) {
  if (!states || !shortOf(name).ends_with("_door")) return 0;
  const auto it = states->find("upper_block_bit");
  return it != states->end() && it->second == StateValue(std::int32_t(1)) ? -1 : 1;
}

Sight sightOf(std::string_view name, const StateMap *states, const StateMap *other) {
  constexpr Sight kWhole{}, kNone{{0, 0, 0}, {16, 0, 16}};
  const auto n = shortOf(name);
  const auto num = [](const StateMap *from, const char *key) { // 不知道：-1
    if (!from) return -1;
    const auto it = from->find(key);
    const auto *v = it == from->end() ? nullptr : std::get_if<std::int32_t>(&it->second);
    return v ? int(*v) : -1;
  };
  const auto text = [](const StateMap *from, const char *key) -> std::string_view {
    if (!from) return {};
    const auto it = from->find(key);
    const auto *v = it == from->end() ? nullptr : std::get_if<std::string>(&it->second);
    return v ? std::string_view(*v) : std::string_view{};
  };
  const auto low = [](int h) { return Sight{{0, 0, 0}, {16, std::uint8_t(h), 16}}; };
  const auto panel = [&](int side) { // 贴着一面的薄板：2 北、3 南、4 西、5 东
    Sight s;
    if (side == 2 || side == 4) s.hi[side == 2 ? 2 : 0] = 3;
    if (side == 3 || side == 5) s.lo[side == 3 ? 2 : 0] = 13;
    return s;
  };
  if (const int open = openFace(n, states); open >= 0) return open == 1 ? low(8) : Sight{{0, 8, 0}, {16, 16, 16}}; // 单层半砖
  if (n == "snow_layer" && states) return low(2 * std::clamp(piecesOf(n, *states), 1, 8));
  if (isRail(n)) return low(num(states, "rail_direction") >= 2 && num(states, "rail_direction") <= 5 ? 8 : 1); // 上坡的高半格
  if (n.ends_with("repeater") || n.ends_with("comparator") || n == "waterlily") return low(2);
  if (n == "redstone_wire" || n.ends_with("carpet") || n.ends_with("pressure_plate")) return low(1);
  if (n.ends_with("trapdoor")) {
    const int open = num(states, "open_bit"), top = num(states, "upside_down_bit"), way = num(states, "direction");
    if (open == 1 && way >= 0) return panel(way == 0 ? 4 : way == 1 ? 5 : way); // 掀起来的：贴着一边
    return open != 0 || top < 0 ? kWhole : top ? Sight{{0, 13, 0}, {16, 16, 16}} : low(3);
  }
  if (const int half = otherHalf(name, states)) { // 门：一块薄板，开着时转到合页那边
    const StateMap *lower = half < 0 ? other : states, *upper = half < 0 ? states : other;
    const auto c = text(lower, "minecraft:cardinal_direction");
    const int way = c == "south" ? 0 : c == "west" ? 1 : c == "north" ? 2 : c == "east" ? 3 : num(lower, "direction");
    const int open = num(lower, "open_bit"), hinge = open == 1 ? num(upper, "door_hinge_bit") : 0;
    constexpr int kSide[4] = {4, 2, 5, 3};
    return way < 0 || open < 0 || hinge < 0 ? kWhole : panel(kSide[(way + (open ? (hinge ? 3 : 1) : 0)) & 3]);
  }
  if (n == "ladder") { // 贴着后面那块
    const int f = num(states, "facing_direction");
    return f >= 2 && f <= 5 ? panel(f ^ 1) : kWhole;
  }
  // 离边 in 的柱子，往接着的那几边伸到头
  const auto post = [](int in, int high, bool north, bool south, bool west, bool east) {
    const auto a = std::uint8_t(in), b = std::uint8_t(16 - in);
    return Sight{{west ? std::uint8_t(0) : a, 0, north ? std::uint8_t(0) : a}, {east ? std::uint8_t(16) : b, std::uint8_t(high), south ? std::uint8_t(16) : b}};
  };
  if (joinsSides(name) && states && states->count("minecraft:connection_north")) // 栅栏、玻璃板、铁栏杆：接到哪边写在状态里的版本
    return post(n.ends_with("fence") ? 6 : 7, 16, num(states, "minecraft:connection_north") == 1, num(states, "minecraft:connection_south") == 1,
                num(states, "minecraft:connection_west") == 1, num(states, "minecraft:connection_east") == 1);
  if (n.ends_with("_wall") && states && states->count("wall_post_bit")) {
    const auto north = text(states, "wall_connection_type_north"), south = text(states, "wall_connection_type_south"),
               west = text(states, "wall_connection_type_west"), east = text(states, "wall_connection_type_east");
    const auto joined = [](std::string_view t) { return t == "short" || t == "tall"; };
    const bool pole = num(states, "wall_post_bit") == 1;
    const bool ns = joined(north) && joined(south), we = joined(west) && joined(east);
    const bool strip = !pole && ((ns && !joined(west) && !joined(east)) || (we && !joined(north) && !joined(south))); // 中间没柱子的一条，细一点
    const bool tall = pole || north == "tall" || south == "tall" || west == "tall" || east == "tall";
    return post(strip ? 5 : 4, tall ? 16 : 13, joined(north), joined(south), joined(west), joined(east));
  }
  if (n.starts_with("daylight_detector")) return low(6);
  if (n.ends_with("sculk_sensor") || n.ends_with("cake")) return low(8);
  static constexpr std::pair<std::string_view, int> kLow[] = {
      {"bed", 9},       {"straw_bed", 4},        {"campfire", 7},         {"soul_campfire", 7}, {"stonecutter_block", 9},
      {"enchanting_table", 12}, {"end_portal_frame", 13}, {"lectern", 14}, {"heavy_core", 8},    {"sculk_shrieker", 8},
      {"dried_ghast", 10}, {"farmland", 15},      {"grass_path", 15}};
  for (const auto &[k, height] : kLow)
    if (n == k) return low(height);
  if (n == "cactus" || n.ends_with("azalea") || n.ends_with("_door")) return kWhole;
  BlockSpec b;
  b.name = std::string(name);
  if (attaches(b) || smallOnFloor(b) || isSkull(n) || hangsOnly(n)) return kNone;
  static constexpr std::array<std::string_view, 3> kSmall = {"trip_wire", "tripWire", "frog_spawn"};
  for (auto k : kSmall)
    if (n == k) return kNone;
  return n.ends_with("_sign") || n.ends_with("banner") || n == "chain" || n.ends_with("_chain") ? kNone : kWhole;
}

bool stopsSight(const Sight &s, const Vec3i &cell, const float *from, const float *dir, const Vec3i *hit) {
  if (!from || !dir || (hit && *hit == cell)) return true;
  if (s.none()) return false;
  if (s == Sight{}) return true;
  // 射线碰不碰得到这一块
  const double at[3] = {double(cell.x), double(cell.y), double(cell.z)};
  double in = 0, out = 1e9;
  for (int k = 0; k < 3; k++) {
    const double lo = at[k] + s.lo[k] / 16.0, hi = at[k] + s.hi[k] / 16.0;
    if (std::fabs(dir[k]) < 1e-6f) {
      if (from[k] < lo || from[k] > hi) return false;
      continue;
    }
    double a = (lo - from[k]) / dir[k], b = (hi - from[k]) / dir[k];
    if (a > b) std::swap(a, b);
    in = std::max(in, a);
    out = std::min(out, b);
  }
  return in <= out;
}

Need needAt(const BlockSpec &want, const WorldBlock &there, std::string_view held, bool creative) {
  if (!there || want.isAir() || want.isVoid() || !liquidFamily(want.name).empty()) return {};
  const auto w = shortOf(want.name), h = shortOf(*there);
  const auto mind = [&](const std::string &item) { return !item.empty() && (!isWild(want.name) || item == held); };
  static const StateMap kNone;
  if (there.states || h != w) // 同一种方块、不知道状态：当作放好了
    if (auto [item, left] = nextItemFor(want, *there, there.states ? *there.states : kNone, creative); left)
      return mind(item) ? Need{std::move(item), left, true} : Need{};
  if (h == w || !isReplaceable(*there, there.states)) return {};
  auto [item, n] = itemAtHandFor(want, creative, held);
  if (!mind(item)) return {};
  if (w.ends_with("candle_cake")) n++; // 放好蛋糕还要插蜡烛
  return {std::move(item), n, false};
}

namespace {

/** 射线停在这格（世界里是 there）。 */
bool stopsRay(const Query &q, const Vec3i &c, const WorldBlock &there, const WorldFn &world) {
  if (isReplaceable(*there, there.states)) return false;
  const bool aimed = q.dir[0] != 0 || q.dir[1] != 0 || q.dir[2] != 0; // 知道射线的方向
  const int half = otherHalf(*there, there.states);
  const WorldBlock other = half ? world(c.x, c.y + half, c.z) : WorldBlock{};
  return stopsSight(sightOf(*there, there.states, half && other && *other == *there ? other.states : nullptr), c,
                    aimed ? q.from : nullptr, aimed ? q.dir : nullptr, q.hitBlock ? &q.hit : nullptr);
}

/** 投影里这格的调色板序号，没有东西要放（放好了、外面、空气……）时 -1。 */
int neededAt(const Query &q, const std::vector<BlockSpec> &palette, const ExpectedFn &expected, const Vec3i &c,
             const WorldBlock &there) {
  const int i = expected(c.x, c.y, c.z);
  return i >= 0 && std::size_t(i) < palette.size() &&
                 !needAt(palette[std::size_t(i)], there, q.held, q.creative).item.empty()
             ? i
             : -1;
}

} // namespace

std::optional<Vec3i> secondHalf(const BlockSpec &want, const Vec3i &at) {
  if (const int head = bedFacing(want); head >= 0) return Vec3i{at.x + kFaceDir[head][0], at.y, at.z + kFaceDir[head][2]};
  return numState(want, "upper_block_bit") == 0 ? std::optional(Vec3i{at.x, at.y + 1, at.z}) : std::nullopt;
}

std::optional<Vec3i> firstHalf(const Vec3i &c, const std::vector<BlockSpec> &palette, const ExpectedFn &expected) {
  const auto at = [&](const Vec3i &p) -> const BlockSpec * {
    const int i = expected(p.x, p.y, p.z);
    return i >= 0 && std::size_t(i) < palette.size() ? &palette[std::size_t(i)] : nullptr;
  };
  const auto *b = at(c);
  if (!b) return std::nullopt;
  Vec3i first = c;
  if (numState(*b, "upper_block_bit").value_or(0)) {
    first.y--;
  } else if (const int head = headSide(*b); head >= 0 && numState(*b, "head_piece_bit").value_or(0)) {
    first.x -= kFaceDir[head][0], first.z -= kFaceDir[head][2];
  } else {
    return std::nullopt;
  }
  const auto *f = at(first);
  return f && f->name == b->name && secondHalf(*f, first) == c ? std::optional(first) : std::nullopt;
}

int findTarget(const Query &q, const std::vector<BlockSpec> &palette, const ExpectedFn &expected, const WorldFn &world,
               Vec3i &out) {
  const auto found = [&](const Vec3i &c, const WorldBlock &there) {
    if (q.skip && q.skip(c.x, c.y, c.z)) return -1;
    const int i = neededAt(q, palette, expected, c, there);
    if (i >= 0) out = c;
    return i;
  };
  for (const auto &c : q.ray) {
    const auto there = world(c.x, c.y, c.z);
    if (!there) break; // 没读到
    if (const int i = found(c, there); i >= 0) return i;
    if (isReplaceable(*there, there.states)) // 看着门的上半、床头：就是要放那扇门、那张床
      if (const auto half = firstHalf(c, palette, expected))
        if (const int i = found(*half, world(half->x, half->y, half->z)); i >= 0) return i;
    if (stopsRay(q, c, there, world)) break; // 射线停在真方块上
  }
  return -1;
}

namespace {

/** 点歪了：射线（到停在的真方块为止）旁边、中心离射线 tolerance 以内的空格子，近的在前。 */
std::vector<std::pair<Vec3i, int>> nearTargets(const Query &q, const std::vector<BlockSpec> &palette,
                                               const ExpectedFn &expected, const WorldFn &world) {
  struct Cand {
    double score;
    Vec3i cell;
    int palette;
  };
  std::vector<Cand> found;
  std::vector<Vec3i> seen;
  for (const auto &c : q.ray) {
    const auto on = world(c.x, c.y, c.z);
    if (!on || stopsRay(q, c, on, world)) break; // 射线停在这里
    for (int dx = -1; dx <= 1; dx++)
      for (int dy = -1; dy <= 1; dy++)
        for (int dz = -1; dz <= 1; dz++) {
          const Vec3i n{c.x + dx, c.y + dy, c.z + dz};
          if (std::find(seen.begin(), seen.end(), n) != seen.end()) continue;
          seen.push_back(n);
          const double vx = n.x + 0.5 - q.from[0], vy = n.y + 0.5 - q.from[1], vz = n.z + 0.5 - q.from[2];
          const double t = vx * q.dir[0] + vy * q.dir[1] + vz * q.dir[2];
          if (t < 1.0) continue; // 脚下、身边的：不算
          const double px = vx - t * q.dir[0], py = vy - t * q.dir[1], pz = vz - t * q.dir[2];
          const double off = std::sqrt(px * px + py * py + pz * pz);
          if (off > q.tolerance) continue;
          const auto there = world(n.x, n.y, n.z);
          const int i = there ? neededAt(q, palette, expected, n, there) : -1;
          if (i < 0) continue;
          found.push_back({off + t * 0.02, n, i}); // 离射线近的先；差不多时近的先
        }
  }
  std::sort(found.begin(), found.end(), [](const Cand &a, const Cand &b) { return a.score < b.score; });
  std::vector<std::pair<Vec3i, int>> out;
  for (const auto &f : found) out.emplace_back(f.cell, f.palette);
  return out;
}

/** 只把这几种方块当作一块一块加起来的看：加的时候点它自己。 */
bool stacksUp(std::string_view n) {
  return n.ends_with("candle") || n == "sea_pickle" || n == "turtle_egg" || n == "snow_layer" || n == "pink_petals" ||
         n == "wildflowers" || n == "leaf_litter";
}

/** 手上的 held 能不能放进要 want 的格子（item：那格要的物品）。耕地、土径可以先放泥土、草方块，再锄、再铲。 */
bool fits(std::string_view held, const BlockSpec &want, std::string_view item) {
  if (held == item) return true;
  const auto w = shortOf(want.name), h = shortOf(held);
  return (w == "farmland" || w == "grass_path") && (h == "dirt" || h == "grass_block" || h == w);
}

} // namespace

bool joins(const WorldBlock &there, std::string_view held, int face) {
  static const StateMap kNone;
  if (!there) return false;
  const auto n = shortOf(*there), h = shortOf(held);
  if (n == "cake") return h.ends_with("candle") && face >= 0;
  if (n != h) return false;
  if (const int open = openFace(n, there.states); open >= 0) return face < 0 || open == face;
  return stacksUp(n) && !(n == "snow_layer" && piecesOf(n, there.states ? *there.states : kNone) == 8);
}

namespace {

/** 拿着 item 点 block（箱子、漏斗……）不会打开它，放得上去：人蹲着，或者「站立不互动」当作蹲着。 */
bool sneaksOn(const Query &q, std::string_view item, std::string_view block) {
  if (q.sneaking) return !item.empty();
  return q.sneakClicks && sneakClickable(block) && item.find("bucket") == std::string_view::npos && isBlockItem(item);
}

} // namespace

Reacts opens(const Query &q, const WorldBlock &hit) {
  return hit && !sneaksOn(q, q.held, *hit) ? reactsTo(hit, q.hitFace, q.held) : Reacts::No;
}

bool tooFar(const Query &q, const Vec3i &c) {
  const double dx = double(c.x) - q.body[0], dy = double(c.y) - q.body[1], dz = double(c.z) - q.body[2];
  return q.range > 0 && dx * dx + dy * dy + dz * dz > double(q.range) * q.range;
}

namespace {

/** 一节接一节长的：拿着它点同一种的那一节朝外的面，就接在后面（海带、甘蔗、仙人掌、竹子往上，垂泪藤、洞穴藤蔓往下）。 */
bool growsOn(std::string_view want, std::string_view there, int face) {
  if (face == 0)
    return (want == there && (want == "weeping_vines" || want == "pale_hanging_moss")) ||
           (want.starts_with("cave_vines") && there.starts_with("cave_vines"));
  return face == 1 && ((want == there && (want == "kelp" || want == "reeds" || want == "cactus" || want == "twisting_vines")) ||
                       (want == "bamboo" && (there == want || there == "bamboo_sapling")) ||
                       (want.starts_with("chorus_") && there == "chorus_plant"));
}

/** 这格水、岩浆多浅：0 是静止的一整格，8 以上是往下掉的；不知道的当 0，不是液体 -1。 */
int liquidDepth(const WorldBlock &b) {
  if (!b || liquidFamily(*b).empty()) return -1;
  if (!b.states) return 0;
  const auto it = b.states->find("liquid_depth");
  const auto *depth = it == b.states->end() ? nullptr : std::get_if<std::int32_t>(&it->second);
  return depth ? *depth : 0;
}

/** 静止的一格水；under：睡莲下面的（往下掉的水不算，海带长在里面可以）。照 1.26.66 自己的代码核对过。 */
bool stillWater(const WorldBlock &b, bool under) {
  if (!b || liquidFamily(*b) != "water" || shortOf(*b) == "bubble_column") return false;
  const int depth = liquidDepth(b);
  return depth == 0 || (!under && depth >= 8);
}

/** 脚手架、紫颂植物搭出去的（spreadsFrom）：下面有东西，或者旁边有同一种，不然放上去就掉了、断了。没读到的当作有。 */
bool spreadHolds(std::string_view name, const Vec3i &t, const WorldFn &world) {
  const auto from = spreadsFrom(name);
  if (from.empty()) return true;
  const auto under = world(t.x, t.y - 1, t.z);
  if (!under || !isReplaceable(*under, under.states)) return true;
  for (int f = 2; f < 6; f++) {
    const auto b = world(t.x + kFaceDir[f][0], t.y, t.z + kFaceDir[f][2]);
    if (!b || shortOf(*b) != from) continue;
    const auto it = b.states ? b.states->find("stability") : StateMap::const_iterator{};
    const auto *far = !b.states || it == b.states->end() ? nullptr : std::get_if<std::int32_t>(&it->second);
    if (!far || *far < 6) return true; // 脚手架离立着的那根最多六格
  }
  return false;
}

/** 海带、海草要长在水里，睡莲、青蛙卵要浮在水上：那里没有静止的水。下面是方块的（冰、带水的方块）看不出来，让游戏定。 */
bool tooDry(const BlockSpec &want, const Vec3i &t, const WorldFn &world) {
  const auto cells = waterCells(want.name);
  if (cells.size() != 1) return false; // 甘蔗、珊瑚：旁边带水的方块看不出来
  const bool under = cells[0].y < 0;
  const auto b = world(t.x + cells[0].x, t.y + cells[0].y, t.z + cells[0].z);
  return b && !stillWater(b, under) && !(under && !isReplaceable(*b, b.states));
}

/** settled：不点「刚放下、服务器那边可能已经改过」的（Query::early）。 */
std::optional<Click> clickAmong(const Query &q, const BlockSpec &want, const Vec3i &target, const WorldFn &world,
                                int preferFace, bool settled) {
  const auto there = world(target.x, target.y, target.z);
  const auto need = needAt(want, there, q.held, q.creative);
  const auto name = shortOf(want.name);
  if (need.item.empty() || tooDry(want, target, world) || !spreadHolds(name, target, world)) return std::nullopt;
  const bool floats = name == "waterlily" || name == "frog_spawn";
  auto avoided = [&](const Vec3i &c) { return tooFar(q, c) || std::find(q.avoid.begin(), q.avoid.end(), c) != q.avoid.end(); };
  // 单层半砖空着的那一面，拿着同样的半砖点会把它变成双层，放不到外面那格（上下半马上会被改过来的，改完的样子也算）
  auto merges = [&](int x, int y, int z, int face) {
    const auto open = [&](const WorldBlock &b) { return b && *b == need.item && openFace(shortOf(*b), b.states) == face; };
    return open(world(x, y, z)) || (q.turned && open(q.turned(x, y, z)));
  };
  auto canClick = [&](int x, int y, int z) {
    const auto b = world(x, y, z);
    int face = -1; // 点的是它朝着目标格的那一面
    for (int f = 0; f < 6; f++)
      if (x + kFaceDir[f][0] == target.x && y + kFaceDir[f][1] == target.y && z + kFaceDir[f][2] == target.z) face = f;
    if (!b) return false;
    const auto n = shortOf(*b);
    if (!canSupport(*b) && !growsOn(name, n, face) && !(floats && face == 1 && stillWater(b, true))) return false;
    if (name == "scaffolding" && n == name && face == 0) return false; // 点脚手架的底面，会加到那一摞的顶上去
    const auto used = [&](const WorldBlock &w) { return reactsTo(w, face, need.item) != Reacts::No; };
    if ((used(b) || (q.turned && used(q.turned(x, y, z)))) && !sneaksOn(q, need.item, *b)) return false;
    return !avoided({x, y, z}) && !(y < target.y && merges(x, y, z, 1)) && !(y > target.y && merges(x, y, z, 0)) &&
           !(settled && q.early({x, y, z}));
  };
  auto hasBlock = [&](int x, int y, int z) {
    const auto b = world(x, y, z);
    return b && (!isReplaceable(*b, b.states) || (floats && stillWater(b, true)));
  };
  std::optional<Click> c;
  if (const auto *key = sidesKey(shortOf(want.name))) { // 藤蔓、地衣：一次贴一边，只点还缺的那几边的墙
    auto rest = want;
    if (need.part && there.states)
      if (const auto have = there.states->find(*key); have != there.states->end())
        if (const auto *h = std::get_if<std::int32_t>(&have->second)) rest.states[*key] = numState(want, *key).value_or(0) & ~*h;
    c = chooseClick(rest, target, canClick, preferFace);
    if (c && !c->exact) c.reset();
  } else if (!need.part) {
    // 对着空气放：点过没留下的不再这样放；下面是一样的下半砖时会并进它里面。静止的水、岩浆里也行（点的是那格水），不过
    // 先点旁边的方块；流着的不行：两边看到的深浅常常不一样，服务器会退回。
    // 别人的服务器上旁边有方块能点时不这样放（有的反作弊不让）：宁可等一等
    const int depth = liquidDepth(there);
    const bool air = q.airPlace && !(settled && !q.canFix) && !avoided(target) && depth <= 0 &&
                     !merges(target.x, target.y - 1, target.z, 1);
    c = chooseClick(want, target, canClick, preferFace, air && depth < 0, hasBlock);
    if (air && depth == 0 && !(c && c->exact))
      if (const auto wet = chooseClick(want, target, canClick, preferFace, true, hasBlock); wet && (!c || wet->exact)) c = wet;
  } else if (!avoided(target)) { // 点这块自己
    c.emplace();
    c->support = target;
    c->onto = true;
    c->face = openFace(shortOf(*there), there.states) == 0 ? 0 : 1; // 上半砖点底面
    c->hit[0] = float(target.x) + 0.5f;
    c->hit[1] = float(target.y) + (shortOf(*there) == "snow_layer" && there.states ? float(piecesOf(*there, *there.states)) / 8 : 0.5f);
    c->hit[2] = float(target.z) + 0.5f;
  }
  if (c) c->rest = need.left - 1;
  return c;
}

} // namespace

std::optional<Click> clickInto(const Query &q, const BlockSpec &want, const Vec3i &target, const WorldFn &world,
                               int preferFace) {
  auto c = clickAmong(q, want, target, world, preferFace, bool(q.early));
  if (!q.early || (c && (c->exact || (q.canFix && turnsLater(want, q.creative))))) return c;
  auto soon = clickAmong(q, want, target, world, preferFace, false);
  if (!soon || (c && !soon->exact)) return c; // 等了也不会更好
  soon->early = !soon->air && !soon->onto && q.early(soon->support);
  return soon;
}

bool leansThere(const BlockSpec &want, const Vec3i &t, const WorldFn &world) {
  const Rule r = ruleFor(want);
  for (int f = 0; f < 6; f++) {
    if (!faceAllowed(r, f)) continue;
    const auto b = world(t.x - kFaceDir[f][0], t.y - kFaceDir[f][1], t.z - kFaceDir[f][2]);
    if (b && !isReplaceable(*b, b.states)) return true;
  }
  return false;
}

static std::string cellText(const Vec3i &c) {
  return "（" + std::to_string(c.x) + ", " + std::to_string(c.y) + ", " + std::to_string(c.z) + "）";
}

std::optional<Vec3i> halfFirst(const Query &q, const BlockSpec &want, const Vec3i &t, const std::vector<BlockSpec> &palette,
                               const ExpectedFn &expected, const WorldFn &world) {
  const Chest chest = chestOf(want);
  if (!chest || !q.half) return std::nullopt;
  const Vec3i d = chestRow(chest.front);
  const auto cell = [&](int k) { return Vec3i{t.x + d.x * k, t.y, t.z + d.z * k}; };
  const int first = chestFirst([&](int k) {
    const Vec3i c = cell(k);
    ChestSpot s;
    const auto there = world(c.x, c.y, c.z);
    const auto soon = q.turned ? q.turned(c.x, c.y, c.z) : WorldBlock{}; // 刚放下、方向马上会改对的
    const auto &now = soon ? soon : there;
    s.stands = now && now.states && chestOf(*now, *now.states) == chest;
    const int i = expected(c.x, c.y, c.z);
    if (i < 0 || std::size_t(i) >= palette.size() || chestOf(palette[std::size_t(i)]) != chest) return s;
    if (const auto h = q.half(c)) s.half = (h->x - c.x) * d.x + (h->z - c.z) * d.z;
    s.asked = !s.stands && there && neededAt(q, palette, expected, c, there) >= 0;
    return s;
  });
  if (!first) return std::nullopt;
  return cell(first);
}

Decision decide(const Query &q, const std::vector<BlockSpec> &palette, const ExpectedFn &expected,
                const WorldFn &world) {
  Decision d;
  auto at = [&](const Vec3i &c) -> int {
    const int i = expected(c.x, c.y, c.z);
    return i >= 0 && std::size_t(i) < palette.size() && !palette[std::size_t(i)].isVoid() ? i : -1;
  };
  auto beyond = [](const Vec3i &c, int f) { return Vec3i{c.x + kFaceDir[f][0], c.y + kFaceDir[f][1], c.z + kFaceDir[f][2]}; };
  auto towards = [&](const Vec3i &from, const Vec3i &to) { // from 的哪一面朝着挨着它的 to，不挨着 -1
    for (int f = 0; f < 6; f++)
      if (beyond(from, f) == to) return f;
    return -1;
  };
  auto block = [&](Why why) {
    d.action = Action::Block;
    d.why = why;
    return d;
  };
  // 水桶点在装得下水的方块上（台阶、栅栏……）：不管点哪一面、蹲不蹲，水都灌进它自己里面
  if (q.hitBlock && q.wet && shortOf(q.held) == "water_bucket") {
    const auto b = world(q.hit.x, q.hit.y, q.hit.z);
    if (b && !isReplaceable(*b, b.states) && (q.wet(q.hit) || holdsWater(*b))) {
      const int i = at(q.hit);
      if (i < 0 || q.wet(q.hit) || !q.protect || q.redirectOnly || liquidFamily(palette[std::size_t(i)].name) == "water") return d;
      d.target = q.hit;
      d.palette = i;
      return block(Why::Soaks);
    }
  }
  // 放不下时为什么：要站在方块上、吊在方块下的，下面、上面还没有方块；不然就是旁边没有能贴着放的
  auto noPlace = [&](const BlockSpec &w, const Vec3i &t) {
    if (tooDry(w, t, world)) {
      d.hint = waterCells(w.name)[0].y < 0 ? "它下面" : "这一格";
      return Why::Dry;
    }
    if (!spreadHolds(shortOf(w.name), t, world)) return Why::NoFloor;
    const Fit fit = fitOf(w);
    for (const int f : {1, 0}) {
      if (!(fit.needs >> f & 1)) continue;
      const Vec3i s = beyond(t, oppositeFace(f));
      if (const auto b = world(s.x, s.y, s.z); !b || isReplaceable(*b, b.states)) return f ? Why::NoFloor : Why::NoCeiling;
    }
    return Why::NoSupport;
  };
  auto fixable = [&](const BlockSpec &w) { return q.canFix && turnsLater(w, q.creative); };
  // 这格要贴着的、投影里还空着的那些格子，一个个交给 each（返回 true 就停）
  auto eachPending = [&](const BlockSpec &w, const Vec3i &t, auto &&each) {
    const Rule r = ruleFor(w);
    for (int f = 0; f < 6; f++) {
      if (!faceAllowed(r, f)) continue;
      const Vec3i s = beyond(t, oppositeFace(f));
      const auto there = world(s.x, s.y, s.z);
      const int i = there ? neededAt(q, palette, expected, s, there) : -1;
      if (i < 0 || !isReplaceable(*there, there.states) || !canSupport(palette[std::size_t(i)].name)) continue;
      if (each(s, palette[std::size_t(i)])) return;
    }
  };
  // 旁边哪格先放：过一会儿的事，不管现在点它早不早
  std::optional<Query> later;
  if (q.early) later.emplace(q), later->early = nullptr;
  const Query &calm = later ? *later : q;
  // 方向放不对时先放哪一格：放好它，这格再放就对了。它自己也要先等别的（一排横着的原木）就一路找下去，找到现在就
  // 放得对的那格；互相等着的不算。要贴着的那格自己放不对、不过放好了能改（或者不拦放错的）：也先放它，这格就能放对
  std::vector<Vec3i> waiting;
  const std::function<std::optional<Vec3i>(const BlockSpec &, const Vec3i &)> exactSoon =
      [&](const BlockSpec &w, const Vec3i &t) {
        std::optional<Vec3i> first, last;
        waiting.push_back(t);
        eachPending(w, t, [&](const Vec3i &s, const BlockSpec &sw) {
          if (std::find(waiting.begin(), waiting.end(), s) != waiting.end()) return false;
          const auto item = heldItemFor(w, q.creative).first;
          if (reactsTo({&sw.name, &sw.states}, towards(s, t), item) != Reacts::No && !sneaksOn(q, item, sw.name)) return false; // 放好了也点不了
          const auto c = clickInto(calm, sw, s, world);
          if (c && c->exact && !c->air) first = s;
          else if (waiting.size() < 4) first = exactSoon(sw, s);
          if (!first && !last && c && !c->air && !fixable(w) && (fixable(sw) || !(q.protect || q.untapped))) last = s;
          return first.has_value();
        });
        waiting.pop_back();
        return first ? first : last;
      };
  // 火把、按钮这些：放对要贴着的那格还空着——先放那格，它再放（不随便贴一面）
  auto supportPending = [&](const BlockSpec &w, const Vec3i &t) {
    std::optional<Vec3i> first;
    if (q.attachLast && attaches(w)) eachPending(w, t, [&](const Vec3i &s, const BlockSpec &) { return first = s, true; });
    return first;
  };
  auto wrongFacing = [&](const BlockSpec &w) {
    const int need = bedFacing(w);
    return need >= 0 && q.facing >= 0 && q.facing != need;
  };
  auto wrongStance = [&](const BlockSpec &w, const Vec3i &t) {
    if (!q.protect || fixable(w)) return false;
    const auto look = lookFor(w);
    if (looksRight(look, q.stance, t)) return false;
    d.hint = standHint(look, q.stance, t);
    return true;
  };
  // 箱子会连错的：先放哪一格。玩家自己点、又关着「防止放错」的不管
  const auto otherFirst = [&](const BlockSpec &w, const Vec3i &t) {
    return q.protect || q.untapped ? halfFirst(q, w, t, palette, expected, world) : std::nullopt;
  };

  if (const int ti = findTarget(q, palette, expected, world, d.target); ti >= 0) {
    const auto &w = palette[std::size_t(ti)];
    d.palette = ti;
    d.onRay = true;
    d.item = needAt(w, world(d.target.x, d.target.y, d.target.z), q.held, q.creative).item;
    // 手上不对时也先看拿对了放不放得下：放不下的说原因，不去换物品
    const bool right = fits(q.held, w, d.item);
    const bool quiet = q.redirectOnly || (!right && (!q.protect || q.held.empty())); // 照原样，不拦
    const auto refuse = [&](Why why) {
      if (!quiet) return block(why);
      d.why = why;
      return d;
    };
    if (wrongFacing(w)) return refuse(Why::FaceBed);
    const int prefer = q.hitBlock ? towards(q.hit, d.target) : -1;
    const auto c = clickInto(q, w, d.target, world, prefer);
    if (q.range > 0 && (!c || (!c->exact && !fixable(w)))) { // 走近一点就有能点的
      auto near = q;
      near.range = 0;
      if (const auto n = clickInto(near, w, d.target, world, prefer); n && (n->exact || !c)) return refuse(Why::TooFar);
    }
    if (!c || !c->exact) {
      auto first = c && (q.patient || !fixable(w)) ? exactSoon(w, d.target) : std::nullopt;
      if (!first) first = supportPending(w, d.target);
      if (first) {
        d.hasFirst = true;
        d.first = *first;
        return refuse(Why::WaitSupport);
      }
      if (!q.sneaking && (!c || (q.protect && !fixable(w)))) { // 蹲下来点箱子、漏斗那一面就放得对
        auto low = q;
        low.sneaking = true;
        if (const auto s = clickInto(low, w, d.target, world, prefer); s && s->exact) return refuse(Why::Sneak);
      }
      if (!c) return refuse(noPlace(w, d.target));
      if ((q.untapped || q.protect) && !fixable(w)) { // 不放一个错的
        d.hint = sideHint(w);
        return refuse(Why::NoFace);
      }
    }
    if (wrongStance(w, d.target)) return refuse(Why::Stand);
    if (const auto first = otherFirst(w, d.target)) {
      d.hasFirst = true;
      d.first = *first;
      d.hint = cellText(*first);
      return refuse(Why::WrongHalf);
    }
    if (!right) return refuse(Why::WrongItem);
    d.action = Action::Redirect;
    d.click = *c;
    return d;
  }

  const bool faced = q.hitBlock && q.hitFace >= 0 && q.hitFace <= 5;
  // 点歪了：射线旁边最近的、放得下的那格（点的是投影里的、或点向空中时）
  if (q.tolerance > 0 && !q.ray.empty() &&
      (!q.hitBlock || (faced && (at(q.hit) >= 0 || at(beyond(q.hit, q.hitFace)) >= 0)))) {
    std::optional<Decision> soon; // 只能点刚放下的那块的：别的都放不了时才用
    for (const auto &[cell, i] : nearTargets(q, palette, expected, world)) {
      const auto &w = palette[std::size_t(i)];
      // 拿对了也放不下、放不对的跳过：不为它换物品（换完又不放，就照原版放到别处去了）
      const auto c = clickInto(q, w, cell, world);
      if (!c || (!c->exact && ((q.protect && !fixable(w)) || exactSoon(w, cell) || supportPending(w, cell)))) continue;
      if (wrongFacing(w) || wrongStance(w, cell) || otherFirst(w, cell)) continue;
      Decision n;
      n.target = cell;
      n.palette = i;
      n.item = needAt(w, world(cell.x, cell.y, cell.z), q.held, q.creative).item;
      n.onRay = n.near = true;
      if (!fits(q.held, w, n.item)) { // 最近的那格要别的：和射线上的一样，换物品（自动换物品）或拦下
        if (soon) break;
        n.why = Why::WrongItem;
        if (!q.redirectOnly && q.protect && !q.held.empty()) n.action = Action::Block;
        return n;
      }
      n.action = Action::Redirect;
      n.click = *c;
      if (!c->early) return n;
      if (!soon) soon = std::move(n);
    }
    if (soon) return *soon;
  }

  // 没有目标格：原版会放在点中方块的那一面外面。在投影里就看放得对不对。
  if (!faced || q.redirectOnly || !q.protect || q.held.empty()) return d;
  // 原版会把手上的东西加进 cell 里的这一块（第二层半砖、更多蜡烛……）：那格还差就照原样，够了就拦下
  auto adding = [&](const Vec3i &cell, const WorldBlock &there) {
    const int i = at(cell);
    if (i < 0) return d; // 投影外面
    const auto &w = palette[std::size_t(i)];
    if (!needAt(w, there, q.held, q.creative).item.empty()) return d; // 刚点过、先跳过的
    d.target = cell;
    d.palette = i;
    if (w.isAir()) return block(Why::WantsAir);
    d.item = itemAtHandFor(w, q.creative, q.held).first;
    return block(shortOf(*there) == shortOf(w.name) || d.item == q.held ? Why::Full : Why::WrongItem);
  };
  if (const auto hit = world(q.hit.x, q.hit.y, q.hit.z)) {
    if (joins(hit, q.held, q.hitFace)) return adding(q.hit, hit);
    if (opens(q, hit) == Reacts::Yes) return d; // 开箱子、按按钮
    d.openable = !q.sneaking && sneaksOn(q, q.held, *hit);
  }
  const Vec3i p = beyond(q.hit, q.hitFace);
  const int pi = at(p);
  if (pi < 0) return d; // 投影外面
  const auto there = world(p.x, p.y, p.z);
  if (there && !isReplaceable(*there, there.states)) return joins(there, q.held, -1) ? adding(p, there) : d; // 已经有方块
  const auto &pw = palette[std::size_t(pi)];
  d.target = p;
  d.palette = pi;
  if (const auto family = liquidFamily(pw.name); !family.empty()) { // 水、岩浆：只能用桶
    d.item = "minecraft:" + std::string(family) + "_bucket";
    return q.held == d.item ? d : block(Why::WantsLiquid);
  }
  d.item = itemAtHandFor(pw, q.creative, q.held).first;
  if (pw.isAir() || (isWild(pw.name) && d.item != q.held)) { // 空的，或者只是长着草
    d.item.clear();
    return block(Why::WantsAir);
  }
  if (d.item.empty()) return block(Why::Follows); // 活塞头、门的上半之类：自己会出来，放别的东西进去就堵上了
  if (!fits(q.held, pw, d.item)) return block(Why::WrongItem);
  if (wrongFacing(pw)) return block(Why::FaceBed);
  // 东西对：按投影的方向放（必要时换一个邻居点）。
  if (!there) return d; // 没读到
  auto direct = q;
  direct.airPlace = false;
  if (const auto c = clickInto(direct, pw, p, world, q.hitFace)) {
    if (!c->exact && !fixable(pw)) {
      d.hint = sideHint(pw);
      return block(exactSoon(pw, p) ? Why::WaitSupport : Why::NoFace);
    }
    if (wrongStance(pw, p)) return block(Why::Stand);
    if (const auto first = otherFirst(pw, p)) {
      d.hint = cellText(*first);
      return block(Why::WrongHalf);
    }
    d.action = Action::Redirect;
    d.click = *c;
  } else if (const Why why = noPlace(pw, p); why != Why::NoSupport) {
    return block(why);
  } else if (needAt(pw, there, q.held, q.creative).item.empty()) {
    return block(Why::Full); // 雪、草：已经有了
  }
  return d;
}

bool sameKind(std::string_view a, std::string_view b) {
  auto kind = [](std::string_view n) {
    n = shortOf(n);
    for (std::string_view p : {"unpowered_", "powered_", "unlit_", "lit_"})
      if (n.starts_with(p)) return n.substr(p.size());
    if (n == "daylight_detector_inverted") return n.substr(0, n.size() - 9);
    return n;
  };
  return kind(a) == kind(b);
}

bool isTurnState(std::string_view key) {
  static constexpr std::array<std::string_view, 20> kKeys = {
      "facing_direction",       "minecraft:cardinal_direction", "minecraft:facing_direction", "direction",
      "weirdo_direction",       "pillar_axis",                  "torch_facing_direction",     "upside_down_bit",
      "minecraft:vertical_half", "minecraft:block_face",        "lever_direction",            "ground_sign_direction",
      "orientation",            "coral_direction",              "hanging",                    "attachment",
      "repeater_delay",         "output_subtract_bit",          "rail_direction",             "door_hinge_bit"};
  for (auto k : kKeys)
    if (key == k) return true;
  return false;
}

bool rewireOnTurn(std::string_view name) {
  auto n = shortOf(name);
  for (std::string_view p : {"unpowered_", "powered_", "unlit_"})
    if (n.starts_with(p)) n.remove_prefix(p.size());
  return n == "repeater" || n == "comparator" || n == "redstone_torch" || n == "piston" || n == "sticky_piston" ||
         n == "observer" || n == "lever" || n.ends_with("_button") || n == "tripwire_hook" || n.ends_with("lightning_rod") ||
         n == "calibrated_sculk_sensor" || (n.ends_with("chest") && n != "ender_chest");
}

std::optional<BlockSpec> turnedLike(const BlockSpec &have, const BlockSpec &want) {
  if (!sameKind(have.name, want.name)) return std::nullopt;
  BlockSpec out = have;
  bool changed = false;
  // 阳光探测器：反相的是另一个名字（点一下就换），按投影换过去
  if (const auto wn = shortOf(want.name), hn = shortOf(have.name);
      wn != hn && (wn == "daylight_detector_inverted" || hn == "daylight_detector_inverted")) {
    out.name = want.name;
    changed = true;
  }
  for (const auto &[key, value] : want.states) {
    if (!isTurnState(key)) continue;
    auto it = out.states.find(key);
    if (it == out.states.end() || it->second == value) continue; // 世界里没有这个状态：名字变过，不乱加
    it->second = value;
    changed = true;
  }
  // 手能打开的门、活板门、栅栏门：投影里开着就打开。铁的要红石；世界里开着而投影里关着的是红石开的，不动
  if (const auto n = shortOf(want.name); (n.ends_with("door") || n.ends_with("fence_gate")) && !n.starts_with("iron_")) {
    const StateValue kOpen = std::int32_t(1);
    const auto w = want.states.find("open_bit");
    const auto h = out.states.find("open_bit");
    if (w != want.states.end() && h != out.states.end() && w->second == kOpen && h->second != kOpen) {
      h->second = kOpen;
      changed = true;
    }
  }
  if (!changed) return std::nullopt;
  return out;
}

} // namespace lamium::schematic::easy
