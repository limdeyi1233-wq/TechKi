// TechKi 平躺掉落物：掉在地上的物品不再上下浮动、不再转圈，平躺在地上，每个朝向随机。
//
// 基岩版画掉落物的是 ItemRenderer 的 render（虚函数第 3 个）。它先把矩阵移到物品位置，再上移
//   sin(2t + 浮动偏移) * 0.1 + 0.1 (+ 刚掉出来时的弹跳)，t = (存活刻数 + 插值) * 0.05，
// 然后 glm::rotate(矩阵, t 弧度, (0,1,0)) 转圈，最后按物品种类画（堆叠多的画几份）。
// 这里：
//   1. 那两处 sin 调用改成固定的 -1：物品停在浮动的最低点（原版保证这时不陷进地面）；
//   2. 挂 glm::rotate：渲染入口做标记，标记后的第一次旋转（就是转圈那次）换成
//      绕竖轴转一个每个物品固定的角度（用它的浮动偏移，原版本来就是随机的），再绕 X 轴放倒 90 度。
// 锁版本：地址只对表里的版本，build-id 不对就什么都不改。
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

#include <pl/Mod.hpp>
#include <pl/ModMenu.hpp>
#include <pl/memory/Hook.hpp>
#include <pl/memory/Patch.hpp>
#include <pl/memory/Vtable.hpp>

