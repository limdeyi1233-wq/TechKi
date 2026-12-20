#pragma once
// 不带类型名的游戏版本：1.26.71 起，游戏自己的类没有 RTTI（只剩第三方库的），按类名找虚表、读对象的
// 类型名都不行了。这里按版本列出 TechKi 用到的类的虚表地址（文件 VA，地址点 = 第一个函数槽），
// 是和 1.26.66 逐个函数配对、再对齐整张虚表得出的（见 docs/开发.md「游戏版本」）。
// GameModule::findVtable 和 typeNameOf 按名字找不到时查这张表。

#include <cstdint>
#include <span>
#include <string_view>

#include "game/LibFile.h"

namespace lamium::game {

struct KnownVtable {
  std::string_view mangled; // 带长度前缀的类名，和 RTTI 里一样（"12ServerPlayer"）
  std::uintptr_t va;        // 地址点的文件 VA
};

/** 游戏库的装载偏移（文件 VA + 它 = 运行地址）；没加载是 0。 */
std::uintptr_t gameLoadBias();

/** 这个版本列出的虚表；有 RTTI 的版本是空的。 */
std::span<const KnownVtable> knownVtables(GameBuild b);

/** 类名（不带长度前缀："ServerPlayer"）在运行中的游戏里的虚表地址点；不知道是 0。 */
std::uintptr_t knownVtable(std::string_view className);

/** 同上，按 RTTI 里的完整名字（带长度前缀，模板类也行："12ServerPlayer"）。 */
std::uintptr_t knownVtableMangled(std::string_view mangled);

/** 运行中的虚表地址点 → 带长度前缀的类名（"12ServerPlayer"）；不知道是空的。 */
std::string_view knownTypeName(std::uintptr_t vptr);

} // namespace lamium::game
