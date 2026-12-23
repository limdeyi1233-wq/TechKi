#include "game/CameraProbe.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <unordered_set>
#include <vector>

#include <pl/memory/Hook.hpp>

#include "game/BlockReader.h"
#include "game/CameraScan.h"
#include "game/Memory.h"
#include "game/GameModule.h"
#include "game/Hooks.h"
#include "game/ServerBridge.h"
#include "game/SoulFreecam.h"
#include "game/Textures.h"

namespace lamium::game {

namespace {

// LevelRendererPlayer primary vtable slots (Itanium ABI: two destructor slots first).
constexpr std::size_t kSlotFrameUpdate = 8;
constexpr std::uint32_t kStpD11D10 = 0x6DB82BEB, kStpD9D8 = 0x6D0123E9; // stp d11, d10, [sp, #-0x80]!; stp d9, d8, [sp, #0x10]
constexpr std::size_t kScanBytes = 0x8000;      // of the renderer object itself
constexpr std::size_t kPointeeBytes = 0x1000;   // of each object it points to
constexpr std::size_t kMaxPointees = 1024;
constexpr std::uint64_t kRescanFrames = 30;

using FrameUpdateFn = void (*)(void *self, void *ctx);

enum class Layout { Block, Basis, Projection };

/** Where some camera data lives: in the renderer object, or in an object one of its fields points to. */
struct CameraSource {
  bool found = false;
  bool viaPointer = false;
  std::size_t pointerOffset = 0; // field of the renderer holding the pointer
  std::size_t offset = 0;        // in the object it is found in
  Layout layout = Layout::Block;
};

std::mutex gMutex;
FrameUpdateFn gOriginal = nullptr;
bool gInstalled = false;
std::string gStatus = "等待游戏加载";
std::uintptr_t gModuleBase = 0, gVtable = 0, gTarget = 0;
std::uintptr_t gModuleLo = 0, gModuleHi = 0;

// Written on the render thread, read elsewhere under gMutex.
void *gSelf = nullptr;
std::size_t gRegionLen = 0; // readable bytes from gSelf
CameraSource gSource;      // position and orientation (with fov and aspect for Layout::Block)
CameraSource gProjection;  // chosen projection matrix, when the basis has no fov
std::vector<CameraSource> gProjCands; // every perspective matrix found; the game keeps several
std::vector<float> gProjFov;          // their vertical fov this frame, degrees (0 = unreadable)
std::atomic_int gProjChoice{-1};      // -1: automatic, otherwise an index into gProjCands
constexpr std::size_t kMaxProjCands = 6;
std::uint64_t gLastProjectionScan = 0;
int gProjectionMisses = 0; // full projection searches that found nothing; stop after a few (they cost frame time)
std::vector<CameraBlock> gCandidates;
CameraState gCamera;
std::array<CameraState, 8> gHistory{}; // the last frames' cameras, by frame number modulo 8
std::uint64_t gFrames = 0;
std::uint64_t gLastScanFrame = 0;
std::uint64_t gScans = 0;
std::vector<std::string> gDiagnostics;
std::string gPointerReport; // for the dump file
ReadableMap gMap;

// Where this device's player is, for the server thread, which must not wait for a search under gMutex.
std::mutex gOwnMutex;
float gOwnEyes[3]{};
std::chrono::steady_clock::time_point gOwnAt{}; // none: never found

void buildDiagnostics(const std::uint8_t *mem, std::size_t len, std::size_t pointers, std::size_t pointerBytes,
                      std::size_t pointerTriples) {
  gDiagnostics.clear();
  char buf[256];
  auto triples = scanOrthonormalTriples(mem, len, 6);
  auto mats = scanRotationMatrices(mem, len, 4);
  std::snprintf(buf, sizeof(buf), "诊断：对象 %p，可读 %zu 字节，正交向量组 %zu 个，旋转矩阵 %zu 个", gSelf, len,
                triples.size(), mats.size());
  gDiagnostics.emplace_back(buf);
  std::snprintf(buf, sizeof(buf), "指针 %zu 个，扫描 %zu KB，其中正交向量组 %zu 个，第 %" PRIu64 " 次扫描", pointers,
                pointerBytes / 1024, pointerTriples, gScans);
  gDiagnostics.emplace_back(buf);
  for (auto off : triples) {
    float f[13]{};
    std::memcpy(f, mem + off, std::min(sizeof(f), len - off));
    std::snprintf(buf, sizeof(buf), "+%04zx  %.2f %.2f %.2f | %.2f %.2f %.2f | %.2f %.2f %.2f | %.2f %.2f %.2f %.3f", off,
                  f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[9], f[10], f[11], f[12]);
    gDiagnostics.emplace_back(buf);
  }
  for (auto off : mats) {
    float m[16];
    std::memcpy(m, mem + off, sizeof(m));
    std::snprintf(buf, sizeof(buf), "M+%04zx  %.2f %.2f %.2f | %.2f %.2f %.2f | %.2f %.2f %.2f | T %.2f %.2f %.2f", off, m[0],
                  m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10], m[12], m[13], m[14]);
    gDiagnostics.emplace_back(buf);
  }
}

/** Object pointed to by the renderer's field at fieldOffset, and how much of it is readable. */
const std::uint8_t *pointee(const std::uint8_t *mem, std::size_t len, std::size_t fieldOffset, std::size_t &outLen) {
  outLen = 0;
  if (fieldOffset + 8 > len) return nullptr;
  std::uintptr_t p;
  std::memcpy(&p, mem + fieldOffset, 8);
  const auto u = untag(p);
  if (u < 0x10000 || (u & 7) != 0) return nullptr;
  if (u >= gModuleLo && u < gModuleHi) return nullptr; // vtables, statics of the game library
  outLen = gMap.span(p, kPointeeBytes);
  return outLen >= 64 ? reinterpret_cast<const std::uint8_t *>(p) : nullptr;
}

/** The object a source lives in, and its readable length. */
const std::uint8_t *objectOf(const std::uint8_t *mem, const CameraSource &src, std::size_t &len) {
  if (!src.viaPointer) {
    len = gRegionLen;
    return mem;
  }
  // The pointer may have changed since the scan; pointee() only returns readable memory.
  return pointee(mem, gRegionLen, src.pointerOffset, len);
}

bool readSource(const std::uint8_t *mem, CameraBlock &b) {
  if (!gSource.found) return false;
  std::size_t len = 0;
  const auto *obj = objectOf(mem, gSource, len);
  if (!obj) return false;
  return gSource.layout == Layout::Block ? readCameraBlock(obj, len, gSource.offset, b)
                                         : readCameraBasis(obj, len, gSource.offset, b);
}

bool readProjectionAt(const std::uint8_t *mem, const CameraSource &src, ProjectionInfo &p) {
  std::size_t len = 0;
  const auto *obj = objectOf(mem, src, len);
  return obj && readProjectionMatrix(obj, len, src.offset, p);
}

/**
 * Reads every candidate and picks one: the menu's choice, or else the first with a fov a player can set
 * (the first plausible one: with the FOV slider at 110 the world matrix reads about 130 degrees vertically).
 * False when none is usable.
 */
bool readProjection(const std::uint8_t *mem, ProjectionInfo &out) {
  gProjFov.assign(gProjCands.size(), 0.0f);
  std::vector<ProjectionInfo> infos(gProjCands.size());
  bool anyReadable = false;
  for (std::size_t i = 0; i < gProjCands.size(); i++) {
    if (readProjectionAt(mem, gProjCands[i], infos[i])) {
      gProjFov[i] = float(double(infos[i].fovY) * 180.0 / 3.14159265358979);
      anyReadable = true;
    }
  }
  gProjection = {};
  if (!anyReadable) return false;
  const int choice = gProjChoice.load();
  int pick = -1;
  if (choice >= 0) {
    if (std::size_t(choice) < gProjCands.size() && gProjFov[std::size_t(choice)] > 0) pick = choice;
  } else {
    for (std::size_t i = 0; i < gProjCands.size() && pick < 0; i++)
      if (gProjFov[i] >= 20.0f && gProjFov[i] <= 170.0f) pick = int(i);
  }
  if (pick < 0) return true; // matrices are there, none chosen: fov comes from the menu slider
  gProjection = gProjCands[std::size_t(pick)];
  out = infos[std::size_t(pick)];
  return true;
}

/** A copy of the renderer and what follows it in memory (its size is not known), to search: parts may be gone by now. */
const std::uint8_t *copyOfSelf() {
  static std::vector<std::uint8_t> copy; // under gMutex
  copy.resize(gRegionLen);
  if (!copyMemory(copy.data(), reinterpret_cast<std::uintptr_t>(gSelf), copy.size())) std::fill(copy.begin(), copy.end(), 0);
  return copy.data();
}

/** Calls fn(fieldOffset, object, a copy of it, length) for the renderer's distinct pointees, up to the budget. */
template <class Fn> void forEachPointee(const std::uint8_t *mem, Fn &&fn) {
  std::unordered_set<std::uintptr_t> seen;
  std::size_t count = 0;
  for (std::size_t off = 0; off + 8 <= gRegionLen && count < kMaxPointees; off += 8) {
    std::size_t plen = 0;
    const auto *obj = pointee(mem, gRegionLen, off, plen);
    if (!obj || !seen.insert(untag(reinterpret_cast<std::uintptr_t>(obj))).second) continue;
    count++;
    static std::vector<std::uint8_t> copy; // under gMutex
    copy.resize(plen);
    if (copyMemory(copy.data(), reinterpret_cast<std::uintptr_t>(obj), plen) && fn(off, obj, copy.data(), plen)) return;
  }
}

/** Looks for the projection matrix: renderer first, then the objects it points to. */
void scanProjection(const std::uint8_t *mem) {
  gProjCands.clear();
  gProjection = {};
  for (const auto &p : scanProjectionMatrices(mem, gRegionLen, kMaxProjCands))
    gProjCands.push_back({true, false, 0, p.offset, Layout::Projection});
  forEachPointee(mem, [&](std::size_t off, const std::uint8_t *, const std::uint8_t *obj, std::size_t len) {
    for (const auto &p : scanProjectionMatrices(obj, len, kMaxProjCands - gProjCands.size()))
      gProjCands.push_back({true, true, off, p.offset, Layout::Projection});
    return gProjCands.size() >= kMaxProjCands;
  });
}

/** Full search: the renderer object, then every object one of its fields points to. */
void scan() {
  gScans++;
  gMap.load();
  gRegionLen = gMap.span(reinterpret_cast<std::uintptr_t>(gSelf), kScanBytes);
  const auto *mem = copyOfSelf();
  gCandidates = scanCameraBlocks(mem, gRegionLen);
  gPointerReport.clear();
  if (!gCandidates.empty()) {
    gSource = {true, false, 0, gCandidates.front().offset, Layout::Block};
    gDiagnostics.clear();
    return;
  }
  // Right, up, forward, position without fov: the layout seen in 1.26 on Android.
  gCandidates = scanCameraBases(mem, gRegionLen);
  if (!gCandidates.empty()) {
    gSource = {true, false, 0, gCandidates.front().offset, Layout::Basis};
    gDiagnostics.clear();
    if (gProjCands.empty()) scanProjection(mem);
    gLastProjectionScan = gFrames;
    return;
  }
  std::size_t pointers = 0, bytes = 0, triplesTotal = 0;
  char buf[256];
  forEachPointee(mem, [&](std::size_t off, const std::uint8_t *at, const std::uint8_t *obj, std::size_t plen) {
    pointers++;
    bytes += plen;
    auto blocks = scanCameraBlocks(obj, plen);
    auto triples = scanOrthonormalTriples(obj, plen, 4);
    triplesTotal += triples.size();
    if (!triples.empty() || !blocks.empty()) {
      std::snprintf(buf, sizeof(buf), "ptr +0x%zx -> %p (%zu bytes): %zu camera blocks, triples at", off,
                    static_cast<const void *>(at), plen, blocks.size());
      gPointerReport += buf;
      for (auto t : triples) {
        float f[13]{};
        std::memcpy(f, obj + t, std::min(sizeof(f), plen - t));
        std::snprintf(buf, sizeof(buf), " +0x%zx[%.3f %.3f %.3f|%.3f %.3f %.3f|%.3f %.3f %.3f|%.2f %.2f %.2f %.3f]", t,
                      f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[9], f[10], f[11], f[12]);
        gPointerReport += buf;
      }
      gPointerReport += '\n';
    }
    if (!blocks.empty() && gCandidates.empty()) {
      gCandidates = blocks;
      gSource = {true, true, off, blocks.front().offset, Layout::Block};
    }
    if (blocks.empty() && !gSource.found) {
      auto bases = scanCameraBases(obj, plen, 1);
      if (!bases.empty()) {
        gCandidates = bases;
        gSource = {true, true, off, bases.front().offset, Layout::Basis};
      }
    }
    return false;
  });
  if (gSource.found && gSource.layout == Layout::Basis && gProjCands.empty()) {
    scanProjection(mem);
    gLastProjectionScan = gFrames;
  }
  if (gSource.found) gDiagnostics.clear();
  else buildDiagnostics(mem, gRegionLen, pointers, bytes, triplesTotal);
}

void onFrame(void *self) {
  const auto me = soulcam::body();
  if (me) {
    std::lock_guard own(gOwnMutex);
    std::memcpy(gOwnEyes, me->eyes, 12);
    gOwnAt = std::chrono::steady_clock::now();
  }
  std::lock_guard lock(gMutex);
  gFrames++;
  if (self != gSelf) {
    gSelf = self;
    gSource = {};
    gProjection = {};
    gProjCands.clear();
    gProjectionMisses = 0;
    gLastScanFrame = 0;
    gMap.load();
    gRegionLen = gMap.span(reinterpret_cast<std::uintptr_t>(self), kScanBytes);
  }
  const auto *mem = static_cast<const std::uint8_t *>(self);
  CameraBlock b;
  if (!readSource(mem, b)) {
    gSource.found = false;
    gCamera.valid = false;
    if (gLastScanFrame != 0 && gFrames - gLastScanFrame < kRescanFrames) return;
    gLastScanFrame = gFrames;
    scan();
    if (!readSource(mem, b)) return;
  }
  if (gSource.layout != Layout::Block) {
    ProjectionInfo p;
    if (readProjection(mem, p)) {
      b.fov = p.fovY;
      b.aspect = p.aspect;
    } else if (gProjectionMisses < 10 && gFrames - gLastProjectionScan >= 4 * kRescanFrames) {
      gLastProjectionScan = gFrames;
      scanProjection(copyOfSelf());
      if (gProjCands.empty()) gProjectionMisses++;
    }
  }
  gCamera.valid = true;
  std::memcpy(gCamera.position, b.position, 12);
  std::memcpy(gCamera.right, b.right, 12);
  std::memcpy(gCamera.up, b.up, 12);
  std::memcpy(gCamera.forward, b.forward, 12);
  gCamera.aspect = b.aspect;
  gCamera.fov = b.fov;
  gCamera.zNear = b.zNear;
  gCamera.zFar = b.zFar;
  gCamera.frame = gFrames;
  std::memcpy(gCamera.eyes, b.position, 12);
  gCamera.feet = b.position[1] - 1.62f;
  if (me && !soulcam::out()) {
    const float dx = me->eyes[0] - b.position[0], dy = me->eyes[1] - b.position[1], dz = me->eyes[2] - b.position[2];
    const float d2 = dx * dx + dy * dy + dz * dz;
    if (d2 < 64 * 64) { // else it is not this camera's player
      if (d2 > 0.75f * 0.75f) std::memcpy(gCamera.eyes, me->eyes, 12);
      gCamera.feet = me->feet;
    }
  }
  gHistory[gFrames % gHistory.size()] = gCamera;
  if (gFrames % 600 == 0) requestMap(); // new allocations since the last scan; read on the worker thread, not in a frame
  if (gMap.takeNewer()) gRegionLen = gMap.span(reinterpret_cast<std::uintptr_t>(self), kScanBytes);
  blockReaderFrame(mem, gRegionLen, gMap, gModuleLo, gModuleHi, gCamera);
}

void frameUpdateDetour(void *self, void *ctx) {
  original(gOriginal)(self, ctx);
  guarded("读画面", [&] { onFrame(self); });
}

} // namespace

