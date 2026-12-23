// TechKi 平躺掉落物：掉在地上的物品不再上下浮动、不再转圈，平躺在地上，每个朝向随机；掉落和扔出去时在空中翻滚，
// 落地后躺平；画成立体方块的物品（石头、泥土等）不放倒，立着贴地。
//
// 基岩版画掉落物的是 ItemRenderer 的 render（虚函数第 3 个）。它先把矩阵移到物品位置，再上移
//   sin(2t + 浮动偏移) * 0.1 + 0.1 (+ 刚掉出来时的弹跳)，t = (存活刻数 + 插值) * 0.05，
// 然后 glm::rotate(矩阵, t 弧度, (0,1,0)) 转圈，最后按物品种类画（堆叠多的画几份）。
// 这里：
//   1. 那两处 sin 改成固定的 -1：物品停在浮动的最低点（原版保证这时不陷进地面）。1.26.66、1.26.71 是 render 里
//      两条 bl sinf；1.26.45、1.26.52 是 render 调的一个小函数（只有 render 调它）里的两条 bl；
//      1.21.130、1.26.21、1.26.33 是那个小函数里查 sin 表，改那两条 ldr；
//   2. 挂 glm::rotate：渲染入口做标记，标记后的第一次旋转（就是转圈那次）换成
//      绕竖轴转一个每个物品固定的角度（用它的浮动偏移，原版本来就是随机的），再绕 X 轴放倒 90 度
//      （正面朝上）。空中的物品（看它位置的竖直变化）再绕 X 轴翻滚，落地后转回最近的平躺角度。
//   立体方块的判断和原版 render 一样：物品对应方块的渲染形状是立体的，或者物品带那个标签。
// 锁版本：地址按版本放在 versions/<版本>/ItemFlat.h（每个安装包只编进自己那份，见 itemflat/ItemFlatData.h），
// build-id 不对就什么都不改。新版本的地址用 tools/port_itemflat.py 从游戏文件里找。
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#include <pl/Mod.hpp>
#include <pl/ModMenu.hpp>
#include <pl/memory/Hook.hpp>
#include <pl/memory/Patch.hpp>

#include "game/Hooks.h"
#include "itemflat/ItemFlatData.h"
#include "versions/Games.h"
#include "versions/Loaded.h"

