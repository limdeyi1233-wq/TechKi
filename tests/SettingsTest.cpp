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
  s.placement.world = "AAA=";
  s.placement.dimension = 1;
  s.placedEntitiesFor = "a.mcstructure|3|overworld|1,2,3|0";
  s.placedEntities = {4, 0, 7};
  lamium::schematic::Placement e;
  e.file = "sub/b.litematic";
  e.origin = {-5, 70, 12};
  e.world = "BBB=";
  e.dimension = 2;
  e.transform.rot = 3;
  e.transform.mirrorZ = true;
  e.visible = false;
  s.extras = {e};
  s.worlds["AAA="] = {"我的世界", std::nullopt};
  s.worlds["BBB="] = {"测试", std::nullopt}; // only the extra is there
  s.worlds["CCC="] = {"没用的", std::nullopt};
  auto there = e;
  there.layerMode = lamium::schematic::LayerMode::Below;
  there.layer = 7;
  s.worlds["*"] = {"", there};
  s.placedElsewhere = {{"b|1", {2, 3}}, {"c|1", {0}}};
  s.extrasShown = false;
  s.selX1 = -3, s.selZ2 = 99;
  s.saveName = "仓库";
  s.hopperCounter = true;
  s.quietObservers = true;
  s.replaced["a.mcstructure"] = {{"minecraft:stone", "minecraft:dirt"}, {"minecraft:glass", "minecraft:ice"}};
  s.replaced["sub/b.litematic"] = {{"minecraft:stone", "minecraft:gold_block"}};
  s.replaced["none.schem"] = {};
  check(lamium::saveSettings(file, s), "saved");
  const auto t = lamium::loadSettings(file);
  check(t.placedEntitiesFor == s.placedEntitiesFor, "placedEntitiesFor");
  check(t.placedEntities == s.placedEntities, "placedEntities");
  check(t.placement.file == "a.mcstructure" && t.placement.dimension == 1 && t.placement.world == "AAA=",
        "placement file, world, dimension");
  check(t.worlds.size() == 3 && t.worlds.at("AAA=").name == "我的世界" && !t.worlds.at("AAA=").placement &&
            t.worlds.at("BBB=").name == "测试" && t.worlds.count("CCC=") == 0,
        "the worlds something is in");
  check(t.worlds.at("*").placement && t.worlds.at("*").placement->world == "*" &&
            t.worlds.at("*").placement->file == "sub/b.litematic" && t.worlds.at("*").placement->layer == 7 &&
            t.worlds.at("*").placement->layerMode == lamium::schematic::LayerMode::Below,
        "the projection kept for another world");
  check(t.placedElsewhere == s.placedElsewhere, "entities of other placements");
  check(t.extras.size() == 1 && t.extras[0].file == "sub/b.litematic" && t.extras[0].world == "BBB=" && t.extras[0].origin.x == -5 &&
            t.extras[0].dimension == 2 && t.extras[0].origin.y == 70 && t.extras[0].origin.z == 12 && t.extras[0].transform.rot == 3 &&
            !t.extras[0].transform.mirrorX && t.extras[0].transform.mirrorZ && !t.extras[0].visible,
        "extras");
  check(!t.extrasShown, "extrasShown");
  check(t.selX1 == -3 && t.selZ2 == 99 && t.saveName == "仓库" && t.hopperCounter, "selection, counter");
  check(t.quietObservers && !lamium::Settings{}.quietObservers, "observers, off unless asked for");
  check(t.replaced.size() == 2 && t.replacedIn("a.mcstructure") == s.replaced["a.mcstructure"] &&
            t.replacedIn("sub/b.litematic") == s.replaced["sub/b.litematic"] && t.replacedIn("c.schem").empty(),
        "blocks replaced, for each file");
  std::filesystem::remove(file);
  return failures;
}

