// Settings round trip (needs nlohmann/json, like the entity models).
#include <cstdio>
#include <filesystem>

#include "Settings.h"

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
