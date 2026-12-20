#include "game/NightVision.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>

#include <pl/memory/Hook.hpp>

#include "game/GameModule.h"

namespace lamium::game::nightvision {

namespace {

// BaseLightTextureImageBuilder's virtual functions (Itanium: two destructors first): init, buildImage,
// buildImageSplit, createBaseLightTextureData.
constexpr std::size_t kSlotCreate = 5;
// new BaseLightData: operator new (mov w0, #0x44: 68 bytes), or up to 1.26.33 the game's allocator (mov w1, #0x44;
// #0x40 in 1.21.130 and 1.26.21, which lack the last field: the ones used here are at the same offsets).
constexpr std::uint32_t kMovW0_0x44 = 0x52800880, kMovW1_0x44 = 0x52800881, kMovW1_0x40 = 0x52800801;

// BaseLightData, as createBaseLightTextureData fills it in (the same from 1.21.130 to 1.26.71).
constexpr std::size_t kGamma = 0x10, kDimension = 0x18, kDarken = 0x1c, kPrevDarken = 0x20, kNightActive = 0x24,
                      kNightScale = 0x28, kUnderwater = 0x2c, kUnderwaterScale = 0x30, kDarkness = 0x38,
                      kPrevDarkness = 0x3c;

/**
 * std::unique_ptr<BaseLightData>: not trivially copyable, so it comes back through x8 like the real one does.
 * Holds the pointer only; the caller owns what it points to.
 */
struct LightDataPtr {
  std::uint8_t *p = nullptr;
  LightDataPtr() = default;
  LightDataPtr(const LightDataPtr &o) : p(o.p) {}
  ~LightDataPtr() {} // NOLINT: must not be trivial
};
using CreateFn = LightDataPtr (*)(void *self, void *client, const void *current);

std::atomic<void *> gOrigBase{nullptr}, gOrigNether{nullptr};
std::atomic_bool gOn{false};
std::atomic<float> gStrength{1.0f};
std::atomic<std::uint64_t> gApplied{0};
std::atomic_bool gOddLayout{false};

std::mutex gMutex;
bool gInstallDone = false;
std::string gStatus = "夜视：未启动";

float readF(const std::uint8_t *p, std::size_t off) {
  float f;
  std::memcpy(&f, p + off, 4);
  return f;
}
void writeF(std::uint8_t *p, std::size_t off, float f) { std::memcpy(p + off, &f, 4); }

/** The fields look as expected: flags 0 or 1, the dimension 0..2, the factors 0..1. Else it is left alone. */
bool looksRight(const std::uint8_t *d) {
  std::int32_t dim;
  std::memcpy(&dim, d + kDimension, 4);
  const auto unit = [&](std::size_t off) {
    const float f = readF(d, off);
    return f >= -0.01f && f <= 1.01f;
  };
  return d[kNightActive] <= 1 && d[kUnderwater] <= 1 && dim >= 0 && dim <= 2 && unit(kNightScale) && unit(kDarken) &&
         unit(kGamma) && unit(kDarkness);
}

void apply(std::uint8_t *d) {
  if (!d || !gOn.load(std::memory_order_relaxed)) return;
  if (!looksRight(d)) {
    gOddLayout = true;
    return;
  }
  const float k = gStrength.load(std::memory_order_relaxed);
  d[kNightActive] = 1;
  writeF(d, kNightScale, std::max(readF(d, kNightScale), k));
  if (d[kUnderwater]) writeF(d, kUnderwaterScale, 1.0f);
  if (k >= 0.99f) { // full strength: as the effect at its brightest, without the darkness of a warden or a storm
    writeF(d, kDarken, 0.0f);
    writeF(d, kPrevDarken, 0.0f);
    writeF(d, kDarkness, 0.0f);
    writeF(d, kPrevDarkness, 0.0f);
    if (readF(d, kGamma) < 1.0f) writeF(d, kGamma, 1.0f); // a low Brightness option leaves dark rings otherwise
  }
  gApplied.fetch_add(1, std::memory_order_relaxed);
}

CreateFn original(std::atomic<void *> &slot) {
  void *o;
  // The hook library stores the original right after patching: wait for it in that short window.
  while (!(o = slot.load(std::memory_order_acquire))) std::this_thread::yield();
  return reinterpret_cast<CreateFn>(o);
}

LightDataPtr baseDetour(void *self, void *client, const void *current) {
  LightDataPtr r = original(gOrigBase)(self, client, current);
  apply(r.p);
  return r;
}

LightDataPtr netherDetour(void *self, void *client, const void *current) {
  LightDataPtr r = original(gOrigNether)(self, client, current);
  apply(r.p);
  return r;
}

/** The create function of a class's table, checked to allocate the light data; 0 if not found. */
std::uintptr_t createFunction(const GameModule &mod, std::string_view cls) {
  for (const auto vt : mod.findVtables(cls)) {
    const auto fn = *reinterpret_cast<const std::uintptr_t *>(vt + kSlotCreate * 8);
    if (!mod.isCode(fn)) continue;
    for (int i = 0; i < 16; i++)
      if (const auto w = reinterpret_cast<const std::uint32_t *>(fn)[i];
          w == kMovW0_0x44 || w == kMovW1_0x44 || w == kMovW1_0x40)
        return fn;
  }
  return 0;
}

bool hookAt(std::uintptr_t fn, void *detour, std::atomic<void *> &orig) {
  void *o = nullptr;
  if (pl::memory::hook(reinterpret_cast<void *>(fn), detour, &o) != 0 || !o) return false;
  orig.store(o, std::memory_order_release);
  return true;
}

} // namespace

bool install(std::string &status) {
  std::lock_guard lock(gMutex);
  if (gInstallDone) {
    status = gStatus;
    return true;
  }
  auto mod = GameModule::find();
  if (!mod) {
    status = gStatus = "夜视：等待游戏加载";
    return false;
  }
  gInstallDone = true; // one try: what is found now is what there is
  // Up to 1.26.33 the base class has no table of its own: the overworld's (and the End's) is its create.
  auto base = createFunction(*mod, "BaseLightTextureImageBuilder");
  if (!base) base = createFunction(*mod, "OverworldLightTextureImageBuilder");
  const auto nether = createFunction(*mod, "NetherLightTextureImageBuilder");
  if (!base) {
    status = gStatus = "夜视：游戏里没找到光照函数（游戏版本不支持？）";
    return true;
  }
  if (!hookAt(base, reinterpret_cast<void *>(&baseDetour), gOrigBase)) {
    status = gStatus = "夜视：挂钩失败";
    return true;
  }
  const bool netherOk = nether && nether != base &&
                        hookAt(nether, reinterpret_cast<void *>(&netherDetour), gOrigNether);
  status = gStatus = netherOk ? "夜视：已接上" : "夜视：已接上（下界的没接上）";
  return true;
}

void set(bool on, float strength) {
  gStrength = std::clamp(strength, 0.0f, 1.0f);
  gOn = on;
}

std::string status() {
  std::lock_guard lock(gMutex);
  std::string s = gStatus;
  if (gOddLayout) s += "；光照数据和预期不一样，没改";
  else if (gOn) s += "  已生效 " + std::to_string(gApplied.load()) + " 次";
  return s;
}

} // namespace lamium::game::nightvision
