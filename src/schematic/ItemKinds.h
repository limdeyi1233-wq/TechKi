// Items the game has under one id in several kinds, told apart by a number (the stack's aux value): beds and banners by
// their colour, potions and tipped arrows by what is in them. Here the number goes with the id: "minecraft:bed#11" is
// the blue bed. Without it any of them is meant (a structure that does not tell the colour).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace lamium::schematic {

/** Whether an id is that of an item with kinds. */
bool hasKinds(std::string_view id);

/** The id with its number: "minecraft:bed", 11 -> "minecraft:bed#11"; as it is for items without kinds, a plain arrow, and
 *  numbers there cannot be. */
std::string withKind(std::string_view id, int number);

/** "minecraft:bed#11" -> {"minecraft:bed", 11}; the number is -1 when there is none. */
std::pair<std::string_view, int> splitKind(std::string_view item);

/** Only the id: "minecraft:bed". */
inline std::string_view idOf(std::string_view item) { return item.substr(0, item.find('#')); }

/** A bed or a banner of any colour: the structure does not tell which. */
bool anyKind(std::string_view item);

/** The name of an item with a number: "蓝床", "治疗药水 II"; chinese false: "blue_bed", "strong_healing_potion". Empty
 *  when there is no number, or none it knows. */
std::string kindName(std::string_view item, bool chinese);

/** The game's number for a potion, from its Java id; 0 is water, and what Bedrock has not (luck). */
int potionNumber(std::string_view javaId);

/** The number of a bed (BlockSpec::color as it is) or a banner (counted from black) of a dye colour; -1 for -1. */
int bedNumber(int color);
int bannerNumber(int color);

/**
 * Which beds ("minecraft:bed") or banners the player can take into the hand: bit n for number n. In creative all of them,
 * else what is carried; none on a server of somebody else, where only the one in the hand is known. Any thread.
 */
void setAtHand(std::string_view id, std::uint32_t numbers);

/** Which of them the projection asks for, by colour: kept for there. Any thread. */
void setWanted(std::string_view id, std::uint32_t numbers);

/**
 * The item to use where `item` is wanted: itself, but for a bed or a banner of a colour that is not there one of another
 * colour, the one in the hand first. Not one of a colour the projection asks for elsewhere. None there: itself.
 */
std::string atHand(std::string item, std::string_view held);

} // namespace lamium::schematic
