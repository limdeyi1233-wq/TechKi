// Which of the players of a hosted world is the one who plays on this device. Every ServerPlayer ticks through the same
// function: the host, friends who joined, and the bots of the 假人 module. While the host is between dimensions only the
// others tick, and must not be taken for them. No game code here, so that it can be tested (tests/Tests.cpp).
#pragma once

#include <chrono>

namespace lamium::game {

class OwnPlayer {
public:
  using Clock = std::chrono::steady_clock;

  /** The one, as far as is known; nullptr before anyone has ticked. */
  [[nodiscard]] const void *player() const { return mPlayer; }

  /**
   * Player p ticks, away blocks from where this device's player stands (negative: that is not known now). True when p
   * is the one. hosts: the game has it marked as the one who opened this world, which settles it. Should no player ever
   * be marked: the first to tick in a world is, until it is gone for two seconds and another stands where this
   * device's player does, or another has been clearly nearer to there for a while.
   */
  bool tick(const void *p, float away, Clock::time_point now, bool hosts = false) {
    if (hosts) {
      mMarked = true;
      return take(p, away, now);
    }
    if (mMarked) return false;
    if (p == mPlayer) {
      mLast = now;
      mAway = away;
      return true;
    }
    if (!mPlayer) return take(p, away, now);
    const auto gone = now - mLast;
    if (gone >= std::chrono::seconds(2)) {
      // Not known where this device's player is: it loads a world, or is on the way to a dimension. It will be seen.
      if (away < 0 ? gone >= std::chrono::seconds(60) : away <= kThere) return take(p, away, now);
      return false;
    }
    if (away < 0 || mAway < 0 || away > kThere || away + kNearer > mAway) {
      if (p == mOther) mOther = nullptr;
      return false;
    }
    if (p != mOther) {
      mOther = p;
      mOtherSince = now;
    }
    return now - mOtherSince >= std::chrono::seconds(3) && take(p, away, now);
  }

private:
  // The server has a player a little ahead of or behind what the device shows: blocks.
  static constexpr float kThere = 8, kNearer = 3;

  bool take(const void *p, float away, Clock::time_point now) {
    mPlayer = p;
    mAway = away;
    mLast = now;
    mOther = nullptr;
    return true;
  }

  bool mMarked = false; // the game marks the one who hosts
  const void *mPlayer = nullptr;
  float mAway = -1;
  Clock::time_point mLast{};
  const void *mOther = nullptr; // nearer than mPlayer since then
  Clock::time_point mOtherSince{};
};

} // namespace lamium::game
