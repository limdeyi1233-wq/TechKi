// BotMod.cpp —— TechKi 假人：用游戏自带的 SimulatedPlayer（GameTest 用的模拟玩家）当假人。
//
// 只在单人 / 自己开的局域网世界里能用（服务器在自己手机上，才挂得到服务器那边的函数）。
// 地址按版本放在 kBuilds 里（按 build-id 选），对不上的版本一个 hook 都不装。
// 新版本用 tools/port_bot.py 找地址；已适配 1.26.45 / 1.26.52 / 1.26.66 / 1.26.71，下面列的是 1.26.66 的。
//
// 用到的接口（libminecraftpe.so 1.26.66 文件 VA）：
//   * ServerNetworkHandler::handle(NetworkIdentifier const&, CommandRequestPacket const&)  0xcbda854
//       NetEventCallback 第 118 个虚函数；SNH 里 NetEventCallback 子对象在 +0x10，
//       vtable 0x13b2de58 槽 118 是 sub x0,#0x10 的跳板 → 0xcbda854（this = SNH）。
//       包 +0x30 = 命令字符串，+0x10 = 子客户端号；SNH+0x248 = MinecraftCommands。
//   * ServerNetworkHandler::_getServerPlayer(NetworkIdentifier const&, SubClientId)  0xcbfb8e0（SNH vtable +0x370）
//   * ServerNetworkHandler::onTick()  0xcbec170（NetEventCallback 槽 5），服务器线程每刻一次 → 连续动作在这里做
//   * SimulatedPlayer::create(name, feetPos, dim, NotNullNonOwnerPtr<SNH> const&, xuid, optional<ActorUniqueID>)
//       0xf428c84；GameTest 的 spawnSimulatedPlayer（0xccdf2f8）就是这样调的：
//       Level vtable +0xa50（sret）拿 {ctrl, sharedCtrl, ptr}，ptr-0x10 = SNH，xuid 传空串
//   * SimulatedPlayer vtable 地址点 0x13c78548；槽 8 = 析构（0xf477070，槽 9 先调它再 delete）
//   * SimulatedPlayer::simulate*：见 kBuilds
//   * Player::setSelectedSlot(int) 0x102039d4（simulateSetItem 0xf42b5a8 里调的）
//   * Actor+0x1f0 → Level*；*(Actor+0x228) → 位置（玩家是眼睛高度）；*(Actor+0x238) → (pitch, yaw)
//   * Actor::getDimensionId 0xfd8344c；Actor 虚函数槽 22 = teleportTo（SimulatedPlayer 改写成先停导航）
#include <dlfcn.h>
#include <link.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <pl/Mod.hpp>
#include <pl/Input.hpp>
#include <pl/ModMenu.hpp>
#include <pl/memory/Hook.hpp>

#include "bot/BotCommand.h"

