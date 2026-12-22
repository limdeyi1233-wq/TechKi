#pragma once
// TechKi 平躺掉落物在 1.21.130 里用到的地址（文件 VA）：tools/port_itemflat.py 打印的。每一项是什么见 itemflat/ItemFlatData.h。

#include "itemflat/ItemFlatData.h"

namespace techki::itemflat {

inline constexpr Build kBuild_1_21_130 = {
    "1.21.130",
    "a1d9a1bc8bbbef3a96cb9f28fb050ebc2e137433",
    0x11cd4098,
    0xa0e4e88, 0x8f62540, {0xa0e4130, 0xa0e4184}, 0xbc685921, 0xbc685920, {kFmovS1, kFmovS0}, 0x440, 0x434,
    0x208, 0x390, 0, 0, 0xa02a800, 0x288, 0x10, 0x100, 0xa0b5f64, 0xf144f0c, 0x11bc4420,
};

}  // namespace techki::itemflat