bool installCameraProbe(std::string &status) {
  std::lock_guard lock(gMutex);
  if (gInstalled) {
    status = gStatus;
    return true;
  }
  auto mod = GameModule::find();
  if (!mod) {
    status = gStatus = "等待游戏加载";
    return false;
  }
  gModuleBase = mod->base();
  gModuleLo = UINTPTR_MAX;
  gModuleHi = 0;
  for (const auto &s : mod->segments()) {
    gModuleLo = std::min(gModuleLo, s.start);
    gModuleHi = std::max(gModuleHi, s.start + s.size);
  }
  gVtable = mod->findVtable("LevelRendererPlayer");
  if (!gVtable) {
    status = gStatus = "找不到 LevelRendererPlayer（游戏版本不支持？）";
    return false;
  }
  const auto slot = [&](std::size_t i) { return *reinterpret_cast<const std::uintptr_t *>(gVtable + i * 8); };
  // frameUpdate starts by saving d8-d11 in an 0x80-byte frame. It is slot 8 in every known build except 1.26.45
  // (slot 9; slot 8 there is another function), so take the nearest slot with that prologue.
  gTarget = 0;
  for (const std::size_t i : {kSlotFrameUpdate, kSlotFrameUpdate + 1}) {
    const std::uintptr_t fn = slot(i);
    if (!mod->isCode(fn)) continue;
    const auto *fu = reinterpret_cast<const std::uint32_t *>(fn);
    if (fu[0] == kStpD11D10 && fu[1] == kStpD9D8) {
      gTarget = fn;
      break;
    }
  }
  if (!gTarget) {
    status = gStatus = "虚函数表和预期不一致（游戏版本不支持？）";
    return false;
  }
  void *orig = nullptr;
  if (pl::memory::hook(reinterpret_cast<void *>(gTarget), reinterpret_cast<void *>(&frameUpdateDetour), &orig) != 0 ||
      !orig) {
    status = gStatus = "挂钩失败";
    return false;
  }
  gOriginal = reinterpret_cast<FrameUpdateFn>(orig);
  gInstalled = true;
  status = gStatus = "已挂钩，等待进入世界";
  return true;
}

