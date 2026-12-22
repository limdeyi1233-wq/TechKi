#include "render/Shapes.h"

#include <algorithm>
#include <array>
#include <cmath>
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
  return std::get<std::int32_t>(it->second);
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

/** Box from x0..x1 along an axis: "x", "y" (default) or "z", as a post 2 wide through the middle. */
Shape post(int half, char axis) {
  const int a = 8 - half, b = 8 + half;
  if (axis == 'x') return boxes({{0, a, a, 16, b, b}});
  if (axis == 'z') return boxes({{a, a, 0, b, b, 16}});
  return boxes({{a, 0, a, b, 16, b}});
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
  static constexpr std::array<std::string_view, 64> kNames = {
      "dandelion", "poppy", "blue_orchid", "allium", "azure_bluet", "red_tulip", "orange_tulip", "white_tulip",
      "pink_tulip", "oxeye_daisy", "cornflower", "lily_of_the_valley", "wither_rose", "torchflower",
      "closed_eyeblossom", "open_eyeblossom", "red_flower", "yellow_flower", "short_grass", "tallgrass", "fern",
      "deadbush", "short_dry_grass", "tall_dry_grass", "bush", "firefly_bush", "brown_mushroom", "red_mushroom",
      "crimson_fungus", "warped_fungus", "crimson_roots", "warped_roots", "nether_sprouts", "wheat", "carrots",
      "potatoes", "beetroot", "sweet_berry_bush", "reeds", "sugar_cane", "bamboo_sapling", "web", "cobweb",
      "seagrass", "kelp", "hanging_roots", "cave_vines", "cave_vines_body_with_berries",
      "cave_vines_head_with_berries", "weeping_vines", "twisting_vines", "torchflower_crop", "pitcher_crop",
      "double_plant", "tall_grass", "large_fern", "sunflower", "lilac", "rose_bush", "peony", "pitcher_plant",
      "nether_wart", "pointed_dripstone", "mangrove_propagule"};
  for (auto k : kNames)
    if (n == k) return true;
  if (n.ends_with("_stem")) // melon and pumpkin stems, not the nether logs or mushroom stems
    return !has(n, "mushroom") && !has(n, "crimson") && !has(n, "warped");
  if (n == "fire" || n == "soul_fire") return true;
  return n.ends_with("sapling") || n.ends_with("_torch") || n == "torch" || n.ends_with("_coral") ||
         n.ends_with("_coral_fan") || n.ends_with("amethyst_bud") || n == "amethyst_cluster";
}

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
  if (postBit || (n.empty() && s.empty() && w.empty() && e.empty())) list.push_back({4, 0, 4, 12, 16, 12});
  if (!n.empty() && n != "none") list.push_back({5, 0, 0, 11, height(n), 4});
  if (!s.empty() && s != "none") list.push_back({5, 0, 12, 11, height(s), 16});
  if (!w.empty() && w != "none") list.push_back({0, 0, 5, 4, height(w), 11});
  if (!e.empty() && e != "none") list.push_back({12, 0, 5, 16, height(e), 11});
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

