#pragma once
// TechKi 本体在 1.21.130 里用到的虚表槽位和地址（文件 VA）。每一项是什么见 src/game/GameData.h。
// 最早适配的版本：ItemStack 的有效标志、数量内联在各处；GameMode 的函数没有 hand 参数；潜行内联在 useItemOn 里；
// calculateMoveVector 编译成没有栈帧的样子。

#include "game/GameData.h"

namespace lamium::game {

inline constexpr GameData kGame_1_21_130 = {
    .name = "1.21.130",
    .server = {
        .sendInventory = 166, .sendSelected = 227,
        .setBlock = 30, .setExtraBlock = 31, .removeBlock = 32, .minHeight = 33, .maxHeight = 34, .getChunkXZ = 39,
        .lastDeathPos = 128, .lastDeathDim = 129, .hasDiedBefore = 130,
        .setArmor = 73, .handEquipment = 161, .allEquipment = 162, .sendArmor = 160,
        .isValid = -1, .validOff = 0x23, .itemOff = 8,
        .canDestroySpecial = 34, .maxDamage = 37, .destroySpeed = 89,
    },
    .blockData = {.tagLoad = 0xbb94484, .tagWrite = 0xbb94308, .actorLoad = 0xfa31900, .actorSave = 0xfa32538},
    .input = {.tick = 0x1020a4ec, .moveLeaf = true, .worldInput = 160, .useDelaySet = 382},
    .easy = {
        .levelOff = 0x1d0, .isClientSide = 0, .clientSlot = 310, .region = 0xe5bf094,
        .carried = 0, .carriedSlot = 79, .sneakInput = 0, .hitResultSlot = 327, .pos = 0x208, .noHand = true,
    },
    .soul = {
        .upfc = 0x7a0df94,
        .writers = {0x7a2dc20, 0x101a3aec, 0x101a95f4, 0x101ab240, 0x101b063c,
                    0x101b5fb8, 0x101df2f4, 0x101e2af8, 0},
        .inputTick = 0x92ec91c, .send = 0xbb7acd0, .clientUpdate = 0x922995c,
        .getMoveInput = 0, .clientEntitySlot = 32,
        .hideHud = 0xa64c718, .hideHand = 0xa64c79c, .visTick = 0xfeb0464, .sparsePush = 0x78fe3f8,
        .entityEvent = 0xa4ae34c,
        .gameModeVt = 0x117e70d8, .survivalVt = 0x117e7190,
        .gameModeSlots = {0xe9c32f8, 0xe9c3b5c, 0xe9c4214, 0xe9c4d9c, 0xe9c4db0, 0xe9c5500,
                          0xe9c79f8, 0xe9c833c, 0xe9c6160, 0xe9c2448, 0xe9c2cd8},
        .survivalSlots = {0xe9c8c00, 0xe9c8be0, 0xe9c4214, 0xe9c8e44, 0xe9c8e74, 0xe9c5500,
                          0xe9c8e98, 0xe9c8ecc, 0xe9c8eec, 0xe9c8bc0, 0xe9c8b9c},
    },
    .hovertextSlot = 55,
    .hostingFlag = 0xb8a,
    .villagePoi = 0x80,
    .observer = {.changed = 85, .moved = 63},
};

} // namespace lamium::game
