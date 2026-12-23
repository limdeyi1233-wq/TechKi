#pragma once
// TechKi 本体在 1.26.33 里用到的虚表槽位和地址（文件 VA）。每一项是什么见 src/game/GameData.h。
// GameMode 的函数没有 hand 参数；潜行内联在 useItemOn 里；calculateMoveVector 编译成没有栈帧的样子。

#include "game/GameData.h"

namespace lamium::game {

inline constexpr GameData kGame_1_26_33 = {
    .name = "1.26.33",
    .server = {
        .sendInventory = 165, .sendSelected = 226,
        .setBlock = 31, .setExtraBlock = 32, .removeBlock = 33, .minHeight = 34, .maxHeight = 35, .getChunkXZ = 40,
        .lastDeathPos = 127, .lastDeathDim = 128, .hasDiedBefore = 129,
        .setArmor = 72, .handEquipment = 160, .allEquipment = 161, .sendArmor = 159,
        .isValid = -1, .validOff = 0x23, .itemOff = 8,
        .canDestroySpecial = 34, .maxDamage = 37, .destroySpeed = 89,
    },
    .blockData = {.tagLoad = 0x12496590, .tagWrite = 0x12496414, .actorLoad = 0x11c8e078, .actorSave = 0x11c8e198},
    .input = {.tick = 0x12b220f0, .moveLeaf = true, .worldInput = 159, .useDelaySet = 380},
    .easy = {
        .levelOff = 0x1d0, .isClientSide = 0, .clientSlot = 316, .region = 0x1058a844,
        .carried = 0, .carriedSlot = 78, .sneakInput = 0, .hitResultSlot = 334, .pos = 0x208, .noHand = true,
    },
    .soul = {
        .upfc = 0x8718668,
        .writers = {0x873cb1c, 0x12ac81e8, 0x12acdc9c, 0x12acf820, 0x12ad4d94,
                    0x12adaea0, 0x12af7bf4, 0x12afb5bc, 0},
        .inputTick = 0x9ea3960, .send = 0xd5f02d8, .clientUpdate = 0x9d6cb54,
        .getMoveInput = 0, .clientEntitySlot = 32,
        .hideHud = 0xb604a4c, .hideHand = 0xb604ad0, .visTick = 0x12a964f8, .sparsePush = 0x85662e8,
        .entityEvent = 0xb3f1030,
        .gameModeVt = 0x14459888, .survivalVt = 0x14459940,
        .gameModeSlots = {0x10a097e4, 0x10a0a124, 0x10a0a5dc, 0x10a0b0cc, 0x10a0b0e0, 0x10a0b840,
                          0x10a0dacc, 0x10a0e410, 0x10a0c4a0, 0x10a08758, 0x10a091b8},
        .survivalSlots = {0x10a0f598, 0x10a0f578, 0x10a0a5dc, 0x10a0f7dc, 0x10a0f80c, 0x10a0b840,
                          0x10a0f830, 0x10a0f864, 0x10a0f884, 0x10a0f558, 0x10a0f530},
    },
    .hovertextSlot = 55,
    .hostingFlag = 0xbc2,
    .villagePoi = 0x80,
    .observer = {.changed = 81, .moved = 61},
};

} // namespace lamium::game
