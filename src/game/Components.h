// 游戏的实体组件表（entt 注册表）怎么查：各版本布局一样（灵魂出窍的 tools/port_soul.py 和 docs/开发.md「实体碰撞箱」核对过）。
// 组件按类型名的 FNV-1a 哈希找，每 128 个一页；实体编号低 18 位是下标，高 14 位是第几次用这个下标。
// 只在客户端线程上用，那时没有别人在改。
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace lamium::game::ecs {

template <class T>
T rdp(const void *base, std::size_t off) {
    return *reinterpret_cast<const T *>(static_cast<const char *>(base) + off);
}

/** 类型名（"StateVectorComponent"）的哈希，和游戏代码里的常量一样。 */
constexpr std::uint32_t typeHash(const char *name) {
    std::uint32_t h = 0x811C9DC5u;
    for (; *name; name++) h = (h ^ static_cast<std::uint8_t>(*name)) * 0x01000193u;
    return h;
}

/** 一种组件的存放处；没有时 nullptr。 */
inline const char *findStorage(const char *reg, std::uint32_t hash) {
    const auto begin = rdp<std::uintptr_t>(reg, 0x38);
    const auto end = rdp<std::uintptr_t>(reg, 0x40);
    const std::uint32_t n = static_cast<std::uint32_t>(end - begin) >> 3;
    if (!begin || n == 0 || n > (1u << 20)) return nullptr;
    const auto nodes = rdp<std::uintptr_t>(reg, 0x50);
    const auto nodesEnd = rdp<std::uintptr_t>(reg, 0x58);
    auto idx = *reinterpret_cast<const std::uint64_t *>(begin + ((n - 1) & hash) * 8);
    for (int guard = 0; guard < 256 && idx != ~0ull; ++guard) {
        const std::uintptr_t node = nodes + idx * 0x20;
        if (node >= nodesEnd) return nullptr;
        if (rdp<std::uint32_t>(reinterpret_cast<const void *>(node), 8) == hash) {
            return rdp<const char *>(reinterpret_cast<const void *>(node), 0x10);
        }
        idx = rdp<std::uint64_t>(reinterpret_cast<const void *>(node), 0);
    }
    return nullptr;
}

/** 紧凑下标 → 组件地址。 */
inline char *componentAt(const char *storage, std::uint32_t pos, std::size_t size) {
    const auto pages = rdp<char **>(storage, 0x50);
    if (!pages) return nullptr;
    char *page = pages[pos >> 7];
    return page ? page + (pos & 0x7f) * size : nullptr;
}

/** 实体在这种组件里的紧凑下标；没有时 -1（同 getMoveInput 的稀疏查找，含版本检查）。 */
inline std::int32_t placeOf(const char *storage, std::uint32_t entity) {
    const auto sb = rdp<std::uintptr_t>(storage, 0x08);
    const auto se = rdp<std::uintptr_t>(storage, 0x10);
    const std::uint32_t pageIdx = (entity >> 11) & 0x7f;
    if (pageIdx >= (se - sb) / 8) return -1;
    const auto *sparse = *reinterpret_cast<const std::uint32_t *const *>(sb + pageIdx * 8);
    if (!sparse) return -1;
    const std::uint32_t v = sparse[entity & 0x7ff];
    if ((v ^ (entity & 0xfffc0000u)) > 0x3fffeu) return -1;
    return static_cast<std::int32_t>(v & 0x3ffff);
}

/** 实体 → 组件地址；没有时 nullptr。 */
inline char *componentOf(const char *storage, std::uint32_t entity, std::size_t size) {
    const auto at = placeOf(storage, entity);
    return at < 0 ? nullptr : componentAt(storage, static_cast<std::uint32_t>(at), size);
}

/** 有这种组件的实体，一个挨一个（删掉的位置里是无效编号）。 */
struct Entities {
    const std::uint32_t *first = nullptr;
    std::size_t count = 0;
};
inline Entities entitiesOf(const char *storage) {
    const auto *packed = rdp<const std::uint32_t *>(storage, 0x20);
    const auto end = rdp<std::uintptr_t>(storage, 0x28);
    const auto begin = reinterpret_cast<std::uintptr_t>(packed);
    if (!packed || end < begin) return {};
    return {packed, (end - begin) / 4};
}

/** 玩家、生物……（Actor）里记着自己在哪个注册表、是几号。 */
inline constexpr std::size_t kActorRegistry = 0x10, kActorEntity = 0x18;

} // namespace lamium::game::ecs
