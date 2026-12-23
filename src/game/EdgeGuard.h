// The edge guard's arithmetic: what is under the feet, and the input cut down so that one does not slide off it.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

#include "render/Shapes.h"

namespace lamium::game {

/** The ground around the feet, read each frame: the 7 × 7 block columns around them. */
struct SupportGrid {
  static constexpr int kSide = 7;
  bool valid = false;
  int ox = 0, oz = 0, ly = 0;            // the grid's first column, the layer the feet stand on
  render::Standing here[kSide * kSide];  // the blocks in that layer
  render::Standing under[kSide * kSide]; // and those under it
  std::int64_t atMs = 0;                 // steady clock, when read

  /**
   * Whether something in the rectangle (world x, z) holds someone with the feet at this height: a step down of 0.6 at
   * most, as when sneaking. A fence or a lantern holds only where it is, not in the rest of its cell.
   */
  [[nodiscard]] bool holds(double x0, double z0, double x1, double z1, double feet) const {
    for (int cx = int(std::floor(x0)); cx <= int(std::floor(x1 - 1e-9)); cx++)
      for (int cz = int(std::floor(z0)); cz <= int(std::floor(z1 - 1e-9)); cz++) {
        const int i = cx - ox, k = cz - oz;
        if (i < 0 || k < 0 || i >= kSide || k >= kSide) return true; // not known: nothing to stop for
        for (const int down : {0, 1}) {
          const auto &s = (down ? under : here)[i * kSide + k];
          if (!s.height || feet - ly + down - s.height / 16.0 > 0.61) continue;
          for (int p = 0; p < s.parts; p++) {
            const auto &b = s.part[p];
            if (x1 > cx + b.x0 / 16.0 && x0 < cx + b.x1 / 16.0 && z1 > cz + b.z0 / 16.0 && z0 < cz + b.z1 / 16.0) return true;
          }
        }
      }
    return false;
  }
};

constexpr double kBodyHalf = 0.3;         // half the player's width
constexpr double kGroundFriction = 0.546; // ground speed kept per tick

struct EdgeGuard {
  SupportGrid grid;
  double x = 0, z = 0, feet = 0, margin = 0.15;

  /** Ground within a 0.6 step under the body moved by (dx, dz), kept m inside its sides. */
  [[nodiscard]] bool supported(double dx, double dz, double m) const {
    const double h = kBodyHalf - m;
    return grid.holds(x + dx - h, z + dz - h, x + dx + h, z + dz + h, feet);
  }

  /** Someone who came down near the brink is held with the margin there is; false: there is nothing under the body. */
  [[nodiscard]] bool settle() {
    for (const double m : {margin, margin / 2, margin / 4, 0.01})
      if (m <= margin && supported(0, 0, m)) {
        margin = m;
        return true;
      }
    return false;
  }

  [[nodiscard]] bool clear(double dx, double dz) const {
    const int steps = std::max(1, int(std::ceil(std::max(std::abs(dx), std::abs(dz)) / 0.1)));
    for (int i = 1; i <= steps; i++)
      if (!supported(dx * i / steps, dz * i / steps, margin)) return false;
    return true;
  }

  /**
   * The input (world x, z) cut down so that the player, sliding to a stop afterwards, stays on the ground: per axis the
   * largest share of the input that does, or a brake against the current velocity when even stopping the input would
   * slide off.
   */
  [[nodiscard]] std::pair<double, double> input(double wx, double wz, double vx, double vz, double accel) const {
    const double slide = 1 / (1 - kGroundFriction);
    const auto axis = [&](double in, double v, bool alongX) {
      const auto reaches = [&](double i) {
        const double d = (v * kGroundFriction + i * accel) * slide;
        return alongX ? clear(d, 0) : clear(0, d);
      };
      if (reaches(in)) return in;
      const auto best = [&](double good, double bad) { // the furthest from `good` toward `bad` that still reaches
        for (int i = 0; i < 10; i++) {
          const double mid = (good + bad) / 2;
          (reaches(mid) ? good : bad) = mid;
        }
        return good;
      };
      if (reaches(0)) return in == 0 ? 0.0 : best(0, in);
      if (v == 0) return 0.0;
      const double brake = v > 0 ? -1.0 : 1.0;
      return reaches(brake) ? best(brake, 0) : brake;
    };
    double gx = axis(wx, vx, true), gz = axis(wz, vz, false);
    if (gx != 0 && gz != 0 &&
        !clear((vx * kGroundFriction + gx * accel) * slide, (vz * kGroundFriction + gz * accel) * slide)) {
      gx = axis(0, vx, true);
      gz = axis(0, vz, false);
    }
    const double len = std::hypot(gx, gz);
    if (len > 1) gx /= len, gz /= len;
    return {gx, gz};
  }
};

} // namespace lamium::game
