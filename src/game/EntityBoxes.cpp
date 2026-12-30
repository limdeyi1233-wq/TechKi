#include "game/EntityBoxes.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <span>
#include <unordered_map>

#include "game/Components.h"

namespace lamium::game::entities {
namespace {

constexpr Component made(const char *name, std::size_t size) { return {name, ecs::typeHash(name), size}; }
constexpr Component kComponents[] = {
    made("AABBShapeComponent", 0x20),        // 碰撞箱两个角，再是宽、高
    made("StateVectorComponent", 0x24),      // 位置、上一刻的位置、速度
    made("ActorTypeComponent", 4),           // 种类
    made("ActorRotationComponent", 0x10),    // 俯仰、水平，再是上一刻的
    made("ActorHeadRotationComponent", 8),   // 头的水平朝向，再是上一刻的
    made("ActorRemovedFlagComponent", 0),    // 已经没了的
    made("DimensionTypeComponent", 4),       // 在哪个维度
};
constexpr const auto &kBox = kComponents[0], &kPlace = kComponents[1], &kType = kComponents[2], &kTurn = kComponents[3],
                     &kHead = kComponents[4], &kRemoved = kComponents[5], &kDimension = kComponents[6];

constexpr std::uint32_t kPlayer = 0x13F, kMobBit = 0x100;

bool fine(const float *v, int n, float most) {
  for (int i = 0; i < n; i++)
    if (!std::isfinite(v[i]) || std::fabs(v[i]) > most) return false;
  return true;
}

/** 角度从 a 到 b 转近的那边。 */
float turned(float a, float b, float part) { return a + std::remainder(b - a, 360.0f) * part; }

struct Shared {
  std::mutex mutex;
  std::vector<Body> bodies;
  std::chrono::steady_clock::time_point at;
  std::unordered_map<std::uint32_t, bool> seen; // 按编号
};
Shared gShared;
std::atomic<float> gRadius{0};
std::atomic<std::int64_t> gGood{0}; // 上一次读到了是什么时候（或刚打开、刚进世界）
std::atomic<std::int64_t> gSighted{0}; // 上一次看过谁被挡住是什么时候（或不用看的时候）

std::int64_t milliseconds() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
std::atomic<bool> gThrough{false};
std::atomic<int> gDimension{-1};
std::atomic<std::int64_t> gDimensionAt{0}; // 什么时候读的

} // namespace

std::span<const Component> components() { return kComponents; }

std::vector<Body> read(const char *registry, std::uint32_t self, const Point &around, float radius, float part, std::size_t most) {
  std::vector<Body> out;
  const char *boxes = ecs::findStorage(registry, kBox.hash), *places = ecs::findStorage(registry, kPlace.hash);
  if (!boxes || !places) return out;
  const char *types = ecs::findStorage(registry, kType.hash), *turns = ecs::findStorage(registry, kTurn.hash),
             *heads = ecs::findStorage(registry, kHead.hash), *removed = ecs::findStorage(registry, kRemoved.hash);
  const auto all = ecs::entitiesOf(boxes);
  std::vector<std::pair<float, Body>> near;
  part = std::clamp(part, 0.0f, 1.0f);
  for (std::size_t i = 0; i < all.count && i < 100000; i++) {
    const auto entity = all.first[i];
    if (ecs::placeOf(boxes, entity) != std::int32_t(i)) continue; // 删掉了的位置
    const auto *box = reinterpret_cast<const float *>(ecs::componentAt(boxes, std::uint32_t(i), kBox.size));
    if (!box || !fine(box, 6, 4e7f) || (box[3] == box[0] && box[4] == box[1])) continue;
    float d2 = 0;
    for (std::size_t k = 0; k < 3; k++) {
      const float off = std::max({box[k] - around[k], around[k] - box[k + 3], 0.0f}); // 碰撞箱离得最近的地方
      d2 += off * off;
      if (box[k + 3] < box[k] || box[k + 3] - box[k] > 64) d2 = INFINITY;
    }
    if (!(d2 <= radius * radius) || (removed && ecs::placeOf(removed, entity) >= 0)) continue;
    const auto *place = reinterpret_cast<const float *>(ecs::componentOf(places, entity, kPlace.size));
    if (!place || !fine(place, 6, 4e7f)) continue;
    Body b;
    b.entity = entity;
    b.own = entity == self;
    if (types)
      if (const auto *type = ecs::componentOf(types, entity, kType.size)) b.type = ecs::rdp<std::uint32_t>(type, 0);
    float shift[3], far = 0;
    for (std::size_t k = 0; k < 3; k++) {
      shift[k] = (place[3 + k] - place[k]) * (1 - part);
      far = std::max(far, std::fabs(place[3 + k] - place[k]));
      b.before[k] = place[3 + k], b.at[k] = place[k];
    }
    if (far > 16) shift[0] = shift[1] = shift[2] = 0; // 传送：不从那边滑过来
    for (std::size_t k = 0; k < 3; k++) b.lo[k] = box[k] + shift[k], b.hi[k] = box[k + 3] + shift[k];
    const auto *turn = turns && (b.type & kMobBit) ? reinterpret_cast<const float *>(ecs::componentOf(turns, entity, kTurn.size)) : nullptr;
    if (turn && fine(turn, 4, 1e6f)) {
      const auto *head = heads ? reinterpret_cast<const float *>(ecs::componentOf(heads, entity, kHead.size)) : nullptr;
      if (head && !fine(head, 2, 1e6f)) head = nullptr;
      const float pitch = turned(turn[2], turn[0], part) * 0.01745329f;
      const float yaw = (head ? turned(head[1], head[0], part) : turned(turn[3], turn[1], part)) * 0.01745329f;
      b.looks = true;
      b.look = {-std::sin(yaw) * std::cos(pitch), -std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
      b.eye = {(b.lo[0] + b.hi[0]) / 2, b.lo[1] + (b.hi[1] - b.lo[1]) * 0.85f, (b.lo[2] + b.hi[2]) / 2};
      if (b.type == kPlayer && place[1] > box[1] && place[1] <= box[4] + 0.1f) b.eye[1] = place[1] + shift[1]; // 玩家的位置就是眼睛
    }
    near.emplace_back(d2, b);
  }
  const auto n = std::min(near.size(), most);
  std::partial_sort(near.begin(), near.begin() + std::ptrdiff_t(n), near.end(),
                    [](const auto &a, const auto &b) { return a.first != b.first ? a.first < b.first : a.second.entity < b.second.entity; });
  for (std::size_t i = 0; i < n; i++) out.push_back(near[i].second);
  return out;
}

bool ticked(const std::vector<Body> &before, const std::vector<Body> &after) {
  std::unordered_map<std::uint32_t, const Body *> last;
  for (const auto &b : before) last[b.entity] = &b;
  return std::any_of(after.begin(), after.end(), [&](const Body &b) {
    const auto it = last.find(b.entity);
    return it != last.end() && (it->second->before != b.before || it->second->at != b.at);
  });
}

bool visible(const Point &from, const Body &box, const std::function<bool(int, int, int)> &blocks, std::size_t *asked) {
  std::size_t count = 0;
  const auto clear = [&](const Point &to) {
    int cell[3], last[3], step[3];
    double next[3], each[3];
    for (std::size_t k = 0; k < 3; k++) {
      const double d = double(to[k]) - from[k];
      cell[k] = int(std::floor(from[k])), last[k] = int(std::floor(to[k]));
      step[k] = d < 0 ? -1 : 1;
      each[k] = d == 0 ? INFINITY : std::fabs(1 / d);
      next[k] = d == 0 ? INFINITY : (d > 0 ? cell[k] + 1 - double(from[k]) : double(from[k]) - cell[k]) * each[k];
    }
    // 相机自己在的那格不算；到了那一点就停
    for (int n = 0; n < 512 && (cell[0] != last[0] || cell[1] != last[1] || cell[2] != last[2]); n++) {
      const int k = next[0] <= next[1] && next[0] <= next[2] ? 0 : next[1] <= next[2] ? 1 : 2;
      if (next[k] > 1) break;
      cell[k] += step[k], next[k] += each[k];
      count++;
      if (blocks(cell[0], cell[1], cell[2])) return false;
    }
    return true;
  };
  bool any = false;
  Point mid;
  for (std::size_t k = 0; k < 3; k++) mid[k] = (box.lo[k] + box.hi[k]) / 2;
  any = clear(mid);
  for (int c = 0; c < 8 && !any; c++) {
    Point p;
    for (std::size_t k = 0; k < 3; k++) { // 往里收一点：贴着地、贴着墙的角不算在方块里
      const float in = std::min(0.05f, (box.hi[k] - box.lo[k]) / 4);
      p[k] = c >> k & 1 ? box.hi[k] - in : box.lo[k] + in;
    }
    any = clear(p);
  }
  if (asked) *asked += count;
  return any;
}

void want(float radius, bool through) {
  gThrough.store(through, std::memory_order_relaxed);
  if (gRadius.exchange(radius, std::memory_order_relaxed) > 0 && radius <= 0) {
    std::lock_guard lock(gShared.mutex);
    gShared.bodies.clear(), gShared.seen.clear();
  }
}

int dimension() {
  return milliseconds() - gDimensionAt.load(std::memory_order_relaxed) < 1000 ? gDimension.load(std::memory_order_relaxed) : -1;
}

void frame(const void *player, const Point &camera) {
  const float radius = gRadius.load(std::memory_order_relaxed);
  const auto *registry = player ? ecs::rdp<const char *>(player, ecs::kActorRegistry) : nullptr;
  if (!registry) return;
  const auto self = ecs::rdp<std::uint32_t>(player, ecs::kActorEntity);
  const auto *dimensions = ecs::findStorage(registry, kDimension.hash);
  const auto *in = dimensions ? ecs::componentOf(dimensions, self, kDimension.size) : nullptr;
  gDimension.store(in ? ecs::rdp<std::int32_t>(in, 0) : -1, std::memory_order_relaxed);
  gDimensionAt.store(milliseconds(), std::memory_order_relaxed);
  if (radius <= 0) return;
  // 这一刻是什么时候开始的：有实体上一刻的位置变了
  static std::vector<Body> last;
  static std::chrono::steady_clock::time_point since;
  const auto time = std::chrono::steady_clock::now();
  auto bodies = read(registry, self, camera, radius, std::chrono::duration<float>(time - since).count() * 20, kMost);
  if (ticked(last, bodies)) {
    since = time;
    bodies = read(registry, self, camera, radius, 0, kMost);
  }
  last = bodies;
  if (ecs::findStorage(registry, kBox.hash) && ecs::findStorage(registry, kPlace.hash)) // 附近可以一个都没有（灵魂飞远了）
    gGood.store(milliseconds(), std::memory_order_relaxed);
  std::lock_guard lock(gShared.mutex);
  gShared.bodies = std::move(bodies);
  gShared.at = time;
}

bool wantsSight() { return gRadius.load(std::memory_order_relaxed) > 0 && !gThrough.load(std::memory_order_relaxed); }

void sight(const Point &camera, const std::function<bool(int, int, int)> &blocks) {
  constexpr std::size_t kPerFrame = 3000; // 一帧最多问这么多格：剩下的下一帧接着看
  static std::size_t turn = 0;
  gSighted.store(milliseconds(), std::memory_order_relaxed);
  std::vector<Body> bodies;
  std::unordered_map<std::uint32_t, bool> before;
  {
    std::lock_guard lock(gShared.mutex);
    bodies = gShared.bodies, before = gShared.seen;
  }
  std::unordered_map<std::uint32_t, bool> seen;
  std::size_t asked = 0;
  for (const auto &b : bodies) // 刚出现的先看
    if (const auto it = before.find(b.entity); it != before.end()) seen.insert(*it);
    else if (asked < kPerFrame) seen[b.entity] = visible(camera, b, blocks, &asked);
  for (std::size_t n = 0; n < bodies.size() && asked < kPerFrame; n++) {
    const auto &b = bodies[++turn % bodies.size()];
    seen[b.entity] = visible(camera, b, blocks, &asked);
  }
  std::lock_guard lock(gShared.mutex);
  gShared.seen = std::move(seen);
}

std::vector<Body> now() {
  std::vector<Body> out;
  if (gRadius.load(std::memory_order_relaxed) <= 0) return out;
  const bool through = gThrough.load(std::memory_order_relaxed);
  std::lock_guard lock(gShared.mutex);
  if (std::chrono::steady_clock::now() - gShared.at > std::chrono::milliseconds(500)) return out; // 不在世界里了
  out = gShared.bodies;
  for (auto &b : out)
    if (!through && !b.own) {
      const auto it = gShared.seen.find(b.entity);
      b.seen = it != gShared.seen.end() && it->second;
    }
  return out;
}

std::vector<Line> lines(const std::vector<Body> &bodies, const Point &camera) {
  std::vector<Line> out;
  out.reserve(bodies.size() * 13);
  for (const auto &b : bodies) {
    if (!b.seen) continue;
    if (b.own) { // 第一人称：相机就在自己里面
      bool in = true;
      for (std::size_t k = 0; k < 3; k++) in &= camera[k] > b.lo[k] - 0.3f && camera[k] < b.hi[k] + 0.3f;
      if (in) continue;
    }
    for (unsigned c = 0; c < 8; c++) // 每个角沿三个方向各一条，只从小的那头画
      for (unsigned k = 0; k < 3; k++) {
        if (c >> k & 1) continue;
        Line l;
        for (unsigned i = 0; i < 3; i++) l.a[i] = l.b[i] = c >> i & 1 ? b.hi[i] : b.lo[i];
        l.b[k] = b.hi[k];
        out.push_back(l);
      }
    if (!b.looks) continue;
    Line l{b.eye, b.eye};
    for (std::size_t k = 0; k < 3; k++) l.b[k] += 2 * b.look[k];
    out.push_back(l);
  }
  return out;
}

std::string problem(bool inWorld) {
  const auto time = milliseconds();
  if (gRadius.load(std::memory_order_relaxed) <= 0 || !inWorld) {
    gGood.store(time, std::memory_order_relaxed), gSighted.store(time, std::memory_order_relaxed);
    return {};
  }
  if (!wantsSight()) gSighted.store(time, std::memory_order_relaxed);
  if (time - gGood.load(std::memory_order_relaxed) >= 5000)
    return "实体碰撞箱：读不到（这个游戏版本还没适配，或者另外装着灵魂出窍模组）";
  if (time - gSighted.load(std::memory_order_relaxed) >= 5000) return "实体碰撞箱：这里的方块读不到，分不清谁被挡住，先不画";
  return {};
}

Tally tally() {
  Tally t;
  for (const auto &b : now())
    if (!b.own) (b.seen ? t.seen : t.hidden)++;
  return t;
}

} // namespace lamium::game::entities
