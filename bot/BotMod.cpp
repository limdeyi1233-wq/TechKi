// BotMod.cpp —— TechKi 假人：用游戏自带的 SimulatedPlayer（GameTest 用的模拟玩家）当假人。
//
// 只在单人 / 自己开的局域网世界里能用（服务器在自己手机上，才挂得到服务器那边的函数）。
// 地址按版本放在 versions/<版本>/Bot.h（每个安装包只编进自己那份，见 bot/BotData.h），对不上的版本一个 hook 都不装。
// 新版本用 tools/port_bot.py 找地址；下面列的是 1.26.66 的。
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
//   * SimulatedPlayer::simulate*：见 versions/1.26.66/Bot.h
//   * Player::setSelectedSlot(int) 0x102039d4（simulateSetItem 0xf42b5a8 里调的）
//   * Actor+0x1f0 → Level*；*(Actor+0x228) → 位置（玩家是眼睛高度）；*(Actor+0x238) → (pitch, yaw)
//   * Actor::getDimensionId 0xfd8344c；Actor 虚函数槽 22 = teleportTo（SimulatedPlayer 改写成先停导航）
//   * Player+0xbe2（一个字节）：是不是开这个世界的人。ServerPlayer 的构造函数第 7 个参数，存档写 “~local_player” 时问的也是它
#include <dlfcn.h>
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

#include "Worker.h"
#include "bot/BotCommand.h"
#include "bot/BotData.h"
#include "game/Hooks.h"
#include "versions/Games.h"
#include "versions/Loaded.h"

