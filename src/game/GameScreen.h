#pragma once

// Whether the game shows one of its screens over the world (a chest, the inventory, the pause menu…), read from the
// launcher's own hooks (the preloader's PreloaderInput natives, exported for its Java side). TechKi's panels and ghost
// blocks hide meanwhile and come back once the screen is closed. Any thread.

#include <string>

namespace lamium::game::screen {

/** The launcher's hooks work: they saw the game's HUD screen at least once. Until then nothing is hidden. */
bool known();
/** In a world, with one of the game's screens over it. */
bool menuInWorld();
/** Not in a world (title screen, loading), once the hooks were seen working. */
bool outOfWorld();

/** The setting: hide while a game screen is shown. */
void setHideInMenus(bool on);
/** TechKi's HUD and its 3D drawing are hidden now (a game screen, or no world). */
bool hideHud();
/** The floating ball and buttons are hidden now (a game screen over the world). */
bool hideButtons();

/** One line for the debug text. */
std::string status();

} // namespace lamium::game::screen
