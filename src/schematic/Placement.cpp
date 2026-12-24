#include "schematic/Placement.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace lamium::schematic {

void keepNearest(std::vector<Vec3i> &cells, std::size_t limit, Vec3i at) {
  if (cells.size() <= limit) return;
  const auto d2 = [at](const Vec3i &c) {
    const std::int64_t dx = std::int64_t(c.x) - at.x, dy = std::int64_t(c.y) - at.y, dz = std::int64_t(c.z) - at.z;
    return dx * dx + dy * dy + dz * dz;
  };
  std::nth_element(cells.begin(), cells.begin() + std::ptrdiff_t(limit), cells.end(),
                   [&](const Vec3i &a, const Vec3i &b) { return d2(a) < d2(b); });
  cells.resize(limit);
}

Size footprint(const Size &size, int rot) {
  return (rot & 1) ? Size{size.z, size.y, size.x} : size;
}

double distanceTo(const Placement &p, const Size &size, double x, double y, double z) {
  const auto fp = footprint(size, p.transform.rot);
  const auto off = [](double v, double from, int length) { return v < from ? from - v : std::max(0.0, v - from - length); };
  return std::hypot(off(x, p.origin.x, fp.x), off(y, p.origin.y, fp.y), off(z, p.origin.z, fp.z));
}

std::optional<Vec3i> toLocal(int u, int y, int v, const Size &size, const Transform &t) {
  const int sx = size.x;
  const int sz = size.z;
  int x = 0, z = 0;
  switch (t.rot & 3) {
  case 0:
    x = u;
    z = v;
    break;
  case 1:
    x = v;
    z = sz - 1 - u;
    break;
  case 2:
    x = sx - 1 - u;
    z = sz - 1 - v;
    break;
  default:
    x = sx - 1 - v;
    z = u;
    break;
  }
  if (t.mirrorX) x = sx - 1 - x;
  if (t.mirrorZ) z = sz - 1 - z;
  if (x < 0 || z < 0 || y < 0 || x >= sx || z >= sz || y >= size.y) return std::nullopt;
  return Vec3i{x, y, z};
}

Vec3i toPlaced(int x, int y, int z, const Size &size, const Transform &t) {
  const int sx = size.x;
  const int sz = size.z;
  if (t.mirrorX) x = sx - 1 - x;
  if (t.mirrorZ) z = sz - 1 - z;
  switch (t.rot & 3) {
  case 0:
    return {x, y, z};
  case 1:
    return {sz - 1 - z, y, x};
  case 2:
    return {sx - 1 - x, y, sz - 1 - z};
  default:
    return {z, y, sx - 1 - x};
  }
}

std::array<double, 3> toPlacedPoint(double x, double y, double z, const Size &size, const Transform &t) {
  const double sx = size.x, sz = size.z;
  if (t.mirrorX) x = sx - x;
  if (t.mirrorZ) z = sz - z;
  switch (t.rot & 3) {
  case 0:
    return {x, y, z};
  case 1:
    return {sz - z, y, x};
  case 2:
    return {sx - x, y, sz - z};
  default:
    return {z, y, sx - x};
  }
}

bool layerShown(const Placement &p, int y) {
  if (const auto at = std::int64_t(p.origin.y) + y; at < p.bottom || at >= p.top) return false;
  switch (p.layerMode) {
  case LayerMode::Single:
    return y == p.layer;
  case LayerMode::Below:
    return y <= p.layer;
  default:
    return true;
  }
}

int paletteAt(const Placement &p, const McStructure &st, int x, int y, int z, bool anyLayer) {
  const auto fp = footprint(st.size, p.transform.rot);
  const auto &o = p.origin;
  if (x < o.x || y < o.y || z < o.z || x >= o.x + fp.x || y >= o.y + fp.y || z >= o.z + fp.z) return -1;
  if (!anyLayer && !layerShown(p, y - o.y)) return -1;
  const auto local = toLocal(x - o.x, y - o.y, z - o.z, st.size, p.transform);
  if (!local) return -1;
  const auto idx = st.at(local->x, local->y, local->z);
  return idx >= 0 && std::size_t(idx) < st.palette.size() ? int(idx) : -1;
}

std::pair<int, int> shownLayers(const Placement &p, int height) {
  std::int64_t first = p.layerMode == LayerMode::Single ? p.layer : 0, last = p.layerMode == LayerMode::All ? height - 1 : p.layer;
  first = std::max(first, std::int64_t(p.bottom) - p.origin.y);
  last = std::min(last, std::int64_t(p.top) - 1 - p.origin.y);
  if (first > last) return {0, -1};
  return {int(first), int(last)};
}

