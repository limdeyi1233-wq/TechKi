#pragma once
// TechKi 假人在 1.26.45 里用到的地址（文件 VA）：tools/port_bot.py 打印的。每一项是什么见 bot/BotData.h。

#include "bot/BotData.h"

namespace techki::bot {

inline constexpr Build kBuild_1_26_45 = {
    "1.26.45",
    "868e275cb295e9a275bb29d2258edc2f7dc48761",
    0x1281c098,
    0xc1c0fb8, 0xc1e3b84, 0xc1d27fc, 0xe582434, 0xe588654, 0x121dcf68, 0xf0c73f0, 0xec79c90, 0xe583290, 0xe583914,
    0xe5842b4, 0xe58436c, 0xe5849f4, 0xe584edc, 0xe58315c, 0xe58538c, 0xe584be4, 0xe584da8, 0xe5858f4, 0xe585a9c,
    0xe585398, 0xe5758b4,
    0x90, 0xa50, 0x10, 0x10, 0x30, 0x208, 0x218, 0xbc2, 22, nullptr,
};

}  // namespace techki::bot
