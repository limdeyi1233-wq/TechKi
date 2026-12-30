#include "game/EntityBoxes.h"
#include "game/BlockReader.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cinttypes>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "game/BlockTag.h"
#include "game/GameNames.h"
#include "game/Memory.h"
#include "game/ServerBridge.h"
#include "game/SoulFreecam.h"
#include "render/Projection.h"
#include "render/Shapes.h"

namespace lamium::game {

namespace {

constexpr std::size_t kGetBlockSlot = 2; // after the two destructors: getBlock(BlockPos const&) const
constexpr std::size_t kGetExtraBlockSlot = 5; // getExtraBlock(BlockPos const&) const: the second layer
constexpr double kPerFrame = 1200, kFarPerFrame = 600; // cells read in a 60th of a second: of the main list, of the far one

struct BlockPos {
  int x, y, z;
};
using GetBlockFn = const void *(*)(const void *self, const BlockPos *pos);

std::mutex gMutex; // queries, snapshots, status

/** A list of cells read over and over, some each frame. What a whole round saw is published when something in it is new. */
struct Pass {
  // Under gMutex. The snapshots are written by the render thread only: it needs no lock to read them.
  std::shared_ptr<const CellList> asked = std::make_shared<CellList>(), askedExtra = asked; // extra: of these the second layer
  std::uint64_t askedGen = 0;
  std::shared_ptr<const BlockSnapshot> seen, seenExtra;
  std::uint64_t seenGen = 0; // askedGen of the last complete round
  std::atomic<std::size_t> away{0}; // of its cells: in chunks that are not loaded, never seen
  // Render thread only.
  std::shared_ptr<const CellList> work = asked, workExtra = asked;
  std::uint64_t workGen = ~0ull;
  std::size_t cursor = 0; // over work, then workExtra: what this round read so far; the blocks are in pending
  std::vector<const BlockInfo *> pending, pendingExtra;
  bool changed = false; // the round in progress read something the published one does not have
  std::size_t pendingAway = 0;

