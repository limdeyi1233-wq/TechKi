// 实体碰撞箱：照着游戏里组件表的样子摆一份，读出来的位置、种类、朝向、谁被挡住都要对。
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <vector>

#include "game/Components.h"
#include "game/EntityBoxes.h"

namespace {

using namespace lamium::game;

int failures = 0;
#define CHECK(...)                                                                                                     \
  do {                                                                                                                 \
    if (!(__VA_ARGS__)) {                                                                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__);                                               \
      failures++;                                                                                                      \
    }                                                                                                                  \
  } while (0)

/** 一种组件的存放处：稀疏表 2048 个一页，组件 128 个一页；删掉的留着空位。 */
struct Storage {
  explicit Storage(std::size_t each) : size(each) {}
  std::size_t size;
  std::vector<std::unique_ptr<std::vector<std::uint32_t>>> sparse;
  std::vector<std::uint32_t *> sparsePages;
  std::vector<std::uint32_t> packed;
  std::vector<std::unique_ptr<std::vector<char>>> data;
  std::vector<char *> dataPages;
  alignas(8) char object[0x80]{};

  void put(std::uint32_t entity, const void *what) {
    const std::size_t page = (entity >> 11) & 0x7f;
    while (sparse.size() <= page) sparse.push_back(nullptr), sparsePages.push_back(nullptr);
    if (!sparse[page]) sparse[page] = std::make_unique<std::vector<std::uint32_t>>(2048, ~0u), sparsePages[page] = sparse[page]->data();
    const auto at = std::uint32_t(packed.size());
    packed.push_back(entity);
    (*sparse[page])[entity & 0x7ff] = (entity & 0xfffc0000u) | at;
    if (size && at / 128 >= data.size()) data.push_back(std::make_unique<std::vector<char>>(128 * size)), dataPages.push_back(data.back()->data());
    if (size) std::memcpy(dataPages[at / 128] + at % 128 * size, what, size);
  }
  void drop(std::uint32_t entity) {
    auto &v = (*sparse[(entity >> 11) & 0x7f])[entity & 0x7ff];
    packed[v & 0x3ffff] = 0xfffc0000u | 0x3ffff; // 空位
    v = ~0u;
  }
  char *at(std::uint32_t entity) { return dataPages[ecs::placeOf(object, entity) / 128] + ecs::placeOf(object, entity) % 128 * size; }
  const char *seal() {
    const auto set = [&](std::size_t off, const void *p) { std::memcpy(object + off, &p, 8); };
    set(0x08, sparsePages.data()), set(0x10, sparsePages.data() + sparsePages.size());
    set(0x20, packed.data()), set(0x28, packed.data() + packed.size());
    set(0x50, dataPages.data());
    return object;
  }
};

/** 注册表：按哈希找存放处的那张表。 */
struct Registry {
  struct Node {
    std::uint64_t next;
    std::uint32_t hash, pad = 0;
    const char *storage;
    void *count = nullptr;
  };
  static_assert(sizeof(Node) == 0x20);
  std::map<std::uint32_t, Storage> all;
  std::vector<std::uint64_t> buckets;
  std::vector<Node> nodes;
  alignas(8) char object[0x80]{};

  Storage &of(const char *name, std::size_t size) { return all.try_emplace(ecs::typeHash(name), size).first->second; }
  const char *seal() {
    buckets.assign(8, ~0ull), nodes.clear();
    for (auto &[hash, storage] : all) {
      auto &head = buckets[hash & 7];
      nodes.push_back({head, hash, 0, storage.seal()});
      head = nodes.size() - 1;
    }
    const auto set = [&](std::size_t off, const void *p) { std::memcpy(object + off, &p, 8); };
    set(0x38, buckets.data()), set(0x40, buckets.data() + buckets.size());
    set(0x50, nodes.data()), set(0x58, nodes.data() + nodes.size());
    return object;
  }
};

bool close(float a, float b) { return std::fabs(a - b) < 1e-3f; }

