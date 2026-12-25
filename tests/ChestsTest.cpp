// 大箱子：一排箱子不管从哪一个开始放、按什么顺序放，连出来的都和投影里一样；另一半在哪跟着投影转、翻。
#include <algorithm>
#include <cstdio>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "schematic/Chests.h"
#include "schematic/EasyPlace.h"

namespace {

using namespace lamium::schematic;

int failures = 0;
#define CHECK(...)                                                                                                     \
  do {                                                                                                                 \
    if (!(__VA_ARGS__)) {                                                                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__);                                               \
      failures++;                                                                                                      \
    }                                                                                                                  \
  } while (0)

/** 一排：half[k] 是投影里 k 和哪边连（+1、-1），0 单个的，9 投影里没有箱子。 */
using Halves = std::vector<int>;

/** 世界里的一排：partner[k] 是游戏把它和哪边连了；0 单着，9 还没放。 */
using World = std::vector<int>;

/** 游戏自己放下 k：先看 +1 那边再看 -1 那边，单着的就连。返回连了哪边。 */
int put(World &w, int k) {
  w[std::size_t(k)] = 0;
  for (const int side : {1, -1}) {
    const int n = k + side;
    if (n < 0 || n >= int(w.size()) || w[std::size_t(n)] != 0) continue;
    w[std::size_t(n)] = -side;
    return w[std::size_t(k)] = side;
  }
  return 0;
}

ChestRow rowAt(const Halves &h, const World &w, int at, unsigned blocked = 0) {
  return [&h, &w, at, blocked](int k) {
    ChestSpot s;
    const int i = at + k;
    if (i < 0 || i >= int(h.size())) return s;
    s.stands = w[std::size_t(i)] != 9;
    s.half = h[std::size_t(i)] == 9 ? 0 : h[std::size_t(i)];
    s.asked = !s.stands && h[std::size_t(i)] != 9 && !(blocked >> i & 1);
    return s;
  };
}

/** 从 done 开始把 n 格排满的每一种：空着、单个、大箱子。 */
void eachRow(int n, Halves &done, const std::function<void(const Halves &)> &each) {
  if (int(done.size()) == n) return each(done);
  for (const int one : {9, 0}) {
    done.push_back(one);
    eachRow(n, done, each);
    done.pop_back();
  }
  if (int(done.size()) + 2 > n) return;
  done.push_back(1), done.push_back(-1);
  eachRow(n, done, each);
  done.resize(done.size() - 2);
}

void rows() {
  std::size_t placed = 0, waited = 0, plainWrong = 0;
  for (int n = 1; n <= 8; n++) {
    Halves done;
    eachRow(n, done, [&](const Halves &h) {
      bool beside = false; // 两个单个的挨着：游戏总要把它们连起来，没有办法
      for (std::size_t k = 1; k < h.size(); k++) beside |= !h[k] && !h[k - 1];
      std::set<World> seen;
      std::deque<World> todo{World(h.size(), 9)};
      while (!todo.empty()) {
        const World w = todo.front();
        todo.pop_front();
        for (int k = 0; k < n; k++) {
          if (h[std::size_t(k)] == 9 || w[std::size_t(k)] != 9) continue;
          const int first = chestFirst(rowAt(h, w, k));
          const int at = k + first;
          CHECK(at >= 0 && at < n && h[std::size_t(at)] != 9 && w[std::size_t(at)] == 9);
          CHECK(chestWaits(rowAt(h, w, k)) == (first != 0) && !chestWaits(rowAt(h, w, at)));
          waited += first != 0;
          World next = w;
          const int joined = put(next, at);
          placed++;
          if (!beside) CHECK(joined == 0 || joined == h[std::size_t(at)]);
          World plain = w; // 不等的话会连错多少：检查这里的「游戏」是真的会连错
          if (const int j = put(plain, k); j && j != h[std::size_t(k)]) plainWrong++;
          if (seen.insert(next).second) todo.push_back(next);
        }
        bool full = true;
        for (std::size_t k = 0; k < h.size(); k++) full &= h[k] == 9 || w[k] != 9;
        if (full && !beside)
          for (std::size_t k = 0; k < h.size(); k++) CHECK(w[k] == h[k]);
      }
    });
  }
  CHECK(placed > 100000 && waited > 10000 && plainWrong > 10000);
  // 有的格子现在放不了（站着人、层没显示、被别的方块占着），世界里还有投影外面的箱子：不会绕圈，只会叫人先放放得了的
  unsigned seed = 7;
  const auto next = [&] { return seed = seed * 1103515245u + 12345u, seed >> 16; };
  for (int i = 0; i < 200000; i++) {
    const int n = 2 + int(next() % 11);
    Halves h;
    while (int(h.size()) < n) {
      const auto r = next() % 4;
      if (r == 0) h.push_back(9);
      else if (r == 1) h.push_back(0);
      else h.push_back(1), h.push_back(-1);
    }
    World w(h.size(), 9);
    const unsigned blocked = next();
    for (std::size_t k = 0; k < w.size(); k++)
      if (next() % 2) put(w, int(k));
    const int k = int(next() % h.size());
    if (w[std::size_t(k)] != 9 || h[std::size_t(k)] == 9) continue;
    const auto row = rowAt(h, w, k, blocked);
    const int first = chestFirst(row);
    CHECK(!first || row(first).asked);
    if (!first) CHECK(!chestWaits(row));
  }
}