namespace {

using techki::itemflat::Build;

constexpr const char *kVersion = "1.4.2";
constexpr const char *kModuleId = "techki.itemflat";
constexpr std::size_t kItemBlockSlot = 7;  // Item 虚表：对应方块（1.21.130 返回 WeakPtr<BlockLegacy> const&）
constexpr std::size_t kStackItem = 8;      // ItemStack：指向 Item 的 WeakPtr

const Build *gB = nullptr;
std::uintptr_t gBase = 0;
std::uintptr_t at(std::uintptr_t va) { return gBase + va; }

template <class R, class... A>
R call(std::uintptr_t va, A... a) {
    return reinterpret_cast<R (*)(A...)>(at(va))(a...);
}

bool parseBool(std::string_view v) { return v == "true" || v == "1" || v == "on"; }

// ---- 设置（菜单线程写，渲染线程读）----
std::atomic<bool> gOn{true};
std::atomic<bool> gFlat{true};
std::atomic<bool> gTumble{true};
std::atomic<float> gHeight{0.03f};      // 平躺的物品：离地多高（格），免得和地面重叠闪烁
std::atomic<float> gBlockHeight{0.0f};  // 立体方块：在原版最低点基础上挪多少

// ---- 钩子 ----
struct Mat4 {
    float m[16];  // glm：按列存
};
struct Vec3 {
    float x, y, z;
};

using RenderFn = void (*)(void *, void *, void *);
using RotateFn = Mat4 (*)(const Mat4 &, float, const Vec3 &);
RenderFn gOrigRender = nullptr;
RotateFn gOrigRotate = nullptr;

thread_local const std::uint8_t *tItem = nullptr;  // 正在画、还没转圈的掉落物

// ---- 每个掉落物的翻滚状态（按 actor 地址，几秒没画到就删）----
struct State {
    // 是哪个掉落物、什么物品：捡起一个又掉一个时，新的常常用上旧的那块内存
    std::uint32_t bob = 0;
    std::uintptr_t item = 0;
    float lastY = 0;
    double changedAt = 0;  // 位置上次变化
    double movingAt = -1;  // 上次竖直速度够快（在空中）
    double frameAt = 0;
    double seenAt = 0;
    float tumble = 0;      // 绕 X 轴额外转的角度
    bool solid = false;    // 画成立体方块
};
std::mutex gStateMutex;
std::unordered_map<const void *, State> gStates;
double gSweepAt = 0;

double nowSeconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

/** WeakPtr<T>（指向 {T*, 计数}）里的 T*。 */
void *weakGet(const void *weak) {
    const auto *counter = *static_cast<void *const *>(weak);
    return counter ? *static_cast<void *const *>(counter) : nullptr;
}

void *stackItem(std::uint8_t *stack) {
    if (gB->stackItem) return call<void *>(gB->stackItem, stack);
    return weakGet(stack + kStackItem);
}

void *stackBlock(std::uint8_t *stack) {
    if (gB->stackBlock) return call<void *>(gB->stackBlock, stack);
    void *item = weakGet(stack + kStackItem);
    if (!item) return nullptr;
    auto *vt = *reinterpret_cast<std::uintptr_t *const *>(item);
    return weakGet(reinterpret_cast<const void *(*)(void *)>(vt[kItemBlockSlot])(item));
}

/** 和原版 render 一样判断：画成立体方块，还是平面贴图。 */
bool rendersSolid(const std::uint8_t *actor) {
    auto *stack = const_cast<std::uint8_t *>(actor + gB->stack);
    int shape = -1;
    if (void *legacy = stackBlock(stack)) {
        auto *info = call<const std::uint8_t *>(
            gB->blockGraphics, gB->graphicsArg ? *reinterpret_cast<void **>(static_cast<std::uint8_t *>(legacy) + gB->graphicsArg)
                                               : legacy);
        if (info) std::memcpy(&shape, info + gB->shapeOff, sizeof shape);
        else if (gB->itemShapeSlot) return false;
    } else if (!gB->itemShapeSlot) {
        // 1.26.71：原版不问物品自己的形状，按 -1 判断
    } else if (void *item = stackItem(stack)) {
        auto *vt = *reinterpret_cast<std::uintptr_t *const *>(item);
        shape = reinterpret_cast<int (*)(void *)>(vt[gB->itemShapeSlot / 8])(item);
    } else {
        return false;
    }
    if (call<bool>(gB->shapeIs3D, shape)) return true;
    return call<bool>(gB->stackHasTag, stack, reinterpret_cast<const void *>(at(gB->tag3D)), false);
}

/** 这一帧的翻滚角度；更新位置记录。 */
float tumbleOf(const std::uint8_t *actor, bool &solid) {
    constexpr double kAirSpeed = 0.8;   // 竖直速度超过这个（格/秒）算在空中
    constexpr double kAirHold = 0.15;   // 慢下来后还算在空中多久（秒）
    constexpr float kSpin = 9.0f;       // 空中翻滚速度（弧度/秒）
    constexpr float kPi = 3.14159265f;
    const double now = nowSeconds();
    float y = 0;
    const auto *pos = *reinterpret_cast<const float *const *>(actor + gB->posPtr);
    if (pos) y = pos[1];
    std::uint32_t bob;
    std::uintptr_t what;
    std::memcpy(&bob, actor + gB->bobOffset, sizeof bob);
    std::memcpy(&what, actor + gB->stack + kStackItem, sizeof what);

    std::lock_guard lock(gStateMutex);
    if (now - gSweepAt > 2.0) {
        gSweepAt = now;
        std::erase_if(gStates, [&](const auto &kv) { return now - kv.second.seenAt > 4.0; });
    }
    auto [it, fresh] = gStates.try_emplace(actor);
    State &st = it->second;
    if (fresh || st.bob != bob || st.item != what) {
        st = State{};
        st.bob = bob;
        st.item = what;
        st.lastY = y;
        st.changedAt = st.frameAt = now;
        st.solid = rendersSolid(actor);
    }
    st.seenAt = now;
    solid = st.solid;
    if (y != st.lastY) {  // 位置按游戏刻（每秒 20 次）更新
        const double dt = std::max(now - st.changedAt, 0.05);
        if (std::fabs(y - st.lastY) / dt > kAirSpeed) st.movingAt = now;
        st.lastY = y;
        st.changedAt = now;
    }
    const float dt = float(std::clamp(now - st.frameAt, 0.0, 0.1));
    st.frameAt = now;
    if (!gTumble.load(std::memory_order_relaxed)) {
        st.tumble = 0;
    } else if (st.movingAt >= 0 && now - st.movingAt < kAirHold) {
        st.tumble = std::fmod(st.tumble + dt * kSpin, 4 * kPi);
    } else {  // 落地：转回最近的平躺角度（平面物品正反都算；方块转回正的）
        const float step = solid ? 2 * kPi : kPi;
        const float target = std::round(st.tumble / step) * step;
        st.tumble += (target - st.tumble) * std::min(1.0f, dt * 12.0f);
        if (std::fabs(target - st.tumble) < 0.001f) st.tumble = 0;
    }
    return st.tumble;
}

void renderDetour(void *self, void *ctx, void *data) {
    const auto *item = data ? *static_cast<const std::uint8_t *const *>(data) : nullptr;
    tItem = gOn.load(std::memory_order_relaxed) && item && !(item[gB->skipFlag] & 1) ? item : nullptr;
    lamium::game::original(gOrigRender)(self, ctx, data);
    tItem = nullptr;
}

Mat4 rotateDetour(const Mat4 &m, float angle, const Vec3 &axis) {
    const auto rotate = lamium::game::original(gOrigRotate);
    const std::uint8_t *item = tItem;
    if (!item) return rotate(m, angle, axis);
    tItem = nullptr;  // 只换转圈那一次
    float yaw;
    std::memcpy(&yaw, item + gB->bobOffset, sizeof yaw);
    if (!std::isfinite(yaw)) yaw = 0;
    bool solid = false;
    const float tumble = lamium::game::guarded("平躺掉落物", 0.0f, [&] { return tumbleOf(item, solid); });
    const bool flat = !solid && gFlat.load(std::memory_order_relaxed);
    Mat4 t = m;
    const float h = solid ? gBlockHeight.load(std::memory_order_relaxed)
                  : flat ? gHeight.load(std::memory_order_relaxed) : 0.0f;
    for (int i = 0; i < 4; ++i) t.m[12 + i] += m.m[4 + i] * h;  // 先沿竖直方向挪 h 格
    Mat4 r = rotate(t, yaw, Vec3{0, 1, 0});
    const float tilt = (flat ? -1.5707964f : 0.0f) + tumble;  // -90 度：正面朝上
    if (tilt != 0) r = rotate(r, tilt, Vec3{1, 0, 0});
    return r;
}

std::uint32_t readInsn(std::uintptr_t va) {
    const auto b = pl::memory::readBytes(at(va), 4);
    if (b.size() != 4) return 0;
    std::uint32_t w;
    std::memcpy(&w, b.data(), 4);
    return w;
}

/** 两处 sin 调用：开时改成 fmov s0, #-1.0（不再浮动），关时还原。 */
void setBobPatch(bool on) {
    // 已经改过就不再写：同一个名字写第二次，记下的「原来的字节」会变成改过的，关掉时就还原不了。
    static std::mutex mutex;
    static bool patched = false;
    std::lock_guard lock(mutex);
    if (patched == on) return;
    patched = on;
    for (int i = 0; i < 2; ++i) {
        const std::string name = "techki.itemflat.sin" + std::to_string(i);
        if (on) {
            const std::uint8_t *p = reinterpret_cast<const std::uint8_t *>(&gB->sinPatch[i]);
            pl::memory::writeBytes(at(gB->sinCalls[i]), std::span<const std::uint8_t>(p, 4), name);
        } else {
            pl::memory::revertPatch(name);
        }
    }
}

class ItemFlatMod {
public:
    static ItemFlatMod &instance() {
        static ItemFlatMod mod;
        return mod;
    }
    ItemFlatMod() : mSelf(*ll::mod::NativeMod::current()) {}
    [[nodiscard]] ll::mod::NativeMod &getSelf() const { return mSelf; }

