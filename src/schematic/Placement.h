// Where a structure sits in the world and how it is turned.
// Order: mirror in the structure's own space, then turn clockwise (seen from
// above) in quarter turns. `origin` is the minimum corner of the turned footprint.
#pragma once

#include <array>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "schematic/McStructure.h"

namespace lamium::schematic {

struct Vec3i {
  int x = 0, y = 0, z = 0;
  bool operator==(const Vec3i &) const = default;
};

/** Of more than `limit` cells, keeps those nearest to `at`, in no particular order. */
void keepNearest(std::vector<Vec3i> &cells, std::size_t limit, Vec3i at);

enum class LayerMode { All = 0, Single = 1, Below = 2 };

struct Transform {
  int rot = 0; // 0..3 clockwise quarter turns
  bool mirrorX = false;
  bool mirrorZ = false;

  [[nodiscard]] bool isIdentity() const { return rot == 0 && !mirrorX && !mirrorZ; }
};

struct Placement {
  /** Any server's word for `world`: they cannot be told apart. */
  static constexpr const char *kServer = "*";

  std::string file; // relative to the schematics folder
  std::string world;  // the one it was put down in: a local one's folder, kServer; empty: not known, shown in all
  int dimension = -1; // the one it was put down in: 0 overworld, 1 nether, 2 the end; -1 not known: shown in all
  Vec3i origin;
  Transform transform;
  bool visible = true;
  LayerMode layerMode = LayerMode::All;
  int layer = 0;
  // The height of the world it is in, while known (not saved): its lowest y and the one above its highest. Layers outside
  // it are not shown, the game takes no block there.
  int bottom = std::numeric_limits<int>::min(), top = std::numeric_limits<int>::max();
};

/** Footprint size after turning. */
Size footprint(const Size &size, int rot);

/** How far a point is from the box of a structure of this size where it is placed: 0 inside it. */
double distanceTo(const Placement &p, const Size &size, double x, double y, double z);

/** Offset inside the placed footprint -> cell in the structure, if inside. */
std::optional<Vec3i> toLocal(int u, int y, int v, const Size &size, const Transform &t);

/** Cell in the structure -> offset inside the placed footprint. */
Vec3i toPlaced(int x, int y, int z, const Size &size, const Transform &t);

/** A point in the structure (0..size on each axis, not a cell) -> the same point in the placed footprint. */
std::array<double, 3> toPlacedPoint(double x, double y, double z, const Size &size, const Transform &t);

/** Whether a structure layer (0 = bottom) is shown under the placement's layer mode. */
bool layerShown(const Placement &p, int y);

/** The first and the last layer shown of a structure that high, as structure-local y; the last one is lower when none is. */
std::pair<int, int> shownLayers(const Placement &p, int height);

/** The structure's palette index for a place in the world; -1 outside of it and in layers not shown (unless anyLayer). */
int paletteAt(const Placement &p, const McStructure &st, int x, int y, int z, bool anyLayer = false);

/** Block states as they must look in the world after the transform. */
StateMap transformStates(const StateMap &states, const Transform &t);

/** A side as facing_direction counts them (0 down, 1 up, 2 north, 3 south, 4 west, 5 east) after the transform. */
int turnedFace(int face, const Transform &t);

/** The block as it must look in the world after the transform: its states, and what only its block entity has (turn). */
BlockSpec transformBlock(BlockSpec b, const Transform &t);

} // namespace lamium::schematic
