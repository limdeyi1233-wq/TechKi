#pragma once
// TechKi 本体在 1.26.52 里用到的虚表槽位和地址（文件 VA）。每一项是什么见 src/game/GameData.h。

#include "game/GameData.h"

namespace lamium::game {

inline constexpr GameData kGame_1_26_52 = {
    .name = "1.26.52",
    .server = {
        .sendInventory = 164, .sendSelected = 226,
        .setBlock = 31, .setExtraBlock = 32, .removeBlock = 33, .minHeight = 34, .maxHeight = 35, .getChunkXZ = 40,
        .lastDeathPos = 126, .lastDeathDim = 127, .hasDiedBefore = 128,
        .setArmor = 72, .handEquipment = 159, .allEquipment = 160, .sendArmor = 158,
        .isValid = -1, .validOff = 0x23, .itemOff = 8,
        .canDestroySpecial = 34, .maxDamage = 37, .destroySpeed = 89,
    },
    .blockData = {.tagLoad = 0, .tagWrite = 0, .actorLoad = 0, .actorSave = 0},
    .input = {.tick = 0x1151354c, .moveLeaf = false, .worldInput = 158, .useDelaySet = 379},
    .easy = {
        .levelOff = 0x1d0, .isClientSide = 0xf56af74, .clientSlot = 0, .region = 0xf560600,
        .carried = 0xf57a04c, .carriedSlot = 0, .sneakInput = 0xf9bd8b8, .hitResultSlot = 336, .pos = 0x208,
        .noHand = false,
    },
    .soul = {
        .upfc = 0x86b28e4,
        .writers = {0x86ce6cc, 0x114bde94, 0x114c25ec, 0x114c3f18, 0x114c878c,
                    0x114cd410, 0x114e8d7c, 0x114ec18c, 0},
        .inputTick = 0x988d230, .send = 0xc68fad4, .clientUpdate = 0x98036a4,
        .getMoveInput = 0xa015424, .clientEntitySlot = 32,
        .hideHud = 0xac09858, .hideHand = 0xac098b0, .visTick = 0x11492ff0, .sparsePush = 0x856b834,
        .entityEvent = 0xaad1bac,
        .gameModeVt = 0x13016d98, .survivalVt = 0x13016ec8,
        .gameModeSlots = {0xf89fe18, 0xf8a03ac, 0xf8a073c, 0xf8a1168, 0xf8a117c, 0xf8a16ec,
                          0xf8a2eb0, 0xf8a33ec, 0xf8a2084, 0xf89f57c, 0xf89fa74},
        .survivalSlots = {0xf8a4048, 0xf8a4028, 0xf8a073c, 0xf8a41f0, 0xf8a4220, 0xf8a16ec,
                          0xf8a4244, 0xf8a4278, 0xf8a4298, 0xf8a4008, 0xf8a3fe0},
    },
    .hovertextSlot = 55,
    .hostingFlag = 0xbc2,
    .villagePoi = 0x80,
    .observer = {.changed = 74, .moved = 54},
};

} // namespace lamium::game
