#include "schematic/BedrockWorld.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

#include "assets/Image.h"
#include "assets/Zip.h"
#include "nbt/Nbt.h"
#include "schematic/BlockEntities.h"

namespace lamium::schematic {

namespace {

using Bytes = std::span<const std::uint8_t>;

constexpr std::uint64_t kMaxBlock = 64u << 20;    // one table block, unpacked
constexpr std::uint64_t kMaxFile = 512u << 20;    // one file of the database
constexpr std::uint8_t kSubChunkTag = 0x2f;       // key: x, z, '/', y
constexpr std::uint8_t kBlockEntityTag = 0x31;    // key: x, z, '1'

template <typename T> T le(const std::uint8_t *p) {
  T v;
  std::memcpy(&v, p, sizeof(T)); // Android and the hosts are little-endian, like the files
  return v;
}

std::uint64_t varint(Bytes d, std::size_t &p) {
  std::uint64_t v = 0;
  for (int shift = 0; shift < 64; shift += 7) {
    if (p >= d.size()) break;
    const std::uint8_t b = d[p++];
    v |= std::uint64_t(b & 0x7f) << shift;
    if (!(b & 0x80)) return v;
  }
  throw LoadError("世界数据损坏（LevelDB 数字）");
}

struct Entry {
  std::uint64_t seq = 0;
  bool live = false;
  std::string value;
};
using Entries = std::unordered_map<std::string, Entry>;

void put(Entries &out, std::string_view key, std::uint64_t seq, bool live, std::string_view value) {
  auto [it, fresh] = out.try_emplace(std::string(key));
  if (!fresh && it->second.seq >= seq) return; // an older write of the key
  it->second.seq = seq;
  it->second.live = live;
  it->second.value.assign(live ? value : std::string_view());
}

/** A table block (data or index), unpacked: no compression, zlib (2) or raw deflate (4, what Bedrock writes). */
std::vector<std::uint8_t> readBlock(Bytes file, std::uint64_t off, std::uint64_t size) {
  if (off > file.size() || size + 5 > file.size() - off) throw LoadError("世界数据损坏（LevelDB 块越界）");
  const auto raw = file.subspan(std::size_t(off), std::size_t(size));
  switch (file[std::size_t(off + size)]) {
  case 0:
    return {raw.begin(), raw.end()};
  case 2:
    if (raw.size() > 2)
      if (auto r = assets::inflateRawAny(raw.subspan(2), kMaxBlock)) return std::move(*r);
    break;
  case 4:
    if (auto r = assets::inflateRawAny(raw, kMaxBlock)) return std::move(*r);
    break;
  default:
    throw LoadError("世界数据用了不支持的压缩方式 " + std::to_string(file[std::size_t(off + size)]));
  }
  throw LoadError("世界数据解压失败");
}

/** The key/value pairs of a block (keys share prefixes with the one before). */
template <typename F> void eachEntry(Bytes block, F &&f) {
  if (block.size() < 4) throw LoadError("世界数据损坏（LevelDB 块太短）");
  const std::uint64_t restarts = le<std::uint32_t>(block.data() + block.size() - 4);
  if (restarts * 4 + 4 > block.size()) throw LoadError("世界数据损坏（LevelDB 重启点）");
  const std::size_t end = block.size() - 4 - std::size_t(restarts) * 4;
  std::size_t p = 0;
  std::string key;
  while (p < end) {
    const auto shared = varint(block, p), unshared = varint(block, p), valueLen = varint(block, p);
    if (shared > key.size() || p > end || unshared > end - p || valueLen > end - p - unshared)
      throw LoadError("世界数据损坏（LevelDB 条目）");
    key.resize(std::size_t(shared));
    key.append(reinterpret_cast<const char *>(block.data() + p), std::size_t(unshared));
    p += std::size_t(unshared);
    f(std::string_view(key), std::string_view(reinterpret_cast<const char *>(block.data() + p), std::size_t(valueLen)));
    p += std::size_t(valueLen);
  }
}

void readTable(Bytes file, Entries &out, const std::function<bool(std::string_view)> &want) {
  if (file.size() < 48) throw LoadError("世界数据损坏（LevelDB 表太短）");
  const auto footer = file.subspan(file.size() - 48);
  if (le<std::uint64_t>(footer.data() + 40) != 0xdb4775248b80fb57ull) throw LoadError("世界数据损坏（不是 LevelDB 表）");
  std::size_t p = 0;
  varint(footer, p), varint(footer, p); // the meta index (filters): not needed
  const auto indexOff = varint(footer, p), indexSize = varint(footer, p);
  const auto index = readBlock(file, indexOff, indexSize);
  eachEntry(index, [&](std::string_view, std::string_view handle) {
    const Bytes h(reinterpret_cast<const std::uint8_t *>(handle.data()), handle.size());
    std::size_t q = 0;
    const auto off = varint(h, q), size = varint(h, q);
    const auto block = readBlock(file, off, size);
    eachEntry(block, [&](std::string_view key, std::string_view value) {
      if (key.size() < 8) return;
      const auto tag = le<std::uint64_t>(reinterpret_cast<const std::uint8_t *>(key.data() + key.size() - 8));
      const auto user = key.substr(0, key.size() - 8);
      if (want(user)) put(out, user, tag >> 8, (tag & 0xff) == 1, value);
    });
  });
}

/** A write batch of the log: sequence, count, then (1, key, value) or (0, key) for a deletion. */
void applyBatch(Bytes b, Entries &out, const std::function<bool(std::string_view)> &want) {
  if (b.size() < 12) return;
  std::uint64_t seq = le<std::uint64_t>(b.data());
  const auto count = le<std::uint32_t>(b.data() + 8);
  std::size_t p = 12;
  auto slice = [&](std::string_view &s) {
    const auto n = varint(b, p);
    if (n > b.size() - p) return false;
    s = std::string_view(reinterpret_cast<const char *>(b.data() + p), std::size_t(n));
    p += std::size_t(n);
    return true;
  };
  for (std::uint32_t i = 0; i < count && p < b.size(); i++, seq++) {
    const std::uint8_t type = b[p++];
    std::string_view key, value;
    if (type > 1 || !slice(key) || (type == 1 && !slice(value))) return;
    if (want(key)) put(out, key, seq, type == 1, value);
  }
}

void readLog(Bytes file, Entries &out, const std::function<bool(std::string_view)> &want) {
  constexpr std::size_t kBlock = 32768;
  std::vector<std::uint8_t> record;
  std::size_t p = 0;
  while (p + 7 <= file.size()) {
    const std::size_t left = kBlock - p % kBlock;
    if (left < 7) { // the block's trailer
      p += left;
      continue;
    }
    const std::size_t len = le<std::uint16_t>(file.data() + p + 4);
    const std::uint8_t type = file[p + 6];
    if (type == 0 || 7 + len > left) { // padding, or a preallocated (zero) rest of the block
      p += left;
      continue;
    }
    if (p + 7 + len > file.size()) break; // cut off at the end
    const auto data = file.subspan(p + 7, len);
    p += 7 + len;
    switch (type) {
    case 1: // full
      applyBatch(data, out, want);
      record.clear();
      break;
    case 2: // first
      record.assign(data.begin(), data.end());
      break;
    case 3: // middle
      record.insert(record.end(), data.begin(), data.end());
      break;
    case 4: // last
      record.insert(record.end(), data.begin(), data.end());
      applyBatch(record, out, want);
      record.clear();
      break;
    default:
      break;
    }
  }
}

// ---- Sub-chunks -------------------------------------------------------------------------------------------

struct Layer {
  std::vector<BlockSpec> palette;
  std::array<std::uint16_t, 4096> index{}; // by (x << 8) | (z << 4) | y
};

BlockSpec readBlockSpec(const nbt::Compound &c) {
  BlockSpec b;
  if (const auto *n = c.find("name"); n && n->asString()) b.name = *n->asString();
  if (b.name.find(':') == std::string::npos) b.name = "minecraft:" + b.name;
  if (const auto *st = c.find("states"); st && st->asCompound())
    for (const auto &[key, tag] : st->asCompound()->entries) {
      if (const auto *s = tag->asString()) b.states.emplace(key, *s);
      else b.states.emplace(key, std::int32_t(tag->asInt()));
    }
  if (const auto *v = c.find("version")) b.version = std::int32_t(v->asInt());
  return b;
}

/** The block layers of a sub-chunk (versions 1, 8 and 9: palettes); older formats come back empty. */
std::vector<Layer> decodeSubChunk(std::string_view value) {
  const Bytes d(reinterpret_cast<const std::uint8_t *>(value.data()), value.size());
  std::vector<Layer> layers;
  if (d.empty()) return layers;
  std::size_t p = 1, count = 1;
  if (d[0] == 8 || d[0] == 9) {
    if (d.size() < 2) return layers;
    count = d[1];
    p = d[0] == 9 ? 3 : 2; // version 9 also says its height
  } else if (d[0] != 1) {
    return layers;
  }
  for (std::size_t l = 0; l < count && l < 2 && p < d.size(); l++) {
    const int bits = d[p++] >> 1;
    Layer layer;
    std::size_t paletteSize = 1;
    if (bits != 0) {
      if (bits > 16 || (bits > 6 && bits != 8 && bits != 16)) return layers;
      const int perWord = 32 / bits;
      const std::size_t words = (4096 + std::size_t(perWord) - 1) / std::size_t(perWord);
      if (p + words * 4 + 4 > d.size()) return layers;
      const std::uint32_t mask = (1u << bits) - 1;
      for (std::size_t i = 0; i < 4096; i++) {
        const auto word = le<std::uint32_t>(d.data() + p + i / std::size_t(perWord) * 4);
        layer.index[i] = std::uint16_t((word >> (i % std::size_t(perWord) * std::size_t(bits))) & mask);
      }
      p += words * 4;
      paletteSize = le<std::uint32_t>(d.data() + p);
      p += 4;
    } else if (p + 4 <= d.size() && d[p] != 0x0a) { // one block: its palette size may be written (always 1)
      paletteSize = le<std::uint32_t>(d.data() + p);
      p += 4;
    }
    if (paletteSize == 0 || paletteSize > 4096) return layers;
    for (std::size_t i = 0; i < paletteSize; i++) {
      if (p >= d.size()) return layers;
      std::size_t used = 0;
      const auto root = nbt::parse(d.subspan(p), nbt::Endian::Little, used);
      p += used;
      layer.palette.push_back(root.tag && root.tag->asCompound() ? readBlockSpec(*root.tag->asCompound())
                                                                 : BlockSpec{"minecraft:air", {}, 0, -1});
    }
    for (auto &i : layer.index)
      if (i >= layer.palette.size()) i = 0;
    layers.push_back(std::move(layer));
  }
  return layers;
}

std::string_view shortOf(std::string_view name) {
  return name.starts_with("minecraft:") ? name.substr(10) : name;
}

/** Natural ground, plants and the invisible blocks maps put around things: not what was built. */
bool isGround(std::string_view name) {
  static const std::unordered_set<std::string_view> kGround = {
      "air", "bedrock", "dirt", "grass_block", "grass", "coarse_dirt", "podzol", "mycelium", "dirt_with_roots",
      "rooted_dirt", "mud", "clay", "sand", "red_sand", "gravel", "sandstone", "red_sandstone", "stone", "granite",
      "diorite", "andesite", "deepslate", "tuff", "calcite", "dripstone_block", "pointed_dripstone", "smooth_basalt",
      "water", "flowing_water", "lava", "flowing_lava", "ice", "packed_ice", "blue_ice", "snow", "snow_layer",
      "powder_snow", "short_grass", "tall_grass", "tallgrass", "fern", "large_fern", "double_plant", "dandelion",
      "yellow_flower", "poppy", "red_flower", "seagrass", "kelp", "sugar_cane", "reeds", "cactus", "vine",
      "deadbush", "dead_bush", "moss_block", "moss_carpet", "glow_lichen", "hanging_roots", "azalea",
      "flowering_azalea", "big_dripleaf", "small_dripleaf_block", "cave_vines", "cave_vines_body_with_berries",
      "cave_vines_head_with_berries", "amethyst_block", "budding_amethyst", "obsidian", "magma", "bubble_column",
      "netherrack", "end_stone", "structure_void", "barrier", "border_block", "allow", "deny", "invisible_bedrock",
      "light_block", "brown_mushroom", "red_mushroom", "pumpkin", "melon_block", "sweet_berry_bush", "bee_nest",
      "lily_pad", "waterlily", "sea_pickle", "pink_petals", "leaf_litter", "bush", "firefly_bush",
      "short_dry_grass", "tall_dry_grass", "cactus_flower", "wildflowers"};
  const auto n = shortOf(name);
  if (kGround.count(n)) return true;
  for (std::string_view end : {"_ore", "_leaves", "_log", "_coral", "_coral_block", "_coral_fan", "_tulip",
                               "_sapling", "_mushroom_block"})
    if (n.ends_with(end)) return true;
  return n.starts_with("light_block") || n.starts_with("infested_");
}

struct ChunkKey {
  std::int32_t x, z;
};

ChunkKey chunkOf(std::string_view key) {
  return {le<std::int32_t>(reinterpret_cast<const std::uint8_t *>(key.data())),
          le<std::int32_t>(reinterpret_cast<const std::uint8_t *>(key.data() + 4))};
}

std::uint64_t packChunk(std::int32_t x, std::int32_t z) {
  return std::uint64_t(std::uint32_t(x)) << 32 | std::uint32_t(z);
}

struct Box {
  int x0 = INT32_MAX, y0 = INT32_MAX, z0 = INT32_MAX, x1 = INT32_MIN, y1 = INT32_MIN, z1 = INT32_MIN;
  std::int64_t count = 0;
  void add(int x, int y, int z) {
    x0 = std::min(x0, x), y0 = std::min(y0, y), z0 = std::min(z0, z);
    x1 = std::max(x1, x), y1 = std::max(y1, y), z1 = std::max(z1, z);
    count++;
  }
  void add(const Box &b) {
    x0 = std::min(x0, b.x0), y0 = std::min(y0, b.y0), z0 = std::min(z0, b.z0);
    x1 = std::max(x1, b.x1), y1 = std::max(y1, b.y1), z1 = std::max(z1, b.z1);
    count += b.count;
  }
};

std::string stateKey(const BlockSpec &b) {
  std::string k = b.name;
  for (const auto &[name, value] : b.states) {
    k += '|';
    k += name;
    k += '=';
    if (const auto *s = std::get_if<std::string>(&value)) k += *s;
    else k += std::to_string(std::get<std::int32_t>(value));
  }
  return k;
}

} // namespace

std::map<std::string, std::string> readLevelDb(const std::map<std::string, std::vector<std::uint8_t>> &files,
                                               const std::function<bool(std::string_view)> &want) {
  Entries entries;
  for (const auto &[name, data] : files) {
    if (name.ends_with(".ldb") || name.ends_with(".sst")) readTable(data, entries, want);
    else if (name.ends_with(".log")) readLog(data, entries, want);
  }
  std::map<std::string, std::string> out;
  for (auto &[key, e] : entries)
    if (e.live) out.emplace(key, std::move(e.value));
  return out;
}

bool isBuildKey(std::string_view key) {
  return (key.size() == 10 && std::uint8_t(key[8]) == kSubChunkTag) ||
         (key.size() == 9 && std::uint8_t(key[8]) == kBlockEntityTag);
}

McStructure structureFromWorld(const std::map<std::string, std::string> &db) {
  // Where the built blocks are, by chunk.
  std::unordered_map<std::uint64_t, Box> chunks;
  std::size_t subChunks = 0;
  for (const auto &[key, value] : db) {
    if (key.size() != 10 || std::uint8_t(key[8]) != kSubChunkTag) continue;
    const auto c = chunkOf(key);
    const int sy = std::int8_t(key[9]);
    const auto layers = decodeSubChunk(value);
    if (layers.empty()) continue;
    subChunks++;
    const auto &l = layers[0];
    std::vector<char> built(l.palette.size());
    for (std::size_t i = 0; i < l.palette.size(); i++) built[i] = !isGround(l.palette[i].name);
    if (std::find(built.begin(), built.end(), 1) == built.end()) continue;
    auto &box = chunks[packChunk(c.x, c.z)];
    for (std::size_t i = 0; i < 4096; i++)
      if (built[l.index[i]])
        box.add(c.x * 16 + int(i >> 8 & 15), sy * 16 + int(i & 15), c.z * 16 + int(i >> 4 & 15));
  }
  if (subChunks == 0) throw LoadError("世界里没有能读的区块（只支持 1.2 以后的存档）");
  if (chunks.empty()) throw LoadError("世界里只有地面，没找到建筑");

  // The group of chunks (two chunks apart at most) with the most built blocks: the build, without what lies
  // far away.
  std::unordered_map<std::uint64_t, int> group;
  std::vector<Box> groups;
  for (const auto &[at, unused] : chunks) {
    if (group.count(at)) continue;
    const int g = int(groups.size());
    groups.emplace_back();
    std::vector<std::uint64_t> todo{at};
    group[at] = g;
    while (!todo.empty()) {
      const auto cur = todo.back();
      todo.pop_back();
      groups[std::size_t(g)].add(chunks.at(cur));
      const auto cx = std::int32_t(cur >> 32), cz = std::int32_t(std::uint32_t(cur));
      for (int dx = -2; dx <= 2; dx++)
        for (int dz = -2; dz <= 2; dz++) {
          const auto n = packChunk(cx + dx, cz + dz);
          if (chunks.count(n) && group.emplace(n, g).second) todo.push_back(n);
        }
    }
  }
  const auto &box = *std::max_element(groups.begin(), groups.end(),
                                      [](const Box &a, const Box &b) { return a.count < b.count; });

  McStructure s;
  s.size = {box.x1 - box.x0 + 1, box.y1 - box.y0 + 1, box.z1 - box.z0 + 1};
  if (s.size.x > 1024 || s.size.z > 1024 || s.size.volume() > McStructure::kMaxVolume)
    throw LoadError("世界里的建筑太大（" + std::to_string(s.size.x) + "×" + std::to_string(s.size.y) + "×" +
                    std::to_string(s.size.z) + "）");
  s.palette.push_back({"minecraft:air", {}, 0, -1});
  std::unordered_map<std::string, std::int32_t> ids{{stateKey(s.palette[0]), 0}};
  auto idOf = [&](const BlockSpec &b) {
    auto [it, fresh] = ids.try_emplace(stateKey(b), std::int32_t(s.palette.size()));
    if (fresh) s.palette.push_back(b);
    return it->second;
  };
  s.blocks.assign(std::size_t(s.size.volume()), 0);
  auto inBox = [&](int x, int y, int z) {
    return x >= box.x0 && x <= box.x1 && y >= box.y0 && y <= box.y1 && z >= box.z0 && z <= box.z1;
  };
  for (const auto &[key, value] : db) {
    if (key.size() != 10 || std::uint8_t(key[8]) != kSubChunkTag) continue;
    const auto c = chunkOf(key);
    const int sy = std::int8_t(key[9]);
    if (c.x * 16 + 15 < box.x0 || c.x * 16 > box.x1 || c.z * 16 + 15 < box.z0 || c.z * 16 > box.z1 ||
        sy * 16 + 15 < box.y0 || sy * 16 > box.y1)
      continue;
    const auto layers = decodeSubChunk(value);
    for (std::size_t l = 0; l < layers.size(); l++) {
      std::vector<std::int32_t> local(layers[l].palette.size(), -1);
      for (std::size_t i = 0; i < 4096; i++) {
        const int x = c.x * 16 + int(i >> 8 & 15), y = sy * 16 + int(i & 15), z = c.z * 16 + int(i >> 4 & 15);
        if (!inBox(x, y, z)) continue;
        const auto pi = layers[l].index[i];
        if (l > 0 && layers[l].palette[pi].isAir()) continue;
        if (local[pi] < 0) local[pi] = idOf(layers[l].palette[pi]);
        const auto at = s.index(x - box.x0, y - box.y0, z - box.z0);
        if (l == 0) {
          s.blocks[at] = local[pi];
        } else {
          if (s.waterLayer.empty()) s.waterLayer.assign(s.blocks.size(), McStructure::kVoid);
          s.waterLayer[at] = local[pi];
        }
      }
    }
  }
  // Block entities: chests' contents, signs' text, beds' and banners' colours.
  for (const auto &[key, value] : db) {
    if (key.size() != 9 || std::uint8_t(key[8]) != kBlockEntityTag) continue;
    const Bytes d(reinterpret_cast<const std::uint8_t *>(value.data()), value.size());
    for (std::size_t p = 0; p < d.size();) {
      std::size_t used = 0;
      nbt::NamedRoot root;
      try {
        root = nbt::parse(d.subspan(p), nbt::Endian::Little, used);
      } catch (const std::exception &) {
        break;
      }
      p += used;
      const auto *c = root.tag ? root.tag->asCompound() : nullptr;
      const auto *tx = c ? c->find("x") : nullptr, *ty = c ? c->find("y") : nullptr, *tz = c ? c->find("z") : nullptr;
      if (!tx || !ty || !tz) continue;
      const int x = int(tx->asInt()), y = int(ty->asInt()), z = int(tz->asInt());
      if (!inBox(x, y, z)) continue;
      auto extra = readBlockEntity(*c);
      if (!extra.items.empty() || !extra.text.empty() || extra.color >= 0)
        s.blockExtras[s.index(x - box.x0, y - box.y0, z - box.z0)] = std::move(extra);
    }
  }
  return s;
}

McStructure loadBedrockWorld(const std::filesystem::path &path) {
  auto zip = assets::ZipFile::open(path);
  if (!zip) throw LoadError("打不开这个世界文件（不是 zip）");
  // The world's folder in the zip: where its db/ is (the top, or a folder).
  std::string prefix;
  bool found = false;
  for (const auto &name : zip->list("")) {
    const auto at = name.rfind("db/");
    if (at == std::string::npos || (at > 0 && name[at - 1] != '/') || name.find('/', at + 3) != std::string::npos)
      continue;
    if (!found || at < prefix.size()) prefix = name.substr(0, at);
    found = true;
  }
  if (!found) throw LoadError("这个世界文件里没有 db 文件夹");
  Entries entries;
  for (const auto &name : zip->list(prefix + "db/")) {
    const auto base = name.substr(prefix.size() + 3);
    const bool table = base.ends_with(".ldb") || base.ends_with(".sst"), log = base.ends_with(".log");
    if (base.find('/') != std::string::npos || (!table && !log)) continue;
    auto data = zip->read(name, kMaxFile);
    if (!data) throw LoadError("世界文件里的 " + base + " 读不出来");
    if (table) readTable(*data, entries, isBuildKey);
    else readLog(*data, entries, isBuildKey);
  }
  std::map<std::string, std::string> db;
  for (auto &[key, e] : entries)
    if (e.live) db.emplace(key, std::move(e.value));
  return structureFromWorld(db);
}

} // namespace lamium::schematic