namespace {

constexpr const char *kVersion = "1.3.0";
constexpr std::string_view kLib = "libminecraftpe.so";
constexpr const char *kModuleId = "techki.bot";

// ---- 每个版本的地址表 ----
// 新版本：tools/port_bot.py libminecraftpe.so 会找出全部地址并打印一条 kBuilds 记录，核对后加进来。
// 加载时按 build-id 选一条；一条都对不上就一个 hook 都不装。
// 1.21.130 把下面这些内联进了脚本绑定（没有单独的函数）：照那段机器码自己做，偏移和虚表槽都是从那里读的。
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
constexpr Inlined kInlined130 = {
    0xd20, 0xd48, 0x11758c58, 0x11758c08, 0x180 / 8, 0x9c0, 0x88 / 8, 0x6b0, 0x6f8 / 8,
    0x570, 0xb0, 0xb8, 0x10, 0x40 / 8, 0x68 / 8, 0x3b0 / 8, 0x11bc92d0,
    0x5f0 / 8, 0x688, 0x68a, 0xa0c, 0xa78, true,
};
constexpr Inlined kInlined12621 = {
    0xdd0, 0xdf8, 0x1383e1d8, 0x1383e188, 0x178 / 8, 0x9e8, 0x88 / 8, 0x6d8, 0x6f0 / 8,
    0x570, 0xb0, 0xb8, 0x10, 0x40 / 8, 0x68 / 8, 0x3a8 / 8, 0x13cecfb0,
    0x5e8 / 8, 0x6b0, 0x6b2, 0xa34, 0xaa0, false,
};
constexpr Inlined kInlined12633 = {
    0xde8, 0xe10, 0x143d7a78, 0x143d7a28, 0x178 / 8, 0x9e8, 0x88 / 8, 0x6d8, 0x6f0 / 8,
    0x570, 0xb0, 0xb8, 0x10, 0x40 / 8, 0x68 / 8, 0x3a8 / 8, 0x148c4768,
    0x5e8 / 8, 0x6b0, 0x6b2, 0xa34, 0xaa0, false,
};

struct Build {
    const char *version;
    const char *buildId;  // 40 个十六进制字符
    std::uintptr_t noteVa;  // NT_GNU_BUILD_ID 那条 note 的文件 VA
    std::uintptr_t handle, getServerPlayer, onTick, create, simDtor, simVt, setSelectedSlot, getDim;
    std::uintptr_t jump, localMove, stopMoving, attack, useItemInSlot, interact, stopDestroying, stopInteracting,
        stopUsingItem, dropSelected, disconnect, respawn, lookAt, playerDtor;
    std::size_t snhLevel, levelGetNec, necOff, subOff, cmdOff, pos, rot, teleportSlot;
    const Inlined *in;  // 非空：stopMoving 等为 0 的那些按它自己做；getDim 返回 DimensionType 的地址
};

constexpr Build kBuilds[] = {
    {
        // 好几个模拟玩家的函数内联了：见上面的 Inlined；tools/port_bot.py 把它们打成 0
        "1.21.130",
        "a1d9a1bc8bbbef3a96cb9f28fb050ebc2e137433",
        0x11cd4098,
        0xbb10770, 0xbb357d4, 0xbb23d20, 0xddd9720, 0xddf351c, 0x11756fe0, 0xeb63280, 0xe5d7640, 0xdddaa64, 0, 0, 0xdddba60, 0xdddc0e4, 0xdddc5b0, 0, 0, 0, 0, 0xddd1878, 0, 0xdddcc4c, 0xddc9a20,
        0x90, 0xa08, 0x10, 0x10, 0x30, 0x208, 0x218, 22, &kInlined130,
    },
    {
        "1.26.21",
        "f63cd9d5270c274bb9422f050a3677ccdeb8b8b5",
        0x13dfc098,
        0xcef97e0, 0xcf25710, 0xcf0ea50, 0xf6c39d0, 0xf6cb5d8, 0x1383d1a0, 0x1048356c, 0xfe21b1c, 0xf6c4d18, 0, 0, 0xf6c5e38, 0xf6c65d8, 0xf6c6aa4, 0, 0, 0, 0, 0xf6bc008, 0, 0xf6c715c, 0xf6b3180,
        0x90, 0xa40, 0x10, 0x10, 0x30, 0x208, 0x218, 22, &kInlined12621,
    },
    {
        "1.26.33",
        "2e318db12824cadb2618754ab7c82fa96fb30659",
        0x149e0098,
        0xd5998c8, 0xd5c6c40, 0xd5af66c, 0xfde7278, 0xfdf5194, 0x143d6a68, 0x10bbd930, 0x1057f3c8, 0xfde85c0, 0, 0, 0xfde96e0, 0xfde9e80, 0xfdea34c, 0, 0, 0, 0, 0xfddf300, 0, 0xfdeaa04, 0xfdd61ec,
        0x90, 0xa40, 0x10, 0x10, 0x30, 0x208, 0x218, 22, &kInlined12633,
    },
    {
        "1.26.45",
        "868e275cb295e9a275bb29d2258edc2f7dc48761",
        0x1281c098,
        0xc1c0fb8, 0xc1e3b84, 0xc1d27fc, 0xe582434, 0xe588654, 0x121dcf68, 0xf0c73f0, 0xec79c90, 0xe583290, 0xe583914, 0xe5842b4, 0xe58436c, 0xe5849f4, 0xe584edc, 0xe58315c, 0xe58538c, 0xe584be4, 0xe584da8, 0xe5858f4, 0xe585a9c, 0xe585398, 0xe5758b4,
        0x90, 0xa50, 0x10, 0x10, 0x30, 0x208, 0x218, 22, nullptr,
    },
    {
        "1.26.52",
        "56de9eed077631e03a31f4f58eb2f0e00071d335",
        0x135f4098,
        0xc55e4c4, 0xc58198c, 0xc57061c, 0xec51630, 0xec5d758, 0x12f66780, 0xf9f87e8, 0xf560678, 0xec526c8, 0xec52d4c, 0xec5254c, 0xec536ec, 0xec53d80, 0xec54284, 0xec523e0, 0xec54738, 0xec53f78, 0xec5413c, 0xec54ca0, 0xec54e44, 0xec54744, 0xec44ba0,
        0x98, 0xa50, 0x10, 0x10, 0x30, 0x208, 0x218, 22, nullptr,
    },
    {
        "1.26.66",
        "e96ddd68541814923c35460f8b99f27a66c51232",
        0x14320098,
        0xcbda854, 0xcbfb8e0, 0xcbec170, 0xf428c84, 0xf477070, 0x13c78548, 0x102039d4, 0xfd8344c, 0xf429c00, 0xf42a284, 0xf429a84, 0xf42ac24, 0xf42b1e8, 0xf42b77c, 0xf429918, 0xf42bc38, 0xf42b464, 0xf42b630, 0xf42c1a0, 0xf42c344, 0xf42bc44, 0xf4a1660,
        0x98, 0xa50, 0x10, 0x10, 0x30, 0x228, 0x238, 22, nullptr,
    },
    {
        // 游戏类没有 RTTI 名：tools/port_bot.py 用 --vt 给出几张虚表（见 docs/开发.md「游戏版本」）
        "1.26.71",
        "fe42af0577971740c92ff18cd32978ef4287d824",
        0x14468098,
        0xc5ca3b8, 0xc5ea578, 0xc5da8c4, 0xec87294, 0xecd6084, 0x13db6d08, 0xfc381a0, 0xf585d74, 0xec8828c, 0xec88910, 0xec8810c, 0xec892b0, 0xec898dc, 0xec89e70, 0xec87fa0, 0xec8a32c, 0xec89b58, 0xec89d24, 0xec8a8d0, 0xec8aa74, 0xec8a374, 0xed00a64,
        0x98, 0xa50, 0x10, 0x10, 0x30, 0x230, 0x240, 22, nullptr,
    },
};

constexpr float kEyeHeight = 1.62f;

const Build *gB = nullptr;
std::uintptr_t gBase = 0;
std::uintptr_t at(std::uintptr_t va) { return gBase + va; }

template <class R, class... A>
R call(std::uintptr_t va, A... a) {
    return reinterpret_cast<R (*)(A...)>(at(va))(a...);
}

int hexNibble(char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; }

/** 已加载的游戏库：装载偏移（文件 VA + 它 = 运行地址）和 build-id 那条 note 的文件 VA、内容（从程序头读，不碰别的内存）。 */
struct Loaded {
    std::uintptr_t bias = 0;
    std::uintptr_t noteVa = 0;
    std::uint8_t note[36]{};
};
Loaded loadedGame() {
    Loaded out;
    dl_iterate_phdr(
        [](dl_phdr_info *info, size_t, void *data) -> int {
            const std::string_view name = info->dlpi_name ? info->dlpi_name : "";
            if (name.size() < kLib.size() || name.substr(name.size() - kLib.size()) != kLib) return 0;
            auto &o = *static_cast<Loaded *>(data);
            o.bias = info->dlpi_addr;
            for (int i = 0; i < info->dlpi_phnum; ++i) {
                const auto &ph = info->dlpi_phdr[i];
                if (ph.p_type != PT_NOTE) continue;
                const auto *p = reinterpret_cast<const std::uint8_t *>(info->dlpi_addr + ph.p_vaddr);
                const auto *end = p + ph.p_memsz;
                while (p + 12 <= end) {
                    std::uint32_t namesz, descsz, type;
                    std::memcpy(&namesz, p, 4);
                    std::memcpy(&descsz, p + 4, 4);
                    std::memcpy(&type, p + 8, 4);
                    const std::size_t size = 12 + ((namesz + 3) & ~3u) + ((descsz + 3) & ~3u);
                    if (p + size > end) break;
                    if (type == 3 && namesz == 4 && descsz == 20 && std::memcmp(p + 12, "GNU", 4) == 0) {
                        o.noteVa = reinterpret_cast<std::uintptr_t>(p) - info->dlpi_addr;
                        std::memcpy(o.note, p, sizeof o.note);
                    }
                    p += size;
                }
            }
            return 1;
        },
        &out);
    return out;
}

bool matches(const Build &b, const Loaded &g) {
    if (!g.bias || g.noteVa != b.noteVa) return false;
    std::uint8_t want[36] = {0x04, 0, 0, 0, 0x14, 0, 0, 0, 0x03, 0, 0, 0, 'G', 'N', 'U', 0};
    for (int i = 0; i < 20; ++i) want[16 + i] = std::uint8_t(hexNibble(b.buildId[2 * i]) << 4 | hexNibble(b.buildId[2 * i + 1]));
    if (std::memcmp(g.note, want, sizeof want) != 0) return false;
    gBase = g.bias;
    return true;
}

std::string supportedList() {
    std::string s;
    for (const auto &b : kBuilds) s += (s.empty() ? "" : "、") + std::string(b.version);
    return s;
}

const char *checkGameVersion() {
    const Loaded g = loadedGame();
    for (const auto &b : kBuilds) {
        if (matches(b, g)) {
            gB = &b;
            return nullptr;
        }
    }
    return "这个游戏版本还没适配";
}

// ---- 屏幕提示（服务器线程写，绘制线程读）----
std::mutex gNoteMutex;
std::deque<std::pair<std::string, std::chrono::steady_clock::time_point>> gNotes;

void notice(const std::string &s) {
    std::lock_guard lock(gNoteMutex);
    std::size_t i = 0;
    while (i <= s.size()) {  // 多行拆开
        const std::size_t j = s.find('\n', i);
        const std::size_t end = j == std::string::npos ? s.size() : j;
        gNotes.emplace_back(s.substr(i, end - i), std::chrono::steady_clock::now() + std::chrono::seconds(8));
        if (j == std::string::npos) break;
        i = j + 1;
    }
    while (gNotes.size() > 10) gNotes.pop_front();
}

// ---- 游戏里的小结构 ----
struct Vec3 {
    float x, y, z;
};

Vec3 actorPos(void *actor) {
    const auto *p = *reinterpret_cast<float *const *>(static_cast<char *>(actor) + gB->pos);
    return {p[0], p[1], p[2]};
}
// (pitch, yaw)，角度
std::pair<float, float> actorRot(void *actor) {
    const auto *p = *reinterpret_cast<float *const *>(static_cast<char *>(actor) + gB->rot);
    return {p[0], p[1]};
}
Vec3 viewDir(float pitchDeg, float yawDeg) {
    const float pr = pitchDeg * 3.14159265f / 180.f, yr = yawDeg * 3.14159265f / 180.f;
    return {-std::sin(yr) * std::cos(pr), -std::sin(pr), std::cos(yr) * std::cos(pr)};
}

// ---- 内联掉的那些（1.21.130）和各版本都有的包装 ----
template <class T>
T &field(void *p, std::size_t off) {
    return *reinterpret_cast<T *>(static_cast<char *>(p) + off);
}
void *vfn(void *obj, std::size_t slot) { return (*reinterpret_cast<void ***>(obj))[slot]; }
bool isAlive(void *p) { return reinterpret_cast<bool (*)(void *)>(vfn(p, gB->in->aliveSlot))(p); }

/** 移动意图换成第 alt 个（0 停下，1 本地方向 x、z），同游戏：先过访问表，不是同一个就析构旧的。 */
void setMove(void *p, int alt, float x, float z) {
    const Inlined &in = *gB->in;
    using VisitFn = void (*)(void *, void *);
    void *storage = static_cast<char *>(p) + in.move;
    int &idx = field<int>(p, in.moveIndex);
    if (idx < 0) return;  // 游戏会抛 bad_variant_access
    void *self = p;
    void *visitor = &self;
    reinterpret_cast<VisitFn>(reinterpret_cast<void *const *>(at(in.moveVisit))[idx])(&visitor, storage);
    if (idx != alt) {
        if (idx >= 0) {
            void *scratch[2] = {};
            reinterpret_cast<VisitFn>(reinterpret_cast<void *const *>(at(in.moveDestroy))[idx])(scratch, storage);
        }
        if (alt == 0) idx = 0;
    }
    if (alt == 1) {
        const float len = std::sqrt(x * x + z * z);
        const bool zero = len < 1e-4f;
        field<float>(p, in.move) = zero ? 0.f : x / len;
        field<float>(p, in.move + 4) = 0.f;
        field<float>(p, in.move + 8) = zero ? 0.f : z / len;
        field<std::uint8_t>(p, in.move + 12) = 0;
        idx = 1;
    }
}

void localMove(void *p, const Vec3 &dir) {
    if (gB->localMove) call<void>(gB->localMove, p, &dir, 1.0f);
    else setMove(p, 1, dir.x, dir.z);
}
void stopMoving(void *p) {
    if (gB->stopMoving) call<void>(gB->stopMoving, p);
    else setMove(p, 0, 0.f, 0.f);
}
void stopUsingItem(void *p) {
    if (gB->stopUsingItem) return call<void>(gB->stopUsingItem, p);
    const Inlined &in = *gB->in;
    auto *stack = static_cast<std::uint8_t *>(p) + in.usingItem;  // 正在用的东西：有效、有物品、数量不为 0
    void *const *item = *reinterpret_cast<void *const *const *>(stack + 8);
    if (!stack[0x23] || !item || !*item || !stack[0x22] || !isAlive(p)) return;
    void *gm = field<void *>(p, in.gameMode);
    if (gm) reinterpret_cast<void (*)(void *)>(vfn(gm, in.releaseSlot))(gm);
}
void stopInteracting(void *p) {
    if (gB->stopInteracting) return call<void>(gB->stopInteracting, p);
    reinterpret_cast<void (*)(void *)>(vfn(p, gB->in->stopInteractSlot))(p);
}
void stopDestroying(void *p) {
    if (gB->stopDestroying) call<void>(gB->stopDestroying, p);  // 内联的版本不做：假人自己不挖方块
}
bool dropSelected(void *p) {
    if (gB->dropSelected) return call<bool>(gB->dropSelected, p);
    const Inlined &in = *gB->in;
    using GetFn = const void *(*)(void *, int);
    using SetFn = void (*)(void *, int, const void *);
    using DropFn = bool (*)(void *, const void *, bool);
    const void *empty = reinterpret_cast<const void *>(at(in.emptyStack));
    void *inv = field<void *>(p, in.inventory);
    const void *item = empty;
    if (!field<std::uint8_t>(inv, in.noSelection)) {
        void *cont = field<void *>(inv, in.container);
        item = reinterpret_cast<GetFn>(vfn(cont, in.getItemSlot))(cont, field<int>(inv, in.selected));
    }
    if (!reinterpret_cast<DropFn>(vfn(p, in.dropSlot))(p, item, false)) return false;
    inv = field<void *>(p, in.inventory);
    if (!field<std::uint8_t>(inv, in.noSelection)) {
        void *cont = field<void *>(inv, in.container);
        reinterpret_cast<SetFn>(vfn(cont, in.setItemSlot))(cont, field<int>(inv, in.selected), empty);
    }
    return true;
}
bool respawn(void *p) {
    if (gB->respawn) return call<bool>(gB->respawn, p);
    const Inlined &in = *gB->in;
    field<std::uint8_t>(p, in.respawnFlag2) = 0;
    field<std::uint8_t>(p, in.respawnFlag) = 1;
    const int *spawn = &field<int>(p, in.spawnPos);
    float *dest = &field<float>(p, in.respawnPos);  // 出生点方块中间，眼睛高度
    dest[0] = float(spawn[0]) + 0.5f;
    dest[1] = float(spawn[1]) + 1.62001f;
    dest[2] = float(spawn[2]) + 0.5f;
    if (isAlive(p) || !field<std::uint8_t>(p, in.respawnFlag)) return false;
    reinterpret_cast<void (*)(void *)>(vfn(p, in.respawnSlot))(p);
    return true;
}
int dimensionOf(void *actor) {
    if (gB->in && gB->in->dimRef) return *call<const int *>(gB->getDim, actor);  // 1.21.130：DimensionType 组件的地址
    return call<int>(gB->getDim, actor);
}

// ---- 假人列表：只在服务器线程碰（加锁是为了析构可能从别的地方来）----
struct Bot {
    std::string name;
    void *player = nullptr;  // SimulatedPlayer*；析构后清空
    int attackEvery = 0;     // 0 = 不连续
    int useEvery = 0;
    int jumpEvery = 0;
    int slot = 0;
};
std::recursive_mutex gBotMutex;
std::vector<Bot> gBots;
std::uint64_t gTick = 0;
int gNextAuto = 1;

void pruneDead() {
    std::erase_if(gBots, [](const Bot &b) { return b.player == nullptr; });
}

Bot *findBot(std::string_view name) {
    for (auto &b : gBots)
        if (b.player && b.name == name) return &b;
    return nullptr;
}

// ---- 面板：/bot 打开。触摸在界面线程、绘制在绘制线程，指令排队到服务器线程（onTick）执行 ----
std::atomic<void *> gHost{nullptr};  // 最近一次发 /bot 的玩家（ServerPlayer*），析构时清空
std::atomic<bool> gPanelOpen{false};
struct PanelBot {
    std::string name;
    int attack, use, jump, slot;
};
struct HitBox {
    float x, y, w, h;
    int id;
};
std::mutex gPanelMutex;  // 管下面这些；拿着它时不去拿 gBotMutex
std::vector<PanelBot> gPanelBots;
std::string gSelected = "all";
std::vector<lamium::bot::Command> gPanelQueue;
std::vector<HitBox> gHits;
float gPanelRect[4] = {0, 0, 0, 0};

// ---- hook ----
using HandleFn = void (*)(void *snh, void *netId, void *packet);
HandleFn gOrigHandle = nullptr;
using TickFn = void (*)(void *snh);
TickFn gOrigTick = nullptr;
using DtorFn = void *(*)(void *self);
DtorFn gOrigDtor = nullptr;
std::atomic<bool> gEnabled{true};

void *simDtorDetour(void *self) {
    {
        std::lock_guard lock(gBotMutex);
        for (auto &b : gBots) {
            if (b.player == self) {
                b.player = nullptr;
                notice("假人 " + b.name + " 离开了");
            }
        }
    }
    return gOrigDtor ? gOrigDtor(self) : self;
}

bool readStdString(const char *base, std::string &out) {
    const auto b0 = static_cast<std::uint8_t>(base[0]);
    if ((b0 & 1) == 0) {
        const std::size_t n = b0 >> 1;
        if (n == 0 || n > 22) return false;
        out.assign(base + 1, n);
        return out.find('\0') == std::string::npos;
    }
    const auto cap = *reinterpret_cast<const std::uint64_t *>(base) & ~1ull;
    const auto size = *reinterpret_cast<const std::uint64_t *>(base + 8);
    const auto *ptr = *reinterpret_cast<const char *const *>(base + 16);
    if (!ptr || size == 0 || size > 512 || cap < size || cap > 8192) return false;
    out.assign(ptr, size);
    return out.find('\0') == std::string::npos;
}

// 游戏要的 NotNullNonOwnerPtr<ServerNetworkHandler>（3 个指针，create 自己会复制）
struct NonOwner {
    void *ctrl;
    void *shared;
    void *ptr;
};

void *spawnBot(void *snh, void *host, const std::string &name) {
    void *level = *reinterpret_cast<void **>(static_cast<char *>(snh) + gB->snhLevel);
    if (!level) return nullptr;
    // Level::getServerNetworkHandler：返回 24 字节的结构，按 AAPCS64 走 x8（和游戏自己的调用一样）
    auto **vt = *reinterpret_cast<void ***>(level);
    using GetSnhFn = NonOwner (*)(void *);
    const NonOwner got = reinterpret_cast<GetSnhFn>(vt[gB->levelGetNec / 8])(level);
    // 拿到的引用不还：一次生成漏一个计数，无所谓（GameTest 那边是复制一份再放掉）
    if (!got.ctrl || (*static_cast<std::uint8_t *>(got.ctrl) & 1) == 0 || !got.ptr) return nullptr;
    NonOwner arg{got.ctrl, got.shared, static_cast<char *>(got.ptr) - gB->necOff};
    if (arg.ptr != snh) return nullptr;  // 不是同一个服务器：不冒险
    if (arg.shared) __atomic_fetch_add(reinterpret_cast<long *>(static_cast<char *>(arg.shared) + 8), 1, __ATOMIC_RELAXED);

    const Vec3 eye = actorPos(host);
    const Vec3 feet{eye.x, eye.y - kEyeHeight, eye.z};
    const int dim = dimensionOf(host);
    const std::string xuid;
    using CreateFn = void *(*)(const std::string &, const Vec3 &, int, const NonOwner *, const std::string &,
                               std::uint64_t, std::uint64_t);
    return reinterpret_cast<CreateFn>(at(gB->create))(name, feet, dim, &arg, xuid, 0, 0);
}

void lookAt(void *bot, const Vec3 &p) { call<void>(gB->lookAt, bot, &p, static_cast<std::uint8_t>(0)); }

void lookLikeHost(void *bot, void *host) {
    const auto [pitch, yaw] = actorRot(host);
    const Vec3 d = viewDir(pitch, yaw);
    const Vec3 e = actorPos(bot);
    lookAt(bot, {e.x + d.x * 8.f, e.y + d.y * 8.f, e.z + d.z * 8.f});
}

void doUse(Bot &b) {
    if (!b.player) return;
    if (call<bool>(gB->interact, b.player)) return;
    if (b.player) call<bool>(gB->useItemInSlot, b.player, b.slot);
}

void stopAll(Bot &b) {
    b.attackEvery = b.useEvery = b.jumpEvery = 0;
    if (!b.player) return;
    stopMoving(b.player);
    stopUsingItem(b.player);
    stopInteracting(b.player);
    stopDestroying(b.player);
}

std::string repeatText(int every) {
    if (every < 0) return "停止";
    if (every == 0) return "一次";
    if (every == 1) return "连续";
    return "每 " + std::to_string(every) + " 刻";
}

// 在一个假人身上做一条指令（Spawn/List/Help 不走这里）
void apply(Bot &b, const lamium::bot::Command &c, void *host) {
    using lamium::bot::Verb;
    void *p = b.player;
    if (!p) return;
    switch (c.verb) {
    case Verb::Kill:
        stopAll(b);
        if (b.player) {
            void *dying = b.player;
            b.player = nullptr;  // 先从列表里拿掉（析构可能马上来，也可能晚一点）
            call<void>(gB->disconnect, dying);
        }
        notice("假人 " + b.name + " 已删除");
        break;
    case Verb::Tp: {
        if (!host) break;
        // teleportTo 不换维度：你在别的维度时会把它放到它那个维度的同一坐标（可能卡在方块里或掉进虚空）
        if (dimensionOf(p) != dimensionOf(host)) {
            notice("假人 " + b.name + " 在别的维度，传送不过来：kill 掉再在这边 spawn，或者让它走传送门");
            break;
        }
        const Vec3 eye = actorPos(host);
        auto **vt = *reinterpret_cast<void ***>(p);
        using TpFn = void (*)(void *, const Vec3 *, bool, int, int, bool);
        reinterpret_cast<TpFn>(vt[gB->teleportSlot])(p, &eye, true, 0, 1, false);
        notice("假人 " + b.name + " 传送到你这");
        break;
    }
    case Verb::Look:
        if (host) lookLikeHost(p, host);
        break;
    case Verb::LookMe:
        if (host) lookAt(p, actorPos(host));
        break;
    case Verb::Attack:
        b.attackEvery = std::max(0, c.interval);
        if (c.interval == 0) call<bool>(gB->attack, p);
        notice("假人 " + b.name + "：攻击 " + repeatText(c.interval));
        break;
    case Verb::Use:
        b.useEvery = std::max(0, c.interval);
        if (c.interval == 0) doUse(b);
        notice("假人 " + b.name + "：使用 " + repeatText(c.interval));
        break;
    case Verb::Jump:
        b.jumpEvery = std::max(0, c.interval);
        if (c.interval == 0) call<bool>(gB->jump, p);
        break;
    case Verb::Stop:
        stopAll(b);
        notice("假人 " + b.name + " 停下了");
        break;
    case Verb::Move: {
        const Vec3 dir{c.moveX, 0.f, c.moveZ};
        localMove(p, dir);
        break;
    }
    case Verb::Slot:
        b.slot = c.slot;
        call<void *>(gB->setSelectedSlot, p, c.slot);
        notice("假人 " + b.name + " 拿第 " + std::to_string(c.slot + 1) + " 格");
        break;
    case Verb::Drop:
        dropSelected(p);
        break;
    case Verb::DropAll:
        for (int i = 0; i < 9 && b.player; ++i) {
            call<void *>(gB->setSelectedSlot, b.player, i);
            if (b.player) dropSelected(b.player);
        }
        if (b.player) call<void *>(gB->setSelectedSlot, b.player, b.slot);
        notice("假人 " + b.name + " 把快捷栏丢光了");
        break;
    case Verb::Respawn:
        respawn(p);
        break;
    default:
        break;
    }
}

void runCommand(void *snh, void *host, const lamium::bot::Command &c) {
    using lamium::bot::Verb;
    std::lock_guard lock(gBotMutex);
    pruneDead();
    switch (c.verb) {
    case Verb::Help:
        notice(std::string("TechKi 假人 ") + kVersion + "\n" + lamium::bot::helpText());
        return;
    case Verb::Panel:
        if (!host) {
            notice("假人：找不到你自己");
            return;
        }
        gPanelOpen.store(true);
        notice("假人面板已打开（右边），点「关闭」收起");
        return;
    case Verb::Bad:
        notice("假人：" + c.error);
        return;
    case Verb::List: {
        if (gBots.empty()) {
            notice("假人：一个都没有（/bot spawn 名字）");
            return;
        }
        std::string s = "假人（" + std::to_string(gBots.size()) + "）：";
        for (const auto &b : gBots) s += b.name + "  ";
        notice(s);
        return;
    }
    case Verb::Spawn: {
        if (!host) {
            notice("假人：找不到你自己");
            return;
        }
        std::string name = c.name;
        if (name.empty()) {
            do name = "Bot" + std::to_string(gNextAuto++);
            while (findBot(name));
        } else if (findBot(name)) {
            notice("假人：已经有叫 " + name + " 的了");
            return;
        }
        void *bot = spawnBot(snh, host, name);
        if (!bot || *reinterpret_cast<std::uintptr_t *>(bot) != at(gB->simVt)) {
            notice("假人：生成失败（只能在单人或自己开的世界里用）");
            return;
        }
        gBots.push_back({name, bot});
        lookLikeHost(bot, host);
        notice("假人 " + name + " 来了");
        return;
    }
    default:
        break;
    }
    if (c.target == "all") {
        if (gBots.empty()) notice("假人：一个都没有");
        for (std::size_t i = 0; i < gBots.size(); ++i) apply(gBots[i], c, host);
        return;
    }
    Bot *b = findBot(c.target);
    if (!b) {
        notice("假人：没有叫 " + c.target + " 的（/bot list 看看）");
        return;
    }
    apply(*b, c, host);
}

void handleDetour(void *snh, void *netId, void *packet) {
    if (gEnabled.load(std::memory_order_relaxed) && snh && packet) {
        std::string text;
        if (readStdString(static_cast<const char *>(packet) + gB->cmdOff, text)) {
            const auto c = lamium::bot::parse(text);
            if (c.verb != lamium::bot::Verb::None) {
                using GetPlayerFn = void *(*)(void *, void *, std::uint8_t);
                const auto sub = *(static_cast<const std::uint8_t *>(packet) + gB->subOff);
                void *host = reinterpret_cast<GetPlayerFn>(at(gB->getServerPlayer))(snh, netId, sub);
                if (host) gHost.store(host);
                runCommand(snh, host, c);
                return;  // 吞掉：不交给游戏，免得提示「未知命令」
            }
        }
    }
    if (gOrigHandle) gOrigHandle(snh, netId, packet);
}

void tickDetour(void *snh) {
    if (gOrigTick) gOrigTick(snh);
    std::lock_guard lock(gBotMutex);
    ++gTick;
    std::vector<lamium::bot::Command> queued;
    {
        std::lock_guard panel(gPanelMutex);
        queued.swap(gPanelQueue);
    }
    for (const auto &c : queued)
        if (void *host = gHost.load()) runCommand(snh, host, c);
    pruneDead();
    for (std::size_t i = 0; i < gBots.size(); ++i) {
        Bot &b = gBots[i];
        if (b.attackEvery > 0 && b.player && gTick % std::uint64_t(b.attackEvery) == 0) call<bool>(gB->attack, b.player);
        if (b.useEvery > 0 && b.player && gTick % std::uint64_t(b.useEvery) == 0) doUse(b);
        if (b.jumpEvery > 0 && b.player && gTick % std::uint64_t(b.jumpEvery) == 0) call<bool>(gB->jump, b.player);
    }
    if (gPanelOpen.load(std::memory_order_relaxed)) {
        std::vector<PanelBot> snap;
        for (const auto &b : gBots)
            if (b.player) snap.push_back({b.name, b.attackEvery, b.useEvery, b.jumpEvery, b.slot});
        std::lock_guard panel(gPanelMutex);
        gPanelBots.swap(snap);
    }
}

// 自己（发 /bot 的玩家）没了：退出世界之类，面板收起，不再用这个指针
DtorFn gOrigPlayerDtor = nullptr;
void *playerDtorDetour(void *self) {
    void *expected = self;
    if (gHost.compare_exchange_strong(expected, nullptr)) gPanelOpen.store(false);
    return gOrigPlayerDtor ? gOrigPlayerDtor(self) : self;
}

// ---- 面板按钮 ----
enum PanelId {
    kClose = 1, kSpawn, kSelAll, kAttack, kAttackHold, kUse, kUseHold, kJump, kFwd, kBack, kLeft, kRight, kStop,
    kTp, kLook, kLookMe, kDrop, kKill,
    kSelBot = 100,  // + 第几个假人
    kSlot = 200,    // + 0..8
};

// 在 gPanelMutex 里调用
void panelPress(int id) {
    using lamium::bot::Command;
    using lamium::bot::Verb;
    const PanelBot *sel = nullptr;
    for (const auto &b : gPanelBots)
        if (b.name == gSelected) sel = &b;
    if (id == kClose) {
        gPanelOpen.store(false);
        return;
    }
    if (id == kSelAll) {
        gSelected = "all";
        return;
    }
    if (id >= kSelBot && id < kSlot) {
        const std::size_t i = std::size_t(id - kSelBot);
        if (i < gPanelBots.size()) gSelected = gPanelBots[i].name;
        return;
    }
    if (id == kKill && !sel) {
        notice("假人：先在上面点选一个假人再删除");
        return;
    }
    Command c;
    c.target = sel ? gSelected : "all";
    auto toggle = [&](Verb v, int current) {
        c.verb = v;
        c.interval = sel && current == 1 ? -1 : 1;
    };
    switch (id) {
    case kSpawn: c.verb = Verb::Spawn; break;
    case kAttack: c.verb = Verb::Attack; break;
    case kAttackHold: toggle(Verb::Attack, sel ? sel->attack : 0); break;
    case kUse: c.verb = Verb::Use; break;
    case kUseHold: toggle(Verb::Use, sel ? sel->use : 0); break;
    case kJump: c.verb = Verb::Jump; break;
    case kFwd: c.verb = Verb::Move; c.moveZ = 1.f; break;
    case kBack: c.verb = Verb::Move; c.moveZ = -1.f; break;
    case kLeft: c.verb = Verb::Move; c.moveX = 1.f; break;
    case kRight: c.verb = Verb::Move; c.moveX = -1.f; break;
    case kStop: c.verb = Verb::Stop; break;
    case kTp: c.verb = Verb::Tp; break;
    case kLook: c.verb = Verb::Look; break;
    case kLookMe: c.verb = Verb::LookMe; break;
    case kDrop: c.verb = Verb::Drop; break;
    case kKill: c.verb = Verb::Kill; break;
    default:
        if (id >= kSlot && id < kSlot + 9) {
            c.verb = Verb::Slot;
            c.slot = id - kSlot;
        } else {
            return;
        }
    }
    gPanelQueue.push_back(std::move(c));
}

bool onTouch(const pl::input::TouchEvent &e) {
    if (!gPanelOpen.load(std::memory_order_relaxed)) return false;
    const int action = e.action & 0xff;
    std::lock_guard lock(gPanelMutex);
    const float *r = gPanelRect;
    if (e.x < r[0] || e.y < r[1] || e.x > r[0] + r[2] || e.y > r[1] + r[3]) return false;  // 面板外面照常给游戏
    if (action == 0 || action == 5) {  // ACTION_DOWN / ACTION_POINTER_DOWN
        for (const auto &h : gHits) {
            if (e.x >= h.x && e.y >= h.y && e.x <= h.x + h.w && e.y <= h.y + h.h) {
                panelPress(h.id);
                break;
            }
        }
    }
    return true;
}

float textWidth(std::string_view text, float size) {
    float w = 0;
    for (unsigned char ch : text) {
        if (ch < 0x80) w += size * 0.55f;
        else if ((ch & 0xC0) != 0x80) w += size;
    }
    return w;
}

bool hookAt(std::uintptr_t va, void *detour, void *orig) {
    return pl::memory::hook(reinterpret_cast<pl::memory::FuncPtr>(at(va)), reinterpret_cast<pl::memory::FuncPtr>(detour),
                            reinterpret_cast<pl::memory::FuncPtr *>(orig)) == 0;
}

class BotMod {
public:
    static BotMod &instance() {
        static BotMod mod;
        return mod;
    }
    BotMod() : mSelf(*ll::mod::NativeMod::current()) {}
    [[nodiscard]] ll::mod::NativeMod &getSelf() const { return mSelf; }

