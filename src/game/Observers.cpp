#include "game/Observers.h"

#include <atomic>
#include <cstring>
#include <mutex>

#include "game/GameData.h"
#include "game/GameModule.h"
#include "game/Hooks.h"
#include "game/ServerBridge.h"
#include "game/VtableSlot.h"

namespace lamium::game::observers {

namespace {

struct BlockPos {
  std::int32_t x, y, z;
};
// ObserverBlock 自己的虚函数（block 是方块的类，每个世界一个；source 是 BlockSource）。
using ChangedFn = void (*)(const void *block, void *source, const BlockPos *pos, const BlockPos *neighbour);
using MovedFn = void (*)(const void *block, void *source, const BlockPos *pos);

// 被活塞推到了的那格往后两格是 setupRedstoneComponent：同一个函数，换了两个参数，只把它接进红石，不亮。
constexpr std::size_t kSetupAfterMoved = 2;

ChangedFn gChanged = nullptr; // 游戏自己的，改虚表之前先填好
MovedFn gMoved = nullptr, gSetup = nullptr;

std::atomic<bool> gQuiet{false};
std::mutex gMutex;
Box gBox; // gMutex
std::atomic<std::uint64_t> gHeld{0};
std::atomic<bool> gReady{false};

bool quietAt(const void *source, const BlockPos &p) {
  if (!gQuiet.load(std::memory_order_relaxed)) return false;
  Box b;
  {
    std::lock_guard lock(gMutex);
    b = gBox;
  }
  return p.x >= b.x1 && p.x <= b.x2 && p.y >= b.y1 && p.y <= b.y2 && p.z >= b.z1 && p.z <= b.z2 &&
         server::inOwnDimension(source);
}

bool hold(const void *source, const BlockPos *pos) {
  if (!guarded("侦测器", false, [&] { return quietAt(source, *pos); })) return false;
  gHeld.fetch_add(1, std::memory_order_relaxed);
  return true;
}

void changedDetour(const void *block, void *source, const BlockPos *pos, const BlockPos *neighbour) {
  if (!hold(source, pos)) original(gChanged)(block, source, pos, neighbour);
}

void movedDetour(const void *block, void *source, const BlockPos *pos) {
  original(hold(source, pos) ? gSetup : gMoved)(block, source, pos);
}

std::uint32_t word(std::uintptr_t a) { return *reinterpret_cast<const std::uint32_t *>(a); }

/** b 跳到哪里；不是 b 时是 0。 */
std::uintptr_t jump(std::uintptr_t pc) {
  const std::uint32_t w = word(pc);
  if ((w & 0xFC000000u) != 0x14000000u) return 0;
  std::int64_t imm = w & 0x3FFFFFFu;
  if (imm & (1 << 25)) imm -= 1 << 26;
  return std::uintptr_t(std::int64_t(pc) + imm * 4);
}

/** 这几格是不是认得的样子（七个版本里都一样）。 */
bool fits(const GameModule &mod, std::uintptr_t changed, std::uintptr_t moved, std::uintptr_t setup) {
  constexpr std::uint32_t kMovW3_0 = 0x2A1F03E3, kMovW3_1 = 0x52800023, kMovW4_0 = 0x2A1F03E4, kMovW4_1 = 0x52800024;
  for (const auto fn : {changed, moved, setup})
    if (!mod.isCode(fn) || !mod.isCode(fn + 0xA0)) return false;
  // 推到了 (…, 0, 1)、接进红石 (…, 1, 0)：带着两个参数跳进同一个函数。
  const auto shared = jump(moved + 8);
  if (word(moved) != kMovW3_0 || word(moved + 4) != kMovW4_1 || word(setup) != kMovW3_1 || word(setup + 4) != kMovW4_0 ||
      !shared || jump(setup + 8) != shared)
    return false;
  // 旁边变了：就在那个函数前面一点，开头先问是不是客户端那边的世界（blr xN；tbnz w0, #0），是就不管。
  if (changed >= shared || shared - changed > 0x2000) return false;
  for (std::uintptr_t a = changed + 4; a < changed + 0xA0; a += 4)
    if ((word(a) & 0xFFF8001Fu) == 0x37000000u && (word(a - 4) & 0xFFFFFC1Fu) == 0xD63F0000u) return true;
  return false;
}

/** 换掉这两格，返回 0 或 errno；原来的函数先记下来。 */
int put(std::uintptr_t vt, const ObserverSlots &slots) {
  const auto at = [&](std::size_t i) { return vt + i * 8; };
  const auto slot = [&](std::size_t i) { return *reinterpret_cast<const std::uintptr_t *>(at(i)); };
  __atomic_store_n(&gSetup, reinterpret_cast<MovedFn>(slot(slots.moved + kSetupAfterMoved)), __ATOMIC_RELEASE);
  __atomic_store_n(&gMoved, reinterpret_cast<MovedFn>(slot(slots.moved)), __ATOMIC_RELEASE);
  __atomic_store_n(&gChanged, reinterpret_cast<ChangedFn>(slot(slots.changed)), __ATOMIC_RELEASE);
  if (const int err = writeVtableSlot(at(slots.changed), reinterpret_cast<std::uintptr_t>(&changedDetour))) return err;
  const int err = writeVtableSlot(at(slots.moved), reinterpret_cast<std::uintptr_t>(&movedDetour));
  gReady.store(!err, std::memory_order_relaxed);
  return err;
}

} // namespace

bool install(std::string &status) {
  const auto mod = GameModule::find();
  if (!mod) {
    status = "侦测器不触发：等待游戏加载";
    return false;
  }
  const auto no = [&](const std::string &why) {
    status = "侦测器不触发：" + why + "，用不了";
    return true;
  };
  const auto vt = mod->findVtable("ObserverBlock");
  if (!vt) return no("找不到侦测器（游戏版本不支持？）");
  const auto &slots = gameDataOrNearest().observer;
  const auto slot = [&](std::size_t i) { return *reinterpret_cast<const std::uintptr_t *>(vt + i * 8); };
  if (!fits(*mod, slot(slots.changed), slot(slots.moved), slot(slots.moved + kSetupAfterMoved)))
    return no("侦测器的函数对不上（游戏版本不支持？）");
  if (const int err = put(vt, slots)) return no("虚表改不了（" + std::string(std::strerror(err)) + "）");
  status = "侦测器不触发：已接上";
  return true;
}

void setQuiet(const std::optional<Box> &box) {
  if (box) {
    std::lock_guard lock(gMutex);
    gBox = *box;
  }
  gQuiet.store(box.has_value(), std::memory_order_relaxed);
}

bool ready() { return gReady.load(std::memory_order_relaxed); }

std::uint64_t held() { return gHeld.load(std::memory_order_relaxed); }

} // namespace lamium::game::observers
