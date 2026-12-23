#pragma once
// TechKi 假人在 1.26.71 里用到的地址（文件 VA）：tools/port_bot.py 打印的。每一项是什么见 bot/BotData.h。
// 游戏类没有 RTTI 名：用 --vt 给出几张虚表（见 docs/开发.md「游戏版本」）。

#include "bot/BotData.h"

namespace techki::bot {

inline constexpr Build kBuild_1_26_71 = {
    "1.26.71",
    "fe42af0577971740c92ff18cd32978ef4287d824",
    0x14468098,
    0xc5ca3b8, 0xc5ea578, 0xc5da8c4, 0xec87294, 0xecd6084, 0x13db6d08, 0xfc381a0, 0xf585d74, 0xec8828c, 0xec88910,
    0xec8810c, 0xec892b0, 0xec898dc, 0xec89e70, 0xec87fa0, 0xec8a32c, 0xec89b58, 0xec89d24, 0xec8a8d0, 0xec8aa74,
    0xec8a374, 0xed00a64,
    0x98, 0xa50, 0x10, 0x10, 0x30, 0x230, 0x240, 0xbfa, 22, nullptr,
};

}  // namespace techki::bot