    bool load() {
        if (const char *why = checkGameVersion()) {
            mStatus = std::string("TechKi 假人：") + why + "（已适配：" + supportedList() + "），没有启用";
        } else {
            const bool a = hookAt(gB->handle, reinterpret_cast<void *>(&handleDetour), &gOrigHandle);
            const bool b = hookAt(gB->onTick, reinterpret_cast<void *>(&tickDetour), &gOrigTick);
            const bool c = hookAt(gB->simDtor, reinterpret_cast<void *>(&simDtorDetour), &gOrigDtor);
            const bool d = hookAt(gB->playerDtor, reinterpret_cast<void *>(&playerDtorDetour), &gOrigPlayerDtor);
            mStatus = a && b && c && d ? "" : "TechKi 假人：有函数没挂上，可能用不了";
            pl::input::registerTouchCallback(&onTouch);
        }
        mSelf.getLogger().info("Bot: {}", mStatus.empty() ? "ok" : mStatus);
        if (!mStatus.empty()) notice(mStatus);
        return true;
    }

    bool enable() {
        const bool registered = pl::modmenu::ModuleBuilder(kModuleId, "TechKi 假人")
            .modId(mSelf.getId())
            .description((mStatus.empty() ? std::string() : mStatus + "\n") +
                         "在单人或自己开的世界里生成和操控假人。聊天里输 /bot 打开面板，/bot help 看指令。\n" + lamium::bot::helpText())
            .defaultEnabled(true)
            .onToggle([](std::string_view, bool on) { gEnabled.store(on); })
            .registerModule();
        if (!registered) mSelf.getLogger().warn("Mod Menu module not registered");
        mRunning = true;
        mWorker = std::thread([this] { drawLoop(); });
        return true;
    }

