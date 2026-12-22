#pragma once
// TechKi 平躺掉落物在 1.26.45 里用到的地址（文件 VA）：tools/port_itemflat.py 打印的。每一项是什么见 itemflat/ItemFlatData.h。

#include "itemflat/ItemFlatData.h"

namespace techki::itemflat {

inline constexpr Build kBuild_1_26_45 = {
    "1.26.45",
    "868e275cb295e9a275bb29d2258edc2f7dc48761",
    0x1281c098,
    0xa29f708, 0x88de3a0, {0xa29ec24, 0xa29ec58}, 0x95e0fec7, 0x95e0feba, {kFmovS0, kFmovS0}, 0x440, 0x434,
    0x208, 0x390, 0, 0xf63929c, 0xa2189dc, 0, 0x10, 0x100, 0xa280e68, 0xf63be90, 0x126f2328,
};

}  // namespace techki::itemflat
