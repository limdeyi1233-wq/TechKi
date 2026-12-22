#pragma once
// TechKi 平躺掉落物在 1.26.66 里用到的地址（文件 VA）：tools/port_itemflat.py 打印的。每一项是什么见 itemflat/ItemFlatData.h。

#include "itemflat/ItemFlatData.h"

namespace techki::itemflat {

inline constexpr Build kBuild_1_26_66 = {
    "1.26.66",
    "e96ddd68541814923c35460f8b99f27a66c51232",
    0x14320098,
    0xab71ed8, 0x9096b58, {0xab721ac, 0xab721e0}, 0x94f2f946, 0x94f2f939, {kFmovS0, kFmovS0}, 0x458, 0x44c,
    0x228, 0x3a8, 0x10777f6c, 0x1076eb10, 0xab04c88, 0, 0x10, 0x100, 0xaab453c, 0x10771888, 0x141eb220,
};

}  // namespace techki::itemflat
