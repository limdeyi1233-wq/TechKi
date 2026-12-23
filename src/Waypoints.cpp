#include "Waypoints.h"

#include <algorithm>
#include <array>
#include <fstream>

#include "JsonFile.h"

namespace lamium {

using jsonfile::coordinate;
using jsonfile::get;

std::string worldName(const OpenWorld &world) {
  if (world.id.empty()) return "服务器 / 其他";
  std::ifstream in(world.dir / "levelname.txt");
  std::string name;
  if (in && std::getline(in, name) && !name.empty()) return name;
  return world.id;
}

WorldWaypoints loadWaypoints(const std::filesystem::path &file) {
  WorldWaypoints w;
  const auto j = jsonfile::read(file);
  if (!j) return w;
  for (const auto &e : get(*j, "waypoints", nlohmann::json::array())) {
    if (!e.is_object()) continue;
    Waypoint p;
    p.name = get(e, "name", std::string("路标"));
    p.x = coordinate(e, "x", 0);
    p.y = coordinate(e, "y", 0);
    p.z = coordinate(e, "z", 0);
    p.dimension = get(e, "dimension", -1);
    p.color = std::clamp(get(e, "color", 0), 0, kWaypointColorCount - 1);
    p.death = get(e, "death", false);
    p.temporary = get(e, "temporary", false);
    p.armed = get(e, "armed", true);
    w.points.push_back(std::move(p));
  }
  if (const auto at = get(*j, "lastDeath", std::vector<int>()); at.size() == 4)
    w.lastDeath = std::array<int, 4>{at[0], at[1], at[2], at[3]};
  return w;
}

bool saveWaypoints(const std::filesystem::path &file, const WorldWaypoints &w) {
  nlohmann::json j;
  j["waypoints"] = nlohmann::json::array();
  for (const auto &p : w.points)
    j["waypoints"].push_back({{"name", p.name}, {"x", p.x}, {"y", p.y}, {"z", p.z}, {"dimension", p.dimension},
                              {"color", p.color}, {"death", p.death}, {"temporary", p.temporary},
                              {"armed", p.armed}});
  if (w.lastDeath) j["lastDeath"] = *w.lastDeath;
  return jsonfile::write(file, j);
}

const char *dimensionName(int d) {
  switch (d) {
  case 0: return "主世界";
  case 1: return "下界";
  case 2: return "末地";
  default: return "";
  }
}

} // namespace lamium
