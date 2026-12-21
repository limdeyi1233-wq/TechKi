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
// 锁版本：地址只对表里的版本，build-id 不对就什么都不改。新版本的地址用 tools/port_itemflat.py 从游戏文件里找。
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

#include <link.h>

#include <pl/Mod.hpp>
#include <pl/ModMenu.hpp>
#include <pl/memory/Hook.hpp>
#include <pl/memory/Patch.hpp>

namespace {

constexpr const char *kVersion = "1.3.0";
constexpr std::string_view kLib = "libminecraftpe.so";
constexpr const char *kModuleId = "techki.itemflat";
constexpr std::uint32_t kFmovS0 = 0x1E3E1000, kFmovS1 = 0x1E3E1001;  // fmov s0 / s1, #-1.0
constexpr std::size_t kItemBlockSlot = 7;  // Item 虚表：对应方块（1.21.130 返回 WeakPtr<BlockLegacy> const&）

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

constexpr Build kBuilds[] = {
    {
        "1.26.66",
        "e96ddd68541814923c35460f8b99f27a66c51232",
        0x14320098,
        0xab71ed8, 0x9096b58, {0xab721ac, 0xab721e0}, 0x94f2f946, 0x94f2f939, {kFmovS0, kFmovS0}, 0x458, 0x44c,
        0x228, 0x3a8, 0x10777f6c, 0x1076eb10, 0xab04c88, 0, 0x10, 0x100, 0xaab453c, 0x10771888, 0x141eb220,
    },
    {
        "1.21.130",
        "a1d9a1bc8bbbef3a96cb9f28fb050ebc2e137433",
        0x11cd4098,
        0xa0e4e88, 0x8f62540, {0xa0e4130, 0xa0e4184}, 0xbc685921, 0xbc685920, {kFmovS1, kFmovS0}, 0x440, 0x434,
        0x208, 0x390, 0, 0, 0xa02a800, 0x288, 0x10, 0x100, 0xa0b5f64, 0xf144f0c, 0x11bc4420,
    },
    {
        "1.26.21",
        "f63cd9d5270c274bb9422f050a3677ccdeb8b8b5",
        0x13dfc098,
        0xabbfe94, 0x979779c, {0xabbf13c, 0xabbf190}, 0xbc685921, 0xbc685920, {kFmovS1, kFmovS0}, 0x440, 0x434,
        0x208, 0x390, 0, 0, 0xaab32bc, 0x258, 0x10, 0x100, 0xab3fbf4, 0x10b0710c, 0x13ce7428,
    },
    {
        "1.26.33",
        "2e318db12824cadb2618754ab7c82fa96fb30659",
        0x149e0098,
        0xb031a40, 0x9bee9c4, {0xb030ce8, 0xb030d3c}, 0xbc685921, 0xbc685920, {kFmovS1, kFmovS0}, 0x440, 0x434,
        0x208, 0x390, 0, 0, 0xaf362a8, 0x200, 0x10, 0x100, 0xafc3848, 0x11304a48, 0x148c0ad0,
    },
    {
        "1.26.45",
        "868e275cb295e9a275bb29d2258edc2f7dc48761",
        0x1281c098,
        0xa29f708, 0x88de3a0, {0xa29ec24, 0xa29ec58}, 0x95e0fec7, 0x95e0feba, {kFmovS0, kFmovS0}, 0x440, 0x434,
        0x208, 0x390, 0, 0xf63929c, 0xa2189dc, 0, 0x10, 0x100, 0xa280e68, 0xf63be90, 0x126f2328,
    },
    {
        "1.26.52",
        "56de9eed077631e03a31f4f58eb2f0e00071d335",
        0x135f4098,
        0xa71214c, 0x8cbf8e0, {0xa711668, 0xa71169c}, 0x94f6c5a7, 0x94f6c59a, {kFmovS0, kFmovS0}, 0x440, 0x434,
        0x208, 0x390, 0xffa4814, 0xff7ff3c, 0xa65fb0c, 0, 0x10, 0x100, 0xa6c8364, 0xff87240, 0x134c07f0,
    },
    {
        "1.26.71",
        "fe42af0577971740c92ff18cd32978ef4287d824",
        0x14468098,
        0xa094c40, 0x7dda170, {0xa094f58, 0xa094f8c}, 0x94e5b3ce, 0x94e5b3c1, {kFmovS0, kFmovS0}, 0x470, 0x464,
        0x230, 0x3c0, 0x10011cbc, 0xffedba0, 0x9ffecbc, 0, 0x10, 0, 0xa0695c0, 0xfff3324, 0x14313a78,
    },
};

const Build *gB = nullptr;
std::uintptr_t gBase = 0;
std::uintptr_t at(std::uintptr_t va) { return gBase + va; }

template <class R, class... A>
R call(std::uintptr_t va, A... a) {
    return reinterpret_cast<R (*)(A...)>(at(va))(a...);
}

int hexNibble(char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; }

struct Loaded {
    std::uintptr_t bias = 0;
    std::uintptr_t noteVa = 0;
    std::uint8_t note[36]{};
};

/** 游戏库的加载基址和它的 GNU build-id note（同假人）。 */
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
    return weakGet(stack + 8);
}

void *stackBlock(std::uint8_t *stack) {
    if (gB->stackBlock) return call<void *>(gB->stackBlock, stack);
    void *item = weakGet(stack + 8);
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

    std::lock_guard lock(gStateMutex);
    if (now - gSweepAt > 2.0) {
        gSweepAt = now;
        std::erase_if(gStates, [&](const auto &kv) { return now - kv.second.seenAt > 4.0; });
    }
    auto [it, fresh] = gStates.try_emplace(actor);
    State &st = it->second;
    if (fresh) {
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
    bool solid = false;
    const float tumble = tumbleOf(item, solid);
    const bool flat = !solid && gFlat.load(std::memory_order_relaxed);
    Mat4 t = m;
    const float h = solid ? gBlockHeight.load(std::memory_order_relaxed)
                  : flat ? gHeight.load(std::memory_order_relaxed) : 0.0f;
    for (int i = 0; i < 4; ++i) t.m[12 + i] += m.m[4 + i] * h;  // 先沿竖直方向挪 h 格
    Mat4 r = gOrigRotate(t, yaw, Vec3{0, 1, 0});
    const float tilt = (flat ? -1.5707964f : 0.0f) + tumble;  // -90 度：正面朝上
    if (tilt != 0) r = gOrigRotate(r, tilt, Vec3{1, 0, 0});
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
        bool found = false;
        const Loaded game = loadedGame();
        for (const auto &b : kBuilds)
            if (matches(b, game)) {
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
        return true;
    }

private:
    ll::mod::NativeMod &mSelf;
    std::string mStatus;
};

}  // namespace

PL_REGISTER_MOD(ItemFlatMod, ItemFlatMod::instance())
