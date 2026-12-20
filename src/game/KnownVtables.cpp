#include "game/KnownVtables.h"

#include <atomic>
#include <string>

#include "game/GameModule.h"

namespace lamium::game {

namespace {

#include "game/KnownVtablesData.inc"

} // namespace

/** 游戏库的装载偏移（没加载是 0）。 */
std::uintptr_t gameLoadBias() {
  static std::atomic<std::uintptr_t> cached{0};
  if (const auto b = cached.load(std::memory_order_relaxed)) return b;
  const auto mod = GameModule::find();
  if (!mod) return 0;
  cached.store(mod->base(), std::memory_order_relaxed);
  return mod->base();
}

std::span<const KnownVtable> knownVtables(GameBuild b) {
  switch (b) {
  case GameBuild::V1_26_71: return kVtables12671;
  default: return {};
  }
}

std::uintptr_t knownVtable(std::string_view className) {
  if (knownVtables(gameBuild()).empty()) return 0;
  return knownVtableMangled(std::to_string(className.size()) + std::string(className));
}

std::uintptr_t knownVtableMangled(std::string_view mangled) {
  const auto list = knownVtables(gameBuild());
  for (const auto &v : list)
    if (v.mangled == mangled && v.va) {
      const auto bias = gameLoadBias();
      return bias ? bias + v.va : 0;
    }
  return 0;
}

std::string_view knownTypeName(std::uintptr_t vptr) {
  const auto list = knownVtables(gameBuild());
  if (list.empty()) return {};
  const auto bias = gameLoadBias();
  if (!bias || vptr < bias) return {};
  for (const auto &v : list)
    if (v.va && bias + v.va == vptr) return v.mangled;
  return {};
}

} // namespace lamium::game
