// 方块和状态都对，只写在方块实体里的却不对：床和旗帜的颜色、潜影盒的开口、地上的头颅看哪边、音符盒的音高、花盆里种的、
// 箱子和哪边那个连成大箱子。游戏的方块表里看不出这些，要读世界里那格的方块实体（只有单人的服务端线程读得到）。
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "schematic/McStructure.h"

namespace lamium::schematic {

struct DataDiff {
  enum class What : std::uint8_t {
    None,
    Colour, // want、have：染料 0..15（Java 的次序）
    Turn,   // want、have：和 BlockSpec::turn 一样
    Pitch,  // want、have：0..24
    Plant,  // wantPlant、havePlant：方块名，空的是 ""
    Pair,   // want、have：和哪边的箱子连成大箱子，2 北 … 5 东，0 单个的
  };
  What what = What::None;
  int want = -1, have = -1;
  std::string wantPlant, havePlant;
  explicit operator bool() const { return what != What::None; }
  bool operator==(const DataDiff &) const = default;
};

/** 方块加上方块实体写的：颜色、朝向、花盆里种的，旧文件的头颅是哪一种。 */
BlockSpec withData(BlockSpec block, const BlockExtra &extra);

/**
 * 投影要的 want（转过的）有没有要读方块实体才核对得了的。file：结构在那一格的方块实体，没有就是 null：音高、「花盆是空的」、
 * 箱子连不连只有它知道。
 */
bool hasData(const BlockSpec &want, const BlockExtra *file);
/** 只看方块：没有的话哪一格都不用查。 */
bool mayHaveData(const BlockSpec &want);

/** 世界里方块和状态都对的那格，方块实体写的（have：withData 过的；world）和投影的一样不一样。箱子不在这里比；哪边没写就不比。 */
DataDiff dataDiff(const BlockSpec &want, const BlockExtra *file, const BlockSpec &have, const BlockExtra &world);

/** 错误列表里的一个词：「颜色不对」「开口不对」「没种」…… */
std::string dataWord(const BlockSpec &want, const DataDiff &d);
/** 错误列表里跟在后面的：「白床 → 红床」「潜影盒 朝上 → 朝北」，现在的和应该的。 */
std::string dataChange(const BlockSpec &want, const DataDiff &d, bool chinese);
/** 准星面板里的一句：哪里不对、怎么改。 */
std::string dataLine(const BlockSpec &want, const DataDiff &d, bool chinese);

/** BlockSpec::turn 说成话：潜影盒「朝北」，地上的头颅「朝东偏南」；没有的是 ""。 */
std::string turnWords(const BlockSpec &b);

} // namespace lamium::schematic
