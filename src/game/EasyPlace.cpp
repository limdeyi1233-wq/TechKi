#include "game/EasyPlace.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <pl/memory/Hook.hpp>
#include <pl/memory/Patch.hpp>

#include "game/BlockTag.h"
#include "game/GameNames.h"
#include "game/CameraProbe.h"
#include "game/GameData.h"
#include "game/GameModule.h"
#include "game/Hooks.h"
#include "game/KnownVtables.h"
#include "game/InputAssist.h"
#include "game/Memory.h"
#include "game/ServerBridge.h"
#include "game/SoulFreecam.h"
#include "render/Projection.h"
#include "schematic/Chests.h"
#include "schematic/Entities.h"
#include "schematic/ItemKinds.h"
#include "schematic/JavaBlocks.h"
#include "schematic/Materials.h"
#include "schematic/Names.h"
#include "schematic/Neighbours.h"
#include "schematic/Verify.h"

namespace lamium::game::easy {

namespace {

using Clock = std::chrono::steady_clock;
namespace se = schematic::easy;

// ---- 按版本的地址 ----
// GameMode 的四个函数从 GameMode 虚表里取（槽 7 buildBlock、8 continueBuildBlock、12 useItem、14 useItemOn），
// 其余在 versions/<版本>/TechKi.h 的 easy 里（和 1.26.66 逐条核对过机器码），这个安装包里没有的版本不启用。
// 1.26.45 及更早的这几个 GameMode 函数没有「哪只手」参数。
// 是不是客户端、手上的东西：有包装函数的版本直接调，没有的调 Level / Actor 虚表的那一格（同一段代码）。
constexpr std::size_t kSlotBuildBlock = 7, kSlotContinueBuild = 8, kSlotUseItem = 12, kSlotUseItemOn = 14;
// 开头的样子：buildBlock 是 sub sp, sp, #N；useItem 是 stp x29, x30, [sp, #-N]!
constexpr std::uint32_t kSubSpMask = 0xFFC003FF, kSubSp = 0xD10003FF;
constexpr std::uint32_t kStpFpLrMask = 0xFFC07FFF, kStpFpLr = 0xA9807BFD;
// GameMode::buildBlock(BlockPos const&, FacingID, hand, bool)：SurvivalMode 的 vtable 第 7 格跳到这里，
// 创造模式直接用它。点击位置 = Level 的 HitResult 的命中点 - pos，填进 ItemUseInventoryTransaction。
// GameMode::useItem(ItemStack&, …)：第 12 格（对着空中用东西）。
// GameMode::continueBuildBlock(BlockPos const&, FacingID, HandSlot, float buildDelayScale)：按住放置键时一直调，
// 离上次放（mLastBuildTime，+0x88，steady_clock 纳秒）过了 200 毫秒（潜行 300、走动最多 180）才调 buildBlock。
// GameMode::useItemOn(ItemStack&, BlockPos const&, FacingID, Vec3 const&, Block const*, bool)：客户端点方块
// （buildBlock 里）和服务器收到点方块时都走这里。开头问一次玩家是不是按着潜行（移动输入第 0、18 位，两个小函数），
// 按着就不和方块互动（Block::use），直接用手上的东西。1.26.33 及更早那两个小函数内联了：useItemOn 自己按
// 玩家的注册表（+0x10）、实体（+0x18）找 MoveInputComponent，读第 0、18 位。第一个小函数（第 0 位）：
constexpr std::uint32_t kUseItemOnCode[] = {0xA9BA7BFD, 0xA9016FFC, 0xA90267FA, 0xA9035FF8, 0xA90457F6, 0xA9054FF4};
constexpr std::uint32_t kSneakInputCode[] = {0xF9400409, 0x528310EA, 0x72A0316A, 0xB9404128, 0xF9401D2B, 0x4B0B0108};
constexpr std::size_t kLastBuildTimeOff = 0x88;
// ItemStackBase：+8 是 Item 的 WeakPtr（ItemStackBase::getItem 就是读它）。
constexpr std::size_t kStackItemPtr = 8, kStackNumber = 0x20; // 物品；是哪一种（床的颜色……，short）。服务器那边核对过
// HitResult：起点、射线、类型（0 方块）、面、方块坐标、命中点。
constexpr std::size_t kHrStart = 0x00, kHrDir = 0x0c, kHrType = 0x18, kHrFace = 0x1c, kHrBlock = 0x20, kHrPos = 0x2c;
constexpr std::size_t kHrPatched = 0x38;
// BlockSource 的 vtable：getBlock(BlockPos const&)。
constexpr std::size_t kGetBlockSlot = 2;

struct BlockPos {
  int x, y, z;
};
using BuildFn = bool (*)(void *gm, const BlockPos *pos, std::uint8_t face, std::uint8_t hand, bool sim);
using BuildNoHandFn = bool (*)(void *gm, const BlockPos *pos, std::uint8_t face, bool sim);
using UseItemOnFn = std::uint32_t (*)(void *gm, void *stack, const BlockPos *pos, std::uint8_t face, const float *hit,
                                      std::int32_t hand, const void *expected, bool firstEvent);
using UseItemOnNoHandFn = std::uint32_t (*)(void *gm, void *stack, const BlockPos *pos, std::uint8_t face,
                                            const float *hit, const void *expected, bool firstEvent);
using SneakInputFn = bool (*)(void *ctx);
using UseItemFn = bool (*)(void *gm, void *stack, std::uintptr_t a2, std::uintptr_t a3);
using ContinueFn = void (*)(void *gm, const BlockPos *pos, std::uint8_t face, std::uint8_t hand, float scale);
using ContinueNoHandFn = void (*)(void *gm, const BlockPos *pos, std::uint8_t face, float scale);
using PtrFn = void *(*)(void *);
using BoolFn = bool (*)(void *);
using CarriedFn = void *(*)(void *, std::uint32_t);
using GetBlockFn = const void *(*)(const void *, const BlockPos *);

std::uintptr_t gSurvivalVt = 0; // SurvivalMode：生存的玩家用它，别的模式用 GameMode。0 没找到
std::uintptr_t gBase = 0;
const EasyPlaceAt *gB = nullptr;
std::uintptr_t gBuildBlock = 0, gUseItem = 0, gContinueBuild = 0, gUseItemOn = 0; // 运行地址
void *gBuildOrig = nullptr, *gUseOrig = nullptr, *gContinueOrig = nullptr;
void *gUseItemOnOrig = nullptr, *gSneakInputOrig = nullptr;
std::atomic_bool gHooked{false};
std::string gInstallNote = "轻松放置：还没装";

std::atomic_bool gOn{false}, gProtect{true}, gFix{true}, gAir{true}, gPick{true}, gNearby{true}, gLook{true}, gAttachLast{true};
constexpr float kNearTolerance = 1.0f; // 点歪了：格子中心离射线这么远以内都算
std::atomic_bool gNoInteract{false};    // 站立时不和熔炉这类方块互动
std::atomic<std::uint64_t> gSneakAs{0}; // 当作潜行处理的次数（客户端那边的）
std::atomic_int gHoldMs{100}; // 按住连放的间隔，0 = 游戏自己的
std::int64_t gHoldLast = 0;   // 按住时上次放下的时间（纳秒；只在客户端线程）
constexpr std::int64_t kGameHoldMs = 200; // 游戏自己按住时的间隔（放到投影外面时照这个）
// 按住放置键时 continueDetour 设、buildDetour 取走：这次放不放按节奏定
thread_local bool tHold = false;
thread_local std::int64_t tHoldNow = 0;
thread_local bool tCont = false; // 在 continueDetour 里面（按住放置键连着放的，不管投影开没开）

// ---- 放置限制 ----

std::atomic_int gRestrict{0};
struct PlaceAnchor {
  bool set = false;
  schematic::Vec3i cell{};
  std::uint8_t face = 0;
  int lineAxis = -1; // 直线：第二个放下时定（placedUnderRestriction）
};
PlaceAnchor gAnchor; // 只在放的那个线程（客户端）用

int coord(const schematic::Vec3i &v, int axis) { return axis == 0 ? v.x : axis == 1 ? v.y : v.z; }
int faceAxis(std::uint8_t face) { return face < 2 ? 1 : face < 4 ? 2 : 0; } // 下上 y，北南 z，西东 x

/** cell 和第一个格子只差在一个方向上时是哪个（0 x、1 y、2 z）；同一格 -1，差在好几个方向上 -2。 */
int axisFromAnchor(const schematic::Vec3i &cell) {
  int axis = -1;
  for (int i = 0; i < 3; ++i)
    if (coord(cell, i) != coord(gAnchor.cell, i)) axis = axis == -1 ? i : -2;
  return axis;
}

/**
 * 放置限制：这一下要放到 cell（点的 face 那一面）是不是不许放。按下去那一下（不是连着放的）总能放，并记下来当基准；
 * 连着放的只放在：同一平面 1（和第一下点的面平行、过第一个格子）、同一直线 2（第一、二个定方向）、
 * 同一列 3（沿第一下点的面朝外那条线）、同一面 4（点的面和第一下一样）。
 */
bool restricted(const schematic::Vec3i &cell, std::uint8_t face, bool hold) {
  const int mode = gRestrict.load(std::memory_order_relaxed);
  if (mode == 0) return false;
  hold = hold || tCont;
  PlaceAnchor &a = gAnchor;
  if (!hold || !a.set) {
    a = {true, cell, face, -1};
    return false;
  }
  const int ax = faceAxis(a.face);
  switch (mode) {
  case 1: return coord(cell, ax) != coord(a.cell, ax);
  case 2: {
    const int axis = axisFromAnchor(cell);
    return axis == -2 || (axis >= 0 && a.lineAxis >= 0 && axis != a.lineAxis);
  }
  case 3:
    for (int i = 0; i < 3; ++i)
      if (i != ax && coord(cell, i) != coord(a.cell, i)) return true;
    return false;
  case 4: return face != a.face;
  default: return false;
  }
}

/** 放进 cell 了：放置限制的「直线」，方向由第二个定。 */
void placedUnderRestriction(const schematic::Vec3i &cell) {
  if (gAnchor.set && gAnchor.lineAxis < 0)
    if (const int axis = axisFromAnchor(cell); axis >= 0) gAnchor.lineAxis = axis;
}

std::int64_t nowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
}

/**
 * 这次能不能放：放进投影里的（按住的、点的、对着空中的）都和上一个隔开设的间隔，一个节奏——按住时准星在方块和
 * 空中之间换来换去，游戏会换着调 buildBlock 和 useItem，各走各的就忽快忽慢。放到投影外面的：按住时按游戏
 * 自己的 200 毫秒，点的照常。
 */
bool due(bool inProjection, bool hold, std::int64_t now) {
  std::int64_t ms = 0;
  if (inProjection) ms = gHoldMs.load(std::memory_order_relaxed);
  else if (hold) ms = kGameHoldMs;
  return ms <= 0 || now - gHoldLast >= ms * 1000000 - 8000000; // 帧和游戏刻对不齐：差 8 毫秒以内也算到了
}

// 对着空中按住时游戏多久调一次 useItem（看节奏用，只在客户端线程）
std::int64_t gAirLast = 0;
double gAirGapMs = 0;
std::atomic_int gAirGapShow{0}; // 给状态行看的（别的线程读）

std::mutex gMutex; // gPlan, gNote, gNoteAt, gCounts
std::shared_ptr<const Plan> gPlan;
std::optional<Note> gNote;
Clock::time_point gNoteAt{};
std::uint64_t gRedirects = 0, gBlocked = 0, gCalls = 0;
Mark gMark;
Clock::time_point gMarkAt{};
std::vector<std::pair<schematic::Vec3i, Clock::time_point>> gPlaced; // 刚放下的投影格子（最多 64 个）

/** 记下放了方块的格子（拿着 gMutex）。 */
/** want：放的是投影里的哪一种（门、床放下时另一半也出来了），不知道时 null。 */
void notePlacedLocked(const schematic::Vec3i &cell, const schematic::BlockSpec *want) {
  const auto add = [now = Clock::now()](const schematic::Vec3i &c) {
    if (gPlaced.size() >= 64) gPlaced.erase(gPlaced.begin());
    gPlaced.emplace_back(c, now);
  };
  add(cell);
  if (const auto other = want ? se::secondHalf(*want, cell) : std::nullopt) add(*other);
}

/**
 * 刚放下的格子。服务器收到点击后可能马上又把它（turning：方向改成投影的）、旁边的（栅栏接起来、楼梯拐角）改了，我们这边
 * 要过一会儿才看到；点击里带着点的方块和它的状态，跟服务器那边的不一样就退回，放下的又没了（见 perhapsChanged）。
 * 只在客户端线程。
 */
struct Fresh {
  schematic::Vec3i cell;
  std::int64_t at = 0; // 放它的那一次调用的时间（gCallAt）
  bool turning = false;
  const std::string *unseen = nullptr; // 客户端自己不先显示的方块（shownLater）
};
std::vector<Fresh> gFresh;
std::int64_t gCallAt = 0; // 这一次调用（按下、按着、我们按的）开始的时间：里面放好几个时都算同时
std::int64_t gUnseenAt = -(1ll << 60); // 最近一次放那种不先显示的
constexpr std::int64_t kTurnNs = 1000000000;     // 改方向最多等这么久
constexpr std::int64_t kJoinNs = 200000000;      // 栅栏这些接起来：单人
constexpr std::int64_t kJoinAwayNs = 300000000;  // 别人的服务器上

/** 放下后客户端自己不先显示（只回一声「行」），要等服务器那边的：脚手架加在脚手架上、头颅。返回它的名字，别的是空的。 */
const std::string *shownLater(const std::string &item) {
  static const std::array<std::string, 8> kNames = {
      "minecraft:scaffolding", "minecraft:skeleton_skull", "minecraft:wither_skeleton_skull", "minecraft:player_head",
      "minecraft:zombie_head", "minecraft:creeper_head",   "minecraft:dragon_head",           "minecraft:piglin_head"};
  const auto it = std::find(kNames.begin(), kNames.end(), item);
  return it == kNames.end() ? nullptr : &*it;
}

void justPut(const schematic::Vec3i &cell, bool turning, const std::string &item) {
  if (gFresh.size() >= 64) std::erase_if(gFresh, [](const Fresh &f) { return gCallAt - f.at > kTurnNs; });
  if (gFresh.size() >= 256) gFresh.erase(gFresh.begin());
  const std::string *unseen = shownLater(item);
  if (unseen) gUnseenAt = gCallAt;
  gFresh.push_back({cell, gCallAt, turning, unseen});
}
/** cell 刚放了、可能还没显示出来的方块（脚手架再点一下，会在它上面又加一个）；没有是空的。 */
const std::string *putUnseen(const schematic::Vec3i &cell) {
  if (gCallAt - gUnseenAt >= kTurnNs) return nullptr;
  for (auto it = gFresh.rbegin(); it != gFresh.rend() && gCallAt - it->at < kTurnNs; ++it)
    if (it->unseen && it->cell == cell) return it->unseen;
  return nullptr;
}

// 玩家这一次按下（到松开为止）点过投影里的格子（放了、没放成、在等物品）、或者是放好了才点到的：不放到投影外面去。
// 只在客户端线程
bool gPressPlanned = false;
// 这一次按下是用点着的方块（开箱子、开门、拉拉杆）：松开以前不往投影里放。只在客户端线程
bool gPressUsed = false;
std::int64_t gPressAt = 0; // 上一次调用（按下、按着）的时间
std::int64_t gOnBlockAt = 0; // 上一次点着方块的调用的时间
constexpr std::int64_t kPressGapNs = 400000000; // 对着空中：隔这么久没有调用就是松开过（按着时游戏每 0.2 秒调一次）
constexpr std::int64_t kAirHoldNs = 260000000;  // 放置限制看的：对着空中隔得比这短才算一直按着（点得快的分不清）
constexpr std::int64_t kUsedNs = 1000000000;    // 开了门、准星挪到空中：分不清是没松开还是点得快，只当作没松开这么久
// 看着就放的已经放好，手指这时才点到：从准星对过去到点下去一般要半秒左右。这么久以内点到刚放好的，都算是为它点的
constexpr auto kJustPlaced = std::chrono::milliseconds(700);
std::atomic<std::uint64_t> gExtraTaps{0};                    // 没放的多点的

/** 玩家按着放置键的每一次调用。点着方块的，游戏分得清按下去那一下（Down）和按着（Held）；对着空中的分不清（Air）。 */
enum class Press : std::uint8_t { Down, Held, Air };
/** 返回是不是接着上一次一直按着的。 */
bool pressSeen(std::int64_t now, Press p) {
  if (p == Press::Down || (p == Press::Air && now - gPressAt > kPressGapNs)) gPressPlanned = gPressUsed = false;
  if (p != Press::Air) gOnBlockAt = now;
  else if (now - gOnBlockAt > kUsedNs) gPressUsed = false;
  const bool held = p == Press::Held || (p == Press::Air && now - gPressAt <= kAirHoldNs);
  gPressAt = now;
  return held;
}

/** 射线到点中的方块为止，有没有穿过刚放好的投影格子。 */
bool justPlaced(const std::vector<schematic::Vec3i> &ray, const schematic::Vec3i &hit) {
  const auto now = Clock::now();
  std::lock_guard lock(gMutex);
  for (auto it = gPlaced.rbegin(); it != gPlaced.rend() && now - it->second < kJustPlaced; ++it) {
    if (it->first == hit) return true;
    for (const auto &c : ray) {
      if (c == it->first) return true;
      if (c == hit) break;
    }
  }
  return false;
}
std::string gLast;
// 放下了的实体（结构里的序号）：这个结构、这个摆放；换了就清掉。gMutex。
std::set<std::size_t> gDone;
std::string gDoneFor;
std::weak_ptr<const schematic::McStructure> gDoneStructure;
std::vector<std::size_t> gNewlyPlaced;

thread_local bool tBusy = false;

// 只在游戏的客户端线程用（钩子里）；内存表在 worker 线程重读后换进来。
std::recursive_mutex gReadMutex; // 钩子里套着钩子（改道放 → useItemOn）也会再拿
ReadableMap gMap;
std::atomic<std::int64_t> gMapAt{0}; // 上次读的时间
std::atomic_bool gWantMap{false};   // 有东西读不到：worker 线程重读一次内存表
BlockCache gBlocks;
ItemNames gItems;

std::uintptr_t at(std::uintptr_t va) { return gBase + va; }

std::uintptr_t vslot(const void *obj, std::size_t slot) {
  return (*reinterpret_cast<const std::uintptr_t *const *>(obj))[slot];
}

bool clientSide(void *player);
const float *playerFloats(void *player, std::size_t off);
void slotClicked(void *player);

/** 玩家点过的那一格，和贴着点的那一面放下去的一格：clickedLately 用。写满了从头写。 */
struct ClickedCell {
  schematic::Vec3i cell;
  Clock::time_point at{};
};
std::array<ClickedCell, 1024> gClicked;
std::size_t gClickedNext = 0;

void noteClicked(const BlockPos &pos, std::uint8_t face) {
  static constexpr int kOut[6][3] = {{0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}};
  const auto now = Clock::now();
  std::lock_guard lock(gMutex);
  gClicked[gClickedNext++ % gClicked.size()] = {{pos.x, pos.y, pos.z}, now};
  if (face < 6) gClicked[gClickedNext++ % gClicked.size()] = {{pos.x + kOut[face][0], pos.y + kOut[face][1], pos.z + kOut[face][2]}, now};
}

/** 原来的 buildBlock / continueBuildBlock（没有 hand 参数的版本不传它）。 */
bool callBuild(void *gm, const BlockPos *pos, std::uint8_t face, std::uint8_t hand, bool sim) {
  noteClicked(*pos, face);
  const bool r = gB->noHand ? reinterpret_cast<BuildNoHandFn>(original(gBuildOrig))(gm, pos, face, sim)
                            : reinterpret_cast<BuildFn>(original(gBuildOrig))(gm, pos, face, hand, sim);
  if (hand == 0) slotClicked(*reinterpret_cast<void **>(reinterpret_cast<std::uintptr_t>(gm) + 8));
  return r;
}
void callContinue(void *gm, const BlockPos *pos, std::uint8_t face, std::uint8_t hand, float scale) {
  if (gB->noHand) return reinterpret_cast<ContinueNoHandFn>(original(gContinueOrig))(gm, pos, face, scale);
  reinterpret_cast<ContinueFn>(original(gContinueOrig))(gm, pos, face, hand, scale);
}

bool clientSide(void *player) {
  if (gB->isClientSide) return reinterpret_cast<BoolFn>(at(gB->isClientSide))(player);
  void *level = *reinterpret_cast<void **>(reinterpret_cast<std::uintptr_t>(player) + gB->levelOff);
  return !level || reinterpret_cast<BoolFn>(vslot(level, gB->clientSlot))(level);
}

/** 手上的 ItemStack（hand 1 = 副手；没有包装函数的版本只有主手，那些版本也不会传副手）。 */
void *carriedStack(void *player, std::uint32_t hand) {
  if (gB->carried) return reinterpret_cast<CarriedFn>(at(gB->carried))(player, hand);
  return reinterpret_cast<PtrFn>(vslot(player, gB->carriedSlot))(player);
}

std::uintptr_t stackItem(const void *stack) {
  const auto weak = *reinterpret_cast<const std::uintptr_t *>(reinterpret_cast<std::uintptr_t>(stack) + kStackItemPtr);
  return weak ? *reinterpret_cast<const std::uintptr_t *>(weak) : 0;
}

bool checkVersion(std::string &why) {
  const auto *game = gameData();
  if (!game) {
    why = "还没适配这个游戏版本";
    return false;
  }
  gB = &game->easy;
  const auto mod = GameModule::find();
  const std::uintptr_t vt = mod ? mod->findVtable("GameMode") : 0;
  if (!vt) {
    why = "找不到 GameMode";
    return false;
  }
  // 灵魂出窍（默认开，加载时就挂）把这几格换成了「出窍时禁止交互」：取它换之前的游戏函数
  const auto slot = [&](std::size_t i) { return soulcam::slotValue(vt + i * 8); };
  gBuildBlock = slot(kSlotBuildBlock);
  gContinueBuild = slot(kSlotContinueBuild);
  gUseItem = slot(kSlotUseItem);
  gUseItemOn = slot(kSlotUseItemOn);
  for (const auto fn : {gBuildBlock, gContinueBuild, gUseItem, gUseItemOn})
    if (!mod->isCode(fn)) {
      why = "GameMode 的虚表不对";
      return false;
    }
  gBase = mod->base();
  gSurvivalVt = mod->findVtable("SurvivalMode");
  const auto first = [](std::uintptr_t fn) { return *reinterpret_cast<const std::uint32_t *>(fn); };
  if ((first(gBuildBlock) & kSubSpMask) != kSubSp || (first(gUseItem) & kStpFpLrMask) != kStpFpLr) {
    why = "放方块的函数对不上";
    return false;
  }
  return true;
}

/** 第一次用到时（worker 线程还没读过）才在钩子里读内存表。 */
void ensureMap() {
  if (gMap.empty()) gMap.load();
}

/**
 * 玩家按下去那一下有东西读不到（刚进世界、刚拿到没见过的物品，内存表旧了）：当场重读一次（几毫秒），再看一遍，
 * 不然手上的会被当成空的、照原版放进投影里。一秒最多一次。true：读了。
 */
bool rereadNow() {
  if (!gWantMap.load(std::memory_order_relaxed)) return false;
  const auto now = nowNs();
  if (now - gMapAt.load(std::memory_order_relaxed) < 1000000000) return false;
  gMapAt = now;
  gWantMap = false;
  std::lock_guard lock(gReadMutex);
  gMap.load();
  return true;
}

const std::string *blockName(const void *block) {
  if (!block) return nullptr;
  const auto *info = gBlocks.get(gMap, reinterpret_cast<std::uintptr_t>(block));
  if (!info) gWantMap = true; // 不在这里重读（要几毫秒，会卡手）
  return info ? &info->name : nullptr;
}

std::string itemName(const void *stack) {
  const auto item = stack ? stackItem(stack) : 0;
  if (!item) return {};
  auto name = gItems.get(gMap, item);
  if (name.empty()) gWantMap = true;
  if (!schematic::hasKinds(name)) return name;
  return schematic::withKind(name, *reinterpret_cast<const std::int16_t *>(reinterpret_cast<std::uintptr_t>(stack) + kStackNumber));
}

/** 世界里的一格在结构里是哪格；投影外面、没显示的层没有。 */
std::optional<schematic::Vec3i> localCell(const Plan &p, int x, int y, int z, bool anyLayer = false) {
  const auto &st = *p.structure;
  const auto &pl = p.placement;
  const auto fp = schematic::footprint(st.size, pl.transform.rot);
  const auto &o = pl.origin;
  if (x < o.x || y < o.y || z < o.z || x >= o.x + fp.x || y >= o.y + fp.y || z >= o.z + fp.z) return std::nullopt;
  if (!anyLayer && !schematic::layerShown(pl, y - o.y)) return std::nullopt;
  return schematic::toLocal(x - o.x, y - o.y, z - o.z, st.size, pl.transform);
}

int expectedAt(const Plan &p, int x, int y, int z, bool anyLayer = false) {
  const auto local = localCell(p, x, y, z, anyLayer);
  if (!local) return -1;
  const auto idx = p.structure->at(local->x, local->y, local->z);
  return idx >= 0 && std::size_t(idx) < p.expected.size() ? int(idx) : -1;
}

/** 钩子里要用的：玩家、客户端的 Level 和它的 HitResult、读方块用的 BlockSource。 */
struct Ctx {
  void *player = nullptr;
  std::uint8_t *hr = nullptr;
  const void *region = nullptr;
};

std::atomic<int> gCreativeSeen{-1}; // 联机不知道是不是创造：点过一下就知道（1、0）；-1 还没点过
const std::uint8_t *gHitSeen = nullptr; // 客户端线程：这个世界的 HitResult（钩子里看到的），开着界面、离开世界时清掉

bool context(void *gm, Ctx &c) {
  if (!gm) return false;
  c.player = *reinterpret_cast<void **>(reinterpret_cast<std::uintptr_t>(gm) + 8);
  if (!c.player) return false;
  if (!clientSide(c.player)) return false; // 服务器那边的 GameMode：不管
  if (gSurvivalVt) gCreativeSeen.store(*reinterpret_cast<const std::uintptr_t *>(gm) != gSurvivalVt, std::memory_order_relaxed);
  void *level = *reinterpret_cast<void **>(reinterpret_cast<std::uintptr_t>(c.player) + gB->levelOff);
  if (!level) return false;
  const auto vt = *reinterpret_cast<const std::uintptr_t *>(level);
  c.hr = reinterpret_cast<std::uint8_t *>(reinterpret_cast<PtrFn>(*reinterpret_cast<const std::uintptr_t *>(
      vt + gB->hitResultSlot * 8))(level));
  c.region = reinterpret_cast<PtrFn>(at(gB->region))(c.player);
  gHitSeen = c.hr;
  return c.hr && c.region;
}

const void *worldBlock(const Ctx &c, int x, int y, int z) {
  const BlockPos pos{x, y, z};
  const auto vt = *reinterpret_cast<const std::uintptr_t *>(c.region);
  return (*reinterpret_cast<const GetBlockFn *>(vt + kGetBlockSlot * 8))(c.region, &pos);
}

/**
 * 拿着方块点箱子、漏斗这类会不会当作潜行（useItemOnDetour 那样：单人「站立不互动」开着）：是的话它们也能拿来贴着放
 * （漏斗朝着漏斗、箱子放，方向一次就对）。
 */
bool sneakClicks() {
  return gNoInteract.load(std::memory_order_relaxed) && gUseItemOnOrig && server::inLocalWorld();
}

/** 够得着多远看这个：自己的世界里问服务器那边，联机看点过的那一下。 */
bool longArms() {
  return server::inLocalWorld() ? server::creativeMode() : gCreativeSeen.load(std::memory_order_relaxed) == 1;
}

/**
 * 点太远的方块服务器不收，放了又被退回来：它量的是人的位置（眼睛那么高）到那块最小的角，生存 6.7、创造 12 格再加 0.5
 * （ItemUseInventoryTransaction::handle，七个版本一样）。留一点余地：走着的时候它那边的人晚一两刻。
 */
void limitReach(se::Query &q, void *player) {
  const float *pos = playerFloats(player, 0);
  if (!pos || !std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2])) return;
  std::copy(pos, pos + 3, q.body);
  q.range = (longArms() ? 12.5f : 7.2f) - 0.2f;
}

