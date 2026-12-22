#include "game/GameScreen.h"

#include <dlfcn.h>

#include <atomic>
#include <chrono>
#include <cstdint>

#include "game/CameraProbe.h"
#include "game/InputAssist.h"

namespace lamium::game::screen {

namespace {

// JNI natives: they ignore their JNIEnv and class, and only read the launcher's flags.
using Flag = unsigned char (*)(void *, void *);

struct Natives {
  Flag showingMenu = nullptr, hudOpen = nullptr, pauseOpen = nullptr;
};

const Natives &natives() {
  static const Natives n = [] {
    Natives r;
    void *lib = dlopen("libpreloader.so", RTLD_NOW | RTLD_NOLOAD); // already loaded: TechKi needs it
    const auto find = [&](const char *name) {
      void *p = lib ? dlsym(lib, name) : nullptr;
      return reinterpret_cast<Flag>(p ? p : dlsym(RTLD_DEFAULT, name));
    };
    r.showingMenu = find("Java_org_levimc_launcher_preloader_PreloaderInput_nativeIsShowingMenu");
    r.hudOpen = find("Java_org_levimc_launcher_preloader_PreloaderInput_nativeIsHudScreenOpen");
    r.pauseOpen = find("Java_org_levimc_launcher_preloader_PreloaderInput_nativeIsPauseMenuOpen");
    return r;
  }();
  return n;
}

std::atomic_bool gSeenHud{false};
std::atomic_bool gHide{true};

bool call(Flag f) { return f && f(nullptr, nullptr) != 0; }

bool hudOpen() {
  const bool open = call(natives().hudOpen);
  if (open && !gSeenHud.load(std::memory_order_relaxed)) gSeenHud = true;
  return open;
}

/** The launcher's hooks work in this game version: they saw the HUD screen at least once. */
bool launcherKnows() {
  hudOpen();
  return gSeenHud.load(std::memory_order_relaxed);
}

// Where they do not (1.21.130), TechKi's own: the world counts as gone once its camera has not moved on for a second (it
// stops on the title screen and while loading), and the game's use handler says whether a screen takes the keys.

/** A world was drawn before and is not now. */
bool worldGone() {
  static std::atomic<std::uint64_t> frame{0};
  static std::atomic<std::int64_t> changedAt{0};
  const auto cam = latestCamera();
  if (!cam.valid) return false; // no world yet
  const std::int64_t now =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  if (frame.exchange(cam.frame) != cam.frame) changedAt = now;
  return now - changedAt.load() > 1000;
}

} // namespace

bool menuInWorld() {
  if (!launcherKnows()) return !worldGone() && input::world() == input::World::Screen;
  return hudOpen() && (call(natives().showingMenu) || call(natives().pauseOpen));
}

bool outOfWorld() { return launcherKnows() ? !hudOpen() : worldGone(); }

void setHideInMenus(bool on) { gHide = on; }

bool hideHud() { return gHide.load(std::memory_order_relaxed) && (menuInWorld() || outOfWorld()); }

bool hideButtons() { return gHide.load(std::memory_order_relaxed) && menuInWorld(); }

std::string status() {
  std::string s = "游戏界面：";
  if (!launcherKnows()) {
    if (!latestCamera().valid) return s + "还没进过世界";
    s += worldGone() ? "世界外" : input::world() == input::World::Screen ? "世界里 开着界面" : "世界里";
    if (!worldGone() && input::world() == input::World::Unknown) s += "（打开界面时认不出来）";
  } else {
    const auto &n = natives();
    s += hudOpen() ? "世界里" : "世界外";
    if (call(n.showingMenu)) s += " 菜单";
    if (call(n.pauseOpen)) s += " 暂停";
  }
  if (!gHide.load()) s += "（不隐藏）";
  return s;
}

} // namespace lamium::game::screen
