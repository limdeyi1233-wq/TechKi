#include "game/EasyPlace.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <optional>
#include <set>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <pl/memory/Hook.hpp>
#include <pl/memory/Patch.hpp>
#include <pl/memory/Vtable.hpp>

#include "game/BlockTag.h"
#include "game/CameraProbe.h"
#include "game/InputAssist.h"
#include "game/Memory.h"
#include "game/ServerBridge.h"
#include "render/Projection.h"
#include "schematic/Entities.h"
#include "schematic/JavaBlocks.h"
#include "schematic/Materials.h"
#include "schematic/Verify.h"

namespace lamium::game::easy {

namespace {

using Clock = std::chrono::steady_clock;
namespace se = schematic::easy;

constexpr std::string_view kLib = "libminecraftpe.so";

// ---- 1.26.66 ----
// 基址用三个互不相关的 RTTI 接口反推（同灵魂出窍），再核对 build-id 那段 NOTE。
constexpr std::uintptr_t kBuildNoteVa = 0x14320098;
constexpr std::uint8_t kBuildNote[36] = {
    0x04, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 'G',  'N',  'U',  0x00, 0xe9, 0x6d,
    0xdd, 0x68, 0x54, 0x18, 0x14, 0x92, 0x3c, 0x35, 0x46, 0x0f, 0x8b, 0x99, 0xf2, 0x7a, 0x66, 0xc5, 0x12, 0x32};
struct Anchor {
  std::string_view rtti;
  std::size_t slot;
  std::uintptr_t va;
};
constexpr Anchor kAnchors[] = {
    {"31ClientInputUpdateSystemInternal", 6, 0x9c50cd4},
    {"20LoopbackPacketSender", 3, 0xcc89f38},
    {"14ClientInstance", 24, 0x9b7b418},
};
// GameMode::buildBlock(BlockPos const&, FacingID, hand, bool)：SurvivalMode 的 vtable 第 7 格跳到这里，
// 创造模式直接用它。点击位置 = Level 的 HitResult 的命中点 - pos，填进 ItemUseInventoryTransaction。
constexpr std::uintptr_t kBuildBlock = 0x1009eed4;
// GameMode::useItem(ItemStack&, …)：第 12 格（对着空中用东西）。
constexpr std::uintptr_t kUseItem = 0x100a0c94;
// GameMode::continueBuildBlock(BlockPos const&, FacingID, HandSlot, float buildDelayScale)：按住放置键时一直调，
// 离上次放（mLastBuildTime，+0x88，steady_clock 纳秒）过了 200 毫秒（潜行 300、走动最多 180）才调 buildBlock。
constexpr std::uintptr_t kContinueBuild = 0x1009f440;
constexpr std::size_t kLastBuildTimeOff = 0x88;
// Actor：Level 在 +0x1f0；isClientSide 包装（Level 的 vtable +0x9f0）；
// getDimensionBlockSourceConst；拿手上的 ItemStack（hand 1 = 副手）。
constexpr std::size_t kLevelOff = 0x1f0;
constexpr std::uintptr_t kIsClientSide = 0xfd8e5d8;
constexpr std::uintptr_t kRegion = 0xfd833d4;
constexpr std::uintptr_t kCarried = 0xfd9d254;
// ItemStackBase::getItem。
constexpr std::uintptr_t kStackItem = 0x1076eb10;
// Level 的 vtable：getHitResult。
constexpr std::size_t kHitResultSlot = 0xa80 / 8;
// HitResult：起点、射线、类型（0 方块）、面、方块坐标、命中点。
constexpr std::size_t kHrStart = 0x00, kHrDir = 0x0c, kHrType = 0x18, kHrFace = 0x1c, kHrBlock = 0x20, kHrPos = 0x2c;
constexpr std::size_t kHrPatched = 0x38;
// BlockSource 的 vtable：getBlock(BlockPos const&)。
constexpr std::size_t kGetBlockSlot = 2;

struct BlockPos {
  int x, y, z;
};
using BuildFn = bool (*)(void *gm, const BlockPos *pos, std::uint8_t face, std::uint8_t hand, bool sim);
using UseItemFn = bool (*)(void *gm, void *stack, std::uintptr_t a2, std::uintptr_t a3);
using ContinueFn = void (*)(void *gm, const BlockPos *pos, std::uint8_t face, std::uint8_t hand, float scale);
using PtrFn = void *(*)(void *);
using BoolFn = bool (*)(void *);
using CarriedFn = void *(*)(void *, std::uint32_t);
using GetBlockFn = const void *(*)(const void *, const BlockPos *);

std::uintptr_t gBase = 0;
void *gBuildOrig = nullptr, *gUseOrig = nullptr, *gContinueOrig = nullptr;
std::atomic_bool gHooked{false};
std::string gInstallNote = "轻松放置：还没装";

std::atomic_bool gOn{false}, gProtect{true}, gFix{true}, gAir{true}, gPick{true};
std::atomic_int gHoldMs{100}; // 按住连放的间隔，0 = 游戏自己的
std::int64_t gHoldLast = 0;   // 按住时上次放下的时间（纳秒；只在客户端线程）
constexpr std::int64_t kGameHoldMs = 200; // 游戏自己按住时的间隔（放到投影外面时照这个）
// 按住放置键时 continueDetour 设、buildDetour 取走：这次放不放按节奏定
thread_local bool tHold = false;
thread_local std::int64_t tHoldNow = 0;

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
void notePlacedLocked(const schematic::Vec3i &cell) {
  if (gPlaced.size() >= 64) gPlaced.erase(gPlaced.begin());
  gPlaced.emplace_back(cell, Clock::now());
}
std::string gLast;
// 放下了的实体（结构里的序号）：这个结构、这个摆放；换了就清掉。gMutex。
std::set<std::size_t> gDone;
std::string gDoneFor;
std::vector<std::size_t> gNewlyPlaced;

thread_local bool tBusy = false;

// 只在游戏的客户端线程用（钩子里）；内存表在 worker 线程重读后换进来。
std::mutex gReadMutex;
ReadableMap gMap;
Clock::time_point gMapAt{};         // worker 线程
std::atomic_bool gWantMap{false};   // 有东西读不到：worker 线程重读一次内存表
BlockTagReader gTags;
std::unordered_map<std::uintptr_t, std::string> gBlockNames; // Block* -> 名字
std::unordered_map<std::uintptr_t, std::string> gItemNames;  // Item* -> 名字

std::uintptr_t at(std::uintptr_t va) { return gBase + va; }

bool checkVersion(std::string &why) {
  std::uintptr_t base = 0;
  for (const auto &a : kAnchors) {
    const std::uintptr_t fn = pl::memory::resolveVtableFunction(a.rtti, a.slot, kLib);
    if (!fn) {
      why = "找不到游戏接口";
      return false;
    }
    if (base && fn - a.va != base) {
      why = "游戏版本不是 1.26.66";
      return false;
    }
    base = fn - a.va;
  }
  const auto note = pl::memory::readBytes(base + kBuildNoteVa, sizeof(kBuildNote));
  if (note.size() != sizeof(kBuildNote) || std::memcmp(note.data(), kBuildNote, sizeof(kBuildNote)) != 0) {
    why = "游戏版本不是 1.26.66";
    return false;
  }
  gBase = base;
  return true;
}

/** 第一次用到时（worker 线程还没读过）才在钩子里读内存表。 */
void ensureMap() {
  if (gMap.empty()) gMap.load();
}

const std::string *blockName(const void *block) {
  const auto b = reinterpret_cast<std::uintptr_t>(block);
  if (!b) return nullptr;
  if (auto it = gBlockNames.find(b); it != gBlockNames.end()) return &it->second;
  BlockInfo info;
  if (!gTags.read(gMap, b, info)) {
    gWantMap = true; // 不在这里重读（要几毫秒，会卡手）
    return nullptr;
  }
  return &gBlockNames.emplace(b, std::move(info.name)).first->second;
}

std::string itemName(const void *stack) {
  if (!stack) return {};
  const auto item = reinterpret_cast<std::uintptr_t>(reinterpret_cast<PtrFn>(at(kStackItem))(const_cast<void *>(stack)));
  if (!item) return {};
  if (auto it = gItemNames.find(item); it != gItemNames.end()) return it->second;
  // Item 里第一个 "minecraft:…" 字符串就是它的名字（同 ServerBridge）。
  std::string name, other;
  for (std::size_t o = 8; o < 0x400 && name.empty(); o += 8) {
    auto s = readCxxString(gMap, item + o);
    if (!s || s->size() < 3) continue;
    const auto colon = s->find(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 == s->size()) continue;
    bool ok = true;
    for (char c : *s)
      if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == ':' || c == '.')) ok = false;
    if (!ok) continue;
    if (s->rfind("minecraft:", 0) == 0) name = *s;
    else if (other.empty()) other = *s;
  }
  if (name.empty()) name = other;
  if (name.empty()) gWantMap = true;
  else gItemNames.emplace(item, name);
  return name;
}