/** 这个玩家（客户端的，在它的线程）是不是蹲着：按的是潜行键，游戏放方块时看的就是它。 */
bool sneaking(void *player) {
  const auto *input = soulcam::moveInputOfPlayer(player);
  return input && (input[0] & 1);
}

/** 世界里这格的方块（名字、状态）；读不出来是空的。刚放下、还没显示出来的（putUnseen）当作在了。拿着 gReadMutex。 */
se::WorldBlock blockAt(const Ctx &c, int x, int y, int z) {
  const auto *block = worldBlock(c, x, y, z);
  const auto *info = block ? gBlocks.get(gMap, reinterpret_cast<std::uintptr_t>(block)) : nullptr;
  if (!info) {
    if (block) gWantMap = true;
    return {};
  }
  if (const auto *name = putUnseen({x, y, z}); name && schematic::isReplaceable(info->name, &info->states)) {
    static const schematic::StateMap kStates;
    return {name, &kStates};
  }
  return {&info->name, &info->states};
}

/** 点 pos 的 face 一面，原版放下的那一格：点的方块能被替换、手上的会加进它里面（再一根蜡烛）时就是它那格。 */
schematic::Vec3i placedCell(const Ctx &c, const BlockPos &pos, int face, const std::string &held) {
  std::lock_guard lock(gReadMutex);
  const auto there = blockAt(c, pos.x, pos.y, pos.z);
  if (there && (se::joins(there, held, face) || schematic::isReplaceable(*there, there.states)))
    return {pos.x, pos.y, pos.z};
  return {pos.x + se::kFaceDir[face][0], pos.y + se::kFaceDir[face][1], pos.z + se::kFaceDir[face][2]};
}

/** 放下后能不能替玩家把方向改成投影的（单人，改方向开着）。 */
bool canFixFor(const Plan &plan) {
  return gFix.load(std::memory_order_relaxed) && !plan.handles.empty() && server::inLocalWorld();
}

/** 这格的方块和投影里的是同一种（单人放下后方向马上会改成投影的）：改完的样子；不是同一种就空的。 */
se::WorldBlock turnedAt(const Ctx &c, const Plan &plan, int x, int y, int z) {
  const int i = expectedAt(plan, x, y, z);
  if (i < 0 || std::size_t(i) >= plan.expected.size()) return {};
  const auto &want = plan.expected[std::size_t(i)];
  const auto there = blockAt(c, x, y, z);
  return there && *there == want.name ? se::WorldBlock(&want.name, &want.states) : se::WorldBlock();
}

/** 这种方块跟旁边的接起来（栅栏、玻璃板、墙、楼梯拐角、红石线、竹子的粗细）：旁边放了东西，服务器那边它的状态会变。 */
bool takesFromAround(const se::WorldBlock &b) {
  if (!b || !b.states) return false;
  for (const auto &[key, value] : *b.states)
    if (schematic::isFittedState(key) || key.starts_with("wall_connection_type_") || key == "wall_post_bit" || key == "bamboo_leaf_size")
      return true;
  return false;
}

/** 放下时服务器随便定一个年龄的（海带、藤蔓）：我们这边先看到的不是那个。 */
bool agedAtRandom(const se::WorldBlock &b) {
  if (!b || !b.states) return false;
  for (const auto &[key, value] : *b.states)
    if (key == "kelp_age" || key == "growing_plant_age" || key.ends_with("vines_age")) return true;
  return false;
}

/**
 * 服务器那边 at 这块可能已经不是我们看到的样子了（刚放下，还没看到改好的）：现在点它会被退回。要改方向的，同一次调用里刚
 * 放的不算：两次点击一起到，服务器还没来得及改。拿着 gReadMutex。
 */
bool perhapsChanged(const Ctx &c, const Plan &plan, const schematic::Vec3i &at) {
  const std::int64_t joining = server::inLocalWorld() ? kJoinNs : kJoinAwayNs;
  for (auto it = gFresh.rbegin(); it != gFresh.rend() && gCallAt - it->at < kTurnNs; ++it) {
    const std::int64_t age = gCallAt - it->at;
    const int far = std::abs(it->cell.x - at.x) + std::abs(it->cell.y - at.y) + std::abs(it->cell.z - at.z);
    if (far > 1) continue;
    const auto there = blockAt(c, at.x, at.y, at.z);
    if (!there) return false;
    if (!far && it->unseen && there.states->empty()) return true; // 还没显示出来的（blockAt 补上的）
    if (age < joining && (takesFromAround(there) || (!far && agedAtRandom(there)))) return true;
    if (!far && se::fallsDown(*there)) { // 悬空放下的沙子：马上就掉了
      const auto under = blockAt(c, at.x, at.y - 1, at.z);
      if (under && schematic::isReplaceable(*under, under.states)) return true;
    }
    if (far || age <= 0 || !it->turning || !there.states) continue;
    const int i = expectedAt(plan, at.x, at.y, at.z);
    if (i >= 0 && std::size_t(i) < plan.expected.size() &&
        se::turnedLike({*there, *there.states}, plan.expected[std::size_t(i)]))
      return true; // 还是放下时的方向
  }
  return false;
}

/** 拿着 item 往 cell 放投影要的（调色板 palette）：现在点哪里。放好了、要的是别的、没有能点的地方：空的。拿着 gReadMutex。 */
std::optional<se::Click> clickFor(const Ctx &c, const Plan &plan, const schematic::Vec3i &cell, int palette,
                                  const std::string &item) {
  if (palette < 0 || std::size_t(palette) >= plan.expected.size()) return std::nullopt;
  const auto &want = plan.expected[std::size_t(palette)];
  se::Query q;
  q.held = item;
  q.creative = server::creativeMode();
  if (se::needAt(want, blockAt(c, cell.x, cell.y, cell.z), item, q.creative).item != item) return std::nullopt;
  q.sneakClicks = sneakClicks();
  q.sneaking = sneaking(c.player);
  limitReach(q, c.player);
  q.airPlace = gAir.load(std::memory_order_relaxed);
  q.canFix = canFixFor(plan);
  if (q.canFix) q.turned = [&](int x, int y, int z) { return turnedAt(c, plan, x, y, z); };
  q.early = [&](const schematic::Vec3i &at) { return perhapsChanged(c, plan, at); };
  return se::clickInto(q, want, cell, [&](int x, int y, int z) { return blockAt(c, x, y, z); });
}

bool sweepCamera(float pos[3], float dir[3]);

/**
 * 游戏自己的射线：手指点的地方（鼠标、手柄是屏幕中间）。起点用 HitResult 里的（离相机太远就用相机的）；点中方块时方向就是
 * 起点到命中点，否则用 HitResult 里的射线（不像样就用相机朝向）。
 */
bool hitLine(const Ctx &c, float start[3], float dir[3], double &reach) {
  reach = lookReach();
  float hit[3];
  std::int32_t type;
  std::memcpy(start, c.hr + kHrStart, 3 * sizeof(float));
  std::memcpy(dir, c.hr + kHrDir, 3 * sizeof(float));
  std::memcpy(hit, c.hr + kHrPos, sizeof(hit));
  std::memcpy(&type, c.hr + kHrType, sizeof(type));
  const auto cam = latestCamera();
  auto finite3 = [](const float *v) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); };
  auto len3 = [](const float *v) { return std::sqrt(double(v[0]) * v[0] + double(v[1]) * v[1] + double(v[2]) * v[2]); };
  bool startOk = finite3(start);
  if (startOk && cam.valid) {
    const double dx = start[0] - cam.position[0], dy = start[1] - cam.position[1], dz = start[2] - cam.position[2];
    startOk = dx * dx + dy * dy + dz * dz < 8.0 * 8.0;
  }
  if (!startOk) {
    if (!cam.valid) return false;
    for (int k = 0; k < 3; k++) start[k] = cam.position[k];
  }
  bool dirOk = false;
  if (type == 0 && finite3(hit)) {
    const float d[3] = {hit[0] - start[0], hit[1] - start[1], hit[2] - start[2]};
    const double l = len3(d);
    if (l > 0.05 && l < 32) {
      for (int k = 0; k < 3; k++) dir[k] = float(d[k] / l);
      reach = l + 0.5;
      dirOk = true;
    }
  }
  if (!dirOk && finite3(dir)) {
    const double l = len3(dir);
    if (l > 0.5 && l < 20) {
      for (int k = 0; k < 3; k++) dir[k] = float(dir[k] / l);
      if (l > 1.5) reach = l;
      dirOk = true;
    }
  }
  if (!dirOk) {
    if (!cam.valid) return false;
    for (int k = 0; k < 3; k++) dir[k] = cam.forward[k];
  }
  return true;
}