    bool load() {
        const auto game = techki::loadedGame();
        std::string have;
        for (const auto *b : techki::itemflat::packagedBuilds()) {
            if (game.is(b->buildId, b->noteVa)) {
                gB = b;
                gBase = game.bias;
                break;
            }
            have += (have.empty() ? "" : "、") + std::string(b->version);
        }
        if (!gB) {
            mStatus = techki::wrongPackageText(have, techki::gameNameOf(game.buildId));
        } else if (readInsn(gB->sinCalls[0]) != gB->sinInsn || readInsn(gB->sinCalls[1]) != gB->sinInsn2) {
            mStatus = "游戏代码和预期的不一样（可能被别的模组改过），没有启用";
            gB = nullptr;
        } else {
            const bool a = pl::memory::hook(reinterpret_cast<pl::memory::FuncPtr>(at(gB->render)),
                                            reinterpret_cast<pl::memory::FuncPtr>(&renderDetour),
                                            reinterpret_cast<pl::memory::FuncPtr *>(&gOrigRender)) == 0;
            const bool b = pl::memory::hook(reinterpret_cast<pl::memory::FuncPtr>(at(gB->rotate)),
                                            reinterpret_cast<pl::memory::FuncPtr>(&rotateDetour),
                                            reinterpret_cast<pl::memory::FuncPtr *>(&gOrigRotate)) == 0;
            if (!a || !b) {
                mStatus = "函数没挂上，没有启用";
                gB = nullptr;
            }
        }
        mSelf.getLogger().info("ItemFlat {}: {}", kVersion, mStatus.empty() ? "ok" : mStatus);
        return true;
    }

