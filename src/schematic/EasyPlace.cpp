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

} // namespace

Rule ruleFor(const BlockSpec &want) {
  Rule r;
  const auto n = shortOf(want.name);
  if (const auto *a = strState(want, "pillar_axis"))
    r.faces = *a == "y" ? bit(0) | bit(1) : *a == "x" ? bit(4) | bit(5) : *a == "z" ? bit(2) | bit(3) : r.faces;
  if (const auto *h = strState(want, "minecraft:vertical_half"); h && n.find("double_slab") == std::string_view::npos)
    r.half = *h == "top" ? Half::Top : Half::Bottom;
  if (const auto u = numState(want, "upside_down_bit")) r.half = *u ? Half::Top : Half::Bottom;
  // 火把：值是它贴着的那一面（west = 贴在西边的方块上），所以点那个方块朝向火把的面。
  if (const auto *t = strState(want, "torch_facing_direction")) {
    if (*t == "top") r.faces = bit(1);
    else if (const int f = faceByName(*t); f >= 0) r.faces = bit(oppositeFace(f));
  }
  if (const auto fd = numState(want, "facing_direction"); fd && *fd >= 0 && *fd <= 5) {
    // 朝外的方向就是点的面：梯子、按钮、墙上的告示牌和旗帜、避雷针、头颅。
    const bool attached = n == "ladder" || n.ends_with("_button") || n.ends_with("wall_sign") ||
                          n == "wall_banner" || n == "lightning_rod" || n.find("skull") != std::string_view::npos ||
                          n.ends_with("_head");
    // 指向点的方块：末地烛（基岩版存的是反的）、漏斗（朝点的方块出货）。
    const bool into = n == "end_rod" || n == "hopper";
    if (attached) r.faces = bit(*fd);
    else if (into) r.faces = bit(oppositeFace(*fd));
  }
  if (n.find("amethyst") != std::string_view::npos)
    if (const auto *bf = strState(want, "minecraft:block_face"))
      if (const int f = faceByName(*bf); f >= 0) r.faces = bit(f);
  if (n == "fire" || n == "soul_fire") r.faces = bit(1);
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
         n == "lightning_rod";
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

float sightHeight(std::string_view name) {
  const auto n = shortOf(name);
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

int findTarget(const std::vector<Vec3i> &ray, const std::vector<BlockSpec> &palette, const ExpectedFn &expected,
               const WorldFn &world, Vec3i &out, const float *from, const float *dir, const Vec3i *hit) {
  for (const auto &c : ray) {
    const auto *name = world(c.x, c.y, c.z);
    if (!name) break; // 没读到
    if (!isReplaceable(*name)) {
      if (stopsSight(sightHeight(*name), c, from, dir, hit)) break; // 射线停在真方块上
      continue;
    }
    const int i = expected(c.x, c.y, c.z);
    if (i < 0 || std::size_t(i) >= palette.size()) continue;
    const auto &w = palette[std::size_t(i)];
    if (w.isAir() || w.isVoid() || !liquidFamily(w.name).empty() || heldItemFor(w).first.empty())
      continue; // 空气、水、门的上半……
    out = c;
    return i;
  }
  return -1;
}

namespace {

/** 能放进去的投影格（不是空气、水、门的上半……）；世界里这格还空着。 */
bool wantsPlacing(int i, const std::vector<BlockSpec> &palette) {
  if (i < 0 || std::size_t(i) >= palette.size()) return false;
  const auto &w = palette[std::size_t(i)];
  return !w.isAir() && !w.isVoid() && liquidFamily(w.name).empty() && !heldItemFor(w).first.empty();
}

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
    const auto *name = world(c.x, c.y, c.z);
    if (!name || (!isReplaceable(*name) &&
                  stopsSight(sightHeight(*name), c, q.from, q.dir, q.hitBlock ? &q.hit : nullptr)))
      break; // 射线停在这里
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
          const int i = expected(n.x, n.y, n.z);
          if (!wantsPlacing(i, palette)) continue;
          const auto *there = world(n.x, n.y, n.z);
          if (!there || !isReplaceable(*there)) continue;
          found.push_back({off + t * 0.02, n, i}); // 离射线近的先；差不多时近的先
        }
  }
  std::sort(found.begin(), found.end(), [](const Cand &a, const Cand &b) { return a.score < b.score; });
  std::vector<std::pair<Vec3i, int>> out;
  for (const auto &f : found) out.emplace_back(f.cell, f.palette);
  return out;
}

} // namespace

