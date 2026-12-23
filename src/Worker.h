// A mod's background thread, which also ends when the process does. Leaving the game may come down to exit()
// (System.exit) with the mod still on: the globals of the launcher and the game are taken apart then while every thread
// goes on. Ours are left alone (-fno-c++-static-destructors in CMakeLists.txt), and this thread stops first.
// An exception that gets out of the loop ends the thread, not the game.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <thread>
#include <utility>

namespace lamium {

class Worker {
public:
  /** Runs `loop` on a thread of its own, unless one runs already. It has to end soon once running() is false. */
  template <class Loop> void start(Loop loop) {
    if (mRunning.exchange(true)) return;
    mEnded = false;
    mThread = std::thread([this, loop = std::move(loop)] {
      try {
        loop();
      } catch (...) {
      }
      mEnded = true;
    });
  }

  [[nodiscard]] bool running() const { return mRunning; }

  void stop() {
    mRunning = false;
    if (mThread.joinable()) mThread.join();
  }

  /** From an atexit() handler: half a second at most, it may be reading a large file. */
  void stopAtExit() {
    mRunning = false;
    for (int i = 0; i < 50 && !mEnded; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }

private:
  std::atomic_bool mRunning{false}, mEnded{true};
  std::thread mThread;
};

} // namespace lamium