  void restart() { cursor = 0; }
  void takeAsked() { // gMutex held
    if (workGen == askedGen) return;
    work = asked, workExtra = askedExtra;
    workGen = askedGen;
    restart();
  }
  std::size_t read(const ReadableMap &map, std::size_t most);
  void publish(); // gMutex held
};
Pass gPass, gFar; // what is asked for near the player; the projection's blocks farther away
std::string gStatus = "方块读取：等待进入世界";
std::atomic<std::uint32_t> gHeight{0}; // the world's lowest y | the one above its highest << 16; 0 not known
std::string gReport;

// Render thread only.
std::uintptr_t gSource = 0;        // the IConstBlockSource
std::uint64_t gSourceGeneration = 1; // another one, or another world, since
// Where it was found: a field of the renderer, or (inner != npos) a field of the object that field points to.
struct SourcePath {
  std::size_t off = 0, inner = std::string::npos;
  std::uintptr_t p = 0;
};
SourcePath gSourcePath;
std::vector<SourcePath> gSourceCands; // all found, the one in use among them
std::uint64_t gFramesSinceCheck = 0;
std::uintptr_t gSourceVtable = 0;
const void *gLastRenderer = nullptr;
BlockCache gBlocks;
// The cells of gPass near the camera, read again every few frames so a block just placed or broken shows at once.
constexpr int kNearRadius = 6;
constexpr std::size_t kNearMax = 2500;
std::shared_ptr<const CellList> gNearWork;
std::vector<std::size_t> gNearPlaces; // of gNearWork in gPass.work
std::uint64_t gNearWorkGen = ~0ull;
int gNearAt[3] = {0, 0, 0};
unsigned gNearFrame = 0;
std::vector<const BlockInfo *> gNearRead;
std::shared_ptr<const BlockSnapshot> gNearLast;     // render thread's copy of gNearSnapshot
std::shared_ptr<const BlockSnapshot> gNearSnapshot; // under gMutex
std::uint64_t gFramesSinceSearch = 0;
unsigned gSearches = 0; // since the source was lost
std::uint64_t gFramesSinceMap = 0; // since a new map was asked for
std::string gFeetName;

bool inModule(std::uintptr_t p, std::uintptr_t lo, std::uintptr_t hi) { return p >= lo && p < hi; }

const BlockInfo *infoFor(const ReadableMap &map, std::uintptr_t block) { return gBlocks.get(map, block); }

const void *getBlock(int x, int y, int z, bool extra = false) {
  const BlockPos pos{x, y, z};
  const auto vptr = *reinterpret_cast<const std::uintptr_t *>(gSource);
  const auto fn = *reinterpret_cast<const GetBlockFn *>(vptr + (extra ? kGetExtraBlockSlot : kGetBlockSlot) * 8);
  return fn(reinterpret_cast<const void *>(gSource), &pos);
}

/**
 * Chunks that were not loaded when one of their cells had its turn, and since when they are: the game gets a chunk's
 * blocks a moment after the chunk, until then they read as air.
 */
std::unordered_map<std::uint64_t, std::optional<std::chrono::steady_clock::time_point>> gNewChunks;
constexpr std::size_t kMostNewChunks = 4096; // more are not remembered

std::uint64_t chunkKey(int x, int z) { return std::uint64_t(std::uint32_t(x)) << 32 | std::uint32_t(z); }

/** Every few frames: which of them came. */
void watchNewChunks() {
  static std::size_t frames = 0;
  if (++frames < 8 + gNewChunks.size() / 64) return; // many of them: less often
  frames = 0;
  const auto now = std::chrono::steady_clock::now();
  for (auto &[key, since] : gNewChunks) {
    if (!server::chunkLoaded(gSource, std::int32_t(key >> 32), std::int32_t(key))) since.reset(); // came and went again
    else if (!since) since = now;
  }
}

/** Whether what getBlock says in this chunk is so: where it is not loaded, or its blocks are still to come, it says air. */
bool blocksThere(int x, int z) {
  const auto it = gNewChunks.find(chunkKey(x, z));
  if (!server::chunkLoaded(gSource, x, z)) {
    if (it != gNewChunks.end()) it->second.reset();
    else if (gNewChunks.size() < kMostNewChunks) gNewChunks.try_emplace(chunkKey(x, z));
    return false;
  }
  if (it == gNewChunks.end()) return true;
  if (!it->second || std::chrono::steady_clock::now() - *it->second < std::chrono::milliseconds(700)) return false;
  gNewChunks.erase(it);
  return true;
}

/** blocksThere of the cells' chunks, for many cells in a row. */
class Loaded {
  int mX = INT_MIN, mZ = INT_MIN;
  bool mIs = true;

public:
  bool operator()(const schematic::Vec3i &q) {
    if (q.x >> 4 != mX || q.z >> 4 != mZ) mX = q.x >> 4, mZ = q.z >> 4, mIs = blocksThere(mX, mZ);
    return mIs;
  }
};

/** Reads on, `most` cells at most; returns how many held a block that is not known. */
std::size_t Pass::read(const ReadableMap &map, std::size_t most) {
  if (!cursor) {
    pending.assign(work->size(), nullptr), pendingExtra.assign(workExtra->size(), nullptr);
    changed = !seen || !seenExtra || seen->cells() != work || seenExtra->cells() != workExtra;
    pendingAway = 0;
  }
  std::size_t failed = 0;
  Loaded loaded;
  for (std::size_t done = 0; cursor < work->size() + workExtra->size() && done < most; cursor++, done++) {
    const bool extra = cursor >= work->size();
    const auto i = extra ? cursor - work->size() : cursor;
    const auto &list = extra ? workExtra : work;
    const auto &before = extra ? seenExtra : seen;
    const auto &q = (*list)[i];
    const auto *last = !before ? nullptr : before->cells() == list ? (*before)[i] : before->at(q.x, q.y, q.z);
    const BlockInfo *info = last; // too far away: as it was seen last, if ever
    if (loaded(q)) failed += !(info = infoFor(map, reinterpret_cast<std::uintptr_t>(getBlock(q.x, q.y, q.z, extra))));
    else if (!last && !extra) pendingAway++;
    (extra ? pendingExtra : pending)[i] = info;
    changed |= info != last;
  }
  return failed;
}

/** When a round is complete: published if something is new, and the next one starts. */
void Pass::publish() {
  if (cursor < work->size() + workExtra->size()) return;
  if (changed)
    seen = std::make_shared<BlockSnapshot>(work, std::move(pending)),
    seenExtra = std::make_shared<BlockSnapshot>(workExtra, std::move(pendingExtra));
  away = pendingAway;
  seenGen = workGen;
  restart();
}

/** Whether p is a BlockSource whose getBlock is in the game. */
bool isBlockSource(const ReadableMap &map, std::uintptr_t p, std::uintptr_t lo, std::uintptr_t hi,
                   std::uintptr_t knownVtable) {
  if (untag(p) < 0x10000 || (p & 7)) return false;
  auto vptr = map.read<std::uintptr_t>(p);
  if (!vptr) return false;
  if (knownVtable) return *vptr == knownVtable;
  if (typeNameOf(map, p) != "11BlockSource") return false; // not the tessellator's or other look-alikes
  auto offsetToTop = map.read<std::int64_t>(*vptr - 16);
  if (!offsetToTop || *offsetToTop != 0) return false; // must be the primary vtable, where slot 2 is getBlock
  auto fn = map.read<std::uintptr_t>(*vptr + kGetBlockSlot * 8);
  return fn && inModule(*fn, lo, hi);
}

enum class Life : std::uint8_t { Gone, Unknown, Shared };

/**
 * Whether the block source at p is still in use. The game keeps them by shared_ptr (enable_shared_from_this: itself at +8,
 * its counts at +16, in them at +8 the owners less one). One given up (another world, another dimension) stays in memory
 * as it was until something else is put there, vtable and all, but to ask it for blocks is a crash. Unknown: a part of
 * some other object, not kept that way. The same in every version from 1.21.130 to 1.26.71.
 */
Life lifeOf(std::uintptr_t p) {
  std::uintptr_t self[2];
  if (!copyMemory(self, p + 8, sizeof(self))) return Life::Gone;
  if (!self[0] && !self[1]) return Life::Unknown;
  std::int64_t owners = -1;
  return self[0] == p && copyMemory(&owners, self[1] + 8, sizeof(owners)) && owners >= 0 ? Life::Shared : Life::Gone;
}

std::uintptr_t readPath(const std::uint8_t *renderer, std::size_t len, const SourcePath &sp) {
  if (sp.off + 8 > len) return 0;
  std::uintptr_t p;
  std::memcpy(&p, renderer + sp.off, 8);
  if (sp.inner == std::string::npos) return p;
  if (untag(p) < 0x10000 || (p & 7) || !copyMemory(&p, p + sp.inner, 8)) return 0;
  return p;
}

/** Blocks other than air in a small box under the feet, through source p. */
int solidAround(const ReadableMap &map, std::uintptr_t p, const float *pos) {
  const auto keep = gSource;
  gSource = p;
  const int fx = int(std::floor(pos[0])), fy = int(std::floor(pos[1] - 1.62f + 0.01f)), fz = int(std::floor(pos[2]));
  int solid = 0;
  for (int dy = -1; dy >= -6; dy--)
    for (int dz = -1; dz <= 1; dz++)
      for (int dx = -1; dx <= 1; dx++) {
        const auto *info = infoFor(map, reinterpret_cast<std::uintptr_t>(getBlock(fx + dx, fy + dy, fz + dz)));
        if (info && info->name != "minecraft:air") solid++;
      }
  gSource = keep;
  return solid;
}

/**
 * Uses the candidate with the most blocks under the feet; the one in use when none has more. Those that are part of
 * another object, which may be gone, are asked only when no other has any.
 */
void pickSource(const std::uint8_t *renderer, std::size_t len, const ReadableMap &map, const float *pos) {
  int best = -1;
  SourcePath pick;
  std::string counts;
  for (const auto life : {Life::Shared, Life::Unknown}) {
    if (best > 0) break;
    for (auto &c : gSourceCands) {
      c.p = readPath(renderer, len, c);
      std::uintptr_t vptr = 0;
      if (!c.p || !copyMemory(&vptr, c.p, 8) || vptr != gSourceVtable || lifeOf(c.p) != life) continue; // or gone since
      const int n = solidAround(map, c.p, pos);
      counts += " " + std::to_string(n);
      if (n > best || (n == best && c.p == gSource)) best = n, pick = c;
    }
    counts += life == Life::Shared ? " |" : "";
  }
  if (best < 0) return;
  gSource = pick.p;
  gSourcePath = pick;
  char buf[200];
  if (pick.inner == std::string::npos)
    std::snprintf(buf, sizeof(buf), "block_source=+0x%zx, %zu found (solid:%s)\n", pick.off, gSourceCands.size(),
                  counts.c_str());
  else
    std::snprintf(buf, sizeof(buf), "block_source=[+0x%zx]+0x%zx, %zu found (solid:%s)\n", pick.off, pick.inner,
                  gSourceCands.size(), counts.c_str());
  gReport = buf;
}

/** The renderer's fields holding a block source, then those of the objects its fields point to. */
bool findSource(const std::uint8_t *renderer, std::size_t len, const ReadableMap &map, std::uintptr_t lo,
                std::uintptr_t hi, const float *pos) {
  gSourceCands.clear();
  ReadableMap safe = map; // many of these words are no pointers, or to what is gone by now
  safe.careful(true);
  std::vector<std::uintptr_t> fields; // of the renderer, 0 where the same came before
  std::unordered_set<std::uintptr_t> seen;
  for (std::size_t off = 0; off + 8 <= len; off += 8) {
    const auto p = safe.read<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(renderer) + off).value_or(0);
    fields.push_back(seen.insert(p).second ? p : 0);
  }
  std::uintptr_t vtable = 0;
  for (std::size_t i = 0; i < fields.size(); i++) {
    if (!isBlockSource(safe, fields[i], lo, hi, 0)) continue;
    gSourceCands.push_back({i * 8, std::string::npos, fields[i]});
    if (!vtable) vtable = safe.read<std::uintptr_t>(fields[i]).value_or(0);
  }
  gSourceVtable = vtable;
  // One level further, by the same vtable (cheap to compare).
  for (std::size_t i = 0; vtable && i < fields.size() && gSourceCands.size() < 16; i++) {
    if (untag(fields[i]) < 0x10000 || (fields[i] & 7)) continue;
    const std::size_t olen = safe.span(fields[i], 0x800);
    for (std::size_t in = 0; in + 8 <= olen && gSourceCands.size() < 16; in += 8) {
      const auto p = safe.read<std::uintptr_t>(fields[i] + in);
      if (!p) break; // gone
      if (seen.insert(*p).second && isBlockSource(safe, *p, lo, hi, vtable)) gSourceCands.push_back({i * 8, in, *p});
    }
  }
  if (gSourceCands.empty()) return false;
  pickSource(renderer, len, map, pos);
  return gSource != 0;
}

// ---- light levels ----

std::string gLightProblem; // under gMutex

// BlockSource::_getRawBrightness(pos, skyDarken, accountForNight): the brightest of the block light and the sky
// light minus skyDarken. Found inside getBrightness (a virtual function), which calls it.
// getRawBrightness(pos, skyDarken, bool, bool): 1.26 has three arguments after pos (the fourth register is not read
// there), 1.21.130 four; getBrightness passes true for the flags in both.
using RawBrightnessFn = std::uint8_t (*)(const void *self, const BlockPos *pos, std::uint8_t skyDarken, bool night,
                                         bool flag);
RawBrightnessFn gRawBrightness = nullptr;
bool gRawSearched = false;

// ---- redstone power ----

constexpr int kPowerCallsPerFrame = 2500;

std::atomic_bool gPowerOn{false};
std::atomic_int gPowerRadius{12}, gPowerHeight{6};
std::shared_ptr<const PowerSnapshot> gPowerSnap; // under gMutex

struct PowerState {
  struct Kind {
    std::uint8_t fill;         // render::Fill
    render::Standing standing; // for the edge guard
    bool arms = false;         // a fence or pane whose arms only the blocks around tell
    bool hides = false;        // one cannot see an entity through it (hidesEntities)
  };
  std::unordered_map<const BlockInfo *, Kind> kinds;
  std::map<std::tuple<const BlockInfo *, const BlockInfo *, int>, bool> joined; // fence, neighbour, side
  struct Power {
    int power = -1; // -1: nothing to show
    float top = 0;  // height of its top
    PowerKind kind = PowerKind::Wire;
  };
  std::unordered_map<const BlockInfo *, Power> powers;
  int minX = 0, minY = 0, minZ = 0, sx = 0, sy = 0, sz = 0;
  std::vector<std::uint8_t> grid;
  std::size_t cursor = 0;
  std::vector<PowerCell> cells;
  bool active = false;
} gPower;

constexpr std::uint32_t kMovW3_1 = 0x52800023;   // mov w3, #1
constexpr std::uint32_t kAndX2X0_FF = 0x92401C02; // and x2, x0, #0xff
constexpr std::uint32_t kLdrbW2 = 0x39400002;     // ldrb w2, [xN, #imm] (masked)

RawBrightnessFn findRawBrightness(std::uintptr_t lo, std::uintptr_t hi, std::string &why) {
  const auto vptr = *reinterpret_cast<const std::uintptr_t *>(gSource);
  // getBrightness is slot 25 on 1.26, 24 on 1.21.130; look around it (nearest first) should another version move it.
  std::vector<int> order{25};
  for (int d = 1; d < 45; d++)
    for (int i : {25 - d, 25 + d})
      if (i >= 2 && i < 70) order.push_back(i);
  for (int slot : order) {
    const auto fn = *reinterpret_cast<const std::uintptr_t *>(vptr + std::size_t(slot) * 8);
    if (!inModule(fn, lo, hi) || (fn & 3)) continue;
    const auto *w = reinterpret_cast<const std::uint32_t *>(fn);
    for (int i = 1; i < 24; i++) {
      if (w[i] != kMovW3_1) continue;
      // the sky darkening goes in w2 as a byte: and x2, x0, #0xff before (1.26) or ldrb w2, [..] after (1.21.130)
      bool masked = false;
      for (int j = std::max(0, i - 3); j < i; j++) masked |= w[j] == kAndX2X0_FF;
      for (int j = i + 1; j <= i + 3; j++) masked |= (w[j] & 0xFFC0001Fu) == kLdrbW2;
      if (!masked) continue;
      for (int j = i + 1; j <= i + 4; j++) {
        if ((w[j] & 0xFC000000u) != 0x94000000u) continue; // bl
        std::int64_t imm = std::int64_t(w[j] & 0x03FFFFFFu);
        if (imm & 0x02000000) imm -= 0x04000000;
        const auto target = std::uintptr_t(std::int64_t(fn) + std::int64_t(j) * 4 + imm * 4);
        if (!inModule(target, lo, hi)) continue;
        char buf[96];
        std::snprintf(buf, sizeof(buf), "raw_brightness=+0x%" PRIxPTR " (getBrightness slot %d)\n", target - lo, slot);
        gReport += buf;
        return reinterpret_cast<RawBrightnessFn>(target);
      }
    }
  }
  why = "这个游戏版本里没找到读光照的函数";
  return nullptr;
}

PowerState::Kind kindOf(const BlockInfo *b) {
  if (!b) { // could not be read
    PowerState::Kind k{std::uint8_t(render::Fill::Part), {}};
    k.standing.height = 16;
    return k;
  }
  if (const auto it = gPower.kinds.find(b); it != gPower.kinds.end()) return it->second;
  const schematic::BlockSpec spec{b->name, b->states};
  const auto fill = render::fillOf(spec);
  const PowerState::Kind k{std::uint8_t(fill), render::standingOn(spec), render::armsFromNeighbours(spec),
                           fill == render::Fill::Full && render::hidesEntities(b->name)};
  gPower.kinds.emplace(b, k);
  return k;
}

/** 0 empty, 1 a full opaque block (it hides what is behind it), 2 anything else. */
std::uint8_t blockKind(const BlockInfo *b) { return kindOf(b).fill; }

void ensureRawBrightness(std::uintptr_t lo, std::uintptr_t hi) {
  if (gRawSearched) return;
  gRawSearched = true;
  std::string why;
  gRawBrightness = findRawBrightness(lo, hi, why);
  std::lock_guard lock(gMutex);
  gLightProblem = why;
}

// ---- info HUD ----

std::atomic_bool gHudOn{false};
HudReads gHud; // under gMutex

bool targetable(const BlockInfo *b) {
  if (!b) return false;
  std::string_view n = b->name;
  if (n.starts_with("minecraft:")) n.remove_prefix(10);
  return !(n == "air" || n == "water" || n == "flowing_water" || n == "lava" || n == "flowing_lava" ||
           n == "structure_void" || n.find("light_block") != std::string_view::npos);
}

void hudFrame(const ReadableMap &map, const CameraState &camera, std::uintptr_t lo, std::uintptr_t hi) {
  if (!gHudOn.load(std::memory_order_relaxed)) return;
  const float *pos = camera.position, *fwd = camera.forward;
  HudReads r;
  r.valid = true;
  const double fl = std::sqrt(double(fwd[0]) * fwd[0] + double(fwd[1]) * fwd[1] + double(fwd[2]) * fwd[2]);
  if (fl > 1e-6) {
    for (const auto &c : render::rayCells({pos[0], pos[1], pos[2]}, {fwd[0] / fl, fwd[1] / fl, fwd[2] / fl}, 12.0, 64)) {
      const auto *info = infoFor(map, reinterpret_cast<std::uintptr_t>(getBlock(c.x, c.y, c.z)));
      if (!targetable(info)) continue;
      r.target = info;
      r.tx = c.x;
      r.ty = c.y;
      r.tz = c.z;
      break;
    }
  }
  ensureRawBrightness(lo, hi);
  if (gRawBrightness) {
    const BlockPos feet{int(std::floor(camera.eyes[0])), int(std::floor(camera.feet + 0.01f)), int(std::floor(camera.eyes[2]))};
    const auto block = gRawBrightness(reinterpret_cast<const void *>(gSource), &feet, 15, true, true);
    const auto both = gRawBrightness(reinterpret_cast<const void *>(gSource), &feet, 0, true, true);
    if (block <= 15 && both <= 15) {
      r.lightOk = true;
      r.blockLight = block;
      r.skyLight = both > block ? both : 0;
    }
  }
  std::lock_guard lock(gMutex);
  gHud = r;
}

SupportGrid gGrid; // under gMutex
std::atomic_bool gEdgeOn{false};
std::atomic<float> gEdgeMargin{0.2f};
std::atomic_int gEdge{-1};

/** The sides (render::Standing's arms) a fence or pane at a place reaches out to, asked of the blocks around it. */
unsigned armsAt(const ReadableMap &map, const BlockInfo &fence, int x, int y, int z) {
  constexpr int kDx[4] = {0, 1, 0, -1}, kDz[4] = {-1, 0, 1, 0}; // north, east, south, west
  unsigned arms = 0;
  for (int i = 0; i < 4; i++) {
    const auto *next = infoFor(map, reinterpret_cast<std::uintptr_t>(getBlock(x + kDx[i], y, z + kDz[i])));
    if (!next) continue;
    const auto [it, fresh] = gPower.joined.try_emplace({&fence, next, i}, false);
    if (fresh) it->second = render::joins(render::connectFamily(fence.name), {next->name, next->states}, kDx[i], kDz[i]);
    if (it->second) arms |= 1u << i;
  }
  return arms;
}

void edgeFrame(const ReadableMap &map, const float *camera) {
  if (!gEdgeOn.load(std::memory_order_relaxed)) {
    gEdge = -1;
    return;
  }
  float pos[3] = {camera[0], camera[1], camera[2]}; // the player's eyes
  if (const auto eyes = soulcam::eyesApart(pos)) std::copy(eyes->pos, eyes->pos + 3, pos);
  const double x = pos[0], z = pos[2], feet = double(pos[1]) - 1.62;
  const int ly = int(std::floor(feet - 0.05)); // the layer the feet stand on
  SupportGrid g;
  g.ox = int(std::floor(x)) - 3;
  g.oz = int(std::floor(z)) - 3;
  g.ly = ly;
  for (int i = 0; i < 7; i++)
    for (int k = 0; k < 7; k++)
      for (const bool under : {false, true}) {
        const int bx = g.ox + i, by = ly - under, bz = g.oz + k;
        const auto *block = infoFor(map, reinterpret_cast<std::uintptr_t>(getBlock(bx, by, bz)));
        const auto kind = kindOf(block);
        (under ? g.under : g.here)[i * 7 + k] = kind.arms ? render::standingOn({block->name, block->states}, armsAt(map, *block, bx, by, bz))
                                                          : kind.standing;
      }
  // On the ground: something under the body, and the feet on its top (a slab's top is half a block lower).
  const double half = kBodyHalf;
  if (!g.holds(x - half, z - half, x + half, z + half, feet) || feet - ly > 1.05) {
    gEdge = -1;
    std::lock_guard lock(gMutex);
    gGrid.valid = false;
    return;
  }
  const auto holds = [&](double px, double pz) { return g.holds(px - 0.01, pz - 0.01, px + 0.01, pz + 0.01, feet); };
  const double r = half + std::clamp(double(gEdgeMargin.load()), 0.0, 1.0);
  int edge = 0;
  for (const double dx : {-r, 0.0, r})
    for (const double dz : {-r, 0.0, r})
      if ((dx != 0 || dz != 0) && !holds(x + dx, z + dz)) edge = 1;
  gEdge = edge;
  g.valid = true;
  g.atMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
               .count();
  std::lock_guard lock(gMutex);
  gGrid = g;
}

int intState(const BlockInfo &b, const char *name) {
  if (auto it = b.states.find(name); it != b.states.end())
    if (const auto *v = std::get_if<std::int32_t>(&it->second)) return *v;
  return 0;
}

/**
 * The power of a redstone dust (its redstone_signal state), a repeater's delay (1..4), a comparator's mode
 * (1 subtracting); power -1 for anything else.
 */
PowerState::Power powerOf(const BlockInfo *b) {
  if (!b) return {};
  auto &cache = gPower.powers;
  if (auto it = cache.find(b); it != cache.end()) return it->second;
  PowerState::Power r;
  if (b->name == "minecraft:redstone_wire") {
    r.power = std::clamp(intState(*b, "redstone_signal"), 0, 15);
  } else if (b->name == "minecraft:powered_repeater" || b->name == "minecraft:unpowered_repeater") {
    r = {std::clamp(intState(*b, "repeater_delay"), 0, 3) + 1, 2 / 16.0f, PowerKind::Repeater};
  } else if (b->name == "minecraft:powered_comparator" || b->name == "minecraft:unpowered_comparator") {
    r = {intState(*b, "output_subtract_bit") ? 1 : 0, 2 / 16.0f, PowerKind::Comparator};
  }
  cache.emplace(b, r);
  return r;
}

void powerFrame(const ReadableMap &map, const float *cameraPos) {
  auto &st = gPower;
  if (!gPowerOn.load(std::memory_order_relaxed)) {
    if (st.active) {
      st.active = false;
      st.grid.clear();
      st.cells.clear();
      std::lock_guard lock(gMutex);
      gPowerSnap.reset();
    }
    return;
  }
  st.active = true;
  if (st.grid.empty()) { // a new pass around the player
    const int r = std::clamp(gPowerRadius.load(), 2, 32), h = std::clamp(gPowerHeight.load(), 2, 24);
    const int px = int(std::floor(cameraPos[0])), pz = int(std::floor(cameraPos[2]));
    const int feet = int(std::floor(cameraPos[1] - 1.62f + 0.01f));
    st.minX = px - r;
    st.minZ = pz - r;
    st.minY = std::max(feet - h, -64);
    st.sx = st.sz = 2 * r + 1;
    st.sy = std::max(std::min(feet + h, 319) - st.minY + 1, 2);
    st.grid.assign(std::size_t(st.sx) * std::size_t(st.sy) * std::size_t(st.sz), 2);
    st.cursor = 0;
    st.cells.clear();
  }
  int calls = 0;
  const std::size_t total = st.grid.size();
  while (calls < kPowerCallsPerFrame && st.cursor < total) {
    const std::size_t i = st.cursor++;
    const int x = int(i % std::size_t(st.sx)), z = int(i / std::size_t(st.sx) % std::size_t(st.sz)),
              y = int(i / (std::size_t(st.sx) * std::size_t(st.sz)));
    calls++;
    const auto *info =
        infoFor(map, reinterpret_cast<std::uintptr_t>(getBlock(st.minX + x, st.minY + y, st.minZ + z)));
    st.grid[i] = blockKind(info);
    if (const auto p = powerOf(info); p.power >= 0)
      st.cells.push_back({st.minX + x, st.minY + y, st.minZ + z, std::uint8_t(p.power), p.top,
                          p.kind == PowerKind::Wire, p.kind});
  }
  if (st.cursor < total) return;
  auto snap = std::make_shared<PowerSnapshot>();
  snap->minX = st.minX;
  snap->minY = st.minY;
  snap->minZ = st.minZ;
  snap->sx = st.sx;
  snap->sy = st.sy;
  snap->sz = st.sz;
  snap->kinds = std::move(st.grid);
  snap->cells = std::move(st.cells);
  st.grid.clear();
  st.cells.clear();
  std::lock_guard lock(gMutex);
  gPowerSnap = std::move(snap);
}

// ---- the floor, for the chunk borders ----

constexpr int kSurfaceCallsPerFrame = 3000;

std::atomic_bool gSurfOn{false};
std::atomic_int gSurfRadius{48};
std::shared_ptr<const SurfaceMap> gSurfSnap; // under gMutex

struct SurfaceState {
  bool active = false;
  int cx = 0, cz = 0, r = 0, feet = 0;
  std::vector<std::pair<int, int>> order; // column offsets, nearest ring first
  int orderR = -1;
  std::size_t cursor = 0;
  std::vector<std::int16_t> top; // this pass
  std::vector<std::uint8_t> full;
  std::shared_ptr<const SurfaceMap> prev;
  int wait = 0;                  // frames before the next pass
} gSurf;

void surfaceFrame(const ReadableMap &map, const float *cameraPos) {
  auto &st = gSurf;
  if (!gSurfOn.load(std::memory_order_relaxed)) {
    if (st.active) {
      st = SurfaceState{};
      std::lock_guard lock(gMutex);
      gSurfSnap.reset();
    }
    return;
  }
  st.active = true;
  if (st.wait > 0) {
    st.wait--;
    return;
  }
  if (st.top.empty()) { // a new pass around the player
    st.r = std::clamp(gSurfRadius.load(), 8, 96);
    st.cx = int(std::floor(cameraPos[0]));
    st.cz = int(std::floor(cameraPos[2]));
    st.feet = int(std::floor(cameraPos[1] - 1.62f + 0.01f));
    if (st.orderR != st.r) {
      st.order.clear();
      for (int ring = 0; ring <= st.r; ring++)
        for (int dz = -ring; dz <= ring; dz++)
          for (int dx = -ring; dx <= ring; dx++)
            if (std::max(std::abs(dx), std::abs(dz)) == ring) st.order.emplace_back(dx, dz);
      st.orderR = st.r;
    }
    const int size = 2 * st.r + 1;
    st.top.assign(std::size_t(size) * std::size_t(size), SurfaceMap::kUnknown);
    st.full.assign(st.top.size(), 0);
    st.cursor = 0;
  }
  const int size = 2 * st.r + 1;
  int calls = 0;
  std::uint8_t lastKind = 0, prevKind = 0; // of the last two blocks read
  const auto solid = [&](int x, int y, int z) {
    calls++;
    prevKind = lastKind;
    lastKind = blockKind(infoFor(map, reinterpret_cast<std::uintptr_t>(getBlock(x, y, z))));
    return lastKind != 0;
  };
  const auto idx = [&](int dx, int dz) { return std::size_t(dz + st.r) * std::size_t(size) + std::size_t(dx + st.r); };
  while (calls < kSurfaceCallsPerFrame && st.cursor < st.order.size()) {
    const auto [dx, dz] = st.order[st.cursor++];
    const int x = st.cx + dx, z = st.cz + dz;
    // Where to start looking: this column last time, if near the player's height, else the neighbour on the way
    // from the player, else under the feet.
    int hint = SurfaceMap::kUnknown;
    if (st.prev) {
      const int p = st.prev->at(x, z);
      if (p != SurfaceMap::kUnknown && std::abs(p - st.feet) <= 32) hint = p;
    }
    if (hint == SurfaceMap::kUnknown && (dx || dz)) {
      const int sx = (dx > 0) - (dx < 0), sz = (dz > 0) - (dz < 0);
      hint = st.top[idx(dx - sx, dz - sz)];
    }
    if (hint == SurfaceMap::kUnknown) hint = st.feet - 1;
    hint = std::clamp(hint, -64, 318);
    int found = SurfaceMap::kUnknown;
    std::uint8_t foundKind = 0;
    if (solid(x, hint, z)) {
      for (int y = hint + 1; y <= std::min(hint + 32, 320); y++) {
        if (y == 320) {
          found = y - 1, foundKind = lastKind;
          break;
        }
        if (!solid(x, y, z)) {
          found = y - 1, foundKind = prevKind;
          break;
        }
      }
    } else {
      for (int y = hint - 1; y >= std::max(hint - 48, -64); y--)
        if (solid(x, y, z)) {
          found = y, foundKind = lastKind;
          break;
        }
    }
    st.top[idx(dx, dz)] = std::int16_t(found);
    st.full[idx(dx, dz)] = foundKind == 1;
  }
  if (st.cursor < st.order.size()) return;
  auto snap = std::make_shared<SurfaceMap>();
  snap->minX = st.cx - st.r;
  snap->minZ = st.cz - st.r;
  snap->size = size;
  snap->top = std::move(st.top);
  snap->full = std::move(st.full);
  st.top.clear();
  st.full.clear();
  st.prev = snap;
  st.wait = 8;
  std::lock_guard lock(gMutex);
  gSurfSnap = std::move(snap);
}

} // namespace