/** 找投影里的格子用的射线。「照视线放」开着时：相机的位置和朝向（屏幕中间，和白框一样），手指点在哪里都一样；关着时就是 hitLine。 */
bool rayLine(const Ctx &c, float start[3], float dir[3], double &reach) {
  if (gLook.load(std::memory_order_relaxed) && sweepCamera(start, dir)) {
    const double l = std::sqrt(double(dir[0]) * dir[0] + double(dir[1]) * dir[1] + double(dir[2]) * dir[2]);
    if (l > 0.5 && l < 2.0) {
      for (int k = 0; k < 3; k++) dir[k] = float(dir[k] / l);
      reach = lookReach();
      return true;
    }
  }
  return hitLine(c, start, dir, reach);
}

std::vector<schematic::Vec3i> cellsAlong(const float start[3], const float dir[3], double reach) {
  const auto cells = render::rayCells({start[0], start[1], start[2]}, {dir[0], dir[1], dir[2]}, reach, 64);
  std::vector<schematic::Vec3i> out;
  for (std::size_t i = 1; i < cells.size(); i++) out.push_back({cells[i].x, cells[i].y, cells[i].z}); // 眼睛那格不算
  return out;
}

std::vector<schematic::Vec3i> rayOf(const Ctx &c, float *from = nullptr, float *towards = nullptr) {
  float start[3], dir[3];
  double reach = 0;
  if (!rayLine(c, start, dir, reach)) return {};
  if (from) std::copy(start, start + 3, from);
  if (towards) std::copy(dir, dir + 3, towards);
  return cellsAlong(start, dir, reach);
}

/** 给玩家的提示和红框；tapped：玩家自己点的（扫放按的不算「拦了」）。 */
void note(const se::Decision &d, se::Why why, bool tapped = true) {
  std::lock_guard lock(gMutex);
  if (why != se::Why::Turned) {
    if (tapped) gBlocked++;
    gMark = {d.target, false};
    gMarkAt = Clock::now();
  }
  const auto now = Clock::now();
  if (now - gNoteAt < std::chrono::milliseconds(400)) return;
  gNoteAt = now;
  const bool hint = why == se::Why::Stand || why == se::Why::NoFace || why == se::Why::Dry || why == se::Why::WrongHalf;
  gNote = Note{why, hint ? d.hint : d.item, d.target, d.openable};
}

/**
 * 单人：放下后让服务器那边把方向改成投影的（只改同一种方块的朝向、轴、上下半这些，见 runFixes）。
 * 门的两半一起改；床改方向要挪床头，不动。
 */
bool queueFix(const Plan &plan, const schematic::Vec3i &cell, int palette, bool force = false) {
  if (palette < 0 || std::size_t(palette) >= plan.handles.size() || std::size_t(palette) >= plan.expected.size() ||
      !plan.handles[std::size_t(palette)])
    return false;
  // 创造模式：箱子、漏斗这些放下后装进结构里的东西（改名的分类物品也一样）
  server::BlockData data;
  if (plan.structure && !plan.structure->blockExtras.empty())
    data = server::blockDataAt(*plan.structure, plan.placement, cell.x, cell.y, cell.z, true);
  if (!(force || gFix.load(std::memory_order_relaxed))) {
    if (data) server::fixPlaced({cell.x, cell.y, cell.z, plan.handles[std::size_t(palette)]}, std::move(data), false);
    return false;
  }
  const auto &want = plan.expected[std::size_t(palette)];
  if (want.states.count("head_piece_bit")) return false; // 床：转方向就是换一格放床头，不动
  if (!se::turnsLater(want, server::creativeMode())) return false; // 生存里的潜影盒
  if (auto half = want.states.find("upper_block_bit"); half != want.states.end()) {
    // 门：两半都存着朝向和合页，一起改；高的植物没有方向，不用管
    const auto *upper = std::get_if<std::int32_t>(&half->second);
    if (!upper || *upper != 0 || !want.states.count("door_hinge_bit")) return false;
    const int above = expectedAt(plan, cell.x, cell.y + 1, cell.z, true); // 上半在没显示的那一层也一样
    if (above < 0 || std::size_t(above) >= plan.handles.size() || !plan.handles[std::size_t(above)] ||
        plan.expected[std::size_t(above)].name != want.name)
      return false;
    server::fixPlaced({cell.x, cell.y, cell.z, plan.handles[std::size_t(palette)]});
    server::fixPlaced({cell.x, cell.y + 1, cell.z, plan.handles[std::size_t(above)]});
    return true;
  }
  server::fixPlaced({cell.x, cell.y, cell.z, plan.handles[std::size_t(palette)]}, std::move(data));
  // 铁轨放下时游戏会把旁边（同高、高一格、低一格）已有的铁轨掰过来接上：投影里的这些也看着，弯了就改回去
  if (schematic::isRail(want.name))
    for (int dy = -1; dy <= 1; dy++)
      for (const auto &d : {std::array{1, 0}, std::array{-1, 0}, std::array{0, 1}, std::array{0, -1}}) {
        const int x = cell.x + d[0], y = cell.y + dy, z = cell.z + d[1];
        const int i = expectedAt(plan, x, y, z, true);
        if (i < 0 || std::size_t(i) >= plan.handles.size() || !plan.handles[std::size_t(i)] ||
            !schematic::isRail(plan.expected[std::size_t(i)].name))
          continue;
        server::fixPlaced({x, y, z, plan.handles[std::size_t(i)]});
      }
  return true;
}

void sweepUnskip(const schematic::Vec3i &c);

/** 改成点 d.click：HitResult 暂时改成点中那个方块的那一面，调原来的 buildBlock，再改回去。 */
bool redirect(void *gm, const Ctx &c, const Plan &plan, const se::Decision &d, std::uint8_t hand, bool sim,
              bool printer = false) {
  std::uint8_t saved[kHrPatched];
  std::memcpy(saved, c.hr, kHrPatched);
  const std::int32_t tile = 0;
  const BlockPos pos{d.click.support.x, d.click.support.y, d.click.support.z};
  std::memcpy(c.hr + kHrType, &tile, sizeof(tile));
  c.hr[kHrFace] = std::uint8_t(d.click.face);
  std::memcpy(c.hr + kHrBlock, &pos, sizeof(pos));
  std::memcpy(c.hr + kHrPos, d.click.hit, sizeof(d.click.hit));
  const bool r = callBuild(gm, &pos, std::uint8_t(d.click.face), hand, sim);
  std::memcpy(c.hr, saved, kHrPatched);
  {
    std::lock_guard lock(gMutex);
    gRedirects++;
    if (r) {
      gMark = {d.target, true};
      gMarkAt = Clock::now();
      if (d.click.rest <= 0) // 还要再加的（双层半砖的第一块）：没放完
        notePlacedLocked(d.target, d.palette >= 0 ? &plan.expected[std::size_t(d.palette)] : nullptr);
    }
    gLast = std::to_string(d.target.x) + "," + std::to_string(d.target.y) + "," + std::to_string(d.target.z) +
            (r ? "" : "（游戏没放）");
  }
  if (r) sweepUnskip(d.target);
  // 游戏说没放也交给服务器那边看着：它会等方块真出现再改。还要再加的先不管
  const bool fixing = d.click.rest <= 0 && queueFix(plan, d.target, d.palette, printer);
  if (r) justPut(d.target, fixing, d.item);
  if (r && !d.click.exact && d.click.rest <= 0 && !fixing && !printer) note(d, se::Why::Turned);
  return r;
}

// ---- 实体：矿车放在它的铁轨上，盔甲架、末地水晶放在它脚下方块的顶上（和手动放一样点那一面） ----

struct EntityTarget {
  std::size_t index = 0; // 结构里的第几个实体
  bool onRail = false;
  schematic::Vec3i on;   // 点它的顶面：铁轨、脚下的方块（世界坐标）
  double centre[3]{};    // 实体中间（世界坐标）
};

/** 这个摆放的结构里能放的实体，按物品分；只在客户端线程用。 */
std::unordered_map<std::string, std::vector<EntityTarget>> gTargets;
std::shared_ptr<const Plan> gTargetsFor;

/** 实体现在放得下：铁轨放好了；别的脚下有方块（点它不会打开、切换），那格也没被占。拿着 gReadMutex。 */
bool entityFits(const Ctx &c, const schematic::Vec3i &on, bool onRail) {
  const auto under = blockAt(c, on.x, on.y, on.z);
  if (onRail) return under && schematic::isRail(*under);
  const auto in = blockAt(c, on.x, on.y + 1, on.z);
  return under && !schematic::isReplaceable(*under, under.states) && !se::isInteractive(*under) &&
         (!in || schematic::isReplaceable(*in, in.states));
}

const std::vector<EntityTarget> *entityTargets(const std::shared_ptr<const Plan> &plan, const std::string &item) {
  if (gTargetsFor != plan) {
    gTargetsFor = plan;
    gTargets.clear();
    const auto &st = *plan->structure;
    const auto &pl = plan->placement;
    for (std::size_t i = 0; i < st.entities.size(); i++) {
      const auto &e = st.entities[i];
      const auto place = schematic::entityPlacement(e.id);
      if (!place) continue;
      if (!schematic::layerShown(pl, std::clamp(schematic::entityCell(e)[1], 0, st.size.y - 1))) continue;
      const auto on = schematic::entitySupport(st, e, place->onRail);
      const auto w = schematic::toPlaced(on[0], on[1], on[2], st.size, pl.transform);
      const auto c = schematic::toPlacedPoint(e.x, e.y + 0.4, e.z, st.size, pl.transform);
      EntityTarget t;
      t.index = i;
      t.onRail = place->onRail;
      t.on = {pl.origin.x + w.x, pl.origin.y + w.y, pl.origin.z + w.z};
      t.centre[0] = pl.origin.x + c[0], t.centre[1] = pl.origin.y + c[1], t.centre[2] = pl.origin.z + c[2];
      gTargets[place->item].push_back(t);
    }
  }
  const auto it = gTargets.find(item);
  return it == gTargets.end() ? nullptr : &it->second;
}

/** 手上拿着实体物品：射线旁边（1 格内）还没放、铁轨或脚下方块已经在的、离射线最近的那个。 */
std::optional<EntityTarget> findEntityTarget(const Ctx &c, const std::shared_ptr<const Plan> &plan,
                                             const std::string &item, bool finger = false) {
  const auto *targets = entityTargets(plan, item);
  if (!targets) return std::nullopt;
  float start[3], dir[3];
  double reach = 0;
  if (!(finger ? hitLine : rayLine)(c, start, dir, reach)) return std::nullopt;
  std::set<std::size_t> done;
  {
    std::lock_guard lock(gMutex);
    done = gDone;
  }
  std::optional<EntityTarget> best;
  double bestD2 = 1.0;
  std::lock_guard lock(gReadMutex);
  ensureMap();
  for (const auto &t : *targets) {
    if (done.count(t.index)) continue;
    const double v[3] = {t.centre[0] - start[0], t.centre[1] - start[1], t.centre[2] - start[2]};
    const double along = v[0] * dir[0] + v[1] * dir[1] + v[2] * dir[2];
    if (along < 0 || along > reach + 2) continue;
    const double d2 = v[0] * v[0] + v[1] * v[1] + v[2] * v[2] - along * along;
    if (d2 >= bestD2) continue;
    if (!entityFits(c, t.on, t.onRail)) continue;
    best = t;
    bestD2 = d2;
  }
  return best;
}

/** 点 t 的铁轨（或脚下方块）的顶面：HitResult 暂时改成点中那里，调原来的 buildBlock。 */
bool placeEntity(void *gm, const Ctx &c, const EntityTarget &t, std::uint8_t hand, bool sim) {
  std::uint8_t saved[kHrPatched];
  std::memcpy(saved, c.hr, kHrPatched);
  const BlockPos pos{t.on.x, t.on.y, t.on.z};
  const std::int32_t tile = 0;
  const float hit[3] = {float(pos.x) + 0.5f, float(pos.y) + (t.onRail ? 0.125f : 1.0f), float(pos.z) + 0.5f};
  std::memcpy(c.hr + kHrType, &tile, sizeof(tile));
  c.hr[kHrFace] = 1;
  std::memcpy(c.hr + kHrBlock, &pos, sizeof(pos));
  std::memcpy(c.hr + kHrPos, hit, sizeof(hit));
  const bool r = callBuild(gm, &pos, 1, hand, sim);
  std::memcpy(c.hr, saved, kHrPatched);
  std::lock_guard lock(gMutex);
  gRedirects++;
  const schematic::Vec3i cell{t.on.x, t.on.y + (t.onRail ? 0 : 1), t.on.z}; // 放下以后在这格
  gLast = "实体 " + std::to_string(cell.x) + "," + std::to_string(cell.y) + "," + std::to_string(cell.z) +
          (r ? "" : "（游戏没放）");
  if (r) {
    gDone.insert(t.index);
    if (gNewlyPlaced.size() < 4096) gNewlyPlaced.push_back(t.index);
    gMark = {cell, true};
    gMarkAt = Clock::now();
  }
  return r;
}

struct Busy {
  Busy() { tBusy = true; }
  ~Busy() { tBusy = false; }
};

std::shared_ptr<const Plan> currentPlan() {
  std::lock_guard lock(gMutex);
  gCalls++;
  return gPlan;
}

int lookFacing();
se::Stance stanceOf(void *player);

/** exactRay：不找射线旁边的（扫放）；skip(x,y,z)：射线上这些格子先不放（扫放刚放不下的）。 */
se::Decision decideFor(const Ctx &c, const Plan &plan, se::Query &q, bool exactRay = false,
                       const std::function<bool(int, int, int)> &skip = {}) {
  q.sneakClicks = sneakClicks();
  q.sneaking = sneaking(c.player);
  limitReach(q, c.player);
  q.canFix = canFixFor(plan);
  q.facing = lookFacing();
  q.stance = stanceOf(c.player);
  q.attachLast = gAttachLast.load(std::memory_order_relaxed);
  q.creative = server::creativeMode();
  std::lock_guard lock(gReadMutex);
  ensureMap();
  q.protect = gProtect.load(std::memory_order_relaxed);
  q.airPlace = gAir.load(std::memory_order_relaxed);
  q.tolerance = !exactRay && gNearby.load(std::memory_order_relaxed) ? kNearTolerance : 0.0f;
  q.skip = skip;
  q.turned = nullptr;
  if (q.canFix) q.turned = [&](int x, int y, int z) { return turnedAt(c, plan, x, y, z); };
  q.early = [&](const schematic::Vec3i &at) { return perhapsChanged(c, plan, at); };
  q.wet = [&](const schematic::Vec3i &at) {
    const auto local = localCell(plan, at.x, at.y, at.z);
    return local && schematic::waterIn(*plan.structure, local->x, local->y, local->z) >= 0;
  };
  q.half = [&](const schematic::Vec3i &at) { return schematic::otherHalf(*plan.structure, plan.placement, at); };
  return se::decide(
      q, plan.expected, [&](int x, int y, int z) { return expectedAt(plan, x, y, z); },
      [&](int x, int y, int z) { return blockAt(c, x, y, z); });
}

/**
 * 这格要等旁边那格放好才放得对（楼梯、半砖、活板门、漏斗、火把、会连错的箱子……）：不干等着、不跳过，改成先放旁边
 * 那格（它放得下、或只是手上不是它要的时）。q、d 换成那格的。
 */
int clientHotbarSlot(void *player, const std::string &item);

/** instantOnly（扫放）：那格要的物品得在手上或快捷栏里（马上就能放），要从背包拿的不绕这个弯。true：换成那格了。 */
bool firstInstead(const Ctx &c, const Plan &plan, se::Query &q, se::Decision &d,
                  const std::function<bool(int, int, int)> &skip = {}, bool instantOnly = false) {
  if (!d.hasFirst || (skip && skip(d.first.x, d.first.y, d.first.z))) return false;
  se::Query first = q;
  first.ray = {d.first};
  first.hitBlock = false;
  first.avoid.clear();
  auto fd = decideFor(c, plan, first, true, skip);
  if (fd.palette < 0 || fd.item.empty()) return false;
  if (fd.action != se::Action::Redirect && !fd.wantsItem()) return false;
  if (instantOnly && fd.action != se::Action::Redirect) {
    if (!gPick.load(std::memory_order_relaxed)) return false;
    std::lock_guard lock(gReadMutex);
    ensureMap();
    if (clientHotbarSlot(c.player, fd.item) < 0) return false;
  }
  q = std::move(first);
  d = std::move(fd);
  return true;
}

/** 手上物品的名字；空手是空的，读不出名字的是「?」（什么都对不上：不会当成空手照原版放进投影里）。 */
std::string stackName(const void *stack) {
  std::lock_guard lock(gReadMutex);
  ensureMap();
  auto name = itemName(stack);
  return name.empty() && stack && stackItem(stack) ? std::string("?") : name;
}
std::string heldName(void *player, std::uint8_t hand) { return stackName(carriedStack(player, hand)); }

// ---- 自动换物品：准星对着的格子要的不在手上时换上它 ----
// 快捷栏里有：客户端和（单人的）服务器那边同时切过去，这一下就放；只在背包里：叫服务器那边换到手上，到手后
// 按一下使用键（InputAssist）放进记下的那格。

struct Pending {
  schematic::Vec3i target;
  int palette = -1;
  std::string item;
  std::int64_t at = 0;
};
Pending gPending;                         // 只在客户端线程
bool gPendingSet = false;                 // 客户端线程
std::string gPickAsked;                   // 客户端线程：上次叫服务器拿的
std::int64_t gPickAskedAt = 0;
std::unordered_set<std::string> gPlanItems; // 客户端线程：投影里用得到的物品（gPlanItemsFor 的）
std::uint64_t gPlanItemsFor = 0; // Plan::serial
std::atomic<std::uint64_t> gSwitches{0};    // 快捷栏直接切换的次数

