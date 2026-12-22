#pragma once
// TechKi 平躺掉落物在 1.26.52 里用到的地址（文件 VA）：tools/port_itemflat.py 打印的。每一项是什么见 itemflat/ItemFlatData.h。

#include "itemflat/ItemFlatData.h"

namespace techki::itemflat {

inline constexpr Build kBuild_1_26_52 = {
    "1.26.52",
    "56de9eed077631e03a31f4f58eb2f0e00071d335",
    0x135f4098,
    0xa71214c, 0x8cbf8e0, {0xa711668, 0xa71169c}, 0x94f6c5a7, 0x94f6c59a, {kFmovS0, kFmovS0}, 0x440, 0x434,
    0x208, 0x390, 0xffa4814, 0xff7ff3c, 0xa65fb0c, 0, 0x10, 0x100, 0xa6c8364, 0xff87240, 0x134c07f0,
};

}  // namespace techki::itemflat