void setEdgeScan(bool on, float margin) {
  gEdgeOn = on;
  gEdgeMargin = margin;
  if (!on) gEdge = -1;
}

int edgeState() { return gEdge.load(); }

SupportGrid supportGrid() {
  std::lock_guard lock(gMutex);
  return gGrid;
}

void setHudReads(bool on) {
  gHudOn = on;
  if (!on) {
    std::lock_guard lock(gMutex);
    gHud = {};
  }
}

HudReads hudReads() {
  std::lock_guard lock(gMutex);
  return gHud;
}

void setSurfaceScan(bool on, int radius) {
  gSurfRadius = radius;
  gSurfOn = on;
}

std::shared_ptr<const SurfaceMap> surfaceSnapshot() {
  std::lock_guard lock(gMutex);
  return gSurfSnap;
}

void setPowerScan(bool on, int radius, int height) {
  gPowerRadius = radius;
  gPowerHeight = height;
  gPowerOn = on;
}

std::shared_ptr<const PowerSnapshot> powerSnapshot() {
  std::lock_guard lock(gMutex);
  return gPowerSnap;
}

std::string lightProblem() {
  std::lock_guard lock(gMutex);
  return gLightProblem;
}

void setBlockQueries(std::vector<schematic::Vec3i> positions, std::vector<schematic::Vec3i> extra) {
  auto cells = std::make_shared<const CellList>(std::move(positions)), second = std::make_shared<const CellList>(std::move(extra));
  std::lock_guard lock(gMutex);
  gPass.asked = std::move(cells);
  gPass.askedExtra = std::move(second);
  gPass.askedGen++;
}

