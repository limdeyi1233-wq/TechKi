#pragma once
// TechKi 平躺掉落物在 1.26.71 里用到的地址（文件 VA）：tools/port_itemflat.py 打印的。每一项是什么见 itemflat/ItemFlatData.h。

#include "itemflat/ItemFlatData.h"

namespace techki::itemflat {

inline constexpr Build kBuild_1_26_71 = {
    "1.26.71",
    "fe42af0577971740c92ff18cd32978ef4287d824",
    0x14468098,
    0xa094c40, 0x7dda170, {0xa094f58, 0xa094f8c}, 0x94e5b3ce, 0x94e5b3c1, {kFmovS0, kFmovS0}, 0x470, 0x464,
    0x230, 0x3c0, 0x10011cbc, 0xffedba0, 0x9ffecbc, 0, 0x10, 0, 0xa0695c0, 0xfff3324, 0x14313a78,
};

}  // namespace techki::itemflat
