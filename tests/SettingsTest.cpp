// Settings round trip (needs nlohmann/json, like the entity models).
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "FigureStore.h"
#include "Settings.h"
#include "Waypoints.h"
#include "render/EntityGeo.h"

// The entities put down are kept with the placement they were for.
int testSettingsEntities() {
  int failures = 0;
  auto check = [&](bool ok, const char *what) {
    if (!ok) std::printf("FAIL settings: %s\n", what), failures++;
  };
  const auto file = std::filesystem::temp_directory_path() / "lamium_settings_test.json";
  lamium::Settings s;
  s.placement.file = "a.mcstructure";
  s.placedEntitiesFor = "a.mcstructure|3|overworld|1,2,3|0";
  s.placedEntities = {4, 0, 7};
  lamium::schematic::Placement e;
  e.file = "sub/b.litematic";
  e.origin = {-5, 70, 12};
  e.transform.rot = 3;
  e.transform.mirrorZ = true;
  e.visible = false;
  s.extras = {e};
  s.extrasShown = false;
  s.selX1 = -3, s.selZ2 = 99;
  s.saveName = "仓库";
  s.hopperCounter = true;
  check(lamium::saveSettings(file, s), "saved");
  const auto t = lamium::loadSettings(file);
  check(t.placedEntitiesFor == s.placedEntitiesFor, "placedEntitiesFor");
  check(t.placedEntities == s.placedEntities, "placedEntities");
  check(t.placement.file == "a.mcstructure", "placement file");
  check(t.extras.size() == 1 && t.extras[0].file == "sub/b.litematic" && t.extras[0].origin.x == -5 &&
            t.extras[0].origin.y == 70 && t.extras[0].origin.z == 12 && t.extras[0].transform.rot == 3 &&
            !t.extras[0].transform.mirrorX && t.extras[0].transform.mirrorZ && !t.extras[0].visible,
        "extras");
  check(!t.extrasShown, "extrasShown");
  check(t.selX1 == -3 && t.selZ2 == 99 && t.saveName == "仓库" && t.hopperCounter, "selection, counter");
  std::filesystem::remove(file);
  return failures;
}

// A file edited by hand, a file name in another encoding, a pack with text where a number belongs: read as far as it
// goes, never thrown over (nothing above catches it: the game would close).
int testBadJson() {
  int failures = 0;
  auto check = [&](bool ok, const char *what) {
    if (!ok) std::printf("FAIL json: %s\n", what), failures++;
  };
  namespace fs = std::filesystem;
  const auto dir = fs::temp_directory_path() / "lamium_json_test";
  fs::create_directories(dir);
  auto put = [&](const fs::path &file, const std::string &text) { std::ofstream(file) << text; };
  auto got = [&](const fs::path &file) {
    std::ifstream in(file);
    return std::string(std::istreambuf_iterator<char>(in), {});
  };
  const auto file = dir / "settings.json";
  put(file, R"({"radius":"far","fovY":[1],"showAll":1,"easyRate":12,"saveName":5,"placement":{"file":7,"x":"a","y":9},
              "extras":[{"file":"b.schem","x":null},3],"placedEntities":{"for":2,"done":["a",3]},"replace":{"for":[]}})");
  auto s = lamium::loadSettings(file);
  const lamium::Settings def;
  check(s.radius == def.radius && s.fovY == def.fovY && s.showAll == def.showAll && s.saveName == def.saveName,
        "another kind of value: the default");
  check(s.easyRate == 12 && s.placement.origin.y == 9 && s.placement.file == def.placement.file, "the others are read");
  check(s.extras.size() == 1 && s.extras[0].file == "b.schem", "extras");
  check(s.placedEntities == std::vector<int>{3}, "placed entities");
  check(!fs::exists(dir / "settings.json.bad"), "a readable file has no copy");
  put(file, "{\"radius\": 9,, }");
  check(lamium::loadSettings(file).radius == def.radius, "a broken file: the defaults");
  check(got(dir / "settings.json.bad") == "{\"radius\": 9,, }", "a broken file is kept beside it");

  s = def;
  s.placement.file = "\xd3\xa1\xb4\xc9.litematic"; // GBK
  s.easyRate = 33;
  check(lamium::saveSettings(file, s), "a name in another encoding is saved");
  check(lamium::loadSettings(file).easyRate == 33, "with all the rest");
  lamium::WorldWaypoints w;
  w.points.resize(1);
  w.points[0].name = "\xff", w.points[0].x = 5;
  check(lamium::saveWaypoints(file, w) && lamium::loadWaypoints(file).points.size() == 1, "waypoints");
  put(file, R"({"waypoints":[{"name":1,"x":"q","y":3},7],"lastDeath":[1,2,"x",4]})");
  w = lamium::loadWaypoints(file);
  check(w.points.size() == 1 && w.points[0].x == 0 && w.points[0].y == 3 && !w.lastDeath, "waypoints by hand");
  put(file, R"({"shapes":[{"name":[],"radius":"r","height":6},null]})");
  const auto shapes = lamium::loadFigures(file);
  check(shapes.size() == 1 && shapes[0].radius == 4 && shapes[0].height == 6, "shapes by hand");
  fs::remove_all(dir);

  lamium::render::GeometryLibrary lib;
  const int n = lib.add(R"({"minecraft:geometry":[
    {"description":{"identifier":"geometry.a"},"bones":[{"name":"b","cubes":[{"origin":[0,0,0],"size":[1,1,1],"uv":[0,0]}]}]},
    {"description":{"identifier":"geometry.b"},"bones":[{"name":"b","cubes":[{"origin":[0,0,0],"size":[1,1,1],
      "uv":{"north":{"uv":["x","y"]}}}]}]}]})");
  check(n == 1 && lib.find("geometry.a") && !lib.find("geometry.b"), "a bad model does not take the good ones along");
  return failures;
}
