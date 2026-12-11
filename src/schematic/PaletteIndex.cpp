#include "schematic/PaletteIndex.h"

#include <limits>

#include "schematic/Verify.h"

namespace lamium::schematic {

void PaletteIndex::add(std::string name, StateMap states, std::uintptr_t handle) {
  auto it = mByName.try_emplace(std::move(name)).first;
  it->second.push_back({std::move(states), handle});
  mByHandle.try_emplace(handle, &*it, it->second.size() - 1);
  mCount++;
}

std::optional<PaletteIndex::Match> PaletteIndex::find(const BlockSpec &want) const {
  const auto it = mByName.find(want.name);
  if (it == mByName.end() || it->second.empty()) return std::nullopt;
  const Entry *best = nullptr;
  int bestMissing = std::numeric_limits<int>::max(), bestVolatile = 0;
  for (const auto &e : it->second) {
    int missing = 0, volatileMiss = 0;
    for (const auto &[key, value] : want.states) {
      const auto f = e.states.find(key);
      if (f != e.states.end() && f->second == value) continue;
      (isVolatileState(key) ? volatileMiss : missing)++;
    }
    if (missing < bestMissing || (missing == bestMissing && volatileMiss < bestVolatile)) {
      best = &e;
      bestMissing = missing;
      bestVolatile = volatileMiss;
      if (missing == 0 && volatileMiss == 0) break;
    }
  }
  return Match{best->handle, bestMissing == 0};
}

std::vector<std::uintptr_t> PaletteIndex::replaceable() const { return handlesWhere(&isReplaceable); }

std::vector<std::uintptr_t> PaletteIndex::handlesWhere(bool (*keep)(std::string_view name)) const {
  std::vector<std::uintptr_t> out;
  for (const auto &[name, entries] : mByName)
    if (keep(name))
      for (const auto &e : entries) out.push_back(e.handle);
  return out;
}

const std::string &PaletteIndex::nameOf(std::uintptr_t handle) const {
  static const std::string kNone;
  const auto it = mByHandle.find(handle);
  return it == mByHandle.end() ? kNone : it->second.first->first;
}

std::optional<BlockSpec> PaletteIndex::specOf(std::uintptr_t handle) const {
  const auto it = mByHandle.find(handle);
  if (it == mByHandle.end()) return std::nullopt;
  const auto &[node, index] = it->second;
  return BlockSpec{node->first, node->second[index].states};
}

} // namespace lamium::schematic
