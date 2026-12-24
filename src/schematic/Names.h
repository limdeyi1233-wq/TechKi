// Names to show for blocks: the game's Simplified Chinese name, or the id without "minecraft:".
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace lamium::schematic {

/** Chinese name of a block or item id ("minecraft:white_stained_glass" -> "白色玻璃"); empty if unknown. */
std::string_view zhName(std::string_view id);

/** Names for what the table here does not know, blocks and items newer than it: the text of the game's own zh_CN.lang.
 *  Returns how many it added. */
std::size_t addNames(std::string_view lang);

/** Whether a name was asked for since the last call that is not known. */
bool nameMissed();

/** What to show for an id: the Chinese name when chinese is set and one is known, else the short id. With the number of a
 *  kind ("minecraft:bed#11", see ItemKinds.h): that kind's name. */
std::string displayName(std::string_view id, bool chinese = true);

} // namespace lamium::schematic
