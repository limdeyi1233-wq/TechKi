#include "schematic/Verify.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <unordered_set>
#include <utility>

#include "schematic/Materials.h"

namespace lamium::schematic {

namespace {

std::string_view shortName(std::string_view n) {
  constexpr std::string_view kNs = "minecraft:";
  return n.substr(0, kNs.size()) == kNs ? n.substr(kNs.size()) : n;
}

std::string_view strState(const StateMap &states, std::string_view key) {
  const auto it = states.find(key);
  const auto *v = it == states.end() ? nullptr : std::get_if<std::string>(&it->second);
  return v ? std::string_view(*v) : std::string_view();
}

int intState(const StateMap &states, std::string_view key) {
  const auto it = states.find(key);
  const auto *v = it == states.end() ? nullptr : std::get_if<std::int32_t>(&it->second);
  return v ? *v : 0;
}

} // namespace

bool isWild(std::string_view name) {
  static constexpr std::array<std::string_view, 24> kNames = {
      "air",           "cave_air",        "void_air",       "structure_void", "water",       "flowing_water",
      "lava",          "flowing_lava",    "bubble_column",  "short_grass",    "tallgrass",   "tall_grass",
      "fern",          "large_fern",      "deadbush",       "seagrass",       "snow_layer",  "short_dry_grass",
      "tall_dry_grass", "bush",           "red_shrub",      "crimson_roots",  "warped_roots", "nether_sprouts"};
  const auto n = shortName(name);
  for (auto k : kNames)
    if (n == k) return true;
  return false;
}

bool isReplaceable(std::string_view name, const StateMap *states) {
  const auto n = shortName(name);
  if (n == "snow_layer" && states) // all but the full block of eight layers
    return intState(*states, "height") < 7;
  if (isWild(name)) return true;
  // The rest of the blocks the game's own list (1.26.66) marks so.
  static constexpr std::array<std::string_view, 7> kNames = {"vine", "glow_lichen", "sculk_vein", "resin_clump",
                                                             "leaf_litter", "fire", "soul_fire"};
  for (auto k : kNames)
    if (n == k) return true;
  return n.starts_with("light_block");
}

bool holdsWater(std::string_view name) {
  // Asked of the game's own bucket (1.26.66), block by block: what the last word of the name says is enough for most.
  static const std::unordered_set<std::string_view> kLast = {
      "anvil",      "azalea",    "banner",   "barrier",   "bars",       "beacon",      "bed",       "bell",     "box",
      "bud",        "button",    "cactus",   "cake",      "camera",     "campfire",    "candle",    "carpet",   "chain",
      "chalkboard", "chest",     "clump",    "cluster",   "cocoa",      "collision",   "comparator", "composter", "conduit",
      "coral",      "core",      "crystal",  "deadbush",  "detector",   "door",        "dripleaf",  "dripstone", "fan",
      "fence",      "flowered",  "frame",    "gate",      "ghast",      "grate",       "grindstone", "head",    "hook",
      "hopper",     "icicle",    "inverted", "jigsaw",    "ladder",     "leaves",      "lectern",   "lever",    "lichen",
      "litter",     "pane",      "petals",   "pickle",    "piston",     "plate",       "pot",       "propagule", "rail",
      "repeater",   "rod",       "scaffolding", "sensor", "shelf",      "shrieker",    "sign",      "skull",    "spawn",
      "spawner",    "spike",     "stairs",   "stand",     "statue",     "trapdoor",    "vein",      "vine",     "wall",
      "web",        "wildflowers"};
  static const std::unordered_set<std::string_view> kNames = {
      "stonecutter_block", "border_block",     "moving_block", "small_dripleaf_block", "hanging_roots", "mangrove_roots",
      "underwater_torch",  "enchanting_table", "dragon_egg",   "turtle_egg",           "trip_wire"};
  const auto n = shortName(name);
  const auto last = n.substr(n.rfind('_') + 1);
  if (last == "slab") return n.find("double") == std::string_view::npos;
  if (last == "lantern") return n != "sea_lantern";
  return kLast.contains(last) || kNames.contains(n) || n.starts_with("light_block");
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

std::optional<Vec3i> pistonArm(const McStructure &s, int x, int y, int z) {
  static constexpr Vec3i kWays[] = {{0, -1, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, -1}, {1, 0, 0}, {-1, 0, 0}}; // north-south, east-west reversed
  const auto blockAt = [&](const Vec3i &p) -> const BlockSpec * {
    if (p.x < 0 || p.y < 0 || p.z < 0 || p.x >= s.size.x || p.y >= s.size.y || p.z >= s.size.z) return nullptr;
    const auto i = s.at(p.x, p.y, p.z);
    return i < 0 || std::size_t(i) >= s.palette.size() ? nullptr : &s.palette[std::size_t(i)];
  };
  const auto *base = blockAt({x, y, z});
  if (!base) return std::nullopt;
  if (const auto n = shortName(base->name); n != "piston" && n != "sticky_piston") return std::nullopt;
  const auto facing = intState(base->states, "facing_direction");
  if (facing < 0 || facing > 5) return std::nullopt;
  const Vec3i at{x + kWays[facing].x, y + kWays[facing].y, z + kWays[facing].z};
  const auto *arm = blockAt(at);
  if (!arm || !comesByItself(arm->name) || shortName(arm->name).ends_with("lock")) return std::nullopt; // …Collision, not moving_block
  return intState(arm->states, "facing_direction") == facing ? std::optional(at) : std::nullopt;
}

namespace {

/** States that come by themselves on every block that has them. */
bool comesByItselfState(std::string_view key) {
  static constexpr std::string_view kKeys[] = {
      // redstone, and machines running
      "redstone_signal", "rail_data_bit", "toggle_bit", "powered_bit", "triggered_bit", "output_lit_bit",
      "button_pressed_bit", "crafting", "attached_bit", "sculk_sensor_phase", "bloom", "big_dripleaf_tilt", "vault_state",
      "trial_spawner_state", "ominous", "locked", "potent_sulfur_state",
      // growth, weather, use
      "age", "age_bit", "growth", "kelp_age", "weeping_vines_age", "twisting_vines_age", "growing_plant_age",
      "propagule_stage", "bamboo_leaf_size", "bamboo_stalk_thickness", "honey_level", "moisturized_amount",
      "rehydration_level", "composter_fill_level", "cracked_state", "brushed_progress", "occupied_bit", "dead_bit",
      "covered_bit", "creaking_heart_state", "active", "liquid_depth", // still or flowing: isLiquidSource
      // what the game works out from the blocks around
      "minecraft:corner", "wall_post_bit", "in_wall_bit", "dripstone_thickness", "bottom", "tip", "suspended_bit",
      "powered_shelf_type", "big_dripleaf_head", "drag_down", "stability", "stability_check", "persistent_bit",
      // what is inside
      "item_frame_map_bit", "item_frame_photo_bit", "brewing_stand_slot_a_bit", "brewing_stand_slot_b_bit",
      "brewing_stand_slot_c_bit",
      // only commands and world generation set them
      "update_bit", "deprecated", "natural", "can_summon", "infiniburn_bit", "explode_bit", "disarmed_bit",
      "huge_mushroom_bits", "coral_fan_direction"};
  // One per side, of fences, panes, walls, redstone dust, pale moss carpet.
  static constexpr std::string_view kSides[] = {"minecraft:connection_", "redstone_", "wall_connection_type_",
                                                "pale_moss_carpet_side_"};
  for (auto k : kKeys)
    if (key == k) return true;
  for (auto k : kSides)
    if (key.starts_with(k)) return true;
  return false;
}

} // namespace

bool isPlacedState(const BlockSpec &b, std::string_view key) {
  const auto n = shortName(b.name);
  auto has = [&](std::string_view k) { return b.states.find(k) != b.states.end(); };
  const bool turns = key == "direction" || key == "minecraft:cardinal_direction";
  if (key == "growth" && (n == "pink_petals" || n == "wildflowers" || n == "leaf_litter")) return true; // how many
  if (n.ends_with("hanging_sign")) { // two chains, or one point it hangs from: then it turns in sixteenths
    const bool point = intState(b.states, "hanging") && intState(b.states, "attached_bit");
    if (key == "attached_bit") return true;
    if (key == "ground_sign_direction") return point;
    if (key == "facing_direction") return !point;
  }
  if (comesByItselfState(key)) return false;
  if (has("door_hinge_bit")) { // the game reads the hinge in the upper half, the rest in the lower one
    const bool upper = intState(b.states, "upper_block_bit");
    if (key == "door_hinge_bit") return upper;
    if (turns || key == "open_bit") return !upper;
  }
  if (turns && n == "pumpkin") return false;
  if (key == "facing_direction" && (n == "melon_stem" || n == "pumpkin_stem")) return false; // toward its fruit
  if (key == "pillar_axis" && (n == "quartz_block" || n == "smooth_quartz" || n == "purpur_block")) return false;
  if ((key == "minecraft:vertical_half" || key == "top_slot_bit") && n.ends_with("slab") &&
      n.find("double") != std::string_view::npos)
    return false;
  if (key == "cauldron_liquid") return intState(b.states, "fill_level") != 0;
  if (key == "open_bit" && n == "barrel") return false;           // someone looking inside
  if (key == "lit" && n.ends_with("copper_bulb")) return false;   // toggled by redstone pulses
  if (key == "hanging" && n.starts_with("suspicious_")) return false; // nothing under it
  return true;
}

BlockSpec atRest(BlockSpec b) {
  const auto n = shortName(b.name);
  const auto set = [&](std::string_view key, StateValue to) {
    if (const auto it = b.states.find(key); it != b.states.end() && it->second.index() == to.index()) it->second = std::move(to);
  };
  if (n == "observer" || n == "trip_wire" || n == "tripwire_hook" || n == "lectern" || n.ends_with("lightning_rod")) set("powered_bit", 0);
  else if (n.ends_with("_button")) set("button_pressed_bit", 0);
  else if (n.ends_with("_pressure_plate")) set("redstone_signal", 0);
  else if (n == "detector_rail") set("rail_data_bit", 0);
  else if (n == "sculk_sensor" || n == "calibrated_sculk_sensor") set("sculk_sensor_phase", 0);
  else if (n == "sculk_shrieker") set("active", 0);
  else if (n == "sculk_catalyst") set("bloom", 0);
  else if (n == "big_dripleaf") set("big_dripleaf_tilt", std::string("none"));
  else if (n == "crafter") set("crafting", 0);
  else if (n == "bed") set("occupied_bit", 0);
  else if (n == "barrel") set("open_bit", 0); // someone was looking inside
  else if (n.starts_with("suspicious_")) set("brushed_progress", 0);
  else if (n == "composter" && intState(b.states, "composter_fill_level") == 7) set("composter_fill_level", 8); // full: ready a second later
  return b;
}

Turns turnsThatCount(const BlockSpec &b) {
  const auto n = shortName(b.name);
  if (n.ends_with("anvil") || n == "stonecutter_block" || n.ends_with("campfire")) return Turns::Half;
  if (n.ends_with("fence_gate") && !intState(b.states, "open_bit")) return Turns::Half; // opened by hand it turns away from one
  if (n == "bell" || n == "grindstone") {
    const auto on = strState(b.states, "attachment");
    if (on == "hanging" && n == "bell") return Turns::None;
    if (on == "standing" || on == "hanging" || on == "multiple") return Turns::Half;
  }
  return Turns::All;
}

std::string_view runningName(std::string_view name) {
  static constexpr std::array<std::pair<std::string_view, std::string_view>, 14> kSame = {{
      {"lit_furnace", "furnace"},
      {"lit_blast_furnace", "blast_furnace"},
      {"lit_smoker", "smoker"},
      {"lit_redstone_lamp", "redstone_lamp"},
      {"lit_redstone_ore", "redstone_ore"},
      {"lit_deepslate_redstone_ore", "deepslate_redstone_ore"},
      {"unlit_redstone_torch", "redstone_torch"},
      {"powered_repeater", "unpowered_repeater"},
      {"powered_comparator", "unpowered_comparator"},
      {"cave_vines_body_with_berries", "cave_vines"},
      {"cave_vines_head_with_berries", "cave_vines"},
      {"open_eyeblossom", "closed_eyeblossom"}, // by the time of day
      {"bamboo_sapling", "bamboo"},             // the first one planted, till there is one on top
      {"torchflower_crop", "torchflower"},
  }};
  const auto n = shortName(name);
  for (const auto &[from, to] : kSame)
    if (n == from) return to;
  return n;
}

namespace {

/** How far copper has oxidised (0 to 3), and its name without that; copper_block's later stages are called …_copper. */
std::pair<int, std::string_view> copperStage(std::string_view n) {
  static constexpr std::array<std::string_view, 3> kStages = {"exposed_", "weathered_", "oxidized_"};
  for (std::size_t i = 0; i < kStages.size(); i++)
    if (n.starts_with(kStages[i])) return {int(i) + 1, n.substr(kStages[i].size())};
  return {0, n == "copper_block" ? std::string_view("copper") : n};
}

/** 1 to 4 for the buds and the cluster an amethyst grows through, 0 for anything else. */
int amethystStage(std::string_view n) {
  return n == "small_amethyst_bud" ? 1 : n == "medium_amethyst_bud" ? 2 : n == "large_amethyst_bud" ? 3 : n == "amethyst_cluster" ? 4 : 0;
}

} // namespace

bool becameByItself(std::string_view expected, std::string_view actual) {
  const auto e = shortName(expected), a = shortName(actual);
  if (e == "dirt") return a == "grass_block" || a == "mycelium";
  if (e == "chorus_flower") return a == "chorus_plant";
  if (const int from = amethystStage(e)) return amethystStage(a) > from;
  const auto [from, copper] = copperStage(e);
  const auto [to, same] = copperStage(a);
  return to > from && same == copper;
}

namespace {

/** How a plant gets into empty places by itself. */
enum class Growth { None, Up, Down, UpOrDown, OffStem, Branches, OnBudding };

Growth growthOf(std::string_view n) {
  if (n == "reeds" || n == "cactus" || n == "cactus_flower" || n == "bamboo" || n == "kelp" || n == "twisting_vines" ||
      n == "pitcher_crop")
    return Growth::Up;
  if (n == "vine" || n == "weeping_vines" || n == "cave_vines") return Growth::Down;
  if (n == "pointed_dripstone") return Growth::UpOrDown;
  if (n == "melon_block" || n == "pumpkin") return Growth::OffStem;
  if (n == "chorus_plant" || n == "chorus_flower") return Growth::Branches;
  return amethystStage(n) ? Growth::OnBudding : Growth::None;
}

/** Whether a plant whose running name is n grows out of this block of the projection. */
bool growsOutOf(std::string_view n, const BlockSpec &b) {
  const auto from = runningName(b.name);
  switch (growthOf(n)) {
  case Growth::None: return false;
  case Growth::OffStem: return from == (n == "pumpkin" ? "pumpkin_stem" : "melon_stem");
  case Growth::OnBudding: return from == "budding_amethyst";
  case Growth::Branches: return from == "chorus_flower" || from == "chorus_plant";
  default: return from == n || (n == "cactus_flower" && from == "cactus");
  }
}

} // namespace

bool canHaveGrown(std::string_view actual, const std::vector<BlockSpec> &palette) {
  const auto n = runningName(actual);
  return growthOf(n) != Growth::None &&
         std::any_of(palette.begin(), palette.end(), [&](const BlockSpec &b) { return growsOutOf(n, b); });
}

bool grewThere(std::string_view actual, const std::function<const BlockSpec *(int, int, int)> &at) {
  const auto n = runningName(actual);
  // The projection's own plant in the same column, with nothing but air and water between.
  const auto along = [&](int step) {
    for (int i = 1; i <= 32; i++) { // kelp and vines get 26 long, bamboo 16
      const auto *b = at(0, i * step, 0);
      if (!b) return false;
      if (growsOutOf(n, *b)) return true;
      if (!b->isAir() && !b->isVoid() && liquidFamily(b->name) != "water") return false;
    }
    return false;
  };
  const auto from = [&](int dx, int dy, int dz) {
    const auto *b = at(dx, dy, dz);
    return b && growsOutOf(n, *b);
  };
  const auto beside = [&] { return from(1, 0, 0) || from(-1, 0, 0) || from(0, 0, 1) || from(0, 0, -1); };
  switch (growthOf(n)) {
  case Growth::None: return false;
  case Growth::Up: return along(-1);
  case Growth::Down: return along(1);
  case Growth::UpOrDown: return along(1) || along(-1);
  case Growth::OffStem: return beside();
  case Growth::OnBudding: return beside() || from(0, 1, 0) || from(0, -1, 0);
  case Growth::Branches: // up to four to the side of where it was planted, some 20 up
    for (int r = 0; r <= 4; r++)
      for (int dx = -r; dx <= r; dx++)
        for (int dz = -r; dz <= r; dz++)
          if (std::max(std::abs(dx), std::abs(dz)) == r)
            for (int dy = 0; dy >= -24; dy--)
              if (from(dx, dy, dz)) return true;
    return false;
  }
  return false;
}

Step stepLeft(std::string_view expected, std::string_view actual) {
  const auto e = shortName(expected), a = shortName(actual);
  if (e == "farmland" || e == "grass_path") return a != "dirt" && a != "grass_block" ? Step::None : e == "farmland" ? Step::Hoe : Step::Shovel;
  if (e == "grass_block" || e == "mycelium") return a == "dirt" ? Step::Grass : Step::None;
  const auto [to, copper] = copperStage(e);
  const auto [from, same] = copperStage(a);
  return to > from && same == copper ? Step::Oxidise : Step::None;
}

namespace {

bool opposite(const StateValue &a, const StateValue &b) {
  if (const auto *i = std::get_if<std::int32_t>(&a), *j = std::get_if<std::int32_t>(&b); i && j) return ((*i ^ *j) & 3) == 2;
  const auto *s = std::get_if<std::string>(&a), *t = std::get_if<std::string>(&b);
  const auto pair = [&](const char *x, const char *y) { return (*s == x && *t == y) || (*s == y && *t == x); };
  return s && t && (pair("north", "south") || pair("east", "west"));
}

/** Whether the world's block has this state of the expected one otherwise. */
bool differs(const BlockSpec &expected, std::string_view key, const StateValue &value, const StateMap &actual) {
  const auto it = actual.find(key);
  if (it == actual.end() || it->second == value || !isPlacedState(expected, key)) return false;
  if (key == "direction" || key == "minecraft:cardinal_direction")
    if (const auto turns = turnsThatCount(expected); turns != Turns::All) return turns == Turns::Half && !opposite(value, it->second);
  if (key == "torch_facing_direction") { // standing on the floor: either name
    auto floor = [](const StateValue &v) {
      const auto *s = std::get_if<std::string>(&v);
      return s && (*s == "top" || *s == "unknown");
    };
    return !(floor(value) && floor(it->second));
  }
  return true;
}

} // namespace

std::vector<std::string> wrongStates(const BlockSpec &expected, const StateMap &actualStates) {
  std::vector<std::string> out;
  for (const auto &[key, value] : expected.states)
    if (differs(expected, key, value, actualStates)) out.push_back(key);
  return out;
}

CellStatus compareBlock(const BlockSpec &expected, std::string_view actualName, const StateMap &actualStates) {
  if (expected.isAir()) // a piston pushed out by redstone is not an extra block, nor are leaves on the ground
    return isWild(actualName) || comesByItself(actualName) || shortName(actualName) == "leaf_litter" ? CellStatus::Correct
                                                                                                    : CellStatus::Extra;
  const bool haveNothing = isReplaceable(actualName, &actualStates);
  if (comesByItself(expected.name) && haveNothing) return CellStatus::Correct; // the piston is not out
  // Still water / lava: placed with a bucket. A bubble column is still water over soul sand or magma: the game
  // turns the water into the column by itself, so either counts.
  if (isLiquidSource(expected)) {
    const auto family = liquidFamily(expected.name);
    if (liquidFamily(actualName) == family && sourceDepth(actualStates)) return CellStatus::Correct;
    return haveNothing ? CellStatus::Missing : CellStatus::WrongBlock;
  }
  if (expected.name == actualName || runningName(expected.name) == runningName(actualName) ||
      becameByItself(expected.name, actualName)) {
    for (const auto &[key, value] : expected.states)
      if (differs(expected, key, value, actualStates))
        return piecesLeft(expected, actualName, actualStates) > 0 ? CellStatus::Missing : CellStatus::WrongState;
    return CellStatus::Correct;
  }
  if (piecesLeft(expected, actualName, actualStates) > 0) return CellStatus::Missing; // one slab of a double slab
  if (isWild(expected.name) && haveNothing) return CellStatus::Correct;
  if (stepLeft(expected.name, actualName) != Step::None) return CellStatus::WrongState;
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
