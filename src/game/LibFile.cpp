#include "game/LibFile.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <elf.h>
#include <fstream>
#include <link.h>
#include <system_error>
#include <vector>

#ifndef NT_GNU_BUILD_ID
#define NT_GNU_BUILD_ID 3
#endif

namespace lamium::game {

namespace {

bool endsWith(std::string_view s, std::string_view suffix) {
  return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

std::optional<std::uint64_t> hexAt(std::string_view &s) {
  std::uint64_t v = 0;
  std::size_t i = 0;
  for (; i < s.size(); i++) {
    const char c = s[i];
    const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    if (d < 0) break;
    v = v * 16 + std::uint64_t(d);
  }
  if (i == 0) return std::nullopt;
  s.remove_prefix(i);
  return v;
}

void skipSpaces(std::string_view &s) {
  while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
}

std::string_view word(std::string_view &s) {
  skipSpaces(s);
  const auto n = std::min(s.find(' '), s.size());
  const auto w = s.substr(0, n);
  s.remove_prefix(n);
  return w;
}

struct FindCtx {
  std::string_view name;
  bool found = false;
  std::uintptr_t anchor = 0;    // 第一个 PT_LOAD 在内存里的开头
  std::uint64_t anchorOff = 0;  // 它在 .so 文件里的位置（一般是 0）
  std::uintptr_t header = 0;    // ELF 头在内存里（第一个段从文件开头起时）
  std::string buildId;
};

/** 段里的注释（PT_NOTE）：找 GNU build-id。 */
std::string buildIdIn(const unsigned char *p, std::size_t n) {
  std::size_t i = 0;
  while (i + 12 <= n) {
    std::uint32_t namesz, descsz, type;
    std::memcpy(&namesz, p + i, 4);
    std::memcpy(&descsz, p + i + 4, 4);
    std::memcpy(&type, p + i + 8, 4);
    const std::size_t name = i + 12, desc = name + ((namesz + 3) & ~3u), next = desc + ((descsz + 3) & ~3u);
    if (next > n) break;
    if (type == NT_GNU_BUILD_ID && namesz == 4 && std::memcmp(p + name, "GNU", 4) == 0) {
      std::string hex;
      char b[3];
      for (std::uint32_t k = 0; k < descsz; k++) {
        std::snprintf(b, sizeof(b), "%02x", p[desc + k]);
        hex += b;
      }
      return hex;
    }
    i = next;
  }
  return {};
}

} // namespace

std::optional<MapsEntry> parseMapsLine(std::string_view line) {
  while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.remove_suffix(1);
  MapsEntry e;
  const auto start = hexAt(line);
  if (!start || line.empty() || line.front() != '-') return std::nullopt;
  line.remove_prefix(1);
  const auto end = hexAt(line);
  if (!end) return std::nullopt;
  if (word(line).size() < 4) return std::nullopt; // perms
  auto off = word(line);
  const auto offset = hexAt(off);
  if (!offset || !off.empty()) return std::nullopt;
  if (word(line).empty() || word(line).empty()) return std::nullopt; // dev, inode
  skipSpaces(line);
  e.start = std::uintptr_t(*start);
  e.end = std::uintptr_t(*end);
  e.offset = *offset;
  e.path = std::string(line);
  return e;
}

std::optional<std::uint64_t> elfSize(std::istream &in, std::uint64_t offset) {
  Elf64_Ehdr eh{};
  in.clear();
  in.seekg(std::streamoff(offset));
  if (!in.read(reinterpret_cast<char *>(&eh), sizeof(eh))) return std::nullopt;
  if (std::memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0 || eh.e_ident[EI_CLASS] != ELFCLASS64 ||
      eh.e_ident[EI_DATA] != ELFDATA2LSB || eh.e_phentsize != sizeof(Elf64_Phdr) || eh.e_phnum > 512)
    return std::nullopt;
  std::uint64_t size = std::uint64_t(eh.e_shoff) + std::uint64_t(eh.e_shnum) * eh.e_shentsize;
  size = std::max<std::uint64_t>(size, eh.e_phoff + std::uint64_t(eh.e_phnum) * sizeof(Elf64_Phdr));
  std::vector<Elf64_Phdr> ph(eh.e_phnum);
  in.seekg(std::streamoff(offset + eh.e_phoff));
  if (!ph.empty() && !in.read(reinterpret_cast<char *>(ph.data()), std::streamsize(ph.size() * sizeof(Elf64_Phdr))))
    return std::nullopt;
  for (const auto &p : ph) size = std::max<std::uint64_t>(size, p.p_offset + p.p_filesz);
  return size;
}

std::optional<LoadedLib> findLoadedLib(std::string_view name, std::string &why) {
  FindCtx ctx;
  ctx.name = name;
  dl_iterate_phdr(
      [](dl_phdr_info *info, size_t, void *data) -> int {
        auto &c = *static_cast<FindCtx *>(data);
        if (!info->dlpi_name || !endsWith(info->dlpi_name, c.name)) return 0;
        const ElfW(Phdr) *first = nullptr;
        for (int i = 0; i < info->dlpi_phnum; i++) {
          const auto &ph = info->dlpi_phdr[i];
          if (ph.p_type == PT_LOAD && (!first || ph.p_vaddr < first->p_vaddr)) first = &ph;
          if (ph.p_type == PT_NOTE && c.buildId.empty())
            c.buildId = buildIdIn(reinterpret_cast<const unsigned char *>(info->dlpi_addr + ph.p_vaddr), ph.p_memsz);
        }
        if (!first) return 0;
        c.anchor = info->dlpi_addr + first->p_vaddr;
        c.anchorOff = first->p_offset;
        c.header = first->p_offset == 0 ? c.anchor : 0;
        c.found = true;
        return 1;
      },
      &ctx);
  if (!ctx.found) {
    why = "进程里没有 " + std::string(name);
    return std::nullopt;
  }
  // 它从哪个文件、哪个位置映射进来的
  std::ifstream maps("/proc/self/maps");
  std::optional<MapsEntry> hit;
  for (std::string line; std::getline(maps, line);)
    if (auto e = parseMapsLine(line); e && e->start <= ctx.anchor && ctx.anchor < e->end) {
      hit = std::move(e);
      break;
    }
  if (!hit) {
    why = "内存映射表里找不到它";
    return std::nullopt;
  }
  LoadedLib lib;
  lib.buildId = ctx.buildId;
  lib.path = hit->path;
  if (endsWith(lib.path, " (deleted)")) lib.path.resize(lib.path.size() - 10);
  const std::uint64_t anchorInFile = hit->offset + (ctx.anchor - hit->start);
  if (anchorInFile < ctx.anchorOff) {
    why = "映射的位置不对";
    return std::nullopt;
  }
  lib.offset = anchorInFile - ctx.anchorOff;
  // 读得到的那个：原路径，或者 /proc/self/map_files（文件被删了、换了名字时）
  char mapFile[96];
  std::snprintf(mapFile, sizeof(mapFile), "/proc/self/map_files/%lx-%lx", static_cast<unsigned long>(hit->start),
                static_cast<unsigned long>(hit->end));
  for (const std::string &candidate : {lib.path, std::string(mapFile)}) {
    if (candidate.empty() || candidate.front() != '/') continue;
    std::ifstream in(candidate, std::ios::binary);
    if (!in) continue;
    const auto size = elfSize(in, lib.offset);
    if (!size) continue;
    // 和内存里的 ELF 头比一下，确认是同一个文件、同一个位置
    if (ctx.header) {
      unsigned char head[64];
      in.clear();
      in.seekg(std::streamoff(lib.offset));
      if (!in.read(reinterpret_cast<char *>(head), sizeof(head)) ||
          std::memcmp(head, reinterpret_cast<const void *>(ctx.header), sizeof(head)) != 0)
        continue;
    }
    lib.openPath = candidate;
    lib.size = *size;
    return lib;
  }
  why = "读不了 " + (lib.path.empty() ? std::string("（不是从文件加载的）") : lib.path);
  return std::nullopt;
}

std::string loadedBuildId(std::string_view name) {
  FindCtx ctx;
  ctx.name = name;
  dl_iterate_phdr(
      [](dl_phdr_info *info, size_t, void *data) -> int {
        auto &c = *static_cast<FindCtx *>(data);
        if (!info->dlpi_name || !endsWith(info->dlpi_name, c.name)) return 0;
        for (int i = 0; i < info->dlpi_phnum && c.buildId.empty(); i++) {
          const auto &ph = info->dlpi_phdr[i];
          if (ph.p_type == PT_NOTE)
            c.buildId = buildIdIn(reinterpret_cast<const unsigned char *>(info->dlpi_addr + ph.p_vaddr), ph.p_memsz);
        }
        c.found = true;
        return 1;
      },
      &ctx);
  return ctx.buildId;
}

namespace {
struct KnownBuild {
  std::string_view id;
  GameBuild build;
  std::string_view name;
};
constexpr KnownBuild kBuilds[] = {
    {"a1d9a1bc8bbbef3a96cb9f28fb050ebc2e137433", GameBuild::V1_21_130, "1.21.130"},
    {"f63cd9d5270c274bb9422f050a3677ccdeb8b8b5", GameBuild::V1_26_21, "1.26.21"},
    {"2e318db12824cadb2618754ab7c82fa96fb30659", GameBuild::V1_26_33, "1.26.33"},
    {"868e275cb295e9a275bb29d2258edc2f7dc48761", GameBuild::V1_26_45, "1.26.45"},
    {"56de9eed077631e03a31f4f58eb2f0e00071d335", GameBuild::V1_26_52, "1.26.52"},
    {"e96ddd68541814923c35460f8b99f27a66c51232", GameBuild::V1_26_66, "1.26.66"},
    {"fe42af0577971740c92ff18cd32978ef4287d824", GameBuild::V1_26_71, "1.26.71"},
};
} // namespace

GameBuild buildFromId(std::string_view id) {
  const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; };
  for (const auto &b : kBuilds)
    if (b.id.size() == id.size() && std::equal(id.begin(), id.end(), b.id.begin(), [&](char x, char y) { return lower(x) == y; }))
      return b.build;
  return GameBuild::Unknown;
}

GameBuild gameBuild() {
  static std::atomic<int> cached{-1};
  if (const int c = cached.load(std::memory_order_relaxed); c >= 0) return GameBuild(c);
  const auto id = loadedBuildId("libminecraftpe.so");
  if (id.empty()) return GameBuild::Unknown; // 还没加载：下次再看
  const auto b = buildFromId(id);
  cached.store(int(b), std::memory_order_relaxed);
  return b;
}

std::string_view gameBuildName(GameBuild b) {
  for (const auto &k : kBuilds)
    if (k.build == b) return k.name;
  return "未知版本";
}

bool copyLoadedLib(const LoadedLib &lib, const std::filesystem::path &to, std::string &why) {
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::create_directories(to.parent_path(), ec);
  std::ifstream in(lib.openPath, std::ios::binary);
  if (!in) {
    why = "打不开 " + lib.openPath;
    return false;
  }
  in.seekg(std::streamoff(lib.offset));
  auto part = to;
  part += ".part";
  {
    std::ofstream out(part, std::ios::binary | std::ios::trunc);
    if (!out) {
      why = "写不了 " + part.string();
      return false;
    }
    std::vector<char> buf(std::size_t(4) << 20);
    for (std::uint64_t left = lib.size; left > 0;) {
      const auto n = std::size_t(std::min<std::uint64_t>(left, buf.size()));
      if (!in.read(buf.data(), std::streamsize(n))) {
        why = "读到一半读不下去了";
        out.close();
        fs::remove(part, ec);
        return false;
      }
      if (!out.write(buf.data(), std::streamsize(n))) {
        why = "写到一半写不下去了（空间不够？）";
        out.close();
        fs::remove(part, ec);
        return false;
      }
      left -= n;
    }
    out.close();
    if (!out) {
      why = "写不完（空间不够？）";
      fs::remove(part, ec);
      return false;
    }
  }
  fs::rename(part, to, ec);
  if (ec) {
    why = "改名失败：" + ec.message();
    fs::remove(part, ec);
    return false;
  }
  return true;
}

} // namespace lamium::game
