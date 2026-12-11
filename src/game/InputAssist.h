// Presses the game's own buttons for the player: keeps sprint held, holds sneak at block edges (edge guard) and
// clicks attack on a timer. Hooks InputHandler::tick (found by its code) and, after the game has handled the
// frame's input, calls the handlers the game registered for "button.sprint", "button.sneak" and
// "button.destroy_or_attack", the same way a key or the touch buttons do. Works on servers too: it is the
// client's input.
#pragma once

#include <string>

namespace lamium::game::input {

/** Worker thread, repeatedly until it returns true (hooked, or given up: see status). */
bool install(std::string &status);

/** What to press. Paused while the world is not being drawn (menus, loading). */
void setSprint(bool on);
/**
 * Edge guard: stops the player at block edges. Cuts the move input (PlayerMovement::calculateMoveVector) so the
 * player, sliding to a stop, stays on the ground, `margin` blocks inside it; where that function is not found,
 * holds sneak at edges instead.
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

/** Holds sneak down while on (Easy Place: a block put against a furnace, chest… as if sneaking). */
void setForceSneak(bool on);
/** The local player's sneak input or sneaking flag at the last move update: 1 sneaking, 0 not, -1 unknown. */
int sneaking();
/** Sneak can be pressed and read back. */
bool sneakReady();

/** One line for the overlay. */
std::string status();

} // namespace lamium::game::input
