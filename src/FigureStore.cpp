#include "FigureStore.h"

#include <algorithm>

#include "JsonFile.h"

namespace lamium {

using jsonfile::coordinate;
using jsonfile::get;

std::vector<render::Figure> loadFigures(const std::filesystem::path &file) {
  std::vector<render::Figure> out;
  const auto j = jsonfile::read(file);
  if (!j) return out;
  for (const auto &e : get(*j, "shapes", nlohmann::json::array())) {
    if (!e.is_object()) continue;
    render::Figure f;
    f.name = get(e, "name", std::string("形状"));
    f.kind = render::FigureKind(std::clamp(get(e, "kind", 2), 0, render::kFigureKindCount - 1));
    f.x = coordinate(e, "x", 0);
    f.y = coordinate(e, "y", 0);
    f.z = coordinate(e, "z", 0);
    f.radius = get(e, "radius", 4);
    f.height = get(e, "height", 1);
    f.topRadius = get(e, "topRadius", 0);
    f.heightRadius = get(e, "heightRadius", 0);
    f.axis = std::clamp(get(e, "axis", 0), 0, 2);
    f.width = get(e, "width", 8);
    f.depth = get(e, "depth", 8);
    f.spacing = std::max(1, get(e, "spacing", 1));
    f.plane = std::clamp(get(e, "plane", 0), 0, 2);
    f.style = std::clamp(get(e, "style", 0), 0, 1);
    f.color = std::clamp(get(e, "color", 0), 0, render::kFigureColorCount - 1);
    f.visible = get(e, "visible", true);
    f.follow = get(e, "follow", false);
    f.dimension = get(e, "dimension", -1);
    out.push_back(std::move(f));
  }
  return out;
}

bool saveFigures(const std::filesystem::path &file, const std::vector<render::Figure> &figures) {
  nlohmann::json j;
  j["shapes"] = nlohmann::json::array();
  for (const auto &f : figures)
    j["shapes"].push_back({{"name", f.name},
                           {"kind", int(f.kind)},
                           {"x", f.x},
                           {"y", f.y},
                           {"z", f.z},
                           {"radius", f.radius},
                           {"height", f.height},
                           {"topRadius", f.topRadius},
                           {"heightRadius", f.heightRadius},
                           {"axis", f.axis},
                           {"width", f.width},
                           {"depth", f.depth},
                           {"spacing", f.spacing},
                           {"plane", f.plane},
                           {"style", f.style},
                           {"color", f.color},
                           {"visible", f.visible},
                           {"follow", f.follow},
                           {"dimension", f.dimension}});
  return jsonfile::write(file, j);
}

} // namespace lamium