    bool disable() {
        mRunning = false;
        if (mWorker.joinable()) mWorker.join();
        pl::modmenu::unregisterModule(kModuleId);
        return true;
    }

private:
    using Cmd = pl::modmenu::DrawCommand;
    using CmdType = pl::modmenu::DrawCommandType;

    static void rect(std::vector<Cmd> &out, float x, float y, float w, float h, std::uint32_t color, float radius) {
        Cmd c;
        c.type = CmdType::RectFilled;
        c.x = x;
        c.y = y;
        c.w = w;
        c.h = h;
        c.color = color;
        c.x3 = radius;
        out.push_back(std::move(c));
    }
    static void text(std::vector<Cmd> &out, float x, float y, std::string s, std::uint32_t color, float size) {
        Cmd c;
        c.type = CmdType::Text;
        c.x = x;
        c.y = y;
        c.text = std::move(s);
        c.color = color;
        c.size = size;
        out.push_back(std::move(c));
    }

    // 在 gPanelMutex 里调用：画面板，同时记下每个按钮的位置给触摸用
    static void buildPanel(std::vector<Cmd> &out, float W, float H) {
        constexpr std::uint32_t kBg = 0xD8101418u, kBtn = 0xFF2A3340u, kOn = 0xFF2F7FD0u, kRed = 0xFF8A2A2Au,
                                kText = 0xFFFFFFFFu, kDim = 0xFFB8C0CCu;
        const float pw = std::min(W * 0.46f, 820.f);
        const float px = W - pw - 20.f, py = H * 0.10f;
        const float pad = 12.f, gap = 8.f;
        const float bh = std::clamp(H * 0.07f, 40.f, 72.f);
        const float fs = bh * 0.42f;
        gHits.clear();
        std::vector<Cmd> body;
        auto button = [&](float x, float y, float w, float h, const std::string &label, int id, std::uint32_t color) {
            rect(body, x, y, w, h, color, 8.f);
            const float f = std::min(fs, (w - 6.f) / std::max(1.f, textWidth(label, 1.f)));
            text(body, x + (w - textWidth(label, f)) / 2.f, y + h / 2.f + f * 0.36f, label, kText, f);
            gHits.push_back({x, y, w, h, id});
        };
        const PanelBot *sel = nullptr;
        for (const auto &b : gPanelBots)
            if (b.name == gSelected) sel = &b;
        if (!sel) gSelected = "all";

        float y = py + pad;
        // 标题 + 关闭
        text(body, px + pad, y + bh * 0.5f + fs * 0.36f, std::string("TechKi 假人 ") + kVersion, kDim, fs * 0.9f);
        button(px + pw - pad - bh * 1.8f, y, bh * 1.8f, bh * 0.85f, "关闭", kClose, kRed);
        y += bh * 0.85f + gap;
        // 选假人
        {
            float x = px + pad;
            auto chip = [&](const std::string &label, int id, bool on) {
                const float w = textWidth(label, fs) + 2 * pad;
                if (x + w > px + pw - pad) {
                    x = px + pad;
                    y += bh * 0.8f + gap;
                }
                button(x, y, w, bh * 0.8f, label, id, on ? kOn : kBtn);
                x += w + gap;
            };
            chip("全部", kSelAll, !sel);
            for (std::size_t i = 0; i < gPanelBots.size() && i < 20; ++i)
                chip(gPanelBots[i].name, kSelBot + int(i), sel == &gPanelBots[i]);
            chip("＋ 生成", kSpawn, false);
            y += bh * 0.8f + gap;
        }
        // 动作
        const float bw5 = (pw - 2 * pad - 4 * gap) / 5.f;
        auto row5 = [&](std::initializer_list<std::tuple<const char *, int, bool>> items) {
            float x = px + pad;
            for (const auto &[label, id, on] : items) {
                button(x, y, bw5, bh, label, id, id == kKill ? kRed : on ? kOn : kBtn);
                x += bw5 + gap;
            }
            y += bh + gap;
        };
        const bool atk = sel && sel->attack == 1, use = sel && sel->use == 1;
        row5({{"攻击", kAttack, false}, {"连续攻击", kAttackHold, atk}, {"使用", kUse, false}, {"连续使用", kUseHold, use},
              {"跳", kJump, false}});
        row5({{"前进", kFwd, false}, {"后退", kBack, false}, {"左移", kLeft, false}, {"右移", kRight, false},
              {"停下", kStop, false}});
        row5({{"传送到我", kTp, false}, {"看准星", kLook, false}, {"看我", kLookMe, false}, {"丢一组", kDrop, false},
              {"删除", kKill, false}});
        // 快捷栏
        {
            const float bw9 = (pw - 2 * pad - 8 * gap) / 9.f;
            float x = px + pad;
            for (int i = 0; i < 9; ++i) {
                button(x, y, bw9, bh * 0.8f, std::to_string(i + 1), kSlot + i, sel && sel->slot == i ? kOn : kBtn);
                x += bw9 + gap;
            }
            y += bh * 0.8f + gap;
        }
        // 状态
        std::string st;
        if (gPanelBots.empty()) {
            st = "还没有假人：点「＋ 生成」";
        } else if (!sel) {
            st = "对全部 " + std::to_string(gPanelBots.size()) + " 个假人操作";
        } else {
            auto rep = [](int every) {
                return every <= 0 ? std::string("关") : every == 1 ? std::string("连续") : "每" + std::to_string(every) + "刻";
            };
            st = sel->name + "：攻击 " + rep(sel->attack) + " · 使用 " + rep(sel->use) + " · 跳 " + rep(sel->jump) +
                 " · 第 " + std::to_string(sel->slot + 1) + " 格";
        }
        text(body, px + pad, y + fs * 1.0f, st, kDim, fs * 0.85f);
        y += fs * 1.4f + pad;

        gPanelRect[0] = px;
        gPanelRect[1] = py;
        gPanelRect[2] = pw;
        gPanelRect[3] = y - py;
        rect(out, px, py, pw, y - py, kBg, 14.f);
        for (auto &c : body) out.push_back(std::move(c));
    }

