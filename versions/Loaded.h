#pragma once
// 假人、平躺掉落物用：进程里已加载的 libminecraftpe.so 从哪开始、build-id 是什么（只看程序头，不碰别的内存）。
// TechKi 本体用 src/game/LibFile.h。

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

#include <link.h>

namespace techki {

struct LoadedGame {
  std::uintptr_t bias = 0;   // 装载偏移：文件 VA + 它 = 运行地址；没加载是 0
  std::uintptr_t noteVa = 0; // GNU build-id 那条 note 的文件 VA
  std::string buildId;       // 十六进制；没有是空的

  /** 就是这个 build-id、note 在这个位置的那一版。 */
  [[nodiscard]] bool is(std::string_view id, std::uintptr_t note) const {
    return bias && noteVa == note && !buildId.empty() && buildId == id;
  }
};

inline LoadedGame loadedGame() {
  LoadedGame out;
  dl_iterate_phdr(
      [](dl_phdr_info *info, std::size_t, void *data) -> int {
        constexpr std::string_view kLib = "libminecraftpe.so";
        const std::string_view name = info->dlpi_name ? info->dlpi_name : "";
        if (name.size() < kLib.size() || name.substr(name.size() - kLib.size()) != kLib) return 0;
        auto &o = *static_cast<LoadedGame *>(data);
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
            const std::size_t size = 12 + ((namesz + 3) & ~std::size_t(3)) + ((descsz + 3) & ~std::size_t(3));
            if (size > std::size_t(end - p)) break;
            if (type == 3 && namesz == 4 && descsz == 20 && std::memcmp(p + 12, "GNU", 4) == 0) {
              o.noteVa = reinterpret_cast<std::uintptr_t>(p) - info->dlpi_addr;
              o.buildId.clear();
              for (std::size_t k = 0; k < descsz; ++k) {
                constexpr char kHex[] = "0123456789abcdef";
                o.buildId += kHex[p[16 + k] >> 4];
                o.buildId += kHex[p[16 + k] & 15];
              }
            }
            p += size;
          }
        }
        return 1;
      },
      &out);
  return out;
}

} // namespace techki