int expectedAt(const Plan &p, int x, int y, int z) {
  const auto &st = *p.structure;
  const auto &pl = p.placement;
  const auto fp = schematic::footprint(st.size, pl.transform.rot);
  const auto &o = pl.origin;
  if (x < o.x || y < o.y || z < o.z || x >= o.x + fp.x || y >= o.y + fp.y || z >= o.z + fp.z) return -1;
  if (!schematic::layerShown(pl, y - o.y)) return -1;
  auto local = schematic::toLocal(x - o.x, y - o.y, z - o.z, st.size, pl.transform);
  if (!local) return -1;
  const auto idx = st.at(local->x, local->y, local->z);
  return idx >= 0 && std::size_t(idx) < p.expected.size() ? int(idx) : -1;
}

/** 钩子里要用的：玩家、客户端的 Level 和它的 HitResult、读方块用的 BlockSource。 */
struct Ctx {
  void *player = nullptr;
  std::uint8_t *hr = nullptr;
  const void *region = nullptr;
};

bool context(void *gm, Ctx &c) {
  if (!gm) return false;
  c.player = *reinterpret_cast<void **>(reinterpret_cast<std::uintptr_t>(gm) + 8);
  if (!c.player) return false;
  if (!reinterpret_cast<BoolFn>(at(kIsClientSide))(c.player)) return false; // 服务器那边的 GameMode：不管
  void *level = *reinterpret_cast<void **>(reinterpret_cast<std::uintptr_t>(c.player) + kLevelOff);
  if (!level) return false;
  const auto vt = *reinterpret_cast<const std::uintptr_t *>(level);
  c.hr = reinterpret_cast<std::uint8_t *>(reinterpret_cast<PtrFn>(*reinterpret_cast<const std::uintptr_t *>(
      vt + kHitResultSlot * 8))(level));
  c.region = reinterpret_cast<PtrFn>(at(kRegion))(c.player);
  return c.hr && c.region;
}

const void *worldBlock(const Ctx &c, int x, int y, int z) {
  const BlockPos pos{x, y, z};
  const auto vt = *reinterpret_cast<const std::uintptr_t *>(c.region);
  return (*reinterpret_cast<const GetBlockFn *>(vt + kGetBlockSlot * 8))(c.region, &pos);
}

/**
 * 点击的射线：起点用 HitResult 里的（离相机太远就用相机的）；点中方块时方向就是起点到命中点，
 * 否则用 HitResult 里的射线（不像样就用相机朝向）。
 */
