// 在电脑上对着真的 libminecraftpe.so 跑一遍模组自己的检查：像安卓的加载器那样把库映射进来、填好重定位，再调三个模组
// 装钩子的代码。它们只读内存，钩子只记下来、不真的装。适配新版本、改了和版本有关的代码以后用（tools/check_game.sh）。
// 每一项打印「好」或「不对」，返回不对的个数。查得到的是函数找没找到、地址对不对，进游戏好不好用还是要在手机上试。

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <functional>
#include <link.h>
#include <map>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

#include <pl/memory/Hook.hpp>

#include "bot/BotData.h"
#include "game/CameraProbe.h"
#include "game/ComparatorCode.h"
#include "game/EasyPlace.h"
#include "game/EntityBoxes.h"
#include "game/GameData.h"
#include "game/GameModule.h"
#include "game/InputAssist.h"
#include "game/LibFile.h"
#include "game/NightVision.h"
#include "game/Observers.h"
#include "game/ServerBridge.h"
#include "game/ShulkerTip.h"
#include "game/SoulFreecam.h"
#include "itemflat/ItemFlatData.h"

namespace lamium::game {
std::string findLightReader(); // LightCheck.cpp
}

namespace {

std::uintptr_t gBase = 0;
std::string gPath;
const Elf64_Phdr *gPhdr = nullptr;
int gPhnum = 0;
std::vector<std::uintptr_t> gStarts; // 每个函数的开头（.eh_frame_hdr），文件 VA，从小到大
std::map<std::string, std::vector<std::uintptr_t>> gHooks;
std::string gStage;
int gBad = 0;

void check(bool ok, const std::string &what) {
  if (!ok) gBad++;
  std::printf("  %s  %s\n", ok ? "好  " : "不对", what.c_str());
}

std::string hex(std::uintptr_t v) {
  char b[32];
  std::snprintf(b, sizeof(b), "0x%lx", static_cast<unsigned long>(v));
  return b;
}

/** 映射整个库，填好指向自己的重定位（虚表、类型信息）。 */
bool mapLibrary(const char *path) {
  const int fd = open(path, O_RDONLY);
  struct stat st{};
  if (fd < 0 || fstat(fd, &st) || st.st_size < 4096) return false;
  auto *file = static_cast<const char *>(mmap(nullptr, std::size_t(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0));
  if (file == MAP_FAILED) return false;
  const auto *eh = reinterpret_cast<const Elf64_Ehdr *>(file);
  if (std::memcmp(eh->e_ident, ELFMAG, SELFMAG) != 0 || eh->e_machine != EM_AARCH64) return false;
  const auto *ph = reinterpret_cast<const Elf64_Phdr *>(file + eh->e_phoff);
  std::uintptr_t top = 0;
  for (int i = 0; i < eh->e_phnum; i++)
    if (ph[i].p_type == PT_LOAD) top = std::max<std::uintptr_t>(top, ph[i].p_vaddr + ph[i].p_memsz);
  void *space = mmap(nullptr, top + 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (space == MAP_FAILED) return false;
  char *base = static_cast<char *>(space);
  for (int i = 0; i < eh->e_phnum; i++) {
    const auto &p = ph[i];
    if (p.p_type != PT_LOAD) continue;
    const std::uintptr_t lo = p.p_vaddr & ~std::uintptr_t(0xfff), skew = p.p_vaddr - lo, end = p.p_vaddr + p.p_filesz;
    if (mmap(base + lo, p.p_filesz + skew, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_FIXED, fd, off_t(p.p_offset - skew)) == MAP_FAILED)
      return false;
    if ((p.p_flags & PF_W) && (end & 0xfff)) std::memset(base + end, 0, 0x1000 - (end & 0xfff)); // bss
  }
  const auto bias = reinterpret_cast<std::uintptr_t>(base);
  const auto *sh = reinterpret_cast<const Elf64_Shdr *>(file + eh->e_shoff);
  for (int i = 0; i < eh->e_shnum; i++) {
    if (sh[i].sh_type == SHT_RELA) {
      const auto *r = reinterpret_cast<const Elf64_Rela *>(file + sh[i].sh_offset);
      for (std::size_t k = 0; k < sh[i].sh_size / sizeof(*r); k++)
        if (ELF64_R_TYPE(r[k].r_info) == R_AARCH64_RELATIVE)
          *reinterpret_cast<std::uint64_t *>(base + r[k].r_offset) = bias + std::uint64_t(r[k].r_addend);
    } else if (sh[i].sh_type == 19) { // SHT_RELR
      const auto *r = reinterpret_cast<const std::uint64_t *>(file + sh[i].sh_offset);
      std::uint64_t *where = nullptr;
      for (std::size_t k = 0; k < sh[i].sh_size / 8; k++) {
        if (!(r[k] & 1)) {
          where = reinterpret_cast<std::uint64_t *>(base + r[k]);
          *where++ += bias;
        } else {
          for (int j = 0; j < 63; j++)
            if (r[k] >> (j + 1) & 1) where[j] += bias;
          where += 63;
        }
      }
    }
  }
  for (int i = 0; i < eh->e_phnum; i++) { // .eh_frame_hdr：表里是（函数开头，说明）一对对的，相对这张表
    if (ph[i].p_type != PT_GNU_EH_FRAME) continue;
    const auto *t = reinterpret_cast<const std::int32_t *>(file + ph[i].p_offset);
    const auto *enc = reinterpret_cast<const std::uint8_t *>(t);
    if (enc[0] != 1 || enc[2] != 0x03 || enc[3] != 0x3B) continue;
    for (std::uint32_t k = 0; k < std::uint32_t(t[2]); k++) gStarts.push_back(ph[i].p_vaddr + std::uintptr_t(std::intptr_t(t[3 + 2 * k])));
  }
  std::sort(gStarts.begin(), gStarts.end());
  gPath = path;
  gPhdr = ph;
  gPhnum = eh->e_phnum;
  gBase = bias;
  return true;
}

/** 文件 VA va 是不是一个函数的开头（只有一两条指令的小函数可能没有登记，算对）。 */
bool functionStart(const lamium::game::GameModule &mod, std::uintptr_t va) {
  if (!mod.isCode(gBase + va) || (va & 3)) return false;
  if (std::binary_search(gStarts.begin(), gStarts.end(), va)) return true;
  const auto word = [&](std::uintptr_t a) { return *reinterpret_cast<const std::uint32_t *>(gBase + a); };
  const auto ends = [](std::uint32_t w) { return w == 0xD65F03C0u || (w & 0xFC000000u) == 0x14000000u; }; // ret、b
  const auto before = word(va - 4);
  return (ends(before) || before == 0 || before == 0xD503201Fu || (before & 0xFFE0001Fu) == 0xD4200000u) && // 前一个函数到头了
         (ends(word(va)) || ends(word(va + 4)) || ends(word(va + 8)) || ends(word(va + 12)));
}

/**
 * 钩子把函数开头的 16 个字节改成跳转。函数比这还短会写坏后面那个函数，函数里有地方跳回这 16 字节中间也不行。
 * 没有问题时返回空的。
 */
std::string noRoomForHook(std::uintptr_t va) {
  constexpr std::uintptr_t kPatch = 16;
  const auto next = std::upper_bound(gStarts.begin(), gStarts.end(), va);
  const auto end = next == gStarts.end() ? va + kPatch : *next;
  if (end - va < kPatch) return "只有 " + std::to_string(end - va) + " 字节";
  for (auto a = va; a < end; a += 4) {
    const auto w = *reinterpret_cast<const std::uint32_t *>(gBase + a);
    if (a < va + kPatch - 4 && (w == 0xD65F03C0u || (w & 0xFC000000u) == 0x14000000u || (w & 0xFFFFFC1Fu) == 0xD61F0000u))
      return "第 " + std::to_string((a - va) / 4 + 1) + " 条指令就结束了"; // ret、b、br
    std::int64_t to = 0; // 跳到哪：b / bl，b.cond / cbz / cbnz，tbz / tbnz
    if ((w & 0x7C000000u) == 0x14000000u) to = std::int64_t(std::int32_t(w << 6) >> 6) * 4;
    else if ((w & 0xFF000010u) == 0x54000000u || (w & 0x7E000000u) == 0x34000000u) to = std::int64_t(std::int32_t(w << 8) >> 13) * 4;
    else if ((w & 0x7E000000u) == 0x36000000u) to = std::int64_t(std::int32_t(w << 13) >> 18) * 4;
    if (to && a + std::uintptr_t(to) > va && a + std::uintptr_t(to) < va + kPatch) return hex(a) + " 跳回开头";
  }
  return {};
}

void checkRoom(const std::string &what, const std::vector<std::uintptr_t> &list) {
  std::string bad;
  for (const auto va : list)
    if (const auto why = noRoomForHook(va); !why.empty()) bad += "，" + hex(va) + " " + why;
  check(bad.empty() && !list.empty(), what + "：" + std::to_string(list.size()) + " 个挂钩子的函数都够长" + (bad.empty() ? "" : "，除了" + bad.substr(3)));
}

/** 村庄代码里读一个 POI 用的偏移：认领数、容量（ldp）、类型、位置挨在一起读的，整个库里只有一处。 */
std::vector<std::size_t> villagePoiInCode(const lamium::game::GameModule &mod) {
  std::vector<std::size_t> out;
  for (const auto &s : mod.segments()) {
    if (!s.exec) continue;
    const auto *w = reinterpret_cast<const std::uint32_t *>(s.start);
    const std::size_t n = s.size / 4;
    for (std::size_t i = 12; i + 24 < n; i++) {
      if ((w[i] & 0xFFC00000u) != 0xA9400000u) continue; // ldp xA, xB, [xP, #p + 0x10]
      const std::uint32_t reg = w[i] >> 5 & 31, at = (w[i] >> 15 & 0x7F) * 8;
      if (at < 0x70 || at >= 0x140 || reg == 31 || reg == 29) continue;
      const std::uint32_t p = at - 0x10;
      bool type = false, xy = false, z = false;
      for (std::size_t k = i - 12; k < i + 24; k++) {
        const auto v = w[k];
        if ((v >> 5 & 31) != reg) continue;
        const std::uint32_t op = v & 0xFFC00000u, imm = v >> 10 & 0xFFF;
        type |= op == 0xB9400000u && imm * 4 == p + 0x2c;
        xy |= (op == 0x29400000u && (v >> 15 & 0x7F) * 4 == p) || (op == 0xFD400000u && imm * 8 == p);
        z |= (op == 0xB9400000u || op == 0xBD400000u) && imm * 4 == p + 8;
      }
      if (type && xy && z) out.push_back(p);
    }
  }
  return out;
}

void checkAddresses(const lamium::game::GameModule &mod, const char *what,
                    std::initializer_list<std::pair<const char *, std::uintptr_t>> list) {
  std::string bad;
  int n = 0;
  for (const auto &[name, va] : list) {
    if (!va) continue; // 这个版本没有（内联了）
    n++;
    if (!functionStart(mod, va)) bad += std::string(bad.empty() ? "" : "，") + name + " " + hex(va);
  }
  check(bad.empty(), std::string(what) + "：" + std::to_string(n) + " 个函数地址" + (bad.empty() ? "" : "，不是函数开头的：" + bad));
}

void install(const char *stage, const char *what, std::size_t hooks, const std::function<bool(std::string &)> &fn) {
  gStage = stage;
  std::string status;
  bool done = false;
  for (int i = 0; i < 4 && !done; i++) done = fn(status);
  const auto n = gHooks[stage].size();
  std::replace(status.begin(), status.end(), '\n', ' ');
  check(done && n >= hooks, std::string(what) + "：挂了 " + std::to_string(n) + " 个函数（至少 " + std::to_string(hooks) + "）  " + status);
}

} // namespace

// ---- 给模组代码用的假环境 --------------------------------------------------------------------------------------

namespace pl::memory {
int hook(FuncPtr target, FuncPtr, FuncPtr *original, HookPriority) {
  gHooks[gStage].push_back(reinterpret_cast<std::uintptr_t>(target) - gBase);
  if (original) *original = target;
  return 0;
}
bool unhook(FuncPtr, FuncPtr) { return true; }
} // namespace pl::memory

namespace lamium::game {
std::string texturesReport() { return {}; } // Textures.cpp 要启动器的接口，这里用不到
}

extern "C" int dl_iterate_phdr(int (*callback)(dl_phdr_info *, std::size_t, void *), void *data) {
  using Fn = int (*)(int (*)(dl_phdr_info *, std::size_t, void *), void *);
  static const Fn real = reinterpret_cast<Fn>(dlsym(RTLD_NEXT, "dl_iterate_phdr"));
  if (const int r = real(callback, data)) return r;
  if (!gBase) return 0;
  dl_phdr_info info{};
  info.dlpi_addr = gBase;
  info.dlpi_name = gPath.c_str();
  info.dlpi_phdr = gPhdr;
  info.dlpi_phnum = Elf64_Half(gPhnum);
  return callback(&info, sizeof(info), data);
}

// 链接时 --wrap：游戏自己的 operator new / delete 只要有个地址
extern "C" void *__real_dlopen(const char *, int);
extern "C" void *__real_dlsym(void *, const char *);
static char gGameHandle;
static void gameFunction() {}
extern "C" void *__wrap_dlopen(const char *name, int flags) {
  return name && std::strstr(name, "libminecraftpe.so") ? &gGameHandle : __real_dlopen(name, flags);
}
extern "C" void *__wrap_dlsym(void *handle, const char *name) {
  return handle == &gGameHandle ? reinterpret_cast<void *>(&gameFunction) : __real_dlsym(handle, name);
}

int main(int argc, char **argv) {
  if (argc != 2) return std::printf("用法：techki_realcheck <…/libminecraftpe.so>\n"), 100;
  if (!std::string_view(argv[1]).ends_with("libminecraftpe.so") || !mapLibrary(argv[1]))
    return std::printf("读不了 %s（要是 arm64 的 libminecraftpe.so）\n", argv[1]), 100;
  using namespace lamium::game;
  const auto *game = gameData();
  std::printf("%s  游戏版本：%s\n", argv[1], game ? game->name : "没适配过（按最接近的试）");
  const auto mod = GameModule::find();
  if (!mod) return std::printf("找不到映射进来的库\n"), 100;
  const auto &data = gameDataOrNearest();

  std::printf("本体\n");
  check(game != nullptr, "build-id 在 versions/Games.h 里");
  // 只开着投影时服务器那边没装，方块读取自己去认 BlockSource：照它的虚表做一个假的，看世界高度是从哪两个位置读的
  // （一处写 there、别处都写 others，写在那个位置上时才读得出来）
  const auto readFrom = [vt = mod->findVtable("BlockSource")](std::int16_t others, std::int16_t there) -> int {
    alignas(8) std::array<std::int16_t, 0x200> source;
    source.fill(others);
    std::memcpy(source.data(), &vt, sizeof(vt));
    const auto at = reinterpret_cast<std::uintptr_t>(source.data());
    if (vt) server::learnSource(at);
    for (std::size_t i = sizeof(vt) / 2; i < source.size(); i++) {
      source[i] = there;
      if (server::heightOf(at)) return int(i * 2);
      source[i] = others;
    }
    return 0;
  };
  const std::pair learned{readFrom(320, -64), readFrom(-64, 320)};
  install("server", "服务器那边（打印机、粘贴、补货、换工具……）", 3, [](std::string &s) { return server::install(s); });
  {
    // report() 第一行："server: save=1 removeItem=1 … dimension=0x38"，0 就是没对上
    const std::string report = server::report();
    std::string missing;
    for (std::size_t i = report.find(' '); i != std::string::npos && i < report.find('\n');) {
      const auto j = report.find_first_of(" \n", i + 1), eq = report.find('=', i);
      if (j == std::string::npos || eq > j) break;
      const std::string value = report.substr(eq + 1, j - eq - 1);
      if (value == "0" || value == "0x0" || value.starts_with("0x0/") || value.ends_with("/0x0")) missing += report.substr(i, eq - i);
      i = report[j] == '\n' ? std::string::npos : j;
    }
    check(report.starts_with("server: ") && missing.empty(), "服务器那边每一项" + (missing.empty() ? std::string() : "，没对上的：" + missing));
  }
  {
    // 世界高度：照游戏的虚表做一个假的 BlockSource，两个数写在找到的位置上，看读出来对不对
    const std::string report = server::report();
    unsigned lo = 0, hi = 0;
    if (const auto i = report.find("height="); i != std::string::npos) std::sscanf(report.c_str() + i, "height=0x%x/0x%x", &lo, &hi);
    alignas(8) std::array<std::uint8_t, 0x400> source{};
    const auto vt = mod->findVtable("BlockSource");
    const std::int16_t bottom = -64, top = 320;
    const bool fits = lo && hi && hi + 2 <= source.size() && lo + 2 <= source.size();
    if (fits) {
      std::memcpy(source.data(), &vt, sizeof(vt));
      std::memcpy(source.data() + lo, &bottom, sizeof(bottom)), std::memcpy(source.data() + hi, &top, sizeof(top));
    }
    const auto height = server::heightOf(reinterpret_cast<std::uintptr_t>(source.data()));
    char at[80];
    std::snprintf(at, sizeof(at), "世界高度：最低在 +0x%x，最高在 +0x%x", lo, hi);
    check(fits && height == std::pair<int, int>{-64, 320} && learned == std::pair{int(lo), int(hi)}, at);
  }
  {
    // 假人每刻也走玩家的那个函数：靠虚表认出来，不然会把它当成玩家
    const auto player = mod->findVtable("ServerPlayer"), bot = mod->findVtable("SimulatedPlayer");
    const auto tick = [](std::uintptr_t vt) { return vt ? *reinterpret_cast<const std::uintptr_t *>(vt + 25 * 8) : 0; };
    check(player && bot && player != bot && tick(player) == tick(bot), "认得出假人");
  }
  {
    // 换掉的是虚表里的两格，不是挂钩子：换完再看这两格是不是已经不在游戏的代码里、别的格子没动
    const auto vt = mod->findVtable("ObserverBlock");
    std::vector<std::uintptr_t> before;
    for (std::size_t i = 0; vt && mod->isCode(reinterpret_cast<const std::uintptr_t *>(vt)[i]); i++)
      before.push_back(reinterpret_cast<const std::uintptr_t *>(vt)[i]);
    std::string status, changed;
    const bool done = observers::install(status);
    for (std::size_t i = 0; i < before.size(); i++)
      if (const auto now = reinterpret_cast<const std::uintptr_t *>(vt)[i]; now != before[i])
        changed += " " + std::to_string(i) + (mod->isCode(now) ? "（还是游戏的函数）" : "");
    const auto &o = data.observer;
    check(done && observers::ready() && changed == " " + std::to_string(o.moved) + " " + std::to_string(o.changed),
          status + "，" + std::to_string(before.size()) + " 格里换了第" + (changed.empty() ? " 0" : changed) + " 格");
  }
  {
    // 实体碰撞箱：不用地址，按组件的类型名找；代码里要有这几个名字的哈希（movz + movk），改了名就读不到
    std::string found;
    bool all = true;
    for (const auto &c : entities::components()) {
      std::size_t uses = 0;
      for (const auto &s : mod->segments()) {
        if (!s.exec) continue;
        const auto *w = reinterpret_cast<const std::uint32_t *>(s.start);
        for (std::size_t i = 1, n = s.size / 4; i < n; i++) {
          if ((w[i] & 0xFFFFFFE0u) != (0x72A00000u | c.hash >> 16 << 5)) continue;
          const std::uint32_t low = 0x52800000u | (c.hash & 0xFFFF) << 5 | (w[i] & 31);
          for (std::size_t k = 1; k <= 12 && k <= i; k++)
            if (w[i - k] == low) {
              uses++;
              break;
            }
        }
      }
      all &= uses > 0;
      found += (found.empty() ? "" : "、") + std::string(c.name) + " " + std::to_string(uses) + " 处";
    }
    check(all, "实体碰撞箱：" + found);
  }
  install("camera", "世界相机", 1, [](std::string &s) { return installCameraProbe(s); });
  install("shulker", "潜影盒内容", 1, [](std::string &s) { return shulkertip::install(s); });
  {
    // 点开的潜影盒画成格子：靠“问完说明就去弹提示”的那几处代码认出来
    ReadableMap map;
    map.load();
    int places = 0;
    for (const auto &s : mod->segments())
      for (std::uintptr_t a = s.start; s.exec && a + 4 <= s.start + s.size; a += 4)
        if (const auto w = *reinterpret_cast<const std::uint32_t *>(a); (w >> 26) == 0x25 || (w & 0xFFFFFC1Fu) == 0xD63F0000u) // bl, blr
          places += shulkertip::putsUpTip(map, a + 4);
    check(places > 0, "潜影盒格子：点开物品的提示，" + std::to_string(places) + " 个调用处认得出");
  }
  install("night", "夜视", 2, [](std::string &s) { return nightvision::install(s); });
  install("soul", "灵魂出窍", 16, [](std::string &s) { return soulcam::install(s); });
  install("easy", "轻松放置", data.easy.noHand ? 4 : 5, [](std::string &s) { return easy::install(s); });
  install("input", "自动按键、防掉边", 2, [](std::string &s) { return input::install(s); });
  {
    const auto light = findLightReader();
    check(light.empty(), "亮度" + (light.empty() ? "" : "：" + light));
  }
  {
    std::string why = "找不到 ComparatorBlockActor";
    std::optional<std::size_t> off;
    if (const auto vt = mod->findVtable("ComparatorBlockActor")) {
      const auto load = *reinterpret_cast<const std::uintptr_t *>(vt + 2 * 8);
      if (mod->isCode(load)) off = comparatorSignalOffset({reinterpret_cast<const std::uint32_t *>(load), 48});
      why = off ? "在 +" + hex(*off) : "load() 里认不出存信号的那条指令";
    }
    check(off.has_value(), "比较器的信号：" + why);
  }
  {
    const auto found = villagePoiInCode(*mod);
    std::string list;
    for (const auto p : found) list += " +" + hex(p);
    check(mod->findVtable("VillageManager") && found.size() == 1 && found[0] == data.villagePoi,
          "村庄：POI 的位置在 +" + hex(data.villagePoi) + "，游戏代码里用的是" + (list.empty() ? " 没找到" : list));
  }
  if (game) {
    const auto &b = data.blockData;
    const auto &e = data.easy;
    const auto &o = data.soul;
    checkAddresses(*mod, "TechKi.h",
                   {{"blockData.tagLoad", b.tagLoad}, {"blockData.tagWrite", b.tagWrite}, {"blockData.actorLoad", b.actorLoad},
                    {"blockData.actorSave", b.actorSave}, {"input.tick", data.input.tick}, {"easy.isClientSide", e.isClientSide},
                    {"easy.region", e.region}, {"easy.carried", e.carried}, {"easy.sneakInput", e.sneakInput}, {"soul.upfc", o.upfc},
                    {"soul.inputTick", o.inputTick}, {"soul.send", o.send}, {"soul.clientUpdate", o.clientUpdate},
                    {"soul.getMoveInput", o.getMoveInput}, {"soul.hideHud", o.hideHud}, {"soul.hideHand", o.hideHand},
                    {"soul.visTick", o.visTick}, {"soul.sparsePush", o.sparsePush}, {"soul.entityEvent", o.entityEvent},
                    {"soul.writers[0]", o.writers[0]}, {"soul.writers[1]", o.writers[1]}, {"soul.writers[2]", o.writers[2]},
                    {"soul.writers[3]", o.writers[3]}, {"soul.writers[4]", o.writers[4]}, {"soul.writers[5]", o.writers[5]},
                    {"soul.writers[6]", o.writers[6]}, {"soul.writers[7]", o.writers[7]}, {"soul.writers[8]", o.writers[8]}});
  }

  {
    std::vector<std::uintptr_t> all;
    for (const auto &[stage, list] : gHooks) all.insert(all.end(), list.begin(), list.end());
    checkRoom("本体", all);
  }

  std::printf("假人\n");
  const auto running = runningGame();
  const techki::bot::Build *bot = nullptr;
  for (const auto *b : techki::bot::packagedBuilds())
    if (b->version == running) bot = b;
  check(bot != nullptr, "有这个版本的地址");
  if (bot) {
    checkAddresses(*mod, "Bot.h",
                   {{"handle", bot->handle}, {"getServerPlayer", bot->getServerPlayer}, {"onTick", bot->onTick}, {"create", bot->create},
                    {"simDtor", bot->simDtor}, {"setSelectedSlot", bot->setSelectedSlot}, {"getDim", bot->getDim}, {"jump", bot->jump},
                    {"attack", bot->attack}, {"useItemInSlot", bot->useItemInSlot}, {"interact", bot->interact},
                    {"disconnect", bot->disconnect}, {"lookAt", bot->lookAt}, {"playerDtor", bot->playerDtor},
                    {"localMove", bot->localMove}, {"stopMoving", bot->stopMoving}, {"respawn", bot->respawn},
                    {"stopDestroying", bot->stopDestroying}, {"stopInteracting", bot->stopInteracting},
                    {"stopUsingItem", bot->stopUsingItem}, {"dropSelected", bot->dropSelected}});
    checkRoom("假人", {bot->handle, bot->onTick, bot->simDtor, bot->playerDtor});
    check(mod->findVtable("SimulatedPlayer") == gBase + bot->simVt, "SimulatedPlayer 的虚表 " + hex(bot->simVt));
  }

  std::printf("平躺掉落物\n");
  const techki::itemflat::Build *flat = nullptr;
  for (const auto *b : techki::itemflat::packagedBuilds())
    if (b->version == running) flat = b;
  check(flat != nullptr, "有这个版本的地址");
  if (flat) {
    checkAddresses(*mod, "ItemFlat.h", {{"render", flat->render}, {"rotate", flat->rotate}, {"blockGraphics", flat->blockGraphics},
                                        {"shapeIs3D", flat->shapeIs3D}, {"stackHasTag", flat->stackHasTag},
                                        {"stackBlock", flat->stackBlock}, {"stackItem", flat->stackItem}});
    checkRoom("平躺掉落物", {flat->render, flat->rotate});
    const auto word = [&](std::uintptr_t va) { return *reinterpret_cast<const std::uint32_t *>(gBase + va); };
    check(word(flat->sinCalls[0]) == flat->sinInsn && word(flat->sinCalls[1]) == flat->sinInsn2, "要改的两条指令");
  }
  std::printf(gBad ? "有 %d 项不对\n" : "全部对上（没进游戏试过）\n", gBad);
  return std::min(gBad, 99);
}
