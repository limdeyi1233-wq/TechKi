// SoulFreecam.cpp —— 灵魂出窍（自由视角），并入自 SoulFreecam 0.8.1（同一作者的独立模组）。
//
// 只用到下面这些【逆向确认】的接口（libminecraftpe.so 1.26.66，
// MD5 91f59829cceb47e82020ac5e471591b2，见 docs/灵魂出窍.md）：
//   * UpdatePlayerFromCamera (VA 0x8a42900)：每帧按相机朝向转玩家
//     参数 x0 = 当前激活相机的 Camera，x2 = 玩家
//     定位方式（优先）：RTTI 接口
//       StrictTickingSystemFunctionAdapter<&UpdatePlayerFromCameraSystemUtil::
//       _tickUpdatePlayerFromCamera> 的 vtable 槽 6（tick，VA 0x8a7adb0），
//       tick 内部 3 次 BL 到 UpdatePlayerFromCamera；在这些 BL 目标里就地比对签名选出它。
//     兜底：全库扫字节签名（唯一命中），两条路结果会互相核对。
//   * x0 实际是 MinecraftCamera::CameraComponent（entt 里每个 0x118 字节）
//   * +0x28：朝向四元数 (x,y,z,w)
//   * +0x38：位置 vec3 —— 游戏自己的 CameraFlyMoveSystem（0x11e73fec 起）就是
//     pos(+0x38) += rotate(quat(+0x28), 方向) * 速度 * dt，和我们要做的一模一样
//     （v0.2.0 猜的 +0x18 是错的，真机上校验一直 0/30）
//   * /fc 指令：hook LoopbackPacketSender vtable 槽 3（send(Packet&)），
//     拦下 getId()==0x4d（CommandRequestPacket）且内容是 /fc 的包，不发给服务器
//
// 灵魂出窍时：
//   * 跳过原函数 → 身体不再跟着视角转，留在原地
//   * 把灵魂坐标写进 CameraComponent+0x38 → 画面离开身体
//   * 再输 /fc：灵魂平滑飞回出窍时的位置，到了才恢复身体控制；飞回途中再输 /fc 可以接着飞
//   * 旁观者式操作：摇杆 / 跳 / 潜行 驱动灵魂，身体不动，滑屏转视角
//     输入来自 MoveInputComponent，取法和游戏自带飞行相机完全一样：
//       CameraAPI vtable 槽 8（0x8a3d730）第一个 BL = getMoveInput(ClientInstance&)（0xa429c68）
//       组件 +0x24/+0x28 = 移动向量，+0x00 位集：bit7 跳，bit0 潜行
//     读完把这些清零，身体就收不到移动输入
//     v0.6.0：清零挪到 ClientInputUpdateSystemInternal（唯一写移动向量的系统）tick 之后，
//     在 UpdatePlayerFromCamera 里清太晚，身体已经走了
//     ClientInstance 指针来自 hook ClientInstance vtable 槽 24（update）
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include <cerrno>
#include <sys/mman.h>
#include <unistd.h>

#include <pl/memory/Hook.hpp>
#include <pl/memory/Patch.hpp>
#include <pl/memory/Signature.hpp>
#include <pl/memory/Vtable.hpp>

#include "game/SoulFreecam.h"
#include "game/LibFile.h"
#include "game/SoulLogic.h"

