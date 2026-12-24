#pragma once
// 村庄显示：数据、从内存读村庄（带检查，电脑上能用假内存测）、村庄中心、铁傀儡生成区、生成条件。
//
// 内存布局先按 1.26.66 逆向（推导见 docs/开发.md「村庄」），再对着每个适配过的版本的代码核对过：只有 POIInstance 里
// 位置那一段会挪（GameData::villagePoi），别的都一样。读的时候不核对游戏版本，只检查数据像不像：
// 哈希表顺着链表数出来的个数要等于它记的个数、vector 的三个指针要排好、村庄范围要合理、
// 认领表第 t 格（和第 t 个没人认领的列表）里 POI 的类型要是 t。读法由 Mem 决定（游戏里是 ReadableMap：
// 地址不在内存表里就不读），偏移不对也不会崩，只会读不出来。
//
// 基岩版：村庄中心是村庄范围（包住所有 POI 的盒子）的中心；铁傀儡在中心周围 17×13×17 的格子里生成
// （水平 ±8，上下 ±6）。生成条件见 golemNeeds，是从游戏自己的代码里读出来的（docs/开发.md「村庄」）。

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace lamium::game::village {

struct VillagePoi {
  int x = 0, y = 0, z = 0;
  int type = 0;         // 0 床，1 聚集点（钟），2 工作方块
  bool claimed = false; // 有村民认领
  int owners = 0, capacity = 0;
};
struct VillageDweller {
  std::int64_t id = 0;
  bool hasPos = false; // 村庄记下的位置（村民走动时游戏隔一会儿更新）
  int x = 0, y = 0, z = 0;
  std::array<int, 3> poi{-1, -1, -1}; // 床、钟、工作方块在 pois 里的序号，-1 没有
};
struct VillageData {
  float bounds[6]{}; // X0 Y0 Z0 X1 Y1 Z1
  std::vector<VillagePoi> pois;
  std::vector<VillageDweller> villagers; // 住户表里的，加上认领了东西、不在表里的
  int residents = 0; // 住户表里的村民：游戏算铁傀儡条件时数的是它
  int beds = 0;      // 已认领的加上这个村庄没人认领的
  int golems = 0, cats = 0, raiders = 0;
  int worked = -1; // 最近一天（24000 刻）里上过班的村民；-1 没读到
};
struct VillageScan {
  std::string error;      // 空 = 读到了
  bool confirmed = false; // 适配过的版本；别的版本只是数据检查通过
  int skipped = 0;        // 数据不像、没显示的村庄
  std::vector<VillageData> villages;
};

/** 像不像对象指针：8 字节对齐，不是很小的数（安卓的堆指针最高字节带标记，先去掉）。 */
inline bool heapObject(std::uintptr_t p) { return (p & 0x00FFFFFFFFFFFFFFull) >= 0x10000 && (p & 7) == 0; }

inline bool sanePos(int x, int y, int z) {
  return std::abs(x) < 30'000'000 && std::abs(z) < 30'000'000 && y > -2048 && y < 2048;
}

/** 带检查的读。Mem 要有 template <class T> std::optional<T> read(std::uintptr_t) const。 */
template <class Mem> struct Reader {
  const Mem &mem;
  bool readFail = false;  // 有地址读不到（内存表旧了，或者偏移不对）
  bool checkFail = false; // 读到的数据不像（偏移不对）
  explicit Reader(const Mem &m) : mem(m) {}

  [[nodiscard]] bool failed() const { return readFail || checkFail; }
  void check(bool ok) {
    if (!ok) checkFail = true;
  }
  template <class T> T get(std::uintptr_t a) {
    const std::optional<T> v = mem.template read<T>(a);
    if (!v) readFail = true;
    return v ? *v : T{};
  }
  std::uintptr_t ptr(std::uintptr_t a) { return get<std::uintptr_t>(a); }
  std::int32_t i32(std::uintptr_t a) { return get<std::int32_t>(a); }

  /**
   * libc++ unordered_map 的节点，最多 limit 个。布局：桶、桶数、第一个节点、个数、max_load_factor（float）。
   * 顺着链表正好数到记的个数、并且在那里结束才算像。
   */
  std::vector<std::uintptr_t> nodes(std::uintptr_t m, std::size_t limit) {
    const auto buckets = ptr(m), count = ptr(m + 8), first = ptr(m + 0x10), size = ptr(m + 0x18);
    const auto maxLoad = get<float>(m + 0x20);
    if (failed()) return {};
    check(maxLoad > 0.1f && maxLoad < 100.0f && size <= limit && (size == 0) == (first == 0) &&
          (size == 0 || (heapObject(buckets) && count > 0 && count < (std::uintptr_t(1) << 26))));
    std::vector<std::uintptr_t> out;
    auto node = first;
    for (std::uintptr_t i = 0; i < size && !failed(); i++) {
      check(heapObject(node));
      if (failed()) break;
      out.push_back(node);
      node = ptr(node);
    }
    check(node == 0);
    if (failed()) out.clear();
    return out;
  }

  /** vector（开头、结尾、容量），一个元素 16 字节（weak_ptr，或者 {村民 ID, 时间}）：每个元素的地址。 */
  std::vector<std::uintptr_t> vector16(std::uintptr_t v, std::size_t limit) {
    const auto b = ptr(v), e = ptr(v + 8), cap = ptr(v + 0x10);
    if (failed() || (b == 0 && e == 0 && cap == 0)) return {};
    check(heapObject(b) && b <= e && e <= cap && (e - b) % 16 == 0 && (cap - b) % 16 == 0 && (e - b) / 16 <= limit);
    std::vector<std::uintptr_t> out;
    if (!failed())
      for (auto p = b; p < e; p += 16) out.push_back(p);
    return out;
  }

  /** weak_ptr（对象，控制块）：对象还活着就返回它，空的或已经没了返回 0。 */
  std::uintptr_t live(std::uintptr_t wp) {
    const auto obj = ptr(wp), ctrl = ptr(wp + 8);
    if (failed() || (obj == 0 && ctrl == 0)) return 0;
    check(heapObject(obj) && heapObject(ctrl));
    if (failed()) return 0;
    const auto owners = static_cast<std::intptr_t>(ptr(ctrl + 8)); // libc++ 的共享计数减一：-1 = 没人持有了
    return !failed() && owners >= 0 ? obj : 0;
  }
};

/**
 * 一个村庄（v = Village*）：POI、村民和他们认领的 POI、住户数。r.checkFail 说明数据不像。
 *   Village +0x18/+0x30/+0x48 三种 POI 没人认领的 vector<weak_ptr<POIInstance>>（按类型：床、聚集点、工作方块）；
 *           +0x60 认领表 unordered_map<ActorUniqueID, array<weak_ptr<POIInstance>, 3>>，节点 +0x10 村民 ID，+0x18 起三格；
 *           +0x88 四个住户表（村民、铁傀儡、袭击者、猫，各 0x28），节点 +0x10 ID，+0x20 三个 int 位置；
 *           +0x128 六个 float 村庄范围；+0x160 现在的刻；+0x1f0 vector<{村民 ID, 他最近一次上班的刻}>。
 *   POIInstance +poiOff 三个 int 位置，往后 +0x10 认领数，+0x18 容量，+0x2c 类型（poiOff：1.26.66 及更早 0x80，1.26.71 0x98）。
 */
template <class Mem> VillageData readVillage(Reader<Mem> &r, std::uintptr_t v, std::size_t poiOff) {
  constexpr std::size_t kMax = 4096;
  VillageData d;
  for (int i = 0; i < 6; i++) d.bounds[i] = r.template get<float>(v + 0x128 + 4 * std::uintptr_t(i));
  if (r.failed()) return d;
  bool ok = true;
  for (int i = 0; i < 3; i++)
    ok = ok && std::isfinite(d.bounds[i]) && std::isfinite(d.bounds[i + 3]) && d.bounds[i] <= d.bounds[i + 3] &&
         d.bounds[i + 3] - d.bounds[i] <= 4096.0f;
  r.check(ok && std::abs(d.bounds[0]) < 3e7f && std::abs(d.bounds[2]) < 3e7f && d.bounds[1] > -2048.0f &&
          d.bounds[4] < 2048.0f);
  if (r.failed()) return d;

  std::unordered_map<std::uintptr_t, int> poiIndex; // POIInstance* -> pois 里的序号
  // 认领表的第 t 格、第 t 个没人认领的列表里，POI 的类型一定是 t（游戏按类型放）
  auto addPoi = [&](std::uintptr_t poi, int t, bool claimed) -> int {
    if (auto it = poiIndex.find(poi); it != poiIndex.end()) return it->second;
    VillagePoi p;
    const auto at = poi + poiOff;
    p.x = r.i32(at);
    p.y = r.i32(at + 4);
    p.z = r.i32(at + 8);
    p.owners = int(std::min<std::uintptr_t>(r.ptr(at + 0x10), 1u << 30));
    p.capacity = int(std::min<std::uintptr_t>(r.ptr(at + 0x18), 1u << 30));
    p.type = r.i32(at + 0x2c);
    p.claimed = claimed;
    r.check(p.type == t && sanePos(p.x, p.y, p.z));
    if (r.failed()) return -1;
    poiIndex[poi] = int(d.pois.size());
    d.pois.push_back(p);
    return int(d.pois.size()) - 1;
  };

  // 住户：村民（ID、位置）、铁傀儡、袭击者、猫（个数）
  std::unordered_map<std::int64_t, std::size_t> byId;
  for (int role = 0; role < 4; role++) {
    const auto list = r.nodes(v + 0x88 + std::uintptr_t(role) * 0x28, kMax);
    if (r.failed()) return d;
    if (role == 0) d.residents = int(list.size());
    if (role == 1) d.golems = int(list.size());
    if (role == 2) d.raiders = int(list.size());
    if (role == 3) d.cats = int(list.size());
    if (role != 0) continue;
    for (const auto node : list) {
      VillageDweller w;
      w.id = static_cast<std::int64_t>(r.ptr(node + 0x10));
      w.x = r.i32(node + 0x20);
      w.y = r.i32(node + 0x24);
      w.z = r.i32(node + 0x28);
      if (r.failed()) return d;
      w.hasPos = sanePos(w.x, w.y, w.z) && !(w.x == 0 && w.y == 0 && w.z == 0);
      byId[w.id] = d.villagers.size();
      d.villagers.push_back(w);
    }
  }

  // 认领表：村民 ID -> 床、钟、工作方块
  for (const auto node : r.nodes(v + 0x60, kMax)) {
    const auto id = static_cast<std::int64_t>(r.ptr(node + 0x10));
    std::array<int, 3> got{-1, -1, -1};
    for (int t = 0; t < 3 && !r.failed(); t++)
      if (const auto poi = r.live(node + 0x18 + std::uintptr_t(t) * 0x10)) got[std::size_t(t)] = addPoi(poi, t, true);
    if (r.failed()) return d;
    auto it = byId.find(id);
    if (it == byId.end()) { // 认领了东西、但不在住户表里的村民
      VillageDweller w;
      w.id = id;
      it = byId.emplace(id, d.villagers.size()).first;
      d.villagers.push_back(w);
    }
    d.villagers[it->second].poi = got;
  }
  if (r.failed()) return d;

  // 这个村庄没人认领的 POI
  for (int t = 0; t < 3; t++)
    for (const auto e : r.vector16(v + 0x18 + std::uintptr_t(t) * 0x18, kMax)) {
      if (const auto poi = r.live(e)) addPoi(poi, t, false);
      if (r.failed()) return d;
    }
  if (r.failed()) return d;
  d.beds = int(std::count_if(d.pois.begin(), d.pois.end(), [](const VillagePoi &p) { return p.type == 0; }));

  // 最近一天里上过班的，只给刷铁傀儡的条件用：读不到不影响别的
  Reader<Mem> w(r.mem);
  const auto now = static_cast<std::int64_t>(w.ptr(v + 0x160));
  int worked = 0;
  for (const auto e : w.vector16(v + 0x1f0, kMax)) worked += static_cast<std::int64_t>(w.ptr(e + 8)) > now - 24000;
  if (!w.failed()) d.worked = worked;
  return d;
}

struct CellBox { // 格子，两端都包含
  int x0 = 0, y0 = 0, z0 = 0, x1 = 0, y1 = 0, z1 = 0;
};

/** 村庄范围（游戏里是浮点 AABB：X0 Y0 Z0 X1 Y1 Z1）的中心格子。 */
inline std::array<int, 3> centerOf(const float b[6]) {
  return {int(std::floor((double(b[0]) + b[3]) / 2)), int(std::floor((double(b[1]) + b[4]) / 2)),
          int(std::floor((double(b[2]) + b[5]) / 2))};
}

/** 铁傀儡能生成的格子：中心水平 ±8、上下 ±6。 */
inline CellBox golemZone(const std::array<int, 3> &c) {
  return {c[0] - 8, c[1] - 6, c[2] - 8, c[0] + 8, c[1] + 6, c[2] + 8};
}

/** 刷铁傀儡的条件，两行：现在有多少、要多少；够不够。 */
struct GolemNeeds {
  bool ok = false;
  std::string counts, verdict;
};

/**
 * 游戏（1.26.66 的 0xf997e…，七个版本一样）：床不少于 20 张、也不少于村民数；最近一天里上过班的不少于村民数的四分之三；
 * 铁傀儡少于村民数的十分之一（所以至少要 10 个村民）。都够了，每刻有 1/700 的机会试一次。
 */
inline GolemNeeds golemNeeds(const VillageData &d) {
  constexpr int kPerGolem = 10, kBeds = 20;
  const int n = d.residents, beds = std::max(kBeds, n), work = (n * 3 + 3) / 4;
  const auto of = [](const char *what, int have, int need) {
    return std::string(what) + " " + std::to_string(have) + "/" + std::to_string(need);
  };
  GolemNeeds r;
  r.counts = of("村民", n, kPerGolem) + "  " + of("床", d.beds, beds);
  if (d.worked >= 0 && n > 0) r.counts += "  " + of("上过班", d.worked, work);
  std::string lack;
  const auto lacks = [&](const std::string &s) { lack += (lack.empty() ? "" : "、") + s; };
  if (n < kPerGolem) lacks("还差 " + std::to_string(kPerGolem - n) + " 个村民");
  if (d.beds < beds) lacks("还差 " + std::to_string(beds - d.beds) + " 张床");
  if (d.worked >= 0 && d.worked < work) lacks("还差 " + std::to_string(work - d.worked) + " 个村民去上班");
  if (!lack.empty()) r.verdict = "不刷铁傀儡：" + lack;
  else if (d.golems >= n / kPerGolem) r.verdict = "铁傀儡够了，不再刷（10 个村民一个）";
  else r.ok = true, r.verdict = "能刷铁傀儡";
  return r;
}

/** POI 类型（游戏的 POIType）的中文名。 */
inline const char *poiName(int type) {
  switch (type) {
  case 0: return "床";
  case 1: return "钟";
  case 2: return "工作方块";
  default: return "POI";
  }
}

} // namespace lamium::game::village