void reading() {
  // 游戏代码里的常量
  CHECK(ecs::typeHash("StateVectorComponent") == 0x1B5D5238u && ecs::typeHash("AABBShapeComponent") == 0xBAC1B3CFu);
  CHECK(ecs::typeHash("ActorTypeComponent") == 0x4F6BA419u && ecs::typeHash("ActorRotationComponent") == 0x75DF36B7u);
  CHECK(ecs::typeHash("ActorHeadRotationComponent") == 0xBABE7211u && ecs::typeHash("DimensionTypeComponent") == 0xAF993816u);

  Registry r;
  auto &boxes = r.of("AABBShapeComponent", 0x20), &places = r.of("StateVectorComponent", 0x24), &types = r.of("ActorTypeComponent", 4),
       &turns = r.of("ActorRotationComponent", 0x10), &heads = r.of("ActorHeadRotationComponent", 8), &gone = r.of("ActorRemovedFlagComponent", 0);
  auto &dimensions = r.of("DimensionTypeComponent", 4);
  const auto add = [&](std::uint32_t entity, std::uint32_t type, float x, float y, float z, float w, float h, float dx, float up = 0) {
    const float box[8] = {x - w / 2, y, z - w / 2, x + w / 2, y + h, z + w / 2, w, h};
    const float place[9] = {x, y + up, z, x - dx, y + up, z, dx, 0, 0};
    boxes.put(entity, box), places.put(entity, place), types.put(entity, &type);
  };
  const std::uint32_t me = 5, zombie = 2050 | 3u << 18, cow = 7, item = 9000 | 1u << 18, cart = 12, far = 13, dead = 14, removed = 15;
  add(dead, 0x40, 1, 64, 1, 0.25f, 0.25f, 0);
  add(me, 0x13F, 0, 64, 0, 0.6f, 1.8f, 0, 1.62f);
  add(zombie, 0x30B20, 4, 64, 0, 0.6f, 1.9f, 0.2f);
  add(cow, 0x130B, 0, 64, 5, 0.9f, 1.4f, 0);
  add(item, 0x40, 2, 64.125f, 2, 0.25f, 0.25f, 0);
  add(cart, 0x80054, 0, 64, -3, 0.98f, 0.7f, 20); // 刚传送过来
  add(far, 0x130B, 40, 64, 0, 0.9f, 1.4f, 0);
  add(removed, 0x130B, 3, 64, 3, 0.9f, 1.4f, 0);
  gone.put(removed, nullptr);
  const float turnMe[4] = {0, 90, 0, 90}, turnZombie[4] = {30, 0, 30, 0}, headZombie[2] = {-170, 170}, turnItem[4] = {0, 0, 0, 0};
  turns.put(me, turnMe), turns.put(zombie, turnZombie), turns.put(item, turnItem), heads.put(zombie, headZombie);
  boxes.drop(dead);
  const std::int32_t nether = 1;
  dimensions.put(me, &nether);
  const float bad = NAN;
  const std::uint32_t broken = 16;
  add(broken, 0x130B, 1, 64, -1, 0.9f, 1.4f, 0);
  const auto *reg = r.seal();
  std::memcpy(boxes.at(broken) + 4, &bad, 4);

  const entities::Point here{0, 65.62f, 0};
  auto all = entities::read(reg, me, here, 32, 1, 100);
  std::map<std::uint32_t, entities::Body> by;
  for (const auto &b : all) by[b.entity] = b;
  CHECK(all.size() == 5 && by.count(me) && by.count(zombie) && by.count(cow) && by.count(item) && by.count(cart));
  if (all.size() != 5) return;
  CHECK(all[0].entity == me && all[0].own && !by[cow].own); // 近的在前
  CHECK(by[me].looks && close(by[me].eye[1], 65.62f) && close(by[me].look[0], -1) && close(by[me].look[2], 0)); // 90 度：西
  CHECK(!by[item].looks && !by[cart].looks && !by[cow].looks); // 掉落物没有看向哪边；牛这里没给朝向
  CHECK(close(by[zombie].lo[0], 3.7f) && close(by[zombie].hi[1], 65.9f));
  CHECK(close(by[zombie].look[1], -0.5f) && by[zombie].look[2] < -0.8f); // 往下 30 度，头朝北偏一点
  // 两刻之间：从上一刻滑过来；头从 170 度转到 -170 度走近的那边；传送的不滑
  all = entities::read(reg, me, here, 32, 0.5f, 100);
  for (const auto &b : all) by[b.entity] = b;
  CHECK(close(by[zombie].lo[0], 3.6f) && close(by[zombie].hi[0], 4.2f) && close(by[zombie].look[0], 0) && close(by[zombie].look[2], -std::cos(0.5235988f)));
  CHECK(close(by[cart].lo[0], -0.49f));
  CHECK(entities::read(reg, me, here, 32, 1, 2).size() == 2 && entities::read(reg, me, here, 100, 1, 100).size() == 6);
  CHECK(entities::read(reg, me, here, 3.4f, 1, 100).size() == 3); // 按碰撞箱离得最近的地方算：自己、掉落物、矿车

  // 过了一刻：有谁上一刻的位置变了；多一个少一个不算
  auto before = entities::read(reg, me, here, 32, 1, 100), after = before;
  CHECK(!entities::ticked(before, after));
  after.pop_back();
  CHECK(!entities::ticked(before, after) && !entities::ticked(after, before));
  after[1].before[0] += 0.1f;
  CHECK(entities::ticked(before, after));
  after = before;
  after[1].at[0] += 0.1f; // 站着的刚开始走：上一刻的位置还没变
  CHECK(entities::ticked(before, after));

  // 玩家自己在哪个维度：不开碰撞箱也读
  alignas(8) char player[0x20]{};
  std::memcpy(player + ecs::kActorRegistry, &reg, 8), std::memcpy(player + ecs::kActorEntity, &me, 4);
  CHECK(entities::dimension() == -1);
  entities::frame(player, here);
  CHECK(entities::dimension() == 1 && entities::now().empty());
  std::memcpy(player + ecs::kActorEntity, &cow, 4); // 没有这个组件：不知道
  entities::frame(player, here);
  CHECK(entities::dimension() == -1);
  entities::frame(nullptr, here);

  // 没有这几种组件（还没进世界、哪天改了名）：什么都没有
  Registry empty;
  empty.of("DimensionTypeComponent", 4);
  CHECK(entities::read(empty.seal(), 0, here, 32, 1, 100).empty());
}