// 我们按的使用键（客户端线程）：按下时记下，游戏接着调的 buildBlock / useItem 按它来放
enum class Tap : std::uint8_t { None, Pick, Hand, Sweep };
bool gTapConsumed = true;   // 客户端线程：上一下有没有走到我们的钩子
Tap gLastTap = Tap::None;   // 客户端线程：上一下是为什么按的
int gHandMisses = 0;        // 客户端线程：打印机按了游戏却没调放方块的次数（连续）
std::int64_t gHandIdleUntil = 0; // 客户端线程：打印机到这个时间前不按（附近没有能放的、按了没反应）
std::atomic<Tap> gTap{Tap::None}; // 客户端线程写；钩子在服务器线程也会看一眼
std::atomic<std::int64_t> gTapAt{0};
std::atomic<std::int64_t> gUserHoldAt{0}; // 玩家自己按住放置键（不是我们按的）最近一次
// 扫放（手机）：屏幕上的「扫放」开关亮着时，准星扫到投影里缺的格子就替玩家按一下使用键。要不要按只看相机和
// worker 给的缺的格子（不碰游戏里的东西：tapPoll 时玩家可能已经没了），放不放、怎么放在按下去的钩子里定
std::atomic_bool gSweep{false}, gSweepFlip{false};
struct SweepCells {
  std::unordered_set<std::uint64_t> missing;     // 附近缺的格子（cellKey）
  std::unordered_map<std::uint64_t, se::Sight> solid; // 附近世界里有方块的 -> 挡视线挡多大一块（se::sightOf）
};
std::shared_ptr<const SweepCells> gSweepCells; // gMutex
std::int64_t gSweepNext = 0; // 客户端线程：这之前不看准星
// 扫放按了没放成的原因（状态行看的）
enum class Miss : std::uint8_t { Body, Refused, Lost, NoReact, NoSupport, NoFloor, NoCeiling, Wait, Item, Bed, Gone, Turned, Stand, Sneak, Far, Dry };
constexpr const char *kMissText[] = {"人站在那格里",   "游戏不让放",       "放了没留下",   "按了没反应",       "旁边没有能贴着放的",
                                     "下面还没有方块", "上面还没有方块",   "先等旁边那格放好", "没有要的物品",
                                     "床要换个方向站着放", "那格对不着",      "放下去方向会错",   "现在站的地方、面朝的方向放不对",
                                     "要蹲下才贴得上", "离得太远",         "要先有水"};
std::array<std::uint64_t, std::size(kMissText)> gMisses{}; // gMutex
std::string gMissNote;                                     // gMutex：最近一次
struct SweepSkip {
  std::int64_t since = 0, until = 0;
  int fails = 0;
  bool body = false; // 人站在里面放不下的
  float pos[3]{};    // 那时相机在哪里
};
std::unordered_map<std::uint64_t, SweepSkip> gSweepSkip; // 客户端线程：按了放不下的格子，过一会儿再试
int gSweepDeaf = 0;                                      // 客户端线程：连着几下按了游戏没反应
std::unordered_map<std::string, std::int64_t> gNoItem;   // 客户端线程：没拿到的物品 -> 到这个时间前不为它按
float gBodyBox[6]{}; // 客户端线程：人的身体占的范围，相对相机（上次在钩子里量的）
bool gBodyKnown = false;
schematic::Vec3i gSweepAim{};                            // 客户端线程：sweepWants 看中的格子
bool gSweepAimSet = false;
bool gSweepPaused = false; // 客户端线程：关着（菜单、背包开着的时候也算）
std::optional<schematic::Vec3i> gStandAim; // 客户端线程：准星停在这格上，换个方向站着才放得对
std::int64_t gStandSince = 0;
bool gStandTold = false;
struct SweepStuck {          // 客户端线程：按了没放下：相机不动就不再按
  bool on = false;
  float pos[3]{}, dir[3]{};
  std::int64_t until = 0;
} gSweepStuck;
std::atomic<std::uint64_t> gSweepTaps{0}, gSwept{0};
// 扫放：游戏说放了、过一会儿那格还缺着（服务器没收）的格子：点过哪些方块，下次换别的点；试了 4 次就先不放
struct SweepTried {
  int times = 0;
  int rest = 0; // 那几下之后还差几个（Click::rest）：变了就是加上去了，重新算
  std::int64_t at = 0; // 最近那下的时间：隔得久了，是玩家自己拆掉的
  std::vector<schematic::Vec3i> supports;
};
constexpr std::int64_t kTriedNs = 30000000000;
std::unordered_map<std::uint64_t, SweepTried> gSweepTried; // 客户端线程
std::atomic<std::uint64_t> gSweepLost{0};                  // 放了没留下的次数
std::string gSweepLostNote;                                 // gMutex：最近一次是哪格、点的什么

std::uint64_t cellKey(int x, int y, int z) {
  return (std::uint64_t(std::uint32_t(x) & 0x3ffffff) << 38) | (std::uint64_t(std::uint32_t(y) & 0xfff) << 26) |
         std::uint64_t(std::uint32_t(z) & 0x3ffffff);
}

/** 相机现在的位置和朝向（朝向照设置里的「前后反了」翻过来）。 */
bool sweepCamera(float pos[3], float dir[3]) {
  const auto cam = latestCamera();
  if (!cam.valid) return false;
  const float flip = gSweepFlip.load(std::memory_order_relaxed) ? -1.0f : 1.0f;
  for (int k = 0; k < 3; k++) pos[k] = cam.position[k], dir[k] = cam.forward[k] * flip;
  return std::isfinite(dir[0]) && std::isfinite(dir[1]) && std::isfinite(dir[2]);
}

/** 人面朝的水平方向（面号 2 北、3 南、4 西、5 东），相机读不到时 -1：放床时床头朝这边。 */
int lookFacing() {
  float pos[3], dir[3];
  if (!sweepCamera(pos, dir)) return -1;
  const float ax = std::fabs(dir[0]), az = std::fabs(dir[2]);
  if (ax < 0.05f && az < 0.05f) return -1; // 正对着上下：看不出
  if (ax > az) return dir[0] > 0 ? 5 : 4;
  return dir[2] > 0 ? 3 : 2;
}

/** 扫放按了几下游戏都没反应（对着生物……）：相机挪开以前、0.8 秒内不再按。 */
void sweepStuck(std::int64_t now) {
  gSweepStuck.on = sweepCamera(gSweepStuck.pos, gSweepStuck.dir);
  gSweepStuck.until = now + 800000000;
}

void countMiss(const schematic::Vec3i &c, Miss why) {
  std::lock_guard lock(gMutex);
  gMisses[std::size_t(why)]++;
  gMissNote = std::to_string(c.x) + "," + std::to_string(c.y) + "," + std::to_string(c.z) + " " +
              kMissText[std::size_t(why)];
}

/** dir 是多少度（0 南、90 西……），正对着上下看不出时 nullopt。 */
std::optional<float> yawOf(const float dir[3]) {
  if (std::fabs(dir[0]) < 0.01f && std::fabs(dir[2]) < 0.01f) return std::nullopt;
  return std::atan2(-dir[0], dir[2]) * 57.29578f;
}

/** 范围和格子有没有重叠（只碰着边不算）。 */
bool overlaps(const float box[6], const schematic::Vec3i &c) {
  const int cell[3] = {c.x, c.y, c.z};
  for (int k = 0; k < 3; k++)
    if (box[k] > float(cell[k] + 1) - 0.01f || box[k + 3] < float(cell[k]) + 0.01f) return false;
  return true;
}

/** 客户端玩家身上指着位置（off 0）、碰撞箱（8）、朝向（0x10：俯仰、水平）的指针；不像样时 null。 */
const float *playerFloats(void *player, std::size_t off) {
  const auto p = *reinterpret_cast<const std::uintptr_t *>(reinterpret_cast<std::uintptr_t>(player) + gB->pos + off);
  return untag(p) >= 0x10000 && (p & 3) == 0 ? reinterpret_cast<const float *>(p) : nullptr;
}

/** 人的碰撞箱，不像样时按位置（眼睛高度）估；记下来给 sweepSkipped 这些没有玩家的地方用。 */
bool bodyBox(void *player, float box[6]) {
  const float *pos = playerFloats(player, 0), *aabb = playerFloats(player, 8);
  if (!pos || !std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2])) return false;
  const float guess[6] = {pos[0] - 0.3f, pos[1] - 1.62f, pos[2] - 0.3f, pos[0] + 0.3f, pos[1] + 0.18f, pos[2] + 0.3f};
  std::copy(guess, guess + 6, box);
  bool ok = aabb != nullptr;
  for (int k = 0; ok && k < 3; k++) {
    const float size = aabb[k + 3] - aabb[k];
    ok = std::isfinite(aabb[k]) && std::isfinite(aabb[k + 3]) && size > 0.1f && size < 3 && aabb[k] < pos[k] + 0.5f &&
         aabb[k + 3] > pos[k] - 2.0f;
  }
  if (ok) std::copy(aabb, aabb + 6, box);
  float cam[3], dir[3];
  gBodyKnown = sweepCamera(cam, dir);
  for (int k = 0; gBodyKnown && k < 6; k++) gBodyBox[k] = box[k] - cam[k % 3];
  return true;
}

/** 游戏不让放进 cell：是不是人站在里面。 */
bool standingIn(void *player, const schematic::Vec3i &cell) {
  float box[6];
  return bodyBox(player, box) && overlaps(box, cell);
}

/** 人怎么站的：碰撞箱和人自己的朝向（服务器按这个算方块朝哪边）；朝向读不出时用相机的。 */
se::Stance stanceOf(void *player) {
  se::Stance s;
  if (!bodyBox(player, s.box)) return s;
  const float *turn = playerFloats(player, 0x10);
  if (turn && std::isfinite(turn[0]) && std::isfinite(turn[1]) && std::fabs(turn[0]) < 91 && std::fabs(turn[1]) < 1e5f) {
    s.yaw = turn[1];
    s.known = true;
    return s;
  }
  float cam[3], dir[3];
  if (!sweepCamera(cam, dir)) return s;
  const auto yaw = yawOf(dir);
  s.known = yaw.has_value();
  s.yaw = yaw.value_or(0);
  return s;
}

/** 扫放还没按下去时（没有玩家）：按相机估，身体的范围用上次量的。 */
se::Stance stanceAt(const float cam[3], const float dir[3]) {
  se::Stance s;
  const auto yaw = yawOf(dir);
  s.known = yaw.has_value();
  s.yaw = yaw.value_or(0);
  constexpr float kBody[6] = {-0.3f, -1.62f, -0.3f, 0.3f, 0.18f, 0.3f};
  for (int k = 0; k < 6; k++) s.box[k] = cam[k % 3] + (gBodyKnown ? gBodyBox[k] : kBody[k]);
  return s;
}

/** 改不了方向时（服务器上）：现在这么站着，这格放下去方向是错的。 */
bool standsWrong(const Plan &plan, const schematic::Vec3i &c, const se::Stance &s) {
  if (!gProtect.load(std::memory_order_relaxed) || canFixFor(plan)) return false;
  const int i = expectedAt(plan, c.x, c.y, c.z);
  return i >= 0 && !se::looksRight(se::lookFor(plan.expected[std::size_t(i)]), s, c);
}

/** 这格刚才没放成，还不到再试的时候。人走开了（站在里面放不下的）、挪了大半格（别的）马上可以再试。 */
bool sweepSkipped(int x, int y, int z, std::int64_t now) {
  const auto it = gSweepSkip.find(cellKey(x, y, z));
  if (it == gSweepSkip.end() || now >= it->second.until) return false;
  const auto &s = it->second;
  float pos[3], dir[3];
  if (now - s.since < 300000000 || !sweepCamera(pos, dir)) return true;
  if (s.body && gBodyKnown) {
    float box[6];
    for (int k = 0; k < 6; k++) box[k] = pos[k % 3] + gBodyBox[k];
    return overlaps(box, {x, y, z});
  }
  const float dx = pos[0] - s.pos[0], dy = pos[1] - s.pos[1], dz = pos[2] - s.pos[2];
  return dx * dx + dy * dy + dz * dz < 0.75f * 0.75f;
}

/** 这格按了没放成：1、2、4、最多 8 秒内扫放不再为它按（见 sweepSkipped）；没对着的歇 0.7 秒。 */
void sweepSkip(const schematic::Vec3i &c, Miss why, std::int64_t now) {
  if (gSweepSkip.size() > 512)
    std::erase_if(gSweepSkip, [&](const auto &kv) { return now - kv.second.until > 60000000000LL; });
  auto &s = gSweepSkip[cellKey(c.x, c.y, c.z)];
  s.since = now;
  s.body = why == Miss::Body;
  float dir[3];
  if (!sweepCamera(s.pos, dir)) std::fill(s.pos, s.pos + 3, 0.0f);
  std::int64_t ms = 700;
  if (s.body) ms = 8000;
  else if (why != Miss::Gone) {
    s.fails = std::min(s.fails + 1, why == Miss::Item || why == Miss::Far ? 1 : 4); // 物品：换到快捷栏里就有了，每秒看一次
    ms = 500 << s.fails;
  }
  s.until = now + ms * 1000000;
}

/** 放下了一格：它和贴着它的六格都可以再试（人站在里面的除外）。 */
void sweepUnskip(const schematic::Vec3i &c) {
  if (gSweepSkip.empty()) return;
  gSweepSkip.erase(cellKey(c.x, c.y, c.z));
  for (const auto &d : se::kFaceDir)
    if (auto it = gSweepSkip.find(cellKey(c.x + d[0], c.y + d[1], c.z + d[2]));
        it != gSweepSkip.end() && !it->second.body)
      gSweepSkip.erase(it);
}

/** 投影里这格要的物品（"" 不要、不在投影里）。 */
std::string itemAt(const Plan &plan, const schematic::Vec3i &c) {
  const int i = expectedAt(plan, c.x, c.y, c.z);
  return i < 0 ? std::string()
               : schematic::itemAtHandFor(plan.expected[std::size_t(i)], server::creativeMode(), {}).first;
}

/** 插着蜡烛的蛋糕，蛋糕放好以后要的蜡烛（别的方块 ""）。 */
std::string candleFor(const schematic::BlockSpec &want) {
  return schematic::nextItemFor(want, "minecraft:cake", {}).first;
}

/** 这格要的物品背包里没有（或者刚才叫过、没拿到）。 */
bool lacksItem(const Plan &plan, const schematic::Vec3i &c, std::int64_t now) {
  const auto lacks = [&](const std::string &item) {
    if (item.empty()) return false;
    if (!server::carries(item).value_or(true)) return true;
    const auto it = gNoItem.find(item);
    return it != gNoItem.end() && now < it->second;
  };
  const int i = expectedAt(plan, c.x, c.y, c.z);
  return i >= 0 && (lacks(itemAt(plan, c)) || lacks(candleFor(plan.expected[std::size_t(i)])));
}

/** 手上的是不是投影里用得到的（空手也算）：是的话才替玩家换，剑、吃的、工具不动。 */
bool buildingItem(const Plan &plan, const std::string &held) {
  if (held.empty()) return true;
  if (gPlanItemsFor != plan.serial) {
    gPlanItemsFor = plan.serial;
    gPlanItems.clear();
    for (const auto &spec : plan.expected)
      for (auto item : {schematic::heldItemFor(spec, true).first, schematic::heldItemFor(spec, false).first, candleFor(spec)})
        if (!item.empty()) gPlanItems.emplace(schematic::idOf(item));
  }
  return gPlanItems.count(std::string(schematic::idOf(held))) > 0;
}

// 换物品的统计（状态行看的）：快捷栏直接切、叫服务器拿、拿来后放下、没拿到；最近一次不顺的原因
std::atomic<std::uint64_t> gPickAsks{0}, gPickArrived{0}, gPickMissed{0};
std::string gPickProblem; // gMutex
std::int64_t gSwitchBroken = 0; // 客户端线程：改了客户端选的格子手上却没变：到这个时间前不这样切
bool switchBroken() { return nowNs() < gSwitchBroken; }

void pickProblem(std::string why) {
  std::lock_guard lock(gMutex);
  gPickProblem = std::move(why);
}

/** 叫服务器那边拿的没到手（背包里没有？）：不再等，4 秒内扫放不为要它的格子按。 */
void pendingMissed(std::int64_t now) {
  gPendingSet = false;
  gPickMissed++;
  if (gNoItem.size() > 64) std::erase_if(gNoItem, [&](const auto &kv) { return kv.second < now; });
  gNoItem[gPending.item] = now + 4000000000;
  pickProblem("没拿到" + schematic::displayName(gPending.item, true) + "（背包里没有？）");
}

bool objectPtr(std::uintptr_t p) { return untag(p) >= 0x10000 && (p & 7) == 0; }

/** 客户端玩家的 PlayerInventory（布局是服务器那边找到的，同一个类），不对 0。 */
std::uintptr_t clientInventory(void *player, const server::HotbarLayout &layout) {
  if (!player) return 0;
  const auto inv = *reinterpret_cast<const std::uintptr_t *>(reinterpret_cast<std::uintptr_t>(player) + layout.supplies);
  if (!objectPtr(inv) || *reinterpret_cast<const std::uintptr_t *>(inv) != layout.invVt) return 0;
  if (*reinterpret_cast<const std::uint8_t *>(inv + layout.container) != 0) return 0; // 不是背包（打开了别的容器）
  return inv;
}

/** 单人：客户端选着快捷栏的第几格；读不了 -1。 */
int clientSelected(void *player) {
  if (!server::inLocalWorld() || !player || !clientSide(player)) return -1;
  const auto layout = server::hotbarLayout();
  if (!layout) return -1;
  const auto inv = clientInventory(player, *layout);
  return inv ? *reinterpret_cast<const std::int32_t *>(inv + layout->selected) : -1;
}

/** 单人：手上这一格刚点出去了，服务器收到之前那边别把这一格换成别的。 */
void slotClicked(void *player) { server::hotbarSlotUsed(clientSelected(player)); }

/** 单人：手上看着是 held，服务器那边这一格已经换成别的了（客户端还没收到）：现在点出去会被退回来。 */
bool handOutdated(void *player, const std::string &held) {
  if (held.empty()) return false;
  const int slot = clientSelected(player);
  return slot >= 0 && !server::hotbarSlotAgrees(slot, held);
}

