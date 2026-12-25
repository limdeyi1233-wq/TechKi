#include "render/TextureVariant.h"

#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>

namespace lamium::render {

namespace {

using schematic::BlockSpec;

std::string_view shortName(std::string_view n) {
  constexpr std::string_view kNs = "minecraft:";
  return n.substr(0, kNs.size()) == kNs ? n.substr(kNs.size()) : n;
}

int intState(const BlockSpec &b, std::string_view key, int def = 0) {
  const auto it = b.states.find(key);
  const auto *v = it == b.states.end() ? nullptr : std::get_if<std::int32_t>(&it->second);
  return v ? *v : def;
}

std::string_view strState(const BlockSpec &b, std::string_view key) {
  const auto it = b.states.find(key);
  const auto *v = it == b.states.end() ? nullptr : std::get_if<std::string>(&it->second);
  return v ? std::string_view(*v) : std::string_view();
}

/** The place of a name in a list, 0 when it is not in it. */
template <std::size_t N> int placeIn(const std::string_view (&list)[N], std::string_view name) {
  const auto it = std::find(std::begin(list), std::end(list), name);
  return it == std::end(list) ? 0 : int(it - std::begin(list));
}

/** Blocks whose pictures are in the order of one of their numbers. */
struct Counted {
  std::string_view block, state;
};
constexpr Counted kCounted[] = {{"wheat", "growth"},
                                {"nether_wart", "age"},
                                {"cocoa", "age"},
                                {"frosted_ice", "age"},
                                {"brittle_ice", "age"},
                                {"dried_ghast", "rehydration_level"},
                                {"respawn_anchor", "respawn_anchor_charge"},
                                {"suspicious_sand", "brushed_progress"},
                                {"suspicious_gravel", "brushed_progress"},
                                {"barrel", "open_bit"},
                                {"observer", "powered_bit"},
                                {"sculk_catalyst", "bloom"},
                                {"mangrove_propagule", "hanging"},
                                {"pale_hanging_moss", "tip"},
                                {"red_mushroom_block", "huge_mushroom_bits"},
                                {"brown_mushroom_block", "huge_mushroom_bits"},
                                {"mushroom_stem", "huge_mushroom_bits"}};

} // namespace

int textureVariant(const BlockSpec &b, TexFace face) {
  const auto n = shortName(b.name);
  for (const auto &c : kCounted)
    if (n == c.block) return std::max(0, intState(b, c.state));
  if (n.ends_with("_door")) {
    static constexpr std::string_view kDoors[] = {"wooden_door",  "spruce_door",   "birch_door", "jungle_door",
                                                  "acacia_door", "dark_oak_door", "iron_door"};
    return placeIn(kDoors, n);
  }
  if (n == "carrots" || n == "potatoes" || n == "beetroot") {
    const int growth = std::clamp(intState(b, "growth"), 0, 7);
    return growth == 7 ? 3 : std::min(growth, 5) / 2;
  }
  if (n == "melon_stem" || n == "pumpkin_stem") return face == TexFace::Back; // the part bent to the fruit
  if (n == "sunflower") return face == TexFace::Back; // the back of the flower
  if (n == "sculk_shrieker") return (face == TexFace::Up || face == TexFace::Back) && intState(b, "can_summon");
  if (n == "farmland") return intState(b, "moisturized_amount", 7) == 0;                      // dry
  if (n == "torchflower_crop") return intState(b, "growth") >= 1;
  if (n == "pitcher_crop") { // the flower's lower half from its second growth on, the upper from the fourth
    const int growth = intState(b, "growth");
    return std::max(0, face == TexFace::East || face == TexFace::West ? growth - 3 : face == TexFace::South ? growth - 1 : 0);
  }
  if (n == "chorus_flower") return intState(b, "age") >= 5;
  if (n == "beehive" || n == "bee_nest") return intState(b, "honey_level") >= 5;
  if (n == "candle" || n.ends_with("_candle") || n.ends_with("candle_cake")) return intState(b, "lit") != 0;
  if (n.ends_with("copper_bulb")) return (intState(b, "lit") ? 1 : 0) + (intState(b, "powered_bit") ? 2 : 0);
  if (n.ends_with("lightning_rod")) return intState(b, "powered_bit") != 0;
  if (n == "crafter") return intState(b, "crafting") ? 2 : intState(b, "triggered_bit") != 0;
  if (n.ends_with("repeater") || n.ends_with("comparator"))
    return n.starts_with("powered");
  if (n == "composter") return face != TexFace::Front ? 0 : intState(b, "composter_fill_level") >= 8 ? 2 : 1; // what is in it
  if (n == "pale_moss_carpet") return face == TexFace::Back; // the tips
  if (n == "daylight_detector_inverted" || n.ends_with("_with_berries") || n == "lit_pumpkin") return 1;
  if (n == "pumpkin") return 2; // no face
  if (n == "chiseled_bookshelf") return face == TexFace::Front; // a place with a book in it
  if (n == "cake") return face == TexFace::West; // where it is eaten from
  if (n == "pointed_dripstone" || n == "sulfur_spike" || n == "icicle") return !intState(b, "hanging", 1);
  if (n == "turtle_egg" || n == "sniffer_egg") {
    static constexpr std::string_view kCracks[] = {"no_cracks", "cracked", "max_cracked"};
    return placeIn(kCracks, strState(b, "cracked_state"));
  }
  if (n == "creaking_heart") {
    static constexpr std::string_view kStates[] = {"uprooted", "dormant", "awake"};
    return placeIn(kStates, strState(b, "creaking_heart_state"));
  }
  if (n == "vault") {
    static constexpr std::string_view kStates[] = {"inactive", "active", "unlocking", "ejecting"};
    return placeIn(kStates, strState(b, "vault_state")) + (intState(b, "ominous") ? 4 : 0);
  }
  if (n == "trial_spawner") return std::clamp(intState(b, "trial_spawner_state"), 0, 5) + (intState(b, "ominous") ? 6 : 0);
  if (n == "structure_block") {
    static constexpr std::string_view kTypes[] = {"invalid", "data", "save", "load", "corner", "export"};
    return placeIn(kTypes, strState(b, "structure_block_type"));
  }
  return 0;
}

std::optional<std::pair<BlockSpec, TexFace>> pictureInside(const BlockSpec &b, TexFace face) {
  if (b.inside.empty() || shortName(b.name) != "flower_pot") return std::nullopt;
  if (face == TexFace::Up || face == TexFace::Down || face == TexFace::Side) return std::nullopt;
  if (face == TexFace::Beside) face = TexFace::Side;
  else if (face == TexFace::Front) face = TexFace::Down;
  else if (face == TexFace::Back) face = TexFace::Up;
  return std::pair{BlockSpec{b.inside, {}}, face};
}

std::optional<std::uint32_t> textureTint(const BlockSpec &b, TexFace face) {
  if (const auto other = pictureInside(b, face)) return textureTint(other->first, other->second);
  const auto n = shortName(b.name);
  if (n == "redstone_wire") return 0xFF2A18;
  if (n == "water" || n == "flowing_water" || (n == "cauldron" && face == TexFace::Front)) return 0x44AFF5;
  if (n == "melon_stem" || n == "pumpkin_stem") { // green, and yellow when grown
    const int growth = std::clamp(intState(b, "growth", 7), 0, 7);
    return std::uint32_t(growth * 32 << 16 | (255 - growth * 8) << 8 | growth * 4);
  }
  return std::nullopt;
}

int textureDye(const BlockSpec &b) { return shortName(b.name) == "bed" ? -1 : b.color; }

} // namespace lamium::render
