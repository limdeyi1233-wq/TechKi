// 大箱子：箱子一放下，游戏就拿旁边还单着的、同种同朝向的箱子和它连成一个大箱子，蹲不蹲都一样（1.26.66 的
// ChestBlockActor::onPlace，七个版本相同）：朝南北的先看东边再看西边，朝东西的先看北边再看南边。所以一排大箱子从中间
// 放起会连错：B、C 先放下的话它们俩连成一个，A 和 D 就单着了。手放的（轻松放置、手放打印机）在这里算要先放哪一格，才和
// 投影里一样；单人世界里粘贴、撤销和直接放的打印机不看先后，见 ServerBridge.cpp 的 setChest。
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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
/** 同一种箱子，正面改朝 front。 */
BlockSpec chestFacing(BlockSpec b, int front);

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

/** 结构的 cell 这半个大箱子，另一半是结构的哪一格；单个的、文件没写的、另一半不在文件里的：空。 */
std::optional<std::size_t> otherHalf(const McStructure &st, std::size_t cell);
/** 一样，说的是投影里的：cell 和回答的都是世界坐标。 */
std::optional<Vec3i> otherHalf(const McStructure &st, const Placement &p, const Vec3i &cell);

/**
 * cell 是文件没说的箱子（没有方块实体），而旁边同样的箱子说了：说和它是一对的，就和那边一对；说是单个的、或者和别的
 * 一对，它就算单个的，不能去和它们连。空：文件说了，或者旁边的也都没说（放下去游戏怎么连就怎么连）。
 */
std::optional<BlockExtra> unsaidChest(const McStructure &st, std::size_t cell);

/** 旁边（dx、dz 一格）是哪个方向：2 北 … 5 东；都是 0：0。 */
int sideOf(int dx, int dz);
/** 投影里世界坐标 cell 那格的箱子该和哪边的连成大箱子（世界里的方向，和 sideOf 一样）；0：单个的；空：文件没说，或者另一半在文件外面。 */
std::optional<int> chestSide(const McStructure &st, const Placement &p, const Vec3i &cell);

/** 结构里 cell 那个容器打开看到的。大箱子是两半一起：先是 pairLead 那半的 27 格，再是另一半的，和游戏里的次序一样。 */
struct Opened {
  std::vector<ItemSlot> slots;
  bool both = false; // 大箱子，一共 54 格
};
Opened openedAt(const McStructure &st, std::size_t cell);
inline constexpr std::size_t kChestSlots = 27; // 半个大箱子的格数

/**
 * 世界里打开的容器（每格的物品和个数，空的是 ""）装得和结构里一样不一样。大箱子哪半个在前看谁先放下，手放的可能和
 * 结构里反着：两半各自装得对就算一样。
 */
bool sameContents(const std::vector<std::pair<std::string, int>> &world, const Opened &file);

} // namespace lamium::schematic
