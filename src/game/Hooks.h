// What a hook has to mind: it runs on the game's threads, in the middle of the game's own work.
#pragma once

#include <exception>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace lamium::game {

/**
 * The game's own function, asked for in our detour. The hook library fills in `slot` right after it changed the
 * function, and a thread of the game may be in the detour already: wait for it in that short window.
 */
template <class Fn> Fn original(Fn &slot) {
  Fn fn;
  while (!(fn = __atomic_load_n(&slot, __ATOMIC_ACQUIRE))) std::this_thread::yield();
  return fn;
}

/** The first thing that went wrong in a hook and was not told yet (each mod has its own). */
struct HookError {
  std::mutex mutex;
  std::string text;
};
inline HookError gHookError;

inline void hookFailed(const char *where, const char *what) noexcept {
  try {
    std::lock_guard lock(gHookError.mutex);
    if (gHookError.text.empty()) gHookError.text = std::string(where) + "：" + what;
  } catch (...) { // no memory even for that
  }
}

/** For the mod's own thread, which tells the player; empty when all went well. */
inline std::string takeHookError() {
  std::lock_guard lock(gHookError.mutex);
  return std::exchange(gHookError.text, {});
}

/**
 * Runs what we add to a function of the game. An exception that left a hook would close the game (no memory left, for
 * one): this one time is skipped instead. The game's own function goes outside, or it would be skipped too.
 */
template <class F> void guarded(const char *where, F &&ours) noexcept {
  try {
    ours();
  } catch (const std::exception &e) {
    hookFailed(where, e.what());
  } catch (...) {
    hookFailed(where, "?");
  }
}

/** The same for one with a result: `otherwise` when it was cut short. */
template <class R, class F> R guarded(const char *where, R otherwise, F &&ours) noexcept {
  guarded(where, [&] { otherwise = ours(); });
  return otherwise;
}

} // namespace lamium::game
