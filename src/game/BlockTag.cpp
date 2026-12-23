#include "game/BlockTag.h"

#include <cstring>
#include <vector>

namespace lamium::game {

namespace {

constexpr std::size_t kBlockScan = 0x300; // bytes of a Block searched for its serialization tag

// libc++ std::map node: left, right, parent, is_black (padded), then the value (key string, mapped value).
constexpr std::size_t kNodeLeft = 0, kNodeRight = 8, kNodeValue = 32, kMappedAfterKey = 24;

/**
 * Reads a CompoundTag (vptr, std::map) into states; depth 1 only for "states". False unless all of it was read: with a
 * map older than this world some of its entries may not be in it yet, and half a block must not be taken for all of it.
 */
bool readCompound(const ReadableMap &map, std::uintptr_t tag, std::string *name, schematic::StateMap *states,
                  int depth) {
  if (typeNameOf(map, tag) != "11CompoundTag") return false;
  auto root = map.read<std::uintptr_t>(tag + 16); // map: begin node, end node (its left = root), size
  auto size = map.read<std::uint64_t>(tag + 24);
  if (!root || !size || *size > 256) return false;
  std::vector<std::uintptr_t> stack;
  if (*root) stack.push_back(*root);
  std::size_t visited = 0;
  while (!stack.empty() && visited < 300) {
    const auto node = stack.back();
    stack.pop_back();
    visited++;
    auto l = map.read<std::uintptr_t>(node + kNodeLeft), r = map.read<std::uintptr_t>(node + kNodeRight);
    if (!l || !r) return false;
    if (*l) stack.push_back(*l);
    if (*r) stack.push_back(*r);
    auto key = readCxxString(map, node + kNodeValue);
    if (!key) return false;
    const std::uintptr_t value = node + kNodeValue + kMappedAfterKey; // a Tag object inside the variant
    if (!map.readable(value, 16)) return false;
    const std::string type = typeNameOf(map, value);
    if (depth == 0) {
      if (*key == "name" && type == "9StringTag" && name) {
        auto s = readCxxString(map, value + 8);
        if (!s) return false;
        *name = std::move(*s);
      } else if (*key == "states" && type == "11CompoundTag" && states) {
        if (!readCompound(map, value, nullptr, states, 1)) return false;
      }
      continue;
    }
    if (!states) continue;
    if (type == "7ByteTag") {
      if (auto v = map.read<std::uint8_t>(value + 8)) states->emplace(*key, std::int32_t(*v));
    } else if (type == "8ShortTag") {
      if (auto v = map.read<std::int16_t>(value + 8)) states->emplace(*key, std::int32_t(*v));
    } else if (type == "6IntTag") {
      if (auto v = map.read<std::int32_t>(value + 8)) states->emplace(*key, *v);
    } else if (type == "9StringTag") {
      auto v = readCxxString(map, value + 8);
      if (!v) return false;
      states->emplace(*key, std::move(*v));
    }
  }
  return visited == *size;
}

} // namespace

bool BlockTagReader::read(const ReadableMap &map, std::uintptr_t block, BlockInfo &out) {
  if (typeNameOf(map, block) != "5Block") return false;
  if (mOffset == SIZE_MAX) {
    for (std::size_t off = 8; off + 8 <= kBlockScan; off += 8) {
      const auto type = typeNameOf(map, block + off);
      if (type == "5Block") return false; // on into the one behind it
      if (type != "11CompoundTag") continue;
      std::string name;
      // The map may be older than the tag's entries: not on to another block's tag then, but again with a newer map.
      if (!readCompound(map, block + off, &name, nullptr, 0)) return false;
      if (name.find(':') == std::string::npos) continue;
      mOffset = off;
      break;
    }
    if (mOffset == SIZE_MAX) return false;
  }
  out = {};
  return readCompound(map, block + mOffset, &out.name, &out.states, 0) && !out.name.empty();
}

BlockMark BlockTagReader::markOf(std::uintptr_t block) const {
  if (mOffset == SIZE_MAX) return {};
  // CompoundTag: vptr, map {begin node, root, size}; then Block's 64-bit hash of the tag as saved.
  const auto *tag = reinterpret_cast<const std::uint8_t *>(block + mOffset);
  BlockMark m;
  std::memcpy(&m.entries, tag + 8, 8);
  std::memcpy(&m.hash, tag + 32, 8);
  return m;
}

} // namespace lamium::game
