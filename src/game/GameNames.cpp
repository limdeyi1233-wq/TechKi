#include "game/GameNames.h"

#include <algorithm>
#include <utility>

namespace lamium::game {

const BlockInfo *BlockCache::get(const ReadableMap &map, std::uintptr_t block) {
  if (!block) return nullptr;
  if (const auto it = mSeen.find(block); it != mSeen.end()) {
    if (it->second.mark == mTags.markOf(block)) return it->second.info;
    mSeen.erase(it); // the block of another world
  }
  BlockInfo info;
  if (!mTags.read(map, block, info)) return nullptr;
  const auto *kept = &*mInfos.insert(std::move(info)).first; // a set's elements stay where they are
  mSeen.emplace(block, Seen{mTags.markOf(block), kept});
  return kept;
}

namespace {

/** "minecraft:stone": a namespace and a name. */
bool isIdentifier(const std::string &s) {
  const auto colon = s.find(':');
  return colon != std::string::npos && colon > 0 && colon + 1 < s.size() && s.find(' ') == std::string::npos;
}

/** The hash the game keeps in front of the text in a HashedString: 64-bit FNV-1a. */
std::uint64_t hashOf(const std::string &s) {
  std::uint64_t h = 0xcbf29ce484222325ull;
  for (const char c : s) h = (h ^ std::uint8_t(c)) * 0x100000001b3ull;
  return h;
}

} // namespace

std::string ItemNames::get(const ReadableMap &map, std::uintptr_t item) {
  if (!item) return {};
  if (const auto it = mSeen.find(item); it != mSeen.end()) {
    if (const auto now = readCxxString(map, item + it->second.at); now && *now == it->second.name) return *now;
    mSeen.erase(it); // the item of another world
  }
  // The name is the first "minecraft:…" in an Item. An add-on's has its own namespace, and the key of its text
  // ("item.their:thing") comes before it; but the name is a HashedString: its hash stands in front of it.
  Seen found;
  for (std::size_t at = 8, end = 0x400; at < end; at += 8) {
    auto s = readCxxString(map, item + at);
    if (!s || !isIdentifier(*s)) continue;
    const bool sure = s->starts_with("minecraft:") || map.read<std::uint64_t>(item + at - 8) == hashOf(*s);
    if (!sure && !found.name.empty()) continue;
    found = {std::move(*s), at};
    if (sure) break;
    end = std::min<std::size_t>(end, at + 0x100); // not on into the object behind this one
  }
  if (!found.name.empty()) mSeen.emplace(item, found);
  return found.name;
}

} // namespace lamium::game
