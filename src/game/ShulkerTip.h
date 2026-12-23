// Shulker box tooltips list everything inside, merged by item and sorted by count, instead of the first five.
// Hooks the function ShulkerBoxBlockItem::appendFormattedHovertext calls to write the list (found through its
// vtable) and replaces the text it made. The text is the game's std::string, so it is allocated with the game's
// own operator new.
// The box the player taps in the inventory is told from the texts the screens keep for every slot by who asks: the
// functions that put up the tip of a tapped item name its popup right after. TechKi then draws what is in it as a
// grid (LamiumMod), and the game's tip keeps only the numbers.
#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "game/ItemNbt.h"

namespace lamium::game::shulkertip {

/** Worker thread, repeatedly until it returns true (hooked, or given up: see the status). */
bool install(std::string &status);

/** grid: what a tapped box holds is drawn by TechKi (see tapped), its tip has only the numbers. */
void set(bool on, bool chineseNames, bool grid);

/** What the shulker box holds that was tapped last. */
struct Tapped {
  std::string title; // the name the player gave it, with the game's colour codes; empty: none
  std::vector<ContainedItem> items;
  std::chrono::steady_clock::time_point at;
};
/** The one after the ones already taken; nullopt: none new. Any thread. */
std::optional<Tapped> takeTapped();

/**
 * Whether the code a call returns to goes on to name the popup with the tip of a tapped item (adrp and add of its
 * string's address, before the function ends). Once installed; tools/realcheck counts them.
 */
bool putsUpTip(const ReadableMap &map, std::uintptr_t after);

/** Lists written so far, and the ones among them drawn as a grid. */
int written();
int grids();

} // namespace lamium::game::shulkertip
