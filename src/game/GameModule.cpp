#include "game/GameModule.h"

#include "game/KnownVtables.h"

#include <algorithm>
#include <cstring>
#include <link.h>

namespace lamium::game {

namespace {

struct FindCtx {
  std::string_view name;
  std::uintptr_t base = 0;
  std::vector<Segment> segs;
  bool found = false;
};

bool endsWith(std::string_view s, std::string_view suffix) {
  return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

} // namespace

std::optional<GameModule> GameModule::find(std::string_view libName) {
  FindCtx ctx;
  ctx.name = libName;
  dl_iterate_phdr(
      [](dl_phdr_info *info, size_t, void *data) -> int {
        auto &c = *static_cast<FindCtx *>(data);
        if (!info->dlpi_name || !endsWith(info->dlpi_name, c.name)) return 0;
        c.base = info->dlpi_addr;
        for (int i = 0; i < info->dlpi_phnum; i++) {
          const auto &ph = info->dlpi_phdr[i];
          if (ph.p_type != PT_LOAD) continue;
          c.segs.push_back({info->dlpi_addr + ph.p_vaddr, ph.p_memsz, (ph.p_flags & PF_X) != 0, (ph.p_flags & PF_W) != 0});
        }
        c.found = true;
        return 1;
      },
      &ctx);
  if (!ctx.found) return std::nullopt;
  GameModule m;
  m.mBase = ctx.base;
  m.mSegments = std::move(ctx.segs);
  return m;
}

bool GameModule::contains(std::uintptr_t addr) const {
  for (const auto &s : mSegments)
    if (addr >= s.start && addr < s.start + s.size) return true;
  return false;
}

bool GameModule::isCode(std::uintptr_t addr) const {
  for (const auto &s : mSegments)
    if (s.exec && addr >= s.start && addr < s.start + s.size) return true;
  return false;
}

std::vector<std::uintptr_t> GameModule::findStrings(std::string_view bytes) const {
  // RTTI names live in the read-only segments (.rodata). Whole matches only, NUL included.
  std::vector<std::uintptr_t> out;
  for (const auto &s : mSegments) {
    if (s.write) continue;
    const char *p = reinterpret_cast<const char *>(s.start);
    const char *end = p + s.size;
    while (p < end) {
      p = static_cast<const char *>(memmem(p, std::size_t(end - p), bytes.data(), bytes.size()));
      if (!p) break;
      out.push_back(reinterpret_cast<std::uintptr_t>(p));
      p += bytes.size();
    }
  }
  return out;
}

std::vector<std::uintptr_t> GameModule::findPointers(std::uintptr_t value) const {
  std::vector<std::uintptr_t> out;
  for (const auto &s : mSegments) {
    if (!s.write) continue; // .data.rel.ro and .data: relocated pointers
    const auto *p = reinterpret_cast<const std::uintptr_t *>(s.start);
    const std::size_t n = s.size / sizeof(std::uintptr_t);
    for (std::size_t i = 0; i < n; i++)
      if (p[i] == value) out.push_back(reinterpret_cast<std::uintptr_t>(p + i));
  }
  return out;
}

std::uintptr_t GameModule::findVtable(std::string_view className) const {
  const auto all = findVtables(className);
  return all.empty() ? 0 : all.front();
}

std::vector<std::uintptr_t> GameModule::findVtables(std::string_view className) const {
  // A build without RTTI names (1.26.71): the table of known ones (the name scan would find nothing).
  if (const auto vt = knownVtable(className); vt && isCode(*reinterpret_cast<const std::uintptr_t *>(vt))) return {vt};
  return findVtablesByRtti(className);
}

std::vector<std::uintptr_t> GameModule::findVtablesByRtti(std::string_view className) const {
  std::vector<std::uintptr_t> out;
  // Itanium mangled RTTI name: "<len><name>\0". Usually it starts a string, but the linker may share it with the
  // tail of another one ("…\x01" + "9Container\0" in 1.26.52): every place it occurs, kept if a typeinfo points there.
  std::string mangled = std::to_string(className.size()) + std::string(className);
  mangled.push_back('\0');
  for (const std::uintptr_t name : findStrings(mangled))
    for (std::uintptr_t nameSlot : findPointers(name)) {
      const std::uintptr_t typeinfo = nameSlot - sizeof(void *); // {vptr, name, ...}
      for (std::uintptr_t tiSlot : findPointers(typeinfo)) {
        // Vtable: {offset_to_top, typeinfo, functions...}; the primary one has offset_to_top == 0.
        const auto offsetToTop = *reinterpret_cast<const std::intptr_t *>(tiSlot - sizeof(void *));
        if (offsetToTop != 0) continue;
        const std::uintptr_t first = tiSlot + sizeof(void *);
        if (isCode(*reinterpret_cast<const std::uintptr_t *>(first))) out.push_back(first);
      }
    }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

} // namespace lamium::game
