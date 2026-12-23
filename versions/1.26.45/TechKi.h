#pragma once
// TechKi 本体在 1.26.45 里用到的虚表槽位和地址（文件 VA）。每一项是什么见 src/game/GameData.h。
// GameMode 的函数没有 hand 参数。

#include "game/GameData.h"

namespace lamium::game {

inline constexpr GameData kGame_1_26_45 = {
    .name = "1.26.45",
    .server = {
        .sendInventory = 165, .sendSelected = 226,
        .setBlock = 31, .setExtraBlock = 32, .removeBlock = 33, .minHeight = 34, .maxHeight = 35, .getChunkXZ = 40,
        .lastDeathPos = 127, .lastDeathDim = 128, .hasDiedBefore = 129,
        .setArmor = 72, .handEquipment = 160, .allEquipment = 161, .sendArmor = 159,
        .isValid = -1, .validOff = 0x23, .itemOff = 8,
        .canDestroySpecial = 34, .maxDamage = 37, .destroySpeed = 89,
    },
    .blockData = {.tagLoad = 0, .tagWrite = 0, .actorLoad = 0xfdb15b4, .actorSave = 0xfdb161c},
    .input = {.tick = 0x109f2a94, .moveLeaf = false, .worldInput = 157, .useDelaySet = 378},
    .easy = {
        .levelOff = 0x1d0, .isClientSide = 0, .clientSlot = 318, .region = 0xec844cc,
        .carried = 0, .carriedSlot = 78, .sneakInput = 0xf08d60c, .hitResultSlot = 336, .pos = 0x208,
        .noHand = true,
    },
    .soul = {
        .upfc = 0x82feebc,
        .writers = {0x831ab14, 0x1099e49c, 0x109a2be4, 0x109a450c, 0x109a8d88,
                    0x109ada0c, 0x109c8e68, 0x109cc278, 0},
        .inputTick = 0x94c1d78, .send = 0xc2e26fc, .clientUpdate = 0x943ec54,
        .getMoveInput = 0x9c01d68, .clientEntitySlot = 32,
        .hideHud = 0xa79c974, .hideHand = 0xa79c9cc, .visTick = 0x109732c8, .sparsePush = 0x81ba8b0,
        .entityEvent = 0xa64b34c,
        .gameModeVt = 0x1226edb0, .survivalVt = 0x1226eee0,
        .gameModeSlots = {0xef72684, 0xef72c18, 0xef72f9c, 0xef739c8, 0xef739dc, 0xef7401c,
                          0xef7590c, 0xef75f40, 0xef749a8, 0xef71b7c, 0xef721d8},
        .survivalSlots = {0xef76cc8, 0xef76ca8, 0xef72f9c, 0xef76e70, 0xef76ea0, 0xef7401c,
                          0xef76ec4, 0xef76ef8, 0xef76f18, 0xef76c88, 0xef76c60},
    },
    .hovertextSlot = 55,
    .hostingFlag = 0xbc2,
    .villagePoi = 0x80,
    .observer = {.changed = 74, .moved = 54},
};

} // namespace lamium::game
