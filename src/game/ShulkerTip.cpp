#include "game/ShulkerTip.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

#include <pl/memory/Hook.hpp>

#include "game/GameModule.h"
#include "game/ItemNbt.h"
#include "game/LibFile.h"
#include "game/Memory.h"
#include "schematic/Names.h"

namespace lamium::game::shulkertip {

namespace {

// Item::appendFormattedHovertext(stack, level, text, showCategory); 1.26.71 dropped a slot before it.
std::size_t hovertextSlot() { return gameBuild() == GameBuild::V1_26_71 ? 54 : 55; }
constexpr std::uint32_t kRet = 0xD65F03C0;
constexpr std::uint32_t kLdrX0X0_10 = 0xF9400800; // ldr x0, [x0, #0x10]: the stack's user data
constexpr std::uint32_t kStpZeroX0 = 0xA9007C1F;  // stp xzr, xzr, [x0]: the output string cleared
constexpr std::uint32_t kMovW2_5 = 0x528000A2;    // mov w2, #5: strlen("Items")
constexpr std::uint32_t kMovW8_5 = 0x528000A8;    // mov w8, #5 (1.21.130: a string_view on the stack)
constexpr std::uint32_t kLdrX1Off10 = 0xF9400801; // ldr x1, [xN, #0x10] (masked): the user data, read inline

using ListFn = void (*)(void *out, const void *tag);
using NewFn = void *(*)(std::size_t);
using DeleteFn = void (*)(void *);

std::mutex gMutex;
bool gDone = false;
std::string gStatus = "潜影盒内容：等待游戏加载";
void *gOriginal = nullptr;
NewFn gNew = nullptr;
DeleteFn gDelete = nullptr;
std::atomic_bool gOn{true}, gChinese{true};
std::atomic_int gWritten{0};

std::uint32_t word(std::uintptr_t a) { return *reinterpret_cast<const std::uint32_t *>(a); }

std::optional<std::uintptr_t> blTarget(std::uintptr_t pc) {
  const auto w = word(pc);
  if ((w & 0xFC000000u) != 0x94000000u) return std::nullopt;
  return pc + std::uintptr_t(std::int64_t(std::int32_t(w << 6) >> 6) * 4);
}

bool hasWord(std::uintptr_t fn, std::size_t n, std::uint32_t w) {
  for (std::size_t i = 0; i < n; i++)
    if (word(fn + i * 4) == w) return true;
  return false;
}

/** Writes s into a libc++ std::string of the game, with the game's allocator. */
void assign(void *str, const std::string &s) {
  auto *b = static_cast<std::uint8_t *>(str);
  if (b[0] & 1) gDelete(*reinterpret_cast<void **>(b + 16));
  if (s.size() <= 22) {
    std::memset(b, 0, 24);
    b[0] = std::uint8_t(s.size() << 1);
    std::memcpy(b + 1, s.data(), s.size());
    return;
  }
  const std::size_t alloc = (s.size() + 16) & ~std::size_t(15);
  auto *p = static_cast<char *>(gNew(alloc));
  std::memcpy(p, s.data(), s.size());
  p[s.size()] = 0;
  const std::uint64_t cap = alloc | 1, size = s.size();
  std::memcpy(b, &cap, 8);
  std::memcpy(b + 8, &size, 8);
  std::memcpy(b + 16, &p, 8);
}

std::string listText(const std::unordered_map<std::string, int> &items) {
  std::vector<std::pair<std::string, int>> v(items.begin(), items.end());
  std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
  int total = 0;
  for (const auto &[id, n] : v) total += n;
  std::string out = "\xC2\xA7" "8共 " + std::to_string(v.size()) + " 种 " + std::to_string(total) + " 个";
  const bool zh = gChinese.load();
  for (const auto &[id, n] : v) {
    out += "\n\xC2\xA7" "7" + schematic::displayName(id, zh) + " x" + std::to_string(n);
    if (n >= 64) out += "\xC2\xA7" "8（" + std::to_string(n / 64) + " 组" + (n % 64 ? " + " + std::to_string(n % 64) : "") + "）";
  }
  return out;
}

void listDetour(void *out, const void *tag) {
  reinterpret_cast<ListFn>(gOriginal)(out, tag);
  if (!gOn.load(std::memory_order_relaxed) || !tag || !out) return;
  static std::mutex mapMutex;
  static ReadableMap map;
  static std::chrono::steady_clock::time_point loaded{};
  std::unordered_map<std::string, int> items;
  {
    std::lock_guard lock(mapMutex);
    const auto now = std::chrono::steady_clock::now();
    if (now - loaded > std::chrono::seconds(2)) {
      map.load();
      loaded = now;
    }
    addContainedItems(map, reinterpret_cast<std::uintptr_t>(tag), items);
  }
  if (items.empty()) return; // empty, or not readable: the game's own text stays
  assign(out, listText(items));
  gWritten.fetch_add(1, std::memory_order_relaxed);
}

} // namespace

bool install(std::string &status) {
  std::lock_guard lock(gMutex);
  if (gDone) {
    status = gStatus;
    return true;
  }
  auto mod = GameModule::find();
  if (!mod) {
    status = gStatus;
    return false;
  }
  gDone = true;
  const auto fail = [&](const char *why) {
    status = gStatus = std::string("潜影盒内容：") + why + "（游戏版本不支持？）";
    return true;
  };
  void *lib = dlopen("libminecraftpe.so", RTLD_NOLOAD | RTLD_NOW);
  if (lib) {
    gNew = reinterpret_cast<NewFn>(dlsym(lib, "_Znwm"));
    gDelete = reinterpret_cast<DeleteFn>(dlsym(lib, "_ZdlPv"));
  }
  if (!gNew || !gDelete) return fail("找不到游戏的内存分配函数");
  const auto vt = mod->findVtable("ShulkerBoxBlockItem");
  if (!vt) return fail("找不到潜影盒物品");
  const auto fn = *reinterpret_cast<const std::uintptr_t *>(vt + hovertextSlot() * 8);
  if (!mod->isCode(fn)) return fail("提示函数地址无效");
  // Its calls: the base hover text, the user data getter (1.21.130 reads it inline: ldr x1, [xN, #0x10]), then the
  // list, which clears its output string and looks up "Items" (length 5 in w2, or in w8 for a string_view).
  std::vector<std::pair<std::uintptr_t, std::size_t>> calls; // target, instruction index
  for (std::size_t i = 0; i < 24 && calls.size() < 3; i++)
    if (auto t = blTarget(fn + i * 4); t && mod->isCode(*t)) calls.emplace_back(*t, i);
  std::uintptr_t list = 0;
  for (std::size_t k = 1; k < calls.size() && !list; k++) {
    const auto [t, at] = calls[k];
    if (!hasWord(t, 16, kStpZeroX0) || !(hasWord(t, 24, kMovW2_5) || hasWord(t, 24, kMovW8_5))) continue;
    bool userData = word(calls[k - 1].first) == kLdrX0X0_10 && word(calls[k - 1].first + 4) == kRet;
    for (std::size_t j = at >= 3 ? at - 3 : 0; j < at; j++)
      userData |= (word(fn + j * 4) & 0xFFFFFC1Fu) == kLdrX1Off10;
    if (userData) list = t;
  }
  if (!list) return fail("提示函数和预期不一致");
  if (pl::memory::hook(reinterpret_cast<void *>(list), reinterpret_cast<void *>(&listDetour), &gOriginal) != 0)
    return fail("挂钩失败");
  status = gStatus = "潜影盒内容：已挂钩";
  return true;
}

void set(bool on, bool chineseNames) {
  gOn = on;
  gChinese = chineseNames;
}

int written() { return gWritten.load(); }

} // namespace lamium::game::shulkertip
