#pragma once
// TechKi 平躺掉落物在 1.26.21 里用到的地址（文件 VA）：tools/port_itemflat.py 打印的。每一项是什么见 itemflat/ItemFlatData.h。

#include "itemflat/ItemFlatData.h"

namespace techki::itemflat {

inline constexpr Build kBuild_1_26_21 = {
    "1.26.21",
    "f63cd9d5270c274bb9422f050a3677ccdeb8b8b5",
    0x13dfc098,
    0xabbfe94, 0x979779c, {0xabbf13c, 0xabbf190}, 0xbc685921, 0xbc685920, {kFmovS1, kFmovS0}, 0x440, 0x434,
    0x208, 0x390, 0, 0, 0xaab32bc, 0x258, 0x10, 0x100, 0xab3fbf4, 0x10b0710c, 0x13ce7428,
};

}  // namespace techki::itemflat
