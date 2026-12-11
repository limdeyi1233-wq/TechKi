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
  check(lamium::saveSettings(file, s), "saved");
  const auto t = lamium::loadSettings(file);
  check(t.placedEntitiesFor == s.placedEntitiesFor, "placedEntitiesFor");
  check(t.placedEntities == s.placedEntities, "placedEntities");
  check(t.placement.file == "a.mcstructure", "placement file");
  std::filesystem::remove(file);
  return failures;
}