// A projection is of the world it was put down in, and is there again when the player comes back.
int testSettingsWorlds() {
  int failures = 0;
  auto check = [&](bool ok, const char *what) {
    if (!ok) std::printf("FAIL worlds: %s\n", what), failures++;
  };
  lamium::Settings s;
  auto &p = s.placement;
  p.file = "a", p.origin = {1, 2, 3};
  check(!s.comeInto("A"), "of an older version: not known, shown in all worlds");
  s.putDown("A", "甲", 0);
  p.origin = {10, 64, 10}, p.transform.rot = 1;
  check(p.world == "A" && p.dimension == 0 && s.worlds.at("A").name == "甲" && !s.worlds.at("A").placement, "put down in A");
  check(!s.comeInto("B") && p.world == "A", "nothing was put down in B: the shown one stays A's");
  s.putDown("B", "乙", 1); // picked up in B, moved
  p.origin = {-5, 70, 0}, p.transform.rot = 2, p.file = "b";
  check(p.world == "B" && p.dimension == 1 && s.worlds.at("A").placement && s.worlds.at("A").placement->origin.x == 10 &&
            s.worlds.at("A").placement->transform.rot == 1 && s.worlds.at("A").placement->file == "a",
        "A's stays as it was");
  check(s.comeInto("A") && p.world == "A" && p.origin.x == 10 && p.transform.rot == 1 && p.file == "a" && p.dimension == 0,
        "back in A");
  check(!s.worlds.at("A").placement && s.worlds.at("B").placement && s.worlds.at("B").placement->origin.x == -5, "B's is kept");
  check(!s.comeInto("A") && !s.comeInto("") && p.world == "A", "again, and the title screen: nothing changes");
  check(s.comeInto("B") && p.file == "b" && p.origin.x == -5, "back in B");
  s.putDown("", "", -1); // another file picked on the title screen
  p.file = "c";
  check(p.world.empty() && p.dimension == -1 && s.worlds.at("B").placement->file == "b", "on the title screen: of no world yet");
  check(!s.comeInto("A") && p.file == "c", "it is what the player wants to see, in whichever world comes next");
  s.putDown("A", "甲二", 0);
  check(p.file == "c" && !s.worlds.at("A").placement && s.worlds.at("A").name == "甲二", "put down in A: what A had is replaced");
  check(!s.comeInto("A") && p.file == "c", "and stays so");
  s.putDown(lamium::schematic::Placement::kServer, "", -1);
  check(p.world == "*" && s.worlds.at("A").placement && s.comeInto("A") && p.world == "A" && s.worlds.at("*").placement,
        "a server is a world of its own");

  s.placedEntitiesFor = "x", s.placedEntities = {1};
  check(!s.trackEntities("x", {}) && s.placedEntities == std::vector<int>{1}, "entities: nothing new");
  check(s.trackEntities("x", {1, 4}) && s.placedEntities == (std::vector<int>{1, 4}), "entities: one more");
  check(s.trackEntities("y", {5}) && s.placedEntitiesFor == "y" && s.placedEntities.empty() && s.placedElsewhere.size() == 1 &&
            s.placedElsewhere[0].second == (std::vector<int>{1, 4, 5}),
        "entities: moved, the last ones went down where it was");
  check(!s.trackEntities("z", {}) && s.placedElsewhere.size() == 1, "entities: an empty list is not kept");
  check(s.trackEntities("x", {}) && s.placedEntities == (std::vector<int>{1, 4, 5}) && s.placedElsewhere.empty(),
        "entities: moved back");
  for (int i = 0; i < 100; i++) s.trackEntities("k" + std::to_string(i), {}), s.trackEntities("k" + std::to_string(i), {std::size_t(i)});
  check(s.placedElsewhere.size() == 40 && s.placedElsewhere.back().first == "k98", "entities: the latest placements only");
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
              "extras":[{"file":"b.schem","x":null},3],"placedEntities":{"for":2,"done":["a",3]},"replace":{"for":[]},
              "worlds":{"A":3,"B":{"name":4,"placement":[]},"":{"name":"x"}},"placedElsewhere":[1,{"for":"k","done":["a"]}],
              "replaced":{"a":3,"b":[["x"],["x","y"],["x",1],7],"c":[]}})");
  auto s = lamium::loadSettings(file);
  const lamium::Settings def;
  check(s.radius == def.radius && s.fovY == def.fovY && s.showAll == def.showAll && s.saveName == def.saveName,
        "another kind of value: the default");
  check(s.easyRate == 12 && s.placement.origin.y == 9 && s.placement.file == def.placement.file, "the others are read");
  check(s.extras.size() == 1 && s.extras[0].file == "b.schem", "extras");
  check(s.placedEntities == std::vector<int>{3}, "placed entities");
  check(s.replaced.size() == 1 && s.replacedIn("b") == lamium::Settings::Replaced{{"x", "y"}}, "replaced blocks");
  check(!fs::exists(dir / "settings.json.bad"), "a readable file has no copy");
  put(file, R"({"replace":{"for":"a.schem","pairs":[["x","y"],["z","w"]]},"placement":{"file":"a.schem","dimension":"overworld"},
              "extras":[{"file":"b.schem","dimension":9}]})"); // before 0.91
  check(lamium::loadSettings(file).replacedIn("a.schem") == lamium::Settings::Replaced{{"x", "y"}, {"z", "w"}},
        "replaced blocks as they were kept before");
  s = lamium::loadSettings(file);
  check(s.placement.dimension == -1 && s.extras.at(0).dimension == 2, "a dimension that says nothing, one out of range");
  put(file, R"({"alignTest":true,"debugText":true,"switchOn":false})"); // before 0.94.2
  s = lamium::loadSettings(file);
  check(!s.alignTest && !s.debugText && !s.switchOn, "what was on by default is off now, a hidden projection stays hidden");
  check(def.switchOn && !def.alignTest, "a new player sees the projection, and no box under the feet");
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