namespace {

constexpr const char *kVersion = "1.0.0";
constexpr std::string_view kLib = "libminecraftpe.so";
constexpr const char *kModuleId = "techki.itemflat";

struct Anchor {
    std::string_view rtti;  // 带长度前缀的 RTTI 名，只用来算基址
    std::size_t slot;
    std::uintptr_t va;
};
struct Build {
    const char *version;
    const char *buildId;
    std::uintptr_t noteVa;
    Anchor anchors[3];
    std::uintptr_t render;       // ItemRenderer::render
    std::uintptr_t rotate;       // glm::rotate(mat4 const&, float, vec3 const&)
    std::uintptr_t sinCalls[2];  // render 里算浮动的两处 bl sinf
    std::uint32_t sinInsn;       // 那两条 bl 原来的编码（核对用）
    std::uint32_t sinInsn2;
    std::size_t skipFlag;        // ItemActor 上这个字节为真时原版不浮动不转圈（也就不会走到那次旋转）
    std::size_t bobOffset;       // ItemActor 的浮动偏移（float，随机）
};

constexpr Build kBuilds[] = {
    {
        "1.26.66",
        "e96ddd68541814923c35460f8b99f27a66c51232",
        0x14320098,
        {{"31ClientInputUpdateSystemInternal", 6, 0x9c50cd4}, {"20LoopbackPacketSender", 3, 0xcc89f38}, {"14ClientInstance", 24, 0x9b7b418}},
        0xab71ed8, 0x9096b58, {0xab721ac, 0xab721e0}, 0x94f2f946, 0x94f2f939, 0x458, 0x44c,
    },
};

constexpr std::uint32_t kFmovMinusOne = 0x1E3E1000;  // fmov s0, #-1.0

const Build *gB = nullptr;
std::uintptr_t gBase = 0;
std::uintptr_t at(std::uintptr_t va) { return gBase + va; }

int hexNibble(char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; }

bool matches(const Build &b) {
    std::uintptr_t base = 0;
    for (const auto &a : b.anchors) {
        const std::uintptr_t fn = pl::memory::resolveVtableFunction(a.rtti, a.slot, kLib);
        if (!fn || fn < a.va) return false;
        if (base && fn - a.va != base) return false;
        base = fn - a.va;
    }
    std::uint8_t want[36] = {0x04, 0, 0, 0, 0x14, 0, 0, 0, 0x03, 0, 0, 0, 'G', 'N', 'U', 0};
    for (int i = 0; i < 20; ++i) want[16 + i] = std::uint8_t(hexNibble(b.buildId[2 * i]) << 4 | hexNibble(b.buildId[2 * i + 1]));
    const auto note = pl::memory::readBytes(base + b.noteVa, sizeof want);
    if (note.size() != sizeof want || std::memcmp(note.data(), want, sizeof want) != 0) return false;
    gBase = base;
    return true;
}

std::string supportedList() {
    std::string s;
    for (const auto &b : kBuilds) s += (s.empty() ? "" : "、") + std::string(b.version);
    return s;
}

bool parseBool(std::string_view v) { return v == "true" || v == "1" || v == "on"; }

// ---- 设置（菜单线程写，渲染线程读）----
std::atomic<bool> gOn{true};
std::atomic<bool> gFlat{true};
std::atomic<float> gHeight{0.0f};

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

void renderDetour(void *self, void *ctx, void *data) {
    const auto *item = data ? *static_cast<const std::uint8_t *const *>(data) : nullptr;
    tItem = gOn.load(std::memory_order_relaxed) && item && !(item[gB->skipFlag] & 1) ? item : nullptr;
    gOrigRender(self, ctx, data);
    tItem = nullptr;
}

Mat4 rotateDetour(const Mat4 &m, float angle, const Vec3 &axis) {
    const std::uint8_t *item = tItem;
    if (!item) return gOrigRotate(m, angle, axis);
    tItem = nullptr;  // 只换转圈那一次
    float yaw;
    std::memcpy(&yaw, item + gB->bobOffset, sizeof yaw);
    if (!std::isfinite(yaw)) yaw = 0;
    Mat4 t = m;
    const float h = gHeight.load(std::memory_order_relaxed);
    for (int i = 0; i < 4; ++i) t.m[12 + i] += m.m[4 + i] * h;  // 先沿竖直方向挪 h 格
    Mat4 r = gOrigRotate(t, yaw, Vec3{0, 1, 0});
    if (gFlat.load(std::memory_order_relaxed)) r = gOrigRotate(r, 1.5707964f, Vec3{1, 0, 0});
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
    for (int i = 0; i < 2; ++i) {
        const std::string name = "techki.itemflat.sin" + std::to_string(i);
        if (on) {
            const std::uint8_t *p = reinterpret_cast<const std::uint8_t *>(&kFmovMinusOne);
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
        bool found = false;
        for (const auto &b : kBuilds)
            if (matches(b)) {
                gB = &b;
                found = true;
                break;
            }
        if (!found) {
            mStatus = "这个游戏版本还没适配（已适配：" + supportedList() + "），没有启用";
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
            } else {
                setBobPatch(true);
            }
        }
        mSelf.getLogger().info("ItemFlat {}: {}", kVersion, mStatus.empty() ? "ok" : mStatus);
        return true;
    }

    bool enable() {
        const bool registered =
            pl::modmenu::ModuleBuilder(kModuleId, "TechKi 平躺掉落物")
                .modId(mSelf.getId())
                .description((mStatus.empty() ? std::string() : mStatus + "\n") +
                             "掉在地上的物品不再上下浮动和转圈，平躺在地上，朝向随机。\n"
                             "如果物品浮在半空或陷进地里，调「离地高度」。版本 " + kVersion)
                .defaultEnabled(true)
                .config("flat", "平躺（关掉就只是不转不浮）", pl::modmenu::ConfigType::Toggle, "true")
                .config("height", "离地高度（格）", pl::modmenu::ConfigType::SliderFloat, "0", "-0.5", "0.5")
                .onToggle([](std::string_view, bool on) {
                    gOn.store(on);
                    if (gB) setBobPatch(on);
                })
                .onConfigChanged([](std::string_view, std::string_view key, std::string_view value) {
                    if (key == "flat") gFlat.store(parseBool(value));
                    else if (key == "height") gHeight.store(std::strtof(std::string(value).c_str(), nullptr));
                })
                .registerModule();
        if (!registered) mSelf.getLogger().warn("Mod Menu module not registered");
        return true;
    }

    bool disable() {
        pl::modmenu::unregisterModule(kModuleId);
        return true;
    }

private:
    ll::mod::NativeMod &mSelf;
    std::string mStatus;
};

}  // namespace

PL_REGISTER_MOD(ItemFlatMod, ItemFlatMod::instance())