namespace lamium::game::soulcam {

namespace {

constexpr std::string_view kLib = "libminecraftpe.so";

// UpdatePlayerFromCamera，1.26.66 唯一命中（VA 0x8a42900）
constexpr std::string_view kSigUpdatePlayerFromCamera =
    "? ? ? D1 ? ? ? FD ? ? ? A9 ? ? ? F9 ? ? ? A9 ? ? ? A9 ? ? ? 91 "
    "54 D0 3B D5 ? ? ? 52";

// UpdatePlayerFromCamera 系统适配器的 RTTI 名（typeinfo 0x13793… 处的 name 字符串）
constexpr std::string_view kAdapterRtti =
    "34StrictTickingSystemFunctionAdapterIXadL_ZN32UpdatePlayerFromCameraSystemUtil"
    "27_tickUpdatePlayerFromCameraERK5ViewTI19StrictEntityContextJKN15MinecraftCamera"
    "15CameraComponentE8OptionalIKN13VanillaCamera31UpdatePlayerFromCameraComponentEES6_"
    "IKNS3_28RedirectCameraInputComponentEE7IncludeIJNS3_21ActiveCameraComponentEEEEERKS1_"
    "IS2_JS5_S9_SE_IJNS3_27DefaultInputCameraComponentEEEEERK14OptionalGlobalI29Camera"
    "ClientInstanceComponentEEEJEE";
constexpr std::size_t kAdapterTickSlot = 6;
constexpr std::size_t kTickScanBytes = 0x880;  // tick 函数长度（0x8a7adb0..0x8a7b630）

constexpr std::size_t kCameraPos = 0x38;  // CameraFlyMoveSystem 确认
constexpr std::size_t kCameraRot = 0x28;  // 已确认

// ---- 移动输入（逆向接口）----
constexpr std::string_view kClientInstanceRtti = "14ClientInstance";
constexpr std::size_t kClientUpdateSlot = 24;
constexpr std::string_view kCameraApiRtti = "9CameraAPI";
constexpr std::size_t kCameraApiFlyInputSlot = 8;
constexpr std::size_t kMoveInputFlags = 0x00;
constexpr std::size_t kMoveInputVec = 0x24;
constexpr unsigned kBitJump = 7;
constexpr unsigned kBitSneak = 0;
// MoveInputComponent+0x60：16 位一组的「派生」标志（写 0xbd82618 / 读 0xbd825f8，基址 +0x60）。
// ClientInputUpdateSystemInternal 里：原始位 7 或 0x11 → 派生位 2；原始位 0 或 0x12 → 派生位 3
// （0x9c54678..0x9c546d4）。身体的跳/潜行读的是派生位，所以这两个也要清。
constexpr std::size_t kMoveInputDerived = 0x60;
constexpr unsigned kDerivedJump = 2;
constexpr unsigned kDerivedSneak = 3;
// 派生位 2..5 每 tick 开头都被清掉再重算（0x9c544f8..0x9c54534），清掉它们只影响本 tick
constexpr std::uint16_t kDerivedMoveBits = 0x3c;
// +0x04/+0x08 原始摇杆；+0x00 原始按键位。两者每 tick 都由 ClientInputUpdateSystemInternal
// 从输入源整段拷进来（0x9c544c8: str w8,[x19]；0x9c544d0: stur d0,[x19,#4]），清了下一 tick 会重写。
// 位 0x11/0x12 和 7/0 一样映射到派生位 2/3（上升/下降），也一起清。
constexpr std::size_t kMoveInputRaw = 0x04;
constexpr unsigned kBitUp = 0x11;
constexpr unsigned kBitDown = 0x12;
// v0.8.0 疾跑：玩家输入打包函数 0x9c0e6c0 把原始位逐个转成公开协议的 PlayerAuthInput 标志：
//   原始位 0x11→Ascend(0)、0x12→Descend(1)、7→JumpDown(3)、8→SprintDown(4)、0→SneakDown(9)，
//   派生位 1→Sprinting(20)、2→WantUp(16)、3→WantDown(17)（0x9c0e6d8..0x9c0e994）。
//   所以原始位 8 = 按着疾跑，派生位 1 = 正在疾跑。原始位 8 也是每 tick 整段拷入的，清了不影响状态。
constexpr unsigned kBitSprintDown = 8;
constexpr unsigned kDerivedSprinting = 1;
constexpr std::uint32_t kRawMoveBits =
    (1u << kBitJump) | (1u << kBitSneak) | (1u << kBitUp) | (1u << kBitDown) | (1u << kBitSprintDown);
// 唯一写移动向量 +0x24/+0x28 的系统（0x9c54674: stp s0, s1, [x19, #0x24]）。
// 它的 tick（vtable 槽 6，0x9c50cd4）跑完立刻把输入取走并清零，后面所有身体移动系统读到的都是 0。
constexpr std::string_view kInputUpdateRtti = "31ClientInputUpdateSystemInternal";
constexpr std::size_t kInputUpdateTickSlot = 6;

// 在某个地址上就地比对字节签名（"?" 为通配），不扫整个库
bool matchesAt(std::uintptr_t addr, std::string_view sig) {
    const auto *p = reinterpret_cast<const std::uint8_t *>(addr);
    std::size_t i = 0, k = 0;
    while (i < sig.size()) {
        while (i < sig.size() && sig[i] == ' ') ++i;
        if (i >= sig.size()) break;
        if (sig[i] == '?') {
            ++i;
        } else {
            const unsigned v = static_cast<unsigned>(std::strtoul(std::string(sig.substr(i, 2)).c_str(), nullptr, 16));
            if (p[k] != v) return false;
            i += 2;
        }
        ++k;
    }
    return true;
}

// 函数开头 bytes 字节内第一条 BL 的目标（没有就 0）
std::uintptr_t firstBlTarget(std::uintptr_t fn, std::size_t bytes) {
    const auto *code = reinterpret_cast<const std::uint32_t *>(fn);
    for (std::size_t i = 0; i < bytes / 4; ++i) {
        const std::uint32_t insn = code[i];
        if ((insn >> 26) != 0x25) continue;
        std::int64_t imm = insn & 0x3FFFFFF;
        if (imm & 0x2000000) imm -= 0x4000000;
        return fn + i * 4 + static_cast<std::uintptr_t>(imm * 4);
    }
    return 0;
}

// tick 函数里所有 BL 的目标中（跳过只有一条 B 的跳板），找出符合签名的那个。
// 正常只会有 1 个；0 个或多个都视为失败。
std::uintptr_t findCalleeInTick(std::uintptr_t fn, std::size_t bytes, std::string_view sig) {
    std::uintptr_t found = 0;
    const auto *code = reinterpret_cast<const std::uint32_t *>(fn);
    for (std::size_t i = 0; i < bytes / 4; ++i) {
        const std::uint32_t insn = code[i];
        if ((insn >> 26) != 0x25) continue;  // BL imm26
        std::int64_t imm = insn & 0x3FFFFFF;
        if (imm & 0x2000000) imm -= 0x4000000;
        const std::uintptr_t target = fn + i * 4 + static_cast<std::uintptr_t>(imm * 4);
        if ((*reinterpret_cast<const std::uint32_t *>(target) >> 26) == 0x05) continue;  // 跳板
        if (!matchesAt(target, sig)) continue;
        if (found && found != target) return 0;  // 不唯一
        found = target;
    }
    return found;
}

using UpdatePlayerFromCameraFn = void (*)(void *camera, void *a1, void *player);
UpdatePlayerFromCameraFn gOrig = nullptr;
std::uintptr_t gTarget = 0;
const char *gTargetSource = "none";

// ---- 会写 CameraComponent 的相机系统（RTTI 父类 Write<> 里含 CameraComponent）----
// v0.3.0 真机：/fc 生效但画面不动 —— 说明 UpdatePlayerFromCamera 之后还有系统
// 按身体位置重算了 +0x38。所以在这些系统的 tick（vtable 槽 6）之后再把灵魂坐标写回去，
// 哪个系统最后跑，最终都是我们的值。
constexpr const char *kCameraWriterRtti[] = {
    // CameraBobSystem::tick  (tick 0x8a622c4)
    "34StrictTickingSystemFunctionAdapterIXadL_ZN15CameraBobSystem4tickERK5ViewTI19StrictEntity"
    "ContextJ7IncludeIJN13VanillaCamera18CameraBobComponentEEEN15MinecraftCamera15CameraCompone"
    "ntENS7_21CameraAttachComponentEEERK14OptionalGlobalI18CameraAPIComponentERKSD_I25VanillaCa"
    "meraAPIComponentEEEJEE",
    // CameraSetPositionSystem::cameraSetPosSystem  (tick 0x11e87a38)
    "34StrictTickingSystemFunctionAdapterIXadL_ZN23CameraSetPositionSystem18cameraSetPosSystemE"
    "RK5ViewTI19StrictEntityContextJKN15MinecraftCamera31CameraAdjustedPositionComponentENS3_15"
    "CameraComponentEEERKS1_IS2_JNS3_21CameraTargetComponentES6_NS3_32TargetCameraOrientationCo"
    "mponentEEEEEJEE",
    // CameraShakeApplyToCameraSystemUtil::_tickCameraShakeApplyToCamera  (tick 0x11e8bda4)
    "34StrictTickingSystemFunctionAdapterIXadL_ZN34CameraShakeApplyToCameraSystemUtil29_tickCam"
    "eraShakeApplyToCameraERK5ViewTI19StrictEntityContextJ7IncludeIJN15MinecraftCamera21ActiveC"
    "ameraComponentEEEKNS4_27CameraShakeSupportComponentEEERKS1_IS2_JS3_IJNS4_19GameCameraCompo"
    "nentEEENS4_15CameraComponentEEERK14OptionalGlobalI18CameraAPIComponentEEEJEE",
    // CameraSplineSystem::_tick  (tick 0x11e8d5a8)
    "34StrictTickingSystemFunctionAdapterIXadL_ZN18CameraSplineSystem5_tickERK5ViewTI19StrictEn"
    "tityContextJ7ExcludeIJN15MinecraftCamera29CameraSetUpAnimationComponentEEE7IncludeIJNS4_33"
    "CameraCalculateAnimationComponentENS4_15CameraComponentENS4_25StationaryCameraComponentEEE"
    "NS4_28CameraAnimationDataComponentENS4_31CameraAnimationStorageComponentEEERKS1_IS2_JS6_S7"
    "_IJS8_SA_EES9_SC_EERKS1_IS2_JS7_IJS5_EESC_SD_EERK14EntityModifierIJS5_S8_EERKSP_IJS8_SD_EE"
    "RK14OptionalGlobalINS4_19CameraTimeComponentEEEEJEE",
    // CameraTargetSystem::cameraTargetSystem  (tick 0x11e92808)
    "34StrictTickingSystemFunctionAdapterIXadL_ZN18CameraTargetSystem18cameraTargetSystemERK5Vi"
    "ewTI19StrictEntityContextJ7IncludeIJN15MinecraftCamera25StationaryCameraComponentEEENS4_15"
    "CameraComponentENS4_21CameraTargetComponentENS4_26CameraInstructionComponentENS4_29CameraT"
    "argetSettingsComponentE8OptionalIKNS4_34TargetCameraRotationLimitComponentEEEERK14EntityMo"
    "difierIJS8_NS4_31TargetCameraOutOfRangeComponentEEERK14OptionalGlobalIK18CameraAPIComponen"
    "tEEEJEE",
    // StationaryCameraSystem::stationaryCameraSystem  (tick 0x11e975d0)
    "34StrictTickingSystemFunctionAdapterIXadL_ZN22StationaryCameraSystem22stationaryCameraSyst"
    "emERK5ViewTI19StrictEntityContextJN15MinecraftCamera15CameraComponentENS3_25StationaryCame"
    "raComponentE7ExcludeIJNS3_26CameraInstructionComponentENS3_21CameraTargetComponentEEEEERKS"
    "1_IS2_JS4_S7_S5_S6_IJS8_EEEEEEJEE",
    // StrictTickingSystemFunctionAdapter<&(void CameraAvoi  (tick 0x11eb68b0)
    "34StrictTickingSystemFunctionAdapterIXadL_ZN21CameraAvoidanceSystem4tickILb1EEEvRK5ViewTI1"
    "9StrictEntityContextJN15MinecraftCamera21CameraOffsetComponentENS4_29CameraLookAtPositionC"
    "omponentENS0_26CameraAvoidanceViewFiltersIXT_EE6CameraEEERKS2_IS3_JS6_S9_7ExcludeIJS5_EEEE"
    "RKS2_IS3_JNS4_15CameraComponentENS0_14AvoidanceCacheENS8_9AvoidanceESD_IJNS4_20CameraOrbit"
    "ComponentEEEEERKS2_IS3_JSI_SL_SJ_SK_EERKNS8_4MainERK14OptionalGlobalINS4_19CameraTimeCompo"
    "nentEERKSW_I18CameraAPIComponentERK14EntityModifierIJSJ_EEEEJEE",
    // StrictTickingSystemFunctionAdapter<&(void CameraAvoi  (tick 0x11eb835c)
    "34StrictTickingSystemFunctionAdapterIXadL_ZN21CameraAvoidanceSystem4tickILb0EEEvRK5ViewTI1"
    "9StrictEntityContextJN15MinecraftCamera21CameraOffsetComponentENS4_29CameraLookAtPositionC"
    "omponentENS0_26CameraAvoidanceViewFiltersIXT_EE6CameraEEERKS2_IS3_JS6_S9_7ExcludeIJS5_EEEE"
    "RKS2_IS3_JNS4_15CameraComponentENS0_14AvoidanceCacheENS8_9AvoidanceESD_IJNS4_20CameraOrbit"
    "ComponentEEEEERKS2_IS3_JSI_SL_SJ_SK_EERKNS8_4MainERK14OptionalGlobalINS4_19CameraTimeCompo"
    "nentEERKSW_I18CameraAPIComponentERK14EntityModifierIJSJ_EEEEJEE",
    // CameraBlendSystem::_tick  (tick 0x11ebbb90)
    "34StrictTickingSystemFunctionAdapterIXadL_ZN17CameraBlendSystem5_tickERK5ViewTI19StrictEnt"
    "ityContextJN15MinecraftCamera15CameraComponentENS3_25CameraBlendStateComponentEEERK14Optio"
    "nalGlobalINS3_19CameraTimeComponentEEEEJEE",
};
constexpr std::size_t kCameraWriterCount = sizeof(kCameraWriterRtti) / sizeof(kCameraWriterRtti[0]);
using TickFn = void (*)(void *, void *, void *, void *);
TickFn gWriterOrig[kCameraWriterCount]{};
std::uintptr_t gWriterTarget[kCameraWriterCount]{};
int gWriterHooked = 0;

// 出窍时：当前激活相机的 CameraComponent 指针和灵魂坐标（游戏线程读写）
void *gActiveCam = nullptr;
soul::Vec3 gSoulPos{};
bool gSoulOn = false;

template <std::size_t N>
void writerTickDetour(void *a, void *b, void *c, void *d) {
    if (gWriterOrig[N]) gWriterOrig[N](a, b, c, d);
    if (gSoulOn && gActiveCam) {
        auto *pos = reinterpret_cast<soul::Vec3 *>(static_cast<char *>(gActiveCam) + kCameraPos);
        *pos = gSoulPos;
    }
}

template <std::size_t... I>
constexpr std::array<void *, sizeof...(I)> makeWriterDetours(std::index_sequence<I...>) {
    return {reinterpret_cast<void *>(&writerTickDetour<I>)...};
}
const auto kWriterDetours = makeWriterDetours(std::make_index_sequence<kCameraWriterCount>{});

// ---- /fc 指令：LoopbackPacketSender::send(Packet&) ----
constexpr std::string_view kSenderRtti = "20LoopbackPacketSender";
constexpr std::size_t kSenderSendSlot = 3;
constexpr int kCommandRequestPacketId = 0x4d;
using SendFn = void (*)(void *self, void *packet);
SendFn gOrigSend = nullptr;
std::uintptr_t gSendTarget = 0;

// ---- 按钮线程写、游戏线程读 ----
std::atomic<bool> gWant{false};
using ClientUpdateFn = std::uintptr_t (*)(void *, void *, void *, void *);
ClientUpdateFn gOrigClientUpdate = nullptr;
std::uintptr_t gClientUpdateTarget = 0;
std::atomic<void *> gClient{nullptr};
using GetMoveInputFn = void *(*)(void *client);
GetMoveInputFn gGetMoveInput = nullptr;
soul::Input gLastInput{};

std::uintptr_t clientUpdateDetour(void *self, void *a, void *b, void *c) {
    gClient.store(self, std::memory_order_relaxed);
    return gOrigClientUpdate ? gOrigClientUpdate(self, a, b, c) : 0;
}

// 读一次移动输入，并把它从身体那边「吃掉」
// sprintDown / gameSprinting：疾跑键是否按着、游戏自己的疾跑状态（给锁存用）
bool gTakenSprintDown = false;
bool gTakenGameSprinting = false;
soul::Input takeMoveInput() {
    gTakenSprintDown = false;
    gTakenGameSprinting = false;
    soul::Input in{};
    void *client = gClient.load(std::memory_order_relaxed);
    if (!client || !gGetMoveInput) return in;
    auto *comp = static_cast<char *>(gGetMoveInput(client));
    if (!comp) return in;
    auto *flags = reinterpret_cast<std::uint32_t *>(comp + kMoveInputFlags);
    auto *move = reinterpret_cast<float *>(comp + kMoveInputVec);
    auto *raw = reinterpret_cast<float *>(comp + kMoveInputRaw);
    auto *derived = reinterpret_cast<std::uint16_t *>(comp + kMoveInputDerived);
    in.localX = -move[0];
    in.localZ = -move[1];
    const std::uint32_t f = *flags;
    const std::uint16_t dv = *derived;
    if ((f & ((1u << kBitJump) | (1u << kBitUp))) || (dv & (1u << kDerivedJump))) in.vertical += 1.f;
    if ((f & ((1u << kBitSneak) | (1u << kBitDown))) || (dv & (1u << kDerivedSneak))) in.vertical -= 1.f;
    gTakenSprintDown = (f & (1u << kBitSprintDown)) != 0;
    gTakenGameSprinting = (dv & (1u << kDerivedSprinting)) != 0;
    move[0] = 0.f;
    move[1] = 0.f;
    // 原始摇杆也要清：打包给服务器端的输入里会带上它（0x9c0e9d8: ldur d0, [x19, #4]）
    raw[0] = 0.f;
    raw[1] = 0.f;
    *flags = f & ~kRawMoveBits;
    *derived = static_cast<std::uint16_t>(dv & ~kDerivedMoveBits);
    return in;
}

// ---- 在输入刚写好时截走（v0.6.0）----
// v0.5.0 真机：出窍后身体还会往前走很多格 —— 在 UpdatePlayerFromCamera 里清输入太晚，
// 身体的移动系统已经读过了。改为 hook 写输入的那个系统，写完立刻取走。
TickFn gOrigInputUpdate = nullptr;
std::uintptr_t gInputUpdateTarget = 0;
std::atomic<bool> gEatInput{false};  // 灵魂在外面（含飞回途中）时为 true
std::mutex gCapturedMutex;
soul::Input gCaptured{};
bool gCapturedSprintDown = false;
bool gCapturedGameSprinting = false;
std::atomic<unsigned> gInputTicks{0};

void inputUpdateDetour(void *a, void *b, void *c, void *d) {
    if (gOrigInputUpdate) gOrigInputUpdate(a, b, c, d);
    if (!gEatInput.load(std::memory_order_relaxed)) return;
    const soul::Input in = takeMoveInput();
    std::lock_guard lock(gCapturedMutex);
    gCaptured = in;
    gCapturedSprintDown = gTakenSprintDown;
    gCapturedGameSprinting = gTakenGameSprinting;
    gInputTicks.fetch_add(1, std::memory_order_relaxed);
}

soul::SprintLatch gSprint;  // 游戏线程

soul::Input soulInput() {
    soul::Input in;
    bool down = false, gameSprinting = false;
    if (!gInputUpdateTarget) {  // hook 没装上：退回旧做法
        in = takeMoveInput();
        down = gTakenSprintDown;
        gameSprinting = gTakenGameSprinting;
    } else {
        takeMoveInput();  // 保险：这一帧如果又被写了也清掉（读到的值不用）
        std::lock_guard lock(gCapturedMutex);
        in = gCaptured;
        down = gCapturedSprintDown;
        gameSprinting = gCapturedGameSprinting;
    }
    in.sprint = gSprint.update(down, gameSprinting, in.localZ < -0.1f);  // 往前推（前进 = localZ -1）
    return in;
}

void setEatInput(bool on) {
    gEatInput.store(on, std::memory_order_relaxed);
    gSprint.reset();
    std::lock_guard lock(gCapturedMutex);
    gCaptured = {};
    gCapturedSprintDown = false;
    gCapturedGameSprinting = false;
}
std::atomic<float> gSpeed{8.f};
std::atomic<float> gSpeedChanged{0.f};  // /fc speed N 改的值，等主线程取走（0 = 没改）
std::atomic<bool> gEnabled{true};
std::atomic<float> gMaxDist{64.f};
std::atomic<bool> gFlyBack{true};
std::atomic<bool> gRestoreLook{true};

// ---- 恢复出窍前的朝向（v0.7.0）----
// 相机朝向的源头是 CameraDirectLookComponent（每个 0x14 字节，entt 类型哈希 0xCEB578F1）：
//   +0x00 偏航（弧度，每帧加上 +0x08 再绕回 ±π），+0x04 俯仰，+0x08 本帧转动增量
//   CameraDirectLookSystem::tick（0x11e6f090）每帧用它算四元数写 CameraComponent+0x28（0x11e6f30c）。
//   游戏自己的「设相机朝向」函数 0x8a42d24 也是写这三个：0x8a43074 str wzr,[x21,#8]；0x8a43078 stp s1,s0,[x21]。
// 怎么从 CameraComponent 指针找到同一个实体的 DirectLook：照搬游戏的 entt 查找代码
//   注册表 = *(player+0x10)（UpdatePlayerFromCamera 0x8a42934 就这么取）
//   注册表 +0x38/+0x40 桶数组，+0x50 节点（0x20 字节：+0 下一个、+8 哈希、+0x10 storage），+0x58 节点末尾
//   storage +0x08/+0x10 稀疏页（每页 0x800 个），+0x20/+0x28 紧凑实体数组，+0x50 组件页（每页 0x80 个）
//   （getMoveInput 0xa429c68；CameraDirectLookSystem 0x11e6f1bc..0x11e6f25c）
constexpr std::uint32_t kHashCameraComponent = 0x4F6047C7u;  // 0x11e6ea08（CameraComponent 在前）
constexpr std::uint32_t kHashDirectLook = 0xCEB578F1u;       // 0x11e6ea14、0x8a42f94
constexpr std::size_t kCameraComponentSize = 0x118;
constexpr std::size_t kDirectLookSize = 0x14;

template <class T>
T rdp(const void *base, std::size_t off) {
    return *reinterpret_cast<const T *>(static_cast<const char *>(base) + off);
}

const char *findStorage(const char *reg, std::uint32_t hash) {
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

// 紧凑下标 → 组件地址
char *componentAt(const char *storage, std::uint32_t pos, std::size_t size) {
    const auto pages = rdp<char **>(storage, 0x50);
    if (!pages) return nullptr;
    char *page = pages[pos >> 7];
    return page ? page + (pos & 0x7f) * size : nullptr;
}

// 实体 → 组件地址（同 getMoveInput 的稀疏查找，含版本检查）
char *componentOf(const char *storage, std::uint32_t entity, std::size_t size) {
    const auto sb = rdp<std::uintptr_t>(storage, 0x08);
    const auto se = rdp<std::uintptr_t>(storage, 0x10);
    const std::uint32_t pageIdx = (entity >> 11) & 0x7f;
    if (pageIdx >= (se - sb) / 8) return nullptr;
    const auto *sparse = *reinterpret_cast<const std::uint32_t *const *>(sb + pageIdx * 8);
    if (!sparse) return nullptr;
    const std::uint32_t v = sparse[entity & 0x7ff];
    if ((v ^ (entity & 0xfffc0000u)) > 0x3fffeu) return nullptr;
    return componentAt(storage, v & 0x3ffff, size);
}

// 当前相机（CameraComponent*）所在实体的 DirectLook 组件；找不到返回 nullptr
float *findDirectLook(const void *camera, const void *player) {
    if (!camera || !player) return nullptr;
    const char *reg = rdp<const char *>(player, 0x10);
    if (!reg) return nullptr;
    const char *camStore = findStorage(reg, kHashCameraComponent);
    const char *dlStore = findStorage(reg, kHashDirectLook);
    if (!camStore || !dlStore) return nullptr;
    const auto *packed = rdp<const std::uint32_t *>(camStore, 0x20);
    const auto packedEnd = rdp<std::uintptr_t>(camStore, 0x28);
    if (!packed) return nullptr;
    const std::size_t count = (packedEnd - reinterpret_cast<std::uintptr_t>(packed)) / 4;
    for (std::size_t i = 0; i < count && i < 4096; ++i) {
        if (componentAt(camStore, static_cast<std::uint32_t>(i), kCameraComponentSize) == camera) {
            return reinterpret_cast<float *>(componentOf(dlStore, packed[i], kDirectLookSize));
        }
    }
    return nullptr;
}

bool gHaveSavedLook = false;
float gSavedYaw = 0.f, gSavedPitch = 0.f;
int gLookState = 0;  // HUD：0 没找到，1 已记下，2 已恢复

void saveLook(const void *camera, const void *player) {
    gHaveSavedLook = false;
    if (float *dl = findDirectLook(camera, player)) {
        gSavedYaw = dl[0];
        gSavedPitch = dl[1];
        gHaveSavedLook = true;
        gLookState = 1;
    } else {
        gLookState = 0;
    }
}

// frac=1 精确写回；小于 1 时朝目标靠近一点（飞回途中逐帧转回去）
void restoreLook(const void *camera, const void *player, float frac) {
    if (!gHaveSavedLook || !gRestoreLook.load(std::memory_order_relaxed)) return;
    float *dl = findDirectLook(camera, player);
    if (!dl) return;
    if (frac >= 1.f) {
        dl[0] = gSavedYaw;
        dl[1] = gSavedPitch;
        dl[2] = 0.f;
        gHaveSavedLook = false;
        gLookState = 2;
    } else {
        soul::approachAngles(dl[0], dl[1], gSavedYaw, gSavedPitch, frac);
    }
}

// =====================================================================
// v0.8.0 新功能。下面用到的地址全部只对 1.26.66（build-id 见 kBuildNote）成立，
// 推导过程见 docs/灵魂出窍.md 第 13 节。版本不对时一个 hook 都不装。
// =====================================================================

// ---- 版本保护 ----
// libminecraftpe.so 1.26.66 的 NOTE 段（文件 VA 0x14320098，在只读 LOAD 段里，运行时有映射）：
//   namesz=4 descsz=0x14 type=3(NT_GNU_BUILD_ID) "GNU\0" + build-id e96ddd68…66c51232
constexpr std::uintptr_t kBuildNoteVa = 0x14320098;
constexpr std::uint8_t kBuildNote[36] = {
    0x04, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 'G',  'N',  'U',  0x00, 0xe9, 0x6d,
    0xdd, 0x68, 0x54, 0x18, 0x14, 0x92, 0x3c, 0x35, 0x46, 0x0f, 0x8b, 0x99, 0xf2, 0x7a, 0x66, 0xc5, 0x12, 0x32};
// 基址从三个互不相关的 RTTI 接口反推，三者必须一致（地址见 CLAUDE.md「关键地址」）
struct VersionAnchor {
    std::string_view rtti;
    std::size_t slot;
    std::uintptr_t va;
};
constexpr VersionAnchor kVersionAnchors[] = {
    {"31ClientInputUpdateSystemInternal", 6, 0x9c50cd4},
    {"20LoopbackPacketSender", 3, 0xcc89f38},
    {"14ClientInstance", 24, 0x9b7b418},
};
std::uintptr_t gBase = 0;
bool gVersionOk = false;
const char *gVersionWhy = "not checked";

bool checkGameVersion() {
    std::uintptr_t base = 0;
    for (const auto &a : kVersionAnchors) {
        const std::uintptr_t fn = pl::memory::resolveVtableFunction(a.rtti, a.slot, kLib);
        if (!fn) {
            gVersionWhy = "rtti not found";
            return false;
        }
        const std::uintptr_t b = fn - a.va;
        if (base && b != base) {
            gVersionWhy = "layout differs";
            return false;
        }
        base = b;
    }
    const auto note = pl::memory::readBytes(base + kBuildNoteVa, sizeof(kBuildNote));
    if (note.size() != sizeof(kBuildNote) || std::memcmp(note.data(), kBuildNote, sizeof(kBuildNote)) != 0) {
        gVersionWhy = "build-id differs";
        return false;
    }
    gBase = base;
    gVersionWhy = "1.26.66 ok";
    return true;
}
std::uintptr_t at(std::uintptr_t va) { return gBase + va; }

// ---- 游戏线程以外也要读的状态 ----
std::atomic<bool> gOut{false};               // 灵魂在外面（含飞回途中）
std::atomic<void *> gLocalPlayer{nullptr};   // UpdatePlayerFromCamera 的 x2（本地玩家 Actor*）
std::atomic<bool> gSeeBody{true};
std::atomic<bool> gHideHand{true};
std::atomic<bool> gHideHud{false};
std::atomic<bool> gLeaveOnHit{true};

// ---- 出窍时禁止交互：GameMode / SurvivalMode vtable ----
// GameMode vtable 地址点 0x13d23360（RTTI 8GameMode，typeinfo 0x13d236f8），21 个槽；
// SurvivalMode 0x13d23490（RTTI 12SurvivalMode，typeinfo 0x13d23730，父类 GameMode）。
// SurvivalMode 改写的 2,3,6,7,12,13,14,15,16 全是同一个模式：试玩版过期就 return 0（不执行动作），
// 也就是游戏自己认定的「玩家操作」入口（0x100a1dfc..0x100a20e0）。另外两个：
//   槽 4 每次累加挖掘进度 +0x24（0x1009e708..0x1009e718），槽 5 把它清零 → 继续挖；
//   槽 8 读写建造状态 +0x40/+0x48，槽 9 把它清零 → 继续放。
// 槽 11 = 够得着的距离（按输入模式返回 5.7/5.6），18/19/20 = 空函数/返回 0（试玩版相关），不碰。
// GameMode 构造函数 0x1009cf78：stp x8, x1, [x0] → +8 = 玩家。只拦本地玩家的。
// 返回值都在 w0（SurvivalMode 返回 0 的写法就是 mov w0, wzr），返回 0 = 没成功。
// 用改 vtable 槽而不是改函数开头：槽 16（0x1009d7cc）只有 12 字节，后面紧跟另一个函数入口。
constexpr std::uintptr_t kGameModeVt = 0x13d23360;
constexpr std::uintptr_t kSurvivalVt = 0x13d23490;
constexpr std::size_t kGameModePlayer = 0x8;
struct VtPatch {
    std::uintptr_t vt;
    std::size_t slot;
    std::uintptr_t expect;  // 槽里原来的函数（用来核对）
};
constexpr VtPatch kGuardPatches[] = {
    {kGameModeVt, 2, 0x1009db70},  {kGameModeVt, 3, 0x1009e104},  {kGameModeVt, 4, 0x1009e494},
    {kGameModeVt, 6, 0x1009eec0},  {kGameModeVt, 7, 0x1009eed4},  {kGameModeVt, 8, 0x1009f440},
    {kGameModeVt, 12, 0x100a0c94}, {kGameModeVt, 13, 0x100a11d0}, {kGameModeVt, 14, 0x1009fe48},
    {kGameModeVt, 15, 0x1009d218}, {kGameModeVt, 16, 0x1009d7cc}, {kSurvivalVt, 2, 0x100a1e64},
    {kSurvivalVt, 3, 0x100a1e44},  {kSurvivalVt, 4, 0x1009e494},  {kSurvivalVt, 6, 0x100a200c},
    {kSurvivalVt, 7, 0x100a203c},  {kSurvivalVt, 8, 0x1009f440},  {kSurvivalVt, 12, 0x100a2060},
    {kSurvivalVt, 13, 0x100a2094}, {kSurvivalVt, 14, 0x100a20b4}, {kSurvivalVt, 15, 0x100a1e24},
    {kSurvivalVt, 16, 0x100a1dfc},
};
constexpr std::size_t kGuardCount = sizeof(kGuardPatches) / sizeof(kGuardPatches[0]);
using GuardFn = std::uintptr_t (*)(void *, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t,
                                   std::uintptr_t, std::uintptr_t, std::uintptr_t);
GuardFn gGuardOrig[kGuardCount]{};
bool gGuardPatched[kGuardCount]{};
int gGuardCount = 0;
std::atomic<unsigned> gGuardBlocked{0};

bool blocksPlayer(void *gameMode) {
    if (!gameMode || !gOut.load(std::memory_order_relaxed)) return false;
    void *p = gLocalPlayer.load(std::memory_order_relaxed);
    return p && rdp<void *>(gameMode, kGameModePlayer) == p;
}

template <std::size_t N>
std::uintptr_t guardDetour(void *gm, std::uintptr_t a1, std::uintptr_t a2, std::uintptr_t a3, std::uintptr_t a4,
                           std::uintptr_t a5, std::uintptr_t a6, std::uintptr_t a7) {
    if (blocksPlayer(gm)) {
        gGuardBlocked.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }
    return gGuardOrig[N](gm, a1, a2, a3, a4, a5, a6, a7);
}
template <std::size_t... I>
constexpr std::array<void *, sizeof...(I)> makeGuardDetours(std::index_sequence<I...>) {
    return {reinterpret_cast<void *>(&guardDetour<I>)...};
}
const auto kGuardDetours = makeGuardDetours(std::make_index_sequence<kGuardCount>{});

// v0.8.0 用 SDK 的 writeBytes 改 vtable，真机上 22 个全失败（guard:0/22）。
// writeBytes 会把页改成 RWX；vtable 在 .data.rel.ro（文件映射），安卓对普通应用禁止把改过的
// 文件映射页设成可执行（SELinux execmod），所以 mprotect 失败。vtable 只需要可写，不需要可执行：
// 这里自己 mprotect 成 R+W，写完改回只读。
std::uintptr_t gGuardOrigSlot[kGuardCount]{};
int gGuardMismatch = 0;
int gGuardErrno = 0;

bool writeSlot(std::uintptr_t slotAddr, std::uintptr_t value) {
    const auto page = static_cast<std::uintptr_t>(sysconf(_SC_PAGESIZE));
    const std::uintptr_t start = slotAddr & ~(page - 1);
    const std::size_t len = ((slotAddr + 8 + page - 1) & ~(page - 1)) - start;
    if (mprotect(reinterpret_cast<void *>(start), len, PROT_READ | PROT_WRITE) != 0) {
        gGuardErrno = errno;
        return false;
    }
    __atomic_store_n(reinterpret_cast<std::uintptr_t *>(slotAddr), value, __ATOMIC_RELEASE);
    mprotect(reinterpret_cast<void *>(start), len, PROT_READ);
    return true;
}

void installGuard() {
    gGuardMismatch = 0;
    gGuardErrno = 0;
    for (std::size_t i = 0; i < kGuardCount; ++i) {
        const auto &p = kGuardPatches[i];
        const std::uintptr_t slotAddr = at(p.vt) + p.slot * 8;
        // 基址已经由 checkGameVersion 用三个接口核对过，这块 vtable 一定在本库映射里
        const std::uintptr_t fn = __atomic_load_n(reinterpret_cast<const std::uintptr_t *>(slotAddr), __ATOMIC_ACQUIRE);
        if (fn != at(p.expect)) {  // 不是预期的函数就不动
            ++gGuardMismatch;
            continue;
        }
        gGuardOrig[i] = reinterpret_cast<GuardFn>(fn);
        gGuardOrigSlot[i] = fn;
        if (writeSlot(slotAddr, reinterpret_cast<std::uintptr_t>(kGuardDetours[i]))) {
            gGuardPatched[i] = true;
            ++gGuardCount;
        }
    }
}
// ---- 飞行时隐藏手 / 整个界面：OptionRegistry（vtable 0x13a064b8）----
// 选项注册 0xb0a47b8：「gfx_hidehud」id 0x1a5；0xb0a4894：「gfx_hidehand」id 0x1a6（BoolOption 构造 0xcf97f34）。
//   槽 96 = 0xb092264：取选项 0x1a5 → 读布尔（0xcf93620）为真返回 1，否则再看选项 0x11a → 「隐藏界面」
//   槽 97 = 0xb0922bc：取选项 0x1a6 → 读布尔 → 「隐藏手」
// 出窍时让它们返回 1，由游戏自己隐藏，不改玩家的设置。
constexpr std::uintptr_t kGetHideHudVa = 0xb092264;
constexpr std::uintptr_t kGetHideHandVa = 0xb0922bc;
using BoolGetFn = bool (*)(void *);
BoolGetFn gOrigHideHud = nullptr;
BoolGetFn gOrigHideHand = nullptr;
std::uintptr_t gHideHudTarget = 0;
std::uintptr_t gHideHandTarget = 0;

bool hideHudDetour(void *self) {
    if (gOut.load(std::memory_order_relaxed) && gHideHud.load(std::memory_order_relaxed)) return true;
    return gOrigHideHud ? gOrigHideHud(self) : false;
}
bool hideHandDetour(void *self) {
    if (gOut.load(std::memory_order_relaxed) && gHideHand.load(std::memory_order_relaxed)) return true;
    return gOrigHideHand ? gOrigHideHand(self) : false;
}

// ---- 第一人称也能看到身体：CameraRenderPlayerModelComponent ----
// CameraPlayerVisibilitySystem（RTTI 适配器 vtable 0x13ed5800，槽 6 tick = 0x11e5be28）每 tick
// 遍历 CameraBlendStateComponent（哈希 0x7935f153）的实体，按混合到的相机有没有
// CameraRenderPlayerModelComponent（哈希 0x838d12e1，空类型标记）给它加上/去掉这个标记（0x11e5b328）：
//   加：0x11e5b46c bl 0xe8320a4 → b 0x88dae90（entt 稀疏集合放入实体，参数 storage, &entity, 0, 0）
//   去：storage vtable 槽 2（0x11e5b4dc）
// 两个哈希都按 entt 类型名 FNV-1a 核对过（MinecraftCamera::CameraBlendStateComponent /
// MinecraftCamera::CameraRenderPlayerModelComponent）。
// 做法：这个系统跑完后，灵魂在外面时给所有渲染相机实体补上标记（游戏第三人称时就是这样）；
// 回魂后下一 tick 游戏会自己去掉。
constexpr std::uintptr_t kVisibilityTickVa = 0x11e5be28;
constexpr std::uintptr_t kSparsePushVa = 0x88dae90;
constexpr std::uint32_t kHashBlendState = 0x7935F153u;
constexpr std::uint32_t kHashRenderPlayerModel = 0x838D12E1u;
using SparsePushFn = void *(*)(void *storage, const std::uint32_t *entity, std::uint32_t forceBack,
                               const void *value);
TickFn gOrigVisibility = nullptr;
std::uintptr_t gVisibilityTarget = 0;
std::atomic<int> gBodyTagged{0};  // HUD：本 tick 有几个渲染相机带着标记

// 实体在不在这个 storage 里（同 0x11e5b418..0x11e5b454 的判断）
bool storageContains(const char *storage, std::uint32_t entity) {
    const auto sb = rdp<std::uintptr_t>(storage, 0x08);
    const auto se = rdp<std::uintptr_t>(storage, 0x10);
    const std::uint32_t pageIdx = (entity >> 11) & 0x7f;
    if (pageIdx >= (se - sb) / 8) return false;
    const auto *sparse = *reinterpret_cast<const std::uint32_t *const *>(sb + pageIdx * 8);
    if (!sparse) return false;
    return (sparse[entity & 0x7ff] ^ (entity & 0xfffc0000u)) < 0x3ffffu;
}

void tagBodyVisible() {
    void *player = gLocalPlayer.load(std::memory_order_relaxed);
    if (!player) return;
    const char *reg = rdp<const char *>(player, 0x10);
    if (!reg) return;
    const char *blend = findStorage(reg, kHashBlendState);
    char *tag = const_cast<char *>(findStorage(reg, kHashRenderPlayerModel));
    if (!blend || !tag) return;
    const auto *packed = rdp<const std::uint32_t *>(blend, 0x20);
    const auto packedEnd = rdp<std::uintptr_t>(blend, 0x28);
    if (!packed) return;
    const std::size_t count = (packedEnd - reinterpret_cast<std::uintptr_t>(packed)) / 4;
    const auto push = reinterpret_cast<SparsePushFn>(at(kSparsePushVa));
    int tagged = 0;
    for (std::size_t i = 0; i < count && i < 64; ++i) {
        const std::uint32_t e = packed[i];
        if (e >= 0xfffc0000u) continue;  // 墓碑（0x11e5bec8: cmn w10, #0x40, lsl #12）
        if (!storageContains(tag, e)) push(tag, &e, 0, nullptr);
        if (storageContains(tag, e)) ++tagged;
    }
    gBodyTagged.store(tagged, std::memory_order_relaxed);
}

void visibilityDetour(void *a, void *b, void *c, void *d) {
    if (gOrigVisibility) gOrigVisibility(a, b, c, d);
    if (gOut.load(std::memory_order_relaxed) && gSeeBody.load(std::memory_order_relaxed)) {
        tagBodyVisible();
    } else {
        gBodyTagged.store(0, std::memory_order_relaxed);
    }
}

// ---- 自动回魂：被打 / 死亡（LocalPlayer::handleEntityEvent）----
// LocalPlayer vtable 0x139f7a10（RTTI 11LocalPlayer）槽 69 = 0xaf68020，参数 (ActorEvent 事件 uint8, int 数据)：
//   Actor/Mob/Player/LocalPlayer 每层都改写这个槽，开头都是 and w8, w1, #0xff 再按事件分支。
//   LocalPlayer 里事件 2 和 0x51 走同一段代码（0xaf681e0: cmp w8,#0x51 → 0xaf681e8）：
//   2 = Hurt，0x51 = 受伤但没扣血（公开协议枚举 ActorEvent，2 = Hurt）。
//   Mob 层处理事件 3 时查 ActorHeadInWaterFlagComponent（哈希 0x89718a63，FNV-1a 核对）——死在水里冒泡；
//   协议枚举 3 = Death。
// 换维度：每帧读身体实体的 DimensionTypeComponent（哈希 0xaf993816，每个 4 字节 = 维度编号，
//   0x9b8928c 处内联查找后 cmp w8,#1 判断下界）。Actor+0x10 = 注册表、+0x18 = 实体 ID
//   （Mob 事件 3 分支 0xfa87de8: ldr x10,[x19,#0x10] / ldr w9,[x19,#0x18]）。
constexpr std::uintptr_t kEntityEventVa = 0xaf68020;
constexpr std::uint32_t kEventHurt = 2;
constexpr std::uint32_t kEventDeath = 3;
constexpr std::uint32_t kEventHurtNoDamage = 0x51;
constexpr std::uint32_t kHashDimensionType = 0xAF993816u;
constexpr std::size_t kActorEntityId = 0x18;
using EntityEventFn = void (*)(void *, std::uint32_t, std::int32_t);
EntityEventFn gOrigEntityEvent = nullptr;
std::uintptr_t gEntityEventTarget = 0;
enum ForceReason : int { kForceNone = 0, kForceHit = 1, kForceDeath = 2, kForceDimension = 3, kForcePlayer = 4 };
std::atomic<int> gForceReturn{kForceNone};

void entityEventDetour(void *self, std::uint32_t event, std::int32_t data) {
    if (self && gOut.load(std::memory_order_relaxed) && self == gLocalPlayer.load(std::memory_order_relaxed)) {
        const std::uint32_t ev = event & 0xff;
        if (ev == kEventDeath) {
            gForceReturn.store(kForceDeath, std::memory_order_relaxed);
        } else if ((ev == kEventHurt || ev == kEventHurtNoDamage) && gLeaveOnHit.load(std::memory_order_relaxed)) {
            gForceReturn.store(kForceHit, std::memory_order_relaxed);
        }
    }
    if (gOrigEntityEvent) gOrigEntityEvent(self, event, data);
}

// 身体所在维度；读不到返回 -1
int bodyDimension(const void *player) {
    if (!player) return -1;
    const char *reg = rdp<const char *>(player, 0x10);
    if (!reg) return -1;
    const char *store = findStorage(reg, kHashDimensionType);
    if (!store) return -1;
    const auto *dim = reinterpret_cast<const std::int32_t *>(
        componentOf(store, rdp<std::uint32_t>(player, kActorEntityId), sizeof(std::int32_t)));
    return dim ? *dim : -1;
}

// 装一个内联 hook（地址 = 基址 + VA），成功返回目标地址
template <class Fn>
std::uintptr_t hookAt(std::uintptr_t va, void *detour, Fn *orig) {
    const std::uintptr_t t = at(va);
    if (pl::memory::hook(reinterpret_cast<pl::memory::FuncPtr>(t), reinterpret_cast<pl::memory::FuncPtr>(detour),
                         reinterpret_cast<pl::memory::FuncPtr *>(orig)) != 0) {
        return 0;
    }
    return t;
}
// ---- 只在游戏线程用 ----
soul::Soul gSoul;
int gStartDim = -1;  // 出窍时身体所在维度（-1 = 读不到，不检查）
soul::PosValidator gValidator;
std::chrono::steady_clock::time_point gLast{};
unsigned gCalls = 0;
soul::Vec3 gLastCam{};
std::mutex gNoticeMutex;  // /fc speed 可能不在游戏线程
std::string gNotice;
std::chrono::steady_clock::time_point gNoticeUntil{};

void notice(std::string text) {
    std::lock_guard lock(gNoticeMutex);
    gNotice = std::move(text);
    gNoticeUntil = std::chrono::steady_clock::now() + std::chrono::seconds(3);
}
std::string currentNotice() {
    std::lock_guard lock(gNoticeMutex);
    return std::chrono::steady_clock::now() < gNoticeUntil ? gNotice : std::string{};
}

// 给绘制线程看的状态（游戏线程写）
std::atomic<int> gState{0};  // 0 在身体里，1 在外面，2 飞回途中
std::atomic<float> gDistance{0.f};
std::atomic<bool> gSprinting{false};
std::atomic<unsigned> gPublishedCalls{0};
std::atomic<int> gValidProgress{0};

void publish() {
    gState.store(gSoul.returning() ? 2 : gSoul.active() ? 1 : 0, std::memory_order_relaxed);
    gDistance.store(gSoul.active() ? gSoul.distance() : 0.f, std::memory_order_relaxed);
    gSprinting.store(gLastInput.sprint, std::memory_order_relaxed);
    gPublishedCalls.store(gCalls, std::memory_order_relaxed);
    gValidProgress.store(gValidator.progress(), std::memory_order_relaxed);
}

// 立即回到身体（不飞回）：异常情况（被打、死亡、换维度、换了玩家）和关掉「飞回去」时用
void endSoulNow(void *camera, void *player, const char *msg) {
    gSoul.stop();
    gSoulOn = false;
    gActiveCam = nullptr;
    setEatInput(false);
    gWant.store(false, std::memory_order_relaxed);
    gOut.store(false, std::memory_order_relaxed);
    gForceReturn.store(kForceNone, std::memory_order_relaxed);
    restoreLook(camera, player, 1.f);
    notice(msg);
}

void updatePlayerFromCameraDetour(void *camera, void *a1, void *player) {
    ++gCalls;
    const auto now = std::chrono::steady_clock::now();
    float dt = std::chrono::duration<float>(now - gLast).count();
    // 超过 1 秒没被调用 = 换世界 / 退出过 / 加载画面，安全起见全部复位
    if (gLast.time_since_epoch().count() == 0 || dt > 1.f) {
        if (gSoul.active()) {
            gSoul.stop();
            gWant.store(false, std::memory_order_relaxed);
        }
        setEatInput(false);
        gSoulOn = false;
        gActiveCam = nullptr;
        gOut.store(false, std::memory_order_relaxed);
        gForceReturn.store(kForceNone, std::memory_order_relaxed);
        gValidator.reset();
        dt = 0.f;
    }
    if (dt > 0.1f) dt = 0.1f;
    gLast = now;

    if (!camera) {
        if (gOrig) gOrig(camera, a1, player);
        return;
    }

    auto *pos = reinterpret_cast<soul::Vec3 *>(static_cast<char *>(camera) + kCameraPos);
    const auto *rot = reinterpret_cast<const soul::Quat *>(static_cast<char *>(camera) + kCameraRot);
    const bool want = gWant.load(std::memory_order_relaxed);

    // 出窍中遇到异常：立刻回到身体
    if (gSoul.active()) {
        int reason = gForceReturn.exchange(kForceNone, std::memory_order_relaxed);
        void *const last = gLocalPlayer.load(std::memory_order_relaxed);
        if (reason == kForceNone && player && last && player != last) reason = kForcePlayer;
        if (reason == kForceNone && gStartDim >= 0) {
            const int dim = bodyDimension(player);
            if (dim >= 0 && dim != gStartDim) reason = kForceDimension;
        }
        if (reason != kForceNone) {
            static const char *const kWhy[] = {"", "灵魂出窍：身体被打，回到身体", "灵魂出窍：身体死了，回到身体",
                                               "灵魂出窍：换了维度，回到身体", "灵魂出窍：换了玩家，回到身体"};
            endSoulNow(camera, player, kWhy[reason]);
            if (player) gLocalPlayer.store(player, std::memory_order_relaxed);
            publish();
            return;  // 朝向下一帧才按写回的角度重算，这一帧别让身体转
        }
    }
    if (player) gLocalPlayer.store(player, std::memory_order_relaxed);

    if (!gSoul.active()) {
        gLastCam = *pos;
        gValidator.feed(camera, *pos);
        if (want) {
            if (gValidator.ok()) {
                gSoul.start(*pos);
                saveLook(camera, player);
                setEatInput(true);
                gStartDim = bodyDimension(player);
                gForceReturn.store(kForceNone, std::memory_order_relaxed);
                gOut.store(true, std::memory_order_relaxed);
                notice("灵魂出窍：已出窍（再输 /fc 回来）");
            } else {
                gWant.store(false, std::memory_order_relaxed);
                notice("灵魂出窍：相机还没核对好，等一两秒再试");
            }
        }
    } else if (!want && !gSoul.returning()) {
        if (gFlyBack.load(std::memory_order_relaxed)) {
            gSoul.beginReturn();
            notice("灵魂出窍：正在飞回身体");
        } else {
            endSoulNow(camera, player, "灵魂出窍：回到身体");
            publish();
            return;  // 朝向下一帧才按写回的角度重算，这一帧别让身体转
        }
    } else if (want && gSoul.returning()) {
        gSoul.cancelReturn();  // 飞回途中又输了 /fc：接着飞
        notice("灵魂出窍：已出窍（再输 /fc 回来）");
    }

    if (gSoul.active()) {
        // 飞回途中也继续吃掉移动输入，身体要等灵魂到了才能动
        const soul::Input in = soulInput();
        gLastInput = in;
        bool arrived = false;
        if (gSoul.returning()) {
            // 目标 = 出窍时的相机位置。v0.5/0.6 用「相机系统算出的值」当身体位置是错的：
            // 有的系统（Avoidance/Blend）拿当前 +0x38 做输入，算出来的值跟着灵魂走（真机 drift 61 格，
            // 而游戏自己的坐标显示身体一直没动）。
            arrived = gSoul.stepReturn(gSoul.anchor(), dt);
            *pos = gSoul.position();
            // 视角和位置一起转回去（同样的指数趋近速率）
            if (!arrived) restoreLook(camera, player, 1.f - std::exp(-soul::ReturnSettings{}.rate * dt));
        } else {
            soul::Settings st;
            st.speed = gSpeed.load(std::memory_order_relaxed);
            st.maxDistance = gMaxDist.load(std::memory_order_relaxed);
            *pos = gSoul.step(*rot, in, dt, st);
        }
        if (!arrived) {
            gActiveCam = camera;
            gSoulPos = *pos;
            gSoulOn = true;
            publish();
            return;  // 不调原函数：身体不跟着视角转
        }
        // 到了：恢复正常（相机系统重新按身体算位置，身体跟视角）。
        // 朝向精确写回；这一帧四元数还是旧的，所以这一帧仍不调原函数，下一帧起身体按写回的朝向。
        gSoulOn = false;
        gActiveCam = nullptr;
        setEatInput(false);
        gOut.store(false, std::memory_order_relaxed);
        restoreLook(camera, player, 1.f);
        notice("灵魂出窍：回到身体");
        publish();
        return;
    }

    gLastInput = {};
    publish();
    if (gOrig) gOrig(camera, a1, player);
}

// 从 CommandRequestPacket 里找出命令字符串（libc++ std::string，短串/长串两种布局都认）
// 只在包里 0x28..0x80 之间找，找到第一个像字符串的就返回
bool readStdString(const char *base, std::string &out) {
    const auto b0 = static_cast<std::uint8_t>(base[0]);
    if ((b0 & 1) == 0) {  // 短串：首字节 = 长度<<1，内容紧跟其后
        const std::size_t n = b0 >> 1;
        if (n == 0 || n > 22) return false;
        out.assign(base + 1, n);
        return out.find('\0') == std::string::npos;
    }
    const auto cap = *reinterpret_cast<const std::uint64_t *>(base) & ~1ull;
    const auto size = *reinterpret_cast<const std::uint64_t *>(base + 8);
    const auto *ptr = *reinterpret_cast<const char *const *>(base + 16);
    if (!ptr || size == 0 || size > 256 || cap < size || cap > 4096 ||
        (reinterpret_cast<std::uintptr_t>(ptr) & 7) != 0) {
        return false;
    }
    out.assign(ptr, size);
    return out.find('\0') == std::string::npos;
}

// 包里第一个像 /fc 指令的字符串（不是 /fc 的返回 None）
soul::FcCommand parseFcPacket(void *packet) {
    const char *p = static_cast<const char *>(packet);
    std::string text;
    for (std::size_t off = 0x28; off <= 0x80; off += 8) {
        if (!readStdString(p + off, text)) continue;
        const soul::FcCommand c = soul::parseFcCommand(text.data(), text.size());
        if (c.kind != soul::FcCommand::None) return c;
    }
    return {};
}

void sendDetour(void *self, void *packet) {
    if (packet && gEnabled.load(std::memory_order_relaxed)) {
        using GetIdFn = int (*)(void *);
        auto **vt = *reinterpret_cast<void ***>(packet);
        const int id = reinterpret_cast<GetIdFn>(vt[2])(packet);  // Packet::getId 在槽 2
        if (id == kCommandRequestPacketId) {
            const soul::FcCommand c = parseFcPacket(packet);
            switch (c.kind) {
            case soul::FcCommand::Toggle:
                gWant.store(!gWant.load(std::memory_order_relaxed), std::memory_order_relaxed);
                return;  // 吞掉，不发给服务器（否则会提示「未知命令」）
            case soul::FcCommand::Speed: {
                gSpeed.store(c.value, std::memory_order_relaxed);
                gSpeedChanged.store(c.value, std::memory_order_relaxed);
                char buf[64];
                std::snprintf(buf, sizeof buf, "灵魂出窍：速度 %.1f 格/秒", c.value);
                notice(buf);
                return;
            }
            case soul::FcCommand::BadSpeed:
                notice("灵魂出窍：用法 /fc 或 /fc speed 1~100");
                return;
            case soul::FcCommand::None:
                break;
            }
        }
    }
    if (gOrigSend) gOrigSend(self, packet);
}
std::mutex gInstallMutex;
bool gInstalled = false;
std::string gInstallStatus;
std::atomic<bool> gOtherMod{false};  // 单独的灵魂出窍模组也在：我们的钩子什么都不做

bool otherModMapped() {
    FILE *maps = std::fopen("/proc/self/maps", "r");
    if (!maps) return false;
    char line[512];
    bool other = false;
    // 单独的灵魂出窍，或者改名前的 BedrockHolo（0.35 起也带着灵魂出窍）
    while (!other && std::fgets(line, sizeof line, maps))
        other = std::strstr(line, "libsoul_freecam.so") != nullptr || std::strstr(line, "libbedrockholo.so") != nullptr;
    std::fclose(maps);
    return other;
}

// 装一个 RTTI vtable 槽上的内联 hook，成功返回目标地址
std::uintptr_t hookSlot(std::string_view rtti, std::size_t slot, void *detour, void *orig) {
    const std::uintptr_t t = pl::memory::resolveVtableFunction(rtti, slot, kLib);
    if (!t) return 0;
    if (pl::memory::hook(reinterpret_cast<pl::memory::FuncPtr>(t), reinterpret_cast<pl::memory::FuncPtr>(detour),
                         reinterpret_cast<pl::memory::FuncPtr *>(orig)) != 0) {
        return 0;
    }
    return t;
}

}  // namespace

bool install(std::string &status) {
    std::lock_guard lock(gInstallMutex);
    if (gInstalled) {
        status = gInstallStatus;
        return true;
    }
    gInstalled = true;
    // 单独的灵魂出窍模组还装着：两个一起挂同一批函数会打架，这次不启用内置的
    if (otherModMapped()) {
        gOtherMod.store(true);
        gInstallStatus = "灵魂出窍：单独的「灵魂出窍」或旧的 BedrockHolo 还装着，请在 LeviLauncher 里删掉它；这次先不启用内置的";
        status = gInstallStatus;
        return true;
    }
    // 版本保护：不是 1.26.66 就一个 hook 都不装（地址全是按这一版逆向的）
    if (const GameBuild build = gameBuild(); build != GameBuild::V1_26_66) {
        gInstallStatus = std::string("灵魂出窍：只支持 1.26.66，当前是 ") + std::string(gameBuildName(build)) + "，没有启用";
        status = gInstallStatus;
        return true;
    }
    gVersionOk = checkGameVersion();
    if (!gVersionOk) {
        gInstallStatus = std::string("灵魂出窍：只支持 1.26.66，当前游戏版本对不上（") + gVersionWhy + "），没有启用";
        status = gInstallStatus;
        return true;
    }
    // /fc 指令
    gSendTarget = hookSlot(kSenderRtti, kSenderSendSlot, reinterpret_cast<void *>(&sendDetour), &gOrigSend);
    // 移动输入：ClientInstance::update 抓 this；CameraAPI 槽 8 里第一个 BL = getMoveInput
    gClientUpdateTarget =
        hookSlot(kClientInstanceRtti, kClientUpdateSlot, reinterpret_cast<void *>(&clientUpdateDetour), &gOrigClientUpdate);
    if (const std::uintptr_t flyInput = pl::memory::resolveVtableFunction(kCameraApiRtti, kCameraApiFlyInputSlot, kLib)) {
        gGetMoveInput = reinterpret_cast<GetMoveInputFn>(firstBlTarget(flyInput, 0x40));
    }
    // 相机系统 tick（之后把灵魂坐标写回 +0x38）
    for (std::size_t i = 0; i < kCameraWriterCount; ++i) {
        gWriterTarget[i] = hookSlot(kCameraWriterRtti[i], 6, kWriterDetours[i], &gWriterOrig[i]);
        if (gWriterTarget[i]) ++gWriterHooked;
    }
    // 输入系统 tick（写完输入立刻截走，身体就读不到）
    gInputUpdateTarget =
        hookSlot(kInputUpdateRtti, kInputUpdateTickSlot, reinterpret_cast<void *>(&inputUpdateDetour), &gOrigInputUpdate);
    // 禁止交互 / 隐藏手和界面 / 看见身体 / 自动回魂
    installGuard();
    gHideHudTarget = hookAt(kGetHideHudVa, reinterpret_cast<void *>(&hideHudDetour), &gOrigHideHud);
    gHideHandTarget = hookAt(kGetHideHandVa, reinterpret_cast<void *>(&hideHandDetour), &gOrigHideHand);
    gVisibilityTarget = hookAt(kVisibilityTickVa, reinterpret_cast<void *>(&visibilityDetour), &gOrigVisibility);
    gEntityEventTarget = hookAt(kEntityEventVa, reinterpret_cast<void *>(&entityEventDetour), &gOrigEntityEvent);

    // UpdatePlayerFromCamera：RTTI → 系统适配器 vtable 槽 6（tick）→ tick 里调用的、字节符合签名的那个函数，
    // 再和全库签名互相核对
    std::uintptr_t viaRtti = 0;
    if (const std::uintptr_t tick = pl::memory::resolveVtableFunction(kAdapterRtti, kAdapterTickSlot, kLib)) {
        viaRtti = findCalleeInTick(tick, kTickScanBytes, kSigUpdatePlayerFromCamera);
    }
    const std::uintptr_t viaSig = pl::memory::resolveSignature(kSigUpdatePlayerFromCamera, kLib);
    if (viaRtti && viaSig && viaRtti != viaSig) {
        gTargetSource = "conflict";
    } else {
        gTarget = viaRtti ? viaRtti : viaSig;
        gTargetSource = viaRtti && viaSig ? "rtti+sig" : viaRtti ? "rtti" : viaSig ? "sig" : "none";
        if (gTarget && pl::memory::hook(reinterpret_cast<pl::memory::FuncPtr>(gTarget),
                                        reinterpret_cast<pl::memory::FuncPtr>(&updatePlayerFromCameraDetour),
                                        reinterpret_cast<pl::memory::FuncPtr *>(&gOrig)) != 0) {
            gTarget = 0;
        }
    }
    char buf[256];
    std::snprintf(buf, sizeof buf,
                  "灵魂出窍：%s  相机 %s  /fc %d  写回 %d/%d  输入 %d%d%d  禁止交互 %d/%d  隐藏 %d%d  身体 %d  事件 %d",
                  gTarget ? "已挂钩" : "没挂上", gTargetSource, gSendTarget ? 1 : 0, gWriterHooked,
                  static_cast<int>(kCameraWriterCount), gClientUpdateTarget ? 1 : 0, gGetMoveInput ? 1 : 0,
                  gInputUpdateTarget ? 1 : 0, gGuardCount, static_cast<int>(kGuardCount), gHideHandTarget ? 1 : 0,
                  gHideHudTarget ? 1 : 0, gVisibilityTarget ? 1 : 0, gEntityEventTarget ? 1 : 0);
    gInstallStatus = buf;
    status = gInstallStatus;
    return true;
}

bool checkOtherMod() {
    if (gOtherMod.load()) return false;  // 早就知道了
    if (!otherModMapped()) return false;
    gOtherMod.store(true);
    gEnabled.store(false);
    gWant.store(false);
    return true;
}

std::uintptr_t slotValue(std::uintptr_t slotAddr) {
    for (std::size_t i = 0; i < kGuardCount; ++i) {
        if (gGuardPatched[i] && at(kGuardPatches[i].vt) + kGuardPatches[i].slot * 8 == slotAddr) return gGuardOrigSlot[i];
    }
    return *reinterpret_cast<const std::uintptr_t *>(slotAddr);
}

void set(const Options &o) {
    const bool enabled = o.enabled && !gOtherMod.load(std::memory_order_relaxed);
    gEnabled.store(enabled, std::memory_order_relaxed);
    if (!enabled) gWant.store(false, std::memory_order_relaxed);  // 在外面的话飞回来
    gSpeed.store(soul::clampSpeed(o.speed), std::memory_order_relaxed);
    gMaxDist.store(o.maxDistance > 0 ? o.maxDistance : 64.f, std::memory_order_relaxed);
    gRestoreLook.store(o.restoreLook, std::memory_order_relaxed);
    gFlyBack.store(o.flyBack, std::memory_order_relaxed);
    gSeeBody.store(o.seeBody, std::memory_order_relaxed);
    gHideHand.store(o.hideHand, std::memory_order_relaxed);
    gHideHud.store(o.hideHud, std::memory_order_relaxed);
    gLeaveOnHit.store(o.leaveOnHit, std::memory_order_relaxed);
}

bool out() { return gOut.load(std::memory_order_relaxed); }

std::string statusLine() {
    std::string n = currentNotice();
    if (!n.empty()) return n;
    char buf[160];
    switch (gState.load(std::memory_order_relaxed)) {
    case 1:
        std::snprintf(buf, sizeof buf, "灵魂出窍：离身体 %.1f 格  速度 %.0f%s（/fc 回来）",
                      gDistance.load(std::memory_order_relaxed), gSpeed.load(std::memory_order_relaxed),
                      gSprinting.load(std::memory_order_relaxed) ? " ×2" : "");
        return buf;
    case 2:
        return "灵魂出窍：正在飞回身体";
    default:
        return {};
    }
}

std::string debugLine() {
    std::string s;
    {
        std::lock_guard lock(gInstallMutex);
        if (!gInstalled) return "灵魂出窍：还没装";
        if (!gVersionOk) return gInstallStatus;
        s = gInstallStatus;
    }
    char buf[200];
    std::snprintf(buf, sizeof buf, "  调用 %u  截输入 %u  核对 %d/%d  拦下 %u  身体标记 %d  维度 %d  m%d e%d",
                  gPublishedCalls.load(std::memory_order_relaxed), gInputTicks.load(std::memory_order_relaxed),
                  gValidProgress.load(std::memory_order_relaxed), soul::PosValidator::kNeeded,
                  gGuardBlocked.load(std::memory_order_relaxed), gBodyTagged.load(std::memory_order_relaxed), gStartDim,
                  gGuardMismatch, gGuardErrno);
    return s + buf;
}

std::optional<float> takeSpeedChange() {
    const float v = gSpeedChanged.exchange(0.f, std::memory_order_relaxed);
    if (v <= 0.f) return std::nullopt;
    return v;
}

}  // namespace lamium::game::soulcam