bool rayLine(const Ctx &c, double fallbackReach, float start[3], float dir[3], double &reach) {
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
  reach = fallbackReach;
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

std::vector<schematic::Vec3i> rayOf(const Ctx &c, double fallbackReach) {
  float start[3], dir[3];
  double reach = 0;
  if (!rayLine(c, fallbackReach, start, dir, reach)) return {};
  const auto cells = render::rayCells({start[0], start[1], start[2]}, {dir[0], dir[1], dir[2]}, reach, 64);
  std::vector<schematic::Vec3i> out;
  for (std::size_t i = 1; i < cells.size(); i++) out.push_back({cells[i].x, cells[i].y, cells[i].z}); // 眼睛那格不算
  return out;
}

void note(const se::Decision &d, se::Why why) {
  std::lock_guard lock(gMutex);
  if (why != se::Why::Turned) {
    gBlocked++;
    gMark = {d.target, false};
    gMarkAt = Clock::now();
  }
  const auto now = Clock::now();
  if (now - gNoteAt < std::chrono::milliseconds(400)) return;
  gNoteAt = now;
  gNote = Note{why, d.item, d.target};
}

/**
 * 单人：放下后让服务器那边把方向改成投影的（只改同一种方块的朝向、轴、上下半这些，见 runFixes）。
 * 门的两半一起改；床改方向要挪床头，不动。
 */
bool queueFix(const Plan &plan, const schematic::Vec3i &cell, int palette, bool force = false) {
  if (!(force || gFix.load(std::memory_order_relaxed)) || palette < 0 || std::size_t(palette) >= plan.handles.size() ||
      std::size_t(palette) >= plan.expected.size() || !plan.handles[std::size_t(palette)])
    return false;
  const auto &want = plan.expected[std::size_t(palette)];
  if (want.states.count("head_piece_bit")) return false; // 床：转方向就是换一格放床头，不动
  if (auto half = want.states.find("upper_block_bit"); half != want.states.end()) {
    // 门：两半都存着朝向和合页，一起改；高的植物没有方向，不用管
    const auto *upper = std::get_if<std::int32_t>(&half->second);
    if (!upper || *upper != 0 || !want.states.count("door_hinge_bit")) return false;
    const int above = expectedAt(plan, cell.x, cell.y + 1, cell.z);
    if (above < 0 || std::size_t(above) >= plan.handles.size() || !plan.handles[std::size_t(above)] ||
        plan.expected[std::size_t(above)].name != want.name)
      return false;
    server::fixPlaced({cell.x, cell.y, cell.z, plan.handles[std::size_t(palette)]});
    server::fixPlaced({cell.x, cell.y + 1, cell.z, plan.handles[std::size_t(above)]});
    return true;
  }
  server::fixPlaced({cell.x, cell.y, cell.z, plan.handles[std::size_t(palette)]});
  // 铁轨放下时游戏会把旁边（同高、高一格、低一格）已有的铁轨掰过来接上：投影里的这些也看着，弯了就改回去
  if (schematic::isRail(want.name))
    for (int dy = -1; dy <= 1; dy++)
      for (const auto &d : {std::array{1, 0}, std::array{-1, 0}, std::array{0, 1}, std::array{0, -1}}) {
        const int x = cell.x + d[0], y = cell.y + dy, z = cell.z + d[1];
        const int i = expectedAt(plan, x, y, z);
        if (i < 0 || std::size_t(i) >= plan.handles.size() || !plan.handles[std::size_t(i)] ||
            !schematic::isRail(plan.expected[std::size_t(i)].name))
          continue;
        server::fixPlaced({x, y, z, plan.handles[std::size_t(i)]});
      }
  return true;
}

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
  const bool r = reinterpret_cast<BuildFn>(gBuildOrig)(gm, &pos, std::uint8_t(d.click.face), hand, sim);
  std::memcpy(c.hr, saved, kHrPatched);
  {
    std::lock_guard lock(gMutex);
    gRedirects++;
    if (r) {
      gMark = {d.target, true};
      gMarkAt = Clock::now();
      notePlacedLocked(d.target);
    }
    gLast = std::to_string(d.target.x) + "," + std::to_string(d.target.y) + "," + std::to_string(d.target.z) +
            (r ? "" : "（游戏没放）");
  }
  // 游戏说没放也交给服务器那边看着：它会等方块真出现再改
  const bool fixing = queueFix(plan, d.target, d.palette, printer);
  if (r && !d.click.exact && !fixing && !printer) note(d, se::Why::Turned);
  return r;
}

// ---- 实体：矿车放在它那格的铁轨上，盔甲架、末影水晶放在它脚下方块的顶上（和手动放一样点那一面） ----

struct EntityTarget {
  std::size_t index = 0; // 结构里的第几个实体
  bool onRail = false;
  schematic::Vec3i cell; // 实体站的格子（世界坐标）
  double centre[3]{};    // 实体中间（世界坐标）
};

/** 这个摆放的结构里能放的实体，按物品分；只在客户端线程用。 */
std::unordered_map<std::string, std::vector<EntityTarget>> gTargets;
std::shared_ptr<const Plan> gTargetsFor;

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
      auto cell = schematic::entityCell(e);
      cell[0] = std::clamp(cell[0], 0, st.size.x - 1);
      cell[1] = std::clamp(cell[1], 0, st.size.y - 1);
      cell[2] = std::clamp(cell[2], 0, st.size.z - 1);
      if (!schematic::layerShown(pl, cell[1])) continue;
      const auto w = schematic::toPlaced(cell[0], cell[1], cell[2], st.size, pl.transform);
      const auto c = schematic::toPlacedPoint(e.x, e.y + 0.4, e.z, st.size, pl.transform);
      EntityTarget t;
      t.index = i;
      t.onRail = place->onRail;
      t.cell = {pl.origin.x + w.x, pl.origin.y + w.y, pl.origin.z + w.z};
      t.centre[0] = pl.origin.x + c[0], t.centre[1] = pl.origin.y + c[1], t.centre[2] = pl.origin.z + c[2];
      gTargets[place->item].push_back(t);
    }
  }
  const auto it = gTargets.find(item);
  return it == gTargets.end() ? nullptr : &it->second;
}

/** 手上拿着实体物品：射线旁边（1 格内）还没放、铁轨或脚下方块已经在的、离射线最近的那个。 */
std::optional<EntityTarget> findEntityTarget(const Ctx &c, const std::shared_ptr<const Plan> &plan,
                                             const std::string &item) {
  const auto *targets = entityTargets(plan, item);
  if (!targets) return std::nullopt;
  float start[3], dir[3];
  double reach = 0;
  if (!rayLine(c, 6.0, start, dir, reach)) return std::nullopt;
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
    const auto *in = blockName(worldBlock(c, t.cell.x, t.cell.y, t.cell.z));
    if (t.onRail) {
      if (!in || !schematic::isRail(*in)) continue; // 铁轨还没放
    } else {
      const auto *under = blockName(worldBlock(c, t.cell.x, t.cell.y - 1, t.cell.z));
      if (!under || schematic::isReplaceable(*under) || schematic::easy::isInteractive(*under) ||
          (in && !schematic::isReplaceable(*in)))
        continue; // 没有脚下的方块、点它会打开或切换、或者位置被占了
    }
    best = t;
    bestD2 = d2;
  }
  return best;
}

