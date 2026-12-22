// Turns world-space segments into clipped screen-space lines.
// Minecraft conventions: yaw 0 faces +Z (south) and grows clockwise
// (90 faces -X); pitch is positive when looking down.
#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <vector>

namespace lamium::render {

struct Vec3 {
  double x = 0, y = 0, z = 0;
};

struct Camera {
  Vec3 eye;
  float yawDeg = 0;
  float pitchDeg = 0;
  float fovYDeg = 70; // field of view, vertical unless fovHorizontal
  bool fovHorizontal = false;
  /** When set, `forward` is used instead of yaw/pitch (right and up are derived from it). */
  bool useForward = false;
  Vec3 forward{0, 0, 1};
  float width = 1;    // screen size in overlay pixels
  float height = 1;
};

struct Line2 {
  float x0, y0, x1, y1;
};

class Projector {
public:
  explicit Projector(const Camera &cam);

  /** Clips the segment against the near plane and the screen; nullopt when nothing is visible. */
  [[nodiscard]] std::optional<Line2> segment(const Vec3 &a, const Vec3 &b) const;
  /** Screen position of a point in front of the camera. */
  [[nodiscard]] std::optional<std::array<float, 2>> point(const Vec3 &p) const;
  /**
   * A convex planar polygon on screen: clipped against the near plane, then against the screen grown by
   * `margin` on every side (so no corner lands far off screen). Empty when nothing is visible.
   */
  [[nodiscard]] std::vector<std::array<float, 2>> polygon(const std::vector<Vec3> &corners, float margin = 64) const;
  /** Distance along the view direction (negative = behind). */
  [[nodiscard]] double depth(const Vec3 &p) const;

  static constexpr double kNear = 0.05;

private:
  Camera mCam;
  Vec3 mRight, mUp, mForward;
  double mFocal; // pixels per unit at depth 1

  [[nodiscard]] Vec3 toView(const Vec3 &p) const;
};

/**
 * Blocks drawn on the overlay with automatic detail: into how many pieces an edge is cut at each level, from fine to
 * coarse, and the level for a block this far away (squared, in blocks): past the last step always the coarsest.
 */
inline constexpr int kDetailLevels[] = {16, 4, 2, 1};
std::size_t detailLevel(double d2);

/** The 12 edges of an axis-aligned box. */
std::array<std::array<Vec3, 2>, 12> boxEdges(const Vec3 &min, const Vec3 &max);

} // namespace lamium::render

namespace lamium::render {

struct Cell {
  int x, y, z;
  bool operator==(const Cell &) const = default;
};

/** Block cells a ray passes through, in order, starting with the one holding the origin (at most maxCells). */
std::vector<Cell> rayCells(const Vec3 &origin, const Vec3 &direction, double maxDistance, std::size_t maxCells = 512);

} // namespace lamium::render