namespace {
using lamium::game::guarded;
using lamium::game::original;

using techki::bot::Build;
using techki::bot::Inlined;

constexpr const char *kVersion = "1.5.1";
constexpr const char *kModuleId = "techki.bot";

constexpr float kEyeHeight = 1.62f;

const Build *gB = nullptr;  // 正在运行的版本的地址；空：没适配，什么都没挂
std::uintptr_t gBase = 0;
std::uintptr_t at(std::uintptr_t va) { return gBase + va; }

template <class R, class... A>
R call(std::uintptr_t va, A... a) {
    return reinterpret_cast<R (*)(A...)>(at(va))(a...);
}

/** 选出正在运行的版本的地址；这个安装包里没有就返回原因（给玩家看），一个 hook 都不装。 */
std::string checkGameVersion() {
    const auto game = techki::loadedGame();
    std::string have;
    for (const auto *b : techki::bot::packagedBuilds()) {
        if (game.is(b->buildId, b->noteVa)) {
            gB = b;
            gBase = game.bias;
            return {};
        }
        have += (have.empty() ? "" : "、") + std::string(b->version);
    }
    return techki::wrongPackageText(have, techki::gameNameOf(game.buildId));
}

// ---- 屏幕提示（服务器线程写，绘制线程读）----
std::mutex gNoteMutex;
std::deque<std::pair<std::string, std::chrono::steady_clock::time_point>> gNotes;

void notice(const std::string &s, int seconds = 8) {
    std::lock_guard lock(gNoteMutex);
    std::size_t i = 0;
    while (i <= s.size()) {  // 多行拆开
        const std::size_t j = s.find('\n', i);
        const std::size_t end = j == std::string::npos ? s.size() : j;
        gNotes.emplace_back(s.substr(i, end - i), std::chrono::steady_clock::now() + std::chrono::seconds(seconds));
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
/** 开这个世界的人（在这台设备上玩的），不是加入进来的朋友。 */
bool isHosting(void *player) { return field<std::uint8_t>(player, gB->hosting) == 1; }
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
std::vector<std::string> gLeft;  // 析构了的假人，下一刻再说「离开了」：关世界时一起析构的不用说
bool gClosing = false;           // 你自己也析构了：世界关了

void pruneDead() {
    std::erase_if(gBots, [](const Bot &b) { return b.player == nullptr; });
}

Bot *findBot(std::string_view name) {
    for (auto &b : gBots)
        if (b.player && b.name == name) return &b;
    return nullptr;
}

// ---- 面板：/bot 打开。触摸在界面线程、绘制在绘制线程，指令排队到服务器线程（onTick）执行 ----
std::atomic<void *> gHost{nullptr};  // 你自己（ServerPlayer*）：发过 /bot 以后才知道，析构时清空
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
std::size_t gChipFrom = 0, gChipNext = 0;  // 假人多了一页放不下：这一页、下一页从第几个开始
float gPanelRect[4] = {0, 0, 0, 0};

// ---- hook ----
using HandleFn = void (*)(void *snh, void *netId, void *packet);
HandleFn gOrigHandle = nullptr;
using TickFn = void (*)(void *snh);
TickFn gOrigTick = nullptr;
using DtorFn = void *(*)(void *self);
DtorFn gOrigDtor = nullptr;
std::atomic<bool> gEnabled{true};  // 模组菜单里的开关
std::atomic<bool> gActive{false};  // enable() 到 disable() 之间
bool working() { return gEnabled.load(std::memory_order_relaxed) && gActive.load(std::memory_order_relaxed); }

void *simDtorDetour(void *self) {
    guarded("假人离开", [&] {
        std::lock_guard lock(gBotMutex);
        for (auto &b : gBots) {
            if (b.player == self) {
                b.player = nullptr;
                gLeft.push_back(b.name);
            }
        }
    });
    return original(gOrigDtor)(self);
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

// 在一个假人身上做一条指令（Spawn/List/Help 不走这里）。返回接在名字后面的一句话，空的不说。
std::string apply(Bot &b, const lamium::bot::Command &c, void *host) {
    using lamium::bot::Verb;
    void *p = b.player;
    if (!p) return {};
    switch (c.verb) {
    case Verb::Kill:
        stopAll(b);
        if (b.player) {
            void *dying = b.player;
            b.player = nullptr;  // 先从列表里拿掉（析构可能马上来，也可能晚一点）
            call<void>(gB->disconnect, dying);
        }
        return " 已删除";
    case Verb::Tp: {
        if (!host) return {};
        // teleportTo 不换维度：你在别的维度时会把它放到它那个维度的同一坐标（可能卡在方块里或掉进虚空）
        if (dimensionOf(p) != dimensionOf(host))
            return " 在别的维度，传送不过来：kill 掉再在这边 spawn，或者让它走传送门";
        const Vec3 eye = actorPos(host);
        auto **vt = *reinterpret_cast<void ***>(p);
        using TpFn = void (*)(void *, const Vec3 *, bool, int, int, bool);
        reinterpret_cast<TpFn>(vt[gB->teleportSlot])(p, &eye, true, 0, 1, false);
        return " 传送到你这";
    }
    case Verb::Look:
        if (!host) return {};
        lookLikeHost(p, host);
        return " 看向你看的方向";
    case Verb::LookMe:
        if (!host) return {};
        lookAt(p, actorPos(host));
        return " 看着你";
    case Verb::Attack:
        b.attackEvery = std::max(0, c.interval);
        if (c.interval == 0) call<bool>(gB->attack, p);
        return "：攻击 " + repeatText(c.interval);
    case Verb::Use:
        b.useEvery = std::max(0, c.interval);
        if (c.interval == 0) doUse(b);
        return "：使用 " + repeatText(c.interval);
    case Verb::Jump:
        b.jumpEvery = std::max(0, c.interval);
        if (c.interval == 0) call<bool>(gB->jump, p);
        return "：跳 " + repeatText(c.interval);
    case Verb::Stop:
        stopAll(b);
        return " 停下了";
    case Verb::Move: {
        const Vec3 dir{c.moveX, 0.f, c.moveZ};
        localMove(p, dir);
        return std::string("：一直往") + (c.moveZ > 0 ? "前" : c.moveZ < 0 ? "后" : c.moveX > 0 ? "左" : "右") + "走";
    }
    case Verb::Slot:
        b.slot = c.slot;
        call<void *>(gB->setSelectedSlot, p, c.slot);
        return " 拿第 " + std::to_string(c.slot + 1) + " 格";
    case Verb::Drop:
        return dropSelected(p) ? " 丢掉了手上这一组" : " 手上没有东西可丢";
    case Verb::DropAll:
        for (int i = 0; i < 9 && b.player; ++i) {
            call<void *>(gB->setSelectedSlot, b.player, i);
            if (b.player) dropSelected(b.player);
        }
        if (b.player) call<void *>(gB->setSelectedSlot, b.player, b.slot);
        return " 把快捷栏丢光了";
    case Verb::Respawn:
        return respawn(p) ? " 复活了" : " 没死，不用复活";
    default:
        return {};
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
        for (const auto &b : gBots) s += (&b == &gBots.front() ? "" : "  ") + b.name;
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
        std::vector<std::pair<std::string, std::vector<std::string>>> said;  // 一样的话合在一起说
        for (std::size_t i = 0; i < gBots.size(); ++i) {
            const std::string name = gBots[i].name, s = apply(gBots[i], c, host);
            if (s.empty()) continue;
            const auto it = std::find_if(said.begin(), said.end(), [&](const auto &e) { return e.first == s; });
            if (it == said.end()) said.push_back({s, {name}});
            else it->second.push_back(name);
        }
        for (const auto &[s, names] : said) {
            std::string who;
            for (const auto &n : names) who += (who.empty() ? "" : "、") + n;
            if (said.size() == 1 && names.size() > 1) who = "全部 " + std::to_string(names.size()) + " 个";
            notice("假人 " + who + s);
        }
        return;
    }
    Bot *b = findBot(c.target);
    if (!b) {
        notice("假人：没有叫 " + c.target + " 的（/bot list 看看）");
        return;
    }
    if (const auto s = apply(*b, c, host); !s.empty()) notice("假人 " + c.target + s);
}

/** 朋友发的指令里，回答只能给他看的那些：我们只能画在你的屏幕上，所以还给游戏（他会看到「未知命令」）。 */
bool onlyAnswers(lamium::bot::Verb v) {
    using lamium::bot::Verb;
    return v == Verb::Panel || v == Verb::Help || v == Verb::List || v == Verb::Bad;
}

/** 发来的是 /bot 指令：照做，返回 true（不交给游戏，免得提示「未知命令」）。 */
bool handleCommand(void *snh, void *netId, void *packet) {
    std::string text;
    if (!readStdString(static_cast<const char *>(packet) + gB->cmdOff, text)) return false;
    const auto c = lamium::bot::parse(text);
    if (c.verb == lamium::bot::Verb::None) return false;
    using GetPlayerFn = void *(*)(void *, void *, std::uint8_t);
    const auto sub = *(static_cast<const std::uint8_t *>(packet) + gB->subOff);
    void *who = reinterpret_cast<GetPlayerFn>(at(gB->getServerPlayer))(snh, netId, sub);
    const bool mine = who && isHosting(who);  // 朋友在你的世界里也能发：面板和「我」只认你自己
    if (mine) gHost.store(who);
    if (!mine && who && onlyAnswers(c.verb)) return false;
    runCommand(snh, who, c);
    return true;
}

void handleDetour(void *snh, void *netId, void *packet) {
    if (working() && snh && packet && guarded("指令", false, [&] { return handleCommand(snh, netId, packet); })) return;
    original(gOrigHandle)(snh, netId, packet);
}

void afterTick(void *snh) {
    std::lock_guard lock(gBotMutex);
    ++gTick;
    if (!gClosing)
        for (const auto &name : gLeft) notice("假人 " + name + " 离开了");
    gLeft.clear();
    gClosing = false;
    std::vector<lamium::bot::Command> queued;
    {
        std::lock_guard panel(gPanelMutex);
        queued.swap(gPanelQueue);
    }
    for (const auto &c : queued)
        if (void *host = gHost.load()) runCommand(snh, host, c);
    pruneDead();
    const bool on = working();  // 关掉时不再连续动作，假人还在
    for (std::size_t i = 0; on && i < gBots.size(); ++i) {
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

void tickDetour(void *snh) {
    original(gOrigTick)(snh);
    guarded("假人动作", [&] { afterTick(snh); });
}

// 自己（发 /bot 的玩家）没了：退出世界之类，面板收起，不再用这个指针
DtorFn gOrigPlayerDtor = nullptr;
void *playerDtorDetour(void *self) {
    if (isHosting(self)) {
        std::lock_guard lock(gBotMutex);
        gClosing = true;
    }
    void *expected = self;
    if (gHost.compare_exchange_strong(expected, nullptr)) {
        gPanelOpen.store(false);
        std::lock_guard panel(gPanelMutex);
        gPanelBots.clear();
        gPanelQueue.clear();
    }
    return original(gOrigPlayerDtor)(self);
}

// ---- 面板按钮 ----
enum PanelId {
    kClose = 1, kSpawn, kSelAll, kAttack, kAttackHold, kUse, kUseHold, kJump, kFwd, kBack, kLeft, kRight, kStop,
    kTp, kLook, kLookMe, kDrop, kKill, kJumpHold, kRespawn, kDropAll, kMore,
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
    if (id == kMore) {
        gChipFrom = gChipNext;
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
    case kJumpHold: toggle(Verb::Jump, sel ? sel->jump : 0); break;
    case kRespawn: c.verb = Verb::Respawn; break;
    case kDropAll: c.verb = Verb::DropAll; break;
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
    enum { kDown = 0, kUp = 1, kCancel = 3, kPointerDown = 5, kPointerUp = 6 };  // MotionEvent.ACTION_…
    const int action = e.action & 0xff;
    const std::uint32_t finger = e.pointerId >= 0 && e.pointerId < 32 ? 1u << e.pointerId : 0;
    std::lock_guard lock(gPanelMutex);
    // 在面板上按下的手指（每根一位）：只吞这些，直到抬起。从摇杆、视角那边滑过来的一直是游戏的，
    // 不然游戏收不到抬手，会一直走、一直挖。
    static std::uint32_t mine = 0;
    if (action == kDown) mine = 0;
    if (action == kDown || action == kPointerDown) {
        const float *r = gPanelRect;
        if (!gPanelOpen.load(std::memory_order_relaxed) || e.x < r[0] || e.y < r[1] || e.x > r[0] + r[2] || e.y > r[1] + r[3])
            return false;  // 面板外面照常给游戏
        mine |= finger;
        for (const auto &h : gHits) {
            if (e.x >= h.x && e.y >= h.y && e.x <= h.x + h.w && e.y <= h.y + h.h) {
                panelPress(h.id);
                break;
            }
        }
        return true;
    }
    if (action == kCancel) {  // 整个手势作废，游戏的手指也是
        mine = 0;
        return false;
    }
    const bool held = (mine & finger) != 0;
    if (action == kUp || action == kPointerUp) mine &= ~finger;
    return held;
}

float textWidth(std::string_view text, float size) {
    float w = 0;
    for (unsigned char ch : text) {
        if (ch < 0x80) w += size * 0.55f;
        else if ((ch & 0xC0) != 0x80) w += size;
    }
    return w;
}

/** 一行放不下的分成几行，能在空格处断开就在空格处断开。 */
std::vector<std::string> wrapText(const std::string &s, float width, float size) {
    std::vector<std::string> out;
    std::string line;
    std::size_t space = std::string::npos;  // 这一行里最后一个空格
    for (std::size_t i = 0; i < s.size();) {
        std::size_t n = 1;
        while (i + n < s.size() && (static_cast<unsigned char>(s[i + n]) & 0xC0) == 0x80) ++n;
        const std::string ch = s.substr(i, n);
        i += n;
        if (!line.empty() && textWidth(line + ch, size) > width) {
            std::string rest;
            if (ch != " " && space != std::string::npos && space > 0) {
                rest = line.substr(space + 1);
                line.resize(space);
            }
            out.push_back(std::move(line));
            line = std::move(rest);
            space = std::string::npos;
            if (ch == " ") continue;
        }
        if (ch == " ") space = line.size();
        line += ch;
    }
    out.push_back(std::move(line));
    return out;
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
        if (const auto why = checkGameVersion(); !why.empty()) {
            mStatus = "TechKi 假人：" + why;
        } else {
            const bool a = hookAt(gB->handle, reinterpret_cast<void *>(&handleDetour), &gOrigHandle);
            const bool b = hookAt(gB->onTick, reinterpret_cast<void *>(&tickDetour), &gOrigTick);
            const bool c = hookAt(gB->simDtor, reinterpret_cast<void *>(&simDtorDetour), &gOrigDtor);
            const bool d = hookAt(gB->playerDtor, reinterpret_cast<void *>(&playerDtorDetour), &gOrigPlayerDtor);
            mStatus = a && b && c && d ? "" : "TechKi 假人：有函数没挂上，可能用不了";
            pl::input::registerTouchCallback(
                [](const pl::input::TouchEvent &e) { return guarded("触摸", false, [&] { return onTouch(e); }); });
        }
        mSelf.getLogger().info("Bot: {}", mStatus.empty() ? "ok" : mStatus);
        if (!mStatus.empty()) notice(mStatus, 60);  // 游戏还在加载，显示久一点
        return true;
    }

    bool enable() {
        const bool registered = pl::modmenu::ModuleBuilder(kModuleId, "TechKi 假人")
            .modId(mSelf.getId())
            .description((mStatus.empty() ? std::string() : mStatus + "\n") +
                         "在单人或自己开的世界里生成和操控假人。聊天里输 /bot 打开面板，/bot help 看指令。\n" + lamium::bot::helpText())
            .defaultEnabled(true)
            .onToggle([](std::string_view, bool on) {
                gEnabled.store(on);
                if (!on) gPanelOpen.store(false);
            })
            .registerModule();
        if (!registered) mSelf.getLogger().warn("Mod Menu module not registered");
        gActive = true;
        static std::once_flag exitOnce;
        std::call_once(exitOnce, [] { std::atexit([] { instance().mWorker.stopAtExit(); }); });
        mWorker.start([this] { drawLoop(); });
        return true;
    }

    bool disable() {
        gActive = false;
        gPanelOpen = false;  // 画面没了，不能再吞那一块的触摸
        mWorker.stop();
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

    static float panelWidth(float W) { return std::min(W * 0.46f, 820.f); }
    static float panelLeft(float W) { return W - panelWidth(W) - 20.f; }

    // 在 gPanelMutex 里调用：画面板，同时记下每个按钮的位置给触摸用
    static void buildPanel(std::vector<Cmd> &out, float W, float H) {
        constexpr std::uint32_t kBg = 0xD8101418u, kBtn = 0xFF2A3340u, kOn = 0xFF2F7FD0u, kRed = 0xFF8A2A2Au,
                                kText = 0xFFFFFFFFu, kDim = 0xFFB8C0CCu;
        const float pw = panelWidth(W);
        const float px = panelLeft(W), py = H * 0.10f;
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
        // 选假人：最多三行，放不下的翻页（下面的按钮不能挤出屏幕）
        {
            const float left = px + pad, right = px + pw - pad;
            float x = left;
            int row = 0;
            auto width = [&](const std::string &label) { return std::min(textWidth(label, fs) + 2 * pad, right - left); };
            auto fits = [&](float w) { return x + w <= right || x == left; };
            auto chip = [&](const std::string &label, int id, bool on) {
                const float w = width(label);
                if (!fits(w)) {
                    x = left;
                    ++row;
                }
                button(x, y + float(row) * (bh * 0.8f + gap), w, bh * 0.8f, label, id, on ? kOn : kBtn);
                x += w + gap;
            };
            const float tail = width("更多") + gap + width("＋ 生成");
            const std::size_t n = std::min<std::size_t>(gPanelBots.size(), kSlot - kSelBot);
            if (gChipFrom >= n) gChipFrom = 0;
            chip("全部", kSelAll, !sel);
            std::size_t i = gChipFrom;
            for (; i < n; ++i) {
                const float w = width(gPanelBots[i].name);
                if (row == 2 && x + w + gap + tail > right && x != left) break;    // 最后一行留出「更多」「＋ 生成」
                if (row == 1 && !fits(w) && left + w + gap + tail > right) break;  // 换到最后一行也放不下
                chip(gPanelBots[i].name, kSelBot + int(i), sel == &gPanelBots[i]);
            }
            gChipNext = i < n ? i : 0;
            if (gChipFrom > 0 || i < n) chip("更多", kMore, false);
            chip("＋ 生成", kSpawn, false);
            y += float(row + 1) * (bh * 0.8f + gap);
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
        const bool atk = sel && sel->attack == 1, use = sel && sel->use == 1, jmp = sel && sel->jump == 1;
        row5({{"攻击", kAttack, false}, {"连续攻击", kAttackHold, atk}, {"使用", kUse, false}, {"连续使用", kUseHold, use},
              {"跳", kJump, false}});
        row5({{"前进", kFwd, false}, {"后退", kBack, false}, {"左移", kLeft, false}, {"右移", kRight, false},
              {"停下", kStop, false}});
        row5({{"传送到我", kTp, false}, {"看准星", kLook, false}, {"看我", kLookMe, false}, {"丢一组", kDrop, false},
              {"删除", kKill, false}});
        {
            const float bw3 = (pw - 2 * pad - 2 * gap) / 3.f;
            float x = px + pad;
            for (const auto &[label, id, on] : std::initializer_list<std::tuple<const char *, int, bool>>{
                     {"连续跳", kJumpHold, jmp}, {"复活", kRespawn, false}, {"丢光快捷栏", kDropAll, false}}) {
                button(x, y, bw3, bh * 0.8f, label, id, on ? kOn : kBtn);
                x += bw3 + gap;
            }
            y += bh * 0.8f + gap;
        }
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
        bool shown = false;
        while (mWorker.running()) {
            try {
                shown = draw(shown);
            } catch (const std::exception &e) {  // 比如内存不够：这一次不画，游戏照常
                guarded("画面", [&] { mSelf.getLogger().error("Draw: {}", e.what()); });
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(gPanelOpen.load() ? 50 : 100));
        }
        pl::modmenu::submitDrawCommands(kModuleId, {});
    }

    /** 画提示和面板；shown：上一次画了东西（没了要擦掉）。返回这一次画没画。 */
    bool draw(bool shown) {
        if (const auto what = lamium::game::takeHookError(); !what.empty() && what != mFailure) {
            mFailure = what;
            mSelf.getLogger().error("Hook: {}", what);
            notice("假人：有一步没做成：" + what);
        }
        std::vector<std::string> lines;
        {
            std::lock_guard lock(gNoteMutex);
            const auto now = std::chrono::steady_clock::now();
            while (!gNotes.empty() && gNotes.front().second < now) gNotes.pop_front();
            for (const auto &n : gNotes) lines.push_back(n.first);
        }
        const bool panel = gPanelOpen.load();
        if (lines.empty() && !panel && !shown) return false;
        std::vector<Cmd> cmds;
        const auto surface = pl::modmenu::getHudSurfaceSize();
        const float H = surface.height > 0 ? surface.height : 1080.0f;
        const float W = surface.width > 0 ? surface.width : 1920.0f;
        if (!lines.empty()) {
            const float size = std::clamp(H * 0.026f, 24.f, 48.f), step = size * 1.25f;  // 高分屏上 24 太小
            const float y0 = H * 0.42f;
            const float room = (panel ? panelLeft(W) - 24.f : W - 24.f) - 12.f;  // 不伸到面板下面
            std::vector<std::string> rows;
            for (const auto &l : lines)
                for (auto &r : wrapText(l, room - 24.f, size)) rows.push_back(std::move(r));
            const std::size_t most = std::size_t(std::max(1.f, (H - y0) / step));
            if (rows.size() > most) rows.erase(rows.begin(), rows.end() - std::ptrdiff_t(most));
            float w = 0;
            for (const auto &r : rows) w = std::max(w, textWidth(r, size) + 24.f);
            rect(cmds, 12, y0 - step, std::min(w, room), step * float(rows.size()) + size * 0.6f, 0x99000000u, 10);
            float y = y0;
            for (auto &r : rows) {
                text(cmds, 24, y, std::move(r), 0xFFFFE08Au, size);
                y += step;
            }
        }
        if (panel) {
            std::lock_guard lock(gPanelMutex);
            buildPanel(cmds, W, H);
        }
        pl::modmenu::submitDrawCommands(kModuleId, cmds);
        return !lines.empty() || panel;
    }

    ll::mod::NativeMod &mSelf;
    std::string mStatus;
    std::string mFailure;  // 上次说过的出错原因，一样的不再说
    lamium::Worker mWorker;
};

}  // namespace

PL_REGISTER_MOD(BotMod, BotMod::instance())