void sight() {
  entities::Body b;
  b.lo = {10, 64, 0}, b.hi = {10.6f, 65.8f, 0.6f};
  const entities::Point eye{0.3f, 65.6f, 0.3f};
  std::set<std::array<int, 3>> wall;
  const auto blocks = [&](int x, int y, int z) { return wall.count({x, y, z}) > 0; };
  CHECK(entities::visible(eye, b, blocks));
  for (int y = 60; y < 70; y++)
    for (int z = -5; z < 6; z++) wall.insert({5, y, z});
  CHECK(!entities::visible(eye, b, blocks));
  wall.erase({5, 64, 0}); // 只露一条缝
  CHECK(entities::visible(eye, b, blocks));
  wall.clear();
  for (int x = 0; x < 20; x++)
    for (int z = -5; z < 6; z++) wall.insert({x, 63, z}); // 站在地上：地面不挡
  wall.insert({0, 65, 0});                               // 相机在方块里：自己那格不算
  CHECK(entities::visible(eye, b, blocks));
  entities::Body low;
  low.lo = {10, 60, 0}, low.hi = {10.6f, 61.8f, 0.6f};
  CHECK(!entities::visible(eye, low, blocks)); // 地底下的
  // 和一小段一小段走过去比：挡没挡住一样
  std::mt19937 rng(3);
  const auto real = [&](float a, float b2) { return a + (b2 - a) * float(rng() % 100000) / 100000; };
  int wrong = 0;
  for (int n = 0; n < 300; n++) {
    wall.clear();
    for (int k = 0; k < 40; k++) wall.insert({int(rng() % 9) - 4, int(rng() % 9) - 4, int(rng() % 9) - 4});
    const entities::Point from{real(-4, 5), real(-4, 5), real(-4, 5)};
    entities::Body one;
    for (std::size_t k = 0; k < 3; k++) one.lo[k] = one.hi[k] = real(-4, 5); // 一个点
    std::array<int, 3> own{};
    for (std::size_t k = 0; k < 3; k++) own[k] = int(std::floor(from[k]));
    bool blocked = false;
    for (int t = 0; t <= 20000 && !blocked; t++) {
      std::array<int, 3> cell{};
      for (std::size_t k = 0; k < 3; k++) cell[k] = int(std::floor(double(from[k]) + (double(one.lo[k]) - from[k]) * t / 20000));
      blocked = cell != own && wall.count(cell) > 0;
    }
    wrong += entities::visible(from, one, blocks) == blocked;
  }
  CHECK(wrong <= 1); // 正好擦着棱角的算哪边都行
}

void drawing() {
  entities::Body b;
  b.lo = {1, 2, 3}, b.hi = {2, 4, 6};
  const entities::Point far{20, 20, 20};
  auto l = entities::lines({b}, far);
  CHECK(l.size() == 12);
  std::set<std::pair<entities::Point, entities::Point>> once;
  float total = 0;
  for (const auto &e : l) {
    int along = 0;
    for (std::size_t k = 0; k < 3; k++) along += e.a[k] != e.b[k], total += std::fabs(e.b[k] - e.a[k]);
    CHECK(along == 1);
    once.insert({e.a, e.b});
  }
  CHECK(once.size() == 12 && total == 4 * (1 + 2 + 3)); // 每条棱一次
  b.looks = true, b.eye = {1.5f, 3.5f, 4}, b.look = {0, 0, 1};
  l = entities::lines({b}, far);
  CHECK(l.size() == 13 && l.back().a == b.eye && l.back().b == (entities::Point{1.5f, 3.5f, 6}));
  b.seen = false;
  CHECK(entities::lines({b}, far).empty());
  b.seen = true, b.own = true;
  CHECK(entities::lines({b}, {1.5f, 3, 4}).empty() && entities::lines({b}, far).size() == 13); // 第一人称不画自己
}

} // namespace

int testEntityBoxes() {
  reading();
  sight();
  drawing();
  return failures;
}
