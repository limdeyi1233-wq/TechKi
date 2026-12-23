#pragma once
// TechKi 假人在 1.26.52 里用到的地址（文件 VA）：tools/port_bot.py 打印的。每一项是什么见 bot/BotData.h。

#include "bot/BotData.h"

namespace techki::bot {

inline constexpr Build kBuild_1_26_52 = {
    "1.26.52",
    "56de9eed077631e03a31f4f58eb2f0e00071d335",
    0x135f4098,
    0xc55e4c4, 0xc58198c, 0xc57061c, 0xec51630, 0xec5d758, 0x12f66780, 0xf9f87e8, 0xf560678, 0xec526c8, 0xec52d4c,
    0xec5254c, 0xec536ec, 0xec53d80, 0xec54284, 0xec523e0, 0xec54738, 0xec53f78, 0xec5413c, 0xec54ca0, 0xec54e44,
    0xec54744, 0xec44ba0,
    0x98, 0xa50, 0x10, 0x10, 0x30, 0x208, 0x218, 0xbc2, 22, nullptr,
};

}  // namespace techki::bot
