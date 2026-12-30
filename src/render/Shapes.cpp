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

/** A side (0..1) with the part of the picture that is at its place in the cell. */
Quad sideQuad(int d, double p, double a0, double a1, double b0, double b1) {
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
  q.onSide = kPositive[d] ? p == 1 : p == 0;
  return q;
}

Quad faceQuad(int d, int plane16, const Rect &r) {
  return sideQuad(d, plane16 / 16.0, r.a0 / 16.0, r.a1 / 16.0, r.b0 / 16.0, r.b1 / 16.0);
}

int faceOf(const Vec3 &n) {
  return n.y > 0.5 ? 0 : n.y < -0.5 ? 1 : n.z < -0.5 ? 2 : n.z > 0.5 ? 3 : n.x < -0.5 ? 4 : 5;
}

/** Lays the pictures of a shape that was turned as if it had been made there: planks run the same way on all stairs. */
void layPictures(Shape &s) {
  for (auto &q : s.quads) {
    const Vec3 end{q.o.x + q.u.x + q.v.x, q.o.y + q.u.y + q.v.y, q.o.z + q.u.z + q.v.z};
    const double from[3] = {std::min(q.o.x, end.x), std::min(q.o.y, end.y), std::min(q.o.z, end.z)};
    const double to[3] = {std::max(q.o.x, end.x), std::max(q.o.y, end.y), std::max(q.o.z, end.z)};
    const int d = faceOf(q.n);
    const auto ax = std::size_t(kAxis[d]), a = std::size_t(kRectA[d]), b = std::size_t(kRectB[d]);
    Quad laid = sideQuad(d, from[ax], from[a], to[a], from[b], to[b]);
    laid.tex = q.tex, laid.shade = q.shade, laid.twoSided = q.twoSided;
    q = laid;
  }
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

/** A part of a texture, in sixteenths of it. */
struct Patch {
  double u0, v0, u1, v1;
};
constexpr Patch kWhole{0, 0, 16, 16};

void showPart(Quad &q, const Patch &p) {
  q.t0u = float(p.u0 / 16), q.t0v = float(p.v0 / 16), q.t1u = float(p.u1 / 16), q.t1v = float(p.v1 / 16);
}

/**
 * A sheet seen from both sides, in sixteenths: from the top left corner of its picture, along the top of it and down it.
 * `alike`: from behind the picture is the right way round too (plants).
 */
void addSheet(Shape &s, const Vec3 &from, const Vec3 &along, const Vec3 &down, TexFace tex, const Patch &part = kWhole,
              bool alike = false) {
  Quad q;
  q.o = {from.x / 16, from.y / 16, from.z / 16};
  q.u = {along.x / 16, along.y / 16, along.z / 16}, q.v = {down.x / 16, down.y / 16, down.z / 16};
  const Vec3 n{down.y * along.z - down.z * along.y, down.z * along.x - down.x * along.z, down.x * along.y - down.y * along.x};
  const double length = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
  q.n = {n.x / length, n.y / length, n.z / length};
  q.tex = tex;
  q.twoSided = true, q.alike = alike;
  q.shade = 0.9f;
  showPart(q, part);
  s.quads.push_back(q);
}

/** Two upright sheets from corner to corner of a box. */
void addCross(Shape &s, const Vec3 &from, const Vec3 &to, TexFace tex, const Patch &part = kWhole, bool alike = false) {
  addSheet(s, {from.x, to.y, from.z}, {to.x - from.x, 0, to.z - from.z}, {0, from.y - to.y, 0}, tex, part, alike);
  addSheet(s, {from.x, to.y, to.z}, {to.x - from.x, 0, from.z - to.z}, {0, from.y - to.y, 0}, tex, part, alike);
}

/** A plant: nearly as wide as the cell. */
Shape cross(double inset = 0.8, TexFace tex = TexFace::Side) {
  Shape s;
  addCross(s, {inset, 0, inset}, {16 - inset, 16, 16 - inset}, tex, kWhole, true);
  return s;
}

/** Crops and seagrass: sheets like a #, a sixteenth down in the ground; `far` is on those farther south and east. */
Shape sheaf(TexFace tex = TexFace::Side, TexFace far = TexFace::Side) {
  Shape s;
  addSheet(s, {0, 15, 4}, {16, 0, 0}, {0, -16, 0}, tex, kWhole, true);
  addSheet(s, {4, 15, 0}, {0, 0, 16}, {0, -16, 0}, tex, kWhole, true);
  addSheet(s, {16, 15, 12}, {-16, 0, 0}, {0, -16, 0}, far, kWhole, true);
  addSheet(s, {12, 15, 16}, {0, 0, -16}, {0, -16, 0}, far, kWhole, true);
  return s;
}

/** A quad flat against the inside of one side: 0 north, 1 south, 2 west, 3 east. Its picture is seen from the cell. */
Quad wallQuad(int side) {
  constexpr double e = 0.05;
  Quad q;
  q.v = {0, -1, 0};
  q.twoSided = true;
  q.shade = 0.8f;
  switch (side) {
  case 0: q.o = {0, 1, e}, q.u = {1, 0, 0}, q.n = {0, 0, 1}; break;
  case 1: q.o = {1, 1, 1 - e}, q.u = {-1, 0, 0}, q.n = {0, 0, -1}; break;
  case 2: q.o = {e, 1, 1}, q.u = {0, 0, -1}, q.n = {1, 0, 0}; break;
  default: q.o = {1 - e, 1, 0}, q.u = {0, 0, 1}, q.n = {-1, 0, 0}; break;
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
  if (dir == 4 || dir == 2) { // rising toward the north, or turned: east
    q.o = {0, 1 + h, 0}, q.v = {0, -1, 1}, q.n = {0, std::sqrt(0.5), std::sqrt(0.5)};
    turns = dir == 2;
  } else if (dir == 5 || dir == 3) { // toward the south, or west: the picture's top is below
    q.o = {0, h, 0}, q.v = {0, 1, 1}, q.n = {0, std::sqrt(0.5), -std::sqrt(0.5)};
    turns = dir == 3;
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
  const bool upper = intState(b, "upper_block_bit");
  Vec3 hinge{0, 0, right ? 1.0 : 0.0};
  for (int i = 0; i < facing; i++) hinge = {1 - hinge.z, 0, hinge.x};
  const auto away = [&](const Vec3 &p) { return std::abs(p.x - hinge.x) + std::abs(p.z - hinge.z); };
  const auto edge = [](const Vec3 &p) { return std::min({p.x, p.z, 1 - p.x, 1 - p.z}); };
  for (auto &q : s.quads) {
    q.tex = upper ? TexFace::Side : TexFace::Down;
    const Vec3 right{q.o.x + q.u.x, q.o.y, q.o.z + q.u.z}, down{q.o.x + q.v.x, q.o.y, q.o.z + q.v.z};
    constexpr float kEdge = 3.0f / 16;
    if (q.n.y != 0) { // above and below: the picture's first or last rows
      const bool across = std::abs(q.u.x) + std::abs(q.u.z) < 0.5; // u goes through the door, v along it
      if (across) std::swap(q.u, q.v);
      const Vec3 end = across ? down : right;
      if (away(q.o) > away(end)) q.o = end, q.u = {-q.u.x, 0, -q.u.z};
      q.t0u = 0, q.t1u = 1, q.t0v = upper ? 0 : 1 - kEdge, q.t1v = q.t0v + kEdge;
    } else if (std::abs(q.u.x) + std::abs(q.u.z) > 0.5) { // wide
      if (away(q.o) > away(right)) std::swap(q.t0u, q.t1u);
    } else { // at the hinges and at the handle: the columns there, the last of them at the cell's side
      q.t0u = std::min(away(q.o), away(right)) < 0.5 ? 0 : 1 - kEdge, q.t1u = q.t0u + kEdge;
      if (edge({q.o.x + q.u.x / 8, 0, q.o.z + q.u.z / 8}) < edge({right.x - q.u.x / 8, 0, right.z - q.u.z / 8})) std::swap(q.t0u, q.t1u);
    }
  }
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
  layPictures(s);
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
  static constexpr const char *kSides[4] = {"north", "south", "west", "east"};
  int high[4]; // 0: no arm
  for (std::size_t i = 0; i < 4; i++) {
    const auto type = strState(b, std::string("wall_connection_type_") + kSides[i]);
    high[i] = type.empty() || type == "none" ? 0 : type == "tall" ? 16 : 13;
  }
  // Only a straight piece has no post.
  const bool alongZ = high[0] && high[1] && !high[2] && !high[3], alongX = high[2] && high[3] && !high[0] && !high[1];
  if (!intState(b, "wall_post_bit", 1) && (alongZ || alongX)) {
    const int top = alongZ ? std::min(high[0], high[1]) : std::min(high[2], high[3]);
    return boxes({alongZ ? Box{5, 0, 0, 11, top, 16} : Box{0, 0, 5, 16, top, 11}});
  }
  std::vector<Box> list{{4, 0, 4, 12, 16, 12}};
  if (high[0]) list.push_back({5, 0, 0, 11, high[0], 4});
  if (high[1]) list.push_back({5, 0, 12, 11, high[1], 16});
  if (high[2]) list.push_back({0, 0, 5, 4, high[2], 11});
  if (high[3]) list.push_back({12, 0, 5, 16, high[3], 11});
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

/** Bamboo gates have the pictures of their parts side by side: the posts, the two bars in the middle, the rails. */
void bambooGatePictures(Shape &s, bool open, int low) {
  for (auto &q : s.quads) {
    const Vec3 end{q.o.x + q.u.x + q.v.x, q.o.y + q.u.y + q.v.y, q.o.z + q.u.z + q.v.z};
    const double x = (q.o.x + end.x) * 8, z = (q.o.z + end.z) * 8; // its middle
    const double y0 = std::min(q.o.y, end.y) * 16 + low, y1 = std::max(q.o.y, end.y) * 16 + low;
    const bool level = q.n.y != 0;
    if (z < 9 && (x < 3 || x > 13)) { // a post
      showPart(q, level ? Patch{0, 0, 2, 2} : Patch{0, 18 - y1, 2, 18 - y0});
    } else if (open ? z > 13 : x > 6 && x < 10) {
      const bool dark = open ? x < 8 : (x < 8) == (q.n.z < 0) && q.n.x == 0;
      const double u = dark ? 11 : 8;
      showPart(q, level ? Patch{11, 1, 13, 3} : Patch{u, 18 - y1, u + 2, 18 - y0});
    } else if (level) { // a rail's upper and lower side: the picture's top in the south, or east
      const double y = q.o.y, lx = std::min(q.o.x, end.x), lz = std::min(q.o.z, end.z), hx = std::max(q.o.x, end.x),
                   hz = std::max(q.o.z, end.z);
      if (open) q.o = {hx, y, hz}, q.u = {0, 0, lz - hz}, q.v = {lx - hx, 0, 0};
      else q.o = {lx, y, hz}, q.u = {hx - lx, 0, 0}, q.v = {0, 0, lz - hz};
      showPart(q, {3, 1, 7, 3});
    } else {
      showPart(q, q.n.z < 0 || q.n.x > 0 ? Patch{3, 3, 7, 6} : Patch{3, 9, 7, 12});
    }
  }
}

/** Made for facing south, where its halves swing to when it opens. */
Shape fenceGate(const BlockSpec &b) {
  const bool open = intState(b, "open_bit"), bamboo = shortName(b.name) == "bamboo_fence_gate";
  const int low = intState(b, "in_wall_bit") ? 3 : 0;
  const auto c = strState(b, "minecraft:cardinal_direction");
  // The old direction: 0 south, 1 west, 2 north, 3 east.
  const int turns = c.empty() ? intState(b, "direction") & 3 : c == "west" ? 1 : c == "north" ? 2 : c == "east" ? 3 : 0;
  std::vector<Box> list{{0, 5, 7, 2, 16, 9}, {14, 5, 7, 16, 16, 9}};
  if (open)
    for (const int x : {0, 14}) {
      list.push_back({x, 6, 13, x + 2, 15, 15});
      for (const int y : {6, 12}) list.push_back({x, y, 9, x + 2, y + 3, 13});
    }
  else {
    if (bamboo) list.push_back({6, 6, 7, 8, 15, 9}), list.push_back({8, 6, 7, 10, 15, 9});
    else list.push_back({6, 6, 7, 10, 15, 9});
    for (const int x : {2, 10})
      for (const int y : {6, 12}) list.push_back({x, y, 7, x + 4, y + 3, 9});
  }
  for (auto &box : list) box.y0 -= low, box.y1 -= low;
  Shape s = boxes(list);
  if (bamboo) bambooGatePictures(s, open, low);
  transformShape(s, false, false, turns);
  if (!bamboo) layPictures(s);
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

/** Turns the pictures to have their tops where these letters say, for the sides down, up, north, south, west and east. */
void pictureTops(Shape &s, std::string_view tops) {
  constexpr std::size_t kPlace[6] = {1, 0, 2, 3, 4, 5};
  constexpr std::string_view kLetters = "udnswe"; // in faceQuad's order
  for (auto &q : s.quads) {
    const int face = faceOf(q.n);
    q.texRot = pictureTurn(face, kFaceDir[kLetters.find(tops[kPlace[face]])]);
  }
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

/**
 * A chest, 14 wide and high, as its pictures show it: all of a side with the dark edge around. A double chest's half goes
 * on to the side its other half is on, 15 wide, and has no edge there.
 */
Shape chestBox(int dx, int dz) {
  Shape s = boxes({{dx < 0 ? 0 : 1, 0, dz < 0 ? 0 : 1, dx > 0 ? 16 : 15, 14, dz > 0 ? 16 : 15}});
  const auto whole = [](float &from, float &to) {
    if (from <= 0) from = 1.0f / 16, to = 1;
    else if (to >= 1) from = 0, to = 15.0f / 16;
    else from = 0, to = 1;
  };
  for (auto &q : s.quads) {
    whole(q.t0u, q.t1u);
    if (q.n.y != 0) whole(q.t0v, q.t1v);
    else q.t0v = 0, q.t1v = 1;
  }
  return s;
}

/** Trapdoor direction: 0 east, 1 west, 2 south, 3 north (facing). Open: against the side away from it. */
Shape trapdoor(const BlockSpec &b) {
  const bool open = intState(b, "open_bit"), over = intState(b, "upside_down_bit");
  const auto way = std::size_t(intState(b, "direction") & 3);
  if (!open) {
    constexpr std::string_view kTops[2][4] = {{"wwdddd", "eedddd", "sndddd", "nsdddd"}, {"wwuuuu", "eeuuuu", "snuuuu", "nsuuuu"}};
    Shape s = over ? boxes({{0, 13, 0, 16, 16, 16}}) : boxes({{0, 0, 0, 16, 3, 16}});
    pictureTops(s, kTops[over][way]);
    return s;
  }
  static constexpr Box kPanel[4] = {{0, 0, 0, 3, 16, 16}, {13, 0, 0, 16, 16, 16}, {0, 0, 0, 16, 16, 3}, {0, 0, 13, 16, 16, 16}};
  // The edges show the picture's first rows, out toward the side it is at.
  constexpr std::string_view kTops[2][4] = {{"wwwwdd", "eeeedd", "nnddnn", "ssddss"}, {"wwwwuu", "eeeeuu", "nnuunn", "ssuuss"}};
  Shape s = boxes({kPanel[way]});
  pictureTops(s, kTops[over][way]);
  return s;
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
    orient(s, pointing(kSouth, back), [](int m) {
      return m == 0 ? TexFace::Up : m == 1 ? TexFace::Down : m == 3 ? TexFace::South : TexFace::East;
    });
    return;
  }
  if (n == "barrel") { // the lid: blocks.json has it on the north, the bottom south
    const int f = intState(b, "facing_direction", 1);
    orient(s, pointing(kUp, facingDir(f)), [](int m) { return m == 0 ? TexFace::North : m == 1 ? TexFace::South : TexFace::East; },
           {0, f > 1 ? 2 : 0});
    return;
  }
  if (n.ends_with("command_block")) { // the arrows on its sides point to the front; up has a conditional one's sides
    const int facing = intState(b, "facing_direction", -1);
    if (facing < 0 || facing > 5) return;
    constexpr std::string_view kTops[6] = {"sndddd", "weuuuu", "nnuunn", "ssuuss", "wwwwuu", "eeeeuu"};
    pictureTops(s, kTops[facing]);
    const IVec front = facingDir(facing);
    const TexFace side = intState(b, "conditional_bit") ? TexFace::Up : TexFace::East;
    for (auto &q : s.quads) {
      const IVec to = kFaceDir[faceOf(q.n)];
      q.tex = to == front ? TexFace::North : to == neg(front) ? TexFace::South : side;
    }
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
  if (const auto axis = strState(b, "pillar_axis"); s.full && (axis == "x" || axis == "z")) { // lying
    const bool x = axis == "x";
    if (n.ends_with("bamboo_block")) pictureTops(s, x ? "eeweuu" : "snuusn");
    else pictureTops(s, x ? "weeeuu" : "nsuuss");
    for (auto &q : s.quads) q.tex = std::abs(x ? q.n.x : q.n.z) > 0.5 ? TexFace::Up : TexFace::Side;
  }
}

Shape plainShape(const BlockSpec &b, std::string_view n, const ConnectFn &connects);

// ---- small things: levers, buttons, signs, torches, candles… ----

/** A box that shows its own parts of a texture, not the ones at its place in the cell. */
void addPatched(Shape &s, const Box &b, Patch sides, Patch ends) {
  Shape one = boxes({b});
  for (auto &q : one.quads) {
    const auto &p = q.n.y == 0 ? sides : ends;
    showPart(q, p);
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
    showPart(q, k.part);
    s.quads.push_back(q);
  }
}

/** A box of any size, in sixteenths: its ends north and south, its other sides. */
void addBar(Shape &s, const Vec3 &from, const Vec3 &to, TexFace tex, const Patch &ends, const Patch &sides) {
  const double lo[3] = {from.x / 16, from.y / 16, from.z / 16}, hi[3] = {to.x / 16, to.y / 16, to.z / 16};
  for (int d = 0; d < 6; d++) {
    const auto ax = std::size_t(kAxis[d]), a = std::size_t(kRectA[d]), b = std::size_t(kRectB[d]);
    Quad q = sideQuad(d, kPositive[d] ? hi[ax] : lo[ax], lo[a], hi[a], lo[b], hi[b]);
    if (ax == 0) std::swap(q.u, q.v); // the picture runs along the bar
    q.tex = tex;
    showPart(q, ax == 2 ? ends : sides);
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
  showPart(q, part);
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
  Shape s = facing(boxes({{5, 6, 16 - deep, 11, 10, 16}}), f);
  layPictures(s);
  return s;
}

/** The base, of cobblestone (Back), and the stick: on a wall it points up, switched on down; on the floor and the ceiling south
 * or east, switched on north or west. */
Shape lever(const BlockSpec &b) {
  const auto way = strState(b, "lever_direction");
  const bool wall = way == "north" || way == "south" || way == "west" || way == "east";
  const auto place = [&](Shape s) {
    if (wall) { // from the floor onto the block in the south
      tilt(s, 0, 8, 8, 8, -90);
      return facing(std::move(s), way == "north" ? 2 : way == "south" ? 3 : way == "west" ? 4 : 5);
    }
    if (way.starts_with("down"))
      for (auto &q : s.quads) q.o.y = 1 - q.o.y, q.u.y = -q.u.y, q.v.y = -q.v.y, q.n.y = -q.n.y;
    if (way.ends_with("east_west")) transformShape(s, false, false, 3);
    return s;
  };
  Shape stick;
  addPatched(stick, {7, 1, 7, 9, 11, 9}, {7, 6, 9, 16}, {7, 6, 9, 8});
  tilt(stick, 0, 8, 1, 8, intState(b, "open_bit") ? -45 : 45);
  Shape s = place(boxes({{5, 0, 4, 11, 3, 12}}));
  for (auto &q : s.quads) q.tex = TexFace::Back;
  layPictures(s);
  append(s, place(std::move(stick)));
  return s;
}

/** The plate on the wall in the north, the stick, the ring on it and the thread; made to point south, as direction 0 does. */
Shape tripwireHook(const BlockSpec &b) {
  const bool tied = intState(b, "attached_bit"), pulled = intState(b, "powered_bit");
  Shape s, stick, ring;
  const Skin end{TexFace::Down, {6, 0, 10, 2}};
  addSkinned(s, {6, 1, 0, 10, 9, 2}, {TexFace::Down, {6, 7, 10, 15}}, end, end);
  for (auto &q : s.quads)
    if (q.n.x != 0) showPart(q, {0, 7, 2, 15});
  addBar(stick, {7.25, 5.25, 1.25}, {8.75, 6.75, 6.25}, TexFace::Up, {7, 9, 9, 11}, {7, 9, 9, 16});
  tilt(stick, 0, 8, 6, 1.25, pulled ? 30 : tied ? 5 : -40);
  const double y = pulled ? 3.75 : tied ? 5.6 : 7.9, z = pulled ? 7.1 : tied ? 7.4 : 6;
  addBar(ring, {6.5, y - 0.25, z - 1.5}, {9.5, y + 0.25, z + 1.5}, TexFace::Up, {5, 3, 11, 5}, {5, 3, 11, 5});
  for (auto &q : ring.quads)
    if (q.n.y != 0) showPart(q, {5, 3, 11, 9});
  tilt(ring, 0, 8, y, z, pulled ? 0 : tied ? 10 : 50);
  append(s, stick), append(s, ring);
  if (tied) { // as wide as the thread of trip wires is drawn here
    const double from = pulled ? 3.5 : 5.1;
    addSheet(s, {7, 3.5, 12}, {0, from - 3.5, -4}, {2, 0, 0}, TexFace::South, {0, 0, 16, 4});
    addSheet(s, {7, 3.5, 16}, {0, 0, -4}, {2, 0, 0}, TexFace::South, {0, 0, 16, 4});
  }
  transformShape(s, false, false, intState(b, "direction"));
  return s;
}

/** Standing, or leaning from the block torch_facing_direction names. */
Shape torch(const BlockSpec &b, bool redstone) {
  Shape s;
  addSkinned(s, {7, 0, 7, 9, 10, 9}, {TexFace::Side, {7, 6, 9, 16}}, {TexFace::Side, {7, 6, 9, 8}}, {TexFace::Side, {7, 13, 9, 15}});
  if (redstone) { // wider sides: the glow around it is in its picture
    std::erase_if(s.quads, [](const Quad &q) { return q.n.y == 0; });
    constexpr Patch kGlow{6, 5, 10, 16};
    for (const double at : {7.0, 9.0}) {
      addSheet(s, {6, 11, at}, {4, 0, 0}, {0, -11, 0}, TexFace::Side, kGlow);
      addSheet(s, {at, 11, 6}, {0, 0, 4}, {0, -11, 0}, TexFace::Side, kGlow);
    }
  }
  const auto on = strState(b, "torch_facing_direction");
  const int turns = on == "west" ? 0 : on == "north" ? 1 : on == "east" ? 2 : on == "south" ? 3 : -1;
  if (turns < 0) return s;
  constexpr double kLeans = 0.4; // out of the wall in the west: slanted, its top stays level
  for (auto &q : s.quads) q.o.x += kLeans * q.o.y, q.u.x += kLeans * q.u.y, q.v.x += kLeans * q.v.y;
  move(s, -8, 3.2, 0);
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
  const auto bar = [&](const Box &box) { // its ends are not seen, or small
    const double long_ = std::max(box.x1 - box.x0, box.z1 - box.z0);
    const Patch side{2, 3, 2 + std::min(long_, 12.0), 5};
    Shape one = boxes({box});
    for (auto &q : one.quads) {
      if (box.z1 - box.z0 > 2 && q.n.y != 0) std::swap(q.u, q.v); // it runs along z
      q.tex = TexFace::East;
      showPart(q, side);
    }
    append(s, one);
  };
  const auto on = strState(b, "attachment");
  if (on == "hanging") bar({7, 13, 7, 9, 16, 9});
  else if (on == "side") bar({7, 13, 0, 9, 15, 13}); // the block in the north
  else if (on == "multiple") bar({7, 13, 0, 9, 15, 16});
  else {
    bar({2, 10, 7, 14, 12, 9});
    for (const int x : {0, 14}) {
      addSkinned(s, {x, 0, 6, x + 2, 13, 10}, {TexFace::West, {0, 3, 4, 16}}, {TexFace::West, {0, 0, 2, 4}}, {TexFace::West, {0, 0, 2, 4}});
      for (std::size_t i = s.quads.size() - 6; i < s.quads.size(); i++)
        if (s.quads[i].n.z != 0) showPart(s.quads[i], {0, 3, 2, 16});
    }
  }
  transformShape(s, false, false, intState(b, "direction"));
  return s;
}

/** The wheel's rim is blocks.json's up, its flat sides east; north has the pivots, down the legs. */
Shape grindstone(const BlockSpec &b) {
  const auto on = strState(b, "attachment");
  const bool wall = on == "side"; // "multiple" stands
  Shape s;
  // Parts of the pictures for the sides west and east, north and south, up and down.
  const auto part = [&](const Box &box, TexFace tex, const Patch &flank, const Patch &front, const Patch &over) {
    Shape one = boxes({box});
    for (auto &q : one.quads) q.tex = tex, showPart(q, q.n.x != 0 ? flank : q.n.z != 0 ? front : over);
    append(s, one);
  };
  part(wall ? Box{4, 2, 0, 12, 14, 12} : Box{4, 4, 2, 12, 16, 14}, TexFace::Up, {0, 0, 12, 12}, {0, 0, 8, 12}, {0, 0, 8, 12});
  for (auto &q : s.quads)
    if (q.n.x != 0) q.tex = TexFace::East;
  for (const int x : {2, 12}) {
    part(wall ? Box{x, 5, 3, x + 2, 11, 9} : Box{x, 7, 5, x + 2, 13, 11}, TexFace::North, {0, 0, 6, 6}, {6, 0, 8, 6}, {8, 0, 10, 6});
    if (wall) part({x, 6, 9, x + 2, 10, 16}, TexFace::Down, {6, 9, 10, 16}, {12, 6, 14, 10}, {2, 9, 4, 16});
    else part({x, 0, 6, x + 2, 7, 10}, TexFace::Down, {6, 9, 10, 16}, {2, 9, 4, 16}, {12, 6, 14, 10});
    if (wall)
      for (std::size_t i = s.quads.size() - 6; i < s.quads.size(); i++)
        if (s.quads[i].n.x != 0) std::swap(s.quads[i].u, s.quads[i].v); // the leg lies: its picture runs along it
  }
  if (on == "hanging")
    for (auto &q : s.quads) // over like flipY, which would take other textures for top and bottom
      q.o.y = 1 - q.o.y, q.u.y = -q.u.y, q.v.y = -q.v.y, q.n.y = -q.n.y;
  return directed(s, intState(b, "direction"));
}

/** The base (blocks.json's east), the post (its front north, its sides south) and the slanting top. Made for facing north. */
Shape lectern(const BlockSpec &b) {
  Shape s = boxes({{0, 0, 0, 16, 2, 16}}), post = boxes({{4, 2, 4, 12, 15, 12}}), top = boxes({{0, 12, 3, 16, 16, 16}});
  for (auto &q : s.quads) {
    if (q.n.y >= 0) q.tex = TexFace::East;
    if (q.n.y == 0) showPart(q, q.n.z < 0 ? Patch{0, 14, 16, 16} : Patch{0, 6, 16, 8});
  }
  for (auto &q : post.quads) {
    q.tex = q.n.z != 0 ? TexFace::North : TexFace::South;
    if (q.n.x != 0) std::swap(q.u, q.v);
    showPart(q, q.n.z < 0 ? Patch{0, 0, 8, 13} : q.n.z > 0 ? Patch{8, 3, 16, 16} : q.n.y != 0 ? Patch{4, 4, 12, 12} : Patch{2, 8, 15, 16});
  }
  for (auto &q : top.quads) {
    if (q.n.y > 0) showPart(q, {16, 14, 0, 1}); // its top is farther from the reader
    else if (q.n.y < 0) showPart(q, {0, 0, 16, 13});
    else q.tex = TexFace::South, showPart(q, q.n.z < 0 ? Patch{0, 0, 16, 4} : q.n.z > 0 ? Patch{0, 4, 16, 8} : Patch{0, 4, 13, 8});
  }
  tilt(top, 0, 8, 8, 8, -22.5); // down toward the reader
  append(s, post), append(s, top);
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
    addSkinned(s, {x, 2, z, x + 2, 2 + height, z + 2}, {tex, {7, 6, 9, 6.0 + height}}, {tex, {7, 6, 9, 8}}, {tex, {7, 6, 9, 8}});
  };
  const bool on = n.starts_with("powered");
  if (n.ends_with("repeater")) {
    torch(7, 2, 5, on);
    torch(7, 6 + 2 * std::clamp(intState(b, "repeater_delay"), 0, 3), 5, on);
  } else {
    const bool subtracts = intState(b, "output_subtract_bit");
    torch(7, 2, subtracts ? 5 : 2, subtracts); // down while it compares
    torch(4, 11, 5, on), torch(10, 11, 5, on); // the block's name tells, not its output_lit_bit
  }
  const IVec in = facingOf(b);
  transformShape(s, false, false, in[0] < 0 ? 1 : in[2] < 0 ? 2 : in[0] > 0 ? 3 : 0);
  return s;
}

/** The same picture on every side, turned by where it faces. */
Shape glazedTerracotta(const BlockSpec &b) {
  Shape s = cube();
  // Facing down and up, as only commands place it, it is upright.
  constexpr std::string_view kTops[6] = {"snuuuu", "snuuuu", "nseedu", "snwwud", "eeudnn", "wwduss"};
  if (const int facing = intState(b, "facing_direction", -1); facing >= 0 && facing < 6) pictureTops(s, kTops[facing]);
  return s;
}

/** The six places in its front one by one: with a book (Front) or without (North). */
Shape chiseledBookshelf(const BlockSpec &b) {
  Shape s = cube();
  const int front = faceOf(facingOf(b)), books = intState(b, "books_stored");
  if (front < 2) return s;
  std::erase_if(s.quads, [&](const Quad &q) {
    return faceOf(q.n) == front;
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
    q.tex = namedFace(faceOf(q.n));
    q.t0u = q.t0v = 0, q.t1u = q.t1v = 10.0f / 16;
  }
  const IVec front = facingOf(b);
  transformShape(s, false, false, front[0] < 0 ? 1 : front[2] < 0 ? 2 : front[0] > 0 ? 3 : 0);
  return s;
}

/** The pod in the ground (its sides are blocks.json's north), out of it the plant: south its lower half, east the upper. */
Shape pitcherCrop(const BlockSpec &b) {
  const bool upper = intState(b, "upper_block_bit"), young = intState(b, "growth") < 1;
  const Shape plant = cross(2.24, upper ? TexFace::East : TexFace::South);
  if (upper) return plant;
  Shape s = young ? boxes({{5, -1, 5, 11, 3, 11}}) : boxes({{3, -1, 3, 13, 5, 13}});
  for (auto &q : s.quads)
    if (q.n.y == 0) q.tex = TexFace::North, showPart(q, young ? Patch{3, 10, 9, 14} : Patch{3, 10, 13, 16});
  if (!young) append(s, plant);
  return s;
}

/** One half of it with the two legs at its end; made with the pillow to the north. */
Shape bed(const BlockSpec &b) {
  const int z = intState(b, "head_piece_bit") ? 0 : 13;
  Shape s = boxes({{0, 3, 0, 16, 9, 16}, {0, 0, z, 3, 3, z + 3}, {13, 0, z, 16, 3, z + 3}});
  for (auto &q : s.quads) q.tex = namedFace(faceOf(q.n));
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

/** The pod and the stem it hangs on, at the log its direction names. */
Shape cocoa(const BlockSpec &b) {
  const int age = std::clamp(intState(b, "age"), 0, 2), wide = 4 + 2 * age;
  Shape s;
  const double end = std::min(wide, 7);
  addPatched(s, {6 - age, 7 - 2 * age, 1, 10 + age, 12, 5 + 2 * age}, {15.0 - wide, 4, 15, 9.0 + 2 * age}, {0, 0, end, end});
  addSheet(s, {8, 16, 4}, {0, 0, -4}, {0, -4, 0}, TexFace::Side, {12, 0, 16, 4});
  return directed(s, intState(b, "direction"));
}

/** A candle with its corner at (x, y, z) and its wick. */
void addCandle(Shape &s, int x, int y, int z, int height, TexFace tex) {
  addSkinned(s, {x, y, z, x + 2, y + height, z + 2}, {tex, {0, 8, 2, 8.0 + height}}, {tex, {0, 6, 2, 8}}, {tex, {0, 14, 2, 16}});
  const double top = y + height;
  addCross(s, {x + 0.5, top, z + 0.5}, {x + 1.5, top + 1, z + 1.5}, tex, {0, 5, 1, 6});
}

Shape candles(const BlockSpec &b) {
  static const std::vector<Box> kSets[4] = {{{7, 0, 7, 9, 6, 9}},
                                            {{9, 0, 6, 11, 6, 8}, {5, 0, 7, 7, 5, 9}},
                                            {{8, 0, 6, 10, 6, 8}, {5, 0, 7, 7, 5, 9}, {7, 0, 9, 9, 3, 11}},
                                            {{8, 0, 5, 10, 6, 7}, {5, 0, 5, 7, 5, 7}, {9, 0, 8, 11, 5, 10}, {6, 0, 8, 8, 3, 10}}};
  Shape s;
  for (const auto &box : kSets[std::clamp(intState(b, "candles"), 0, 3)]) addCandle(s, box.x0, 0, box.z0, box.y1, TexFace::Side);
  return s;
}

Shape seaPickles(const BlockSpec &b) {
  struct Pickle {
    double x, z, height;
  };
  static const std::vector<Pickle> kSets[4] = {
      {{6, 6, 6}}, {{3.6, 3.6, 6}, {8.4, 8.4, 3.9}}, {{6, 9.2, 3.9}, {2.8, 2.8, 7}, {7.6, 3.6, 6}},
      {{2.6, 3, 6}, {9.4, 10.2, 3.9}, {9, 2.3, 4.9}, {2, 8.7, 7}}};
  Shape s;
  for (const auto &at : kSets[std::clamp(intState(b, "cluster_count"), 0, 3)]) {
    const std::size_t first = s.quads.size();
    addBar(s, {at.x, 0, at.z}, {at.x + 4, at.height, at.z + 4}, TexFace::Side, kWhole, kWhole);
    for (std::size_t i = first; i < s.quads.size(); i++) { // every side has its own part of the picture
      auto &q = s.quads[i];
      if (q.n.y != 0) {
        showPart(q, q.n.y > 0 ? Patch{4, 1, 8, 5} : Patch{8, 1, 12, 5});
        continue;
      }
      const double u = q.n.z < 0 ? 0 : q.n.x > 0 ? 4 : q.n.z > 0 ? 8 : 12;
      if (q.n.x != 0) std::swap(q.u, q.v); // upright
      showPart(q, {u, 16 - at.height, u + 4, 16});
    }
    if (intState(b, "dead_bit")) continue; // in water it has a tuft on it
    const Vec3 low{at.x + 1.36, at.height - 0.8, at.z + 1.36}, high{at.x + 2.64, at.height + 2.4, at.z + 2.64};
    addSheet(s, {low.x, high.y, low.z}, {1.28, 0, 1.28}, {0, -3.2, 0}, TexFace::Side, {0, 0, 4, 5});
    addSheet(s, {low.x, high.y, high.z}, {1.28, 0, -1.28}, {0, -3.2, 0}, TexFace::Side, {12, 0, 16, 5});
  }
  return s;
}

Shape turtleEggs(const BlockSpec &b) {
  struct Egg {
    Box box;
    Patch side, end;
  };
  static constexpr Egg kEggs[4] = {{{5, 0, 4, 10, 7, 9}, {1, 4, 5, 11}, {0, 0, 4, 4}},
                                   {{1, 0, 7, 5, 5, 11}, {10, 10, 14, 15}, {6, 7, 10, 11}},
                                   {{11, 0, 7, 14, 4, 10}, {8, 3, 11, 7}, {5, 0, 8, 3}},
                                   {{7, 0, 10, 10, 3, 13}, {4, 11, 8, 15}, {0, 11, 4, 15}}};
  const auto count = strState(b, "turtle_egg_count");
  const int eggs = count == "four_egg" ? 4 : count == "three_egg" ? 3 : count == "two_egg" ? 2 : 1;
  Shape s;
  for (int i = 0; i < eggs; i++) addPatched(s, kEggs[i].box, kEggs[i].side, kEggs[i].end);
  return s;
}

/** The stalk, blocks.json's north, and leaves (up the large ones, south the small) on two sheets through it. */
Shape bamboo(const BlockSpec &b) {
  const int w = strState(b, "bamboo_stalk_thickness") == "thick" ? 3 : 2;
  const Skin side{TexFace::North, {0, 0, double(w), 16}}, end{TexFace::North, {13, 0, 13.0 + w, double(w)}};
  Shape s;
  addSkinned(s, {7, 0, 7, 7 + w, 16, 7 + w}, side, end, end);
  const auto leaves = strState(b, "bamboo_leaf_size");
  if (leaves == "large_leaves" || leaves == "small_leaves") {
    const TexFace tex = leaves == "large_leaves" ? TexFace::Up : TexFace::South;
    addSheet(s, {16, 16, 8}, {-16, 0, 0}, {0, -16, 0}, tex);
    addSheet(s, {8, 16, 16}, {0, 0, -16}, {0, -16, 0}, tex);
  }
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

/** A leaf out of the wall, a little up; coral_direction is where it points: west, east, north, south. Made to point north. */
Shape wallFan(const BlockSpec &b) {
  Shape s;
  addSheet(s, {15.2, 10.4, 3}, {-14.4, 0, 0}, {0, -2.4, 12.8}, TexFace::Side);
  constexpr int kFacing[4] = {4, 5, 2, 3};
  return facing(s, kFacing[intState(b, "coral_direction") & 3]);
}

/** Coral fans on the ground: leaves to all four sides, those to the north and south steeper. */
Shape floorFan() {
  Shape s;
  addSheet(s, {16, 8.8, 20.8}, {-16, 0, 0}, {0, -8.8, -12.8}, TexFace::Side);
  addSheet(s, {0, 8.8, -4.8}, {16, 0, 0}, {0, -8.8, 12.8}, TexFace::Side);
  addSheet(s, {20.8, 5.6, 0}, {0, 0, 16}, {-12.8, -5.6, 0}, TexFace::Side);
  addSheet(s, {-4.8, 5.6, 16}, {0, 0, -16}, {12.8, -5.6, 0}, TexFace::Side);
  return s;
}

/** Half a block, a feeler at each corner (Back at rest, Beside when it hears something), and a calibrated one's crystal. */
Shape sculkSensor(const BlockSpec &b, bool calibrated) {
  Shape s = boxes({{0, 0, 0, 16, 8, 16}});
  const TexFace feeler = intState(b, "sculk_sensor_phase") ? TexFace::Beside : TexFace::Back;
  constexpr double r = 5.76;
  for (const double x : {3.0, 13.0})
    for (const double z : {3.0, 13.0}) {
      const double side = x == z ? 1 : -1; // each across its corner
      addSheet(s, {x - r, 24, z + side * r}, {2 * r, 0, -2 * side * r}, {0, -16, 0}, feeler);
    }
  if (calibrated) addCross(s, {2.24, 8, 2.24}, {13.76, 24, 13.76}, TexFace::Front);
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
    constexpr int kFlowers[4] = {3, 1, 2, 2}; // on stems of their own
    Quad q = flat(shortName(b.name) == "leaf_litter" ? 1.0 / 64 : kFlowers[i] / 16.0, TexFace::Up);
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

/** The arms' tops and bottoms on panes and bars: their edge's picture (blocks.json's east), its rows from the middle outwards. */
void paneEdges(Shape &s, const IVec &way) {
  for (const bool top : {true, false}) {
    const double y = top ? 16 : 0;
    Quad q;
    if (way == IVec{0, 0, 0}) q = sideQuad(top ? 0 : 1, top ? 1 : 0, 7 / 16.0, 9 / 16.0, 7 / 16.0, 9 / 16.0);
    else {
      const double x0 = way[0] < 0 ? 0 : way[0] > 0 ? 9 : 7, x1 = way[0] < 0 ? 7 : way[0] > 0 ? 16 : 9;
      const double z0 = way[2] < 0 ? 0 : way[2] > 0 ? 9 : 7, z1 = way[2] < 0 ? 7 : way[2] > 0 ? 16 : 9;
      q = sideQuad(top ? 0 : 1, y / 16, x0 / 16, x1 / 16, z0 / 16, z1 / 16);
      q.o = {(way[0] < 0 ? x1 : x0) / 16, y / 16, (way[2] < 0 ? z1 : z0) / 16};
      q.v = {way[0] * 7 / 16.0, 0, way[2] * 7 / 16.0};
      q.u = {way[2] ? 2 / 16.0 : 0, 0, way[0] ? 2 / 16.0 : 0};
      showPart(q, {7, 9, 9, 16});
    }
    q.tex = TexFace::East;
    s.quads.push_back(q);
  }
}

constexpr IVec kArms[4] = {{0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}};

Shape glassPane(const ConnectFn &connects) {
  std::vector<Box> list{{7, 0, 7, 9, 16, 9}};
  static constexpr Box kArm[4] = {{7, 0, 0, 9, 16, 7}, {7, 0, 9, 9, 16, 16}, {0, 0, 7, 7, 16, 9}, {9, 0, 7, 16, 16, 9}};
  Shape s;
  paneEdges(s, {0, 0, 0});
  for (std::size_t i = 0; i < 4; i++)
    if (connects && connects(kArms[i][0], kArms[i][2])) list.push_back(kArm[i]), paneEdges(s, kArms[i]);
  Shape glass = boxes(list);
  std::erase_if(glass.quads, [](const Quad &q) { return q.n.y != 0; });
  append(glass, s);
  return glass;
}

/** Bars: sheets along the middle, with a strip over and under them; closed where they end, a post when alone. */
Shape bars(const ConnectFn &connects) {
  bool to[4]; // north, south, west, east
  int arms = 0;
  for (std::size_t i = 0; i < 4; i++) arms += to[i] = connects && connects(kArms[i][0], kArms[i][2]);
  Shape s;
  const auto sheet = [&](const Vec3 &from, const Vec3 &along, double u0, double u1) {
    addSheet(s, from, along, {0, -16, 0}, TexFace::Side, {u0, 0, u1, 16});
  };
  if (to[0] || to[1]) sheet({8, 16, to[1] ? 16.0 : 9.0}, {0, 0, (to[0] ? 0.0 : 7.0) - (to[1] ? 16.0 : 9.0)}, to[1] ? 0 : 7, to[0] ? 16 : 9);
  if (to[2] || to[3]) sheet({to[2] ? 0.0 : 7.0, 16, 8}, {(to[3] ? 16.0 : 9.0) - (to[2] ? 0.0 : 7.0), 0, 0}, to[2] ? 0 : 7, to[3] ? 16 : 9);
  if (arms <= 1) {
    if (!arms || to[1]) sheet({7, 16, 7}, {2, 0, 0}, 7, 9);
    if (!arms || to[0]) sheet({7, 16, 9}, {2, 0, 0}, 7, 9);
    if (!arms || to[3]) sheet({7, 16, 7}, {0, 0, 2}, 7, 9);
    if (!arms || to[2]) sheet({9, 16, 7}, {0, 0, 2}, 7, 9);
  }
  Shape edges;
  paneEdges(edges, {0, 0, 0});
  for (std::size_t i = 0; i < 4; i++)
    if (to[i]) paneEdges(edges, kArms[i]);
  for (auto &q : edges.quads) q.twoSided = true;
  append(s, edges);
  return s;
}

/** Bamboo fences have the pictures of their parts side by side: the post, its ends, the rails, their upper sides. */
void bambooPictures(Shape &s) {
  for (auto &q : s.quads) {
    const Vec3 end{q.o.x + q.u.x + q.v.x, q.o.y + q.u.y + q.v.y, q.o.z + q.u.z + q.v.z};
    const double x0 = std::min(q.o.x, end.x) * 16, z0 = std::min(q.o.z, end.z) * 16;
    const double wide = std::abs(end.x - q.o.x) * 16, deep = std::abs(end.z - q.o.z) * 16;
    const bool alongX = q.n.z != 0 ? wide > 5 : q.n.y != 0 && wide > deep;
    if (std::abs(q.v.y) > 0.9) { // the post
      showPart(q, {0, 0, 4, 16});
    } else if (q.n.y != 0 && wide == deep) {
      showPart(q, {4, 0, 8, 4});
    } else if (q.n.y != 0) { // the top of the picture is in the east, or north; a rail begins at the post's middle
      const double from = alongX ? (x0 < 8 ? 3 : 0) : z0 < 8 ? 0 : 3;
      const double y = q.o.y;
      if (alongX) q.o = {(x0 + 6) / 16, y, z0 / 16}, q.u = {0, 0, 2 / 16.0}, q.v = {-6 / 16.0, 0, 0};
      else q.o = {x0 / 16, y, z0 / 16}, q.u = {2 / 16.0, 0, 0}, q.v = {0, 0, 6 / 16.0};
      showPart(q, {13, 7 + from, 15, 13 + from});
    } else {
      const bool low = alongX ? x0 < 8 : z0 < 8, back = q.n.z < 0 || q.n.x > 0; // the picture runs west or north there
      const double from = low == back ? 3 : 0;
      showPart(q, {4 + from, 4, 10 + from, 7});
    }
  }
}

Shape fence(Family f, bool bamboo, const ConnectFn &connects) {
  std::vector<Box> list{{6, 0, 6, 10, 16, 10}};
  for (const auto &way : kArms) {
    if (!connects || !connects(way[0], way[2])) continue;
    const int x0 = way[0] < 0 ? 0 : way[0] > 0 ? 10 : 7, x1 = way[0] < 0 ? 6 : way[0] > 0 ? 16 : 9;
    const int z0 = way[2] < 0 ? 0 : way[2] > 0 ? 10 : 7, z1 = way[2] < 0 ? 6 : way[2] > 0 ? 16 : 9;
    list.push_back({x0, 12, z0, x1, 15, z1});
    list.push_back({x0, 6, z0, x1, 9, z1});
  }
  Shape s = boxes(list);
  if (bamboo && f == Family::Fence) bambooPictures(s);
  return s;
}

/** Half a block; its spikes stand around the hole in it, under the ring of its upper picture. */
Shape sculkShrieker() {
  Shape s = boxes({{0, 0, 0, 16, 8, 16}});
  for (auto &q : s.quads)
    if (q.n.y > 0) q.tex = TexFace::Back;
  for (int turn = 0; turn < 4; turn++) {
    Shape side;
    addSheet(side, {15, 15, 1}, {-14, 0, 0}, {0, -7, 0}, TexFace::Side, {1, 1, 15, 8});
    transformShape(side, false, false, turn);
    append(s, side);
  }
  Quad ring = flat(15.0 / 16, TexFace::Up);
  s.quads.push_back(ring);
  return s;
}

/** Two logs on two logs over the embers, and the fire while it burns: the logs glow on their inner sides then. */
Shape campfire(const BlockSpec &b) {
  Shape s;
  const bool burns = !intState(b, "extinguished");
  const auto log = [&](const Box &box, bool alongX) {
    for (auto q : boxes({box}).quads) {
      const bool end = alongX ? q.n.x != 0 : q.n.z != 0;
      const bool inner = alongX ? q.n.z != 0 || q.n.y < 0 : q.n.x != 0 && (q.n.x > 0) == (box.x0 < 8);
      q.tex = burns && inner ? TexFace::Side : TexFace::Down;
      showPart(q, end                      ? Patch{0, 4, 4, 8}
                  : alongX && q.n.y < 0    ? Patch{0, 4, 16, 8}
                  : inner && !alongX       ? Patch{0, 1, 16, 5}
                                           : Patch{0, 0, 16, 4});
      if (!alongX && q.n.y != 0) std::swap(q.u, q.v); // the bark runs along it
      s.quads.push_back(q);
    }
  };
  for (const int at : {1, 11}) log({at, 0, 0, at + 4, 4, 16}, false), log({0, 3, at, 16, 7, at + 4}, true);
  for (auto q : boxes({{5, 0, 0, 11, 1, 16}}).quads) { // the embers
    if (q.n.x != 0) continue;
    q.tex = burns && q.n.y > 0 ? TexFace::Side : TexFace::Down;
    showPart(q, q.n.y != 0 ? Patch{0, 8, 16, 14} : Patch{0, 15, 6, 16});
    if (q.n.y != 0) std::swap(q.u, q.v);
    s.quads.push_back(q);
  }
  if (burns) {
    addCross(s, {0.8, 1, 0.8}, {15.2, 16, 15.2}, TexFace::Up);
    for (std::size_t i = s.quads.size() - 2; i < s.quads.size(); i++) s.quads[i].shade = 1;
  }
  const IVec front = facingOf(b);
  return front[0] != 0 ? facing(s, 5) : s;
}

/** Fire on the ground: sheets leaning in from the sides, others across the middle; higher than the cell. */
Shape fire() {
  Shape s;
  constexpr double h = 22.4;
  for (int turn = 0; turn < 4; turn++) {
    Shape side;
    addSheet(side, {0, h, 1.6}, {16, 0, 0}, {0, -h, -1.6}, turn & 1 ? TexFace::Down : TexFace::Side);
    addSheet(side, {0, h, 12.8}, {16, 0, 0}, {0, -h, -8}, turn & 1 ? TexFace::Side : TexFace::Down);
    transformShape(side, false, false, turn);
    append(s, side);
  }
  for (auto &q : s.quads) q.shade = 1;
  return s;
}

/** The youngest and the oldest leaves of small dripleaves; made for facing south, with the stem at the back. */
Shape smallDripleaf(const BlockSpec &b) {
  const bool upper = intState(b, "upper_block_bit");
  Shape s;
  addCross(s, {5, 0, 1}, {11, upper ? 15.0 : 16.0, 7}, upper ? TexFace::North : TexFace::South, {5, 1, 12, 16});
  const auto leaf = [&](double x, double y, double z) { // its rim hangs down
    constexpr Patch kLeaf{0, 0, 8, 8};
    const double farX = x < 8 ? 0 : 16, farZ = z < 4 ? -4 : 12; // the picture's far corner is at the stem
    addSheet(s, {farX, y, farZ}, {8 - farX, 0, 0}, {0, 0, 4 - farZ}, TexFace::Up, kLeaf);
    addSheet(s, {x + 8, y, z}, {-8, 0, 0}, {0, -8, 0}, TexFace::Down, kLeaf);
    addSheet(s, {x, y, z + 8}, {8, 0, 0}, {0, -8, 0}, TexFace::Down, kLeaf);
    addSheet(s, {x, y, z}, {0, 0, 8}, {0, -8, 0}, TexFace::Down, kLeaf);
    addSheet(s, {x + 8, y, z + 8}, {0, 0, -8}, {0, -8, 0}, TexFace::Down, kLeaf);
  };
  if (upper) leaf(8, 3, -4), leaf(0, 8, 4), leaf(8, 14, 4);
  const IVec front = facingOf(b);
  transformShape(s, false, false, front[0] < 0 ? 1 : front[2] < 0 ? 2 : front[0] > 0 ? 3 : 0);
  return s;
}

/** The stem, north in blocks.json, and on the uppermost the leaf (south) with its rims, tilting forward; made for facing south. */
Shape bigDripleaf(const BlockSpec &b) {
  const bool head = intState(b, "big_dripleaf_head");
  const auto tilts = strState(b, "big_dripleaf_tilt");
  const double front = tilts == "full_tilt" ? 0 : tilts == "partial_tilt" ? 8 : 15; // how high it is there; 15 at the back
  Shape s;
  addCross(s, {5, 0, 1}, {11, head ? 15.0 : 16.0, 7}, TexFace::North, {5, 1, 12, 16});
  if (head) {
    addSheet(s, {0, front, 16}, {16, 0, 0}, {0, 15 - front, -16}, TexFace::South);
    addSheet(s, {16, front, 16}, {-16, 0, 0}, {0, -4, 0}, TexFace::Up, {0, 0, 16, 4});
    for (const double x : {0.25, 15.75}) addSheet(s, {x, front, 16}, {0, 15 - front, -16}, {0, -4, 0}, TexFace::Down, {0, 0, 16, 4});
  }
  const IVec to = facingOf(b);
  transformShape(s, false, false, to[0] < 0 ? 1 : to[2] < 0 ? 2 : to[0] > 0 ? 3 : 0);
  return s;
}

/** The plate on the ceiling and four petals that hang out of the middle of it. */
Shape sporeBlossom() {
  Shape s;
  s.quads.push_back(flat(15.9 / 16, TexFace::Up));
  for (int turn = 0; turn < 4; turn++) {
    Shape petal;
    addSheet(petal, {0, 7.5, 24}, {16, 0, 0}, {0, 8, -16}, TexFace::Down);
    transformShape(petal, false, false, turn);
    append(s, petal);
  }
  return s;
}

/** The rod on its feet; to the east, north-west and south-west an arm, or a bottle in it: the halves of one picture. */
Shape brewingStand(const BlockSpec &b) {
  Shape s = boxes({{7, 0, 7, 9, 14, 9}}), feet = boxes({{9, 0, 5, 15, 2, 11}, {1, 0, 1, 7, 2, 7}, {1, 0, 9, 7, 2, 15}});
  for (auto &q : feet.quads) q.tex = TexFace::Down;
  append(s, feet);
  constexpr double kOut[3][2] = {{16, 8}, {2.34, 2.34}, {2.34, 13.66}};
  constexpr const char *kBottle[3] = {"brewing_stand_slot_a_bit", "brewing_stand_slot_b_bit", "brewing_stand_slot_c_bit"};
  for (int i = 0; i < 3; i++) {
    const auto [x, z] = std::pair(kOut[i][0], kOut[i][1]);
    addSheet(s, {x, 16, z}, {8 - x, 0, 8 - z}, {0, -16, 0}, TexFace::Up,
             intState(b, kBottle[i]) ? Patch{0, 0, 8, 16} : Patch{16, 0, 8, 16});
  }
  return s;
}

/** A board with a rail above and one below; its picture has the front on the left, all other sides on the right. Made for south. */
Shape shelf(const BlockSpec &b) {
  Shape s = boxes({{0, 0, 0, 16, 16, 3}, {0, 0, 3, 16, 4, 5}, {0, 12, 3, 16, 16, 5}});
  for (auto &q : s.quads) {
    const bool board = std::max(q.o.z, q.o.z + q.v.z) < 0.2 && std::max(q.o.z, q.o.z + q.u.z) < 0.2;
    const double right = q.n.z < 0.5 && (q.n.y != 0 || board) ? 8 : 0;
    const double down = q.n.y > 0.5 ? 3.5 : q.n.y < -0.5 ? -2 : 0;
    showPart(q, {right + 8.0 * q.t0u, down + 8.0 * q.t0v, right + 8.0 * q.t1u, down + 8.0 * q.t1v});
  }
  const IVec front = facingOf(b);
  transformShape(s, false, false, front[2] > 0 ? 0 : front[0] < 0 ? 1 : front[0] > 0 ? 3 : 2);
  return s;
}

/** What is in a frame that looks to `face`, half a block wide, a little before the leather, as the player reads it. */
Quad framedItem(int face, int eighths) {
  const Vec3 n = face == 0 ? Vec3{0, -1, 0} : face == 1 ? Vec3{0, 1, 0} : face == 2 ? Vec3{0, 0, -1} : face == 3 ? Vec3{0, 0, 1}
                 : face == 4 ? Vec3{-1, 0, 0} : Vec3{1, 0, 0};
  const Vec3 top = face == 0 ? Vec3{0, 0, 1} : face == 1 ? Vec3{0, 0, -1} : Vec3{0, 1, 0};
  const Vec3 right{top.y * n.z - top.z * n.y, top.z * n.x - top.x * n.z, top.x * n.y - top.y * n.x}; // top x n
  const double angle = eighths * 3.14159265358979 / 4, c = std::cos(angle) / 2, s = std::sin(angle) / 2;
  Quad q;
  q.u = {right.x * c - top.x * s, right.y * c - top.y * s, right.z * c - top.z * s};
  q.v = {-top.x * c - right.x * s, -top.y * c - right.y * s, -top.z * c - right.z * s};
  q.n = n;
  const auto corner = [&](double n1, double u, double v) { return 0.5 - n1 * 7 / 16 - (u + v) / 2; };
  q.o = {corner(n.x, q.u.x, q.v.x), corner(n.y, q.u.y, q.v.y), corner(n.z, q.u.z, q.v.z)};
  q.tex = TexFace::Beside; // no face of a frame's own
  q.twoSided = true;       // a picture, as plants are: no edge around it, nor anything where it is clear
  return q;
}

/** The wooden rim (Back) and the leather a little deeper; with a map or a photo in it, it covers the whole side. */
Shape frame(const BlockSpec &b) {
  const int a = intState(b, "item_frame_map_bit") || intState(b, "item_frame_photo_bit") ? 0 : 2, z = 16 - a;
  const int face = intState(b, "facing_direction", 1);
  Shape s;
  const auto put = [&](const Box &box, bool rim) { // boxes made for the floor, turned to the side it is on
    Shape one = boxes({box});
    if (!rim) std::erase_if(one.quads, [](const Quad &q) { return q.n.y < 0.5; });
    if (!rim) one.quads[0].o.y = 0.5 / 16, one.quads[0].onSide = false;
    for (auto &q : one.quads) q.tex = rim ? TexFace::Back : TexFace::Side;
    if (face == 0)
      for (auto &q : one.quads) q.o.y = 1 - q.o.y, q.u.y = -q.u.y, q.v.y = -q.v.y, q.n.y = -q.n.y;
    else if (face != 1) tilt(one, 0, 8, 8, 8, -90), one = facing(one, face);
    layPictures(one);
    append(s, one);
  };
  put({a, 0, a, a + 1, 1, z}, true), put({z - 1, 0, a, z, 1, z}, true);
  put({a + 1, 0, a, z - 1, 1, a + 1}, true), put({a + 1, 0, z - 1, z - 1, 1, z}, true);
  put({a + 1, 0, a + 1, z - 1, 1, z - 1}, false);
  if (a && !b.inside.empty()) s.quads.push_back(framedItem(face, b.spin));
  return s;
}

/** How far a spike's sides are from its cell's, thinner toward its tip. */
int spikeInset(const BlockSpec &b) {
  const auto part = strState(b, "dripstone_thickness");
  return part == "base" ? 2 : part == "middle" ? 3 : part == "frustum" ? 4 : 5;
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
  if (n.ends_with("button")) return button(b);
  if (n == "lever") return lever(b);
  if (isTorchName(n)) return torch(b, n.ends_with("redstone_torch"));
  if (n.ends_with("_sign")) return sign(b, n);
  if (n == "standing_banner" || n == "wall_banner") return banner(b, n);
  if (n == "candle" || n.ends_with("_candle")) return candles(b);
  if (n == "frame" || n == "glow_frame") return frame(b);
  if (n == "tripwire_hook") return tripwireHook(b);
  if (n == "bell") return bell(b);
  if (n == "grindstone") return grindstone(b);
  if (n == "lectern") return lectern(b);
  if (n.ends_with("cauldron")) { // Front is its water, Back lava, Beside powder snow
    Shape s = tub(true);
    const auto in = strState(b, "cauldron_liquid");
    if (const int level = std::clamp(intState(b, "fill_level"), 0, 6))
      fillTub(s, 6 + 1.5 * level,
              in == "lava" || n == "lava_cauldron" ? TexFace::Back : in == "powder_snow" ? TexFace::Beside : TexFace::Front);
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
  if (n == "brewing_stand") return brewingStand(b);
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
  if (n.ends_with("_shelf")) return shelf(b);
  if (n == "cocoa") return cocoa(b);
  if (n == "sea_pickle") return seaPickles(b);
  if (n == "turtle_egg") return turtleEggs(b);
  if (n == "bamboo") return bamboo(b);
  if (n == "scaffolding")
    return boxes({{0, 14, 0, 16, 16, 16}, {0, 0, 0, 2, 14, 2}, {14, 0, 0, 16, 14, 2}, {0, 0, 14, 2, 14, 16}, {14, 0, 14, 16, 14, 16}});
  if (n == "big_dripleaf") return bigDripleaf(b);
  if (n == "small_dripleaf_block") return smallDripleaf(b);
  if (n == "pointed_dripstone" || n == "sulfur_spike") return dripstone(b);
  if (n == "icicle") {
    const int in = spikeInset(b);
    if (strState(b, "dripstone_thickness") != "tip") return boxes({{in, 0, in, 16 - in, 16, 16 - in}});
    return boxes({intState(b, "hanging", 1) ? Box{5, 5, 5, 11, 16, 11} : Box{5, 0, 5, 11, 11, 11}});
  }
  if (n == "glow_lichen" || n == "sculk_vein" || n == "resin_clump") return onSides(intState(b, "multi_face_direction_bits"));
  if (n == "portal") {
    Shape s = boxes({{0, 0, 6, 16, 16, 10}});
    if (strState(b, "portal_axis") == "z") transformShape(s, false, false, 1);
    return s;
  }
  if (n == "end_portal") return flatAt(12.0 / 16, TexFace::Up);
  if (n == "spore_blossom") return sporeBlossom();
  if (n == "fire" || n == "soul_fire") return fire();
  if (n == "dragon_egg")
    return boxes({{3, 0, 3, 13, 1, 13}, {2, 1, 2, 14, 3, 14}, {1, 3, 1, 15, 8, 15}, {2, 8, 2, 14, 11, 14}, {3, 11, 3, 13, 13, 13},
                  {5, 13, 5, 11, 15, 11}, {6, 15, 6, 10, 16, 10}});
  if (n == "honey_block") { // its bottom's picture on every side
    Shape s = cube();
    for (auto &q : s.quads) q.tex = TexFace::Down;
    return s;
  }
  if (n == "chorus_flower") return boxes({{0, 2, 2, 16, 14, 14}, {2, 0, 2, 14, 16, 14}, {2, 2, 0, 14, 14, 16}});
  if (n == "beacon") { // the glass, and in it the light on its base
    Shape s = cube(), core = boxes({{3, 3, 3, 13, 14, 13}}), base = boxes({{2, 0, 2, 14, 3, 14}});
    for (auto &q : s.quads) q.tex = TexFace::Side;
    for (auto &q : core.quads) q.tex = TexFace::Up;
    for (auto &q : base.quads) q.tex = TexFace::Down, q.onSide = false;
    append(s, core), append(s, base);
    return s;
  }
  if (n == "sniffer_egg") { // its pictures begin at their corners
    Shape s = boxes({{1, 0, 2, 15, 16, 14}});
    for (auto &q : s.quads) showPart(q, q.n.y != 0 ? Patch{0, 0, 14, 12} : q.n.z != 0 ? Patch{0, 0, 14, 16} : Patch{0, 0, 12, 16});
    orientTextures(s, b, "crafting_table"); // each side has its own
    return s;
  }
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
  if (n == "azalea" || n == "flowering_azalea") {
    Shape s = boxes({{0, 5, 0, 16, 16, 16}});
    append(s, cross(0.8, TexFace::East));
    return s;
  }
  if (n.ends_with("_coral_wall_fan")) return wallFan(b);
  if (n.ends_with("_coral_fan") || n.starts_with("coral_fan")) return floorFan();
  if (n.ends_with("sculk_sensor")) return sculkSensor(b, n != "sculk_sensor");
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

/** Links through the middle, two strips crossing; blocks.json has one under side, the other under up. */
Shape chain(const BlockSpec &b) {
  const auto axis = strState(b, "pillar_axis");
  const bool lies = axis == "x" || axis == "z"; // the strips change their pictures; the top of them to the east, or south
  Shape s;
  addLinks(s, 0, 16, false, lies ? TexFace::Up : TexFace::Side, {0, 0, 3, 16});
  addLinks(s, 0, 16, true, lies ? TexFace::Side : TexFace::Up, axis == "x" ? Patch{3, 0, 0, 16} : Patch{0, 0, 3, 16});
  if (axis == "x") tilt(s, 2, 8, 8, 8, -90);
  if (axis == "z") tilt(s, 0, 8, 8, 8, 90);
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
      n.ends_with("lava") || is({"ice", "frosted_ice", "brittle_ice", "slime", "honey_block", "barrier", "invisible_bedrock", "beacon", "vault",
                                 "bubble_column", "chorus_flower", "chorus_plant", "pointed_dripstone", "sulfur_spike", "icicle",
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

bool hidesEntities(std::string_view fullName) {
  return (fullName.starts_with("minecraft:") || fullName.find(':') == std::string_view::npos) && shortName(fullName) != "moving_block";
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
  if (n == "pointed_dripstone" || n == "sulfur_spike" || n == "icicle") {
    const auto in = std::uint8_t(spikeInset(b)), to = std::uint8_t(16 - in);
    return Part{in, in, to, to};
  }
  if (n == "conduit") return Part{4, 4, 12, 12};
  if (n == "chorus_plant") {
    const auto reaches = [&](const char *side) { return intState(b, side) != 0; };
    return Part{std::uint8_t(reaches("minecraft:connection_west") ? 0 : 2), std::uint8_t(reaches("minecraft:connection_north") ? 0 : 2),
                std::uint8_t(reaches("minecraft:connection_east") ? 16 : 14),
                std::uint8_t(reaches("minecraft:connection_south") ? 16 : 14)};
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

/** Gives a plant that grows in a column the pictures of its end, or those where it goes on. */
static void grow(Shape &s, const BlockSpec &b, bool goesOn) {
  const bool kelp = shortName(b.name) == "kelp";
  for (std::size_t i = 0; i < s.quads.size(); i++)
    s.quads[i].tex = kelp ? goesOn ? TexFace::Down : i ? TexFace::West : TexFace::East : goesOn ? TexFace::Up : TexFace::Down;
}

int growsTo(const BlockSpec &b) {
  const auto n = shortName(b.name);
  return n == "kelp" || n == "twisting_vines" ? 1 : n == "weeping_vines" || n.starts_with("cave_vines") ? -1 : 0;
}

Shape grownShape(const BlockSpec &b, const BlockSpec *next) {
  Shape s = blockShape(b);
  const auto kind = [](const BlockSpec &k) { return shortName(k.name).substr(0, 10); }; // cave_vines with and without berries
  if (next && growsTo(b) && kind(*next) == kind(b)) grow(s, b, true);
  return s;
}

Shape blockShape(const BlockSpec &b, const ConnectFn &connects) {
  const auto n = shortName(b.name);
  Shape s = plainShape(b, n, connects);
  orientTextures(s, b, n);
  s.clear = s.full && fillByName(n);
  return s;
}

namespace {

/** The stem of melons and pumpkins: as high as it has grown, or low and bent (Back) to the fruit it holds. */
Shape melonStem(const BlockSpec &b) {
  const int fruit = intState(b, "facing_direction");
  const double rows = fruit >= 2 ? 8 : (std::clamp(intState(b, "growth", 7), 0, 7) + 1) * 2; // the top of the picture first
  Shape s;
  addCross(s, {0.8, -1, 0.8}, {15.2, rows - 1, 15.2}, TexFace::Side, {0, 0, 16, rows});
  if (fruit == 2) addSheet(s, {8, 15, 0}, {0, 0, 16}, {0, -16, 0}, TexFace::Back);
  if (fruit == 3) addSheet(s, {8, 15, 16}, {0, 0, -16}, {0, -16, 0}, TexFace::Back);
  if (fruit == 4) addSheet(s, {0, 15, 8}, {16, 0, 0}, {0, -16, 0}, TexFace::Back);
  if (fruit == 5) addSheet(s, {16, 15, 8}, {-16, 0, 0}, {0, -16, 0}, TexFace::Back);
  return s;
}

Shape plainShape(const BlockSpec &b, std::string_view n, const ConnectFn &connects) {
  if (isRailName(n)) return rail(b, n);
  if (const auto f = connectFamily(b.name); f != Family::None)
    return f == Family::Wire ? tripWire(b, connects) : f == Family::Chorus ? chorusPlant(connects)
           : f == Family::Pane ? (has(n, "glass") ? glassPane(connects) : bars(connects)) : fence(f, n == "bamboo_fence", connects);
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
  if (n.ends_with("chest")) return chestBox(0, 0);
  if (n == "cake" || n.ends_with("_cake")) { // eaten from the west, where one sees inside then
    const int eaten = std::clamp(intState(b, "bite_counter"), 0, 6);
    Shape s = boxes({{1 + 2 * eaten, 0, 1, 15, 8, 15}});
    for (auto &q : s.quads)
      if (eaten && q.n.x < 0) q.tex = TexFace::West;
    if (n != "cake") addCandle(s, 7, 8, 7, 6, TexFace::Back);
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
  if (n == "sculk_shrieker") return sculkShrieker();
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
  if (n == "ice_crystal") { // a box on the block it is on
    const auto face = strState(b, "minecraft:block_face");
    return boxes({face == "down"    ? Box{3, 9, 3, 13, 16, 13}
                  : face == "north" ? Box{3, 3, 9, 13, 13, 16}
                  : face == "south" ? Box{3, 3, 0, 13, 13, 7}
                  : face == "west"  ? Box{9, 3, 3, 16, 13, 13}
                  : face == "east"  ? Box{0, 3, 3, 7, 13, 13}
                                    : Box{3, 0, 3, 13, 7, 13}});
  }
  if (n.ends_with("amethyst_bud") || n == "amethyst_cluster") {
    const auto face = strState(b, "minecraft:block_face"); // where it points
    Shape s = cross();
    if (face == "down") tilt(s, 0, 8, 8, 8, 180);
    else if (!face.empty() && face != "up") {
      tilt(s, 0, 8, 8, 8, -90);
      s = facing(s, face == "north" ? 2 : face == "south" ? 3 : face == "west" ? 4 : 5);
    }
    return s;
  }
  if (n == "wheat" || n == "carrots" || n == "potatoes" || n == "beetroot" || n == "nether_wart") return sheaf();
  if (n == "seagrass") { // two high: blocks.json has the upper half north and west, the lower down and south
    const auto part = strState(b, "sea_grass_type");
    return part == "double_top" ? sheaf(TexFace::North, TexFace::West) : part == "double_bot" ? sheaf(TexFace::Down, TexFace::South)
                                                                                              : sheaf(TexFace::Up, TexFace::Up);
  }
  if (n == "melon_stem" || n == "pumpkin_stem") return melonStem(b);
  if (isCrossName(n)) {
    if (n == "sweet_berry_bush") { // as it grows: down, up, north, south
      constexpr TexFace kGrowth[4] = {TexFace::Down, TexFace::Up, TexFace::North, TexFace::South};
      return cross(2.24, kGrowth[std::clamp(intState(b, "growth", 3), 0, 3)]);
    }
    const bool upper = intState(b, "upper_block_bit");
    if (n == "pitcher_plant") { // its foot is in the ground
      Shape s = cross(2.24, upper ? TexFace::Up : TexFace::Down);
      move(s, 0, -6, 0);
      return s;
    }
    Shape s = cross();
    if (n == "double_plant" || n == "tall_grass" || n == "large_fern" || n == "sunflower" || n == "lilac" || n == "rose_bush" ||
        n == "peony") // two high: blocks.json has the lower half under down, the upper under up
      for (auto &q : s.quads) q.tex = upper ? TexFace::Up : TexFace::Down;
    if (n == "sunflower" && upper) { // looks to the east; Back is what is behind it
      addSheet(s, {6.4, 17.6, 16}, {0, 0, -16}, {4.8, -16, 0}, TexFace::Side);
      addSheet(s, {6.2, 17.6, 0}, {0, 0, 16}, {4.8, -16, 0}, TexFace::Back);
    }
    if (growsTo(b) != 0) grow(s, b, false);
    return s;
  }
  return cube();
}

} // namespace

bool isPairedChest(std::string_view name) {
  const auto n = shortName(name);
  return n.ends_with("chest") && n != "ender_chest";
}

Shape chestHalf(const BlockSpec &b, int dx, int dz) {
  const IVec front = facingOf(b);
  if (std::abs(dx) + std::abs(dz) != 1 || front[0] * dx + front[2] * dz != 0 || front[1] != 0 || front == IVec{0, 0, 0})
    return blockShape(b);
  Shape s = chestBox(dx, dz);
  orientTextures(s, b, shortName(b.name));
  // The lock is where the halves meet: on each the two columns of the front's picture on this side of its middle, the lock
  // with its shadow, from the third row to the eighth. The rest of the front is what the sides beside have.
  for (auto &q : s.quads) {
    if (q.tex != TexFace::Front) continue;
    const bool right = q.t0u > 0; // the half to the right as one looks at the front
    const double from = right ? 0 : 13.0 / 15, wide = 2.0 / 15, top = 2.0 / 16, high = 6.0 / 16, out = 0.05 / 16;
    Quad lock = q;
    lock.o = {q.o.x + q.u.x * from + q.v.x * top + q.n.x * out, q.o.y + q.u.y * from + q.v.y * top + q.n.y * out,
              q.o.z + q.u.z * from + q.v.z * top + q.n.z * out};
    lock.u = {q.u.x * wide, q.u.y * wide, q.u.z * wide}, lock.v = {q.v.x * high, q.v.y * high, q.v.z * high};
    showPart(lock, right ? Patch{8, 2, 10, 8} : Patch{6, 2, 8, 8});
    lock.twoSided = true; // no lines around it
    q.tex = TexFace::Beside;
    s.quads.push_back(lock);
    break;
  }
  return s;
}

BlockSpec asSeen(const std::string &name, const schematic::StateMap &states, const schematic::StateMap *other) {
  BlockSpec b{name, states};
  if (!other || !name.ends_with("_door")) return b;
  const bool upper = intState(b, "upper_block_bit");
  for (const auto key : {"direction", "minecraft:cardinal_direction", "open_bit", "door_hinge_bit"})
    if ((std::string_view(key) == "door_hinge_bit") != upper) // the other half's
      if (const auto it = other->find(key); it != other->end()) b.states[key] = it->second;
  return b;
}

bool hasStances(std::string_view name) {
  return name.ends_with("door") || name.ends_with("fence_gate") || name.ends_with("stairs") || name.ends_with("_wall") ||
         schematic::joinsSides(name);
}

bool standsOtherwise(const BlockSpec &seen, const BlockSpec &want) {
  const auto differs = [&](std::string_view key) {
    const auto a = seen.states.find(key), b = want.states.find(key);
    return a != seen.states.end() && b != want.states.end() && a->second != b->second;
  };
  const std::string_view n = want.name;
  if (n.ends_with("door") || n.ends_with("fence_gate")) // trapdoors too
    return differs("open_bit") || differs("direction") || differs("minecraft:cardinal_direction") || differs("upside_down_bit") ||
           differs("door_hinge_bit") || differs("in_wall_bit");
  if (n.ends_with("stairs")) { // before 1.26.51 the game does not tell its corners
    if (!seen.states.count("minecraft:corner")) return false;
    const auto corner = [](const BlockSpec &b) { const auto c = strState(b, "minecraft:corner"); return c.empty() ? "none" : c; };
    return corner(seen) != corner(want);
  }
  if (n.ends_with("_wall"))
    return differs("wall_post_bit") || armsIn(seen, "wall_connection_type_") != armsIn(want, "wall_connection_type_") ||
           differs("wall_connection_type_north") || differs("wall_connection_type_east") || differs("wall_connection_type_south") ||
           differs("wall_connection_type_west");
  return schematic::joinsSides(seen.name) && !armsFromNeighbours(seen); // its arms are known: not what the file has around it
}

Shape seenShape(const BlockSpec &b) {
  if (!schematic::joinsSides(b.name) || armsFromNeighbours(b)) return blockShape(b);
  const unsigned arms = armsIn(b, "minecraft:connection_");
  return blockShape(b, [arms](int dx, int dz) { return (arms & (dz < 0 ? 1u : dx > 0 ? 2u : dz > 0 ? 4u : 8u)) != 0; });
}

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