std::shared_ptr<const BlockSnapshot> extraSnapshot() {
  std::lock_guard lock(gMutex);
  return gPass.seenExtra;
}

std::shared_ptr<const BlockSnapshot> blockSnapshot() {
  std::lock_guard lock(gMutex);
  return gPass.seen;
}

std::size_t cellsAway() { return gPass.away; }

std::uint64_t setFarQueries(std::vector<schematic::Vec3i> positions) {
  auto cells = std::make_shared<const CellList>(std::move(positions));
  std::lock_guard lock(gMutex);
  gFar.asked = std::move(cells);
  return ++gFar.askedGen;
}

FarBlocks farBlocks() {
  std::lock_guard lock(gMutex);
  return {gFar.seen, gFar.seenGen};
}

std::shared_ptr<const BlockSnapshot> nearSnapshot() {
  std::lock_guard lock(gMutex);
  return gNearSnapshot;
}

std::optional<std::pair<int, int>> worldHeight() {
  const auto h = gHeight.load(std::memory_order_relaxed);
  if (!h) return std::nullopt;
  return std::pair<int, int>{std::int16_t(h & 0xFFFF), std::int16_t(h >> 16)};
}

std::string blockReaderStatus() {
  std::lock_guard lock(gMutex);
  return gStatus;
}