/** 点 t 的铁轨（或脚下方块）的顶面：HitResult 暂时改成点中那里，调原来的 buildBlock。 */
bool placeEntity(void *gm, const Ctx &c, const EntityTarget &t, std::uint8_t hand, bool sim) {
  std::uint8_t saved[kHrPatched];
  std::memcpy(saved, c.hr, kHrPatched);
  const BlockPos pos = t.onRail ? BlockPos{t.cell.x, t.cell.y, t.cell.z} : BlockPos{t.cell.x, t.cell.y - 1, t.cell.z};
  const std::int32_t tile = 0;
  const float hit[3] = {float(pos.x) + 0.5f, float(pos.y) + (t.onRail ? 0.125f : 1.0f), float(pos.z) + 0.5f};
  std::memcpy(c.hr + kHrType, &tile, sizeof(tile));
  c.hr[kHrFace] = 1;
  std::memcpy(c.hr + kHrBlock, &pos, sizeof(pos));
  std::memcpy(c.hr + kHrPos, hit, sizeof(hit));
  const bool r = reinterpret_cast<BuildFn>(gBuildOrig)(gm, &pos, 1, hand, sim);
  std::memcpy(c.hr, saved, kHrPatched);
  std::lock_guard lock(gMutex);
  gRedirects++;
  gLast = "实体 " + std::to_string(t.cell.x) + "," + std::to_string(t.cell.y) + "," + std::to_string(t.cell.z) +
          (r ? "" : "（游戏没放）");
  if (r) {
    gDone.insert(t.index);
    if (gNewlyPlaced.size() < 4096) gNewlyPlaced.push_back(t.index);
    gMark = {t.cell, true};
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

se::Decision decideFor(const Ctx &c, const Plan &plan, se::Query &q) {
  std::lock_guard lock(gReadMutex);
  ensureMap();
  q.protect = gProtect.load(std::memory_order_relaxed);
  q.airPlace = gAir.load(std::memory_order_relaxed);
  return se::decide(
      q, plan.expected, [&](int x, int y, int z) { return expectedAt(plan, x, y, z); },
      [&](int x, int y, int z) { return blockName(worldBlock(c, x, y, z)); });
}

std::string heldName(void *player, std::uint8_t hand) {
  std::lock_guard lock(gReadMutex);
  ensureMap();
  return itemName(reinterpret_cast<CarriedFn>(at(kCarried))(player, hand));
}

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
const Plan *gPlanItemsFor = nullptr;
std::atomic<std::uint64_t> gSwitches{0};    // 快捷栏直接切换的次数

// 我们按的使用键（客户端线程）：按下时记下，游戏接着调的 buildBlock / useItem 按它来放
enum class Tap : std::uint8_t { None, Pick, Hand, Sneak };
bool gTapConsumed = true;   // 客户端线程：上一下有没有走到我们的钩子
Tap gLastTap = Tap::None;   // 客户端线程：上一下是为什么按的
int gHandMisses = 0;        // 客户端线程：打印机按了游戏却没调放方块的次数（连续）
std::int64_t gHandIdleUntil = 0; // 客户端线程：打印机到这个时间前不按（附近没有能放的、按了没反应）
std::atomic<Tap> gTap{Tap::None}; // 客户端线程写；钩子在服务器线程也会看一眼
std::atomic<std::int64_t> gTapAt{0};
std::atomic<std::int64_t> gUserHoldAt{0}; // 玩家自己按住放置键（不是我们按的）最近一次

/** 手上的是不是投影里用得到的（空手也算）：是的话才替玩家换，剑、吃的、工具不动。 */
bool buildingItem(const Plan &plan, const std::string &held) {
  if (held.empty()) return true;
  if (gPlanItemsFor != &plan) {
    gPlanItemsFor = &plan;
    gPlanItems.clear();
    for (const auto &spec : plan.expected)
      if (auto item = schematic::heldItemFor(spec).first; !item.empty()) gPlanItems.insert(std::move(item));
  }
  return gPlanItems.count(held) > 0;
}

// 换物品的统计（状态行看的）：快捷栏直接切、叫服务器拿、拿来后放下、没拿到；最近一次不顺的原因
std::atomic<std::uint64_t> gPickAsks{0}, gPickArrived{0}, gPickMissed{0};
std::string gPickProblem; // gMutex
bool gClientSwitchBroken = false; // 客户端线程：改了客户端选的格子手上却没变，不再这样切

void pickProblem(std::string why) {
  std::lock_guard lock(gMutex);
  gPickProblem = std::move(why);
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

/** 客户端玩家的快捷栏里放着 item 的格子（0-8）；没有 -1，读不了 -2。拿着 gReadMutex。 */
int clientHotbarSlot(void *player, const std::string &item) {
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
 * 单人：快捷栏第 slot 格，客户端和服务器那边一起切（客户端接着发的点击就用它）。切完手上不是 item 就切回去，
 * 以后不再这样切。
 */
bool switchHotbar(const Ctx &c, int slot, const std::string &item) {
  const auto layout = server::hotbarLayout();
  if (!layout) return false;
  const auto inv = clientInventory(c.player, *layout);
  if (!inv) return false;
  auto *selected = reinterpret_cast<std::int32_t *>(inv + layout->selected);
  const std::int32_t before = *selected;
  if (before < 0 || before >= 9 || !server::setServerSelected(slot)) return false;
  *selected = slot;
  if (heldName(c.player, 0) == item) {
    gSwitches++;
    return true;
  }
  *selected = before;
  server::setServerSelected(before);
  gClientSwitchBroken = true;
  pickProblem("快捷栏直接切没用（改了选的格子手上没变），改用服务器换");
  return false;
}

/** 把 item 换到手上：快捷栏里有就马上切（true）；没有就叫服务器那边拿（false，过一会儿再看）。 */
bool bringToHand(const Ctx &c, const std::string &item, std::int64_t now) {
  int slot = -1;
  if (!gClientSwitchBroken) {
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
  if (!gPick.load(std::memory_order_relaxed) || d.palette < 0 || d.item.empty() || d.item == held) return Pick::None;
  const bool wrongItem = d.action == se::Action::Block && d.why == se::Why::WrongItem;
  if (!wrongItem && !(d.action == se::Action::Vanilla && d.onRay)) return Pick::None;
  if (schematic::isEntityItem(d.item) || d.item.find("bucket") != std::string::npos) return Pick::None;
  if (!buildingItem(plan, held) || !server::inLocalWorld()) return Pick::None;
  if (!server::hotbarLayout()) { // 服务器那边还没读到背包：换不了，照以前的拦下提示
    pickProblem("还没读到背包（等一会儿，或打开「自动拿方块」试试）");
    return Pick::None;
  }
  if (gPendingSet && gPending.item == d.item && now - gPending.at > 1000000000) {
    // 叫拿了一秒还没到手（背包里没有？）：不再等，照以前的拦下提示
    gPendingSet = false;
    gPickMissed++;
    pickProblem("没拿到 " + d.item + "（背包里没有？）");
    return Pick::None;
  }
  if (bringToHand(c, d.item, now)) return Pick::Switched;
  if (gPendingSet && gPending.item == d.item) {
    gPending.target = d.target, gPending.palette = d.palette; // 还在等同一种：只换要放的格子
    return Pick::Waiting;
  }
  gPending = {d.target, d.palette, d.item, now};
  gPendingSet = true;
  return Pick::Waiting;
}

/** 我们按的使用键、记着的格子：物品到手了就放进去。 */
bool placePending(void *gm, const Ctx &c, const Plan &plan, std::uint8_t hand, bool sim, std::int64_t now) {
  if (!gPendingSet) return false;
  if (now - gPending.at > 1500000000) {
    gPendingSet = false;
    gPickMissed++;
    pickProblem("没拿到 " + gPending.item + "（背包里没有？）");
    return false;
  }
  if (heldName(c.player, hand) != gPending.item) return false; // 还没到手
  gPendingSet = false;
  gPickArrived++;
  std::optional<se::Click> click;
  {
    std::lock_guard lock(gReadMutex);
    ensureMap();
    const auto &t = gPending.target;
    const auto *in = blockName(worldBlock(c, t.x, t.y, t.z));
    if (!in || !schematic::isReplaceable(*in) || expectedAt(plan, t.x, t.y, t.z) != gPending.palette) return false;
    click = se::chooseClick(
        plan.expected[std::size_t(gPending.palette)], t,
        [&](int x, int y, int z) {
          const auto *n = blockName(worldBlock(c, x, y, z));
          return n && !schematic::isReplaceable(*n) && !se::isInteractive(*n);
        },
        -1, gAir.load(std::memory_order_relaxed));
  }
  if (!click) return false;
  se::Decision d;
  d.action = se::Action::Redirect;
  d.target = gPending.target;
  d.palette = gPending.palette;
  d.click = *click;
  d.item = gPending.item;
  const bool r = redirect(gm, c, plan, d, hand, sim);
  if (r) gHoldLast = now;
  return r;
}

bool handPlace(void *gm, const Ctx &c, const Plan &plan, std::uint8_t hand, bool sim, std::int64_t now);

/** 这次 buildBlock / useItem 是我们按的使用键引起的：照它来放（不照准星），true 时 r 是结果。 */
bool ourTap(void *gm, const Ctx &c, const Plan &plan, std::uint8_t hand, bool sim, bool &r) {
  const std::int64_t now = nowNs();
  if (gTap.load() == Tap::Sneak) return false; // sneakTap 的
  const Tap tap = gTap.exchange(Tap::None);
  if (now - gTapAt.load() > 250000000) return false; // 太久了：不是它引起的
  gTapConsumed = true;
  r = tap == Tap::Hand ? handPlace(gm, c, plan, hand, sim, now) : placePending(gm, c, plan, hand, sim, now);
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

// ---- 站立时不和熔炉这类方块互动：替玩家按住潜行，再按一下使用键，游戏自己像潜行那样放 ----

std::atomic_bool gNoInteract{false};
struct SneakJob {
  BlockPos pos{};
  std::uint8_t face = 0;
  std::int64_t at = 0, doneAt = 0;
  int stage = 0; // 0 没有；1 按着潜行等它生效；2 按了使用键等游戏调；3 放完了，过一会儿松开潜行
};
SneakJob gSneak; // 客户端线程
std::atomic<std::uint64_t> gSneakPlaced{0}, gSneakFailed{0};
std::string gSneakNote; // gMutex

void sneakNote(std::string s) {
  std::lock_guard lock(gMutex);
  gSneakNote = std::move(s);
}

/** 站着点它会打开界面、改状态的方块里，拿着方块时该放而不是互动的（门、拉杆、按钮、放东西进去的照旧）。 */
bool noInteractBlock(std::string_view name) {
  if (!se::isInteractive(name)) return false;
  const auto n = name.substr(name.find(':') + 1);
  for (std::string_view keep : {"door", "fence_gate", "button", "lever", "flower_pot", "composter", "cauldron",
                                "campfire", "decorated_pot", "frame", "chiseled_bookshelf", "cake", "respawn_anchor",
                                "vault", "trial_spawner", "end_portal_frame", "lectern", "jukebox"})
    if (n.find(keep) != std::string_view::npos) return false;
  return true;
}

/**
 * 玩家自己点的这一下（不是我们的）：拿着方块、站着、点的是熔炉这类时不让游戏互动（true），按住潜行后再按一下
 * 放（tapPoll 接着做）。
 */
bool noInteract(void *gm, const BlockPos *pos, std::uint8_t face, std::uint8_t hand, bool hold) {
  if (!gNoInteract.load(std::memory_order_relaxed) || !pos || face > 5 || hand != 0 || !input::sneakReady())
    return false;
  Ctx c;
  if (!context(gm, c)) return false; // 服务器那边的
  const auto held = heldName(c.player, hand);
  if (held.empty() || held.find("bucket") != std::string::npos || !schematic::isBlockItem(held)) return false;
  {
    std::lock_guard lock(gReadMutex);
    ensureMap();
    const auto *n = blockName(worldBlock(c, pos->x, pos->y, pos->z));
    if (!n || !noInteractBlock(*n)) return false;
  }
  if (gSneak.stage != 0 || hold) return true; // 正在放上一个，或按住不放：不互动，等这一个放完
  if (input::sneaking() != 0) return false;  // 已经潜行着（游戏自己会放），或读不到
  gSneak = {*pos, face, nowNs(), 0, 1};
  input::setForceSneak(true);
  return true;
}

/** 我们按的那一下（潜行着）：准星还对着那一面就照游戏的放，不对就不放。 */
bool sneakTap(void *gm, const BlockPos *pos, std::uint8_t face, std::uint8_t hand, bool sim, bool &r) {
  if (gTap.load(std::memory_order_relaxed) != Tap::Sneak || gSneak.stage != 2) return false;
  const std::int64_t now = nowNs();
  if (now - gTapAt.load() > 250000000) return false;
  gTap = Tap::None;
  gTapConsumed = true;
  gSneak.stage = 3;
  gSneak.doneAt = now;
  if (pos && pos->x == gSneak.pos.x && pos->y == gSneak.pos.y && pos->z == gSneak.pos.z && face == gSneak.face) {
    Busy busy;
    r = reinterpret_cast<BuildFn>(gBuildOrig)(gm, pos, face, hand, sim);
  } else {
    r = false;
    sneakNote("准星移开了，没放");
  }
  (r ? gSneakPlaced : gSneakFailed)++;
  return true;
}

bool buildDetour(void *gm, const BlockPos *pos, std::uint8_t face, std::uint8_t hand, bool sim) {
  const auto orig = reinterpret_cast<BuildFn>(gBuildOrig);
  if (bool r; sneakTap(gm, pos, face, hand, sim, r)) return r;
  if (bool r; tapDetour(gm, hand, sim, r)) return r;
  const bool hold = std::exchange(tHold, false);
  const std::int64_t now = hold ? tHoldNow : nowNs();
  const bool own = tBusy; // 我们自己调的（改道放的）：照原样
  // 照原样交给游戏的：点着熔炉这类的，站着时不让它互动
  auto vanilla = [&] { return !own && noInteract(gm, pos, face, hand, hold) ? false : orig(gm, pos, face, hand, sim); };
  if (tBusy || !gOn.load(std::memory_order_relaxed) || !pos || face > 5)
    return !due(false, hold, now) ? false : vanilla();
  Busy busy;
  Ctx c;
  const auto plan = currentPlan();
  if (!plan || !plan->structure || !context(gm, c))
    return !due(false, hold, now) ? false : vanilla();
  se::Query q;
  q.ray = rayOf(c, 6.0);
  q.hitBlock = true;
  q.hit = {pos->x, pos->y, pos->z};
  q.hitFace = face;
  q.held = heldName(c.player, hand);
  // 矿车、盔甲架这类：点到投影里那个实体的铁轨 / 脚下；附近没有就照原样，不拦
  if (schematic::isEntityItem(q.held)) {
    const auto t = findEntityTarget(c, plan, q.held);
    if (!t) return !due(false, hold, now) ? false : vanilla();
    if (!due(true, hold, now)) return false;
    const bool r = placeEntity(gm, c, *t, hand, sim);
    if (r) gHoldLast = now;
    return r;
  }
  auto d = decideFor(c, *plan, q);
  if (hand == 0) switch (pickFor(c, *plan, d, q.held, now)) {
    case Pick::Waiting: return false; // 到手后按一下使用键放
    case Pick::Switched: // 快捷栏里的已经切到手上：照新拿的再看一遍，这一下就放
      q.held = d.item;
      d = decideFor(c, *plan, q);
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
    return stamp(redirect(gm, c, *plan, d, hand, sim));
  case se::Action::Block:
    if (!hold) note(d, d.why); // 按住时每帧都会来一次：只算按下去那一下
    return false;
  default: break;
  }
  // 照原样放的（准星正对着要放的格子、点着箱子漏斗这类方块放的……）：放进投影里的格子和改道放的同一个节奏，
  // 也改方向
  int cellIdx = -1;
  bool inPlan = false; // 放进投影里的格子（手上的东西对不对都算）
  schematic::Vec3i cell{};
  if (!q.held.empty()) {
    std::lock_guard lock(gReadMutex);
    const auto *at = blockName(worldBlock(c, pos->x, pos->y, pos->z));
    // 点的方块能被替换（草、雪、水）时放在它这一格，否则放在点的那一面外面
    cell = at && schematic::isReplaceable(*at)
               ? schematic::Vec3i{pos->x, pos->y, pos->z}
               : schematic::Vec3i{pos->x + se::kFaceDir[face][0], pos->y + se::kFaceDir[face][1],
                                  pos->z + se::kFaceDir[face][2]};
    cellIdx = expectedAt(*plan, cell.x, cell.y, cell.z);
    inPlan = cellIdx >= 0;
    if (cellIdx >= 0 && schematic::heldItemFor(plan->expected[std::size_t(cellIdx)]).first != q.held) cellIdx = -1;
  }
  if (!due(cellIdx >= 0, hold, now)) return false;
  const bool r = vanilla();
  if (r && inPlan) {
    std::lock_guard lock(gMutex);
    notePlacedLocked(cell);
  }
  if (cellIdx >= 0) queueFix(*plan, cell, cellIdx);
  return stamp(r);
}

bool useItemDetour(void *gm, void *stack, std::uintptr_t a2, std::uintptr_t a3) {
  const auto orig = reinterpret_cast<UseItemFn>(gUseOrig);
  if (gTap.load(std::memory_order_relaxed) == Tap::Sneak && gSneak.stage == 2) { // 准星移到空中了：不放
    gTap = Tap::None;
    gTapConsumed = true;
    gSneak.stage = 3;
    gSneak.doneAt = nowNs();
    gSneakFailed++;
    sneakNote("准星移开了，没放");
    return false;
  }
  if (bool r; tapDetour(gm, 0, false, r)) return r;
  if (tBusy || !gOn.load(std::memory_order_relaxed)) return orig(gm, stack, a2, a3);
  Busy busy;
  Ctx c;
  const auto plan = currentPlan();
  if (!plan || !plan->structure || !context(gm, c)) return orig(gm, stack, a2, a3);
  std::int32_t type;
  std::memcpy(&type, c.hr + kHrType, sizeof(type));
  if (type == 0) return orig(gm, stack, a2, a3); // 点中方块走 buildBlock
  se::Query q;
  q.ray = rayOf(c, 6.0);
  q.hitBlock = false;
  {
    std::lock_guard lock(gReadMutex);
    ensureMap();
    q.held = itemName(stack);
  }
  if (schematic::isEntityItem(q.held)) {
    const auto t = findEntityTarget(c, plan, q.held);
    if (!t) return orig(gm, stack, a2, a3);
    const std::int64_t now = nowNs();
    if (!due(true, false, now)) return false;
    const bool r = placeEntity(gm, c, *t, 0, false);
    if (r) gHoldLast = now;
    return r;
  }
  q.redirectOnly = true; // 吃东西、扔东西照旧
  auto d = decideFor(c, *plan, q);
  switch (pickFor(c, *plan, d, q.held, nowNs())) {
  case Pick::Waiting: return false;
  case Pick::Switched:
    q.held = d.item;
    d = decideFor(c, *plan, q);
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
    if (!due(true, false, now)) return false; // 和点方块放的同一个节奏
    const bool r = redirect(gm, c, *plan, d, 0, false);
    if (r) gHoldLast = now;
    return r;
  }
  return orig(gm, stack, a2, a3);
}

/**
 * 按住放置键：游戏每隔 200 毫秒才调一次 buildBlock。有投影时让它每次都调（mLastBuildTime 清零），
 * 放不放由 buildDetour 按节奏定：放进投影里的（改道的、照原样的）都按设的速度，放到投影外面的还是游戏
 * 自己的 200 毫秒。放了的话游戏会记下新的时间，没放就改回去。
 */
void continueDetour(void *gm, const BlockPos *pos, std::uint8_t face, std::uint8_t hand, float scale) {
  const auto orig = reinterpret_cast<ContinueFn>(gContinueOrig);
  // 我们按的那一下还没松开：照游戏自己的（200 毫秒内不会再放）；不然就是玩家自己按住的
  if (const auto t = nowNs(); t - gTapAt.load(std::memory_order_relaxed) < 200000000) return orig(gm, pos, face, hand, scale);
  else gUserHoldAt = t;
  const int ms = gHoldMs.load(std::memory_order_relaxed);
  if (tBusy || !gOn.load(std::memory_order_relaxed) || ms <= 0 || !gm || !pos) return orig(gm, pos, face, hand, scale);
  bool planned;
  {
    std::lock_guard lock(gMutex);
    planned = gPlan && gPlan->structure;
  }
  void *player = *reinterpret_cast<void **>(reinterpret_cast<std::uintptr_t>(gm) + 8);
  if (!planned || !player || !reinterpret_cast<BoolFn>(at(kIsClientSide))(player))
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
std::unordered_map<std::uint64_t, int> gHandFails;  // gMutex：格子（handKey）点了几次游戏没放
std::unordered_set<std::uint64_t> gHandGaveUp;       // gMutex：不再点的
std::set<std::array<int, 3>> gHandGaveUpCells;       // gMutex：其中的方块格子
std::string gHandNote;                               // gMutex：在等什么
// 只在客户端线程：
double gHandBudget = 0;          // 攒下能放的份数（按设的速度攒，最多 0.25 秒的量）
std::int64_t gHandBudgetAt = 0;
std::string gHandWant;      // 叫服务器那边拿到手上的
std::int64_t gHandWantAt = 0;
std::unordered_map<std::string, std::int64_t> gHandSkip; // 拿不到手上的物品：到这个时间前先放别的
std::unordered_map<std::uint64_t, std::int64_t> gHandTried; // 刚点过的格子：等世界里那格变过来

std::uint64_t handKey(const HandOp &op) {
  return (std::uint64_t(std::uint32_t(op.cell.x) & 0x3FFFFFF) << 38) ^
         (std::uint64_t(std::uint32_t(op.cell.z) & 0x3FFFFFF) << 12) ^ (std::uint64_t(std::uint32_t(op.cell.y) & 0xFFF)) ^
         (op.palette < 0 ? 1ull << 37 : 0);
}

/** 世界里现在放得下（拿着 gReadMutex）；方块的话 click 写点哪里。 */
bool handPossible(const Ctx &c, const Plan &plan, const HandOp &op, se::Click &click) {
  const auto *in = blockName(worldBlock(c, op.cell.x, op.cell.y, op.cell.z));
  if (op.palette < 0) {
    if (op.onRail) return in && schematic::isRail(*in);
    const auto *under = blockName(worldBlock(c, op.cell.x, op.cell.y - 1, op.cell.z));
    return under && !schematic::isReplaceable(*under) && !se::isInteractive(*under) &&
           (!in || schematic::isReplaceable(*in));
  }
  if (!in || !schematic::isReplaceable(*in) || std::size_t(op.palette) >= plan.expected.size()) return false;
  const auto choice = se::chooseClick(
      plan.expected[std::size_t(op.palette)], op.cell,
      [&](int x, int y, int z) {
        const auto *n = blockName(worldBlock(c, x, y, z));
        return n && !schematic::isReplaceable(*n) && !se::isInteractive(*n);
      },
      -1, gAir.load(std::memory_order_relaxed));
  if (!choice) return false;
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
                 const std::unordered_set<std::uint64_t> &gaveUp, std::string &held, std::string &note) {
  const HandOp *pick = nullptr, *next = nullptr; // 手上的能放的；第一个放得下但手上不是它的
  se::Click pickClick, nextClick;
  for (const auto &op : ops) {
    if (gHandSkip.count(op.item) || gHandTried.count(handKey(op)) || gaveUp.count(handKey(op))) continue;
    if (op.palette < 0 && done.count(op.entity)) continue;
    se::Click click;
    {
      std::lock_guard lock(gReadMutex);
      ensureMap();
      if (!handPossible(c, plan, op, click)) continue;
    }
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
    t.cell = pick->cell;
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
  gHandTried[handKey(*pick)] = now;
  std::lock_guard lock(gMutex);
  (r ? gHandPlaced : gHandFailed)++;
  if (!r && ++gHandFails[handKey(*pick)] >= 2 && gHandGaveUp.size() < 4096) {
    gHandGaveUp.insert(handKey(*pick));
    if (pick->palette >= 0) gHandGaveUpCells.insert({pick->cell.x, pick->cell.y, pick->cell.z});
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
    gaveUp = gHandGaveUp;
  }
  if (!ops || ops->empty()) {
    gHandIdleUntil = now + 1000000000;
    return false;
  }
  std::erase_if(gHandTried, [&](const auto &p) { return now - p.second > 1500000000; });
  std::erase_if(gHandSkip, [&](const auto &p) { return p.second < now; });
  std::string held, note;
  bool any = false;
  HandStep last = HandStep::Nothing;
  for (int n = std::max(1, int(gHandBudget)); n > 0; n--) {
    held = heldName(c.player, hand); // 放完一组手上可能空了
    last = handOne(gm, c, plan, hand, sim, now, *ops, done, gaveUp, held, note);
    if (last != HandStep::Placed && last != HandStep::Failed) break;
    gHandBudget = std::max(0.0, gHandBudget - 1);
    any |= last == HandStep::Placed;
  }
  if (last == HandStep::Waiting) gHandIdleUntil = now + 150000000; // 服务器那边拿过来要一两刻
  else if (last == HandStep::Nothing && !any) {
    gHandIdleUntil = now + 1000000000; // 附近一个都放不了：歇一秒，不白按
    note = "附近现在没有能放的";
  }
  std::lock_guard lock(gMutex);
  gHandNote = std::move(note);
  return any;
}

/** InputAssist 每个输入刻问一次（客户端线程）：现在要不要替玩家按一下使用键。 */
bool tapPoll(bool live) {
  const std::int64_t now = nowNs();
  if (gSneak.stage && (!live || !gHooked)) { // 开了界面、切出去：不放了
    input::setForceSneak(false);
    gSneak.stage = 0;
  }
  if (!live || !gHooked) return false;
  if (now - gTapAt.load(std::memory_order_relaxed) < 50000000) return false; // 上一下还没完
  if (gLastTap != Tap::None) { // 上一下：游戏调没调放方块（准星对着生物、开着界面时不调）
    if (!gTapConsumed && gLastTap == Tap::Hand && ++gHandMisses >= 3) {
      gHandMisses = 0;
      gHandIdleUntil = now + 2000000000;
      std::lock_guard lock(gMutex);
      gHandNote = "按了使用键游戏没反应（准星对着生物、或开着界面？）";
    } else if (gTapConsumed) {
      gHandMisses = 0;
    }
    gLastTap = Tap::None;
  }
  if (gSneak.stage) { // 站着点了熔炉这类：按住潜行 → 生效了按一下使用键 → 放完过一会儿松开
    auto stop = [&](const char *why) {
      input::setForceSneak(false);
      gSneak.stage = 0;
      if (why) {
        gSneakFailed++;
        sneakNote(why);
      }
    };
    if (gSneak.stage == 3) {
      if (now - gSneak.doneAt >= 100000000) stop(nullptr); // 服务器那边也看到潜行着放下了
    } else if (gSneak.stage == 2) {
      if (now - gTapAt.load() > 300000000) stop("按了使用键游戏没反应");
    } else if (now - gSneak.at > 1000000000) {
      stop(input::sneaking() == 1 ? "一直按着使用键" : "按了潜行没生效");
    } else if (now - gSneak.at >= 150000000 && input::sneaking() == 1 &&
               now - gUserHoldAt.load(std::memory_order_relaxed) >= 200000000) {
      gSneak.stage = 2;
      gTap = Tap::Sneak;
      gTapAt = now;
      gLastTap = Tap::Sneak;
      gTapConsumed = false;
      return true;
    }
    return false;
  }
  if (now - gUserHoldAt.load(std::memory_order_relaxed) < 200000000) return false; // 玩家自己按着
  Tap tap = Tap::None;
  if (gPendingSet && gOn.load(std::memory_order_relaxed)) {
    if (now - gPending.at > 1500000000) gPendingSet = false;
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
  if (tap == Tap::None && gHandOn.load(std::memory_order_relaxed) && now >= gHandIdleUntil && gHandBudget >= 1) {
    std::lock_guard lock(gMutex);
    if (gHandOps && !gHandOps->empty() && gPlan && gPlan->structure) tap = Tap::Hand;
  }
  if (tap == Tap::None) return false;
  gTap = tap;
  gTapAt = now;
  gLastTap = tap;
  gTapConsumed = false;
  return true;
}

} // namespace

void setHandPrinter(bool on, int perSecond) {
  gHandOn = on && handReady();
  gHandRate = std::clamp(perSecond, 1, 60);
}

void setNoInteract(bool on) { gNoInteract = on && noInteractReady(); }

bool noInteractReady() { return gHooked && input::sneakReady(); }

std::string noInteractStatus() {
  std::string s = "站立不互动：";
  if (!gHooked) return s + "没挂上（这个游戏版本不支持）";
  if (!input::sneakReady()) return s + "等自动按键（潜行、使用键）可用";
  if (gSneakPlaced.load() + gSneakFailed.load() == 0) return {}; // 还没用过：不占一行
  s += "替你潜行放了 " + std::to_string(gSneakPlaced.load()) + " 个，没放成 " + std::to_string(gSneakFailed.load()) + " 个";
  std::lock_guard lock(gMutex);
  if (!gSneakNote.empty()) s += "  " + gSneakNote;
  return s;
}

void setHandOps(std::vector<HandOp> ops) {
  auto p = std::make_shared<const std::vector<HandOp>>(std::move(ops));
  std::lock_guard lock(gMutex);
  gHandOps = std::move(p);
}

bool handReady() { return gHooked && input::tapsReady(); }

std::set<std::array<int, 3>> handGaveUp() {
  std::lock_guard lock(gMutex);
  return gHandGaveUpCells;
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
  const auto now = Clock::now();
  if (!empty && now - gMapAt < std::chrono::seconds(1)) return;
  gMapAt = now;
  gWantMap = false;
  ReadableMap map;
  map.load(); // 在 worker 线程读，换进去只要一下
  std::lock_guard lock(gReadMutex);
  gMap = std::move(map);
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
  if (pl::memory::hook(reinterpret_cast<void *>(at(kBuildBlock)), reinterpret_cast<void *>(&buildDetour),
                       &gBuildOrig) != 0 ||
      !gBuildOrig) {
    gInstallNote = "轻松放置用不了：放方块的函数挂不上";
    status = gInstallNote;
    return true;
  }
  if (pl::memory::hook(reinterpret_cast<void *>(at(kUseItem)), reinterpret_cast<void *>(&useItemDetour),
                       &gUseOrig) != 0 ||
      !gUseOrig)
    gUseOrig = nullptr;
  if (pl::memory::hook(reinterpret_cast<void *>(at(kContinueBuild)), reinterpret_cast<void *>(&continueDetour),
                       &gContinueOrig) != 0 ||
      !gContinueOrig)
    gContinueOrig = nullptr;
  input::setTapPoll(&tapPoll); // 打印机手放、换上物品后放：按使用键
  gHooked = true;
  gInstallNote = std::string("轻松放置：已接上") + (gUseOrig ? "" : "（点空中的那条没挂上）") +
                 (gContinueOrig ? "" : "（按住连放的那条没挂上）");
  status = gInstallNote;
  return true;
}

void set(const Options &o) {
  gOn = o.on && gHooked;
  gProtect = o.protect;
  gFix = o.fix;
  gAir = o.air;
  gPick = o.pick;
  gHoldMs = o.perSecond > 5 ? 1000 / std::min(o.perSecond, 40) : 0;
}

void setPlan(std::shared_ptr<const Plan> plan) {
  std::lock_guard lock(gMutex);
  if (plan && plan->structure) { // 换了结构或摆放：放下的实体重新算
    const auto &p = plan->placement;
    char key[128];
    std::snprintf(key, sizeof(key), "%p|%d,%d,%d|%d%d%d", static_cast<const void *>(plan->structure.get()), p.origin.x,
                  p.origin.y, p.origin.z, p.transform.rot, int(p.transform.mirrorX), int(p.transform.mirrorZ));
    if (gDoneFor != key) {
      gDone.clear(), gDoneFor = key;
      gHandFails.clear(), gHandGaveUp.clear(), gHandGaveUpCells.clear();
    }
  }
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
  const auto from = Clock::now() - std::chrono::milliseconds(ms);
  std::erase_if(gPlaced, [&](const auto &p) { return p.second < from; });
  std::vector<schematic::Vec3i> out;
  out.reserve(gPlaced.size());
  for (const auto &[cell, at] : gPlaced) out.push_back(cell);
  return out;
}

std::string status() {
  std::lock_guard lock(gMutex);
  std::string s = gInstallNote;
  if (gHooked)
    s += "  放了 " + std::to_string(gRedirects) + " 次，拦了 " + std::to_string(gBlocked) + " 次，改方向 " +
         std::to_string(server::fixesDone()) + " 次" +
         (gLast.empty() ? "" : "，最后一格 " + gLast) +
         (gAirGapShow.load(std::memory_order_relaxed) > 0
              ? "，对着空中游戏约每 " + std::to_string(gAirGapShow.load(std::memory_order_relaxed)) + " 毫秒调一次"
              : "");
  if (gHooked && gPick.load(std::memory_order_relaxed))
    s += "\n换物品：快捷栏直接切 " + std::to_string(gSwitches.load()) + " 次，叫服务器拿 " +
         std::to_string(gPickAsks.load()) + " 次（拿到后放 " + std::to_string(gPickArrived.load()) + "，没拿到 " +
         std::to_string(gPickMissed.load()) + "），提前放进快捷栏 " + std::to_string(server::hotbarStocked()) + " 个" +
         (gPickProblem.empty() ? "" : "  " + gPickProblem);
  return s;
}

} // namespace lamium::game::easy
