// 大箱子：箱子一放下，游戏就拿旁边还单着的、同种同朝向的箱子和它连成一个大箱子，蹲不蹲都一样（1.26.66 的
// ChestBlockActor::onPlace，七个版本相同）：朝南北的先看东边再看西边，朝东西的先看北边再看南边。所以一排大箱子从中间
// 放起会连错：B、C 先放下的话它们俩连成一个，A 和 D 就单着了。这里算要先放哪一格，才和投影里一样。
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>

#include "schematic/McStructure.h"
#include "schematic/Placement.h"

namespace lamium::schematic {

/** 会连成大箱子的箱子；种类和正面都一样的才连。 */
struct Chest {
  int kind = 0;   // 1 箱子，2 陷阱箱，3 铜箱子（氧化到哪一步、上没上蜡都连）；0 不是（末影箱也不是）
  int front = -1; // 正面朝哪：2 北，3 南，4 西，5 东
  explicit operator bool() const { return kind && front >= 0; }
  bool operator==(const Chest &) const = default;
};
int chestKind(std::string_view name);
Chest chestOf(std::string_view name, const StateMap &states);
inline Chest chestOf(const BlockSpec &b) { return chestOf(b.name, b.states); }

/** 朝 front 的箱子排成的一排：+1 那边（游戏先看的）是哪个方向。 */
Vec3i chestRow(int front);

/** 一排里的一格，对着某一种、某个朝向的箱子说。 */
struct ChestSpot {
  bool stands = false; // 世界里有这样的箱子
  bool asked = false;  // 投影要、现在还空着
  int half = 0;        // 投影里它和哪边那格连成大箱子：+1、-1；0：单个的，或者投影里不是这样的箱子
};
using ChestRow = std::function<ChestSpot(int)>; // 离要放的那格 k 格的那格

/** 现在放下 0 那格会连错（或者会让旁边的大箱子以后连不对）：先放哪一格；0：不用等，或者怎么放都一样。 */
int chestFirst(const ChestRow &row);
/** 只看这一格要不要等；要看的格子不超过 kChestSees 远。 */
bool chestWaits(const ChestRow &row);
inline constexpr int kChestSees = 3;

/** 投影里那一排，存下来的：half[k + kChestSees]、asked 的第 k + kChestSees 位，和 ChestSpot 里的一样。 */
struct PlannedRow {
  std::int8_t half[2 * kChestSees + 1]{};
  std::uint8_t asked = 0; // 投影要，世界里空没空着到时候再看
};

/** 投影里 cell（世界坐标）这半个大箱子，另一半在哪；单个的、文件没写的、另一半不在文件里的：空。 */
std::optional<Vec3i> otherHalf(const McStructure &st, const Placement &p, const Vec3i &cell);

} // namespace lamium::schematic