void kinds() {
  const auto chest = [](const char *name, StateMap s) { return chestOf({std::string("minecraft:") + name, std::move(s)}); };
  const StateMap north{{"minecraft:cardinal_direction", std::string("north")}};
  CHECK(chest("chest", north) == Chest{1, 2} && chest("trapped_chest", north) == Chest{2, 2});
  CHECK(chest("copper_chest", north) == chest("waxed_oxidized_copper_chest", north) && chest("copper_chest", north).kind == 3);
  CHECK(!chest("ender_chest", north) && !chest("barrel", north) && !chest("chest", {}) && !chest("chest", {{"facing_direction", 1}}));
  CHECK(chest("chest", {{"facing_direction", 5}}) == Chest{1, 5}); // 老文件
  CHECK(chest("chest", {{"minecraft:cardinal_direction", std::string("west")}}).front == 4);
  CHECK((chestRow(2) == Vec3i{1, 0, 0} && chestRow(3) == Vec3i{1, 0, 0} && chestRow(4) == Vec3i{0, 0, -1} && chestRow(5) == Vec3i{0, 0, -1}));
  for (const BlockSpec &b : {BlockSpec{"minecraft:trapped_chest", north}, BlockSpec{"minecraft:trapped_chest", {{"facing_direction", 2}}}}) {
    for (const int front : {2, 3, 4, 5}) CHECK((chestOf(chestFacing(b, front)) == Chest{2, front}));
    CHECK((chestOf(chestFacing(b, 0)) == Chest{2, 2} && chestOf(chestFacing(b, 6)) == Chest{2, 2}));
  }
}

/** 4×1×3 的结构：a 在 (1,0,1)、b 在 (2,0,1)，都朝北。 */
McStructure pairOfChests() {
  McStructure s;
  s.size = {4, 1, 3};
  s.palette = {{"minecraft:air", {}},
               {"minecraft:chest", {{"minecraft:cardinal_direction", std::string("north")}}},
               {"minecraft:chest", {{"minecraft:cardinal_direction", std::string("south")}}}};
  s.blocks.assign(12, 0);
  s.blocks[s.index(1, 0, 1)] = s.blocks[s.index(2, 0, 1)] = 1;
  s.blockExtras[s.index(1, 0, 1)].pairDx = 1;
  s.blockExtras[s.index(2, 0, 1)].pairDx = -1;
  return s;
}