std::string blockReaderReport() {
  std::lock_guard lock(gMutex);
  return gReport;
}

/** Every third frame: the cells near the camera again; published when one changed, and put in the pass too. */
static void readNear(const ReadableMap &map, const float *cameraPos) {
  if (++gNearFrame % 3 != 0) return;
  const int at[3] = {int(std::floor(cameraPos[0])), int(std::floor(cameraPos[1])), int(std::floor(cameraPos[2]))};
  if (!gNearWork || gNearWorkGen != gPass.workGen || at[0] != gNearAt[0] || at[1] != gNearAt[1] || at[2] != gNearAt[2]) {
    gNearWorkGen = gPass.workGen;
    std::copy(at, at + 3, gNearAt);
    std::vector<schematic::Vec3i> cells;
    gNearPlaces.clear();
    for (std::size_t i = 0; i < gPass.work->size() && cells.size() < kNearMax; i++) {
      const auto &q = (*gPass.work)[i];
      const std::int64_t dx = q.x - at[0], dy = q.y - at[1], dz = q.z - at[2]; // perhaps from another world
      if (dx * dx + dy * dy + dz * dz <= kNearRadius * kNearRadius) cells.push_back(q), gNearPlaces.push_back(i);
    }
    gNearWork = std::make_shared<CellList>(std::move(cells));
  }
  gNearRead.assign(gNearWork->size(), nullptr);
  const bool same = gNearLast && gNearLast->cells() == gNearWork; // the list
  bool changed = !gNearLast || gNearLast->cells()->size() != gNearWork->size();
  Loaded loaded;
  for (std::size_t i = 0; i < gNearRead.size(); i++) {
    const auto &q = (*gNearWork)[i];
    const auto *info = gNearRead[i] =
        loaded(q) ? infoFor(map, reinterpret_cast<std::uintptr_t>(getBlock(q.x, q.y, q.z))) : nullptr;
    changed = changed || (same ? (*gNearLast)[i] : gNearLast->at(q.x, q.y, q.z)) != info;
    // A pass that read this cell before the change would show the old block for another second.
    if (const auto place = gNearPlaces[i]; info && place < gPass.cursor && gPass.pending[place] && gPass.pending[place] != info) {
      gPass.pending[place] = info;
      gPass.changed = true;
    }
  }
  if (!changed) return;
  auto snap = std::make_shared<BlockSnapshot>(gNearWork, std::move(gNearRead));
  gNearLast = snap;
  std::lock_guard lock(gMutex);
  gNearSnapshot = std::move(snap);
}

