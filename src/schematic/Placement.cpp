#include "schematic/Placement.h"

#include <array>
#include <string_view>

namespace lamium::schematic {

Size footprint(const Size &size, int rot) {
  return (rot & 1) ? Size{size.z, size.y, size.x} : size;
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
  switch (p.layerMode) {
  case LayerMode::Single:
    return y == p.layer;
  case LayerMode::Below:
    return y <= p.layer;
  default:
    return true;
  }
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

StateValue transformOne(std::string_view name, const StateValue &value, const Transform &t) {
  if (const auto *s = std::get_if<std::string>(&value)) {
    for (int i = 0; i < 4; i++)
      if (*s == kCardNames[std::size_t(i)]) return std::string(kCardNames[std::size_t(mapCard(i, t))]);
    if (name == "pillar_axis" && (t.rot & 1)) {
      if (*s == "x") return std::string("z");
      if (*s == "z") return std::string("x");
    }
    return value;
  }
  const int v = std::get<std::int32_t>(value);
  if (name == "facing_direction") {
    int c = facingToCard(v);
    return c < 0 ? v : kCardToFacing[std::size_t(mapCard(c, t))];
  }
  if (name == "direction" && v >= 0 && v < 4) return kCardToDir[std::size_t(mapCard(kDirToCard[std::size_t(v)], t))];
  if (name == "rail_direction" && v >= 0 && v < 10) {
    // 0 north-south, 1 east-west; 2..5 rising toward east, west, north, south; 6..9 curves joining
    // south-east, south-west, north-west, north-east.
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
  if (name == "weirdo_direction" && v >= 0 && v < 4)
    return kCardToWeirdo[std::size_t(mapCard(kWeirdoToCard[std::size_t(v)], t))];
  if (name == "ground_sign_direction" && v >= 0 && v < 16) {
    // 0 south, 4 west, 8 north, 12 east -> sixteenths clockwise from north.
    int q = (v - 8 + 16) % 16;
    if (t.mirrorX) q = (16 - q) % 16;
    if (t.mirrorZ) q = (8 - q + 16) % 16;
    q = (q + 4 * t.rot) % 16;
    return (q + 8) % 16;
  }
  return value;
}

} // namespace

bool isUnturnableState(std::string_view name) {
  return name == "vine_direction_bits" || name == "multi_face_direction_bits" ||
         name == "huge_mushroom_bits" || name == "coral_direction" || name == "facing_direction_bits";
}

StateMap transformStates(const StateMap &states, const Transform &t) {
  if (t.isIdentity()) return states;
  StateMap out;
  for (const auto &[name, value] : states) out.emplace(name, transformOne(name, value, t));
  return out;
}

} // namespace lamium::schematic