void halves() {
  auto s = pairOfChests();
  for (const bool mx : {false, true})
    for (const bool mz : {false, true})
      for (int rot = 0; rot < 4; rot++) {
        Placement p;
        p.origin = {100, 64, -50};
        p.transform = {rot, mx, mz};
        const auto at = [&](int x, int z) {
          const auto w = toPlaced(x, 0, z, s.size, p.transform);
          return Vec3i{100 + w.x, 64 + w.y, -50 + w.z};
        };
        CHECK(otherHalf(s, p, at(1, 1)) == at(2, 1) && otherHalf(s, p, at(2, 1)) == at(1, 1));
        CHECK(!otherHalf(s, p, at(0, 1)) && !otherHalf(s, p, at(3, 2)) && !otherHalf(s, p, {0, 0, 0}));
      }
  const Placement p;
  s.blockExtras.erase(s.index(2, 0, 1)); // 只有一半写了
  CHECK((otherHalf(s, p, {1, 0, 1}) == Vec3i{2, 0, 1}));
  s.blockExtras[s.index(2, 0, 1)].pairDz = 1; // 另一半说的是别的格子
  CHECK((!otherHalf(s, p, {1, 0, 1})));
  s = pairOfChests();
  s.blocks[s.index(2, 0, 1)] = 2; // 朝向不一样
  CHECK((!otherHalf(s, p, {1, 0, 1})));
  s = pairOfChests();
  s.blockExtras[s.index(1, 0, 1)].pairDx = -2; // 文件外面
  CHECK((!otherHalf(s, p, {1, 0, 1})));
}

/** 文件没说的箱子：旁边说了和它一对的就是一对，其余的像游戏里那样两两连上。 */
void unsaid() {
  const auto said = pairOfChests();
  const auto west = said.index(1, 0, 1), east = said.index(2, 0, 1);
  for (const auto &[gone, kept] : {std::pair{west, east}, std::pair{east, west}})
    for (const bool lead : {false, true}) {
      auto s = said; // 只说了一半：另一半和它一对
      s.blockExtras.erase(gone);
      s.blockExtras[kept].nbt = std::make_shared<const std::string>("x");
      s.blockExtras[kept].pairLead = lead;
      pairUnsaidChests(s);
      const auto &e = s.blockExtras.at(gone);
      CHECK(e.nbt && e.nbt->empty() && otherHalf(s, gone) == kept && otherHalf(s, kept) == gone && e.pairLead == !lead);
      CHECK(*s.blockExtras.at(kept).nbt == "x" && s.blockExtras.size() == 2);
    }
  // 随便摆的：和一格一格放过去、每放一个就照游戏的规矩连一次的一样；说了的不动，也不和它们连。
  unsigned seed = 11;
  const auto next = [&](unsigned n) { return seed = seed * 1103515245u + 12345u, (seed >> 16) % n; };
  int pairs = 0, alone = 0;
  for (int round = 0; round < 3000; round++) {
    McStructure s;
    s.size = {3 + int(next(4)), 1 + int(next(2)), 3 + int(next(4))};
    s.palette = {{"minecraft:air", {}}, {"minecraft:barrel", {}}};
    for (const char *kind : {"minecraft:chest", "minecraft:trapped_chest", "minecraft:copper_chest", "minecraft:waxed_copper_chest"})
      for (const char *front : {"north", "south", "west", "east"})
        s.palette.push_back({kind, {{"minecraft:cardinal_direction", std::string(front)}}});
    s.blocks.assign(std::size_t(s.size.x) * std::size_t(s.size.y) * std::size_t(s.size.z), 0);
    const unsigned kinds = 1 + next(4), fronts = 1 + next(4), full = 1 + next(4);
    for (auto &b : s.blocks) b = !next(full + 1) ? int(next(2)) : 2 + int(next(kinds) * 4 + next(fronts));
    std::set<std::size_t> told;
    for (std::size_t c = 0; c < s.blocks.size(); c++)
      if (s.blocks[c] > 1 && !next(5)) s.blockExtras[c].nbt = std::make_shared<const std::string>("x"), told.insert(c);
    std::map<std::size_t, std::size_t> with;
    std::set<std::size_t> stands;
    for (std::size_t c = 0; c < s.blocks.size(); c++) {
      const auto own = s.blocks[c] > 1 ? chestOf(s.palette[std::size_t(s.blocks[c])]) : Chest{};
      if (!own || told.count(c)) continue;
      const auto at = s.position(c);
      const auto row = chestRow(own.front);
      for (const int k : {1, -1}) {
        const int x = at[0] + row.x * k, z = at[2] + row.z * k;
        if (x < 0 || z < 0 || x >= s.size.x || z >= s.size.z) continue;
        const auto o = s.index(x, at[1], z);
        if (!stands.count(o) || with.count(o) || chestOf(s.palette[std::size_t(s.blocks[o])]) != own) continue;
        with[c] = o, with[o] = c;
        break;
      }
      stands.insert(c);
    }
    pairUnsaidChests(s);
    int wrong = 0;
    for (std::size_t c = 0; c < s.blocks.size(); c++) {
      const auto it = s.blockExtras.find(c);
      if ((s.blocks[c] > 1) != (it != s.blockExtras.end() && it->second.nbt)) wrong++;
      const auto o = otherHalf(s, c);
      const auto w = with.find(c);
      if (o.has_value() != (w != with.end()) || (o && *o != w->second)) wrong++;
      else if (o && (s.blockExtras.at(c).pairLead != (c < *o) || otherHalf(s, *o) != c)) wrong++; // 先放下的领头
      else if (s.blocks[c] > 1) (o ? pairs : alone)++;
    }
    CHECK(!wrong);
  }
  CHECK(pairs > 10000 && alone > 10000);
}

