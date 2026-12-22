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
    // 村庄的布局是对着这一版逆向的（推导见 docs/开发.md「村庄」）：用到每个偏移的那条指令
    .village = {
        .managerVt = 0x13cb30a8,
        .code = {
            {0xf99657c, 0xf9403c15}, // ldr x21, [x0, #0x78]      VillageManager 村庄表第一个节点
            {0xf996588, 0xf94012b4}, // ldr x20, [x21, #0x20]     节点里的 Village*
            {0xf9915dc, 0xf9403a73}, // ldr x19, [x19, #0x70]     认领表第一个节点
            {0xf991638, 0xf9400a62}, // ldr x2, [x19, #0x10]      村民 ID
            {0xf991678, 0xf9401260}, // ldr x0, [x19, #0x20]      weak_ptr 的控制块
            {0xf990f1c, 0x910222e8}, // add x8, x23, #0x88        住户表
            {0xf990f70, 0xf9400913}, // ldr x19, [x8, #0x10]      住户表第一个节点
            {0xf9904d4, 0xbd412aad}, // ldr s13, [x21, #0x128]    村庄范围
            {0xf98b708, 0xb9408002}, // ldr w2, [x0, #0x80]       POI 的 X
            {0xf98b8a4, 0xb940ae82}, // ldr w2, [x20, #0xac]      POI 类型
            {0xf9999ec, 0xa941a788}, // ldp x8, x9, [x28, #0x18]  没人认领的床
        },
    },
};

} // namespace lamium::game