/** 客户端玩家的快捷栏里放着 item 的格子（0-8）；没有 -1，读不了 -2。拿着 gReadMutex。 */
int clientHotbarSlot(void *player, const std::string &item) {
  if (!server::inLocalWorld()) server::learnHotbarLayout(player); // 联机：布局从客户端玩家读
  const auto layout = server::hotbarLayout();
  if (!layout) return -2;
  const auto rd = [](std::uintptr_t a) { return *reinterpret_cast<const std::uintptr_t *>(a); };
  const auto inv = clientInventory(player, *layout);
  if (!inv) return -2;
  const auto q = rd(inv + layout->invField);
  if (!objectPtr(q)) return -2;
  const auto b = rd(q + layout->vec), e = rd(q + layout->vec + 8);
  if (!objectPtr(b) || e < b + 9 * layout->stride) return -2;
  for (int i = 0; i < 9; i++) {
    const auto stack = b + std::size_t(i) * layout->stride;
    if (rd(stack) != layout->stackVt) return -2;
    if (itemName(reinterpret_cast<const void *>(stack)) == item) return i;
  }
  return -1;
}

/**
 * 单人：快捷栏第 slot 格，客户端和服务器那边一起切（客户端接着发的点击就用它）。联机只切客户端：点击里带着
 * 选的格子和手上的物品，服务器照它换。切完手上不是 item 就切回去，过一阵再这样切。
 */
bool switchHotbar(const Ctx &c, int slot, const std::string &item) {
  const auto layout = server::hotbarLayout();
  if (!layout) return false;
  const auto inv = clientInventory(c.player, *layout);
  if (!inv) return false;
  auto *selected = reinterpret_cast<std::int32_t *>(inv + layout->selected);
  const std::int32_t before = *selected;
  if (before < 0 || before >= 9) return false;
  // 服务器那边刚换过这一格（提前放进快捷栏、拿过来的），客户端看到的还是旧的：这时切过去，放下的是服务器那格的东西
  const bool local = server::inLocalWorld();
  if (local && !server::hotbarSlotAgrees(slot, item)) return false;
  if (local && !server::setServerSelected(slot)) return false;
  // 联机：按那一格的键，游戏自己切、自己告诉服务器；按不了（或没切成）再直接改选着的格子
  if (local || !input::pressSlot(slot) || *selected != slot) *selected = slot;
  if (heldName(c.player, 0) == item) {
    gSwitches++;
    return true;
  }
  *selected = before;
  if (local) server::setServerSelected(before);
  gSwitchBroken = nowNs() + 20000000000;
  pickProblem("快捷栏直接切没用（改了选的格子手上没变），先用服务器换");
  return false;
}

/** 把 item 换到手上：快捷栏里有就马上切（true）；没有就叫服务器那边拿（false，过一会儿再看）。 */
bool bringToHand(const Ctx &c, const std::string &item, std::int64_t now) {
  int slot = -1;
  if (!switchBroken()) {
    std::lock_guard lock(gReadMutex);
    ensureMap();
    slot = clientHotbarSlot(c.player, item);
  }
  if (slot == -2) pickProblem("读不了快捷栏，改用服务器换");
  if (slot >= 0 && switchHotbar(c, slot, item)) return true;
  if (item != gPickAsked || now - gPickAskedAt > 400000000) {
    server::requestSelect(item);
    gPickAsked = item;
    gPickAskedAt = now;
    gPickAsks++;
  }
  return false;
}

enum class Pick : std::uint8_t { None, Switched, Waiting };

/** d 要的物品不在手上、能替玩家换时换上：Switched 已经在手上了，Waiting 等服务器那边拿过来。 */
Pick pickFor(const Ctx &c, const Plan &plan, const se::Decision &d, const std::string &held, std::int64_t now) {
  if (!gPick.load(std::memory_order_relaxed) || d.palette < 0 || d.item.empty()) return Pick::None;
  if (d.item == held && !(d.action == se::Action::Redirect && handOutdated(c.player, held))) return Pick::None;
  // 创造里耕地、土径是单独的物品：手上的泥土也放得进去，能换成它就换
  const bool better = d.action == se::Action::Redirect && server::creativeMode() && server::inLocalWorld();
  if (!d.wantsItem() && !better && d.item != held) return Pick::None;
  if (schematic::isEntityItem(d.item) || d.item.find("bucket") != std::string::npos) return Pick::None;
  if (!buildingItem(plan, held)) return Pick::None;
  if (!server::inLocalWorld()) { // 联机：只能切快捷栏里的
    if (bringToHand(c, d.item, now)) return Pick::Switched;
    pickProblem("快捷栏里没有" + schematic::displayName(d.item, true) + "（联机时只能用快捷栏里的）");
    return Pick::None;
  }
  if (!server::hotbarLayout()) { // 服务器那边还没读到背包：换不了，照以前的拦下提示
    pickProblem("还没读到背包（等一会儿，或打开「自动拿方块」试试）");
    return Pick::None;
  }
  if (!server::carries(d.item).value_or(true)) { // 背包里没有：不用等，马上提示
    pickProblem("背包里没有" + schematic::displayName(d.item, true));
    return Pick::None;
  }
  if (bringToHand(c, d.item, now)) return Pick::Switched;
  if (gPendingSet && gPending.item == d.item) {
    if (now - gPending.at > 1000000000) {
      pendingMissed(now); // 叫拿了一秒还没到手：照以前的拦下提示
      return Pick::None;
    }
    gPending.target = d.target, gPending.palette = d.palette; // 还在等同一种：只换要放的格子
    return Pick::Waiting;
  }
  gPending = {d.target, d.palette, d.item, now};
  gPendingSet = true;
  return Pick::Waiting;
}

/** 我们按的这一下没放成 d.target：记下原因，扫放过一会儿再试；人挡着的、游戏不让放的提示一下。 */
Miss missed(const Ctx &c, const se::Decision &d, std::int64_t now) {
  Miss why = Miss::Item;
  if (d.action == se::Action::Redirect) why = standingIn(c.player, d.target) ? Miss::Body : Miss::Refused;
  else if (d.why == se::Why::WaitSupport || d.why == se::Why::WrongHalf) why = Miss::Wait;
  else if (d.why == se::Why::FaceBed) why = Miss::Bed;
  else if (d.why == se::Why::NoFace) why = Miss::Turned;
  else if (d.why == se::Why::Stand) why = Miss::Stand;
  else if (d.why == se::Why::Sneak) why = Miss::Sneak;
  else if (d.why == se::Why::TooFar) why = Miss::Far;
  else if (d.why == se::Why::Dry) why = Miss::Dry;
  else if (d.why == se::Why::NoFloor) why = Miss::NoFloor;
  else if (d.why == se::Why::NoCeiling) why = Miss::NoCeiling;
  else if (d.why == se::Why::NoSupport) why = Miss::NoSupport;
  countMiss(d.target, why);
  sweepSkip(d.target, why, now);
  if (why == Miss::Body) note(d, se::Why::InBody, false);
  else if (why == Miss::Refused) note(d, se::Why::Refused, false);
  else if ((why == Miss::Turned || why == Miss::Sneak) &&
           gSweepSkip[cellKey(d.target.x, d.target.y, d.target.z)].fails == 1)
    note(d, d.why, false); // 每格说一次
  return why;
}

/** 我们按的使用键、记着的格子：物品到手了就放进去。 */
bool placePending(void *gm, const Ctx &c, const Plan &plan, std::uint8_t hand, bool sim, std::int64_t now) {
  if (!gPendingSet) return false;
  if (now - gPending.at > 1500000000) {
    pendingMissed(now);
    return false;
  }
  if (heldName(c.player, hand) != gPending.item) { // 还没到手；到了快捷栏、手上又换成别的了（接着点了别处）就切过去
    int slot = -1;
    if (hand == 0 && !switchBroken()) {
      std::lock_guard lock(gReadMutex);
      ensureMap();
      slot = clientHotbarSlot(c.player, gPending.item);
    }
    if (slot < 0 || !switchHotbar(c, slot, gPending.item)) return false;
  }
  gPendingSet = false;
  std::optional<se::Click> click;
  {
    std::lock_guard lock(gReadMutex);
    ensureMap();
    const auto &t = gPending.target;
    if (gPending.palette < 0 || expectedAt(plan, t.x, t.y, t.z) != gPending.palette) return false;
    const auto there = blockAt(c, t.x, t.y, t.z);
    if (se::needAt(plan.expected[std::size_t(gPending.palette)], there, gPending.item, server::creativeMode()).item !=
        gPending.item)
      return false; // 那格已经放好了、换成别的了
    click = clickFor(c, plan, t, gPending.palette, gPending.item);
  }
  if (click && click->early && now - gPending.at < 1200000000) { // 要点的那块还在变：过一下再按
    gPendingSet = true;
    return false;
  }
  gPickArrived++;
  se::Decision d;
  d.target = gPending.target;
  d.palette = gPending.palette;
  d.item = gPending.item;
  if (!click) {
    d.why = se::Why::NoSupport;
    missed(c, d, now);
    return false;
  }
  d.action = se::Action::Redirect;
  d.click = *click;
  const bool r = redirect(gm, c, plan, d, hand, sim);
  if (r) gHoldLast = now, placedUnderRestriction(d.target);
  else missed(c, d, now);
  return r;
}

bool handPlace(void *gm, const Ctx &c, const Plan &plan, std::uint8_t hand, bool sim, std::int64_t now);

/**
 * 扫放的这一下当作点向屏幕中间（相机的射线，和白框一样远）：和看要不要按的是同一条线，不用 HitResult（手机上它跟着
 * 手指，没按着时是旧的）。手上是矿车这类时 false。
 */
bool sweepQuery(const Ctx &c, se::Query &q, std::uint8_t hand) {
  float pos[3], dir[3];
  if (!sweepCamera(pos, dir)) return false;
  const auto cells = render::rayCells({pos[0], pos[1], pos[2]}, {dir[0], dir[1], dir[2]}, lookReach(), 64);
  for (std::size_t i = 1; i < cells.size(); i++) q.ray.push_back({cells[i].x, cells[i].y, cells[i].z}); // 眼睛那格不算
  if (q.ray.empty()) return false;
  std::copy(pos, pos + 3, q.from);
  std::copy(dir, dir + 3, q.dir);
  q.hitBlock = false;
  q.redirectOnly = true; // 只放投影里缺的，别的一律不做
  q.patient = true;      // 方向放不对、先放旁边一格就对的，先放旁边的
  q.untapped = true;     // 方向一定会错的不替玩家放
  q.held = heldName(c.player, hand);
  return !schematic::isEntityItem(q.held);
}

/**
 * 扫放这一下怎么放：屏幕中间的射线先穿过的投影里缺的那格（不找旁边的），手上不是要的就换上（快捷栏里有的
 * 马上切）。投影外面、对着箱子、手上是吃的这些都不照原样做。
 */
se::Decision sweepDecision(const Ctx &c, const Plan &plan, std::uint8_t hand, std::int64_t now, bool &waiting) {
  waiting = false;
  se::Query q;
  if (!sweepQuery(c, q, hand)) return {};
  std::vector<schematic::Vec3i> passed; // 这一下先不放的（要等旁边那格）：射线接着往后找
  const auto stance = stanceOf(c.player);
  const auto skip = [&](int x, int y, int z) {
    return sweepSkipped(x, y, z, now) || lacksItem(plan, {x, y, z}, now) || standsWrong(plan, {x, y, z}, stance) ||
           std::find(passed.begin(), passed.end(), schematic::Vec3i{x, y, z}) != passed.end();
  };
  // 点过却没留下的格子：这次别点上次点的那些方块
  const auto avoidFor = [&](const se::Decision &t) {
    const auto it = gSweepTried.find(cellKey(t.target.x, t.target.y, t.target.z));
    if (it != gSweepTried.end() && it->second.times >= 1 && it->second.rest == t.click.rest && now - it->second.at < kTriedNs)
      q.avoid = it->second.supports;
  };
  auto d = decideFor(c, plan, q, true, skip);
  if (d.action == se::Action::Redirect && q.avoid.empty()) {
    avoidFor(d);
    if (!q.avoid.empty()) {
      auto other = decideFor(c, plan, q, true, skip);
      if (other.action == se::Action::Redirect && other.target == d.target) d = std::move(other);
      else q.avoid.clear(); // 能点的都点过了：还照原来的点
    }
  }
  // 现在放不下的（方向一定会错的也是）：要等旁边那格的，旁边那格马上能放（物品在手上或快捷栏里）就先放它；不然这一下
  // 不白按，放射线后面的
  const auto ready = [](const se::Decision &x) {
    return (x.action == se::Action::Redirect && !x.click.early) || x.wantsItem();
  };
  std::optional<std::pair<se::Query, se::Decision>> waits; // 射线上第一个放不下的
  for (int i = 0; i < 6 && d.palette >= 0 && !ready(d); i++) {
    if (firstInstead(c, plan, q, d, skip, true)) break;
    if (!waits) waits.emplace(q, d);
    passed.push_back(d.target);
    q.avoid.clear();
    d = decideFor(c, plan, q, true, skip);
  }
  if (waits && !(d.palette >= 0 && ready(d))) {
    // 后面没有别的能放：不干等。旁边那格要的从背包拿来放；它也放不了的，单人就先放下，方向放好了再改
    passed.clear();
    q = std::move(waits->first);
    d = std::move(waits->second);
    if (!firstInstead(c, plan, q, d, skip) && d.why == se::Why::WaitSupport) {
      q.patient = false;
      d = decideFor(c, plan, q, true, skip);
    }
  }
  if (hand == 0) switch (pickFor(c, plan, d, q.held, now)) {
    case Pick::Waiting: waiting = true; return {};
    case Pick::Switched:
      q.held = d.item;
      d = decideFor(c, plan, q, true, skip);
      break;
    default: break;
    }
  return d;
}

/** 扫放按的那一下：照准星现在对着的放。 */
bool sweepPlace(void *gm, const Ctx &c, const Plan &plan, std::uint8_t hand, bool sim, std::int64_t now) {
  bool waiting;
  const auto d = sweepDecision(c, plan, hand, now, waiting);
  if (waiting) return false; // 叫服务器拿了：到手后「拿到后放」那一下放
  if (d.action == se::Action::Redirect && d.click.early) { // 要点的那块刚放下、还在变：马上再看，不算没放成
    gSweepAimSet = false;
    return false;
  }
  const bool r = d.action == se::Action::Redirect && redirect(gm, c, plan, d, hand, sim);
  if (r) {
    gHoldLast = now;
    gSwept++;
    // 记下点的哪个方块：这格要是过一会儿还缺着（sweepWants 又看中它），下次换一个点
    if (gSweepTried.size() > 4096) gSweepTried.clear();
    auto &t = gSweepTried[cellKey(d.target.x, d.target.y, d.target.z)];
    if (std::exchange(t.rest, d.click.rest) != d.click.rest || now - t.at > kTriedNs) t.times = 0, t.supports.clear();
    t.at = now;
    if (std::find(t.supports.begin(), t.supports.end(), d.click.support) == t.supports.end())
      t.supports.push_back(d.click.support);
    if (++t.times >= 2) {
      gSweepLost++;
      std::string what = "?";
      if (!d.click.air) {
        std::lock_guard read(gReadMutex);
        ensureMap();
        if (const auto n = blockAt(c, d.click.support.x, d.click.support.y, d.click.support.z)) what = *n;
      }
      static constexpr const char *kFace[] = {"底面", "顶面", "北面", "南面", "西面", "东面"};
      std::lock_guard lock(gMutex);
      gSweepLostNote = schematic::displayName(d.item, true) + " " + std::to_string(d.target.x) + "," + std::to_string(d.target.y) + "," +
                       std::to_string(d.target.z) + "：点的是" +
                       (d.click.air ? std::string("这格本身（空中放）")
                                    : what + " 的" + kFace[std::clamp(d.click.face, 0, 5)]);
    }
    if (t.times >= 4) { // 换了几种点法都没留下：先放别的
      countMiss(d.target, Miss::Lost);
      sweepSkip(d.target, Miss::Lost, now);
      t.times = 0;
      t.supports.clear();
    }
  } else if (d.palette >= 0) {
    const Miss why = missed(c, d, now);
    if (gSweepAimSet && gSweepAim != d.target) sweepSkip(gSweepAim, why, now);
  } else if (gSweepAimSet) { // 世界里那格已经有方块了（刚放好还没读到），或者前面有投影外面的方块挡着
    countMiss(gSweepAim, Miss::Gone);
    sweepSkip(gSweepAim, Miss::Gone, now);
  }
  gSweepAimSet = false;
  return r;
}

/** 这次 buildBlock / useItem 是我们按的使用键引起的：照它来放（不照准星），true 时 r 是结果。 */
bool ourTap(void *gm, const Ctx &c, const Plan &plan, std::uint8_t hand, bool sim, bool &r) {
  const std::int64_t now = nowNs();
  gCallAt = now;
  const Tap tap = gTap.exchange(Tap::None);
  if (now - gTapAt.load() > 250000000) return false; // 太久了：不是它引起的
  gTapConsumed = true;
  switch (tap) {
  case Tap::Hand: r = handPlace(gm, c, plan, hand, sim, now); break;
  case Tap::Sweep: r = sweepPlace(gm, c, plan, hand, sim, now); break;
  default: r = placePending(gm, c, plan, hand, sim, now); break;
  }
  return true;
}

/** 我们按的使用键引起的这一下（轻松放置开没开都算）：照它放，不照准星，也不做原来的事。 */
bool tapDetour(void *gm, std::uint8_t hand, bool sim, bool &r) {
  if (tBusy || gTap.load(std::memory_order_relaxed) == Tap::None) return false;
  Ctx c;
  const auto plan = currentPlan();
  if (!plan || !plan->structure || !context(gm, c)) return false; // 服务器那边的
  Busy busy;
  return ourTap(gm, c, *plan, hand, sim, r);
}

