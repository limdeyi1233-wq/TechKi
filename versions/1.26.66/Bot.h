#pragma once
// TechKi 假人在 1.26.66 里用到的地址（文件 VA）：tools/port_bot.py 打印的。每一项是什么见 bot/BotData.h。

#include "bot/BotData.h"

namespace techki::bot {

inline constexpr Build kBuild_1_26_66 = {
    "1.26.66",
    "e96ddd68541814923c35460f8b99f27a66c51232",
    0x14320098,
    0xcbda854, 0xcbfb8e0, 0xcbec170, 0xf428c84, 0xf477070, 0x13c78548, 0x102039d4, 0xfd8344c, 0xf429c00, 0xf42a284,
    0xf429a84, 0xf42ac24, 0xf42b1e8, 0xf42b77c, 0xf429918, 0xf42bc38, 0xf42b464, 0xf42b630, 0xf42c1a0, 0xf42c344,
    0xf42bc44, 0xf4a1660,
    0x98, 0xa50, 0x10, 0x10, 0x30, 0x228, 0x238, 0xbe2, 22, nullptr,
};

}  // namespace techki::bot
