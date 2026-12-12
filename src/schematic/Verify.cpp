#include "schematic/Verify.h"

#include <array>
#include <utility>

namespace lamium::schematic {

namespace {

std::string_view shortName(std::string_view n) {
  constexpr std::string_view kNs = "minecraft:";
  return n.substr(0, kNs.size()) == kNs ? n.substr(kNs.size()) : n;
}

} // namespace

bool isReplaceable(std::string_view name) {
  static constexpr std::array<std::string_view, 17> kNames = {
      "air",         "cave_air",  "void_air",   "water", "flowing_water", "lava",       "flowing_lava",
      "bubble_column", "short_grass", "tallgrass", "tall_grass", "fern", "large_fern",  "snow_layer",
      "deadbush",    "seagrass",  "structure_void"};
  const auto n = shortName(name);
  for (auto k : kNames)
    if (n == k) return true;
  return false;
}

bool comesByItself(std::string_view name) {
  const auto n = shortName(name);
  return n == "piston_arm_collision" || n == "sticky_piston_arm_collision" || n == "moving_block" ||
         n == "pistonArmCollision" || n == "stickyPistonArmCollision" || n == "movingBlock";
}

bool isRail(std::string_view name) {
  const auto n = shortName(name);
  return n == "rail" || n == "golden_rail" || n == "detector_rail" || n == "activator_rail";
}

std::string_view liquidFamily(std::string_view name) {
  const auto n = shortName(name);
  if (n == "water" || n == "flowing_water" || n == "bubble_column") return "water";
  if (n == "lava" || n == "flowing_lava") return "lava";
  return {};
}

namespace {

bool sourceDepth(const StateMap &states) {
  auto it = states.find("liquid_depth");
  if (it == states.end()) return true;
  const auto *v = std::get_if<std::int32_t>(&it->second);
  return !v || *v == 0;
}

} // namespace

bool isLiquidSource(const BlockSpec &b) { return !liquidFamily(b.name).empty() && sourceDepth(b.states); }

std::int32_t waterIn(const McStructure &s, int x, int y, int z) {
  const auto e = s.extraAt(x, y, z), b = s.at(x, y, z);
  if (e < 0 || std::size_t(e) >= s.palette.size() || b < 0 || std::size_t(b) >= s.palette.size()) return -1;
  const auto &main = s.palette[std::size_t(b)];
  if (main.isAir() || main.isVoid() || !liquidFamily(main.name).empty()) return -1;
  const auto &w = s.palette[std::size_t(e)];
  return liquidFamily(w.name) == "water" && isLiquidSource(w) ? e : -1;
}

bool isVolatileState(std::string_view key) {
  static constexpr std::array<std::string_view, 22> kKeys = {
      "update_bit", "persistent_bit", "stability", "stability_check", "age_bit",
      "drag_down", // bubble columns follow the block under them
      // set by redstone and by the machine running, not by whoever built it
      "redstone_signal", "rail_data_bit", "toggle_bit", "powered_bit", "triggered_bit", "output_lit_bit",
      "button_pressed_bit", "crafting", "attached_bit", "sculk_sensor_phase", "bloom", "big_dripleaf_tilt",
      "vault_state", "trial_spawner_state", "honey_level", "moisturized_amount"};
  for (auto k : kKeys)
    if (key == k) return true;
  return false;
}

std::string_view runningName(std::string_view name) {
  static constexpr std::array<std::pair<std::string_view, std::string_view>, 9> kSame = {{
      {"lit_furnace", "furnace"},
      {"lit_blast_furnace", "blast_furnace"},
      {"lit_smoker", "smoker"},
      {"lit_redstone_lamp", "redstone_lamp"},
      {"lit_redstone_ore", "redstone_ore"},
      {"lit_deepslate_redstone_ore", "deepslate_redstone_ore"},
      {"unlit_redstone_torch", "redstone_torch"},
      {"powered_repeater", "unpowered_repeater"},
      {"powered_comparator", "unpowered_comparator"},
  }};
  const auto n = shortName(name);
  for (const auto &[from, to] : kSame)
    if (n == from) return to;
  return n;
}

CellStatus compareBlock(const BlockSpec &expected, std::string_view actualName, const StateMap &actualStates) {
  const bool wantAir = expected.isAir();
  const bool haveNothing = isReplaceable(actualName);
  if (wantAir) // a piston pushed out by redstone is not an extra block
    return haveNothing || comesByItself(actualName) ? CellStatus::Correct : CellStatus::Extra;
  if (comesByItself(expected.name) && haveNothing) return CellStatus::Correct; // the piston is not out
  // Still water / lava: placed with a bucket. A bubble column is still water over soul sand or magma: the game
  // turns the water into the column by itself, so either counts.
  if (isLiquidSource(expected)) {
    const auto family = liquidFamily(expected.name);
    if (liquidFamily(actualName) == family && sourceDepth(actualStates)) return CellStatus::Correct;
    return haveNothing ? CellStatus::Missing : CellStatus::WrongBlock;
  }
  if (expected.name == actualName || runningName(expected.name) == runningName(actualName)) {
    const bool fire = shortName(expected.name) == "fire" || shortName(expected.name) == "soul_fire";
    const bool bulb = shortName(expected.name).ends_with("copper_bulb"); // lit: toggled by redstone pulses
    for (const auto &[key, value] : expected.states) {
      if (isVolatileState(key) || (fire && key == "age") || (bulb && key == "lit")) continue; // fire ages by itself
      auto it = actualStates.find(key);
      if (it == actualStates.end() || it->second != value) return CellStatus::WrongState;
    }
    return CellStatus::Correct;
  }
  if (isReplaceable(expected.name) && haveNothing) return CellStatus::Correct;
  // An inverted daylight detector is the same block clicked once: its state, not another block.
  auto plainDetector = [](std::string_view n) {
    n = shortName(n);
    return n == "daylight_detector_inverted" ? std::string_view("daylight_detector") : n;
  };
  if (plainDetector(expected.name) == "daylight_detector" && plainDetector(actualName) == "daylight_detector")
    return CellStatus::WrongState;
  return haveNothing ? CellStatus::Missing : CellStatus::WrongBlock;
}

} // namespace lamium::schematic