/** 照原样放（轻松放置关着、没有投影）：放置限制不让放就不放（check：不是我们自己调的）。 */
bool vanillaPlace(void *gm, const BlockPos *pos, std::uint8_t face, std::uint8_t hand, bool sim, bool hold,
                  std::int64_t now, bool check) {
  const auto orig = &callBuild;
  if (!due(false, hold, now)) return false;
  std::optional<schematic::Vec3i> cell; // 放置限制开着：放到哪一格
  if (check && gRestrict.load(std::memory_order_relaxed) && pos && face <= 5) {
    Ctx c;
    if (context(gm, c))
      if (const auto held = heldName(c.player, hand); !held.empty()) cell = placedCell(c, *pos, face, held);
    if (cell && restricted(*cell, face, hold)) return false;
  }
  const bool r = orig(gm, pos, face, hand, sim);
  if (r && cell) placedUnderRestriction(*cell);
  return r;
}

/** 射线从哪一面穿进 cell（对着空中点到那格时，点的就算这一面）；射线没穿过它时是 click。 */
std::uint8_t sideSeen(const se::Query &q, const schematic::Vec3i &cell, int click) {
  const auto at = std::find(q.ray.begin(), q.ray.end(), cell);
  if (at == q.ray.end()) return std::uint8_t(std::clamp(click, 0, 5));
  const schematic::Vec3i from = at != q.ray.begin() ? *std::prev(at)
                                                    : schematic::Vec3i{int(std::floor(q.from[0])), int(std::floor(q.from[1])),
                                                                       int(std::floor(q.from[2]))};
  if (from.y != cell.y) return from.y < cell.y ? 0 : 1;
  if (from.z != cell.z) return from.z < cell.z ? 2 : 3;
  return from.x < cell.x ? 4 : 5;
}

/** 放置限制不让放的格子：不放，要的物品也不去拿。手上拿着吃的、工具时不管。 */
bool restrictedTarget(const Plan &plan, const se::Query &q, const se::Decision &d, std::uint8_t face, bool hold) {
  return (d.action == se::Action::Redirect || (d.wantsItem() && buildingItem(plan, q.held))) &&
         restricted(d.target, face, hold);
}

/** 玩家自己点的、游戏没让放：说一声为什么。 */
void noteRefused(const Ctx &c, const se::Decision &d) {
  note(d, standingIn(c.player, d.target) ? se::Why::InBody : se::Why::Refused);
}

/** 手指真的点着的那块（q.hit）会不会打开、切换。foot：它那格；门的上半是下半那格（刚放下的记的是下半）。 */
se::Reacts touched(const Ctx &c, se::Query &q, schematic::Vec3i &foot) {
  q.sneakClicks = sneakClicks();
  q.sneaking = sneaking(c.player);
  foot = q.hit;
  std::lock_guard lock(gReadMutex);
  ensureMap();
  const auto b = blockAt(c, q.hit.x, q.hit.y, q.hit.z);
  const auto r = se::opens(q, b);
  if (r != se::Reacts::No && b.states && b.states->count("door_hinge_bit"))
    if (const auto it = b.states->find("upper_block_bit"); it != b.states->end())
      foot.y -= it->second == schematic::StateValue(std::int32_t(1));
  return r;
}

/** 点了一个方块，手上的要放上去：照原样放、放到投影要的那格，或者不放。 */
bool build(void *gm, const BlockPos *pos, std::uint8_t face, std::uint8_t hand, bool sim) {
  const auto orig = &callBuild;
  if (bool r; tapDetour(gm, hand, sim, r)) return r;
  const bool hold = std::exchange(tHold, false);
  const std::int64_t now = hold ? tHoldNow : nowNs();
  if (tBusy || !gOn.load(std::memory_order_relaxed) || !pos || face > 5)
    return vanillaPlace(gm, pos, face, hand, sim, hold, now, !tBusy);
  Busy busy;
  Ctx c;
  const auto plan = currentPlan();
  if (!plan || !plan->structure || !context(gm, c)) return vanillaPlace(gm, pos, face, hand, sim, hold, now, true);
  gCallAt = now;
  pressSeen(now, hold ? Press::Held : Press::Down);
  se::Query q;
  q.ray = rayOf(c, q.from, q.dir);
  q.hitBlock = true;
  q.hit = {pos->x, pos->y, pos->z};
  q.hitFace = face;
  q.held = heldName(c.player, hand);
  schematic::Vec3i foot;
  // 点着的方块自己来：打开、切换。不是放方块，后面那些放好了才记的都不记
  const auto useIt = [&] {
    if (!due(false, hold, now)) return false;
    gPressPlanned = false, gPressUsed = true;
    const bool r = orig(gm, pos, face, hand, sim);
    if (r) gHoldLast = now; // 按着不放：和游戏自己一样，隔 0.2 秒才算下一次
    return r;
  };
  // 矿车、盔甲架这类：点到投影里那个实体的铁轨 / 脚下；附近没有就照原样，不拦（放好了还没松开的不算）
  if (schematic::isEntityItem(q.held)) {
    const auto t = findEntityTarget(c, plan, q.held);
    if (t && !hold && touched(c, q, foot) == se::Reacts::Yes && !findEntityTarget(c, plan, q.held, true)) return useIt();
    if (!t) {
      if (hold && gPressPlanned && gProtect.load(std::memory_order_relaxed)) return false;
      return !due(false, hold, now) ? false : orig(gm, pos, face, hand, sim);
    }
    if (!due(true, hold, now)) return false;
    const bool r = placeEntity(gm, c, *t, hand, sim);
    if (r) gHoldLast = now, gPressPlanned = true;
    return r;
  }
  auto d = decideFor(c, *plan, q);
  if (!hold && rereadNow()) {
    q.held = heldName(c.player, hand);
    d = decideFor(c, *plan, q);
  }
  bool exact = false; // q 的射线只到定好的那格：再看时不找它旁边的
  if (!hold) {
    // 手指点着箱子、门、拉杆这类：就是要用它，屏幕中间对着缺的格子也一样。手上是投影里用得到的，手指和它之间又隔着
    // 投影里缺的格子时，才是要放那一格
    if (const auto r = touched(c, q, foot); r != se::Reacts::No) {
      auto own = q; // 照手指的射线看，到点着的那块为止
      double reach = 0;
      own.ray.clear();
      if (hitLine(c, own.from, own.dir, reach)) own.ray = cellsAlong(own.from, own.dir, reach);
      own.ray.erase(std::find(own.ray.begin(), own.ray.end(), own.hit), own.ray.end());
      if (justPlaced(own.ray, foot)) { // 看着就放的刚放好，这一下才点到（来不及不点）：不点开
        gExtraTaps++;
        gPressPlanned = true;
        return false;
      }
      if (r == se::Reacts::Yes) {
        if (!buildingItem(*plan, q.held)) return useIt();
        auto od = decideFor(c, *plan, own, true);
        if (!od.onRay) return useIt();
        if (!d.onRay) q = std::move(own), d = std::move(od), exact = true;
      }
    }
  } else if (gPressUsed && (d.onRay || d.palette >= 0)) {
    return false; // 开了门还没松开，准星又对着缺的格子
  }
  if (d.onRay || d.palette >= 0) gPressPlanned = true;
  if (firstInstead(c, *plan, q, d)) exact = true; // 换成旁边那格了
  if (restrictedTarget(*plan, q, d, face, hold)) return false;
  if (hand == 0) switch (pickFor(c, *plan, d, q.held, now)) {
    case Pick::Waiting: return false; // 到手后按一下使用键放
    case Pick::Switched: // 快捷栏里的已经切到手上：照新拿的再看一遍，这一下就放
      q.held = d.item;
      d = decideFor(c, *plan, q, exact);
      if (d.action == se::Action::Vanilla && !d.onRay) return false; // 为它换的那格又不放了：不照原版放到别处
      if (restrictedTarget(*plan, q, d, face, hold)) return false; // 换到手后看中的可能是另一格
      break;
    default: break;
    }
  // 放了就记下时间：下一个（按住的、点的、对着空中的）隔一拍再放
  auto stamp = [&](bool placed) {
    if (placed) gHoldLast = now;
    return placed;
  };
  switch (d.action) {
  case se::Action::Redirect:
    if (!due(true, hold, now)) return false;
    if (hold && d.click.early) return false; // 点的那块还在变：按着的过一帧再来（自己点的不拦，手没那么快）
    if (stamp(redirect(gm, c, *plan, d, hand, sim))) {
      placedUnderRestriction(d.target);
      return gPressPlanned = true;
    }
    if (!hold) noteRefused(c, d);
    return false;
  case se::Action::Block:
    // 锄头耕地、打火石点火、剪刀剪南瓜，拿着剑、食物点一下……不是往格子里放：照原样用。用不上，准星又正对着缺的格子
    // 时才说那格要什么
    if (se::usedOnBlocks(q.held)) {
      if (due(false, hold, now) && orig(gm, pos, face, hand, sim)) return true;
      if (!d.onRay) return false;
    }
    if (!hold) note(d, d.why); // 按住时每帧都会来一次：只算按下去那一下
    return false;
  default: break;
  }
  // 按着往投影里放，扫过箱子、活板门、拉杆：不去点开。一开始就是点着门按下的，还按着它：和游戏自己一样
  if (hold && (gPressPlanned || gPressUsed))
    if (const auto r = touched(c, q, foot); r != se::Reacts::No) return gPressUsed && r == se::Reacts::Yes ? useIt() : false;
  // 照原样放的（准星正对着要放的格子、点着箱子漏斗这类方块放的……）：放进投影里的格子和改道放的同一个节奏，
  // 也改方向
  int cellIdx = -1; // 手上的是那格要的：调色板序号
  int rest = 0;     // 放下这个以后那格还差几个
  bool inPlan = false; // 放进投影里的格子（手上的东西对不对都算）
  schematic::Vec3i cell{};
  if (!q.held.empty()) {
    cell = placedCell(c, *pos, face, q.held);
    cellIdx = expectedAt(*plan, cell.x, cell.y, cell.z);
    inPlan = cellIdx >= 0;
    if (inPlan) {
      std::lock_guard lock(gReadMutex);
      const auto need = se::needAt(plan->expected[std::size_t(cellIdx)], blockAt(c, cell.x, cell.y, cell.z), q.held, q.creative);
      if (need.item == q.held) rest = need.left - 1;
      else cellIdx = -1;
    }
  }
  if (hold && gPressUsed && inPlan) return false; // 开了门还没松开
  // 冲着投影里的格子按的：看着就放的刚放好它、游戏不再放，也一样。不然按着的下一下点到刚放好的那块，放到投影外面去
  if (inPlan && !hold) gPressPlanned = true;
  // 要放到投影外面：拿到物品自动放的、看着就放的刚放好，这一下才点到（来不及不点）；或者按着放投影里的、放完了
  // 还没松开，开了门还没松开。都不是想在外面多放一块
  if (!inPlan && gProtect.load(std::memory_order_relaxed) && !q.held.empty() && buildingItem(*plan, q.held) &&
      (hold ? gPressPlanned || gPressUsed : justPlaced(q.ray, q.hit))) {
    if (!hold) gExtraTaps++, gPressPlanned = true; // 手指抬起来以前也不放
    return false;
  }
  if (inPlan && putUnseen(cell)) { // 刚放的还没显示出来
    if (!hold) gExtraTaps++;
    return false;
  }
  if (!due(cellIdx >= 0, hold, now)) return false;
  if (!q.held.empty() && restricted(cell, face, hold)) return false;
  if (hold && inPlan) {
    std::lock_guard lock(gReadMutex);
    if (perhapsChanged(c, *plan, {pos->x, pos->y, pos->z})) return false;
  }
  const bool r = orig(gm, pos, face, hand, sim);
  if (r && !q.held.empty()) placedUnderRestriction(cell);
  if (r && inPlan) {
    gPressPlanned = true;
    sweepUnskip(cell);
    std::lock_guard lock(gMutex);
    if (rest <= 0) notePlacedLocked(cell, cellIdx >= 0 ? &plan->expected[std::size_t(cellIdx)] : nullptr);
  }
  const bool fixing = cellIdx >= 0 && rest <= 0 && queueFix(*plan, cell, cellIdx);
  if (r && !q.held.empty()) justPut(cell, fixing, q.held);
  return stamp(r);
}

/** 对着空中用手上的：准星前面有投影要的格子就放。 */
bool useInAir(void *gm, void *stack, std::uintptr_t a2, std::uintptr_t a3) {
  const auto orig = reinterpret_cast<UseItemFn>(original(gUseOrig));
  if (bool r; tapDetour(gm, 0, false, r)) return r;
  if (tBusy || !gOn.load(std::memory_order_relaxed)) return orig(gm, stack, a2, a3);
  Busy busy;
  Ctx c;
  const auto plan = currentPlan();
  if (!plan || !plan->structure || !context(gm, c)) return orig(gm, stack, a2, a3);
  std::int32_t type;
  std::memcpy(&type, c.hr + kHrType, sizeof(type));
  if (type == 0) return orig(gm, stack, a2, a3); // 点中方块走 buildBlock
  gCallAt = nowNs();
  const bool held = pressSeen(gCallAt, Press::Air);
  if (gPressUsed) return orig(gm, stack, a2, a3); // 开了门还没松开，准星从打开的门里看出去了
  se::Query q;
  q.ray = rayOf(c, q.from, q.dir);
  q.hitBlock = false;
  q.held = stackName(stack);
  if (schematic::isEntityItem(q.held)) {
    const auto t = findEntityTarget(c, plan, q.held);
    if (!t) return orig(gm, stack, a2, a3);
    const std::int64_t now = nowNs();
    if (!due(true, false, now)) return false;
    const bool r = placeEntity(gm, c, *t, 0, false);
    if (r) gHoldLast = now, gPressPlanned = true;
    return r;
  }
  q.redirectOnly = true; // 吃东西、扔东西照旧
  auto d = decideFor(c, *plan, q);
  if (rereadNow()) {
    q.held = stackName(stack);
    d = decideFor(c, *plan, q);
  }
  if (d.onRay || d.palette >= 0) gPressPlanned = true;
  const bool exact = firstInstead(c, *plan, q, d); // 换成旁边那格了：射线只有它
  if (restrictedTarget(*plan, q, d, sideSeen(q, d.target, d.click.face), held)) return false;
  switch (pickFor(c, *plan, d, q.held, nowNs())) {
  case Pick::Waiting: return false;
  case Pick::Switched:
    q.held = d.item;
    d = decideFor(c, *plan, q, exact);
    if (restrictedTarget(*plan, q, d, sideSeen(q, d.target, d.click.face), held)) return false;
    break;
  default: break;
  }
  if (d.action == se::Action::Redirect) {
    const std::int64_t now = nowNs();
    if (gAirLast && now - gAirLast < 1000000000) {
      gAirGapMs = gAirGapMs > 0 ? gAirGapMs * 0.8 + double(now - gAirLast) / 1e6 * 0.2 : double(now - gAirLast) / 1e6;
      gAirGapShow.store(int(gAirGapMs + 0.5), std::memory_order_relaxed);
    }
    gAirLast = now;
    // 和点方块放的同一个节奏：设得比游戏自己的快时，游戏「对着空中用过后 0.2 秒内不理」也去掉
    const bool ready = due(true, false, now) && !(held && d.click.early);
    const bool r = ready && redirect(gm, c, *plan, d, 0, false);
    if (r) gHoldLast = now, gPressPlanned = true, placedUnderRestriction(d.target);
    else if (ready) noteRefused(c, d);
    if (gHoldMs.load(std::memory_order_relaxed) > 0) input::letUseThrough();
    return r;
  }
  if (d.palette >= 0 && d.why != se::Why::None && d.why != se::Why::WrongItem && buildingItem(*plan, q.held)) note(d, d.why);
  return orig(gm, stack, a2, a3);
}

bool buildDetour(void *gm, const BlockPos *pos, std::uint8_t face, std::uint8_t hand, bool sim) {
  return guarded("放方块", false, [&] { return build(gm, pos, face, hand, sim); });
}

bool useItemDetour(void *gm, void *stack, std::uintptr_t a2, std::uintptr_t a3) {
  return guarded("使用物品", false, [&] { return useInAir(gm, stack, a2, a3); });
}

/**
 * 按住放置键：游戏每隔 200 毫秒才调一次 buildBlock。有投影时让它每次都调（mLastBuildTime 清零），
 * 放不放由 buildDetour 按节奏定：放进投影里的（改道的、照原样的）都按设的速度，放到投影外面的还是游戏
 * 自己的 200 毫秒。放了的话游戏会记下新的时间，没放就改回去。
 */
void continueDetour(void *gm, const BlockPos *pos, std::uint8_t face, std::uint8_t hand, float scale) {
  const auto orig = &callContinue;
  struct Cont {
    Cont() { tCont = true; }
    ~Cont() { tCont = false; }
  } cont;
  // 我们按的那一下还没松开：那一下已经处理过了，不再放；不然就是玩家自己按住的
  const auto t = nowNs();
  if (t - gTapAt.load(std::memory_order_relaxed) < 200000000) return;
  gUserHoldAt = t;
  const int ms = gHoldMs.load(std::memory_order_relaxed);
  if (tBusy || !gOn.load(std::memory_order_relaxed) || ms <= 0 || !gm || !pos) return orig(gm, pos, face, hand, scale);
  bool planned;
  {
    std::lock_guard lock(gMutex);
    planned = gPlan && gPlan->structure;
  }
  void *player = *reinterpret_cast<void **>(reinterpret_cast<std::uintptr_t>(gm) + 8);
  if (!planned || !player || !clientSide(player))
    return orig(gm, pos, face, hand, scale);
  const std::int64_t now =
      std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
  auto *last = reinterpret_cast<std::int64_t *>(reinterpret_cast<std::uintptr_t>(gm) + kLastBuildTimeOff);
  const std::int64_t saved = *last;
  *last = 0;
  tHold = true;
  tHoldNow = now;
  orig(gm, pos, face, hand, scale);
  tHold = false;
  if (*last != 0) gHoldLast = now; // 放了：游戏记下了新的时间
  else *last = saved;
}

// ---- 打印机「像手放一样」：按设的速度按使用键（InputAssist），每按一下放 ops 里一个 ----

