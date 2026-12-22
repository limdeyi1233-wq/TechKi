#include "game/InputAssist.h"

#include <algorithm>
#include <cmath>
#include <thread>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <optional>
#include <vector>

#include <pl/memory/Hook.hpp>

#include "game/BlockReader.h"
#include "game/CameraProbe.h"
#include "game/GameModule.h"
#include "game/LibFile.h"
#include "game/Memory.h"
#include "game/ServerBridge.h"

namespace lamium::game::input {

namespace {

using Clock = std::chrono::steady_clock;

// InputHandler::tick(this, ClientInstance&, client, context, bool): its first 9 instructions (saving registers)
// are the same in 1.26.45 / 1.26.52 / 1.26.66; the next ones only differ in register allocation, but among them
// are always `mrs x8, tpidr_el0` and `ldr x19, [x0, #0x278]`. Exactly one function may match.
constexpr std::uint32_t kTickHead[] = {0x6DB923E9, 0xA9017BFD, 0xA9026FFC, 0xA90367FA, 0xA9045FF8,
                                       0xA90557F6, 0xA9064FF4, 0x910043FD, 0xD10703FF};
constexpr std::uint32_t kTickMarks[] = {0xD53BD048, 0xF9413C13};
constexpr std::size_t kTickWindow = 15; // words after the head where the marks must be
// The same function in every supported build (file VAs; matched against 1.26.66 by what it calls). The older and
// newer ones keep its first 8 instructions but move the member it starts with, so the marks above miss them.
struct TickAt {
  GameBuild build;
  std::uintptr_t va;
};
constexpr TickAt kTickAt[] = {
    {GameBuild::V1_21_130, 0x1020a4ec}, {GameBuild::V1_26_21, 0x120fe1fc}, {GameBuild::V1_26_33, 0x12b220f0},
    {GameBuild::V1_26_45, 0x109f2a94},  {GameBuild::V1_26_52, 0x1151354c}, {GameBuild::V1_26_66, 0x11ee2904},
    {GameBuild::V1_26_71, 0x134bdbd4},
};
constexpr std::size_t kTickSameWords = 8; // stp d9, d8 … add x29, sp, #0x10
bool isTick(const std::uint32_t *w) {
  if (std::memcmp(w, kTickHead, sizeof kTickHead) != 0) return false;
  for (const auto m : kTickMarks)
    if (std::find(w + std::size(kTickHead), w + std::size(kTickHead) + kTickWindow, m) ==
        w + std::size(kTickHead) + kTickWindow)
      return false;
  return true;
}

// Two virtual functions of the client (IClientInstance) the game's own use handler asks, read from that handler in
// each build (the lambda registered for "button.build_or_interact"):
// - worldInput: the keys go to the world now, no screen that takes them is over it (the handler's first question);
// - useDelaySet: after using something at the air the game ignores further uses at the air for 200 ms; this sets until
//   when. str x1, [x0, #off]; ret, with its getter (ldr x0, [x0, #off]; ret) in the slot before it.
struct ClientSlots {
  GameBuild build;
  std::size_t worldInput, useDelaySet;
};
constexpr ClientSlots kClientSlots[] = {
    {GameBuild::V1_21_130, 160, 382}, {GameBuild::V1_26_21, 159, 381}, {GameBuild::V1_26_33, 159, 380},
    {GameBuild::V1_26_45, 157, 378},  {GameBuild::V1_26_52, 158, 379}, {GameBuild::V1_26_66, 156, 375},
    {GameBuild::V1_26_71, 133, 337},
};
constexpr std::uint32_t kGet64 = 0xF9400000, kSet64 = 0xF9000001, kImm12 = 0xFFFu << 10, kRetWord = 0xD65F03C0;
/**
 * worldInput's code, near its start in every supported build: if (!client->isX()) return false; the top scene =
 * client->topScene(); (then its answer). Anything else in that slot is not called.
 */
bool asksTopScene(const std::uint32_t *w) {
  for (int i = 0; i < 16; i++, w++)
    if (w[0] == 0xF9400008 && (w[1] & ~kImm12) == 0xF9400108 && w[2] == 0xD63F0100 && // ldr x8, [x0]; …; blr x8
        (w[3] & 0xFFF8001F) == 0x36000000 && w[4] == 0xF9400268 && w[5] == 0xAA1303E0 && // tbz w0, #0; x0 = the client
        (w[6] & ~kImm12) == 0xF9400109 && w[7] == 0x910003E8 && w[8] == 0xD63F0120) // …; mov x8, sp; blr x9
      return true;
  return false;
}

// InputHandler: std::multimap<std::uint32_t, ButtonHandler> of the "down" handlers at +0x18 and of the "up" ones at
// +0x30, keyed by the FNV-1a hash of the button name. A libc++ tree: begin node, then the end node (its left child
// is the root), then the size. Node: left, right, parent, colour, key at +0x20, ButtonHandler at +0x30:
// { bool suspendable; std::function<void(FocusImpact, IClientInstance&)> at +0x40, its target pointer at +0x60 }.
constexpr std::size_t kDownMap = 0x18, kUpMap = 0x30;
constexpr std::size_t kNodeKey = 0x20, kNodeFunc = 0x60;
constexpr std::size_t kFuncCallSlot = 6; // std::__function::__base: operator() after the two destructors and the
                                         // __clone / destroy pairs

// PlayerMovement::calculateMoveVector(MoveInputState const&, bool flying, ActorDataFlagComponent const&,
// bool inWater, SneakingComponent const*) -> Vec2 (strafe, left positive; forward): its first 16 instructions.
constexpr std::uint32_t kMoveCode[] = {0x6DBB23E9, 0xA9017BFD, 0xF90013F7, 0xA90357F6, 0xA9044FF4, 0x910043FD,
                                       0x2D408400, 0xAA0403F3, 0x2A0303F4, 0xAA0203F5, 0x2A0103F6, 0x1E202008,
                                       0x54000061, 0x1E202028, 0x54000340, 0x1E200802};
// The same function in 1.21.130 / 1.26.21 / 1.26.33, compiled without a stack frame: its first 21 instructions, up to
// and including the read of the button flags (ldr w8, [x0]). Same arguments, same state, same result.
constexpr std::uint32_t kMoveLeafCode[] = {0xFC404000, 0x2F00E401, 0x5E0C0402, 0x1E202048, 0x1E210400, 0x540002A0,
                                           0x2E20DC01, 0x1E2E1002, 0x7E30D821, 0x1E222020, 0x540009CD, 0x1E21C021,
                                           0x5296E2E8, 0x72A71A28, 0x1E270103, 0x0E040422, 0x1E232020, 0x2E22FC00,
                                           0x2F00E402, 0x1E60BC40, 0xB9400008};
// MoveInputState: the button flags first (bits 9-16 the eight move directions), then the analog move vector.
constexpr std::uint32_t kDirectionBits = 0x1FE00;
struct Vec2 {
  float x, y;
};
using MoveFn = Vec2 (*)(const void *state, bool flying, const void *flags, bool inWater, const void *sneaking);

static_assert(std::size(kMoveCode) <= std::size(kTickHead) + kTickWindow &&
              std::size(kMoveLeafCode) <= std::size(kTickHead) + kTickWindow); // the scan stops that far from the end

using TickFn = void (*)(void *self, void *clientInstance, void *client, void *context, std::uint32_t multi);
using CallFn = void (*)(void *func, std::uint8_t *focus, void *client);

constexpr std::uint32_t fnv1a(const char *s) {
  std::uint32_t h = 0x811C9DC5u;
  for (; *s; s++) h = (h ^ std::uint8_t(*s)) * 0x01000193u;
  return h;
}
constexpr std::uint32_t kSprint = fnv1a("button.sprint"), kSneak = fnv1a("button.sneak"),
                        kAttack = fnv1a("button.destroy_or_attack"), kUse = fnv1a("button.build_or_interact");

std::mutex gMutex; // gStatus, gInstallDone
bool gInstallDone = false;
int gInstallTries = 0;
std::string gStatus = "自动按键：等待游戏加载";
void *gOriginal = nullptr, *gMoveOriginal = nullptr;
std::atomic_bool gMoveHooked{false};
std::atomic_bool gMoveSeen{false}; // the game did come through the hook, on the client's thread
std::atomic_bool gSneakGuard{false}; // the edge guard holds sneak instead
const ClientSlots *gClientSlots = nullptr; // this build's
std::atomic<World> gWorld{World::Unknown};
std::atomic<std::thread::id> gClientThread{};
std::atomic<float> gMargin{0.15f};
std::atomic<std::uint64_t> gGuarded{0};
std::uintptr_t gCodeLo = 0, gCodeHi = 0;

std::atomic_bool gWantSprint{false}, gWantSneak{false}, gWantAttack{false}, gHoldAttack{false}, gWantUse{false};
std::atomic_int gUseTicks{4};
std::atomic_int gAttackTicks{10};
std::atomic<TapPoll> gTapPoll{nullptr};
std::atomic_bool gTapsUsable{false};

// Game thread only.
struct State {
  void *self = nullptr;          // the InputHandler we press on
  Clock::time_point selfSeen{};  // its last tick
  bool checked = false;          // its handler maps look right
  bool usable = false;
  int counts[4]{};               // handlers found: sprint, sneak, attack, use
  bool sprintDown = false, sneakDown = false, attackDown = false, holdAttackDown = false, useDown = false;
  bool tapDown = false; // a use tap asked for by setTapPoll's function
  Clock::time_point nextUse{};
  Clock::time_point sprintAt{}, nextAttack{};
  std::uint64_t lastCamFrame = 0;
  Clock::time_point camChanged{};
  std::uint64_t clicks = 0;
  void *client = nullptr;         // the IClientInstance of the last tick
  std::uintptr_t clientVt = 0;    // whose slots were looked at
  std::size_t useDelayOff = 0;    // where the client keeps the use delay; 0: not found
  std::uintptr_t worldInput = 0;  // the function; 0: not found
  double guardWait = 0;           // seconds the edge guard was wanted without the move hook being reached
  Clock::time_point lastTick{};
} gState;

bool readable(std::uintptr_t p) { return p >= 0x10000 && (p & 7) == 0; }

/** The handlers registered for `key` in the map at self + mapOff, in order. */
std::vector<std::uintptr_t> handlers(void *self, std::size_t mapOff, std::uint32_t key) {
  std::vector<std::uintptr_t> out;
  const auto end = reinterpret_cast<std::uintptr_t>(self) + mapOff + 8;
  auto node = *reinterpret_cast<const std::uintptr_t *>(end);
  std::uintptr_t found = end;
  for (int depth = 0; node && depth < 64; depth++) { // lower bound
    if (!readable(node)) return out;
    if (*reinterpret_cast<const std::uint32_t *>(node + kNodeKey) < key) {
      node = *reinterpret_cast<const std::uintptr_t *>(node + 8);
    } else {
      found = node;
      node = *reinterpret_cast<const std::uintptr_t *>(node);
    }
  }
  for (int n = 0; found != end && n < 16; n++) {
    if (*reinterpret_cast<const std::uint32_t *>(found + kNodeKey) != key) break;
    out.push_back(found);
    // In-order successor.
    if (auto right = *reinterpret_cast<const std::uintptr_t *>(found + 8)) {
      while (auto left = *reinterpret_cast<const std::uintptr_t *>(right)) right = left;
      found = right;
    } else {
      auto child = found;
      found = *reinterpret_cast<const std::uintptr_t *>(child + 0x10);
      while (found != end && *reinterpret_cast<const std::uintptr_t *>(found) != child) {
        child = found;
        found = *reinterpret_cast<const std::uintptr_t *>(child + 0x10);
      }
    }
  }
  return out;
}

/** Calls the game's handlers for the button, as a press (down) or a release. */
void press(void *self, void *client, std::uint32_t key, bool down, std::uint8_t focus) {
  for (const auto node : handlers(self, down ? kDownMap : kUpMap, key)) {
    const auto func = *reinterpret_cast<const std::uintptr_t *>(node + kNodeFunc);
    if (!func || !readable(func)) continue;
    const auto vtable = *reinterpret_cast<const std::uintptr_t *>(func);
    if (!readable(vtable)) continue;
    const auto call = *reinterpret_cast<const std::uintptr_t *>(vtable + 8 * kFuncCallSlot);
    if (call < gCodeLo || call >= gCodeHi) continue;
    std::uint8_t f = focus;
    reinterpret_cast<CallFn>(call)(reinterpret_cast<void *>(func), &f, client);
  }
}

/** Once per InputHandler: its maps hold the buttons we press (the layout is as expected). */
void check(void *self) {
  gState.checked = true;
  ReadableMap map;
  map.load();
  const auto base = reinterpret_cast<std::uintptr_t>(self);
  if (!map.readable(untag(base), 0x48)) return;
  const auto downSize = *reinterpret_cast<const std::uint64_t *>(base + kDownMap + 0x10);
  const auto upSize = *reinterpret_cast<const std::uint64_t *>(base + kUpMap + 0x10);
  if (downSize < 10 || downSize > 5000 || upSize > 5000) return;
  const std::uint32_t keys[4] = {kSprint, kSneak, kAttack, kUse};
  for (int i = 0; i < 4; i++) {
    for (const auto node : handlers(self, kDownMap, keys[i])) {
      if (!map.readable(untag(node), kNodeFunc + 8)) return;
      const auto func = *reinterpret_cast<const std::uintptr_t *>(node + kNodeFunc);
      if (func && !map.readable(untag(func), 8)) return;
      gState.counts[i]++;
    }
  }
  gState.usable = gState.counts[0] + gState.counts[1] + gState.counts[2] > 0;
}

/** The client's functions above: once per vtable, checked by their code. */
void lookAtClient(void *client) {
  auto &st = gState;
  st.client = client;
  const auto vt = *reinterpret_cast<const std::uintptr_t *>(client);
  if (vt == st.clientVt) return;
  st.clientVt = vt;
  st.useDelayOff = 0;
  st.worldInput = 0;
  if (!gClientSlots || !readable(vt)) return;
  const auto code = [&](std::size_t slot) -> std::uintptr_t {
    const auto fn = reinterpret_cast<const std::uintptr_t *>(vt)[slot];
    return fn >= gCodeLo && fn + 8 <= gCodeHi && (fn & 3) == 0 ? fn : 0;
  };
  if (const auto fn = code(gClientSlots->worldInput);
      fn && fn + 128 <= gCodeHi && asksTopScene(reinterpret_cast<const std::uint32_t *>(fn)))
    st.worldInput = fn;
  const auto get = code(gClientSlots->useDelaySet - 1), set = code(gClientSlots->useDelaySet);
  if (!get || !set) return;
  const auto *g = reinterpret_cast<const std::uint32_t *>(get), *s = reinterpret_cast<const std::uint32_t *>(set);
  if ((g[0] & ~kImm12) == kGet64 && g[1] == kRetWord && (s[0] & ~kImm12) == kSet64 && s[1] == kRetWord &&
      (g[0] & kImm12) == (s[0] & kImm12))
    st.useDelayOff = std::size_t((g[0] & kImm12) >> 10) * 8;
}

/** Lets the next use at the air through at once. */
void clearUseDelay() {
  if (gState.client && gState.useDelayOff)
    *reinterpret_cast<std::int64_t *>(reinterpret_cast<std::uintptr_t>(gState.client) + gState.useDelayOff) = 0;
}

void afterTick(void *self, void *client) {
  auto &st = gState;
  const auto now = Clock::now();
  if (self != st.self) {
    if (st.self && now - st.selfSeen < std::chrono::seconds(1)) return; // another one: keep the first
    st = State{};
    st.self = self;
  }
  st.selfSeen = now;
  lookAtClient(client);
  if (!st.checked) {
    check(self);
    std::lock_guard lock(gMutex);
    char buf[200];
    std::snprintf(buf, sizeof(buf),
                  st.usable ? "自动按键：可用（疾跑 %d 潜行 %d 攻击 %d 使用 %d）%s"
                            : "自动按键：按钮表不对（%d %d %d %d），不可用%s",
                  st.counts[0], st.counts[1], st.counts[2], st.counts[3],
                  st.useDelayOff ? "" : "  对着空中每 0.2 秒只能放一次");
    gStatus = buf;
  }

  // Only while the world is drawn: menus and loading screens pause everything.
  const auto cam = latestCamera();
  if (cam.frame != st.lastCamFrame) {
    st.lastCamFrame = cam.frame;
    st.camChanged = now;
  }
  const bool live = cam.valid && now - st.camChanged < std::chrono::milliseconds(300);
  // Asked only in a drawn world: the client's screens are certainly there then.
  gWorld = !live || !st.worldInput ? World::Unknown
           : reinterpret_cast<bool (*)(void *)>(st.worldInput)(client) ? World::Playing
                                                                       : World::Screen;

  gTapsUsable = st.usable && st.counts[3] > 0;
  if (!st.usable) return;

  const bool sprint = live && gWantSprint.load();
  if (sprint && (!st.sprintDown || now - st.sprintAt > std::chrono::seconds(1))) {
    press(self, client, kSprint, true, 0); // again now and then: the game lets go of every button at times
    st.sprintDown = true;
    st.sprintAt = now;
  } else if (!sprint && st.sprintDown) {
    press(self, client, kSprint, false, 0);
    st.sprintDown = false;
  }

  // The edge guard changes the move vector (moveDetour). Where that function was not found, or the game does not
  // come through it (two seconds of play), it holds sneak at the edge instead.
  const double dt = std::chrono::duration<double>(now - st.lastTick).count();
  st.lastTick = now;
  if (live && gWantSneak.load() && gMoveHooked && !gMoveSeen) st.guardWait += std::min(dt, 0.1);
  gSneakGuard = !gMoveHooked || (!gMoveSeen && st.guardWait > 2);
  const bool sneak = live && gWantSneak.load() && gSneakGuard && edgeState() == 1;
  if (sneak != st.sneakDown) {
    press(self, client, kSneak, sneak, 0);
    st.sneakDown = sneak;
  }

  // Held buttons: pressed once and kept down (pressing again would start the block over), let go in menus.
  const bool holdAttack = live && gHoldAttack.load() && !gWantAttack.load();
  if (holdAttack != st.holdAttackDown) {
    press(self, client, kAttack, holdAttack, 2);
    st.holdAttackDown = holdAttack;
  }
  if (st.useDown) { // auto use: a right click is a press and, the next frame, a release
    press(self, client, kUse, false, 2);
    st.useDown = false;
  } else if (live && gWantUse.load() && now >= st.nextUse) {
    press(self, client, kUse, true, 2);
    st.useDown = true;
    st.nextUse = now + std::chrono::milliseconds(50 * std::clamp(gUseTicks.load(), 1, 1200));
  }

  // Taps asked for (Easy Place: the printer, an item just put in the hand): a press, then a release next frame.
  if (st.tapDown) {
    press(self, client, kUse, false, 2);
    st.tapDown = false;
  } else if (!st.useDown && st.counts[3] > 0) {
    const auto poll = gTapPoll.load(std::memory_order_relaxed);
    if (poll && poll(live)) {
      clearUseDelay(); // aimed at the air the game would ignore it for 200 ms after the last one
      press(self, client, kUse, true, 2);
      clearUseDelay(); // and not in the way of the player's own finger either
      st.tapDown = true;
    }
  }

  if (st.attackDown) { // a click is a press and, the next frame, a release
    press(self, client, kAttack, false, 2);
    st.attackDown = false;
  } else if (live && gWantAttack.load() && now >= st.nextAttack) {
    press(self, client, kAttack, true, 2);
    st.attackDown = true;
    st.clicks++;
    st.nextAttack = now + std::chrono::milliseconds(50 * std::clamp(gAttackTicks.load(), 1, 1200));
  }
}

// ---- edge guard: the move vector itself keeps the player on the block, no sneaking ----

constexpr double kHalf = 0.3, kFriction = 0.546; // body half width; ground speed kept per tick
struct Guard {
  SupportGrid grid;
  double x = 0, z = 0, feet = 0, margin = 0.15;
  /** Ground within a 0.6 step under the body moved by (dx, dz), kept `margin` inside its sides. */
  [[nodiscard]] bool supported(double dx, double dz, double m) const {
    const double x0 = x - kHalf + m + dx, x1 = x + kHalf - m + dx, z0 = z - kHalf + m + dz, z1 = z + kHalf - m + dz;
    const bool lowStep = feet - grid.ly <= 0.6; // the block under the layer is within a step
    for (int cx = int(std::floor(x0)); cx <= int(std::floor(x1 - 1e-9)); cx++)
      for (int cz = int(std::floor(z0)); cz <= int(std::floor(z1 - 1e-9)); cz++) {
        const int c = grid.at(cx, cz);
        if (c < 0 || (c & 1) || (lowStep && (c & 2))) return true; // outside the grid: not known, let it go
      }
    return false;
  }
  [[nodiscard]] bool clear(double dx, double dz) const {
    const int steps = std::max(1, int(std::ceil(std::max(std::abs(dx), std::abs(dz)) / 0.1)));
    for (int i = 1; i <= steps; i++)
      if (!supported(dx * i / steps, dz * i / steps, margin)) return false;
    return true;
  }
};

/**
 * The input (world x, z) cut down so that the player, sliding to a stop afterwards, stays on the ground: per
 * axis the largest share of the input that does, or a brake against the current velocity when even stopping
 * the input would slide off.
 */
std::pair<double, double> guardInput(const Guard &g, double x, double z, double vx, double vz, double accel) {
  const double slide = 1 / (1 - kFriction);
  const auto axis = [&](double in, double v, bool alongX) {
    const auto reaches = [&](double i) {
      const double d = (v * kFriction + i * accel) * slide;
      return alongX ? g.clear(d, 0) : g.clear(0, d);
    };
    if (reaches(in)) return in;
    const auto best = [&](double good, double bad) { // the furthest from `good` toward `bad` that still reaches
      for (int i = 0; i < 10; i++) {
        const double mid = (good + bad) / 2;
        (reaches(mid) ? good : bad) = mid;
      }
      return good;
    };
    if (reaches(0)) return in == 0 ? 0.0 : best(0, in);
    if (v == 0) return 0.0;
    const double brake = v > 0 ? -1.0 : 1.0;
    return reaches(brake) ? best(brake, 0) : brake;
  };
  double gx = axis(x, vx, true), gz = axis(z, vz, false);
  if (gx != 0 && gz != 0 && !g.clear((vx * kFriction + gx * accel) * slide, (vz * kFriction + gz * accel) * slide)) {
    gx = axis(0, vx, true);
    gz = axis(0, vz, false);
  }
  const double len = std::hypot(gx, gz);
  if (len > 1) gx /= len, gz /= len;
  return {gx, gz};
}

struct Motion { // the player's speed, from the camera between ticks (client thread)
  double x = 0, z = 0, vx = 0, vz = 0;
  Clock::time_point at{};
} gMotion;

Vec2 moveDetour(const void *state, bool flying, const void *flags, bool inWater, const void *sneaking) {
  const Vec2 out = reinterpret_cast<MoveFn>(gMoveOriginal)(state, flying, flags, inWater, sneaking);
  if (!gWantSneak.load(std::memory_order_relaxed) ||
      std::this_thread::get_id() != gClientThread.load(std::memory_order_relaxed))
    return out;
  gMoveSeen.store(true, std::memory_order_relaxed);
  if (flying || inWater || !state) return out;
  const auto cam = latestCamera();
  if (!cam.valid) return out;
  const auto now = Clock::now();
  auto &m = gMotion;
  const double dt = std::chrono::duration<double>(now - m.at).count();
  if (dt > 0.3) {
    m = {cam.position[0], cam.position[2], 0, 0, now};
  } else if (dt >= 0.04) { // per tick (20 a second)
    m.vx = (cam.position[0] - m.x) / dt * 0.05;
    m.vz = (cam.position[2] - m.z) / dt * 0.05;
    m.x = cam.position[0], m.z = cam.position[2], m.at = now;
  }
  Guard g;
  g.grid = supportGrid();
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
  if (!g.grid.valid || ms - g.grid.atMs > 200) return out; // not standing on the ground (or not read)
  g.x = cam.position[0], g.z = cam.position[2], g.feet = double(cam.position[1]) - 1.62;
  g.margin = gMargin.load();
  if (g.feet - g.grid.ly > 1.05 || !g.supported(0, 0, g.margin)) return out; // in the air, or already past the edge
  // Input to world: yaw from the camera, facing +z at 0 and turning toward -x.
  const double fl = std::hypot(double(cam.forward[0]), double(cam.forward[2]));
  if (fl < 1e-6) return out;
  const double c = cam.forward[2] / fl, s = -cam.forward[0] / fl;
  const double wx = out.x * c - out.y * s, wz = out.x * s + out.y * c;
  const double speed = std::hypot(m.vx, m.vz);
  const auto [gx, gz] = guardInput(g, wx, wz, m.vx, m.vz, speed > 0.2 ? 0.18 : 0.14);
  if (std::abs(gx - wx) < 1e-6 && std::abs(gz - wz) < 1e-6) return out;
  const Vec2 guarded{float(gx * c + gz * s), float(-gx * s + gz * c)};
  // What is sent to the server is the input state, not this vector: keep the state to the guarded vector, as an
  // analog input without direction keys (sneaking scales it again).
  auto *st = const_cast<std::uint8_t *>(static_cast<const std::uint8_t *>(state));
  std::uint32_t bits;
  std::memcpy(&bits, st, 4);
  Vec2 analog;
  std::memcpy(&analog, st + 4, sizeof(analog));
  double raw = std::hypot(double(analog.x), double(analog.y));
  raw = raw > 1e-6 ? std::min(raw, 1.0) : ((bits & kDirectionBits) ? 1.0 : 0.0);
  const double outLen = std::hypot(double(out.x), double(out.y));
  const double scale = raw > 0 && outLen > 1e-6 ? outLen / raw : 1.0;
  bits &= ~kDirectionBits;
  std::memcpy(st, &bits, 4);
  const Vec2 sent{float(guarded.x / scale), float(guarded.y / scale)};
  std::memcpy(st + 4, &sent, sizeof(sent));
  gGuarded.fetch_add(1, std::memory_order_relaxed);
  return guarded;
}

void tickDetour(void *self, void *clientInstance, void *client, void *context, std::uint32_t multi) {
  gClientThread.store(std::this_thread::get_id(), std::memory_order_relaxed);
  reinterpret_cast<TickFn>(gOriginal)(self, clientInstance, client, context, multi);
  if (self && client) afterTick(self, client);
}

} // namespace

bool install(std::string &status) {
  std::lock_guard lock(gMutex);
  if (gInstallDone) {
    status = gStatus;
    return true;
  }
  const auto giveUp = [&](const char *why) {
    gInstallDone = true;
    gStatus = std::string("自动按键：") + why;
    status = gStatus;
    return true;
  };
  auto mod = GameModule::find();
  if (!mod) {
    if (++gInstallTries > 30) return giveUp("没找到游戏库");
    status = gStatus;
    return false;
  }
  // Every version by its own table and its own form of the move function; none is tried on another version.
  const GameBuild build = gameBuild();
  const bool leafMove = build == GameBuild::V1_21_130 || build == GameBuild::V1_26_21 || build == GameBuild::V1_26_33;
  const std::uint32_t *moveCode = leafMove ? kMoveLeafCode : kMoveCode;
  const std::size_t moveBytes = leafMove ? sizeof(kMoveLeafCode) : sizeof(kMoveCode);
  std::vector<std::uintptr_t> hits, moveHits;
  for (const auto &seg : mod->segments()) {
    if (!seg.exec || seg.size < (std::size(kTickHead) + kTickWindow) * 4) continue;
    gCodeLo = gCodeLo ? std::min(gCodeLo, seg.start) : seg.start;
    gCodeHi = std::max(gCodeHi, seg.start + seg.size);
    const auto *w = reinterpret_cast<const std::uint32_t *>(seg.start);
    const std::size_t n = seg.size / 4 - std::size(kTickHead) - kTickWindow;
    for (std::size_t i = 0; i < n; i++) {
      if (w[i] == kTickHead[0] && hits.size() < 2 && isTick(w + i))
        hits.push_back(seg.start + i * 4);
      if (w[i] == moveCode[0] && moveHits.size() < 2 && std::memcmp(w + i, moveCode, moveBytes) == 0)
        moveHits.push_back(seg.start + i * 4);
    }
  }
  // Known builds: the listed address, if its first instructions are the expected ones.
  for (const auto &c : kClientSlots)
    if (c.build == build) gClientSlots = &c;
  for (const auto &t : kTickAt) {
    if (t.build != build) continue;
    const std::uintptr_t fn = mod->base() + t.va;
    if (mod->isCode(fn) && std::memcmp(reinterpret_cast<const void *>(fn), kTickHead, kTickSameWords * 4) == 0)
      hits.assign(1, fn);
  }
  if (hits.size() != 1) return giveUp(hits.empty() ? "这个游戏版本里没找到输入处理函数" : "输入处理函数不唯一");
  if (pl::memory::hook(reinterpret_cast<void *>(hits[0]), reinterpret_cast<void *>(&tickDetour), &gOriginal) != 0)
    return giveUp("挂钩失败");
  gMoveHooked = moveHits.size() == 1 &&
                pl::memory::hook(reinterpret_cast<void *>(moveHits[0]), reinterpret_cast<void *>(&moveDetour),
                                 &gMoveOriginal) == 0;
  gInstallDone = true;
  gStatus = "自动按键：已挂钩，等待输入";
  status = gStatus;
  return true;
}

void setSprint(bool on) { gWantSprint = on; }
void setHoldAttack(bool on) { gHoldAttack = on; }

void setUse(bool on, int intervalTicks) {
  gWantUse = on;
  gUseTicks = intervalTicks;
}

void setEdgeGuard(bool on, float margin) {
  gWantSneak = on;
  gMargin = margin;
}

std::uint64_t edgeGuarded() { return gGuarded.load(); }
void setAttack(bool on, int intervalTicks) {
  gWantAttack = on;
  gAttackTicks = intervalTicks;
}

std::string status() {
  std::lock_guard lock(gMutex);
  if (!gWantSneak.load()) return gStatus;
  return gStatus + (gSneakGuard.load()  ? "  防掉边：用潜行"
                    : !gMoveSeen.load() ? "  防掉边：改移动（等你走动）"
                                        : "  防掉边：改移动");
}

World world() { return gWorld.load(std::memory_order_relaxed); }

void letUseThrough() {
  if (std::this_thread::get_id() == gClientThread.load(std::memory_order_relaxed)) clearUseDelay();
}

void setTapPoll(TapPoll poll) { gTapPoll = poll; }

bool tapsReady() {
  std::lock_guard lock(gMutex);
  return gTapsUsable.load();
}

} // namespace lamium::game::input
