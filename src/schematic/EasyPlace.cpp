#include "schematic/EasyPlace.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string_view>
#include <variant>

#include "schematic/Materials.h"
#include "schematic/Verify.h"

namespace lamium::schematic::easy {

namespace {

constexpr std::string_view kNs = "minecraft:";

std::string_view shortOf(std::string_view n) { return n.starts_with(kNs) ? n.substr(kNs.size()) : n; }

/** 门（不是活板门）：wooden_door、iron_door、spruce_door、copper_door…… */
bool isDoorName(std::string_view n) { return n.ends_with("door") && !n.ends_with("trapdoor"); }

const std::string *strState(const BlockSpec &b, std::string_view key) {
  auto it = b.states.find(key);
  return it == b.states.end() ? nullptr : std::get_if<std::string>(&it->second);
}

std::optional<int> numState(const BlockSpec &b, std::string_view key) {
  auto it = b.states.find(key);
  if (it == b.states.end()) return std::nullopt;
  if (const auto *v = std::get_if<std::int32_t>(&it->second)) return *v;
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
  if (const auto *h = strState(want, "minecraft:vertical_half"); h && n.find("double_") == std::string_view::npos)
    r.half = *h == "top" ? Half::Top : Half::Bottom;
  if (const auto u = numState(want, "upside_down_bit")) r.half = *u ? Half::Top : Half::Bottom;
  // 火把：值是它贴着的那一面（west = 贴在西边的方块上），所以点那个方块朝向火把的面。
  if (const auto *t = strState(want, "torch_facing_direction")) {
    if (*t == "top") r.faces = bit(1);
    else if (const int f = faceByName(*t); f >= 0) r.faces = bit(oppositeFace(f));
  }
  if (const auto fd = numState(want, "facing_direction"); fd && *fd >= 0 && *fd <= 5) {
    // 朝外的方向就是点的面：梯子、按钮、墙上的告示牌和旗帜、避雷针、头颅，立着和倒挂的末地烛。
    const bool attached = n == "ladder" || n.ends_with("_button") || n.ends_with("wall_sign") ||
                          n == "wall_banner" || n.ends_with("lightning_rod") || n.find("skull") != std::string_view::npos ||
                          n.ends_with("_head") || (n == "end_rod" && *fd < 2);
    // 指向点的方块：横着的末地烛（基岩版存的是反的）、漏斗（朝点的方块出货）。
    const bool into = n == "end_rod" || n == "hopper";
    if (attached) r.faces = bit(*fd);
    else if (into) r.faces = bit(oppositeFace(*fd));
  }
  if (want.turn >= 0 && want.turn < 6 && n.ends_with("shulker_box")) r.faces = bit(want.turn); // 盖子朝点的那一面
  if (n.find("amethyst") != std::string_view::npos)
    if (const auto *bf = strState(want, "minecraft:block_face"))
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
  // 活板门：点侧面时挂在点的那个方块上，朝向就是点的那一面（direction 0 东、1 西、2 南、3 北）
  if (n.ends_with("trapdoor"))
    if (const auto dir = numState(want, "direction"); dir && *dir >= 0 && *dir <= 3) {
      constexpr int kFace[4] = {5, 4, 3, 2};
      r.faces = bit(kFace[*dir]);
    }
  if (n.ends_with("hanging_sign")) r.faces = numState(want, "hanging").value_or(0) ? bit(0) : kSides;
  if (n == "pointed_dripstone") r.faces = numState(want, "hanging").value_or(0) ? bit(0) : bit(1);
  if (n == "bell")
    if (const auto *a = strState(want, "attachment"))
      r.faces = *a == "standing" ? bit(1) : *a == "hanging" ? bit(0) : kSides;
  return r;
}

bool turnsLater(const BlockSpec &want, bool creative) {
  return creative || want.turn < 0 || !shortOf(want.name).ends_with("shulker_box");
}

bool isInteractive(std::string_view name) {
  static constexpr std::array<std::string_view, 39> kParts = {
      "chest",          "barrel",          "shulker_box",     "furnace",       "smoker",
      "crafting_table", "door",            "fence_gate",      "button",        "lever",
      "hopper",         "dispenser",       "dropper",         "anvil",         "enchanting_table",
      "brewing_stand",  "beacon",          "repeater",        "comparator",    "noteblock",
      "jukebox",        "bed",             "bell",            "loom",          "cartography_table",
      "stonecutter",    "grindstone",      "smithing_table",  "lectern",       "cake",
      "daylight_detector", "crafter",      "respawn_anchor",  "bookshelf",     "decorated_pot",
      "command_block",  "structure_block", "dragon_egg",      "sign"};
  const auto n = shortOf(name);
  if (n == "bedrock") return false;
  for (auto p : kParts)
    if (n.find(p) != std::string_view::npos) return true;
  return n == "frame" || n == "glow_frame" || n == "flower_pot" || n == "cauldron" || n == "composter" ||
         n.ends_with("campfire") || n == "vault" || n == "trial_spawner";
}

bool sneakClickable(std::string_view name) {
  if (!isInteractive(name)) return false;
  const auto n = shortOf(name);
  for (std::string_view keep : {"door", "fence_gate", "button", "lever", "flower_pot", "composter", "cauldron",
                                "campfire", "decorated_pot", "frame", "chiseled_bookshelf", "cake", "respawn_anchor",
                                "vault", "trial_spawner", "end_portal_frame", "lectern", "jukebox"})
    if (n.find(keep) != std::string_view::npos) return false;
  return true;
}

int bedFacing(const BlockSpec &want) {
  if (shortOf(want.name) != "bed" || numState(want, "head_piece_bit").value_or(0)) return -1;
  const auto dir = numState(want, "direction"); // 0 南、1 西、2 北、3 东：床头在床脚的这一边
  constexpr int kFace[4] = {3, 4, 2, 5};
  return dir && *dir >= 0 && *dir <= 3 ? kFace[*dir] : -1;
}

bool attaches(const BlockSpec &want) {
  const auto n = shortOf(want.name);
  return n.find("torch") != std::string_view::npos || n.ends_with("button") || n == "lever" || n == "ladder" ||
         n == "tripwire_hook" || n.ends_with("wall_sign") || n == "wall_banner" || n.ends_with("amethyst_bud") ||
         n == "amethyst_cluster" || n == "cocoa" || n.ends_with("wall_hanging_sign") || n == "end_rod" ||
         n.ends_with("lightning_rod") || sidesKey(n);
}

bool canSupport(std::string_view name) {
  if (isReplaceable(name)) return false;
  const auto n = shortOf(name);
  BlockSpec b;
  b.name = std::string(name);
  if (needsFloor(b) || attaches(b) || n.ends_with("door")) return false;
  static constexpr std::array<std::string_view, 22> kNot = {
      "vine",          "web",          "fire",          "soul_fire",    "piston_arm_collision",
      "sticky_piston_arm_collision", "moving_block", "portal",     "end_portal",   "end_gateway",
      "glow_lichen",   "sculk_vein",   "frame",         "glow_frame",   "pointed_dripstone",
      "hanging_roots", "cave_vines",   "cave_vines_body_with_berries", "cave_vines_head_with_berries",
      "weeping_vines", "twisting_vines", "resin_clump"};
  for (auto k : kNot)
    if (n == k) return false;
  return n.find("skull") == std::string_view::npos && !n.ends_with("_head") && !n.ends_with("_sign") &&
         !n.ends_with("banner");
}

bool needsFloor(const BlockSpec &want) {
  const auto n = shortOf(want.name);
  if (isRail(n) || n == "redstone_wire" || n.ends_with("repeater") || n.ends_with("comparator") ||
      n.ends_with("carpet") || n.ends_with("pressure_plate") || n.ends_with("standing_sign") ||
      n == "standing_banner" || n.ends_with("candle") || n.ends_with("cake") || n == "snow_layer" ||
      n == "flower_pot" || n == "sea_pickle" || n.ends_with("sapling") || n.ends_with("_tulip") ||
      n == "cactus" || n == "reeds" || n == "sugar_cane" || n == "kelp" || n == "seagrass")
    return true;
  if (n.ends_with("_door")) return !numState(want, "upper_block_bit").value_or(0); // 下半
  if (n.ends_with("lantern") && n != "sea_lantern" && n.find("jack_o") == std::string_view::npos)
    return !numState(want, "hanging").value_or(0);
  if (n.ends_with("_stem")) // 西瓜、南瓜茎（不是菌柄、绯红、诡异的茎）
    return n.find("mushroom") == std::string_view::npos && n.find("crimson") == std::string_view::npos &&
           n.find("warped") == std::string_view::npos;
  static constexpr std::array<std::string_view, 48> kPlants = {
      "dandelion", "poppy", "blue_orchid", "allium", "azure_bluet", "oxeye_daisy", "cornflower",
      "lily_of_the_valley", "wither_rose", "torchflower", "closed_eyeblossom", "open_eyeblossom", "red_flower",
      "yellow_flower", "short_grass", "tallgrass", "fern", "deadbush", "short_dry_grass", "tall_dry_grass", "bush",
      "firefly_bush", "brown_mushroom", "red_mushroom", "crimson_fungus", "warped_fungus", "crimson_roots",
      "warped_roots", "nether_sprouts", "wheat", "carrots", "potatoes", "beetroot", "sweet_berry_bush",
      "torchflower_crop", "pitcher_crop", "nether_wart", "double_plant", "tall_grass", "large_fern", "pink_petals",
      "wildflowers", "leaf_litter", "sunflower", "lilac", "rose_bush", "peony", "pitcher_plant"};
  for (auto k : kPlants)
    if (n == k) return true;
  return false;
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

std::optional<Click> chooseClick(const BlockSpec &want, const Vec3i &target,
                                 const std::function<bool(int, int, int)> &canClick, int preferFace,
                                 bool allowAir, const std::function<bool(int, int, int)> &hasBlock) {
  const Rule r = ruleFor(want);
  if (hasBlock && needsFloor(want) && !hasBlock(target.x, target.y - 1, target.z)) return std::nullopt;
  // 火、灵魂火：打火石点下面方块的顶（灵魂火要下面是灵魂沙、灵魂土）；下面还没有方块就不点，空中也点不出来
  const auto wn = shortOf(want.name);
  const bool fire = wn == "fire" || wn == "soul_fire";
  if (fire) allowAir = false;
  // 门只能点顶面（或者点这一格本身，就是对着空气放）：别的面游戏不放
  const bool topOnly = fire || isDoorName(wn);
  auto allowed = [&](int f) { return faceAllowed(r, f); };
  int order[7], n = 0;
  if (preferFace >= 0 && preferFace < 6) order[n++] = preferFace;
  for (int f : {1, 2, 3, 4, 5, 0})
    if (f != preferFace) order[n++] = f;
  for (const bool strict : {true, false}) {
    if (topOnly && !strict) break;
    for (int i = 0; i < n; i++) {
      const int f = order[i];
      if (strict && !allowed(f)) continue;
      const Vec3i s{target.x - kFaceDir[f][0], target.y - kFaceDir[f][1], target.z - kFaceDir[f][2]};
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
  if (allowAir) {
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

float sightHeight(std::string_view name, const StateMap *states) {
  const auto n = shortOf(name);
  if (openFace(n, states) == 1) return 0.5f; // 下半砖
  if (n == "snow_layer" && states) return float(piecesOf(n, *states)) / 8;
  if (isRail(n) || n == "redstone_wire" || n.ends_with("repeater") || n.ends_with("comparator") ||
      n.ends_with("carpet") || n.ends_with("pressure_plate") || n == "waterlily")
    return 0.125f; // 地毯、红石线还要矮一点：差这么多看不出来
  if (n.starts_with("daylight_detector")) return 0.375f;
  if (n.ends_with("sculk_sensor")) return 0.5f;
  if (n == "bed") return 0.5625f;
  if (n == "cactus" || n.ends_with("cake") || n.ends_with("_door") || n == "ladder") return 1;
  BlockSpec b;
  b.name = std::string(name);
  if (attaches(b) || needsFloor(b)) return 0;
  static constexpr std::array<std::string_view, 9> kSmall = {"trip_wire", "tripWire",    "frame",      "glow_frame", "vine",
                                                             "glow_lichen", "sculk_vein", "iron_chain", "chain"};
  for (auto k : kSmall)
    if (n == k) return 0;
  return n.ends_with("_sign") || n.ends_with("banner") ? 0.0f : 1.0f;
}

bool stopsSight(float height, const Vec3i &cell, const float *from, const float *dir, const Vec3i *hit) {
  if (height >= 1 || !from || !dir || (hit && *hit == cell)) return true;
  if (height <= 0) return false;
  // 射线碰不碰得到贴地的这一层
  const double lo[3] = {double(cell.x), double(cell.y), double(cell.z)};
  const double size[3] = {1, height, 1};
  double in = 0, out = 1e9;
  for (int k = 0; k < 3; k++) {
    if (std::fabs(dir[k]) < 1e-6f) {
      if (from[k] < lo[k] || from[k] > lo[k] + size[k]) return false;
      continue;
    }
    double a = (lo[k] - from[k]) / dir[k], b = (lo[k] + size[k] - from[k]) / dir[k];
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
  auto [item, n] = heldItemFor(want, creative);
  if (!mind(item)) return {};
  if (w.ends_with("candle_cake")) n++; // 放好蛋糕还要插蜡烛
  return {std::move(item), n, false};
}

namespace {

/** 射线停在这格（世界里是 there）。 */
bool stopsRay(const Query &q, const Vec3i &c, const WorldBlock &there) {
  if (isReplaceable(*there, there.states)) return false;
  const bool aimed = q.dir[0] != 0 || q.dir[1] != 0 || q.dir[2] != 0; // 知道射线的方向
  return stopsSight(sightHeight(*there, there.states), c, aimed ? q.from : nullptr, aimed ? q.dir : nullptr,
                    q.hitBlock ? &q.hit : nullptr);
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

int findTarget(const Query &q, const std::vector<BlockSpec> &palette, const ExpectedFn &expected, const WorldFn &world,
               Vec3i &out) {
  for (const auto &c : q.ray) {
    const auto there = world(c.x, c.y, c.z);
    if (!there) break; // 没读到
    if (!q.skip || !q.skip(c.x, c.y, c.z))
      if (const int i = neededAt(q, palette, expected, c, there); i >= 0) {
        out = c;
        return i;
      }
    if (stopsRay(q, c, there)) break; // 射线停在真方块上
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
    if (!on || stopsRay(q, c, on)) break; // 射线停在这里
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

std::optional<Click> clickInto(const Query &q, const BlockSpec &want, const Vec3i &target, const WorldFn &world,
                               int preferFace) {
  const auto there = world(target.x, target.y, target.z);
  const auto need = needAt(want, there, q.held, q.creative);
  if (need.item.empty()) return std::nullopt;
  auto avoided = [&](const Vec3i &c) { return std::find(q.avoid.begin(), q.avoid.end(), c) != q.avoid.end(); };
  // 单层半砖空着的那一面，拿着同样的半砖点会把它变成双层，放不到外面那格
  auto merges = [&](const WorldBlock &b, int face) {
    return *b == need.item && openFace(shortOf(*b), b.states) == face;
  };
  auto canClick = [&](int x, int y, int z) {
    const auto b = world(x, y, z);
    if (!b || !canSupport(*b) || (isInteractive(*b) && !(q.sneakClicks && sneakClickable(*b)))) return false;
    return !avoided({x, y, z}) && !(y < target.y && merges(b, 1)) && !(y > target.y && merges(b, 0));
  };
  auto hasBlock = [&](int x, int y, int z) {
    const auto b = world(x, y, z);
    return b && !isReplaceable(*b, b.states);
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
    // 对着空气放：这格是水、岩浆时不行（点的是液体，服务器不收）；点过没留下的也不再这样放；下面是一样的下半砖时会并进去
    const auto below = world(target.x, target.y - 1, target.z);
    const bool air = q.airPlace && !avoided(target) && liquidFamily(*there).empty() && !(below && merges(below, 1));
    c = chooseClick(want, target, canClick, preferFace, air, hasBlock);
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

Decision decide(const Query &q, const std::vector<BlockSpec> &palette, const ExpectedFn &expected,
                const WorldFn &world) {
  Decision d;
  auto at = [&](const Vec3i &c) -> int {
    const int i = expected(c.x, c.y, c.z);
    return i >= 0 && std::size_t(i) < palette.size() && !palette[std::size_t(i)].isVoid() ? i : -1;
  };
  auto beyond = [](const Vec3i &c, int f) { return Vec3i{c.x + kFaceDir[f][0], c.y + kFaceDir[f][1], c.z + kFaceDir[f][2]}; };
  auto block = [&](Why why) {
    d.action = Action::Block;
    d.why = why;
    return d;
  };
  // 要站在方块上的、下面还没有方块：拦下时说清楚（不是旁边没有方块）
  auto noFloor = [&](const BlockSpec &w, const Vec3i &t) {
    if (!needsFloor(w)) return false;
    const auto b = world(t.x, t.y - 1, t.z);
    return !b || isReplaceable(*b, b.states);
  };
  // 这格要贴着的、投影里还空着的某一格（只看一层：两格互相等着时谁也不等）；ready：那格自己现在就能按投影放对。
  auto pending = [&](const BlockSpec &w, const Vec3i &t, bool ready) -> std::optional<Vec3i> {
    const Rule r = ruleFor(w);
    for (int f = 0; f < 6; f++) {
      if (!faceAllowed(r, f)) continue;
      const Vec3i s = beyond(t, oppositeFace(f));
      const auto there = world(s.x, s.y, s.z);
      const int i = there ? neededAt(q, palette, expected, s, there) : -1;
      if (i < 0 || !isReplaceable(*there, there.states)) continue;
      const auto &sw = palette[std::size_t(i)];
      if (!ready) return s;
      if (isInteractive(sw.name) && !(q.sneakClicks && sneakClickable(sw.name))) continue; // 放好了也点不了
      if (const auto c = clickInto(q, sw, s, world); c && c->exact && !c->air) return s;
    }
    return std::nullopt;
  };
  // 方向放不对时先放哪一格：放好它，这格再放就对了
  auto exactSoon = [&](const BlockSpec &w, const Vec3i &t) { return pending(w, t, true); };
  // 火把、按钮这些：放对要贴着的那格还空着——先放那格，它再放（不随便贴一面）
  auto supportPending = [&](const BlockSpec &w, const Vec3i &t) {
    return q.attachLast && attaches(w) ? pending(w, t, false) : std::nullopt;
  };
  auto fixable = [&](const BlockSpec &w) { return q.canFix && turnsLater(w, q.creative); };
  auto wrongFacing = [&](const BlockSpec &w) {
    const int need = bedFacing(w);
    return need >= 0 && q.facing >= 0 && q.facing != need;
  };

  if (const int ti = findTarget(q, palette, expected, world, d.target); ti >= 0) {
    const auto &w = palette[std::size_t(ti)];
    d.palette = ti;
    d.onRay = true;
    d.item = needAt(w, world(d.target.x, d.target.y, d.target.z), q.held, q.creative).item;
    if (!fits(q.held, w, d.item)) return q.redirectOnly || !q.protect || q.held.empty() ? d : block(Why::WrongItem);
    if (wrongFacing(w)) {
      d.why = Why::FaceBed;
      if (!q.redirectOnly) d.action = Action::Block;
      return d;
    }
    int prefer = -1;
    if (q.hitBlock)
      for (int f = 0; f < 6; f++)
        if (beyond(q.hit, f) == d.target) prefer = f;
    const auto c = clickInto(q, w, d.target, world, prefer);
    if (!c || !c->exact) {
      auto first = c && (q.patient || !fixable(w)) ? exactSoon(w, d.target) : std::nullopt;
      if (!first) first = supportPending(w, d.target);
      if (first) {
        d.why = Why::WaitSupport;
        d.hasFirst = true;
        d.first = *first;
        if (!q.redirectOnly) d.action = Action::Block;
        return d;
      }
    }
    if (c) {
      d.action = Action::Redirect;
      d.click = *c;
    } else {
      d.why = noFloor(w, d.target) ? Why::NoFloor : Why::NoSupport;
      if (!q.redirectOnly) d.action = Action::Block;
    }
    return d;
  }

  const bool faced = q.hitBlock && q.hitFace >= 0 && q.hitFace <= 5;
  // 点歪了：射线旁边最近的、放得下的那格（点的是投影里的、或点向空中时）
  if (q.tolerance > 0 && !q.ray.empty() &&
      (!q.hitBlock || (faced && (at(q.hit) >= 0 || at(beyond(q.hit, q.hitFace)) >= 0))))
    for (const auto &[cell, i] : nearTargets(q, palette, expected, world)) {
      const auto &w = palette[std::size_t(i)];
      Decision n;
      n.target = cell;
      n.palette = i;
      n.item = needAt(w, world(cell.x, cell.y, cell.z), q.held, q.creative).item;
      n.onRay = n.near = true;
      if (!fits(q.held, w, n.item)) { // 最近的那格要别的：和射线上的一样，换物品（自动换物品）或拦下
        if (q.redirectOnly || !q.protect || q.held.empty()) return n;
        n.action = Action::Block;
        n.why = Why::WrongItem;
        return n;
      }
      const auto c = clickInto(q, w, cell, world);
      if (!c || (!c->exact && (exactSoon(w, cell) || supportPending(w, cell)))) continue; // 先放它要贴着的那格
      if (wrongFacing(w)) continue;
      n.action = Action::Redirect;
      n.click = *c;
      return n;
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
    d.item = heldItemFor(w, q.creative).first;
    return block(shortOf(*there) == shortOf(w.name) || d.item == q.held ? Why::Full : Why::WrongItem);
  };
  if (const auto hit = world(q.hit.x, q.hit.y, q.hit.z)) {
    if (joins(hit, q.held, q.hitFace)) return adding(q.hit, hit);
    if (isInteractive(*hit)) return d; // 开箱子、按按钮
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
  d.item = heldItemFor(pw, q.creative).first;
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
    if (!c->exact && !fixable(pw) && exactSoon(pw, p)) return block(Why::WaitSupport);
    d.action = Action::Redirect;
    d.click = *c;
  } else if (noFloor(pw, p)) {
    return block(Why::NoFloor);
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
         n == "calibrated_sculk_sensor" || n == "chest" || n == "trapped_chest";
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
  if (!changed) return std::nullopt;
  return out;
}

} // namespace lamium::schematic::easy