/** Another world or dimension: what was read is of the last one. */
static void forgetReads() {
  gSourceGeneration++;
  for (auto *p : {&gPass, &gFar}) p->restart(), p->away = 0;
  gNewChunks.clear();
  gPower = PowerState{};
  gSurf = SurfaceState{};
  gNearWorkGen = ~0ull;
  gNearLast.reset();
  gFramesSinceMap = 300;
  std::lock_guard lock(gMutex);
  for (auto *p : {&gPass, &gFar}) p->seen.reset(), p->seenExtra.reset(), p->seenGen = 0;
  gNearSnapshot.reset();
  gPowerSnap.reset();
  gSurfSnap.reset();
}

void blockReaderFrame(const std::uint8_t *renderer, std::size_t rendererLen, const ReadableMap &map,
                      std::uintptr_t moduleLo, std::uintptr_t moduleHi, const CameraState &camera) {
  const float *cameraPos = camera.position;
  static std::chrono::steady_clock::time_point last{};
  const auto now = std::chrono::steady_clock::now();
  if (now - last > std::chrono::seconds(1)) { // perhaps another world, its renderer where the last one's was
    requestMap();
    gFramesSinceMap = 300;
  }
  // At a low frame rate more a frame, so that a round takes no longer.
  const double frames = std::clamp(std::chrono::duration<double>(now - last).count() * 60, 1.0, 8.0);
  last = now;
  if (renderer != gLastRenderer) { // new world: everything is found again
    gLastRenderer = renderer;
    gSource = 0;
    gFramesSinceSearch = 1000;
    gSearches = 0;
    gRawSearched = false;
    gRawBrightness = nullptr;
    forgetReads();
  }
  if (!gSource) {
    gEdge = -1;
    gHeight = 0;
    if (++gFramesSinceSearch < (gSearches < 10 ? 60u : 600u)) return;
    gFramesSinceSearch = 0;
    gSearches++;
    if (!findSource(renderer, rendererLen, map, moduleLo, moduleHi, cameraPos)) {
      requestMap(); // it may be in memory newer than this one
      std::lock_guard lock(gMutex);
      gStatus = "方块读取：没找到 BlockSource";
      return;
    }
    server::learnSource(gSource);
  }
  // The field may be replaced (dimension change): check it still points at the source, and that this is still there.
  if (readPath(renderer, rendererLen, gSourcePath) != gSource || lifeOf(gSource) == Life::Gone) {
    gSource = 0;
    gEdge = -1;
    gHeight = 0;
    gSearches = 0;
    requestMap();
    forgetReads();
    return;
  }

  // Only air under the feet: another candidate may be the one with the world in it.
  if (gSourceCands.size() > 1 && ++gFramesSinceCheck >= 90) {
    gFramesSinceCheck = 0;
    if (solidAround(map, gSource, cameraPos) == 0) {
      const auto before = gSource;
      pickSource(renderer, rendererLen, map, cameraPos);
      if (gSource != before) forgetReads();
    }
  }

  const auto height = server::heightOf(gSource);
  gHeight = height ? std::uint32_t(std::uint16_t(height->first)) | std::uint32_t(std::uint16_t(height->second)) << 16 : 0;

  // Block under the feet, as a visible check that reading works.
  {
    const int fx = int(std::floor(camera.eyes[0])), fy = int(std::floor(camera.feet + 0.01f)) - 1,
              fz = int(std::floor(camera.eyes[2]));
    const auto *info = infoFor(map, reinterpret_cast<std::uintptr_t>(getBlock(fx, fy, fz)));
    gFeetName = info ? info->name : "?";
  }

  {
    std::lock_guard lock(gMutex);
    gPass.takeAsked(), gFar.takeAsked();
  }
  powerFrame(map, cameraPos);
  surfaceFrame(map, cameraPos);
  hudFrame(map, camera, moduleLo, moduleHi);
  edgeFrame(map, cameraPos);
  if (entities::wantsSight())
    entities::sight({cameraPos[0], cameraPos[1], cameraPos[2]}, [&](int x, int y, int z) {
      return kindOf(infoFor(map, reinterpret_cast<std::uintptr_t>(getBlock(x, y, z)))).hides;
    });

  static const std::function<bool(int, int)> loaded = blocksThere;
  server::seenFrame({camera, gSource, gSourceGeneration, gBlocks.tagOffset(), [&](std::uintptr_t b) { return infoFor(map, b); }, loaded});

  watchNewChunks();
  const std::size_t failed = gPass.read(map, std::size_t(kPerFrame * frames)) + gFar.read(map, std::size_t(kFarPerFrame * frames));
  if (++gFramesSinceMap >= 300 && failed) { // the block was made after this map was read
    requestMap();
    gFramesSinceMap = 0;
  }
  readNear(map, cameraPos);
  std::lock_guard lock(gMutex);
  gPass.publish(), gFar.publish();
  char buf[256];
  std::size_t which = 0;
  for (std::size_t i = 0; i < gSourceCands.size(); i++)
    if (gSourceCands[i].p == gSource) which = i + 1;
  std::snprintf(buf, sizeof(buf), "方块读取：脚下 %s  已知方块 %zu 种  检查 %zu 格%s  来源 %zu/%zu", gFeetName.c_str(),
                gBlocks.kinds(), gPass.work->size() + gFar.work->size(), failed ? "（有读不出的）" : "", which, gSourceCands.size());
  if (gPowerSnap) {
    std::size_t zero = 0;
    for (const auto &c : gPowerSnap->cells) zero += c.power == 0;
    char more[96];
    std::snprintf(more, sizeof(more), "  红石线 %zu（没能量 %zu）", gPowerSnap->cells.size(), zero);
    std::strncat(buf, more, sizeof(buf) - std::strlen(buf) - 1);
  }
  gStatus = buf;
  if (height) gStatus += "  高度 " + std::to_string(height->first) + "～" + std::to_string(height->second - 1);
  if (gBlocks.tagOffset() != SIZE_MAX && gReport.find("tag_offset") == std::string::npos) {
    std::snprintf(buf, sizeof(buf), "tag_offset=0x%zx\n", gBlocks.tagOffset());
    gReport += buf;
  }
}

} // namespace lamium::game