CameraState latestCamera() {
  std::lock_guard lock(gMutex);
  return gCamera;
}

float fromOwnEyes(const float (&place)[3]) {
  std::lock_guard lock(gOwnMutex);
  if (gOwnAt == std::chrono::steady_clock::time_point{}) return 0;
  if (std::chrono::steady_clock::now() - gOwnAt > std::chrono::seconds(1)) return -1;
  const float d = std::hypot(place[0] - gOwnEyes[0], place[1] - gOwnEyes[1], place[2] - gOwnEyes[2]);
  return std::isfinite(d) ? d : -1;
}

CameraState cameraFramesAgo(int n) {
  std::lock_guard lock(gMutex);
  n = std::clamp(n, 0, int(gHistory.size()) - 1);
  if (n == 0 || !gCamera.valid || gCamera.frame < std::uint64_t(n)) return gCamera;
  const auto &old = gHistory[(gCamera.frame - std::uint64_t(n)) % gHistory.size()];
  return old.valid && old.frame == gCamera.frame - std::uint64_t(n) ? old : gCamera;
}

CameraProbeInfo cameraProbeInfo() {
  std::lock_guard lock(gMutex);
  return {gInstalled, gSelf != nullptr, gCamera.valid, gFrames, gScans};
}

std::string cameraProbeStatus() {
  std::lock_guard lock(gMutex);
  if (!gInstalled) return gStatus;
  if (!gSelf) return "已挂钩，等待进入世界";
  if (!gCamera.valid) return "已进入世界，但没找到相机数据（会自动导出调试数据）";
  auto where = [](const CameraSource &src) {
    char b[48];
    if (src.viaPointer) std::snprintf(b, sizeof(b), "[+0x%zx]+0x%zx", src.pointerOffset, src.offset);
    else std::snprintf(b, sizeof(b), "+0x%zx", src.offset);
    return std::string(b);
  };
  char buf[240];
  if (gCamera.fov > 0)
    std::snprintf(buf, sizeof(buf), "相机 %s  投影 %s  FOV %.1f°  宽高比 %.3f", where(gSource).c_str(),
                  gSource.layout == Layout::Block ? "同上" : where(gProjection).c_str(),
                  double(gCamera.fov) * 180.0 / 3.14159265358979, gCamera.aspect);
  else
    std::snprintf(buf, sizeof(buf), "相机 %s  %s", where(gSource).c_str(),
                  gProjCands.empty() ? "没找到投影矩阵，用菜单里的 FOV" : "用菜单里的 FOV");
  return buf;
}

