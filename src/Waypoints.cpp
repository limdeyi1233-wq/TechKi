#include "Waypoints.h"

#include <algorithm>
#include <array>
#include <fstream>

#include <nlohmann/json.hpp>

namespace lamium {

std::string worldName(const OpenWorld &world) {
  if (world.id.empty()) return "服务器 / 其他";
  std::ifstream in(world.dir / "levelname.txt");
  std::string name;
  if (in && std::getline(in, name) && !name.empty()) return name;
  return world.id;
}

WorldWaypoints loadWaypoints(const std::filesystem::path &file) {
  WorldWaypoints w;
  std::ifstream in(file);
  if (!in) return w;
  try {
    const auto j = nlohmann::json::parse(in);
    for (const auto &e : j.value("waypoints", nlohmann::json::array())) {
      Waypoint p;
      p.name = e.value("name", std::string("路标"));
      p.x = e.value("x", 0);
      p.y = e.value("y", 0);
      p.z = e.value("z", 0);
      p.dimension = e.value("dimension", -1);
      p.color = std::clamp(e.value("color", 0), 0, kWaypointColorCount - 1);
      p.death = e.value("death", false);
      p.temporary = e.value("temporary", false);
      p.armed = e.value("armed", true);
      w.points.push_back(std::move(p));
    }
    if (j.contains("lastDeath") && j["lastDeath"].is_array() && j["lastDeath"].size() == 4)
      w.lastDeath = std::array<int, 4>{j["lastDeath"][0].get<int>(), j["lastDeath"][1].get<int>(),
                                       j["lastDeath"][2].get<int>(), j["lastDeath"][3].get<int>()};
  } catch (const std::exception &) {
    return {};
  }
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
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  const auto tmp = file.string() + ".tmp";
  {
    std::ofstream out(tmp);
    if (!out) return false;
    out << j.dump(2);
    if (!out) return false;
  }
  std::filesystem::rename(tmp, file, ec);
  return !ec;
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
