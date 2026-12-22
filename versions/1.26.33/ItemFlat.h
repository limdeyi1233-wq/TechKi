#pragma once
// TechKi 平躺掉落物在 1.26.33 里用到的地址（文件 VA）：tools/port_itemflat.py 打印的。每一项是什么见 itemflat/ItemFlatData.h。

#include "itemflat/ItemFlatData.h"

namespace techki::itemflat {

inline constexpr Build kBuild_1_26_33 = {
    "1.26.33",
    "2e318db12824cadb2618754ab7c82fa96fb30659",
    0x149e0098,
    0xb031a40, 0x9bee9c4, {0xb030ce8, 0xb030d3c}, 0xbc685921, 0xbc685920, {kFmovS1, kFmovS0}, 0x440, 0x434,
    0x208, 0x390, 0, 0, 0xaf362a8, 0x200, 0x10, 0x100, 0xafc3848, 0x11304a48, 0x148c0ad0,
};

}  // namespace techki::itemflat
