// A block's states in words for the player: 「朝北」「门板在西边」「3 档」 instead of "minecraft:cardinal_direction=north".
#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "schematic/McStructure.h"

namespace lamium::schematic {

/**
 * One state of b in words, as it is to be seen in the world (the numbers and names mean something else on each kind of
 * block: a door's "south" has its panel in the west). Empty when it tells nothing (which way a hanging bell is turned),
 * null when there are no words for it: then its name and value are shown.
 */
std::optional<std::string> stateWords(const BlockSpec &b, std::string_view key);

} // namespace lamium::schematic