std::atomic_bool gHandOn{false};
std::atomic_int gHandRate{8}; // 每秒放几个
std::shared_ptr<const std::vector<HandOp>> gHandOps; // gMutex
std::uint64_t gHandPlaced = 0, gHandFailed = 0;      // gMutex
// 点了没放成的格子（handKey）：游戏没放两次（人、生物挡着……），或者放了又没了四次（服务器没收下：反作弊、没权限），
// 就先不点它，20 秒后再试，还不行就等得更久
struct HandFail {
  int refused = 0;  // 游戏没放
  int vanished = 0; // 游戏也放了、过后又缺
  int gaveUp = 0;
  std::int64_t last = 0, until = 0; // 最近一次；到这个时间前不点
};
std::unordered_map<std::uint64_t, HandFail> gHandFails;   // gMutex
std::map<std::array<int, 3>, std::int64_t> gHandGaveUp;   // gMutex：其中不点的方块格子，到什么时候
std::string gHandNote;                               // gMutex：在等什么
// 只在客户端线程：
double gHandBudget = 0;          // 攒下能放的份数（按设的速度攒，最多 0.25 秒的量）
std::int64_t gHandBudgetAt = 0;
std::string gHandWant;      // 叫服务器那边拿到手上的
std::int64_t gHandWantAt = 0;
std::unordered_map<std::string, std::int64_t> gHandSkip; // 拿不到手上的物品：到这个时间前先放别的
std::unordered_map<std::uint64_t, std::int64_t> gHandTried; // 刚点过的格子：等世界里那格变过来

/** rest：点这一下以后那格还差几个（要叠好几个的，每一个分开算）。 */
std::uint64_t handKey(const HandOp &op, int rest) {
  return ((std::uint64_t(std::uint32_t(op.cell.x) & 0x3FFFFFF) << 38) ^
          (std::uint64_t(std::uint32_t(op.cell.z) & 0x3FFFFFF) << 12) ^ (std::uint64_t(std::uint32_t(op.cell.y) & 0xFFF)) ^
          (op.palette < 0 ? 1ull << 37 : 0)) +
         std::uint64_t(rest) * 0x9E3779B97F4A7C15ull;
}

/** 世界里现在放得下（拿着 gReadMutex）；方块的话 click 写点哪里。只差人站得不对的（服务器上）：turn 写该怎么站。 */
bool handPossible(const Ctx &c, const Plan &plan, const HandOp &op, se::Click &click, const se::Stance &stance,
                  std::string &turn) {
  if (op.palette < 0) {
    click.early = perhapsChanged(c, plan, op.cell); // 刚放的铁轨方向还在改
    return entityFits(c, op.cell, op.onRail);
  }
  const auto choice = clickFor(c, plan, op.cell, op.palette, op.item);
  if (!choice) return false;
  const auto &want = plan.expected[std::size_t(op.palette)];
  // 火把、按钮这些：贴不到该贴的那面就先不放（等那面的方块放好）。那面有方块、只是点了会打开的：单人先贴别处再改过来
  if (!choice->exact && gAttachLast.load(std::memory_order_relaxed) && se::attaches(want) &&
      !(server::inLocalWorld() &&
        se::leansThere(want, op.cell, [&](int x, int y, int z) { return blockAt(c, x, y, z); })))
    return false;
  // 箱子会和旁边的连错大箱子：先放旁边那格（它也在 ops 里）
  if (schematic::chestKind(want.name)) {
    se::Query q;
    q.held = op.item;
    q.creative = server::creativeMode();
    if (canFixFor(plan)) q.turned = [&](int x, int y, int z) { return turnedAt(c, plan, x, y, z); };
    q.half = [&](const schematic::Vec3i &at) { return schematic::otherHalf(*plan.structure, plan.placement, at); };
    if (se::halfFirst(q, want, op.cell, plan.expected, [&](int x, int y, int z) { return expectedAt(plan, x, y, z); },
                      [&](int x, int y, int z) { return blockAt(c, x, y, z); }))
      return false;
  }
  if (gProtect.load(std::memory_order_relaxed) && !canFixFor(plan)) { // 放好了改不了：方向会错的不放
    if (!choice->exact) return false;
    if (const auto look = se::lookFor(want); !se::looksRight(look, stance, op.cell)) {
      if (turn.empty()) turn = se::standHint(look, stance, op.cell);
      return false;
    }
  }
  click = *choice;
  return true;
}

/**
 * 我们按的一下：ops 里第一个放得下、要的物品在手上的放进去；都不在手上就把第一个放得下的那种换上
 * （快捷栏里的马上切，这一下就放；背包里的叫服务器那边拿，下一下再放）。
 */
enum class HandStep : std::uint8_t { Placed, Failed, Waiting, Nothing };

/** 放一个：手上的能放的先放；没有就把第一个放得下的那种换上（快捷栏的马上切；背包的叫服务器拿，Waiting）。 */
HandStep handOne(void *gm, const Ctx &c, const Plan &plan, std::uint8_t hand, bool sim, std::int64_t now,
                 const std::vector<HandOp> &ops, const std::set<std::size_t> &done,
                 const std::unordered_set<std::uint64_t> &gaveUp, std::string &held, std::string &note,
                 std::string &lacking, std::string &turn, bool &soon) {
  const HandOp *pick = nullptr, *next = nullptr; // 手上的能放的；第一个放得下但手上不是它的
  se::Click pickClick, nextClick;
  const auto stance = stanceOf(c.player);
  for (const auto &op : ops) {
    if (gHandSkip.count(op.item) || (op.palette < 0 && done.count(op.entity))) continue;
    if (op.item != held && !server::carries(op.item).value_or(true)) { // 背包里没有：不为它等
      if (lacking.empty()) lacking = schematic::displayName(op.item, true);
      continue;
    }
    se::Click click;
    {
      std::lock_guard lock(gReadMutex);
      ensureMap();
      if (!handPossible(c, plan, op, click, stance, turn)) continue;
    }
    if (click.early) { // 要点的那块刚放下、还在变：先放别的
      soon = true;
      continue;
    }
    if (const auto key = handKey(op, click.rest); gHandTried.count(key) || gaveUp.count(key)) continue;
    if (op.item == held) {
      pick = &op;
      pickClick = click;
      break;
    }
    if (!next) {
      next = &op;
      nextClick = click;
    }
  }
  if (!pick && next) {
    if (hand == 0 && bringToHand(c, next->item, now)) { // 快捷栏里有：已经切到手上
      pick = next;
      pickClick = nextClick;
      held = next->item;
      gHandWant.clear();
    } else if (!server::inLocalWorld()) { // 联机：背包里的拿不过来，只用快捷栏里的
      gHandSkip[next->item] = now + 3000000000;
      gHandWant.clear();
      note = "快捷栏里没有 " + next->item + "（联机时只能用快捷栏里的，先放进快捷栏）";
      return HandStep::Waiting;
    } else {
      if (gHandWant != next->item) {
        gHandWant = next->item;
        gHandWantAt = now;
      } else if (now - gHandWantAt > 1500000000) { // 背包里也没有：先放别的
        gHandSkip[next->item] = now + 5000000000;
        gHandWant.clear();
      }
      note = "等 " + next->item + " 拿到手上";
      return HandStep::Waiting;
    }
  }
  if (!pick) return HandStep::Nothing;
  bool r;
  if (pick->palette < 0) {
    EntityTarget t;
    t.index = pick->entity;
    t.onRail = pick->onRail;
    t.on = pick->cell;
    t.centre[0] = pick->cell.x + 0.5, t.centre[1] = pick->cell.y + 0.5, t.centre[2] = pick->cell.z + 0.5;
    r = placeEntity(gm, c, t, hand, sim);
  } else {
    se::Decision d;
    d.action = se::Action::Redirect;
    d.target = pick->cell;
    d.palette = pick->palette;
    d.click = pickClick;
    d.item = pick->item;
    r = redirect(gm, c, plan, d, hand, sim, true);
  }
  const auto key = handKey(*pick, pickClick.rest);
  gHandTried[key] = now;
  std::lock_guard lock(gMutex);
  (r ? gHandPlaced : gHandFailed)++;
  if (gHandFails.size() > 8192) std::erase_if(gHandFails, [&](const auto &kv) { return now > kv.second.last + 60000000000; });
  auto &f = gHandFails[key];
  if (now - std::max(f.last, f.until) > 60000000000) f = {}; // 隔了这么久：是玩家拆了重新放
  f.last = now;
  (r ? f.vanished : f.refused)++;
  if (f.refused >= 2 || (f.vanished >= 4 && pick->palette >= 0)) {
    f.refused = f.vanished = 0;
    f.until = now + (20000000000LL << std::min(f.gaveUp++, 3));
    if (pick->palette >= 0) gHandGaveUp[{pick->cell.x, pick->cell.y, pick->cell.z}] = f.until;
  }
  return r ? HandStep::Placed : HandStep::Failed;
}

/**
 * 我们按的一下：攒下的份数（按设的速度攒）放几个，可以一路换快捷栏里的物品；要从背包拿的等下一下。
 * 一下放好几个，和 Java 版打印机一刻放好几个一样。
 */
bool handPlace(void *gm, const Ctx &c, const Plan &plan, std::uint8_t hand, bool sim, std::int64_t now) {
  std::shared_ptr<const std::vector<HandOp>> ops;
  std::set<std::size_t> done;
  std::unordered_set<std::uint64_t> gaveUp;
  {
    std::lock_guard lock(gMutex);
    ops = gHandOps;
    done = gDone;
    for (const auto &[key, f] : gHandFails)
      if (now < f.until) gaveUp.insert(key);
  }
  if (!ops || ops->empty()) {
    gHandIdleUntil = now + 1000000000;
    return false;
  }
  std::erase_if(gHandTried, [&](const auto &p) { return now - p.second > 1500000000; });
  std::erase_if(gHandSkip, [&](const auto &p) { return p.second < now; });
  std::string held, note, lacking, turn;
  bool any = false, soon = false;
  HandStep last = HandStep::Nothing;
  for (int n = std::max(1, int(gHandBudget)); n > 0; n--) {
    held = heldName(c.player, hand); // 放完一组手上可能空了
    if (hand == 0 && handOutdated(c.player, held)) held.clear(); // 这一格刚被换掉：要它的话重新拿
    last = handOne(gm, c, plan, hand, sim, now, *ops, done, gaveUp, held, note, lacking, turn, soon);
    if (last != HandStep::Placed && last != HandStep::Failed) break;
    gHandBudget = std::max(0.0, gHandBudget - 1);
    any |= last == HandStep::Placed;
  }
  if (last == HandStep::Waiting) gHandIdleUntil = now + 150000000; // 服务器那边拿过来要一两刻
  else if (last == HandStep::Nothing && soon) gHandIdleUntil = now + 50000000;
  else if (last == HandStep::Nothing && !any) {
    gHandIdleUntil = now + (turn.empty() ? 1000000000 : 250000000); // 附近一个都放不了：歇一秒，不白按；要转身的早点再看
    note = !turn.empty()    ? "剩下的要" + turn + "才放得对"
           : lacking.empty() ? "附近现在没有能放的"
                             : "背包里没有" + lacking;
  }
  std::lock_guard lock(gMutex);
  gHandNote = std::move(note);
  return any;
}

/** 看着就放：准星停在 cell 上，只是现在这么站着放下去方向会错（服务器上）：停了半秒，说一次该怎么站。 */
void standNote(const Plan &plan, const std::optional<schematic::Vec3i> &cell, const se::Stance &s, std::int64_t now) {
  if (!cell || !gStandAim || *gStandAim != *cell) {
    gStandAim = cell;
    gStandSince = now;
    gStandTold = false;
  }
  if (!cell || gStandTold || now - gStandSince < 600000000) return;
  gStandTold = true;
  se::Decision d;
  d.target = *cell;
  d.palette = expectedAt(plan, cell->x, cell->y, cell->z);
  if (d.palette < 0) return;
  d.hint = se::standHint(se::lookFor(plan.expected[std::size_t(d.palette)]), s, *cell);
  note(d, se::Why::Stand, false);
}

/**
 * 扫放：相机的射线（和白框一样远）穿过 worker 给的缺的格子就 true，替玩家按一下使用键，按下去由 sweepPlace 照同一条
 * 射线放。刚放下的格子不算（worker 还没读到）。
 */
bool sweepWants(std::int64_t now) {
  if (!gSweep.load(std::memory_order_relaxed) || !gOn.load(std::memory_order_relaxed)) {
    gSweepPaused = true;
    return false;
  }
  if (std::exchange(gSweepPaused, false)) gSweepSkip.clear(), gNoItem.clear(); // 刚从背包、菜单回来：东西可能换过了
  if (now < gSweepNext) return false;
  const int ms = gHoldMs.load(std::memory_order_relaxed);
  if (now - gHoldLast < std::int64_t(ms > 0 ? ms : kGameHoldMs) * 1000000 - 8000000) return false; // 照设的速度
  gSweepNext = now + 30000000; // 最多每 30 毫秒看一次
  float pos[3], dir[3];
  if (!sweepCamera(pos, dir)) return false;
  if (gSweepStuck.on) {
    const float dx = pos[0] - gSweepStuck.pos[0], dy = pos[1] - gSweepStuck.pos[1], dz = pos[2] - gSweepStuck.pos[2];
    const float dot = dir[0] * gSweepStuck.dir[0] + dir[1] * gSweepStuck.dir[1] + dir[2] * gSweepStuck.dir[2];
    if (dx * dx + dy * dy + dz * dz < 0.25f * 0.25f && dot > 0.999f && now < gSweepStuck.until) return false;
    gSweepStuck.on = false;
  }
  std::shared_ptr<const SweepCells> cells;
  std::shared_ptr<const Plan> plan;
  std::vector<schematic::Vec3i> placed;
  {
    std::lock_guard lock(gMutex);
    cells = gSweepCells;
    plan = gPlan;
    const auto from = Clock::now() - std::chrono::milliseconds(1500);
    for (const auto &[cell, at] : gPlaced)
      if (at >= from) placed.push_back(cell);
  }
  if (!cells || cells->missing.empty() || !plan || !plan->structure) return false;
  const auto ray = render::rayCells({pos[0], pos[1], pos[2]}, {dir[0], dir[1], dir[2]}, lookReach(), 64);
  const auto stance = stanceAt(pos, dir);
  std::optional<schematic::Vec3i> turn; // 换个方向站着才放得对的第一格
  const auto wanted = [&](int x, int y, int z) { return expectedAt(*plan, x, y, z); };
  const auto aimAt = [&](const schematic::Vec3i &cell) { // 缺的、现在能试着放的：就按它
    if (!cells->missing.count(cellKey(cell.x, cell.y, cell.z)) || sweepSkipped(cell.x, cell.y, cell.z, now) ||
        lacksItem(*plan, cell, now))
      return false;
    if (standsWrong(*plan, cell, stance)) {
      if (!turn) turn = cell;
      return false;
    }
    gSweepAim = cell;
    return gSweepAimSet = true;
  };
  for (std::size_t i = 1; i < ray.size(); i++) { // 眼睛那格不算
    const schematic::Vec3i cell{ray[i].x, ray[i].y, ray[i].z};
    const auto key = cellKey(cell.x, cell.y, cell.z);
    // 射线停在真方块上（和轻松放置找格子一样：不满一格的从旁边过去不停）
    if (std::find(placed.begin(), placed.end(), cell) != placed.end()) {
      const int want = expectedAt(*plan, cell.x, cell.y, cell.z);
      const auto *spec = want < 0 ? nullptr : &plan->expected[std::size_t(want)];
      if (se::stopsSight(spec ? se::sightOf(spec->name, &spec->states, &spec->states) : se::Sight{}, cell, pos, dir)) break;
      continue;
    }
    // 只放了一部分的（一块半砖）又缺又有方块：先看缺不缺
    if (aimAt(cell)) return true;
    const auto solid = cells->solid.find(key);
    if (solid == cells->solid.end()) { // 看着门的上半、床头：要放的是那扇门、那张床
      if (const auto half = se::firstHalf(cell, plan->expected, wanted); half && aimAt(*half)) return true;
    } else if (se::stopsSight(solid->second, cell, pos, dir)) {
      break;
    }
  }
  standNote(*plan, turn, stance, now);
  return false;
}

/**
 * 扫放按了一下，游戏没调放方块：准星对着空中、手上是空的（游戏不理）时叫服务器那边拿来要的物品，到手了再放；
 * 别的（对着生物……）过 0.2 秒再按一次，还是没反应就等相机挪开。
 */
void sweepNoReact(std::int64_t now) {
  if (!std::exchange(gSweepAimSet, false)) return;
  if (gPick.load(std::memory_order_relaxed) && !gPendingSet && server::handEmpty()) {
    std::shared_ptr<const Plan> plan;
    {
      std::lock_guard lock(gMutex);
      plan = gPlan;
    }
    if (plan && plan->structure)
      if (auto item = itemAt(*plan, gSweepAim); !item.empty()) {
        server::requestSelect(item);
        gPickAsks++;
        gPending = {gSweepAim, expectedAt(*plan, gSweepAim.x, gSweepAim.y, gSweepAim.z), std::move(item), now};
        gPendingSet = true;
        return;
      }
  }
  countMiss(gSweepAim, Miss::NoReact);
  if (++gSweepDeaf < 2) gSweepNext = now + 200000000;
  else sweepStuck(now);
}

/** 准星对着生物、矿车这类：按使用键会和它互动（开村民的交易、骑上去）。还没看到过 HitResult 时当作不是。 */
bool onEntity() {
  if (!gHitSeen) return false;
  std::int32_t type;
  std::memcpy(&type, gHitSeen + kHrType, sizeof(type));
  return type == 1;
}

