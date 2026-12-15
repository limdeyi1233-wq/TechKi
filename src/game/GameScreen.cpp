#include "game/GameScreen.h"

#include <dlfcn.h>

#include <atomic>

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

} // namespace

bool known() {
  hudOpen();
  return gSeenHud.load(std::memory_order_relaxed);
}

bool menuInWorld() {
  if (!hudOpen()) return false;
  return call(natives().showingMenu) || call(natives().pauseOpen);
}

bool outOfWorld() { return !hudOpen() && gSeenHud.load(std::memory_order_relaxed); }

void setHideInMenus(bool on) { gHide = on; }

bool hideHud() { return gHide.load(std::memory_order_relaxed) && (menuInWorld() || outOfWorld()); }

bool hideButtons() { return gHide.load(std::memory_order_relaxed) && menuInWorld(); }

std::string status() {
  const auto &n = natives();
  if (!n.hudOpen || !n.showingMenu) return "游戏界面：启动器没有提供，不隐藏";
  if (!known()) return "游戏界面：还没进过世界";
  std::string s = "游戏界面：";
  s += hudOpen() ? "世界里" : "世界外";
  if (call(n.showingMenu)) s += " 菜单";
  if (call(n.pauseOpen)) s += " 暂停";
  if (!gHide.load()) s += "（不隐藏）";
  return s;
}

} // namespace lamium::game::screen
