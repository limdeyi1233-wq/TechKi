#include "render/Shapes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <string>

#include "schematic/Neighbours.h"

namespace lamium::render {

namespace {

using schematic::BlockSpec;

std::string_view shortName(std::string_view n) {
  constexpr std::string_view kNs = "minecraft:";
  return n.substr(0, kNs.size()) == kNs ? n.substr(kNs.size()) : n;
}

bool has(std::string_view s, std::string_view part) { return s.find(part) != std::string_view::npos; }

int intState(const BlockSpec &b, std::string_view key, int def = 0) {
  auto it = b.states.find(key);
  if (it == b.states.end() || !std::holds_alternative<std::int32_t>(it->second)) return def;
  return std::clamp(std::get<std::int32_t>(it->second), -1000, 1000); // a damaged file may have any number
}

std::string strState(const BlockSpec &b, std::string_view key) {
  auto it = b.states.find(key);
  if (it == b.states.end() || !std::holds_alternative<std::string>(it->second)) return {};
  return std::get<std::string>(it->second);
}

// ---- boxes, in sixteenths ----

struct Box {
  int x0, y0, z0, x1, y1, z1;
};

// Faces: 0 up (+y), 1 down (-y), 2 north (-z), 3 south (+z), 4 west (-x), 5 east (+x).
constexpr int kAxis[6] = {1, 1, 2, 2, 0, 0};  // axis the face is across (0 x, 1 y, 2 z)
constexpr int kRectA[6] = {0, 0, 0, 0, 2, 2}; // first axis of the face's rectangle
constexpr int kRectB[6] = {2, 2, 1, 1, 1, 1}; // second axis
constexpr bool kPositive[6] = {true, false, false, true, false, true};

int lo(const Box &b, int axis) { return axis == 0 ? b.x0 : axis == 1 ? b.y0 : b.z0; }
int hi(const Box &b, int axis) { return axis == 0 ? b.x1 : axis == 1 ? b.y1 : b.z1; }

struct Rect {
  int a0, a1, b0, b1;
};

/** r minus c (c inside r): up to four rectangles. */
void subtract(const Rect &r, const Rect &c, std::vector<Rect> &out) {
  if (c.a0 > r.a0) out.push_back({r.a0, c.a0, r.b0, r.b1});
  if (c.a1 < r.a1) out.push_back({c.a1, r.a1, r.b0, r.b1});
  if (c.b0 > r.b0) out.push_back({c.a0, c.a1, r.b0, c.b0});
  if (c.b1 < r.b1) out.push_back({c.a0, c.a1, c.b1, r.b1});
}

Quad faceQuad(int d, int plane16, const Rect &r) {
  const double p = plane16 / 16.0, a0 = r.a0 / 16.0, a1 = r.a1 / 16.0, b0 = r.b0 / 16.0, b1 = r.b1 / 16.0;
  Quad q;
  switch (d) {
  case 0: // up: x = a, z = b
    q.o = {a0, p, b0}, q.u = {a1 - a0, 0, 0}, q.v = {0, 0, b1 - b0}, q.n = {0, 1, 0};
    q.t0u = float(a0), q.t0v = float(b0), q.t1u = float(a1), q.t1v = float(b1);
    q.tex = TexFace::Up, q.shade = 1.0f;
    break;
  case 1: // down
    q.o = {a0, p, b1}, q.u = {a1 - a0, 0, 0}, q.v = {0, 0, b0 - b1}, q.n = {0, -1, 0};
    q.t0u = float(a0), q.t0v = float(1 - b1), q.t1u = float(a1), q.t1v = float(1 - b0);
    q.tex = TexFace::Down, q.shade = 0.5f;
    break;
  case 2: // north: x = a, y = b
    q.o = {a1, b1, p}, q.u = {a0 - a1, 0, 0}, q.v = {0, b0 - b1, 0}, q.n = {0, 0, -1};
    q.t0u = float(1 - a1), q.t0v = float(1 - b1), q.t1u = float(1 - a0), q.t1v = float(1 - b0);
    q.shade = 0.8f;
    break;
  case 3: // south
    q.o = {a0, b1, p}, q.u = {a1 - a0, 0, 0}, q.v = {0, b0 - b1, 0}, q.n = {0, 0, 1};
    q.t0u = float(a0), q.t0v = float(1 - b1), q.t1u = float(a1), q.t1v = float(1 - b0);
    q.shade = 0.8f;
    break;
  case 4: // west: z = a, y = b
    q.o = {p, b1, a0}, q.u = {0, 0, a1 - a0}, q.v = {0, b0 - b1, 0}, q.n = {-1, 0, 0};
    q.t0u = float(a0), q.t0v = float(1 - b1), q.t1u = float(a1), q.t1v = float(1 - b0);
    q.shade = 0.6f;
    break;
  default: // east
    q.o = {p, b1, a1}, q.u = {0, 0, a0 - a1}, q.v = {0, b0 - b1, 0}, q.n = {1, 0, 0};
    q.t0u = float(1 - a1), q.t0v = float(1 - b1), q.t1u = float(1 - a0), q.t1v = float(1 - b0);
    q.shade = 0.6f;
    break;
  }
  q.onSide = kPositive[d] ? plane16 == 16 : plane16 == 0;
  return q;
}

/** The faces of the boxes, without the parts pressed against another box of the shape. */
void addBoxes(Shape &s, const std::vector<Box> &boxes) {
  for (std::size_t i = 0; i < boxes.size(); i++) {
    const auto &b = boxes[i];
    for (int d = 0; d < 6; d++) {
      const int ax = kAxis[d], ra = kRectA[d], rb = kRectB[d];
      const int plane = kPositive[d] ? hi(b, ax) : lo(b, ax);
      std::vector<Rect> rects{{lo(b, ra), hi(b, ra), lo(b, rb), hi(b, rb)}};
      for (std::size_t j = 0; j < boxes.size() && !rects.empty(); j++) {
        if (j == i) continue;
        const auto &o = boxes[j];
        if ((kPositive[d] ? lo(o, ax) : hi(o, ax)) != plane) continue; // not touching this face
        std::vector<Rect> next;
        for (const auto &r : rects) {
          const Rect c{std::max(r.a0, lo(o, ra)), std::min(r.a1, hi(o, ra)), std::max(r.b0, lo(o, rb)),
                       std::min(r.b1, hi(o, rb))};
          if (c.a0 >= c.a1 || c.b0 >= c.b1) next.push_back(r);
          else subtract(r, c, next);
        }
        rects = std::move(next);
      }
      for (const auto &r : rects) s.quads.push_back(faceQuad(d, plane, r));
    }
  }
}

Shape boxes(std::vector<Box> list) {
  Shape s;
  addBoxes(s, list);
  return s;
}

Shape cube() {
  Shape s = boxes({{0, 0, 0, 16, 16, 16}});
  s.full = true;
  return s;
}

void flipY(Shape &s) {
  for (auto &q : s.quads) {
    q.o.y = 1 - q.o.y;
    q.u.y = -q.u.y;
    q.v.y = -q.v.y;
    q.n.y = -q.n.y;
    if (q.tex == TexFace::Up) q.tex = TexFace::Down;
    else if (q.tex == TexFace::Down) q.tex = TexFace::Up;
  }
}

// ---- flat and crossed quads ----

Quad flat(double y, TexFace tex) {
  Quad q;
  q.o = {0, y, 0}, q.u = {1, 0, 0}, q.v = {0, 0, 1}, q.n = {0, 1, 0};
  q.tex = tex;
  q.twoSided = true;
  return q;
}

Shape cross(double inset = 0.15) {
  Shape s;
  const double w = 1 - 2 * inset;
  Quad a;
  a.o = {inset, 1, inset}, a.u = {w, 0, w}, a.v = {0, -1, 0};
  a.n = {std::sqrt(0.5), 0, -std::sqrt(0.5)};
  a.twoSided = true;
  a.shade = 0.9f;
  Quad b = a;
  b.o = {inset, 1, 1 - inset}, b.u = {w, 0, -w};
  b.n = {std::sqrt(0.5), 0, std::sqrt(0.5)};
  s.quads = {a, b};
  return s;
}

/** A quad flat against the inside of one side: 0 north, 1 south, 2 west, 3 east. */
Quad wallQuad(int side) {
  constexpr double e = 1.0 / 16;
  Quad q;
  q.v = {0, -1, 0};
  q.twoSided = true;
  q.shade = 0.8f;
  switch (side) {
  case 0: q.o = {1, 1, e}, q.u = {-1, 0, 0}, q.n = {0, 0, 1}; break;
  case 1: q.o = {0, 1, 1 - e}, q.u = {1, 0, 0}, q.n = {0, 0, -1}; break;
  case 2: q.o = {e, 1, 0}, q.u = {0, 0, 1}, q.n = {1, 0, 0}; break;
  default: q.o = {1 - e, 1, 1}, q.u = {0, 0, -1}, q.n = {-1, 0, 0}; break;
  }
  return q;
}

// ---- blocks ----

bool isRailName(std::string_view n) {
  return n == "rail" || n == "golden_rail" || n == "detector_rail" || n == "activator_rail";
}

Shape rail(const BlockSpec &b, std::string_view n) {
  const int dir = intState(b, "rail_direction");
  // rail: straight texture on the sides, curved one on top; powered rails: lit texture on top.
  const TexFace straight = TexFace::Side;
  const TexFace other = TexFace::Up;
  const bool curve = n == "rail" && dir >= 6;
  const TexFace tex = curve ? other : (n != "rail" && intState(b, "rail_data_bit") ? other : straight);
  constexpr double h = 1.0 / 16;
  Shape s;
  Quad q = flat(h, tex);
  int turns = 0;
  if (dir == 4 || dir == 2 || dir == 3) { // rising toward the north, then turned to east / west
    q.o = {0, 1 + h, 0}, q.v = {0, -1, 1}, q.n = {0, std::sqrt(0.5), std::sqrt(0.5)};
    turns = dir == 4 ? 0 : dir == 2 ? 1 : 3;
  } else if (dir == 5) {
    q.o = {0, h, 0}, q.v = {0, 1, 1}, q.n = {0, std::sqrt(0.5), -std::sqrt(0.5)};
  } else if (dir == 1) {
    turns = 1;
  } else if (curve) {
    turns = dir - 6; // the texture joins south and east (6); then south-west, north-west, north-east
  }
  s.quads.push_back(q);
  transformShape(s, false, false, turns);
  return s;
}

bool isCrossName(std::string_view n) {
  static constexpr std::array<std::string_view, 68> kNames = {
      "dandelion", "poppy", "blue_orchid", "allium", "azure_bluet", "red_tulip", "orange_tulip", "white_tulip",
      "pink_tulip", "oxeye_daisy", "cornflower", "lily_of_the_valley", "wither_rose", "torchflower",
      "closed_eyeblossom", "open_eyeblossom", "red_flower", "yellow_flower", "short_grass", "tallgrass", "fern",
      "deadbush", "short_dry_grass", "tall_dry_grass", "bush", "firefly_bush", "brown_mushroom", "red_mushroom",
      "crimson_fungus", "warped_fungus", "crimson_roots", "warped_roots", "nether_sprouts", "wheat", "carrots",
      "potatoes", "beetroot", "sweet_berry_bush", "reeds", "sugar_cane", "bamboo_sapling", "web", "cobweb",
      "seagrass", "kelp", "hanging_roots", "cave_vines", "cave_vines_body_with_berries",
      "cave_vines_head_with_berries", "weeping_vines", "twisting_vines", "torchflower_crop", "pitcher_crop",
      "double_plant", "tall_grass", "large_fern", "sunflower", "lilac", "rose_bush", "peony", "pitcher_plant",
      "nether_wart", "pointed_dripstone", "mangrove_propagule", "golden_dandelion", "cactus_flower",
      "small_dripleaf_block", "pale_hanging_moss"};
  for (auto k : kNames)
    if (n == k) return true;
  if (n.ends_with("_stem")) // melon and pumpkin stems, not the nether logs or mushroom stems
    return !has(n, "mushroom") && !has(n, "crimson") && !has(n, "warped");
  if (n == "fire" || n == "soul_fire") return true;
  return n.ends_with("sapling") || n.ends_with("_coral") || n.ends_with("_coral_fan") || n.ends_with("_coral_wall_fan") ||
         n.starts_with("coral_fan") || n.ends_with("amethyst_bud") || n == "amethyst_cluster" || n == "ice_crystal";
}

bool isTorchName(std::string_view n) { return n == "torch" || n.ends_with("_torch") || n.starts_with("colored_torch"); }

/** Facing (0 east, 1 south, 2 west, 3 north) from a door's direction state. */
int doorFacing(const BlockSpec &b) {
  auto c = strState(b, "minecraft:cardinal_direction");
  if (!c.empty()) // converted from the door's direction like other legacy directions (south 0 … east 3)
    return c == "south" ? 0 : c == "west" ? 1 : c == "north" ? 2 : 3;
  return intState(b, "direction") & 3;
}

/** Facing east, closed: against the west side; open: turned toward the hinge. Then turned to the facing. */
Shape door(const BlockSpec &b) {
  const int facing = doorFacing(b);
  const bool open = intState(b, "open_bit"), right = intState(b, "door_hinge_bit");
  int side = 0;
  if (open) side = right ? 3 : 1; // south side for a right hinge, north for a left one
  Shape s = boxes({{0, 0, 0, 3, 16, 16}});
  transformShape(s, false, false, (facing + side) & 3);
  // blocks.json has the lower half's picture under down, the upper one's under side; both have the hinges on the left.
  Vec3 hinge{0, 0, right ? 1.0 : 0.0};
  for (int i = 0; i < facing; i++) hinge = {1 - hinge.z, 0, hinge.x};
  const auto away = [&](const Vec3 &p) { return std::abs(p.x - hinge.x) + std::abs(p.z - hinge.z); };
  for (auto &q : s.quads) {
    q.tex = intState(b, "upper_block_bit") ? TexFace::Side : TexFace::Down;
    const bool wide = q.n.y == 0 && std::abs(q.u.x) + std::abs(q.u.z) > 0.5;
    if (wide && away(q.o) > away({q.o.x + q.u.x, 0, q.o.z + q.u.z})) std::swap(q.t0u, q.t1u);
  }
  return s;
}

/** Trapdoor direction: 0 east, 1 west, 2 south, 3 north (facing). Open: against the side away from it. */
Shape trapdoor(const BlockSpec &b) {
  if (!intState(b, "open_bit")) {
    Shape s = boxes({{0, 0, 0, 16, 3, 16}});
    if (intState(b, "upside_down_bit")) flipY(s);
    return s;
  }
  Shape s = boxes({{0, 0, 0, 3, 16, 16}}); // facing east: west side
  constexpr int kTurns[4] = {0, 2, 1, 3};
  transformShape(s, false, false, kTurns[intState(b, "direction") & 3]);
  return s;
}

Shape stairs(const BlockSpec &b) {
  // weirdo_direction 0: the high half is east. At a corner only its left or right half stays high (outer), or that
  // side of the low half is high too (inner); left of east is north.
  const auto corner = strState(b, "minecraft:corner");
  const int z = corner.ends_with("_left") ? 0 : 8, rest = 8 - z;
  std::vector<Box> list;
  if (corner.starts_with("outer")) list = {{0, 0, 0, 8, 8, 16}, {8, 0, z, 16, 16, z + 8}, {8, 0, rest, 16, 8, rest + 8}};
  else if (corner.starts_with("inner")) list = {{8, 0, 0, 16, 16, 16}, {0, 0, z, 8, 16, z + 8}, {0, 0, rest, 8, 8, rest + 8}};
  else list = {{0, 0, 0, 8, 8, 16}, {8, 0, 0, 16, 16, 16}};
  Shape s = boxes(std::move(list));
  constexpr int kTurns[4] = {0, 2, 1, 3}; // east, west, south, north
  transformShape(s, false, false, kTurns[intState(b, "weirdo_direction") & 3]);
  if (intState(b, "upside_down_bit")) flipY(s);
  return s;
}

/** Turns from north for a facing_direction (2 north, 3 south, 4 west, 5 east). */
int turnsFromNorth(int facing) {
  switch (facing) {
  case 3: return 2;
  case 4: return 3;
  case 5: return 1;
  default: return 0;
  }
}

Shape wall(const BlockSpec &b) {
  std::vector<Box> list;
  const bool postBit = intState(b, "wall_post_bit", 1);
  auto type = [&](const char *side) { return strState(b, std::string("wall_connection_type_") + side); };
  const auto n = type("north"), s = type("south"), w = type("west"), e = type("east");
  auto height = [](const std::string &t) { return t == "tall" ? 16 : 14; };
  const bool post = postBit || (n.empty() && s.empty() && w.empty() && e.empty());
  if (post) list.push_back({4, 0, 4, 12, 16, 12});
  const int near = post ? 4 : 8, far = 16 - near; // a straight piece has no post: its sides meet in the middle
  if (!n.empty() && n != "none") list.push_back({5, 0, 0, 11, height(n), near});
  if (!s.empty() && s != "none") list.push_back({5, 0, far, 11, height(s), 16});
  if (!w.empty() && w != "none") list.push_back({0, 0, 5, near, height(w), 11});
  if (!e.empty() && e != "none") list.push_back({far, 0, 5, 16, height(e), 11});
  if (!postBit && list.empty()) list.push_back({4, 0, 4, 12, 16, 12});
  return boxes(list);
}

Shape fence(Family f, const ConnectFn &connects) {
  std::vector<Box> list;
  const bool pane = f == Family::Pane;
  if (pane) list.push_back({7, 0, 7, 9, 16, 9});
  else list.push_back({6, 0, 6, 10, 16, 10});
  auto arm = [&](int dx, int dz) {
    if (!connects || !connects(dx, dz)) return;
    const int x0 = dx < 0 ? 0 : dx > 0 ? (pane ? 9 : 10) : 7, x1 = dx < 0 ? (pane ? 7 : 6) : dx > 0 ? 16 : 9;
    const int z0 = dz < 0 ? 0 : dz > 0 ? (pane ? 9 : 10) : 7, z1 = dz < 0 ? (pane ? 7 : 6) : dz > 0 ? 16 : 9;
    if (pane) {
      list.push_back({x0, 0, z0, x1, 16, z1});
    } else {
      list.push_back({x0, 12, z0, x1, 15, z1});
      list.push_back({x0, 6, z0, x1, 9, z1});
    }
  };
  arm(0, -1), arm(0, 1), arm(-1, 0), arm(1, 0);
  return boxes(list);
}

Shape chorusPlant(const ConnectFn &connects) {
  std::vector<Box> list{{4, 0, 4, 12, 16, 12}};
  if (connects && connects(0, -1)) list.push_back({4, 4, 0, 12, 12, 4});
  if (connects && connects(0, 1)) list.push_back({4, 4, 12, 12, 12, 16});
  if (connects && connects(-1, 0)) list.push_back({0, 4, 4, 4, 12, 12});
  if (connects && connects(1, 0)) list.push_back({12, 4, 4, 16, 12, 12});
  return boxes(list);
}

/** Threads from the middle to the sides it joins (alone: a cross), twice as wide as the game's, to be seen. */
Shape tripWire(const BlockSpec &b, const ConnectFn &connects) {
  Shape s;
  const double y = (intState(b, "suspended_bit") ? 3.5 : 1.5) / 16;
  const auto arm = [&](int dx, int dz) {
    Quad q = flat(y, TexFace::Up);
    q.o = {dx < 0 ? 0 : dx > 0 ? 0.5 : 7.0 / 16, y, dz < 0 ? 0 : dz > 0 ? 0.5 : 7.0 / 16};
    q.u = {dx ? 0.5 : 0, 0, dz ? 0.5 : 0}, q.v = {dz ? 2.0 / 16 : 0, 0, dx ? 2.0 / 16 : 0};
    q.t0u = dx + dz < 0 ? 0 : 0.5f, q.t1u = q.t0u + 0.5f, q.t1v = 0.25f;
    s.quads.push_back(q);
  };
  constexpr int kDx[4] = {0, 1, 0, -1}, kDz[4] = {-1, 0, 1, 0};
  for (int i = 0; i < 4 && connects; i++)
    if (connects(kDx[i], kDz[i])) arm(kDx[i], kDz[i]);
  if (s.quads.empty())
    for (int i = 0; i < 4; i++) arm(kDx[i], kDz[i]);
  return s;
}

/** Made for facing south, where its halves swing to when it opens. */
Shape fenceGate(const BlockSpec &b) {
  const auto c = strState(b, "minecraft:cardinal_direction");
  // The old direction: 0 south, 1 west, 2 north, 3 east.
  const int turns = c.empty() ? intState(b, "direction") & 3 : c == "west" ? 1 : c == "north" ? 2 : c == "east" ? 3 : 0;
  std::vector<Box> list{{0, 5, 7, 2, 16, 9}, {14, 5, 7, 16, 16, 9}};
  if (intState(b, "open_bit"))
    for (const int x : {0, 14}) {
      list.push_back({x, 6, 13, x + 2, 15, 15});
      for (const int y : {6, 12}) list.push_back({x, y, 9, x + 2, y + 3, 13});
    }
  else {
    list.push_back({6, 6, 7, 10, 15, 9});
    for (const int x : {2, 10})
      for (const int y : {6, 12}) list.push_back({x, y, 7, x + 4, y + 3, 9});
  }
  if (intState(b, "in_wall_bit"))
    for (auto &box : list) box.y0 -= 3, box.y1 -= 3;
  Shape s = boxes(list);
  transformShape(s, false, false, turns);
  return s;
}

/** Vines: a quad on each side they hang on (bits 1 south, 2 west, 4 north, 8 east). */
Shape vine(const BlockSpec &b) {
  const int bits = intState(b, "vine_direction_bits");
  Shape s;
  if (bits & 1) s.quads.push_back(wallQuad(1));
  if (bits & 2) s.quads.push_back(wallQuad(2));
  if (bits & 4) s.quads.push_back(wallQuad(0));
  if (bits & 8) s.quads.push_back(wallQuad(3));
  if (s.quads.empty()) s.quads.push_back(flat(1 - 1.0 / 16, TexFace::Side)); // only under a block
  return s;
}

// ---- textures of blocks that face somewhere ----

using IVec = std::array<int, 3>;
struct Mat {
  int m[3][3];
};

IVec mul(const Mat &a, const IVec &v) {
  IVec r{};
  for (int i = 0; i < 3; i++) r[std::size_t(i)] = a.m[i][0] * v[0] + a.m[i][1] * v[1] + a.m[i][2] * v[2];
  return r;
}

IVec mulT(const Mat &a, const IVec &v) { // by the inverse (the transpose)
  IVec r{};
  for (int i = 0; i < 3; i++) r[std::size_t(i)] = a.m[0][i] * v[0] + a.m[1][i] * v[1] + a.m[2][i] * v[2];
  return r;
}

Mat mul(const Mat &a, const Mat &b) {
  Mat r{};
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
  return r;
}

IVec neg(const IVec &v) { return {-v[0], -v[1], -v[2]}; }

/** Quarter turns about the x axis: north (-z) goes up. */
Mat turnX(int k) {
  Mat r{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
  for (int i = 0; i < (k & 3); i++) r = mul(Mat{{{1, 0, 0}, {0, 0, -1}, {0, 1, 0}}}, r);
  return r;
}

/** Quarter turns about the y axis, clockwise seen from above (north goes east), like transformShape. */
Mat turnY(int k) {
  Mat r{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
  for (int i = 0; i < (k & 3); i++) r = mul(Mat{{{0, 0, -1}, {0, 1, 0}, {1, 0, 0}}}, r);
  return r;
}

// Faces in faceQuad's order: up, down, north, south, west, east.
constexpr IVec kFaceDir[6] = {{0, 1, 0}, {0, -1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}};
// Where the top and the right of the texture are on each face (as faceQuad lays it).
constexpr IVec kTexUp[6] = {{0, 0, -1}, {0, 0, 1}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}};
constexpr IVec kTexRight[6] = {{1, 0, 0}, {1, 0, 0}, {-1, 0, 0}, {1, 0, 0}, {0, 0, 1}, {0, 0, -1}};

int faceOf(const IVec &v) {
  for (int d = 0; d < 6; d++)
    if (kFaceDir[d] == v) return d;
  return -1;
}

/** A turn taking direction `from` to `to`: about x first, then about y (like a block model's x and y). */
Mat pointing(const IVec &from, const IVec &to) {
  for (int kx = 0; kx < 4; kx++)
    for (int ky = 0; ky < 4; ky++) {
      const Mat r = mul(turnY(ky), turnX(kx));
      if (mul(r, from) == to) return r;
    }
  return turnX(0);
}

/** The turn taking north to front and up to top (at right angles). */
Mat standing(const IVec &front, const IVec &top) {
  const IVec south = neg(front);
  const IVec east{top[1] * south[2] - top[2] * south[1], top[2] * south[0] - top[0] * south[2], top[0] * south[1] - top[1] * south[0]};
  return {{{east[0], top[0], south[0]}, {east[1], top[1], south[1]}, {east[2], top[2], south[2]}}};
}

/** Direction of "north", "up", …; {0, 0, 0} for anything else. */
IVec namedDir(std::string_view n) {
  if (n == "down") return kFaceDir[1];
  if (n == "up") return kFaceDir[0];
  if (n == "north") return kFaceDir[2];
  if (n == "south") return kFaceDir[3];
  if (n == "west") return kFaceDir[4];
  if (n == "east") return kFaceDir[5];
  return {0, 0, 0};
}

/** facing_direction: 0 down, 1 up, 2 north, 3 south, 4 west, 5 east. */
IVec facingDir(int v) {
  constexpr std::string_view kNames[6] = {"down", "up", "north", "south", "west", "east"};
  return v >= 0 && v < 6 ? namedDir(kNames[v]) : IVec{0, 0, 0};
}

/** Where a block faces: its cardinal or facing direction state, else the old direction (0 south … 3 east). */
IVec facingOf(const BlockSpec &b) {
  for (const char *key : {"minecraft:cardinal_direction", "minecraft:facing_direction"})
    if (auto s = strState(b, key); !s.empty()) return namedDir(s);
  if (const int f = intState(b, "facing_direction", -1); f >= 0) return facingDir(f);
  if (const int d = intState(b, "direction", -1); d >= 0) {
    constexpr std::string_view kNames[4] = {"south", "west", "north", "east"};
    return namedDir(kNames[d & 3]);
  }
  return {0, 0, 0};
}

/** Quarters clockwise a picture on a face (faceQuad's order) is turned to have its top to `up`. */
std::uint8_t pictureTurn(int face, const IVec &up) {
  return up == kTexUp[face] ? 0 : up == kTexRight[face] ? 1 : up == neg(kTexUp[face]) ? 2 : 3;
}

/** How far the pictures of a model's faces (faceQuad's order) are turned on it already, in quarters clockwise. */
using Turned = std::array<int, 6>;

/**
 * Gives every axis-aligned quad the texture of the model face it shows once the model is turned by r, and turns
 * the texture with it. faceTex: model face (faceQuad's order) -> texture.
 */
template <class F> void orient(Shape &s, const Mat &r, F faceTex, const Turned &turned = {}) {
  for (auto &q : s.quads) {
    const IVec n{int(std::lround(q.n.x)), int(std::lround(q.n.y)), int(std::lround(q.n.z))};
    const int world = faceOf(n);
    if (world < 0 || std::abs(q.n.x) + std::abs(q.n.y) + std::abs(q.n.z) > 1.01) continue;
    const int model = faceOf(mulT(r, n));
    if (model < 0) continue;
    q.tex = faceTex(model);
    q.texRot = std::uint8_t((pictureTurn(world, mul(r, kTexUp[model])) + turned[std::size_t(model)]) & 3);
  }
}

/** The texture blocks.json names after a model face (faceQuad's order). */
TexFace namedFace(int face) {
  constexpr TexFace kNamed[6] = {TexFace::Up, TexFace::Down, TexFace::North, TexFace::South, TexFace::West, TexFace::East};
  return kNamed[face];
}

bool isFrontBlock(std::string_view n) {
  static constexpr std::array<std::string_view, 19> kNames = {
      "furnace", "lit_furnace", "blast_furnace", "lit_blast_furnace", "smoker", "lit_smoker", "chest",
      "trapped_chest", "ender_chest", "carved_pumpkin", "lit_pumpkin", "lectern", "vault", "beehive", "bee_nest",
      "loom", "observer", "dispenser", "dropper"};
  for (auto k : kNames)
    if (n == k) return true;
  return n.ends_with("copper_chest");
}

/** Textures by where the block faces, for blocks with a front, pistons, barrels, logs, repeaters. */
void orientTextures(Shape &s, const BlockSpec &b, std::string_view n) {
  constexpr IVec kUp{0, 1, 0}, kSouth{0, 0, 1};
  if (n == "piston" || n == "sticky_piston") { // the head; facing_direction is reversed east-west and north-south
    const int f = intState(b, "facing_direction", 1);
    constexpr int kHead[6] = {0, 1, 3, 2, 5, 4};
    const IVec head = facingDir(f >= 0 && f < 6 ? kHead[f] : 1);
    orient(s, pointing(kUp, head), [](int m) { return m == 0 ? TexFace::Up : m == 1 ? TexFace::Down : TexFace::Side; });
    return;
  }
  if (n == "calibrated_sculk_sensor") { // the side it is given a signal on, at its back, is blocks.json's south
    IVec back = facingOf(b);
    for (int &v : back) v = -v;
    if (back == IVec{0, 0, 0}) back = kSouth;
    Shape box = std::move(s);
    const Quad crystal = box.quads.back();
    box.quads.pop_back();
    orient(box, pointing(kSouth, back), [](int m) { return m == 0 ? TexFace::Up : m == 1 ? TexFace::Down : m == 3 ? TexFace::South : TexFace::East; });
    box.quads.push_back(crystal);
    s = std::move(box);
    return;
  }
  if (n == "barrel") { // the lid: blocks.json has it on the north, the bottom south
    const int f = intState(b, "facing_direction", 1);
    orient(s, pointing(kUp, facingDir(f)), [](int m) { return m == 0 ? TexFace::North : m == 1 ? TexFace::South : TexFace::East; },
           {0, f > 1 ? 2 : 0});
    return;
  }
  if (n.ends_with("command_block")) { // the arrows on its sides point to the front; up has a conditional one's sides
    const bool conditional = intState(b, "conditional_bit");
    if (const IVec front = facingOf(b); front != IVec{0, 0, 0})
      orient(s, pointing(kUp, front), [&](int m) {
        return m == 0 ? TexFace::North : m == 1 ? TexFace::South : conditional ? TexFace::Up : TexFace::East;
      });
    return;
  }
  if (n == "crafter") {
    const auto way = strState(b, "orientation"); // "north_up": the front to the north, its top up
    const auto cut = way.find('_');
    if (cut == std::string::npos) return;
    const IVec front = namedDir(way.substr(0, cut));
    IVec top = namedDir(way.substr(cut + 1));
    if (front == kUp) top = neg(top); // the game draws "up_east" with the top to the west
    if (front != IVec{0, 0, 0} && top != IVec{0, 0, 0}) orient(s, standing(front, top), namedFace, {2});
    return;
  }
  if (n == "jigsaw") { // its lock is up, or north, turned clockwise as one sees the front; the arrows on its sides point to the front
    const IVec front = facingOf(b);
    if (front == IVec{0, 0, 0}) return;
    IVec top = front[1] == 0 ? kUp : IVec{0, 0, -1};
    for (int i = 0; i < (intState(b, "rotation") & 3); i++)
      top = {top[1] * front[2] - top[2] * front[1], top[2] * front[0] - top[0] * front[2], top[0] * front[1] - top[1] * front[0]};
    orient(s, standing(front, top), namedFace, {0, 2, 0, 0, 3, 1});
    return;
  }
  if (n == "crafting_table" || n == "cartography_table" || n == "fletching_table" || n == "smithing_table" || n == "dried_kelp_block" ||
      n.ends_with("mushroom_block") || n == "mushroom_stem") { // the sides differ, and never turn
    orient(s, turnX(0), namedFace);
    return;
  }
  if (isFrontBlock(n)) {
    const IVec front = facingOf(b);
    if (front == IVec{0, 0, 0}) return;
    const auto upright = [&s] { // the game names their pictures by where they face, and turns none
      for (auto &q : s.quads) q.texRot = 0;
    };
    if ((n == "dispenser" || n == "dropper") && front[1] != 0) { // up or down: the round front, stone around
      orient(s, pointing(kUp, front), [](int m) { return m == 0 ? TexFace::East : TexFace::Up; });
      return upright();
    }
    if (n == "observer") { // front on the model's north; the arrows on its top and bottom point to its back
      orient(s, standing(front, front[1] ? IVec{0, 0, -1} : kUp), [](int m) {
        return m == 0 ? TexFace::Up : m == 1 ? TexFace::Down : m == 2 ? TexFace::Front : m == 3 ? TexFace::Back : TexFace::Beside;
      }, {2, 0, front[1] < 0 ? 2 : 0, front[1] > 0 ? 2 : 0, 0, 2});
      return;
    }
    orient(s, pointing(kSouth, front), [](int m) { // front on the model's south
      return m == 0 ? TexFace::Up : m == 1 ? TexFace::Down : m == 3 ? TexFace::Front : m == 2 ? TexFace::Back : TexFace::Beside;
    }, {n == "vault" ? 2 : 0, 2});
    if (n.ends_with("furnace") || n.ends_with("smoker") || n.ends_with("pumpkin") || n == "dispenser" || n == "dropper") upright();
    return;
  }
  if (const auto axis = strState(b, "pillar_axis"); axis == "x" || axis == "z")
    orient(s, pointing(kUp, axis == "x" ? IVec{1, 0, 0} : kSouth),
           [](int m) { return m == 0 ? TexFace::Up : m == 1 ? TexFace::Down : TexFace::Side; });
}

Shape plainShape(const BlockSpec &b, std::string_view n, const ConnectFn &connects);

// ---- small things: levers, buttons, signs, torches, candles… ----

/** A part of a texture, in sixteenths of it. */
struct Patch {
  int u0, v0, u1, v1;
};

/** A box that shows its own parts of a texture, not the ones at its place in the cell. */
void addPatched(Shape &s, const Box &b, Patch sides, Patch ends) {
  Shape one = boxes({b});
  for (auto &q : one.quads) {
    const auto &p = q.n.y == 0 ? sides : ends;
    q.t0u = float(p.u0) / 16, q.t0v = float(p.v0) / 16, q.t1u = float(p.u1) / 16, q.t1v = float(p.v1) / 16;
    s.quads.push_back(q);
  }
}

/** Where a face of a box takes its picture from. */
struct Skin {
  TexFace tex;
  Patch part;
};

void addSkinned(Shape &s, const Box &b, Skin sides, Skin top, Skin bottom) {
  Shape one = boxes({b});
  for (auto &q : one.quads) {
    const auto &k = q.n.y == 0 ? sides : q.n.y > 0 ? top : bottom;
    q.tex = k.tex;
    q.t0u = float(k.part.u0) / 16, q.t0v = float(k.part.v0) / 16, q.t1u = float(k.part.u1) / 16, q.t1v = float(k.part.v1) / 16;
    s.quads.push_back(q);
  }
}

/** An upright strip through the middle of the cell, 3 wide and turned 45 degrees one way or the other: chain links. */
void addLinks(Shape &s, double y0, double y1, bool other, TexFace tex, Patch part) {
  const double c = 1.5 * std::sqrt(0.5) / 16, k = std::sqrt(0.5);
  Quad q;
  q.o = {0.5 - c, y1 / 16, other ? 0.5 + c : 0.5 - c};
  q.u = {2 * c, 0, other ? -2 * c : 2 * c}, q.v = {0, (y0 - y1) / 16, 0};
  q.n = {k, 0, other ? k : -k};
  q.tex = tex;
  q.twoSided = true;
  q.shade = 0.9f;
  q.t0u = float(part.u0) / 16, q.t0v = float(part.v0) / 16, q.t1u = float(part.u1) / 16, q.t1v = float(part.v1) / 16;
  s.quads.push_back(q);
}

void append(Shape &s, const Shape &more) { s.quads.insert(s.quads.end(), more.quads.begin(), more.quads.end()); }

void move(Shape &s, double x, double y, double z) {
  for (auto &q : s.quads) q.o = {q.o.x + x / 16, q.o.y + y / 16, q.o.z + z / 16}, q.onSide = false;
}

/** Turns the shape about the x (0), y (1) or z axis (2) through a point (in sixteenths), counter-clockwise seen from +. */
void tilt(Shape &s, int axis, double x, double y, double z, double degrees) {
  const double c = std::cos(degrees * 3.14159265358979 / 180), n = std::sin(degrees * 3.14159265358979 / 180);
  const Vec3 at{x / 16, y / 16, z / 16};
  const auto turn = [&](const Vec3 &v) -> Vec3 {
    if (axis == 0) return {v.x, v.y * c - v.z * n, v.y * n + v.z * c};
    if (axis == 1) return {v.x * c + v.z * n, v.y, v.z * c - v.x * n};
    return {v.x * c - v.y * n, v.x * n + v.y * c, v.z};
  };
  for (auto &q : s.quads) {
    const auto o = turn({q.o.x - at.x, q.o.y - at.y, q.o.z - at.z});
    q.o = {o.x + at.x, o.y + at.y, o.z + at.z};
    q.u = turn(q.u), q.v = turn(q.v), q.n = turn(q.n);
    q.onSide = false;
  }
}

/** Made for facing north: turned to the facing_direction (2 north … 5 east). */
Shape facing(Shape s, int direction) {
  transformShape(s, false, false, turnsFromNorth(direction));
  return s;
}

/** Made for facing north: turned to an old direction (0 south, 1 west, 2 north, 3 east). */
Shape directed(Shape s, int direction) {
  transformShape(s, false, false, (direction + 2) & 3);
  return s;
}

/** Made for facing south: turned by sixteenths of a circle, clockwise seen from above (signs and banners standing). */
Shape turned(Shape s, int sixteenths) {
  if (sixteenths & 3) tilt(s, 1, 8, 8, 8, -22.5 * sixteenths);
  else transformShape(s, false, false, sixteenths / 4);
  return s;
}

/** The second box of these darker: seen as another part, where both have one texture. */
Shape twoParts(const Box &main, const Box &other) {
  Shape s = boxes({main, other});
  const auto n = boxes({main}).quads.size() - 1; // the side they touch on is left out
  for (std::size_t i = s.quads.size() - n; i < s.quads.size(); i++) s.quads[i].shade *= 0.6f;
  return s;
}

/** A shulker box: the lid, and under it a stripe of the box, darker, so that one sees where it opens to. */
Shape shulkerBox(int opensTo) {
  static constexpr Box kLid[6] = {{0, 0, 0, 16, 12, 16}, {0, 4, 0, 16, 16, 16}, {0, 0, 0, 16, 16, 12},
                                  {0, 0, 4, 16, 16, 16}, {0, 0, 0, 12, 16, 16}, {4, 0, 0, 16, 16, 16}};
  static constexpr Box kBox[6] = {{0, 12, 0, 16, 16, 16}, {0, 0, 0, 16, 4, 16}, {0, 0, 12, 16, 16, 16},
                                  {0, 0, 0, 16, 16, 4},   {12, 0, 0, 16, 16, 16}, {0, 0, 0, 4, 16, 16}};
  if (opensTo < 0 || opensTo > 5) return cube();
  Shape s = twoParts(kLid[opensTo], kBox[opensTo]);
  s.full = true;
  return s;
}

/** Pressed against the block it is on; facing_direction is where it sticks out to. */
Shape button(const BlockSpec &b) {
  const int deep = intState(b, "button_pressed_bit") ? 1 : 2, f = intState(b, "facing_direction", 1);
  if (f == 0) return boxes({{5, 16 - deep, 6, 11, 16, 10}});
  if (f == 1) return boxes({{5, 0, 6, 11, deep, 10}});
  return facing(boxes({{5, 6, 16 - deep, 11, 10, 16}}), f);
}

/**
 * The base and the stick, both in the wood of the texture's stick. On a wall it points up, switched on down; on the floor
 * and the ceiling south or east, switched on north or west.
 */
Shape lever(const BlockSpec &b) {
  const auto way = strState(b, "lever_direction");
  const bool wall = way == "north" || way == "south" || way == "west" || way == "east";
  Shape s, stick;
  addPatched(s, {5, 0, 4, 11, 3, 12}, {7, 8, 9, 14}, {7, 8, 9, 14});
  addPatched(stick, {7, 1, 7, 9, 11, 9}, {7, 6, 9, 16}, {7, 6, 9, 8});
  tilt(stick, 0, 8, 1, 8, intState(b, "open_bit") ? -45 : 45);
  append(s, stick);
  if (wall) { // from the floor onto the block in the south
    tilt(s, 0, 8, 8, 8, -90);
    return facing(s, way == "north" ? 2 : way == "south" ? 3 : way == "west" ? 4 : 5);
  }
  if (way.starts_with("down")) flipY(s);
  if (way.ends_with("east_west")) transformShape(s, false, false, 3);
  return s;
}

/** Standing, or leaning from the block torch_facing_direction names. */
Shape torch(const BlockSpec &b) {
  Shape s;
  addPatched(s, {7, 0, 7, 9, 10, 9}, {7, 6, 9, 16}, {7, 6, 9, 8});
  const auto on = strState(b, "torch_facing_direction");
  const int turns = on == "west" ? 0 : on == "north" ? 1 : on == "east" ? 2 : on == "south" ? 3 : -1;
  if (turns < 0) return s;
  move(s, -8, 3.5, 0);
  tilt(s, 2, 0, 3.5, 8, -22.5);
  transformShape(s, false, false, turns);
  return s;
}

Shape sign(const BlockSpec &b, std::string_view n) {
  if (n.ends_with("hanging_sign")) {
    const std::vector<Box> board{{1, 0, 7, 15, 10, 9}, {3, 10, 7, 4, 16, 9}, {12, 10, 7, 13, 16, 9}};
    if (!intState(b, "hanging")) { // from a bar between two blocks
      Shape s = boxes(board);
      append(s, boxes({{0, 14, 6, 16, 16, 10}}));
      return facing(s, intState(b, "facing_direction", 2));
    }
    if (intState(b, "attached_bit")) return turned(boxes(board), intState(b, "ground_sign_direction"));
    return facing(boxes(board), intState(b, "facing_direction", 2));
  }
  if (n.ends_with("wall_sign")) return facing(boxes({{0, 4, 14, 16, 12, 16}}), intState(b, "facing_direction", 2));
  return turned(boxes({{0, 8, 7, 16, 16, 9}, {7, 0, 7, 9, 8, 9}}), intState(b, "ground_sign_direction"));
}

/** What fits of it in the cell: the cloth in front of the pole, or against the wall. */
Shape banner(const BlockSpec &b, std::string_view n) {
  if (n == "wall_banner") return facing(boxes({{1, 0, 14, 15, 15, 16}}), intState(b, "facing_direction", 2));
  return turned(boxes({{7, 0, 7, 9, 16, 9}, {1, 1, 9, 15, 16, 10}}), intState(b, "ground_sign_direction"));
}

/** blocks.json has the bell's own faces under north, up and down, the bar's wood east and the posts' stone west. */
Shape bell(const BlockSpec &b) {
  Shape s;
  addSkinned(s, {5, 6, 5, 11, 13, 11}, {TexFace::North, {1, 0, 7, 7}}, {TexFace::Up, {1, 1, 7, 7}}, {TexFace::Down, {1, 1, 7, 7}});
  addSkinned(s, {4, 4, 4, 12, 6, 12}, {TexFace::North, {0, 7, 8, 9}}, {TexFace::Up, {0, 0, 8, 8}}, {TexFace::Down, {0, 0, 8, 8}});
  const auto bar = [&](const Box &box) {
    addSkinned(s, box, {TexFace::East, {2, 2, 14, 4}}, {TexFace::East, {2, 2, 14, 4}}, {TexFace::East, {2, 3, 14, 5}});
  };
  const auto on = strState(b, "attachment");
  if (on == "hanging") bar({7, 13, 7, 9, 16, 9});
  else if (on == "side") bar({7, 13, 0, 9, 15, 13}); // the block in the north
  else if (on == "multiple") bar({7, 13, 0, 9, 15, 16});
  else {
    bar({2, 13, 7, 14, 15, 9});
    for (const int x : {0, 14})
      addSkinned(s, {x, 0, 6, x + 2, 16, 10}, {TexFace::West, {0, 0, 4, 16}}, {TexFace::West, {0, 0, 2, 4}}, {TexFace::West, {0, 0, 2, 4}});
  }
  transformShape(s, false, false, intState(b, "direction"));
  return s;
}

/** The wheel's rim is blocks.json's up, its flat sides east; north has the pivots, down the legs. */
Shape grindstone(const BlockSpec &b) {
  const auto on = strState(b, "attachment");
  Shape s;
  const Skin rim{TexFace::Up, {0, 0, 8, 12}}, pivot{TexFace::North, {0, 0, 6, 6}}, pivotEdge{TexFace::North, {8, 0, 10, 6}};
  const bool wall = on == "side" || on == "multiple";
  addSkinned(s, wall ? Box{4, 2, 0, 12, 14, 12} : Box{4, 4, 2, 12, 16, 14}, rim, rim, rim);
  for (auto &q : s.quads)
    if (q.n.x != 0) q.tex = TexFace::East, q.t1u = 12.0f / 16;
  for (const int x : {2, 12}) {
    addSkinned(s, wall ? Box{x, 5, 3, x + 2, 11, 9} : Box{x, 7, 5, x + 2, 13, 11}, pivot, pivotEdge, pivotEdge);
    const Skin leg{TexFace::Down, {6, 9, 10, 16}}, end{TexFace::Down, {6, 9, 8, 13}};
    addSkinned(s, wall ? Box{x, 6, 9, x + 2, 10, 16} : Box{x, 0, 6, x + 2, 7, 10}, leg, end, end);
  }
  if (on == "hanging")
    for (auto &q : s.quads) // over like flipY, which would take other textures for top and bottom
      q.o.y = 1 - q.o.y, q.u.y = -q.u.y, q.v.y = -q.v.y, q.n.y = -q.n.y;
  return directed(s, intState(b, "direction"));
}

Shape lectern(const BlockSpec &b) {
  Shape s = boxes({{0, 0, 0, 16, 2, 16}, {4, 2, 4, 12, 14, 12}}), top = boxes({{0, 12, 3, 16, 16, 16}});
  tilt(top, 0, 8, 8, 8, -22.5); // down toward the reader
  append(s, top);
  const IVec front = facingOf(b);
  return facing(s, front[2] > 0 ? 3 : front[0] < 0 ? 4 : front[0] > 0 ? 5 : 2);
}

/**
 * The plate with its torches, whose places tell a repeater's delay and a comparator's way of working; Front has the
 * torch that is off, Back the one that is on. Made for the input in the south: the top of the plate's picture is the output.
 */
Shape repeater(const BlockSpec &b, std::string_view n) {
  Shape s = boxes({{0, 0, 0, 16, 2, 16}});
  const auto torch = [&](int x, int z, int height, bool on) {
    const TexFace tex = on ? TexFace::Back : TexFace::Front;
    addSkinned(s, {x, 2, z, x + 2, 2 + height, z + 2}, {tex, {7, 6, 9, 6 + height}}, {tex, {7, 6, 9, 8}}, {tex, {7, 6, 9, 8}});
  };
  const bool on = n.starts_with("powered");
  if (n.ends_with("repeater")) {
    torch(7, 2, 5, on);
    torch(7, 6 + 2 * std::clamp(intState(b, "repeater_delay"), 0, 3), 5, on);
  } else {
    const bool subtracts = intState(b, "output_subtract_bit"), lit = on || intState(b, "output_lit_bit");
    torch(7, 2, subtracts ? 5 : 2, subtracts); // down while it compares
    torch(4, 11, 5, lit), torch(10, 11, 5, lit);
  }
  const IVec in = facingOf(b);
  transformShape(s, false, false, in[0] < 0 ? 1 : in[2] < 0 ? 2 : in[0] > 0 ? 3 : 0);
  return s;
}

/** The same picture on every side: upright beside its front, above and below with its top to the back. */
Shape glazedTerracotta(const BlockSpec &b) {
  Shape s = cube();
  const IVec front = facingOf(b);
  for (auto &q : s.quads) {
    const int face = faceOf({int(std::lround(q.n.x)), int(std::lround(q.n.y)), int(std::lround(q.n.z))});
    IVec up = kTexUp[face];
    if (front[1] == 0 && face < 2 && front != IVec{0, 0, 0}) up = neg(front);
    else if (front[1] != 0 && face >= 4) up = {0, 0, front[1] < 0 ? -1 : 1}; // facing down or up, as only commands place it
    else if (front[1] > 0 && face >= 2) up = {0, -1, 0};
    q.texRot = pictureTurn(face, up);
  }
  return s;
}

/** The six places in its front one by one: with a book (Front) or without (North). */
Shape chiseledBookshelf(const BlockSpec &b) {
  Shape s = cube();
  const int front = faceOf(facingOf(b)), books = intState(b, "books_stored");
  if (front < 2) return s;
  std::erase_if(s.quads, [&](const Quad &q) {
    return faceOf({int(std::lround(q.n.x)), int(std::lround(q.n.y)), int(std::lround(q.n.z))}) == front;
  });
  for (auto &q : s.quads)
    if (q.n.y == 0) q.tex = TexFace::East;
    else q.texRot = pictureTurn(q.n.y > 0 ? 0 : 1, neg(kFaceDir[front])); // above and below with the top to the back
  constexpr int kColumns[4] = {0, 6, 11, 16};
  const bool fromHigh = front == 2 || front == 5; // where the left of the picture is
  for (int i = 0; i < 6; i++) {
    const int left = kColumns[i % 3], right = kColumns[i % 3 + 1], y = i < 3 ? 8 : 0;
    Quad q = faceQuad(front, kPositive[front] ? 16 : 0, {fromHigh ? 16 - right : left, fromHigh ? 16 - left : right, y, y + 8});
    q.tex = books >> i & 1 ? TexFace::Front : TexFace::North;
    s.quads.push_back(q);
  }
  return s;
}

/** Its picture fills ten sixteenths of the texture; blocks.json has the face under south. */
Shape driedGhast(const BlockSpec &b) {
  Shape s = boxes({{3, 0, 3, 13, 10, 13}});
  for (auto &q : s.quads) {
    q.tex = namedFace(faceOf({int(std::lround(q.n.x)), int(std::lround(q.n.y)), int(std::lround(q.n.z))}));
    q.t0u = q.t0v = 0, q.t1u = q.t1v = 10.0f / 16;
  }
  const IVec front = facingOf(b);
  transformShape(s, false, false, front[0] < 0 ? 1 : front[2] < 0 ? 2 : front[0] > 0 ? 3 : 0);
  return s;
}

/** The pod in the ground (its sides are blocks.json's north), out of it the plant: south its lower half, east the upper. */
Shape pitcherCrop(const BlockSpec &b) {
  const bool upper = intState(b, "upper_block_bit"), young = intState(b, "growth") < 1;
  Shape plant = cross();
  for (auto &q : plant.quads) q.tex = upper ? TexFace::East : TexFace::South;
  if (upper) return plant;
  Shape s = young ? boxes({{5, 0, 5, 11, 3, 11}}) : boxes({{3, 0, 3, 13, 5, 13}});
  for (auto &q : s.quads)
    if (q.n.y == 0) q.tex = TexFace::North;
  if (!young) append(s, plant);
  return s;
}

/** One half of it with the two legs at its end; made with the pillow to the north. */
Shape bed(const BlockSpec &b) {
  const int z = intState(b, "head_piece_bit") ? 0 : 13;
  Shape s = boxes({{0, 3, 0, 16, 9, 16}, {0, 0, z, 3, 3, z + 3}, {13, 0, z, 16, 3, z + 3}});
  for (auto &q : s.quads) q.tex = namedFace(faceOf({int(std::lround(q.n.x)), int(std::lround(q.n.y)), int(std::lround(q.n.z))}));
  return directed(s, intState(b, "direction"));
}

/** What a tub holds: flat between its walls, `height` sixteenths up. */
void fillTub(Shape &s, double height, TexFace tex) {
  Quad q = flat(height / 16, tex);
  q.o.x = q.o.z = 2.0 / 16, q.u.x = q.v.z = 12.0 / 16;
  q.t0u = q.t0v = 2.0f / 16, q.t1u = q.t1v = 14.0f / 16;
  s.quads.push_back(q);
}

/** A tub: walls 2 thick around a bottom, on the floor or on legs. */
Shape tub(bool legs) {
  const int y = legs ? 3 : 0, bottom = legs ? 4 : 2;
  std::vector<Box> list{{0, y, 0, 2, 16, 16}, {14, y, 0, 16, 16, 16}, {2, y, 0, 14, 16, 2}, {2, y, 14, 14, 16, 16},
                        {2, y, 2, 14, bottom, 14}};
  if (legs)
    for (const int x : {0, 12})
      for (const int z : {0, 12}) {
        list.push_back({x, 0, z ? 14 : 0, x + 4, 3, z ? 16 : 2});
        list.push_back({x ? 14 : 0, 0, z ? 12 : 2, x ? 16 : 2, 3, z ? 14 : 4});
      }
  return boxes(list);
}

/** The pod on the log its direction names; the texture of the youngest for all three sizes. */
Shape cocoa(const BlockSpec &b) {
  const int age = std::clamp(intState(b, "age"), 0, 2);
  Shape s;
  addPatched(s, {6 - age, 7 - 2 * age, 1, 10 + age, 12, 5 + 2 * age}, {11, 4, 15, 9}, {0, 0, 4, 4});
  return directed(s, intState(b, "direction"));
}

Shape candles(const BlockSpec &b) {
  static const std::vector<Box> kSets[4] = {{{7, 0, 7, 9, 6, 9}},
                                            {{9, 0, 6, 11, 6, 8}, {5, 0, 7, 7, 5, 9}},
                                            {{8, 0, 6, 10, 6, 8}, {5, 0, 7, 7, 5, 9}, {7, 0, 9, 9, 3, 11}},
                                            {{8, 0, 5, 10, 6, 7}, {5, 0, 5, 7, 5, 7}, {9, 0, 8, 11, 5, 10}, {6, 0, 8, 8, 3, 10}}};
  Shape s;
  for (const auto &box : kSets[std::clamp(intState(b, "candles"), 0, 3)]) addPatched(s, box, {0, 8, 2, 8 + box.y1}, {0, 6, 2, 8});
  return s;
}

Shape seaPickles(const BlockSpec &b) {
  static const std::vector<Box> kSets[4] = {{{6, 0, 6, 10, 6, 10}},
                                            {{3, 0, 3, 7, 6, 7}, {8, 0, 8, 12, 4, 12}},
                                            {{6, 0, 9, 10, 6, 13}, {2, 0, 2, 6, 4, 6}, {8, 0, 4, 12, 6, 8}},
                                            {{2, 0, 2, 6, 6, 6}, {9, 0, 10, 13, 4, 14}, {9, 0, 2, 13, 6, 6}, {2, 0, 8, 6, 7, 12}}};
  Shape s;
  for (const auto &box : kSets[std::clamp(intState(b, "cluster_count"), 0, 3)]) addPatched(s, box, {4, 5, 8, 11}, {4, 1, 8, 5});
  return s;
}

Shape turtleEggs(const BlockSpec &b) {
  static constexpr Box kEggs[4] = {{5, 0, 4, 9, 7, 8}, {1, 0, 7, 4, 5, 10}, {11, 0, 7, 14, 5, 10}, {6, 0, 9, 10, 4, 12}};
  const auto count = strState(b, "turtle_egg_count");
  const int eggs = count == "four_egg" ? 4 : count == "three_egg" ? 3 : count == "two_egg" ? 2 : 1;
  Shape s;
  for (int i = 0; i < eggs; i++) addPatched(s, kEggs[i], {1, 4, 5, 11}, {0, 0, 4, 4});
  return s;
}

Shape bamboo(const BlockSpec &b) {
  const int w = strState(b, "bamboo_stalk_thickness") == "thick" ? 3 : 2;
  Shape s;
  addPatched(s, {7, 0, 7, 7 + w, 16, 7 + w}, {0, 0, w, 16}, {13, 0, 13 + w, w});
  if (w == 3) move(s, -0.5, 0, -0.5);
  return s;
}

/** What stands in a pot (b.inside), out of the pot's earth. Which picture is whose: pictureInside. */
Shape potted(const BlockSpec &b) {
  constexpr TexFace kSide = TexFace::Beside, kDown = TexFace::Front, kUp = TexFace::Back;
  const auto n = shortName(b.inside);
  Shape s;
  if (n == "cactus") {
    s = boxes({{6, 4, 6, 10, 16, 10}});
    for (auto &q : s.quads) q.tex = q.tex == TexFace::Up ? kUp : q.tex == TexFace::Down ? kDown : kSide;
  } else if (n == "bamboo") { // a stem and one leaf
    addPatched(s, {7, 4, 7, 9, 16, 9}, {0, 4, 2, 16}, {13, 0, 15, 2});
    for (auto &q : s.quads) q.tex = TexFace::North;
    Quad leaf;
    leaf.o = {0, 1, 0.5}, leaf.u = {1, 0, 0}, leaf.v = {0, -14.0 / 16, 0}, leaf.n = {0, 0, 1};
    leaf.t0v = 2.0f / 16, leaf.tex = TexFace::East, leaf.twoSided = true;
    s.quads.push_back(leaf);
  } else {
    s = cross();
    // The roots' and azaleas' pictures for pots are under their south and west sides.
    const TexFace tex = n.ends_with("_roots") ? TexFace::South : n.ends_with("azalea") ? TexFace::West : kSide;
    if (n.ends_with("azalea")) {
      Shape leaves = boxes({{4, 6, 4, 12, 16, 12}});
      std::erase_if(leaves.quads, [](const Quad &q) { return q.tex == TexFace::Down; });
      for (auto &q : leaves.quads) q.tex = q.tex == TexFace::Up ? kDown : TexFace::South;
      append(s, leaves);
    }
    for (std::size_t i = 0; i < 2; i++) { // the cross at three quarters of its size
      auto &q = s.quads[i];
      q.o = {0.5 + (q.o.x - 0.5) * 0.75, 0.25 + q.o.y * 0.75, 0.5 + (q.o.z - 0.5) * 0.75};
      q.u = {q.u.x * 0.75, q.u.y * 0.75, q.u.z * 0.75}, q.v = {q.v.x * 0.75, q.v.y * 0.75, q.v.z * 0.75};
      q.tex = tex;
    }
  }
  return s;
}

/** The head of a piston that is out; facing_direction is reversed east-west and north-south, as the piston's. */
Shape pistonHead(const BlockSpec &b) {
  Shape s = boxes({{0, 12, 0, 16, 16, 16}, {6, 0, 6, 10, 12, 10}});
  const int f = intState(b, "facing_direction", 1);
  if (f == 0) flipY(s);
  if (f < 2) return s;
  tilt(s, 0, 8, 8, 8, -90); // up to the north
  return facing(s, f ^ 1);
}

/** Legs, body, arms, the head with its nose, and the rod on it; it looks where its direction says. */
Shape golem(const BlockSpec &b) {
  Shape s = boxes({{4, 0, 6, 7, 3, 10}, {9, 0, 6, 12, 3, 10}, {4, 3, 5, 12, 8, 11}, {2, 2, 6, 4, 8, 10}, {12, 2, 6, 14, 8, 10},
                   {4, 8, 3, 12, 13, 12}, {7, 13, 7, 9, 16, 9}});
  append(s, boxes({{7, 7, 1, 9, 10, 3}}));
  for (std::size_t i = s.quads.size() - 6; i < s.quads.size(); i++) s.quads[i].shade *= 0.6f; // told from the face behind it
  const IVec front = facingOf(b);
  return facing(s, front[2] > 0 ? 3 : front[0] < 0 ? 4 : front[0] > 0 ? 5 : 2);
}

/** Two leaves out of the wall, one slanting up, one down; coral_direction is where they point: west, east, north, south. */
Shape wallFan(const BlockSpec &b) {
  Shape s;
  for (const double slant : {22.5, -22.5}) {
    Shape leaf;
    leaf.quads.push_back(flat(0.5, TexFace::Side));
    tilt(leaf, 0, 8, 8, 14, slant);
    append(s, leaf);
  }
  constexpr int kFacing[4] = {4, 5, 2, 3};
  return facing(s, kFacing[intState(b, "coral_direction") & 3]);
}

/** The sensor and its crystal, which stands on the line from the side it is given a signal on. */
Shape calibratedSensor(const BlockSpec &b) {
  Shape s = boxes({{0, 0, 0, 16, 8, 16}});
  Quad crystal = wallQuad(2);
  crystal.o.x = 0.5, crystal.o.y = 20.0 / 16, crystal.v.y = -12.0 / 16, crystal.t0v = 4.0f / 16;
  crystal.tex = TexFace::Front;
  s.quads.push_back(crystal);
  if (facingOf(b)[0] != 0) transformShape(s, false, false, 1);
  return s;
}

/** A mat, and at its head a roll across it; made with the head to the north. */
Shape strawBed(const BlockSpec &b) {
  Shape s;
  addPatched(s, {0, 0, 0, 16, 4, 16}, {4, 7, 12, 10}, {4, 7, 8, 10});
  if (intState(b, "head_piece_bit")) addPatched(s, {1, 4, 1, 15, 7, 6}, {2, 0, 9, 2}, {2, 0, 9, 2});
  const IVec front = facingOf(b);
  return facing(s, front[2] > 0 ? 3 : front[0] < 0 ? 4 : front[0] > 0 ? 5 : 2);
}

/** Petals and leaves on the ground: one to four quarters of the picture, from the north-west against the clock. */
Shape litter(const BlockSpec &b) {
  Shape s;
  constexpr int kCorner[4][2] = {{0, 0}, {0, 8}, {8, 8}, {8, 0}};
  for (int i = 0; i <= std::clamp(intState(b, "growth", 3), 0, 3); i++) {
    const auto [x, z] = std::pair(kCorner[i][0], kCorner[i][1]);
    Quad q = flat(1.0 / 64, TexFace::Up);
    q.o.x = x / 16.0, q.o.z = z / 16.0, q.u.x = q.v.z = 0.5;
    q.t0u = float(x) / 16, q.t0v = float(z) / 16, q.t1u = float(x + 8) / 16, q.t1v = float(z + 8) / 16;
    s.quads.push_back(q);
  }
  const IVec front = facingOf(b);
  return facing(s, front[2] > 0 ? 3 : front[0] < 0 ? 4 : front[0] > 0 ? 5 : 2);
}

/** The carpet, and what of it climbs the sides around; the upper half has no carpet. */
Shape paleMossCarpet(const BlockSpec &b) {
  Shape s;
  constexpr std::string_view kSides[4] = {"pale_moss_carpet_side_north", "pale_moss_carpet_side_south", "pale_moss_carpet_side_west",
                                          "pale_moss_carpet_side_east"};
  for (int i = 0; i < 4; i++)
    if (const auto side = strState(b, kSides[i]); side == "short" || side == "tall") {
      s.quads.push_back(wallQuad(i));
      s.quads.back().tex = side == "tall" ? TexFace::Front : TexFace::Back;
    }
  if (!intState(b, "upper_block_bit") || s.quads.empty()) append(s, boxes({{0, 0, 0, 16, 1, 16}}));
  return s;
}

/** Glow lichen and the like: flat on each side multi_face_direction_bits names (1 down, 2 up, 4 south, 8 west, 16, 32). */
Shape onSides(int bits) {
  Shape s;
  if (bits & 1) s.quads.push_back(flat(1.0 / 16, TexFace::Side));
  if (bits & 2) s.quads.push_back(flat(15.0 / 16, TexFace::Side));
  if (bits & 4) s.quads.push_back(wallQuad(1));
  if (bits & 8) s.quads.push_back(wallQuad(2));
  if (bits & 16) s.quads.push_back(wallQuad(0));
  if (bits & 32) s.quads.push_back(wallQuad(3));
  if (s.quads.empty()) s.quads.push_back(flat(1.0 / 16, TexFace::Side));
  return s;
}

/** Two logs on two logs, and the fire while it burns. */
Shape campfire(const BlockSpec &b) {
  Shape s;
  const Skin bark{TexFace::Down, {0, 0, 16, 4}};
  const auto log = [&](const Box &box, bool alongX) {
    Shape one;
    addSkinned(one, box, bark, bark, bark);
    for (auto &q : one.quads) {
      if (alongX ? q.n.x != 0 : q.n.z != 0) q.t1u = 4.0f / 16, q.t0v = 4.0f / 16, q.t1v = 8.0f / 16; // the cut ends
      else if (!alongX && q.n.y != 0) std::swap(q.u, q.v);                                          // the bark runs along it
    }
    append(s, one);
  };
  for (const int at : {1, 11}) log({at, 0, 0, at + 4, 4, 16}, false), log({0, 3, at, 16, 7, at + 4}, true);
  if (!intState(b, "extinguished")) {
    Shape fire = cross(0.1);
    for (auto &q : fire.quads) q.tex = TexFace::Up, q.shade = 1;
    append(s, fire);
  }
  const IVec front = facingOf(b);
  return front[0] != 0 ? facing(s, 5) : s;
}

/** The part its thickness names, as blocks.json has them; each has a picture hanging and one standing (textureVariant). */
Shape dripstone(const BlockSpec &b) {
  const auto part = strState(b, "dripstone_thickness");
  const TexFace tex = part == "frustum" ? TexFace::Down : part == "middle" ? TexFace::South : part == "base" ? TexFace::East
                      : part == "merge" ? TexFace::West : TexFace::North;
  Shape s = cross();
  for (auto &q : s.quads) q.tex = tex;
  return s;
}

Shape flatAt(double y, TexFace tex) {
  Shape s;
  s.quads.push_back(flat(y, tex));
  return s;
}

/** The shapes above and other small ones, by name; no quads when the block is none of them. */
Shape smallShape(const BlockSpec &b, std::string_view n) {
  const int face = intState(b, "facing_direction", 1);
  if (n.ends_with("button")) return button(b);
  if (n == "lever") return lever(b);
  if (isTorchName(n)) return torch(b);
  if (n.ends_with("_sign")) return sign(b, n);
  if (n == "standing_banner" || n == "wall_banner") return banner(b, n);
  if (n == "candle" || n.ends_with("_candle")) return candles(b);
  if (n == "frame" || n == "glow_frame") { // with a map or a photo in it, it covers the whole side
    const int a = intState(b, "item_frame_map_bit") || intState(b, "item_frame_photo_bit") ? 0 : 2, z = 16 - a;
    if (face == 0) return boxes({{a, 15, a, z, 16, z}});
    return face == 1 ? boxes({{a, 0, a, z, 1, z}}) : facing(boxes({{a, a, 15, z, z, 16}}), face);
  }
  if (n == "tripwire_hook") {
    Shape s;
    s.quads.push_back(wallQuad(1));
    return directed(s, intState(b, "direction"));
  }
  if (n == "bell") return bell(b);
  if (n == "grindstone") return grindstone(b);
  if (n == "lectern") return lectern(b);
  if (n.ends_with("cauldron")) { // Front is its water, Back lava, Beside powder snow
    Shape s = tub(true);
    const auto in = strState(b, "cauldron_liquid");
    if (const int level = std::clamp(intState(b, "fill_level"), 0, 6))
      fillTub(s, 6 + 1.5 * level, in == "lava" || n == "lava_cauldron" ? TexFace::Back : in == "powder_snow" ? TexFace::Beside : TexFace::Front);
    return s;
  }
  if (n == "composter") {
    Shape s = tub(false);
    if (const int level = std::clamp(intState(b, "composter_fill_level"), 0, 8)) fillTub(s, std::min(1 + 2 * level, 15), TexFace::Front);
    return s;
  }
  if (n == "anvil" || n.ends_with("_anvil")) { // north and south: along z
    Shape s = boxes({{2, 0, 2, 14, 4, 14}, {4, 4, 3, 12, 5, 13}, {6, 5, 4, 10, 10, 12}, {3, 10, 0, 13, 16, 16}});
    if (facingOf(b)[0] != 0) transformShape(s, false, false, 1);
    return s;
  }
  if (n == "brewing_stand") {
    Shape s = boxes({{7, 0, 7, 9, 14, 9}}), feet = boxes({{9, 0, 5, 15, 2, 11}, {1, 0, 1, 7, 2, 7}, {1, 0, 9, 7, 2, 15}});
    for (auto &q : feet.quads) q.tex = TexFace::Down;
    append(s, feet);
    return s;
  }
  if (n.ends_with("campfire")) return campfire(b);
  if (n == "stonecutter_block") { // the blade across it, blocks.json's east and west
    Shape s = boxes({{0, 0, 0, 16, 9, 16}});
    Quad blade;
    blade.o = {1.0 / 16, 1, 0.5}, blade.u = {14.0 / 16, 0, 0}, blade.v = {0, -7.0 / 16, 0}, blade.n = {0, 0, -1};
    blade.t0u = 1.0f / 16, blade.t1u = 15.0f / 16, blade.t0v = 9.0f / 16, blade.t1v = 1;
    blade.tex = TexFace::East;
    blade.twoSided = true;
    s.quads.push_back(blade);
    const IVec front = facingOf(b);
    return facing(s, front[0] < 0 ? 4 : front[0] > 0 ? 5 : 2);
  }
  if (n == "piston_arm_collision" || n == "sticky_piston_arm_collision" || n == "pistonArmCollision" ||
      n == "stickyPistonArmCollision")
    return pistonHead(b);
  if (n.ends_with("_shelf")) {
    const IVec front = facingOf(b);
    return facing(boxes({{0, 0, 13, 16, 16, 16}, {0, 0, 11, 16, 4, 13}, {0, 12, 11, 16, 16, 13}}),
                  front[2] > 0 ? 3 : front[0] < 0 ? 4 : front[0] > 0 ? 5 : 2);
  }
  if (n == "cocoa") return cocoa(b);
  if (n == "sea_pickle") return seaPickles(b);
  if (n == "turtle_egg") return turtleEggs(b);
  if (n == "bamboo") return bamboo(b);
  if (n == "scaffolding")
    return boxes({{0, 14, 0, 16, 16, 16}, {0, 0, 0, 2, 14, 2}, {14, 0, 0, 16, 14, 2}, {0, 0, 14, 2, 14, 16}, {14, 0, 14, 16, 14, 16}});
  if (n == "big_dripleaf") { // blocks.json: the stem north, the leaf from above south
    Shape s = cross(5.0 / 16);
    move(s, 0, 0, 3);
    for (auto &q : s.quads) q.tex = TexFace::North, q.t0u = 5.0f / 16, q.t1u = 11.0f / 16;
    if (intState(b, "big_dripleaf_head")) append(s, flatAt(15.0 / 16, TexFace::South));
    const IVec front = facingOf(b);
    return facing(s, front[2] > 0 ? 3 : front[0] < 0 ? 4 : front[0] > 0 ? 5 : 2);
  }
  if (n == "pointed_dripstone" || n == "sulfur_spike" || n == "icicle") return dripstone(b);
  if (n == "glow_lichen" || n == "sculk_vein" || n == "resin_clump") return onSides(intState(b, "multi_face_direction_bits"));
  if (n == "portal") {
    Shape s = boxes({{0, 0, 6, 16, 16, 10}});
    if (strState(b, "portal_axis") == "z") transformShape(s, false, false, 1);
    return s;
  }
  if (n == "end_portal") return flatAt(12.0 / 16, TexFace::Up);
  if (n == "spore_blossom") return flatAt(15.0 / 16, TexFace::Up);
  if (n == "dragon_egg") return boxes({{1, 0, 1, 15, 16, 15}});
  if (n == "sniffer_egg") return boxes({{1, 0, 2, 15, 16, 14}});
  if (n == "dried_ghast") return driedGhast(b);
  if (n == "bed") return bed(b);
  if (n == "chiseled_bookshelf") return chiseledBookshelf(b);
  if (n.ends_with("glazed_terracotta")) return glazedTerracotta(b);
  if (n.ends_with("repeater") || n.ends_with("comparator")) return repeater(b, n);
  if (n == "pitcher_crop") return pitcherCrop(b);
  if (n.ends_with("copper_golem_statue")) return golem(b);
  if (n == "conduit") return boxes({{5, 5, 5, 11, 11, 11}});
  if (n == "heavy_core") {
    Shape s;
    addSkinned(s, {4, 0, 4, 12, 8, 12}, {TexFace::Side, {0, 8, 8, 16}}, {TexFace::Side, {0, 0, 8, 8}}, {TexFace::Side, {8, 0, 16, 8}});
    return s;
  }
  if (n == "azalea" || n == "flowering_azalea") return boxes({{0, 5, 0, 16, 16, 16}});
  if (n.ends_with("_coral_wall_fan")) return wallFan(b);
  if (n == "calibrated_sculk_sensor") return calibratedSensor(b);
  if (n == "straw_bed") return strawBed(b);
  if (n == "pink_petals" || n == "wildflowers" || n == "leaf_litter") return litter(b);
  if (n == "pale_moss_carpet") return paleMossCarpet(b);
  if (n == "end_portal_frame") {
    Shape s = boxes({{0, 0, 0, 16, 13, 16}});
    const Skin side{TexFace::Front, {4, 0, 12, 3}}, eye{TexFace::Front, {4, 4, 12, 12}};
    if (intState(b, "end_portal_eye_bit")) addSkinned(s, {4, 13, 4, 12, 16, 12}, side, eye, eye);
    return s;
  }
  return {};
}

/** On the floor, or hanging from a piece of chain. */
Shape lantern(const BlockSpec &b) {
  const bool hanging = intState(b, "hanging");
  const int y = hanging ? 1 : 0;
  Shape s;
  addPatched(s, {5, y, 5, 11, y + 7, 11}, {0, 2, 6, 9}, {0, 9, 6, 15});
  addPatched(s, {6, y + 7, 6, 10, y + 9, 10}, {1, 0, 5, 2}, {1, 10, 5, 14});
  if (hanging) {
    addLinks(s, 11, 15, false, TexFace::Side, {11, 1, 14, 5});
    addLinks(s, 10, 16, true, TexFace::Side, {11, 6, 14, 12});
  } else {
    addLinks(s, 9, 11, false, TexFace::Side, {11, 1, 14, 3});
    addLinks(s, 9, 11, true, TexFace::Side, {11, 10, 14, 12});
  }
  return s;
}

/** Made to point up: turned to a facing direction (0 down, 1 up, 2 north … 5 east). */
Shape pointingTo(Shape s, int direction) {
  if (direction == 0) tilt(s, 0, 8, 8, 8, 180);
  if (direction < 2 || direction > 5) return s;
  tilt(s, 0, 8, 8, 8, -90); // up to the north
  return facing(s, direction);
}

/** The foot and the rod; facing_direction is reversed east-west and north-south, as the pistons'. */
Shape endRod(const BlockSpec &b) {
  Shape s;
  addPatched(s, {6, 0, 6, 10, 1, 10}, {2, 6, 6, 7}, {2, 2, 6, 6});
  addPatched(s, {7, 1, 7, 9, 16, 9}, {0, 0, 2, 15}, {2, 0, 4, 2});
  const int f = intState(b, "facing_direction", 1);
  return pointingTo(s, f >= 2 ? f ^ 1 : f);
}

/** The knob at the end it points with. */
Shape lightningRod(const BlockSpec &b) {
  Shape s;
  addPatched(s, {6, 12, 6, 10, 16, 10}, {0, 0, 4, 4}, {0, 0, 4, 4});
  addPatched(s, {7, 0, 7, 9, 12, 9}, {0, 4, 2, 16}, {0, 4, 2, 6});
  return pointingTo(s, intState(b, "facing_direction", 1));
}

/** Links through the middle, two strips crossing; blocks.json has one under up, the other under side. */
Shape chain(const BlockSpec &b) {
  Shape s;
  addLinks(s, 0, 16, false, TexFace::Up, {0, 0, 3, 16});
  addLinks(s, 0, 16, true, TexFace::Side, {0, 0, 3, 16});
  const auto axis = strState(b, "pillar_axis");
  if (axis == "x" || axis == "z") tilt(s, axis == "x" ? 2 : 0, 8, 8, 8, 90);
  return s;
}

/** Hopper: the bowl, the middle and the spout down or toward its facing_direction. */
Shape hopper(const BlockSpec &b) {
  std::vector<Box> list{{0, 10, 0, 16, 16, 16}, {4, 4, 4, 12, 10, 12}};
  switch (intState(b, "facing_direction")) {
  case 2: list.push_back({6, 4, 0, 10, 8, 4}); break;
  case 3: list.push_back({6, 4, 12, 10, 8, 16}); break;
  case 4: list.push_back({0, 4, 6, 4, 8, 10}); break;
  case 5: list.push_back({12, 4, 6, 16, 8, 10}); break;
  default: list.push_back({6, 0, 6, 10, 4, 10}); break;
  }
  return boxes(list);
}

} // namespace

Family connectFamily(std::string_view name) {
  if (!schematic::joinsSides(name)) {
    const auto n = shortName(name);
    return n == "trip_wire" || n == "tripwire" ? Family::Wire : n == "chorus_plant" ? Family::Chorus : Family::None;
  }
  return !name.ends_with("fence") ? Family::Pane : has(name, "nether_brick") ? Family::BrickFence : Family::Fence;
}

bool joins(Family f, const BlockSpec &neighbour, int dx, int dz) {
  if (f == Family::None || neighbour.isAir() || neighbour.isVoid()) return false;
  const auto n = shortName(neighbour.name);
  if (connectFamily(neighbour.name) == f) return true;
  if (f == Family::Chorus) return n == "chorus_flower";
  if (f == Family::Wire) { // a hook that points to it
    constexpr int kDx[4] = {0, 1, 0, -1}, kDz[4] = {-1, 0, 1, 0}; // the hook's direction: south, west, north, east; it is on the other side
    const int d = intState(neighbour, "direction") & 3;
    return n == "tripwire_hook" && kDx[d] == dx && kDz[d] == dz;
  }
  const bool fence = f != Family::Pane;
  if (n.ends_with("fence_gate")) { // at its two ends, not through it
    const auto c = strState(neighbour, "minecraft:cardinal_direction");
    const bool alongX = c.empty() ? (intState(neighbour, "direction") & 1) == 0 : c == "north" || c == "south";
    return fence && alongX == (dx != 0);
  }
  if (n.ends_with("_wall") || n == "border_block") return !fence;
  if (n.ends_with("_stairs")) { // its high side, when that is toward this block
    constexpr int kDx[4] = {1, -1, 0, 0}, kDz[4] = {0, 0, 1, -1}; // weirdo_direction: east, west, south, north
    const int d = intState(neighbour, "weirdo_direction") & 3;
    return kDx[d] == -dx && kDz[d] == -dz;
  }
  // Those with one flat side: an open trapdoor's panel, a shelf's back, the plate of a pushed out piston.
  const auto toward = [&](int x, int z) { return x == dx && z == dz; };
  if (n.ends_with("trapdoor")) {
    constexpr int kDx[4] = {1, -1, 0, 0}, kDz[4] = {0, 0, 1, -1}; // direction: the panel is on the west, east, north, south
    const int d = intState(neighbour, "direction") & 3;
    return intState(neighbour, "open_bit") && toward(kDx[d], kDz[d]);
  }
  if (n.ends_with("_shelf")) {
    const auto c = strState(neighbour, "minecraft:cardinal_direction");
    return c == "west" ? toward(-1, 0) : c == "east" ? toward(1, 0) : c == "north" ? toward(0, -1) : c == "south" && toward(0, 1);
  }
  if (n.ends_with("piston_arm_collision")) {
    const int d = intState(neighbour, "facing_direction");
    return d == 2 ? toward(0, -1) : d == 3 ? toward(0, 1) : d == 4 ? toward(-1, 0) : d == 5 && toward(1, 0);
  }
  if (n == "composter") return true;
  // Full as they look, but not held on to.
  for (const std::string_view k : {"melon_block", "powder_snow", "barrier", "chorus_flower", "chalkboard", "bubble_column", "jigsaw",
                                   "structure_block", "end_gateway", "camera", "moving_block"})
    if (n == k) return false;
  if (has(n, "leaves") || n.ends_with("pumpkin") || n.ends_with("shulker_box") || n.ends_with("water") || n.ends_with("lava") ||
      n.starts_with("light_block"))
    return false;
  return isFullCube(neighbour);
}

bool reachesFromNeighbours(const BlockSpec &b) {
  return shortName(b.name) == "redstone_wire" && !b.states.contains("redstone_north");
}

namespace {

/** Whether dust reaches out to this block, (dx, dz) from it, at its own height. */
bool dustJoins(const BlockSpec &b, int dx, int dz) {
  const auto n = shortName(b.name);
  const auto c = strState(b, "minecraft:cardinal_direction");
  if (n.ends_with("_repeater")) return (c.empty() ? (intState(b, "direction") & 1) != 0 : c == "east" || c == "west") == (dx != 0);
  if (n == "observer") { // only to its back
    const auto f = strState(b, "minecraft:facing_direction");
    const int d = f == "north" ? 2 : f == "south" ? 3 : f == "west" ? 4 : f == "east" ? 5 : intState(b, "facing_direction");
    return d == 2 ? dz < 0 : d == 3 ? dz > 0 : d == 4 ? dx < 0 : d == 5 && dx > 0;
  }
  if (n == "piston" || n == "sticky_piston") { // not to the front; its sides are the other way round
    const int d = intState(b, "facing_direction");
    return !(d == 2 ? dz < 0 : d == 3 ? dz > 0 : d == 4 ? dx < 0 : d == 5 && dx > 0);
  }
  for (const std::string_view k : {"redstone_wire", "redstone_block", "lever", "detector_rail", "target", "lectern", "trapped_chest",
                                   "tripwire_hook", "bell", "jukebox"})
    if (n == k) return true;
  return n.ends_with("_button") || n.ends_with("_pressure_plate") || n.ends_with("redstone_torch") || n.ends_with("_comparator") ||
         n.ends_with("lightning_rod") || n.ends_with("sculk_sensor") || n.starts_with("daylight_detector");
}

/** Blocks that part the dust on them from the dust below, and above from beside. */
bool dustSolid(const BlockSpec &b) {
  const auto n = shortName(b.name);
  for (const std::string_view k : {"barrier", "mangrove_roots", "mob_spawner", "slime", "trial_spawner", "vault", "honey_block"})
    if (n == k) return true;
  for (const std::string_view k : {"barrel", "jukebox", "observer", "piston", "sticky_piston", "redstone_block", "sea_lantern", "target",
                                   "border_block", "chalkboard", "moving_block", "invisible_bedrock", "structure_block",
                                   "compound_creator", "element_constructor", "lab_table", "material_reducer", "disc_press"})
    if (n == k) return false;
  return !n.ends_with("shulker_box") && !n.ends_with("tnt") && fillOf(b) == Fill::Full;
}

/** Whether the side of this block toward the dust is whole: it is drawn up there to dust on top. */
bool dustClimbs(const BlockSpec &b, int dx, int dz) {
  if (!shortName(b.name).ends_with("_stairs")) return isFullCube(b);
  constexpr int kDx[4] = {1, -1, 0, 0}, kDz[4] = {0, 0, 1, -1}; // weirdo_direction: high in the east, west, south, north
  const int d = intState(b, "weirdo_direction") & 3;
  return kDx[d] == -dx && kDz[d] == -dz;
}

} // namespace

Reaches dustReaches(const std::function<const BlockSpec *(int dx, int dy, int dz)> &around) {
  constexpr int kDx[4] = {0, 1, 0, -1}, kDz[4] = {-1, 0, 1, 0};
  const auto dust = [&](int dx, int dy, int dz) {
    const auto *b = around(dx, dy, dz);
    return b && shortName(b->name) == "redstone_wire";
  };
  const auto *above = around(0, 1, 0);
  const bool open = !above || !dustSolid(*above);
  Reaches r{};
  int count = 0;
  for (std::size_t i = 0; i < 4; i++) {
    const int dx = kDx[i], dz = kDz[i];
    const auto *b = around(dx, 0, dz);
    if (open && b && dust(dx, 1, dz)) r[i] = dustClimbs(*b, dx, dz) ? Reach::Up : Reach::Side;
    else if ((b && dustJoins(*b, dx, dz)) || ((!b || !dustSolid(*b)) && dust(dx, -1, dz))) r[i] = Reach::Side;
    count += r[i] != Reach::None;
  }
  // Alone it is a cross, and with one side to reach out to a line.
  for (std::size_t i = 0; i < 4 && count < 2; i++)
    if (r[i] == Reach::None && (count == 0 || r[i ^ 2] != Reach::None)) r[i] = Reach::Side;
  return r;
}

Shape dustShape(const Reaches &reaches) {
  Shape s;
  const auto has = [&](std::size_t i) { return reaches[i] != Reach::None; };
  const bool alongX = has(1) || has(3), alongZ = has(0) || has(2);
  Quad q = flat(1.0 / 16, TexFace::Up); // the cross
  if (alongX != alongZ) {               // the line, which the texture has along x
    q.tex = TexFace::Side;
    if (alongZ) q.u = {0, 0, 1}, q.v = {1, 0, 0};
  } else if (alongX) { // without the arms to the sides it does not reach out to (none at all: a whole cross)
    const double x0 = has(3) ? 0 : 5, x1 = has(1) ? 16 : 11, z0 = has(0) ? 0 : 5, z1 = has(2) ? 16 : 11;
    q.o = {x0 / 16, q.o.y, z0 / 16}, q.u = {(x1 - x0) / 16, 0, 0}, q.v = {0, 0, (z1 - z0) / 16};
    q.t0u = float(x0 / 16), q.t1u = float(x1 / 16), q.t0v = float(z0 / 16), q.t1v = float(z1 / 16);
  }
  s.quads.push_back(q);
  constexpr int kWall[4] = {0, 3, 1, 2}; // wallQuad's north, east, south, west
  for (std::size_t i = 0; i < 4; i++)
    if (reaches[i] == Reach::Up) { // the line, standing: its length goes up
      Quad w = wallQuad(kWall[i]);
      const Vec3 across = w.u;
      w.o = {w.o.x, 0, w.o.z}, w.u = {0, 1, 0}, w.v = across;
      w.tex = TexFace::Side;
      s.quads.push_back(w);
    }
  return s;
}

/** Kinds whose name says it, whatever they are drawn as; none: their shape does. */
static std::optional<Fill> fillByName(std::string_view n) {
  const auto is = [n](std::initializer_list<std::string_view> names) {
    return std::find(names.begin(), names.end(), n) != names.end();
  };
  // Whole cubes one sees through (before the plants: azalea leaves have flowers).
  if (has(n, "leaves") || has(n, "glass") || has(n, "spawner") || has(n, "copper_grate") || n.ends_with("water") ||
      n.ends_with("lava") || is({"ice", "frosted_ice", "brittle_ice", "slime", "honey_block", "barrier", "beacon", "vault", "bubble_column",
                                 "chorus_flower", "chorus_plant", "pointed_dripstone", "sulfur_spike", "icicle",
                                 "amethyst_cluster", "ice_crystal", "powder_snow", "mangrove_roots"}) ||
      n.ends_with("amethyst_bud"))
    return Fill::Part;
  if (isCrossName(n) || isRailName(n) || isTorchName(n) || n.ends_with("button") ||
      n.ends_with("pressure_plate") || (n.ends_with("_sign") && !n.ends_with("hanging_sign")) || n.starts_with("light_block") ||
      n.ends_with("_banner") ||
      is({"air", "structure_void", "redstone_wire", "lever", "trip_wire", "tripwire", "tripwire_hook", "vine", "glow_lichen",
          "sculk_vein", "resin_clump", "pink_petals", "wildflowers", "leaf_litter", "spore_blossom", "portal", "end_portal",
          "end_gateway", "frog_spawn", "frame", "glow_frame"}))
    return Fill::None;
  return std::nullopt;
}

Fill fillOf(const BlockSpec &b) {
  const auto n = shortName(b.name);
  if (const auto known = fillByName(n)) return *known;
  if (n == "snow_layer") return intState(b, "height") > 0 ? Fill::Part : Fill::None; // one layer has nothing to stand on
  return isFullCube(b) ? Fill::Full : Fill::Part;
}

namespace {

Standing::Part rect(int x0, int z0, int x1, int z1) {
  return {std::uint8_t(x0), std::uint8_t(z0), std::uint8_t(x1), std::uint8_t(z1)};
}

/** The post and arms (1 north, 2 east, 4 south, 8 west) of a fence: one piece along x, one along z. */
Standing onFence(unsigned arms) {
  Standing s;
  s.height = 24, s.parts = 2;
  s.part[0] = rect(arms & 8 ? 0 : 6, 6, arms & 2 ? 16 : 10, 10);
  s.part[1] = rect(6, arms & 1 ? 0 : 6, 10, arms & 4 ? 16 : 10);
  return s;
}

/** The arms of a pane begin in the middle of the cell; there is a post only without any. */
Standing onPane(unsigned arms) {
  Standing s;
  s.height = 16, s.parts = 0;
  if (arms & 10) s.part[s.parts++] = rect(arms & 8 ? 0 : 8, 7, arms & 2 ? 16 : 8, 9);
  if (arms & 5) s.part[s.parts++] = rect(7, arms & 1 ? 0 : 8, 9, arms & 4 ? 16 : 8);
  if (!arms) s.part[s.parts++] = rect(7, 7, 9, 9);
  return s;
}

/** A wall is one box around its post and arms, thinner where it goes straight on without a post. */
Standing onWall(unsigned arms, bool post) {
  Standing s;
  s.height = 24;
  auto &p = s.part[0];
  p = rect(arms & 8 ? 0 : 4, arms & 1 ? 0 : 4, arms & 2 ? 16 : 12, arms & 4 ? 16 : 12);
  if (!post && arms == 5) p.x0 = 5, p.x1 = 11;
  if (!post && arms == 10) p.z0 = 5, p.z1 = 11;
  return s;
}

/** The sides a block's states say it reaches out to (Arm bits). */
unsigned armsIn(const BlockSpec &b, std::string_view prefix) {
  constexpr std::string_view kSides[4] = {"north", "east", "south", "west"};
  unsigned arms = 0;
  for (int i = 0; i < 4; i++) {
    const auto key = std::string(prefix) + std::string(kSides[i]);
    const auto text = strState(b, key);
    if (text.empty() ? intState(b, key) != 0 : text != "none") arms |= 1u << i;
  }
  return arms;
}

/** How high one stands on blocks the game makes higher or lower there than they look; -1: as they look. */
int ownHeight(const BlockSpec &b, std::string_view n) {
  if (n.ends_with("fence_gate") || n == "border_block") return 24;
  if (n == "snow_layer") return 2 * std::clamp(intState(b, "height"), 0, 7); // one sinks into the uppermost layer
  if (n == "soul_sand" || n == "mud") return 14;
  if (n == "waterlily" || n == "lily_pad" || n.ends_with("repeater") || n.ends_with("comparator")) return 2;
  if (n.ends_with("chest")) return 15;
  if (n == "lectern") return 14;
  if (n.ends_with("candle_cake")) return 8;
  if (n == "sea_pickle" || n == "chalkboard") return 0;
  if (n == "conduit") return 8;
  if (n == "straw_bed") return 4;
  if (n == "end_portal_frame") return 13;
  if (n.ends_with("copper_golem_statue")) return 14;
  if (n.ends_with("hanging_sign")) return intState(b, "hanging") ? 0 : 16;
  if (n == "pale_moss_carpet") return intState(b, "upper_block_bit") ? 0 : 1;
  if (n.ends_with("lantern") && n != "sea_lantern" && n != "jack_o_lantern" && !intState(b, "hanging")) return 8;
  if (n == "bell") return strState(b, "attachment") == "standing" ? 13 : -1;
  if (n == "chorus_plant") return intState(b, "minecraft:connection_up", 1) ? 16 : 14;
  if (n == "big_dripleaf") {
    const auto tilt = strState(b, "big_dripleaf_tilt");
    return !intState(b, "big_dripleaf_head") || tilt == "full_tilt" ? 0 : tilt == "partial_tilt" ? 13 : 15;
  }
  if (n == "pointed_dripstone" || n == "sulfur_spike" || n == "icicle")
    return strState(b, "dripstone_thickness") == "tip" && !intState(b, "hanging") ? 11 : 16;
  if (n.ends_with("amethyst_bud") || n == "amethyst_cluster" || n == "ice_crystal") {
    const auto face = strState(b, "minecraft:block_face");
    const bool small = n.starts_with("small");
    if (face == "up") return small ? 3 : n.starts_with("medium") ? 4 : n.starts_with("large") ? 5 : 7;
    return face == "down" ? 16 : small ? 12 : 13;
  }
  return -1;
}

/** Which part of the cell that is, for blocks whose box is wider or narrower than they look. */
std::optional<Standing::Part> ownPart(const BlockSpec &b, std::string_view n) {
  using Part = Standing::Part;
  if (n.ends_with("fence_gate")) return facingOf(b)[0] == 0 ? Part{0, 6, 16, 10} : Part{6, 0, 10, 16};
  if (n.ends_with("hanging_sign")) return intState(b, "facing_direction", 2) < 4 ? Part{0, 6, 16, 10} : Part{6, 0, 10, 16}; // its plank
  if (n.ends_with("copper_golem_statue")) return Part{3, 3, 13, 13};
  if (n == "waterlily" || n == "lily_pad" || n == "honey_block") return Part{1, 1, 15, 15};
  if (n == "dragon_egg") return Part{0, 0, 16, 16};
  if (n == "conduit") return Part{4, 4, 12, 12};
  if (n == "chorus_plant") {
    const auto reaches = [&](const char *side) { return intState(b, side) != 0; };
    return Part{std::uint8_t(reaches("minecraft:connection_west") ? 0 : 2), std::uint8_t(reaches("minecraft:connection_north") ? 0 : 2),
                std::uint8_t(reaches("minecraft:connection_east") ? 16 : 14), std::uint8_t(reaches("minecraft:connection_south") ? 16 : 14)};
  }
  if (n.ends_with("amethyst_bud") || n == "amethyst_cluster" || n == "ice_crystal") {
    const auto face = strState(b, "minecraft:block_face");
    const bool small = n.starts_with("small");
    const auto lo = std::uint8_t(small ? 4 : 3), hi = std::uint8_t(16 - lo);
    const auto depth = std::uint8_t(small ? 3 : n.starts_with("medium") ? 4 : n.starts_with("large") ? 5 : 7);
    if (face == "north") return Part{lo, std::uint8_t(16 - depth), hi, 16}; // it grows out of the block behind it
    if (face == "south") return Part{lo, 0, hi, depth};
    if (face == "west") return Part{std::uint8_t(16 - depth), lo, 16, hi};
    if (face == "east") return Part{0, lo, depth, hi};
    return Part{lo, lo, hi, hi};
  }
  return std::nullopt;
}

} // namespace

bool armsFromNeighbours(const BlockSpec &b) {
  return schematic::joinsSides(b.name) && b.states.find("minecraft:connection_north") == b.states.end();
}

Standing standingOn(const BlockSpec &b, unsigned arms) {
  const auto n = shortName(b.name);
  if ((n.ends_with("fence_gate") && intState(b, "open_bit")) || fillOf(b) == Fill::None || n.ends_with("water") || n.ends_with("lava") ||
      n.ends_with("_door") || n == "bubble_column" || n == "powder_snow" || n == "ladder")
    return {};
  if (schematic::joinsSides(b.name)) {
    const unsigned to = armsFromNeighbours(b) ? arms : armsIn(b, "minecraft:connection_");
    return connectFamily(b.name) == Family::Pane ? onPane(to) : onFence(to);
  }
  if (n.ends_with("_wall")) return onWall(armsIn(b, "wall_connection_type_"), intState(b, "wall_post_bit") != 0);
  Standing s;
  const auto quads = blockShape(b).quads;
  // What is flat stands on something, or grows out of it: fire on logs, a saw in its table.
  const bool boxes = std::any_of(quads.begin(), quads.end(), [](const Quad &q) { return !q.twoSided; });
  double top = 0, x0 = 1, z0 = 1, x1 = 0, z1 = 0;
  for (const auto &q : quads) {
    if (boxes && q.twoSided) continue;
    top = std::max(top, q.o.y + std::max(0.0, q.u.y) + std::max(0.0, q.v.y));
    x0 = std::min(x0, q.o.x + std::min(0.0, q.u.x) + std::min(0.0, q.v.x));
    x1 = std::max(x1, q.o.x + std::max(0.0, q.u.x) + std::max(0.0, q.v.x));
    z0 = std::min(z0, q.o.z + std::min(0.0, q.u.z) + std::min(0.0, q.v.z));
    z1 = std::max(z1, q.o.z + std::max(0.0, q.u.z) + std::max(0.0, q.v.z));
  }
  const int own = ownHeight(b, n);
  const auto sixteenths = [](double v) { return std::uint8_t(std::clamp(int(std::lround(v * 16)), 0, 16)); };
  s.height = own >= 0 ? std::uint8_t(own) : sixteenths(top);
  s.part[0] = ownPart(b, n).value_or(Standing::Part{sixteenths(x0), sixteenths(z0), sixteenths(x1), sixteenths(z1)});
  return s;
}

bool isFullCube(const BlockSpec &b) {
  // Shapes without arms are cheap to build; fences and panes are never full.
  if (connectFamily(b.name) != Family::None) return false;
  return blockShape(b).full;
}

Shape blockShape(const BlockSpec &b, const ConnectFn &connects) {
  const auto n = shortName(b.name);
  Shape s = plainShape(b, n, connects);
  orientTextures(s, b, n);
  s.clear = s.full && fillByName(n);
  return s;
}

namespace {

Shape plainShape(const BlockSpec &b, std::string_view n, const ConnectFn &connects) {
  if (isRailName(n)) return rail(b, n);
  if (const auto f = connectFamily(b.name); f != Family::None)
    return f == Family::Wire ? tripWire(b, connects) : f == Family::Chorus ? chorusPlant(connects) : fence(f, connects);
  if (Shape s = smallShape(b, n); !s.quads.empty()) return s;
  if (n.ends_with("_stairs")) return stairs(b);
  if (has(n, "slab") && !has(n, "double")) {
    const bool top = strState(b, "minecraft:vertical_half") == "top" || intState(b, "top_slot_bit");
    return top ? boxes({{0, 8, 0, 16, 16, 16}}) : boxes({{0, 0, 0, 16, 8, 16}});
  }
  if (n.ends_with("fence_gate")) return fenceGate(b);
  if (n.ends_with("trapdoor")) return trapdoor(b);
  if (n.ends_with("_door")) return door(b);
  if (n.ends_with("_wall") && !has(n, "sign") && !has(n, "banner") && !has(n, "torch") && !has(n, "skull") &&
      !has(n, "head") && !has(n, "fan"))
    return wall(b);
  if (n.ends_with("carpet")) return boxes({{0, 0, 0, 16, 1, 16}});
  if (n == "snow_layer") {
    const int h = std::clamp(intState(b, "height") + 1, 1, 8) * 2;
    return h == 16 ? cube() : boxes({{0, 0, 0, 16, h, 16}});
  }
  if (n.ends_with("pressure_plate")) return boxes({{1, 0, 1, 15, 1, 15}});
  if (n.ends_with("chest")) return boxes({{1, 0, 1, 15, 14, 15}});
  if (n == "cake" || n.ends_with("_cake")) { // eaten from the west, where one sees inside then
    const int eaten = std::clamp(intState(b, "bite_counter"), 0, 6);
    Shape s = boxes({{1 + 2 * eaten, 0, 1, 15, 8, 15}});
    for (auto &q : s.quads)
      if (eaten && q.n.x < 0) q.tex = TexFace::West;
    if (n != "cake") addPatched(s, {7, 8, 7, 9, 14, 9}, {7, 8, 9, 14}, {7, 7, 9, 9});
    return s;
  }
  if (n == "enchanting_table") return boxes({{0, 0, 0, 16, 12, 16}});
  if (n.starts_with("daylight_detector")) return boxes({{0, 0, 0, 16, 6, 16}});
  if (n == "farmland" || n == "grass_path" || n == "dirt_path") return boxes({{0, 0, 0, 16, 15, 16}});
  if (n == "cactus") return boxes({{1, 0, 1, 15, 16, 15}});
  if (n.ends_with("lantern") && n != "sea_lantern" && n != "jack_o_lantern" && !has(n, "pumpkin")) return lantern(b);
  if (n == "flower_pot") {
    Shape s = boxes({{5, 0, 5, 11, 6, 11}});
    if (!b.inside.empty()) append(s, potted(b));
    return s;
  }
  if (has(n, "sculk_sensor") || n == "sculk_shrieker") return boxes({{0, 0, 0, 16, 8, 16}});
  if (n == "decorated_pot") return boxes({{1, 0, 1, 15, 16, 15}});
  if (n.ends_with("skull") || n.ends_with("_head")) {
    const int f = intState(b, "facing_direction", 1);
    if (f >= 2) return facing(boxes({{4, 4, 8, 12, 12, 16}}), f); // on a wall
    if (b.turn < 0) return boxes({{4, 0, 4, 12, 8, 12}});
    return turned(twoParts({4, 0, 4, 12, 8, 12}, {7, 2, 12, 9, 4, 13}), (b.turn + 8) & 15); // with a nose, to the south
  }
  if (n.ends_with("shulker_box")) return shulkerBox(b.turn);
  if (n == "chain" || n.ends_with("_chain")) return chain(b);
  if (n == "end_rod") return endRod(b);
  if (n.ends_with("lightning_rod")) return lightningRod(b);
  if (n == "ladder") {
    Shape s;
    s.quads.push_back(wallQuad(1)); // facing north: on the south side
    transformShape(s, false, false, turnsFromNorth(intState(b, "facing_direction", 2)));
    return s;
  }
  if (n == "vine") return vine(b);
  if (n == "redstone_wire") {
    Reaches r{};
    constexpr std::string_view kSides[4] = {"redstone_north", "redstone_east", "redstone_south", "redstone_west"};
    for (std::size_t i = 0; i < 4; i++) {
      const auto v = strState(b, kSides[i]);
      r[i] = v == "up" ? Reach::Up : v == "side" ? Reach::Side : Reach::None;
    }
    return dustShape(r);
  }
  if (n == "waterlily" || n == "lily_pad" || n == "frog_spawn") {
    Shape s;
    s.quads.push_back(flat(1.0 / 64, TexFace::Up));
    return s;
  }
  if (n == "hopper") return hopper(b);
  if (n.ends_with("amethyst_bud") || n == "amethyst_cluster" || n == "ice_crystal") {
    const auto face = strState(b, "minecraft:block_face"); // where it points
    Shape s = cross();
    if (face == "down") tilt(s, 0, 8, 8, 8, 180);
    else if (!face.empty() && face != "up") tilt(s, 0, 8, 8, 8, -90), s = facing(s, face == "north" ? 2 : face == "south" ? 3 : face == "west" ? 4 : 5);
    return s;
  }
  if (isCrossName(n)) {
    Shape s = cross();
    if (n == "double_plant" || n == "tall_grass" || n == "large_fern" || n == "sunflower" || n == "lilac" || n == "rose_bush" ||
        n == "peony" || n == "pitcher_plant") // two high: blocks.json has the lower half under down, the upper under up
      for (auto &q : s.quads) q.tex = intState(b, "upper_block_bit") ? TexFace::Up : TexFace::Down;
    if (n == "seagrass") // two high: blocks.json has the upper half north, the lower south
      if (const auto part = strState(b, "sea_grass_type"); part == "double_top" || part == "double_bot")
        for (auto &q : s.quads) q.tex = part == "double_top" ? TexFace::North : TexFace::South;
    if (n == "sweet_berry_bush") { // as it grows: down, up, north, south
      static constexpr TexFace kGrowth[4] = {TexFace::Down, TexFace::Up, TexFace::North, TexFace::South};
      for (auto &q : s.quads) q.tex = kGrowth[std::clamp(intState(b, "growth", 3), 0, 3)];
    }
    if (n == "melon_stem" || n == "pumpkin_stem") { // as high as it has grown: the top of the picture first
      const int grown = intState(b, "facing_direction") >= 2 ? 16 : (std::clamp(intState(b, "growth", 7), 0, 7) + 1) * 2;
      for (auto &q : s.quads) q.o.y = grown / 16.0, q.v.y = -grown / 16.0, q.t1v = float(grown) / 16;
    }
    if (n == "small_dripleaf_block") { // the stem's lower half south; above its upper half the leaves
      for (auto &q : s.quads) q.tex = intState(b, "upper_block_bit") ? TexFace::North : TexFace::South;
      if (intState(b, "upper_block_bit")) s.quads.push_back(flat(10.0 / 16, TexFace::Up));
    }
    return s;
  }
  return cube();
}

} // namespace

bool hiddenBy(const Quad &q, const Shape &neighbour) {
  if (!q.onSide) return false;
  const int nx = int(std::lround(q.n.x)), ny = int(std::lround(q.n.y)), nz = int(std::lround(q.n.z));
  const int axis = nx ? 0 : ny ? 1 : 2;
  auto coord = [](const Vec3 &p, int a) { return a == 0 ? p.x : a == 1 ? p.y : p.z; };
  // Bounds of a quad on the two axes along the side (the neighbour's face lies on the same plane, one cell over).
  auto rect = [&](const Quad &r, double out[4]) {
    const Vec3 c[4] = {r.o, {r.o.x + r.u.x, r.o.y + r.u.y, r.o.z + r.u.z}, {r.o.x + r.v.x, r.o.y + r.v.y, r.o.z + r.v.z},
                       {r.o.x + r.u.x + r.v.x, r.o.y + r.u.y + r.v.y, r.o.z + r.u.z + r.v.z}};
    const int a = axis == 0 ? 1 : 0, b = axis == 2 ? 1 : 2;
    out[0] = out[2] = 1e9, out[1] = out[3] = -1e9;
    for (const auto &p : c) {
      out[0] = std::min(out[0], coord(p, a)), out[1] = std::max(out[1], coord(p, a));
      out[2] = std::min(out[2], coord(p, b)), out[3] = std::max(out[3], coord(p, b));
    }
  };
  double mine[4];
  rect(q, mine);
  constexpr double e = 1e-6;
  for (const auto &o : neighbour.quads) {
    if (!o.onSide || std::lround(o.n.x) != -nx || std::lround(o.n.y) != -ny || std::lround(o.n.z) != -nz) continue;
    double theirs[4];
    rect(o, theirs);
    if (theirs[0] <= mine[0] + e && theirs[1] >= mine[1] - e && theirs[2] <= mine[2] + e && theirs[3] >= mine[3] - e)
      return true;
  }
  return false;
}

void transformShape(Shape &s, bool mirrorX, bool mirrorZ, int rot) {
  rot &= 3;
  if (!mirrorX && !mirrorZ && rot == 0) return;
  auto point = [&](Vec3 &p) {
    if (mirrorX) p.x = 1 - p.x;
    if (mirrorZ) p.z = 1 - p.z;
    for (int i = 0; i < rot; i++) p = {1 - p.z, p.y, p.x};
  };
  auto vec = [&](Vec3 &v) {
    if (mirrorX) v.x = -v.x;
    if (mirrorZ) v.z = -v.z;
    for (int i = 0; i < rot; i++) v = {-v.z, v.y, v.x};
  };
  for (auto &q : s.quads) {
    point(q.o);
    vec(q.u);
    vec(q.v);
    vec(q.n);
  }
}

} // namespace lamium::render