/** InputAssist 每个输入刻问一次（客户端线程）：现在要不要替玩家按一下使用键。 */
bool tapPoll(bool live) {
  const auto world = live ? input::world() : input::World::Unknown;
  if (world != input::World::Playing) gHitSeen = nullptr; // 键不归世界时玩家可能已经没了
  if (world == input::World::Unknown) gCreativeSeen = -1;
  if (!live || !gHooked) return false;
  if (world == input::World::Screen) { // 开着界面：按了也不是放方块
    gPendingSet = false;
    if (gLastTap == Tap::Sweep && !gTapConsumed) gSweepDeaf = 1; // 上一下打开的：关掉后先别再按
    return false;
  }
  const std::int64_t now = nowNs();
  if (now - gTapAt.load(std::memory_order_relaxed) < 50000000) return false; // 上一下还没完
  if (gLastTap != Tap::None) { // 上一下：游戏调没调放方块（准星对着生物、开着界面时不调）
    if (!gTapConsumed && gLastTap == Tap::Hand && server::handEmpty()) { // 空手对着空中：游戏不理，先拿一种来
      std::string item;
      {
        std::lock_guard lock(gMutex);
        if (gHandOps && !gHandOps->empty()) item = gHandOps->front().item;
        gHandNote = "手上空着，等物品拿到手上";
      }
      if (!item.empty()) server::requestSelect(item);
      gHandIdleUntil = now + 300000000;
    } else if (!gTapConsumed && gLastTap == Tap::Hand && ++gHandMisses >= 3) {
      gHandMisses = 0;
      gHandIdleUntil = now + 2000000000;
      std::lock_guard lock(gMutex);
      gHandNote = "按了使用键游戏没反应（准星对着生物、或开着界面？）";
    } else if (gTapConsumed) {
      gHandMisses = 0;
    }
    if (gLastTap == Tap::Sweep) {
      if (gTapConsumed) gSweepDeaf = 0;
      else sweepNoReact(now);
    }
    gLastTap = Tap::None;
  }
  if (now - gUserHoldAt.load(std::memory_order_relaxed) < 200000000) return false; // 玩家自己按着
  Tap tap = Tap::None;
  if (gPendingSet && gOn.load(std::memory_order_relaxed)) {
    if (now - gPending.at > 1500000000) pendingMissed(now);
    else tap = Tap::Pick; // 物品到没到手由 placePending 看：没到就这一下不放，过 0.1 秒再按
  }
  if (gHandOn.load(std::memory_order_relaxed)) { // 按速度攒份数
    const int rate = gHandRate.load(std::memory_order_relaxed);
    const double dt = gHandBudgetAt ? double(now - gHandBudgetAt) / 1e9 : 0;
    gHandBudget = std::min(gHandBudget + rate * std::min(dt, 0.5), std::max(2.0, rate * 0.25));
  } else {
    gHandBudget = 0;
  }
  gHandBudgetAt = now;
  if (tap == Tap::None && sweepWants(now)) tap = Tap::Sweep;
  if (tap == Tap::None && gHandOn.load(std::memory_order_relaxed) && now >= gHandIdleUntil && gHandBudget >= 1) {
    std::lock_guard lock(gMutex);
    if (gHandOps && !gHandOps->empty() && gPlan && gPlan->structure) tap = Tap::Hand;
  }
  if (tap == Tap::None) return false;
  if (onEntity()) { // 等它走开、准星挪开
    gSweepAimSet = false;
    if (tap == Tap::Hand) {
      gHandIdleUntil = now + 300000000;
      std::lock_guard lock(gMutex);
      gHandNote = "准星对着生物，挪开就接着放";
    }
    return false;
  }
  gTap = tap;
  gTapAt = now;
  gLastTap = tap;
  gTapConsumed = false;
  if (tap == Tap::Sweep) gSweepTaps++;
  return true;
}

} // namespace

void setHandPrinter(bool on, int perSecond) {
  gHandOn = on && handReady();
  gHandRate = std::clamp(perSecond, 1, 60);
}

void setNoInteract(bool on) { gNoInteract = on && noInteractReady(); }

void setSweep(bool on, bool flipForward) {
  gSweep = on && handReady();
  gSweepFlip = flipForward;
}

void setSweepCells(const std::vector<schematic::Vec3i> &missing,
                   const std::vector<std::pair<schematic::Vec3i, se::Sight>> &solid) {
  std::shared_ptr<const SweepCells> p;
  if (!missing.empty()) {
    auto set = std::make_shared<SweepCells>();
    set->missing.reserve(missing.size());
    for (const auto &c : missing) set->missing.insert(cellKey(c.x, c.y, c.z));
    set->solid.reserve(solid.size());
    for (const auto &[c, sight] : solid) set->solid.emplace(cellKey(c.x, c.y, c.z), sight);
    p = std::move(set);
  }
  std::lock_guard lock(gMutex);
  gSweepCells = std::move(p);
}

double lookReach() { return longArms() ? 12.0 : 6.7; } // 触屏时游戏自己准星够得着的（GameMode::getPickRange，1.21.130 和 1.26.71 一样）
bool noInteractReady() { return gHooked && gUseItemOnOrig; }

std::string noInteractStatus() {
  if (!gHooked) return {};
  if (!gUseItemOnOrig) return "站立不互动：没挂上（这个游戏版本的函数对不上）";
  if (!server::inLocalWorld()) return {}; // 菜单里写着服务器上用不了
  const auto n = gSneakAs.load();
  return n ? "站立不互动：当作潜行放了 " + std::to_string(n) + " 次" : std::string();
}

void setHandOps(std::vector<HandOp> ops) {
  auto p = std::make_shared<const std::vector<HandOp>>(std::move(ops));
  std::lock_guard lock(gMutex);
  gHandOps = std::move(p);
}

bool handReady() { return gHooked && input::tapsReady(); }

std::set<std::array<int, 3>> handGaveUp() {
  const auto now = nowNs();
  std::set<std::array<int, 3>> out;
  std::lock_guard lock(gMutex);
  std::erase_if(gHandGaveUp, [&](const auto &kv) { return now >= kv.second; });
  for (const auto &[cell, until] : gHandGaveUp) out.insert(out.end(), cell);
  return out;
}

std::string handStatus() {
  std::lock_guard lock(gMutex);
  std::string s = "打印机（手放）：放了 " + std::to_string(gHandPlaced) + " 个";
  if (gHandFailed) s += "，游戏没放 " + std::to_string(gHandFailed) + " 次";
  if (!gHandNote.empty()) s += "，" + gHandNote;
  return s;
}

void workerUpdate() {
  if (!gHooked) return;
  bool empty;
  {
    std::lock_guard lock(gReadMutex);
    empty = gMap.empty();
  }
  if (!empty && !gWantMap.load(std::memory_order_relaxed)) return;
  const auto now = nowNs();
  if (!empty && now - gMapAt.load(std::memory_order_relaxed) < 1000000000) return;
  gMapAt = now;
  gWantMap = false;
  ReadableMap map;
  map.load(); // 在 worker 线程读，换进去只要一下
  std::lock_guard lock(gReadMutex);
  gMap = std::move(map);
}

// ---- 站立时不和熔炉这类方块互动：useItemOn 问「按着潜行吗」时答是（只在这一下里，人不蹲） ----

thread_local bool tSneakAs = false;

/** 站着点它会打开界面、改状态的方块里，拿着方块时该放而不是互动的（门、拉杆、按钮、放东西进去的照旧）。 */
bool noInteractBlock(std::string_view name) { return se::sneakClickable(name); }

bool sneakInputDetour(void *ctx) { return tSneakAs || reinterpret_cast<SneakInputFn>(original(gSneakInputOrig))(ctx); }

/** 站立不互动：拿着方块点箱子这类时当作潜行（call = 调原来的 useItemOn）。 */
template <class Call> std::uint32_t useItemOnCommon(void *gm, void *stack, const BlockPos *pos, Call call) {
  if (!gNoInteract.load(std::memory_order_relaxed) || tSneakAs || !gm || !stack || !pos || !server::inLocalWorld())
    return call();
  void *player = *reinterpret_cast<void **>(reinterpret_cast<std::uintptr_t>(gm) + 8);
  const bool client = player && clientSide(player);
  const bool as = guarded("站立不互动", false, [&] {
    // 服务器那边只管自己的这个玩家：来玩的朋友、假人点箱子照常打开
    if (!player || !(client || server::isOwnPlayer(player))) return false;
    void *region = reinterpret_cast<PtrFn>(at(gB->region))(player);
    if (!region) return false;
    std::lock_guard lock(gReadMutex);
    ensureMap();
    const auto item = itemName(stack);
    if (item.empty() || item.find("bucket") != std::string::npos || !schematic::isBlockItem(item)) return false;
    const auto vt = *reinterpret_cast<const std::uintptr_t *>(region);
    const auto *name = blockName((*reinterpret_cast<const GetBlockFn *>(vt + kGetBlockSlot * 8))(region, pos));
    return name && noInteractBlock(*name);
  });
  if (!as) return call();
  if (gB->sneakInput) { // useItemOn 问的那个小函数挂上了：这一下里答「按着」
    if (client) gSneakAs++;
    tSneakAs = true;
    const auto r = call();
    tSneakAs = false;
    return r;
  }
  // 它自己读组件的版本：这一下里把潜行那一位置上，完了改回去（中间组件可能挪了地方，重新找）
  auto *input = soulcam::moveInputOfPlayer(player);
  if (!input || (input[0] & 1)) return call(); // 找不到，或本来就按着
  if (client) gSneakAs++;
  input[0] |= 1;
  tSneakAs = true;
  const auto r = call();
  tSneakAs = false;
  if (auto *after = soulcam::moveInputOfPlayer(player)) after[0] &= std::uint8_t(~1u);
  return r;
}

std::uint32_t useItemOnDetour(void *gm, void *stack, const BlockPos *pos, std::uint8_t face, const float *hit,
                              std::int32_t hand, const void *expected, bool firstEvent) {
  return useItemOnCommon(gm, stack, pos, [&] {
    return reinterpret_cast<UseItemOnFn>(original(gUseItemOnOrig))(gm, stack, pos, face, hit, hand, expected, firstEvent);
  });
}

std::uint32_t useItemOnNoHandDetour(void *gm, void *stack, const BlockPos *pos, std::uint8_t face, const float *hit,
                                    const void *expected, bool firstEvent) {
  return useItemOnCommon(gm, stack, pos, [&] {
    return reinterpret_cast<UseItemOnNoHandFn>(original(gUseItemOnOrig))(gm, stack, pos, face, hit, expected, firstEvent);
  });
}

// 没有 hand 参数的版本（1.26.45 及更早）：只有主手
bool buildNoHandDetour(void *gm, const BlockPos *pos, std::uint8_t face, bool sim) {
  return buildDetour(gm, pos, face, 0, sim);
}
void continueNoHandDetour(void *gm, const BlockPos *pos, std::uint8_t face, float scale) {
  continueDetour(gm, pos, face, 0, scale);
}

bool codeIs(std::uintptr_t addr, const std::uint32_t *words, std::size_t n) {
  return std::memcmp(reinterpret_cast<const void *>(addr), words, n * 4) == 0;
}

bool install(std::string &status) {
  if (gHooked) {
    status = gInstallNote;
    return true;
  }
  std::string why;
  if (!checkVersion(why)) {
    gInstallNote = "轻松放置用不了：" + why;
    status = gInstallNote;
    return true;
  }
  if (pl::memory::hook(reinterpret_cast<void *>(gBuildBlock),
                       gB->noHand ? reinterpret_cast<void *>(&buildNoHandDetour) : reinterpret_cast<void *>(&buildDetour),
                       &gBuildOrig) != 0 ||
      !gBuildOrig) {
    gInstallNote = "轻松放置用不了：放方块的函数挂不上";
    status = gInstallNote;
    return true;
  }
  if (pl::memory::hook(reinterpret_cast<void *>(gUseItem), reinterpret_cast<void *>(&useItemDetour),
                       &gUseOrig) != 0 ||
      !gUseOrig)
    gUseOrig = nullptr;
  if (pl::memory::hook(reinterpret_cast<void *>(gContinueBuild),
                       gB->noHand ? reinterpret_cast<void *>(&continueNoHandDetour)
                                  : reinterpret_cast<void *>(&continueDetour),
                       &gContinueOrig) != 0 ||
      !gContinueOrig)
    gContinueOrig = nullptr;
  input::setTapPoll(&tapPoll); // 打印机手放、换上物品后放：按使用键
  // 站立不互动：代码对得上才挂（问潜行的小函数内联了的版本只挂 useItemOn）
  if (codeIs(gUseItemOn, kUseItemOnCode, std::size(kUseItemOnCode)) &&
      (!gB->sneakInput ||
       (codeIs(at(gB->sneakInput), kSneakInputCode, std::size(kSneakInputCode)) &&
        pl::memory::hook(reinterpret_cast<void *>(at(gB->sneakInput)), reinterpret_cast<void *>(&sneakInputDetour),
                         &gSneakInputOrig) == 0 &&
        gSneakInputOrig))) {
    if (pl::memory::hook(reinterpret_cast<void *>(gUseItemOn),
                         gB->noHand ? reinterpret_cast<void *>(&useItemOnNoHandDetour)
                                    : reinterpret_cast<void *>(&useItemOnDetour),
                         &gUseItemOnOrig) != 0 ||
        !gUseItemOnOrig)
      gUseItemOnOrig = nullptr;
  }
  gHooked = true;
  gInstallNote = std::string("轻松放置：已接上") + (gUseOrig ? "" : "（点空中的那条没挂上）") +
                 (gContinueOrig ? "" : "（按住连放的那条没挂上）");
  status = gInstallNote;
  return true;
}

const void *clientBlock(void *player, const schematic::Vec3i &p) {
  if (!gHooked || !player) return nullptr;
  Ctx c;
  c.region = reinterpret_cast<PtrFn>(at(gB->region))(player);
  return c.region ? worldBlock(c, p.x, p.y, p.z) : nullptr;
}

void set(const Options &o) {
  gRestrict = o.restrict;
  gOn = o.on && gHooked;
  gProtect = o.protect;
  gFix = o.fix;
  gAir = o.air;
  gPick = o.pick;
  gNearby = o.nearby;
  gLook = o.look;
  gAttachLast = o.attachLast;
  gHoldMs = o.perSecond > 5 ? 1000 / std::min(o.perSecond, 40) : 0;
}

void setPlan(std::shared_ptr<const Plan> plan) {
  std::lock_guard lock(gMutex);
  if (plan && plan->structure) { // 换了结构或摆放：放下的实体重新算
    const auto &p = plan->placement;
    char at[128];
    std::snprintf(at, sizeof(at), "%d,%d,%d|%d%d%d|%d|", p.origin.x, p.origin.y, p.origin.z, p.transform.rot,
                  int(p.transform.mirrorX), int(p.transform.mirrorZ), p.dimension);
    if (auto key = at + p.world; gDoneFor != key || gDoneStructure.lock() != plan->structure) {
      gDone.clear(), gDoneFor = std::move(key), gDoneStructure = plan->structure;
      gHandFails.clear(), gHandGaveUp.clear();
    }
  }
  if (plan && (!gPlan || gPlan->handles != plan->handles)) gWantMap = true; // 换了世界：方块、物品都是新做的
  gPlan = std::move(plan);
}

std::vector<std::size_t> placedEntities() {
  std::lock_guard lock(gMutex);
  return {gDone.begin(), gDone.end()};
}

std::vector<std::size_t> takePlacedEntities() {
  std::lock_guard lock(gMutex);
  return std::exchange(gNewlyPlaced, {});
}

void addPlacedEntities(const std::vector<int> &indices) {
  std::lock_guard lock(gMutex);
  for (int i : indices)
    if (i >= 0) gDone.insert(std::size_t(i));
}

std::optional<Note> takeNote() {
  std::lock_guard lock(gMutex);
  return std::exchange(gNote, std::nullopt);
}

std::optional<Mark> lastMark() {
  std::lock_guard lock(gMutex);
  if (gMarkAt == Clock::time_point{} || Clock::now() - gMarkAt > std::chrono::milliseconds(1500)) return std::nullopt;
  return gMark;
}

std::vector<schematic::Vec3i> recentlyPlaced(int ms) {
  std::lock_guard lock(gMutex);
  const auto now = Clock::now(), from = now - std::chrono::milliseconds(ms);
  std::erase_if(gPlaced, [&](const auto &p) { return p.second < std::min(from, now - kJustPlaced); }); // justPlaced 也要看
  std::vector<schematic::Vec3i> out;
  out.reserve(gPlaced.size());
  for (const auto &[cell, at] : gPlaced)
    if (at >= from) out.push_back(cell);
  return out;
}

bool clickedLately(const schematic::Vec3i &cell) {
  std::lock_guard lock(gMutex);
  if (!gHooked) return true;
  const auto from = Clock::now() - std::chrono::seconds(30);
  return std::any_of(gClicked.begin(), gClicked.end(), [&](const ClickedCell &c) { return c.at >= from && c.cell == cell; });
}

std::string status() {
  std::lock_guard lock(gMutex);
  std::string s = gInstallNote;
  if (gHooked)
    s += "  放了 " + std::to_string(gRedirects) + " 次，拦了 " + std::to_string(gBlocked) + " 次，改方向 " +
         std::to_string(server::fixesDone()) + " 次" +
         (gExtraTaps.load(std::memory_order_relaxed)
              ? "，放好了又点到的 " + std::to_string(gExtraTaps.load(std::memory_order_relaxed)) + " 下没放"
              : "") +
         (gLast.empty() ? "" : "，最后一格 " + gLast) +
         (gAirGapShow.load(std::memory_order_relaxed) > 0
              ? "，对着空中游戏约每 " + std::to_string(gAirGapShow.load(std::memory_order_relaxed)) + " 毫秒调一次"
              : "");
  if (gHooked && gPick.load(std::memory_order_relaxed))
    s += "\n换物品：快捷栏直接切 " + std::to_string(gSwitches.load()) + " 次，叫服务器拿 " +
         std::to_string(gPickAsks.load()) + " 次（拿到后放 " + std::to_string(gPickArrived.load()) + "，没拿到 " +
         std::to_string(gPickMissed.load()) + "），提前放进快捷栏 " + std::to_string(server::hotbarStocked()) + " 个" +
         (gPickProblem.empty() ? "" : "  " + gPickProblem);
  if (gSweep.load(std::memory_order_relaxed)) {
    s += "\n扫放：按了 " + std::to_string(gSweepTaps.load()) + " 下，放下 " + std::to_string(gSwept.load()) + " 个，附近缺 " +
         std::to_string(gSweepCells ? gSweepCells->missing.size() : 0) + " 格" +
         (gSweepLost.load() ? "，放了没留下 " + std::to_string(gSweepLost.load()) + " 次（" + gSweepLostNote + "）"
                            : std::string());
    std::string misses;
    for (std::size_t i = 0; i < gMisses.size(); i++)
      if (gMisses[i]) misses += (misses.empty() ? "" : "，") + std::string(kMissText[i]) + " " + std::to_string(gMisses[i]);
    if (!misses.empty()) s += "\n没放成的：" + misses + "（最近 " + gMissNote + "）";
  }
  return s;
}

} // namespace lamium::game::easy
