#pragma once
// TechKi 本体在 1.26.66 里用到的虚表槽位和地址（文件 VA）。每一项是什么见 src/game/GameData.h。
// 主要测试的版本：各处注释里的地址、布局的推导都按它写。

#include "game/GameData.h"

namespace lamium::game {

inline constexpr GameData kGame_1_26_66 = {
    .name = "1.26.66",
    .server = {
        .sendInventory = 164, .sendSelected = 226,
        .setBlock = 31, .setExtraBlock = 32, .removeBlock = 33, .minHeight = 34, .maxHeight = 35, .getChunkXZ = 40,
        .lastDeathPos = 126, .lastDeathDim = 127, .hasDiedBefore = 128,
        .setArmor = 72, .handEquipment = 159, .allEquipment = 160, .sendArmor = 158,
        .isValid = 6, .validOff = 0, .itemOff = 0,
        .canDestroySpecial = 34, .maxDamage = 37, .destroySpeed = 89,
    },
    .blockData = {.tagLoad = 0, .tagWrite = 0, .actorLoad = 0, .actorSave = 0},
    .input = {.tick = 0x11ee2904, .moveLeaf = false, .worldInput = 156, .useDelaySet = 375},
    .easy = {
        .levelOff = 0x1f0, .isClientSide = 0xfd8e5d8, .clientSlot = 0, .region = 0xfd833d4,
        .carried = 0xfd9d254, .carriedSlot = 0, .sneakInput = 0x10194854, .hitResultSlot = 336, .pos = 0x228,
        .noHand = false,
    },
    .soul = {
        .upfc = 0x8a42900,
        .writers = {0x8a622c4, 0x11e87a38, 0x11e8bda4, 0x11e8d5a8, 0x11e92808,
                    0x11e975d0, 0x11eb68b0, 0x11eb835c, 0x11ebbb90},
        .inputTick = 0x9c50cd4, .send = 0xcc89f38, .clientUpdate = 0x9b7b418,
        .getMoveInput = 0xa429c68, .clientEntitySlot = 31,
        .hideHud = 0xb092264, .hideHand = 0xb0922bc, .visTick = 0x11e5be28, .sparsePush = 0x88dae90,
        .entityEvent = 0xaf68020,
        .gameModeVt = 0x13d23360, .survivalVt = 0x13d23490,
        .gameModeSlots = {0x1009db70, 0x1009e104, 0x1009e494, 0x1009eec0, 0x1009eed4, 0x1009f440,
                          0x100a0c94, 0x100a11d0, 0x1009fe48, 0x1009d218, 0x1009d7cc},
        .survivalSlots = {0x100a1e64, 0x100a1e44, 0x1009e494, 0x100a200c, 0x100a203c, 0x1009f440,
                          0x100a2060, 0x100a2094, 0x100a20b4, 0x100a1e24, 0x100a1dfc},
    },
    .hovertextSlot = 55,
    .hostingFlag = 0xbe2,
    .villagePoi = 0x80,
    .observer = {.changed = 75, .moved = 54},
};

} // namespace lamium::game