std::string cameraProjectionCandidates() {
  std::lock_guard lock(gMutex);
  if (gProjCands.empty()) return {};
  std::string out = "投影候选：";
  char buf[64];
  for (std::size_t i = 0; i < gProjCands.size(); i++) {
    const bool chosen = gProjection.found && gProjection.offset == gProjCands[i].offset &&
                        gProjection.pointerOffset == gProjCands[i].pointerOffset &&
                        gProjection.viaPointer == gProjCands[i].viaPointer;
    const float fov = i < gProjFov.size() ? gProjFov[i] : 0.0f;
    std::snprintf(buf, sizeof(buf), "%s%zu=%.1f°%s", i ? "  " : "", i + 1, double(fov), chosen ? "✓" : "");
    out += buf;
  }
  return out;
}

void setProjectionChoice(int index) { gProjChoice = index; }

std::vector<std::string> cameraProbeDiagnostics() {
  std::lock_guard lock(gMutex);
  return gDiagnostics;
}

bool dumpCameraProbe(const std::filesystem::path &file, std::string &error) {
  std::vector<std::uint8_t> copy;
  std::string header;
  {
    std::lock_guard lock(gMutex);
    char buf[512];
    std::snprintf(buf, sizeof(buf),
                  "module_base=0x%" PRIxPTR "\nvtable=0x%" PRIxPTR " (+0x%" PRIxPTR ")\nframeUpdate=0x%" PRIxPTR
                  " (+0x%" PRIxPTR ")\nself=%p\nregion=0x%zx\nframes=%" PRIu64 "\nscans=%" PRIu64
                  "\ncamera_found=%d via_pointer=%d pointer_offset=0x%zx offset=0x%zx layout=%d\n"
                  "projection_found=%d via_pointer=%d pointer_offset=0x%zx offset=0x%zx\n",
                  gModuleBase, gVtable, gVtable - gModuleBase, gTarget, gTarget - gModuleBase, gSelf, gRegionLen,
                  gFrames, gScans, int(gSource.found), int(gSource.viaPointer), gSource.pointerOffset, gSource.offset,
                  int(gSource.layout), int(gProjection.found), int(gProjection.viaPointer), gProjection.pointerOffset,
                  gProjection.offset);
    header = buf;
    for (const auto &c : gCandidates) {
      std::snprintf(buf, sizeof(buf),
                    "candidate +0x%zx right=(%.4f %.4f %.4f) up=(%.4f %.4f %.4f) fwd=(%.4f %.4f %.4f) "
                    "pos=(%.3f %.3f %.3f) aspect=%.4f fov=%.4f near=%.4f far=%.1f\n",
                    c.offset, c.right[0], c.right[1], c.right[2], c.up[0], c.up[1], c.up[2], c.forward[0],
                    c.forward[1], c.forward[2], c.position[0], c.position[1], c.position[2], c.aspect, c.fov, c.zNear,
                    c.zFar);
      header += buf;
    }
    for (const auto &d : gDiagnostics) header += d + "\n";
    header += blockReaderReport();
    header += texturesReport();
    header += server::report();
    header += gPointerReport;
    if (!gSelf) {
      error = "还没进入世界";
      return false;
    }
    copy.resize(gRegionLen);
    if (!copyMemory(copy.data(), reinterpret_cast<std::uintptr_t>(gSelf), copy.size())) { // the world was left
      error = "相机数据已经不在了，进入世界后再试";
      return false;
    }
  }
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  std::ofstream out(file, std::ios::trunc);
  if (!out) {
    error = "无法写入 " + file.string();
    return false;
  }
  out << header << "\n# offset: 4 floats | 2 qwords\n";
  char line[256];
  for (std::size_t off = 0; off + 16 <= copy.size(); off += 16) {
    float f[4];
    std::uint64_t q[2];
    std::memcpy(f, copy.data() + off, 16);
    std::memcpy(q, copy.data() + off, 16);
    std::snprintf(line, sizeof(line), "%05zx: %14.5g %14.5g %14.5g %14.5g | %016" PRIx64 " %016" PRIx64 "\n", off, f[0],
                  f[1], f[2], f[3], q[0], q[1]);
    out << line;
  }
  out.flush();
  if (!out) {
    error = "写入出错 " + file.string();
    return false;
  }
  return true;
}

} // namespace lamium::game
