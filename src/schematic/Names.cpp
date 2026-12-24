#include "schematic/Names.h"

#include <algorithm>
#include <atomic>
#include <iterator>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <utility>

#include "schematic/ItemKinds.h"

namespace lamium::schematic {

namespace {

// Sorted by id (the generator writes them in order).
constexpr std::pair<std::string_view, std::string_view> kNames[] = {
#include "schematic/ZhNames.inc"
};

std::string_view shortId(std::string_view id) {
  if (id.substr(0, 10) == "minecraft:") id.remove_prefix(10);
  return id;
}

std::string_view inTable(std::string_view id) {
  const auto it = std::lower_bound(std::begin(kNames), std::end(kNames), id,
                                   [](const auto &e, std::string_view k) { return e.first < k; });
  return it != std::end(kNames) && it->first == id ? it->second : std::string_view{};
}

// addNames. Nothing in it is changed or taken out again: zhName hands out views of it.
std::shared_mutex gMoreMutex;
std::map<std::string, std::string, std::less<>> gMore;
std::atomic_bool gMissed{false};

/** The id a key of the game's language files names ("tile.snow_bricks.name", "item.spawn_egg.entity.cow.name"), and how
 *  good that name is for it (a block's own first, 0); empty for other keys. */
std::pair<std::string, int> idOfKey(std::string_view key) {
  const auto cut = [&](std::string_view head, std::string_view tail) -> std::string_view {
    if (key.size() <= head.size() + tail.size() || !key.starts_with(head) || !key.ends_with(tail)) return {};
    const auto id = shortId(key.substr(head.size(), key.size() - head.size() - tail.size()));
    return id.find('.') == std::string_view::npos ? id : std::string_view{}; // "tile.stone.granite.name": old ways to say it
  };
  if (const auto id = cut("tile.", ".name"); !id.empty()) return {std::string(id), 0};
  if (const auto id = cut("item.spawn_egg.entity.", ".name"); !id.empty()) return {std::string(id) + "_spawn_egg", 1};
  if (const auto id = cut("item.", ".name"); !id.empty()) return {std::string(id), 1};
  if (const auto id = cut("item.", ""); !id.empty()) return {std::string(id), 2};
  if (const auto id = cut("entity.", ".name"); !id.empty()) return {std::string(id), 3};
  return {};
}

} // namespace

std::string_view zhName(std::string_view id) {
  id = shortId(idOf(id));
  if (const auto name = inTable(id); !name.empty() || id.empty()) return name;
  std::shared_lock lock(gMoreMutex);
  if (const auto it = gMore.find(id); it != gMore.end()) return it->second;
  gMissed.store(true, std::memory_order_relaxed);
  return {};
}

bool nameMissed() { return gMissed.exchange(false, std::memory_order_relaxed); }

std::size_t addNames(std::string_view lang) {
  std::map<std::string, std::pair<int, std::string_view>, std::less<>> found;
  while (!lang.empty()) {
    const auto end = lang.find('\n');
    auto line = lang.substr(0, end);
    lang.remove_prefix(end == std::string_view::npos ? lang.size() : end + 1);
    if (line.starts_with("\xEF\xBB\xBF")) line.remove_prefix(3);
    if (const auto note = line.find("\t#"); note != std::string_view::npos) line = line.substr(0, note);
    const auto eq = line.find('=');
    if (eq == std::string_view::npos) continue;
    auto name = line.substr(eq + 1);
    while (!name.empty() && std::string_view(" \t\r").find(name.back()) != std::string_view::npos) name.remove_suffix(1);
    if (name.empty()) continue;
    auto [id, rank] = idOfKey(line.substr(0, eq));
    if (id.empty() || !inTable(id).empty()) continue;
    const auto [it, added] = found.try_emplace(std::move(id), rank, name);
    if (!added && rank < it->second.first) it->second = {rank, name};
  }
  std::size_t n = 0;
  std::unique_lock lock(gMoreMutex);
  for (const auto &[id, name] : found) n += gMore.try_emplace(id, name.second).second;
  return n;
}

std::string displayName(std::string_view id, bool chinese) {
  if (auto kind = kindName(id, chinese); !kind.empty()) return kind;
  if (chinese)
    if (auto zh = zhName(id); !zh.empty()) return std::string(zh);
  return std::string(shortId(idOf(id)));
}

} // namespace lamium::schematic