Shape fenceGate(const BlockSpec &b) {
  bool alongX; // the gate spans east-west (it faces north or south)
  auto c = strState(b, "minecraft:cardinal_direction");
  if (!c.empty()) alongX = c == "north" || c == "south";
  else alongX = (intState(b, "direction") & 1) == 0; // 0 south, 1 west, 2 north, 3 east
  const int lift = intState(b, "in_wall_bit") ? -3 : 0;
  Shape s = intState(b, "open_bit") ? boxes({{0, 5 + lift, 7, 2, 16 + lift, 9}, {14, 5 + lift, 7, 16, 16 + lift, 9}})
                                    : boxes({{0, 5 + lift, 7, 16, 16 + lift, 9}});
  if (!alongX) transformShape(s, false, false, 1);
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

/**
 * Gives every axis-aligned quad the texture of the model face it shows once the model is turned by r, and turns
 * the texture with it. faceTex: model face (faceQuad's order) -> texture.
 */
template <class F> void orient(Shape &s, const Mat &r, F faceTex) {
  for (auto &q : s.quads) {
    const IVec n{int(std::lround(q.n.x)), int(std::lround(q.n.y)), int(std::lround(q.n.z))};
    const int world = faceOf(n);
    if (world < 0 || std::abs(q.n.x) + std::abs(q.n.y) + std::abs(q.n.z) > 1.01) continue;
    const int model = faceOf(mulT(r, n));
    if (model < 0) continue;
    q.tex = faceTex(model);
    const IVec up = mul(r, kTexUp[model]);
    q.texRot = up == kTexUp[world] ? 0 : up == kTexRight[world] ? 1 : up == neg(kTexUp[world]) ? 2 : 3;
  }
}

bool isFrontBlock(std::string_view n) {
  static constexpr std::array<std::string_view, 19> kNames = {
      "furnace", "lit_furnace", "blast_furnace", "lit_blast_furnace", "smoker", "lit_smoker", "chest",
      "trapped_chest", "ender_chest", "carved_pumpkin", "lit_pumpkin", "lectern", "vault", "beehive", "bee_nest",
      "loom", "observer", "dispenser", "dropper"};
  for (auto k : kNames)
    if (n == k) return true;
  return false;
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
  if (n == "barrel") { // the lid: blocks.json has it on the north, the bottom south
    orient(s, pointing(kUp, facingDir(intState(b, "facing_direction", 1))),
           [](int m) { return m == 0 ? TexFace::North : m == 1 ? TexFace::South : TexFace::East; });
    return;
  }
  if (n.ends_with("repeater") || n.ends_with("comparator")) {
    // Facing the input; the top of the texture is the output.
    const IVec in = namedDir(strState(b, "minecraft:cardinal_direction"));
    if (in != IVec{0, 0, 0})
      orient(s, pointing(kSouth, in), [](int m) { return m == 0 ? TexFace::Up : m == 1 ? TexFace::Down : TexFace::Side; });
    return;
  }
  if (isFrontBlock(n)) {
    const IVec front = facingOf(b);
    if (front == IVec{0, 0, 0}) return;
    if ((n == "dispenser" || n == "dropper") && front[1] != 0) { // up or down: the round front, stone around
      orient(s, pointing(kUp, front), [](int m) { return m == 0 ? TexFace::East : TexFace::Up; });
      return;
    }
    // Front on the model's south; the observer's on the north, so the arrow on its top points to its face.
    const bool north = n == "observer";
    orient(s, pointing(north ? IVec{0, 0, -1} : kSouth, front), [north](int m) {
      return m == 0 ? TexFace::Up : m == 1 ? TexFace::Down : m == (north ? 2 : 3) ? TexFace::Front
                                                         : m == (north ? 3 : 2) ? TexFace::Back : TexFace::Beside;
    });
    return;
  }
  if (const auto axis = strState(b, "pillar_axis"); axis == "x" || axis == "z")
    orient(s, pointing(kUp, axis == "x" ? IVec{1, 0, 0} : kSouth),
           [](int m) { return m == 0 ? TexFace::Up : m == 1 ? TexFace::Down : TexFace::Side; });
}

Shape plainShape(const BlockSpec &b, std::string_view n, const ConnectFn &connects);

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
  if (!schematic::joinsSides(name)) return Family::None;
  return !name.ends_with("fence") ? Family::Pane : has(name, "nether_brick") ? Family::BrickFence : Family::Fence;
}

bool joins(Family f, const BlockSpec &neighbour, int dx, int dz) {
  if (f == Family::None || neighbour.isAir() || neighbour.isVoid()) return false;
  const auto n = shortName(neighbour.name);
  if (connectFamily(neighbour.name) == f) return true;
  const bool fence = f != Family::Pane;
  if (n.ends_with("fence_gate")) { // at its two ends, not through it
    const auto c = strState(neighbour, "minecraft:cardinal_direction");
    const bool alongX = c.empty() ? (intState(neighbour, "direction") & 1) == 0 : c == "north" || c == "south";
    return fence && alongX == (dx != 0);
  }
  if (!fence && n.ends_with("_wall")) return true;
  if (n.ends_with("_stairs")) { // its high side, when that is toward this block
    constexpr int kDx[4] = {1, -1, 0, 0}, kDz[4] = {0, 0, 1, -1}; // weirdo_direction: east, west, south, north
    const int d = intState(neighbour, "weirdo_direction") & 3;
    return kDx[d] == -dx && kDz[d] == -dz;
  }
  if (n.ends_with("leaves") || n == "melon_block" || n.ends_with("pumpkin")) return false; // full, but not held on to
  return isFullCube(neighbour);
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
  return s;
}