    bool enable() {
        if (gB) setBobPatch(gOn.load());
        const bool registered =
            pl::modmenu::ModuleBuilder(kModuleId, "TechKi 平躺掉落物")
                .modId(mSelf.getId())
                .description((mStatus.empty() ? std::string() : mStatus + "\n") +
                             "掉在地上的物品不再上下浮动和转圈，平躺在地上，朝向随机；掉落和扔出去时在空中翻滚，落地后躺平。"
                             "石头、泥土这类立体方块不放倒，立着贴地。\n"
                             "物品浮在半空或陷进地里时，调两个「离地高度」。版本 " + kVersion)
                .defaultEnabled(true)
                .config("flat", "平躺（关掉就只是不转不浮）", pl::modmenu::ConfigType::Toggle, "true")
                .config("tumble", "空中翻滚", pl::modmenu::ConfigType::Toggle, "true")
                .config("height", "平躺物品离地高度（格）", pl::modmenu::ConfigType::SliderFloat, "0.03", "-0.3", "0.3")
                .config("blockHeight", "方块离地高度（格）", pl::modmenu::ConfigType::SliderFloat, "0", "-0.5", "0.5")
                .onToggle([](std::string_view, bool on) {
                    gOn.store(on);
                    if (gB) setBobPatch(on);
                })
                .onConfigChanged([](std::string_view, std::string_view key, std::string_view value) {
                    const float f = std::strtof(std::string(value).c_str(), nullptr);
                    if (key == "flat") gFlat.store(parseBool(value));
                    else if (key == "tumble") gTumble.store(parseBool(value));
                    else if (key == "height") gHeight.store(f);
                    else if (key == "blockHeight") gBlockHeight.store(f);
                })
                .registerModule();
        if (!registered) mSelf.getLogger().warn("Mod Menu module not registered");
        return true;
    }

    bool disable() {
        pl::modmenu::unregisterModule(kModuleId);
        gOn.store(false);
        if (gB) setBobPatch(false);
        return true;
    }

private:
    ll::mod::NativeMod &mSelf;
    std::string mStatus;
};

}  // namespace

PL_REGISTER_MOD(ItemFlatMod, ItemFlatMod::instance())
