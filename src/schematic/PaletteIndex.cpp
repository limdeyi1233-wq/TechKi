#include "schematic/PaletteIndex.h"

#include <algorithm>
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
  std::vector<bool> placed; // which of want's states count
  for (const auto &[key, value] : want.states) placed.push_back(isPlacedState(want, key));
  const Entry *best = nullptr;
  int bestMissing = std::numeric_limits<int>::max(), bestVolatile = 0;
  for (const auto &e : it->second) {
    int missing = 0, volatileMiss = 0;
    std::size_t i = 0;
    for (const auto &[key, value] : want.states) {
      const auto f = e.states.find(key);
      if (const bool counts = placed[i++]; f == e.states.end() || f->second != value) (counts ? missing : volatileMiss)++;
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

std::vector<std::uintptr_t> PaletteIndex::replaceable() const {
  std::vector<std::uintptr_t> out;
  for (const auto &[name, entries] : mByName)
    if (isReplaceable(name))
      for (const auto &e : entries)
        if (isReplaceable(name, &e.states)) out.push_back(e.handle);
  return out;
}

std::vector<std::uintptr_t> PaletteIndex::handlesWhere(bool (*keep)(std::string_view name)) const {
  std::vector<std::uintptr_t> out;
  for (const auto &[name, entries] : mByName)
    if (keep(name))
      for (const auto &e : entries) out.push_back(e.handle);
  return out;
}

std::vector<std::uintptr_t> PaletteIndex::handlesWithState(bool (*keep)(std::string_view key)) const {
  std::vector<std::uintptr_t> out;
  for (const auto &[name, entries] : mByName)
    if (!entries.empty() && std::any_of(entries[0].states.begin(), entries[0].states.end(),
                                        [&](const auto &state) { return keep(state.first); }))
      for (const auto &e : entries) out.push_back(e.handle);
  return out;
}

std::vector<std::string> PaletteIndex::allNames() const {
  std::vector<std::string> out;
  out.reserve(mByName.size());
  for (const auto &[name, entries] : mByName) out.push_back(name);
  return out;
}

const std::string &PaletteIndex::nameOf(std::uintptr_t handle) const {
  static const std::string kNone;
  const auto it = mByHandle.find(handle);
  return it == mByHandle.end() ? kNone : it->second.first->first;
}

std::uintptr_t PaletteIndex::anotherState(std::uintptr_t handle) const {
  const auto it = mByHandle.find(handle);
  if (it == mByHandle.end()) return 0;
  const auto &[node, index] = it->second;
  const BlockSpec now{node->first, node->second[index].states};
  std::uintptr_t best = 0;
  int least = std::numeric_limits<int>::max();
  for (const auto &e : node->second) {
    int apart = 0;
    for (const auto &[key, value] : now.states)
      if (const auto f = e.states.find(key); f == e.states.end() || f->second != value) apart += isPlacedState(now, key) ? 100 : 1;
    if (e.handle != handle && apart < least) best = e.handle, least = apart;
    if (least <= 1) break;
  }
  return best;
}

std::optional<BlockSpec> PaletteIndex::specOf(std::uintptr_t handle) const {
  const auto it = mByHandle.find(handle);
  if (it == mByHandle.end()) return std::nullopt;
  const auto &[node, index] = it->second;
  return BlockSpec{node->first, node->second[index].states};
}

} // namespace lamium::schematic