    void drawLoop() {
        using namespace std::chrono;
        bool shown = false;
        while (mRunning) {
            std::vector<std::string> lines;
            {
                std::lock_guard lock(gNoteMutex);
                const auto now = steady_clock::now();
                while (!gNotes.empty() && gNotes.front().second < now) gNotes.pop_front();
                for (const auto &n : gNotes) lines.push_back(n.first);
            }
            const bool panel = gPanelOpen.load();
            if (!lines.empty() || panel || shown) {
                std::vector<Cmd> cmds;
                const auto surface = pl::modmenu::getHudSurfaceSize();
                const float H = surface.height > 0 ? surface.height : 1080.0f;
                const float W = surface.width > 0 ? surface.width : 1920.0f;
                if (!lines.empty()) {
                    const float y0 = H * 0.42f;
                    rect(cmds, 12, y0 - 30, std::min(W * (panel ? 0.45f : 0.6f), 900.0f), 30.f * float(lines.size()) + 14.f,
                         0x99000000u, 10);
                    float y = y0;
                    for (auto &l : lines) {
                        text(cmds, 24, y, std::move(l), 0xFFFFE08Au, 24);
                        y += 30;
                    }
                }
                if (panel) {
                    std::lock_guard lock(gPanelMutex);
                    buildPanel(cmds, W, H);
                }
                pl::modmenu::submitDrawCommands(kModuleId, cmds);
                shown = !lines.empty() || panel;
            }
            std::this_thread::sleep_for(milliseconds(panel ? 50 : 100));
        }
        pl::modmenu::submitDrawCommands(kModuleId, {});
    }

    ll::mod::NativeMod &mSelf;
    std::string mStatus;
    std::atomic<bool> mRunning{false};
    std::thread mWorker;
};

}  // namespace

PL_REGISTER_MOD(BotMod, BotMod::instance())
