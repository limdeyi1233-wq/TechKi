// Presses the game's own buttons for the player: keeps sprint held, taps use, clicks attack on a timer, and keeps the
// player from walking off block edges (edge guard). Hooks InputHandler::tick (found by its code) and, after the game
// has handled the frame's input, calls the handlers the game registered for "button.sprint",
// "button.build_or_interact" and "button.destroy_or_attack", the same way a key or the touch buttons do. Works on
// servers too: it is the client's input.
#pragma once

#include <cstdint>
#include <string>

namespace lamium::game::input {

/** Worker thread, repeatedly until it returns true (hooked, or given up: see status). */
bool install(std::string &status);

/** What to press. Paused while the world is not being drawn (menus, loading). */
void setSprint(bool on);
/**
 * Edge guard: stops the player at block edges. Cuts the move input (PlayerMovement::calculateMoveVector) so the
 * player, sliding to a stop, stays on the ground, `margin` blocks inside it, standing upright; where that function
 * is not found, or the game does not come through it, holds sneak at edges instead.
 */
void setEdgeGuard(bool on, float margin);
/** Ticks the move input was cut so far. */
std::uint64_t edgeGuarded();
void setAttack(bool on, int intervalTicks); // a click every interval (20 ticks = 1 second)
/** Keeps attack (the left button) held down, as if the button stayed pressed. */
void setHoldAttack(bool on);
/** Auto use: a right click (use / place / interact) every interval (20 ticks = 1 second). */
void setUse(bool on, int intervalTicks);

/**
 * Called on the game's client thread every input tick (live: the world is being drawn): returning true presses use
 * once (a tap: press now, release next tick), as a finger would. Easy Place places through these.
 */
using TapPoll = bool (*)(bool live);
void setTapPoll(TapPoll poll);
/** Hooked and the use button's handlers found: taps work. */
bool tapsReady();

/**
 * Aimed at the air, the game ignores uses for 200 ms after the last one. Called from inside such a use (client
 * thread), this lets the next one through at once. Nothing where the build does not have the field.
 */
void letUseThrough();

/** What the game's keys do right now, as its own use handler asks; written every input tick while a world is drawn. */
enum class World {
  Unknown, // no world drawn (title screen, loading), or this build's function is not known
  Playing, // they move and build
  Screen,  // a screen over the world takes them (a chest, the inventory, chat, the pause menu…)
};
World world();

/** Client thread, while the keys go to the world: the player they move. Null at other times and on other threads. */
void *player();
/**
 * There: presses the key of a hotbar slot (0-8), as a keyboard does; the game takes the slot and tells the server. False: it
 * cannot be pressed.
 */
bool pressSlot(int slot);

/** One line for the overlay. */
std::string status();
/** Why keys cannot be pressed for the player in this game; empty when they can, or when it is not known yet. */
std::string problem();

} // namespace lamium::game::input
