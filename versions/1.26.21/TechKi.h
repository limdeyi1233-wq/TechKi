#pragma once
// TechKi 本体在 1.26.21 里用到的虚表槽位和地址（文件 VA）。每一项是什么见 src/game/GameData.h。
// GameMode 的函数没有 hand 参数；潜行内联在 useItemOn 里；calculateMoveVector 编译成没有栈帧的样子。

#include "game/GameData.h"

namespace lamium::game {

inline constexpr GameData kGame_1_26_21 = {
    .name = "1.26.21",
    .server = {
        .sendInventory = 165, .sendSelected = 226,
        .setBlock = 30, .setExtraBlock = 31, .removeBlock = 32, .minHeight = 33, .maxHeight = 34, .getChunkXZ = 39,
        .lastDeathPos = 127, .lastDeathDim = 128, .hasDiedBefore = 129,
        .setArmor = 72, .handEquipment = 160, .allEquipment = 161, .sendArmor = 159,
        .isValid = -1, .validOff = 0x23, .itemOff = 8,
        .canDestroySpecial = 34, .maxDamage = 37, .destroySpeed = 89,
    },
    .blockData = {.tagLoad = 0x11ac6894, .tagWrite = 0x11ac6718, .actorLoad = 0x114a4840, .actorSave = 0x114a5478},
    .input = {.tick = 0x120fe1fc, .moveLeaf = true, .worldInput = 159, .useDelaySet = 381},
    .easy = {
        .levelOff = 0x1d0, .isClientSide = 0, .clientSlot = 316, .region = 0xfe21aa4,
        .carried = 0, .carriedSlot = 78, .sneakInput = 0, .hitResultSlot = 334, .pos = 0x208, .noHand = true,
    },
    .soul = {
        .upfc = 0x82e8adc,
        .writers = {0x830cf6c, 0x120a378c, 0x120a9240, 0x120aadc4, 0x120b039c,
                    0x120b65d4, 0x120d264c, 0x120d6078, 0},
        .inputTick = 0x9a28dd4, .send = 0xd00efd0, .clientUpdate = 0x998ce80,
        .getMoveInput = 0, .clientEntitySlot = 32,
        .hideHud = 0xb183ffc, .hideHand = 0xb184080, .visTick = 0x120713f4, .sparsePush = 0x81ac3ec,
        .entityEvent = 0xafaa3b0,
        .gameModeVt = 0x138c35d8, .survivalVt = 0x138c3690,
        .gameModeSlots = {0x102b28bc, 0x102b31fc, 0x102b3800, 0x102b42f0, 0x102b4304, 0x102b4a8c,
                          0x102b6e68, 0x102b77ac, 0x102b56ec, 0x102b183c, 0x102b229c},
        .survivalSlots = {0x102b8930, 0x102b8910, 0x102b3800, 0x102b8b74, 0x102b8ba4, 0x102b4a8c,
                          0x102b8bc8, 0x102b8bfc, 0x102b8c1c, 0x102b88f0, 0x102b88cc},
    },
    .hovertextSlot = 55,
    .hostingFlag = 0xbc2,
    .villagePoi = 0x80,
    .observer = {.changed = 82, .moved = 62},
};

} // namespace lamium::game
