#pragma once
// 假人：每个游戏版本一份地址，在 versions/<版本>/Bot.h。安装包只编进自己那一份，对不上的版本一个 hook 都不装。
// 适配新版本：tools/port_bot.py libminecraftpe.so 会找出全部地址，直接打印那个文件的内容。

#include <cstddef>
#include <cstdint>
#include <span>

namespace techki::bot {

// 1.26.33 及更早把下面这些内联进了脚本绑定（没有单独的函数）：照那段机器码自己做，偏移和虚表槽都是从那里读的。
struct Inlined {
    std::size_t move, moveIndex;            // SimulatedPlayer 的移动意图（std::variant：0 停，1 本地方向）和下标
    std::uintptr_t moveVisit, moveDestroy;  // 换之前先过一遍的访问表、旧的析构表
    std::size_t aliveSlot;                  // Actor 虚表：isAlive
    std::size_t gameMode, releaseSlot;      // Player → GameMode*；GameMode 虚表：releaseUsingItem
    std::size_t usingItem;                  // Player：正在用的 ItemStack
    std::size_t stopInteractSlot;           // Player 虚表（stopInteracting 调的那个）
    std::size_t inventory, noSelection, container, selected;  // Player → PlayerInventory → …
    std::size_t getItemSlot, setItemSlot, dropSlot;            // Container::getItem / setItem，Player::drop
    std::uintptr_t emptyStack;              // ItemStack::EMPTY_ITEM
    std::size_t respawnSlot, respawnFlag, respawnFlag2, spawnPos, respawnPos;
    bool dimRef;  // getDim 返回 DimensionType 组件的地址（1.21.130），否则直接返回维度号
};

struct Build {
    const char *version;
    const char *buildId;  // 40 个十六进制字符
    std::uintptr_t noteVa;  // NT_GNU_BUILD_ID 那条 note 的文件 VA
    std::uintptr_t handle, getServerPlayer, onTick, create, simDtor, simVt, setSelectedSlot, getDim;
    std::uintptr_t jump, localMove, stopMoving, attack, useItemInSlot, interact, stopDestroying, stopInteracting,
        stopUsingItem, dropSelected, disconnect, respawn, lookAt, playerDtor;
    std::size_t snhLevel, levelGetNec, necOff, subOff, cmdOff, pos, rot;
    std::size_t hosting;  // Player 里的一个字节：是不是开这个世界的人（在这台设备上玩的那个）
    std::size_t teleportSlot;
    const Inlined *in;  // 非空：stopMoving 等为 0 的那些按它自己做；getDim 返回 DimensionType 的地址
};

/** 这个安装包里有哪些版本：分开的包只有一个。定义在 CMake 给每个包生成的源文件里。 */
std::span<const Build *const> packagedBuilds();

}  // namespace techki::bot