namespace {

Shape plainShape(const BlockSpec &b, std::string_view n, const ConnectFn &connects) {
  if (isRailName(n)) return rail(b, n);
  if (const auto f = connectFamily(b.name); f != Family::None) return fence(f, connects);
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
  if (n == "bed") return boxes({{0, 0, 0, 16, 9, 16}});
  if (n.ends_with("chest")) return boxes({{1, 0, 1, 15, 14, 15}});
  if (n == "cake" || n.ends_with("_cake")) return boxes({{1, 0, 1, 15, 8, 15}});
  if (n == "enchanting_table") return boxes({{0, 0, 0, 16, 12, 16}});
  if (n.starts_with("daylight_detector")) return boxes({{0, 0, 0, 16, 6, 16}});
  if (n == "stonecutter_block") return boxes({{0, 0, 0, 16, 9, 16}});
  if (n == "farmland" || n == "grass_path" || n == "dirt_path") return boxes({{0, 0, 0, 16, 15, 16}});
  if (n == "cactus") return boxes({{1, 0, 1, 15, 16, 15}});
  if (n.ends_with("lantern") && n != "sea_lantern" && n != "jack_o_lantern" && !has(n, "pumpkin")) {
    const int y = intState(b, "hanging") ? 1 : 0;
    return boxes({{5, y, 5, 11, y + 7, 11}, {6, y + 7, 6, 10, y + 9, 10}});
  }
  if (n.ends_with("repeater") || n.ends_with("comparator")) return boxes({{0, 0, 0, 16, 2, 16}});
  if (n == "flower_pot") return boxes({{5, 0, 5, 11, 6, 11}});
  if (n.ends_with("campfire")) return boxes({{0, 0, 0, 16, 7, 16}});
  if (n == "end_portal_frame") return boxes({{0, 0, 0, 16, 13, 16}});
  if (has(n, "sculk_sensor") || n == "sculk_shrieker") return boxes({{0, 0, 0, 16, 8, 16}});
  if (n == "decorated_pot") return boxes({{1, 0, 1, 15, 16, 15}});
  if (n.ends_with("skull") || n.ends_with("_head")) return boxes({{4, 0, 4, 12, 8, 12}});
  if (n == "chain" || n.ends_with("_chain")) {
    const auto axis = strState(b, "pillar_axis");
    return post(1, axis.empty() ? 'y' : axis[0]);
  }
  if (n == "end_rod" || n.ends_with("lightning_rod")) {
    const int f = intState(b, "facing_direction", 1);
    return post(1, f <= 1 ? 'y' : f <= 3 ? 'z' : 'x');
  }
  if (n == "ladder") {
    Shape s;
    s.quads.push_back(wallQuad(1)); // facing north: on the south side
    transformShape(s, false, false, turnsFromNorth(intState(b, "facing_direction", 2)));
    return s;
  }
  if (n == "vine") return vine(b);
  if (n == "redstone_wire" || n == "tripwire" || n == "trip_wire") {
    Shape s;
    s.quads.push_back(flat(1.0 / 16, TexFace::Up));
    return s;
  }
  if (n == "waterlily" || n == "lily_pad" || n == "pink_petals" || n == "leaf_litter" || n == "wildflowers" ||
      n == "frog_spawn") {
    Shape s;
    s.quads.push_back(flat(1.0 / 64, TexFace::Up));
    return s;
  }
  if (n == "hopper") return hopper(b);
  if (isCrossName(n)) return cross();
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