/** 打开看到的：两半合成 54 格，领头那半的在前；从哪一半看都一样。 */
void contents() {
  using Slots = std::vector<std::pair<int, std::string>>;
  const auto seen = [](const Opened &o) {
    Slots out;
    for (const auto &i : o.slots) out.emplace_back(i.slot, i.id);
    return out;
  };
  auto s = pairOfChests();
  const auto west = s.index(1, 0, 1), east = s.index(2, 0, 1);
  s.blockExtras[west].slots = {{0, "dirt", 3, ""}, {26, "stone", 1, ""}};
  s.blockExtras[east].slots = {{0, "sand", 5, ""}};
  s.blockExtras[east].pairLead = true;
  const Slots eastFirst{{0, "sand"}, {27, "dirt"}, {53, "stone"}}, westFirst{{0, "dirt"}, {26, "stone"}, {27, "sand"}};
  for (const auto cell : {west, east}) CHECK(openedAt(s, cell).both && seen(openedAt(s, cell)) == eastFirst);
  std::swap(s.blockExtras[west].pairLead, s.blockExtras[east].pairLead);
  for (const auto cell : {west, east}) CHECK(seen(openedAt(s, cell)) == westFirst);
  s.blockExtras[west].pairLead = false; // 都没说：坐标小的在前
  for (const auto cell : {west, east}) CHECK(seen(openedAt(s, cell)) == westFirst);

  std::vector<std::pair<std::string, int>> world(54);
  const auto file = openedAt(s, west);
  CHECK(!sameContents(world, file)); // 空的
  world[0] = {"dirt", 3}, world[26] = {"stone", 1}, world[27] = {"sand", 5};
  CHECK(sameContents(world, file));
  world[27].second = 4;
  CHECK(!sameContents(world, file));
  world[27].second = 5, world[1] = {"dirt", 1}; // 多了一格
  CHECK(!sameContents(world, file));
  world[1] = {};
  std::rotate(world.begin(), world.begin() + 27, world.end()); // 世界里是另一半先放下的
  CHECK(sameContents(world, file));
  world.resize(27); // 还没连上
  CHECK(!sameContents(world, file));

  s.blockExtras[west].pairDx = s.blockExtras[east].pairDx = 0; // 单个的
  const auto one = openedAt(s, west);
  CHECK(!one.both && (seen(one) == Slots{{0, "dirt"}, {26, "stone"}}));
  std::vector<std::pair<std::string, int>> small(27);
  small[0] = {"dirt", 3}, small[26] = {"stone", 1};
  CHECK(sameContents(small, one));
  small.resize(5);
  CHECK(!sameContents(small, one)); // 结构里有的格子世界里没有
  CHECK(openedAt(s, s.index(0, 0, 0)).slots.empty());
}

