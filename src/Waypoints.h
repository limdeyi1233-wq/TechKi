// Waypoints: named places per world, saved under the home folder, and the death points the mod adds.
#pragma once

#include <cstdint>
#include <filesystem>
#include <array>
#include <optional>
#include <string>
#include <vector>

#include "OpenWorld.h"

namespace lamium {

struct Waypoint {
  std::string name;
  int x = 0, y = 0, z = 0; // the block it marks
  int dimension = -1;      // 0 overworld, 1 nether, 2 the end, -1 unknown (shown everywhere)
  int color = 0;           // index into kWaypointColors
  bool death = false;      // added where the player died: drawn as a cross
  bool temporary = false;  // removed once reached
  bool armed = true;       // a temporary one counts as reached only after the player was away from it
};

inline constexpr std::uint32_t kWaypointColors[] = {0xFF4CE0FFu, 0xFFFFE066u, 0xFFFF7EC8u,
                                                    0xFFFFFFFFu, 0xFF60FF80u, 0xFFFF5050u};
inline constexpr const char *kWaypointColorNames = "青色,黄色,粉色,白色,绿色,红色";
inline constexpr int kWaypointColorCount = 6;

struct WorldWaypoints {
  std::vector<Waypoint> points;
  std::optional<std::array<int, 4>> lastDeath; // x, y, z, dimension of the death already recorded
};

/** The world's name from its levelname.txt, or its folder's. */
std::string worldName(const OpenWorld &world);

WorldWaypoints loadWaypoints(const std::filesystem::path &file);
bool saveWaypoints(const std::filesystem::path &file, const WorldWaypoints &w);

/** "主世界" / "下界" / "末地" / "". */
const char *dimensionName(int dimension);

} // namespace lamium