Decision decide(const Query &q, const std::vector<BlockSpec> &palette, const ExpectedFn &expected,
                const WorldFn &world) {
  Decision d;
  auto at = [&](const Vec3i &c) -> int {
    const int i = expected(c.x, c.y, c.z);
    return i >= 0 && std::size_t(i) < palette.size() && !palette[std::size_t(i)].isVoid() ? i : -1;
  };
  auto avoided = [&](int x, int y, int z) {
    return std::find(q.avoid.begin(), q.avoid.end(), Vec3i{x, y, z}) != q.avoid.end();
  };
  auto canClick = [&](int x, int y, int z) {
    const auto *n = world(x, y, z);
    return n && canSupport(*n) && (!isInteractive(*n) || (q.sneakClicks && sneakClickable(*n))) &&
           !avoided(x, y, z);
  };
  auto hasBlock = [&](int x, int y, int z) {
    const auto *n = world(x, y, z);
    return n && !isReplaceable(*n);
  };
  // 对着空气放：这格是水、岩浆时不行（点的是液体，服务器不收）；点过没留下的也不再这样放
  auto airOk = [&](const Vec3i &t) {
    if (!q.airPlace || avoided(t.x, t.y, t.z)) return false;
    const auto *n = world(t.x, t.y, t.z);
    if (!n) return false;
    const auto s = shortOf(*n);
    return s.find("water") == std::string_view::npos && s.find("lava") == std::string_view::npos &&
           s != "bubble_column";
  };
  // 要站在方块上的、下面还没有方块：拦下时说清楚（不是旁边没有方块）
  auto noFloor = [&](const BlockSpec &w, const Vec3i &t) { return needsFloor(w) && !hasBlock(t.x, t.y - 1, t.z); };
  // 方向放不对时：放对要贴着的某一格投影里要放方块、现在空着，而且那格自己现在就能按投影放对——先放它，
  // 这格再放就对了（只看一层：两格互相等着时谁也不等）
  Vec3i pendingCell; // exactSoon / supportPending 找到的那格
  auto exactSoon = [&](const BlockSpec &w, const Vec3i &t) {
    const Rule r = ruleFor(w);
    for (int f = 0; f < 6; f++) {
      if (!faceAllowed(r, f)) continue;
      const Vec3i s{t.x - kFaceDir[f][0], t.y - kFaceDir[f][1], t.z - kFaceDir[f][2]};
      const auto *n = world(s.x, s.y, s.z);
      if (!n || !isReplaceable(*n)) continue;
      const int si = at(s);
      if (!wantsPlacing(si, palette)) continue;
      const auto &sw = palette[std::size_t(si)];
      if (isInteractive(sw.name) && !(q.sneakClicks && sneakClickable(sw.name))) continue; // 放好了也点不了
      if (const auto c = chooseClick(sw, s, canClick, -1, false, hasBlock); c && c->exact) {
        pendingCell = s;
        return true;
      }
    }
    return false;
  };

  // 火把、按钮这些：放对要贴着的某一格投影里要放方块、现在还空着——先放那格，它再放（不随便贴一面）
  auto supportPending = [&](const BlockSpec &w, const Vec3i &t) {
    if (!q.attachLast || !attaches(w)) return false;
    const Rule r = ruleFor(w);
    for (int f = 0; f < 6; f++) {
      if (!faceAllowed(r, f)) continue;
      const Vec3i s{t.x - kFaceDir[f][0], t.y - kFaceDir[f][1], t.z - kFaceDir[f][2]};
      const auto *n = world(s.x, s.y, s.z);
      if (n && isReplaceable(*n) && wantsPlacing(at(s), palette)) {
        pendingCell = s;
        return true;
      }
    }
    return false;
  };

  const bool aimed = q.dir[0] != 0 || q.dir[1] != 0 || q.dir[2] != 0; // 知道射线的方向
  const int ti = findTarget(
      q.ray, palette, [&](int x, int y, int z) { return q.skip && q.skip(x, y, z) ? -1 : expected(x, y, z); }, world,
      d.target, aimed ? q.from : nullptr, aimed ? q.dir : nullptr, q.hitBlock ? &q.hit : nullptr);

  if (ti >= 0) {
    const auto &w = palette[std::size_t(ti)];
    d.palette = ti;
    d.onRay = true;
    d.item = heldItemFor(w).first;
    if (q.held != d.item) {
      if (q.redirectOnly || !q.protect || q.held.empty()) return d;
      d.action = Action::Block;
      d.why = Why::WrongItem;
      return d;
    }
    if (const int need = bedFacing(w); need >= 0 && q.facing >= 0 && q.facing != need) {
      d.why = Why::FaceBed;
      if (!q.redirectOnly) d.action = Action::Block;
      return d;
    }
    int prefer = -1;
    if (q.hitBlock)
      for (int f = 0; f < 6; f++)
        if (Vec3i{q.hit.x + kFaceDir[f][0], q.hit.y + kFaceDir[f][1], q.hit.z + kFaceDir[f][2]} == d.target) prefer = f;
    if (auto c = chooseClick(w, d.target, canClick, prefer, airOk(d.target),
                             hasBlock)) {
      if (!c->exact && (((q.patient || !q.canFix) && exactSoon(w, d.target)) || supportPending(w, d.target))) {
        d.why = Why::WaitSupport;
        d.hasFirst = true;
        d.first = pendingCell;
        if (!q.redirectOnly) d.action = Action::Block;
        return d;
      }
      d.action = Action::Redirect;
      d.click = *c;
    } else {
      d.why = noFloor(w, d.target) ? Why::NoFloor : Why::NoSupport;
      if (!q.redirectOnly) d.action = Action::Block;
    }
    return d;
  }

  // 点歪了：射线旁边最近的、放得下的那格（点的是投影里的、或点向空中时）
  if (q.tolerance > 0 && !q.ray.empty()) {
    bool inside = !q.hitBlock;
    if (q.hitBlock && q.hitFace >= 0 && q.hitFace <= 5)
      inside = at(q.hit) >= 0 || at({q.hit.x + kFaceDir[q.hitFace][0], q.hit.y + kFaceDir[q.hitFace][1],
                                     q.hit.z + kFaceDir[q.hitFace][2]}) >= 0;
    if (inside)
      for (const auto &[cell, i] : nearTargets(q, palette, expected, world)) {
        const auto &w = palette[std::size_t(i)];
        const auto item = heldItemFor(w).first;
        if (q.held != item) { // 最近的那格要别的：和射线上的一样，换物品（自动换物品）或拦下
          Decision n;
          n.target = cell;
          n.palette = i;
          n.item = item;
          n.onRay = n.near = true;
          if (q.redirectOnly || !q.protect || q.held.empty()) return n;
          n.action = Action::Block;
          n.why = Why::WrongItem;
          return n;
        }
        if (auto c = chooseClick(w, cell, canClick, -1, airOk(cell), hasBlock)) {
          if (!c->exact && (exactSoon(w, cell) || supportPending(w, cell))) continue; // 先放它要贴着的那格
          if (const int need = bedFacing(w); need >= 0 && q.facing >= 0 && q.facing != need) continue;
          Decision n;
          n.action = Action::Redirect;
          n.target = cell;
          n.palette = i;
          n.item = item;
          n.click = *c;
          n.onRay = n.near = true;
          return n;
        }
      }
  }

  // 没有目标格：原版会放在点中方块的那一面外面。在投影里就看放得对不对。
  if (!q.hitBlock || q.redirectOnly || !q.protect || q.held.empty()) return d;
  if (const auto *hitName = world(q.hit.x, q.hit.y, q.hit.z)) {
    if (isInteractive(*hitName)) return d; // 开箱子、按按钮
    // 叠进点中的方块（第二块半砖、更多蜡烛……）：那一格要的就是手上的东西。
    if (const int hi = at(q.hit); hi >= 0 && heldItemFor(palette[std::size_t(hi)]).first == q.held &&
                                  runningName(*hitName) != runningName(palette[std::size_t(hi)].name))
      return d;
  }
  if (q.hitFace < 0 || q.hitFace > 5) return d;
  const Vec3i p{q.hit.x + kFaceDir[q.hitFace][0], q.hit.y + kFaceDir[q.hitFace][1], q.hit.z + kFaceDir[q.hitFace][2]};
  const int pi = at(p);
  if (pi < 0) return d; // 投影外面
  if (const auto *pName = world(p.x, p.y, p.z); pName && !isReplaceable(*pName)) return d; // 已经有方块
  const auto &pw = palette[std::size_t(pi)];
  d.target = p;
  d.palette = pi;
  if (pw.isAir()) {
    d.action = Action::Block;
    d.why = Why::WantsAir;
    return d;
  }
  if (const auto family = liquidFamily(pw.name); !family.empty()) { // 水、岩浆：只能用桶
    d.item = "minecraft:" + std::string(family) + "_bucket";
    if (q.held != d.item) {
      d.action = Action::Block;
      d.why = Why::WantsLiquid;
    }
    return d;
  }
  d.item = heldItemFor(pw).first;
  if (d.item.empty()) { // 活塞头、门的上半之类：自己会出来，放别的东西进去就堵上了
    d.action = Action::Block;
    d.why = Why::Follows;
    return d;
  }
  if (q.held != d.item) {
    d.action = Action::Block;
    d.why = Why::WrongItem;
    return d;
  }
  if (const int need = bedFacing(pw); need >= 0 && q.facing >= 0 && q.facing != need) {
    d.action = Action::Block;
    d.why = Why::FaceBed;
    return d;
  }
  // 东西对：按投影的方向放（必要时换一个邻居点）。
  if (auto c = chooseClick(pw, p, canClick, q.hitFace, false, hasBlock)) {
    if (!c->exact && !q.canFix && exactSoon(pw, p)) {
      d.action = Action::Block;
      d.why = Why::WaitSupport;
      return d;
    }
    d.action = Action::Redirect;
    d.click = *c;
  } else if (noFloor(pw, p)) {
    d.action = Action::Block;
    d.why = Why::NoFloor;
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
         n == "observer" || n == "lever" || n.ends_with("_button") || n == "tripwire_hook" || n == "lightning_rod" ||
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