namespace {

// Cardinal index, clockwise from north: N=0, E=1, S=2, W=3.
constexpr std::array<std::string_view, 4> kCardNames{"north", "east", "south", "west"};

int mapCard(int i, const Transform &t) {
  if (t.mirrorX) i = (4 - i) % 4; // east <-> west
  if (t.mirrorZ) i = (6 - i) % 4; // north <-> south
  return (i + t.rot) % 4;
}

// "facing_direction" ints: 0 down, 1 up, 2 north, 3 south, 4 west, 5 east.
int facingToCard(int v) {
  switch (v) {
  case 2:
    return 0;
  case 5:
    return 1;
  case 3:
    return 2;
  case 4:
    return 3;
  default:
    return -1;
  }
}
constexpr std::array<int, 4> kCardToFacing{2, 5, 3, 4};
// "direction" ints: 0 south, 1 west, 2 north, 3 east.
constexpr std::array<int, 4> kDirToCard{2, 3, 0, 1};
constexpr std::array<int, 4> kCardToDir{2, 3, 0, 1};
// "weirdo_direction" (stairs): 0 east, 1 west, 2 south, 3 north.
constexpr std::array<int, 4> kWeirdoToCard{1, 3, 2, 0};
constexpr std::array<int, 4> kCardToWeirdo{3, 0, 2, 1};

bool has(const StateMap &states, std::string_view key) { return states.find(key) != states.end(); }

int intOf(const StateMap &states, std::string_view key, int fallback) {
  const auto it = states.find(key);
  const auto *v = it == states.end() ? nullptr : std::get_if<std::int32_t>(&it->second);
  return v ? *v : fallback;
}

int cardOf(std::string_view name) {
  for (int i = 0; i < 4; i++)
    if (name == kCardNames[std::size_t(i)]) return i;
  return -1;
}

/** One side's name turned; "up", "down" and anything else as they are. */
std::string turnName(std::string_view name, const Transform &t) {
  const int c = cardOf(name);
  return std::string(c < 0 ? name : kCardNames[std::size_t(mapCard(c, t))]);
}

/** Bits that stand for the four sides: those of value moved to the sides they turn to, the others kept. */
int turnBits(int value, const std::array<int, 4> &bitOfCard, const Transform &t) {
  int out = value;
  for (int b : bitOfCard) out &= ~b;
  for (int i = 0; i < 4; i++)
    if (value & bitOfCard[std::size_t(i)]) out |= bitOfCard[std::size_t(mapCard(i, t))];
  return out;
}

/** huge_mushroom_bits 1..9: which cap piece, north-west to south-east in rows of three from above. */
int turnMushroom(int v, const Transform &t) {
  if (v < 1 || v > 9 || v == 5) return v; // all pores, the middle, the stem
  int x = (v - 1) % 3 - 1, z = (v - 1) / 3 - 1;
  if (t.mirrorX) x = -x;
  if (t.mirrorZ) z = -z;
  for (int i = 0; i < (t.rot & 3); i++) x = -std::exchange(z, x);
  return (z + 1) * 3 + (x + 1) + 1;
}

int turnRail(int v, const Transform &t) {
  // 0 north-south, 1 east-west; 2..5 rising toward east, west, north, south; 6..9 curves joining
  // south-east, south-west, north-west, north-east.
  if (v < 0 || v > 9) return v;
  if (v <= 1) return (t.rot & 1) ? 1 - v : v;
  if (v <= 5) {
    constexpr int kRiseToCard[4] = {1, 3, 0, 2};
    constexpr int kCardToRise[4] = {4, 2, 5, 3};
    return kCardToRise[std::size_t(mapCard(kRiseToCard[v - 2], t))];
  }
  constexpr int kCurve[4][2] = {{2, 1}, {2, 3}, {0, 3}, {0, 1}};
  const int a = mapCard(kCurve[v - 6][0], t), b = mapCard(kCurve[v - 6][1], t);
  for (int i = 0; i < 4; i++)
    if ((kCurve[i][0] == a && kCurve[i][1] == b) || (kCurve[i][0] == b && kCurve[i][1] == a)) return 6 + i;
  return v;
}

/** A direction in sixteenths of a turn, clockwise from north. */
int turnSixteenth(int q, const Transform &t) {
  if (t.mirrorX) q = -q;
  if (t.mirrorZ) q = 8 - q;
  return (q + 4 * t.rot) & 15;
}

/** The value of a state after the turn; states is the whole block (some names mean different things by block). */
StateValue turnValue(const StateMap &states, std::string_view name, const StateValue &value, const Transform &t) {
  const bool flipped = t.mirrorX != t.mirrorZ, quarter = t.rot & 1; // left and right change places; x and z do
  if (const auto *text = std::get_if<std::string>(&value)) {
    const std::string_view s = *text;
    if (const int c = cardOf(s); c >= 0) {
      // Written a quarter off the side the block really faces: doors one clockwise of it, small dripleaves one
      // counter-clockwise. Turning hides it, mirroring does not.
      int off = 0;
      if (name == "minecraft:cardinal_direction") {
        if (has(states, "door_hinge_bit")) off = 1;
        else if (has(states, "upper_block_bit")) off = 3;
      }
      return std::string(kCardNames[std::size_t((mapCard((c + 4 - off) % 4, t) + off) % 4)]);
    }
    if (name == "pillar_axis" || name == "portal_axis") {
      if (quarter && s == "x") return std::string("z");
      if (quarter && s == "z") return std::string("x");
    } else if (name == "lever_direction") { // on the floor or ceiling: up_north_south, down_east_west…
      const auto bar = s.find('_');
      if (quarter && bar != std::string_view::npos)
        return std::string(s.substr(0, bar)) + (s.ends_with("_north_south") ? "_east_west" : "_north_south");
    } else if (name == "orientation") { // crafter: front_top
      if (const auto bar = s.find('_'); bar != std::string_view::npos)
        return turnName(s.substr(0, bar), t) + "_" + turnName(s.substr(bar + 1), t);
    } else if (name == "minecraft:corner" && flipped) { // stairs: inner_left, outer_right…
      if (s.ends_with("_left")) return std::string(s.substr(0, s.size() - 4)) + "right";
      if (s.ends_with("_right")) return std::string(s.substr(0, s.size() - 5)) + "left";
    }
    return value;
  }
  const int v = std::get<std::int32_t>(value);
  if (name == "facing_direction") return turnedFace(v, t);
  if (name == "direction" && v >= 0 && v < 4) {
    if (has(states, "upside_down_bit") && has(states, "open_bit")) { // trapdoors count like stairs
      return kCardToWeirdo[std::size_t(mapCard(kWeirdoToCard[std::size_t(v)], t))];
    }
    const int off = has(states, "door_hinge_bit") ? 1 : 0; // doors: as in cardinal_direction above
    return kCardToDir[std::size_t((mapCard((kDirToCard[std::size_t(v)] + 4 - off) % 4, t) + off) % 4)];
  }
  if (name == "rail_direction") return turnRail(v, t);
  if (name == "weirdo_direction" && v >= 0 && v < 4)
    return kCardToWeirdo[std::size_t(mapCard(kWeirdoToCard[std::size_t(v)], t))];
  if (name == "ground_sign_direction" && v >= 0 && v < 16) {
    return (turnSixteenth(v - 8, t) + 8) & 15; // 0 south, 4 west, 8 north, 12 east
  }
  if (name == "door_hinge_bit") return flipped ? (v ? 0 : 1) : v;
  if (name == "powered_shelf_type") return flipped && (v == 1 || v == 3) ? 4 - v : v; // 1 right, 2 middle, 3 left
  if (name == "coral_direction" && v >= 0 && v < 4) { // 0 west, 1 east, 2 north, 3 south
    constexpr int kToCard[4] = {3, 1, 0, 2}, kFromCard[4] = {2, 1, 3, 0};
    return kFromCard[std::size_t(mapCard(kToCard[v], t))];
  }
  if (name == "coral_fan_direction") return quarter && (v == 0 || v == 1) ? 1 - v : v;
  if (name == "vine_direction_bits") return turnBits(v, {4, 8, 1, 2}, t);
  if (name == "multi_face_direction_bits") return turnBits(v, {16, 32, 4, 8}, t); // 1 down, 2 up
  if (name == "huge_mushroom_bits") return turnMushroom(v, t);
  if (name == "rotation" && v >= 0 && v < 4) { // jigsaw: where its top points when it faces up or down
    const int facing = intOf(states, "facing_direction", -1);
    if (facing == 1) return mapCard(v, t);
    if (facing == 0) return (4 - mapCard((4 - v) % 4, t)) % 4;
  }
  return value;
}

} // namespace

int turnedFace(int face, const Transform &t) {
  const int c = facingToCard(face);
  return c < 0 ? face : kCardToFacing[std::size_t(mapCard(c, t))];
}

BlockSpec transformBlock(BlockSpec b, const Transform &t) {
  b.states = transformStates(b.states, t);
  if (b.turn >= 0) b.turn = std::int8_t(b.name.ends_with("shulker_box") ? turnedFace(b.turn, t) : turnSixteenth(b.turn, t));
  return b;
}

StateMap transformStates(const StateMap &states, const Transform &t) {
  if (t.isIdentity()) return states;
  StateMap out;
  for (const auto &[name, value] : states) {
    // One state per side (walls, fences' and panes' connections, redstone, pale moss carpet): it moves with the side.
    if (const auto bar = name.rfind('_'); bar != std::string::npos && cardOf(std::string_view(name).substr(bar + 1)) >= 0)
      out.emplace(name.substr(0, bar + 1) + turnName(std::string_view(name).substr(bar + 1), t), value);
    else
      out.emplace(name, turnValue(states, name, value, t));
  }
  return out;
}

} // namespace lamium::schematic