/** 轻松放置：(0 1)(2 3)(4 5) 三个大箱子一排，朝南，站着的格子写在 stands 里；点 at，手上拿着箱子。 */
easy::Decision tapAt(int at, const std::set<int> &stands, const std::function<void(easy::Query &)> &change = {}) {
  static const std::string kAir = "minecraft:air", kStone = "minecraft:stone", kChest = "minecraft:chest";
  static const StateMap kNone, kSouth{{"minecraft:cardinal_direction", std::string("south")}};
  const std::vector<BlockSpec> pal = {{kChest, kSouth}};
  easy::Query q;
  q.held = kChest;
  q.ray = {{at, 0, 0}};
  q.hitBlock = true, q.hit = {at, -1, 0}, q.hitFace = 1;
  q.half = [](const Vec3i &c) { return std::optional(Vec3i{c.x ^ 1, 0, 0}); };
  if (change) change(q);
  return easy::decide(
      q, pal, [](int x, int y, int z) { return y || z || x < 0 || x > 5 ? -1 : 0; },
      [&](int x, int y, int z) -> easy::WorldBlock {
        if (y == -1) return {&kStone, &kNone};
        if (!y && !z && stands.count(x)) return {&kChest, &kSouth};
        return {&kAir, &kNone};
      });
}

void taps() {
  using easy::Action, easy::Why;
  const auto put = [](const easy::Decision &d, int x) { return d.action == Action::Redirect && d.target == Vec3i{x, 0, 0}; };
  for (int i = 0; i < 6; i++) CHECK(put(tapAt(i, {}), i)); // 旁边什么都没有
  CHECK(put(tapAt(2, {0, 1}), 2));                         // 旁边那个连好了
  auto d = tapAt(2, {1});                                  // 旁边是半个：先放它的另一半
  CHECK((d.action == Action::Block && d.why == Why::WrongHalf && d.hasFirst && d.first == Vec3i{0, 0, 0}));
  CHECK(d.hint == "（0, 0, 0）" && d.item == "minecraft:chest");
  CHECK(put(tapAt(0, {1}), 0) && put(tapAt(3, {1}), 3)); // 隔一格的不碰
  d = tapAt(3, {4}); // 先看东边：4 还单着，3 会连上它
  CHECK((d.why == Why::WrongHalf && d.first == Vec3i{5, 0, 0}));
  d = tapAt(3, {1, 4}); // 5 放好以后 3 才放得了；3 的另一半 2 也要等 0
  CHECK((d.why == Why::WrongHalf && d.first == Vec3i{5, 0, 0}));
  // 自己点的、又关着「防止放错」：照点的放；没有人点的（扫放）还是等
  CHECK(put(tapAt(2, {1}, [](easy::Query &q) { q.protect = false; }), 2));
  CHECK(tapAt(2, {1}, [](easy::Query &q) { q.protect = false, q.untapped = true; }).why == Why::WrongHalf);
  // 刚放下、方向马上会改对的那半个也算站着
  static const std::string kChest = "minecraft:chest";
  static const StateMap kSouth{{"minecraft:cardinal_direction", std::string("south")}};
  CHECK(tapAt(2, {}, [](easy::Query &q) {
          q.turned = [](int x, int y, int z) { return x == 1 && !y && !z ? easy::WorldBlock{&kChest, &kSouth} : easy::WorldBlock{}; };
        }).why == Why::WrongHalf);
  // 投影里不连的（没有 half）：怎么放都一样，不等
  CHECK(put(tapAt(2, {1}, [](easy::Query &q) { q.half = nullptr; }), 2));
}

} // namespace

int testChests() {
  rows();
  kinds();
  halves();
  unsaid();
  contents();
  taps();
  return failures;
}
