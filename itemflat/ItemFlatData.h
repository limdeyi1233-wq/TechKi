#pragma once
// 平躺掉落物：每个游戏版本一份地址，在 versions/<版本>/ItemFlat.h。安装包只编进自己那一份，对不上的版本什么都不改。
// 适配新版本：tools/port_itemflat.py libminecraftpe.so 会找出全部地址，直接打印那个文件的内容。

#include <cstddef>
#include <cstdint>
#include <span>

namespace techki::itemflat {

inline constexpr std::uint32_t kFmovS0 = 0x1E3E1000, kFmovS1 = 0x1E3E1001;  // fmov s0 / s1, #-1.0

struct Build {
    const char *version;
    const char *buildId;
    std::uintptr_t noteVa;       // GNU build-id 那条 note 的地址
    std::uintptr_t render;       // ItemRenderer::render
    std::uintptr_t rotate;       // glm::rotate(mat4 const&, float, vec3 const&)
    std::uintptr_t sinCalls[2];  // 算浮动的两处 sin
    std::uint32_t sinInsn;       // 那两条原来的编码（核对用）
    std::uint32_t sinInsn2;
    std::uint32_t sinPatch[2];   // 换成的指令（fmov sN, #-1.0）
    std::size_t skipFlag;        // ItemActor 上这个字节为真时原版不浮动不转圈（也就不会走到那次旋转）
    std::size_t bobOffset;       // ItemActor 的浮动偏移（float，随机）
    std::size_t posPtr;          // Actor：指向位置（Vec3）的指针
    std::size_t stack;           // ItemActor 里的 ItemStack
    std::uintptr_t stackBlock;   // ItemStack → 对应的方块（BlockLegacy*，普通物品为空）；0：Item 虚表 0x38 给的 WeakPtr
    std::uintptr_t stackItem;    // ItemStack → Item*；0：ItemStack +8 的 WeakPtr
    std::uintptr_t blockGraphics;  // BlockLegacy → 渲染信息（+shapeOff 是渲染形状）
    std::size_t graphicsArg;     // 非 0：blockGraphics 传的是 BlockLegacy 这个偏移上的指针
    std::size_t shapeOff;
    std::size_t itemShapeSlot;   // Item 虚函数：渲染形状；0：没有这一步（1.26.71：没有方块就当形状 -1）
    std::uintptr_t shapeIs3D;    // 渲染形状 → 是否画成立体
    std::uintptr_t stackHasTag;  // ItemStack 是否带某标签
    std::uintptr_t tag3D;        // 那个标签（带它的物品也画成立体）
};

/** 这个安装包里有哪些版本：分开的包只有一个。定义在 CMake 给每个包生成的源文件里。 */
std::span<const Build *const> packagedBuilds();

}  // namespace techki::itemflat
