#include "schematic/JavaStructure.h"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <climits>
#include <fstream>
#include <map>
#include <optional>
#include <unordered_map>

#include "assets/Image.h"
#include "nbt/Nbt.h"
#include "schematic/BlockEntities.h"
#include "schematic/BlockUpgrade.h"
#include "schematic/Chests.h"
#include "schematic/Entities.h"
#include "schematic/JavaBlocks.h"
#include "schematic/Neighbours.h"
#include "schematic/OldJava.h"

namespace lamium::schematic {

using nbt::Compound;
using nbt::List;
using nbt::Tag;
using nbt::TagType;

namespace {

constexpr std::uint64_t kMaxUnpacked = 512ull << 20;

const Compound *compoundAt(const Compound &c, std::string_view name) {
  const Tag *t = c.find(name);
  return t ? t->asCompound() : nullptr;
}

const List *listAt(const Compound &c, std::string_view name) {
  const Tag *t = c.find(name);
  return t ? t->asList() : nullptr;
}

std::int64_t intAt(const Compound &c, std::string_view name, std::int64_t fallback = 0) {
  const Tag *t = c.find(name);
  return t ? t->asInt(fallback) : fallback;
}

nbt::NamedRoot parseBig(std::span<const std::uint8_t> data, const char *what) {
  try {
    return nbt::parse(data, nbt::Endian::Big);
  } catch (const nbt::ParseError &e) {
    throw LoadError(std::string("不是有效的 ") + what + " 文件：" + e.what());
  }
}

void checkSize(const Size &s) {
  if (s.x <= 0 || s.y <= 0 || s.z <= 0) throw LoadError("结构是空的");
  if (s.volume() > McStructure::kMaxVolume) throw LoadError("结构太大（超过 6400 万格）");
}

/** Names and states of Minecraft 1.13 to 1.16 as they are written now. version: the file's data version, 0 not known. */
void upgradeJava(JavaBlock &b, std::int64_t version) {
  std::string_view name = b.name;
  name.remove_prefix(std::min(name.size(), name.find(':') + 1));
  if (name == "sign") b.name = "minecraft:oak_sign";
  else if (name == "wall_sign") b.name = "minecraft:oak_wall_sign";
  else if (name == "stone_slab" && version > 0 && version < 1802) b.name = "minecraft:smooth_stone_slab";
  else if (name == "cauldron") {
    if (const auto level = b.props.find("level"); level != b.props.end()) {
      if (level->second == "0") b.props.erase(level);
      else b.name = "minecraft:water_cauldron";
    }
  } else if ((name.ends_with("_skull") || name.ends_with("_head")) && name != "piston_head") {
    b.props.emplace("powered", "false"); // since 1.20.2
  } else if (name.ends_with("_wall")) {
    for (const char *side : {"north", "east", "south", "west"})
      if (const auto it = b.props.find(side); it != b.props.end()) {
        if (it->second == "true") it->second = "low";
        else if (it->second == "false") it->second = "none";
      }
  }
}

bool inside(const McStructure &s, int x, int y, int z) {
  return x >= 0 && y >= 0 && z >= 0 && x < s.size.x && y < s.size.y && z < s.size.z;
}

/** The first version that has today's names of blocks and items (17w47a, on the way to 1.13). */
constexpr std::int64_t kNamed = 1451;

/** Turns Java palette entries into Bedrock ones, and tracks the water layer and what did not convert. */
class Builder {
public:
  /**
   * version: the Java data version the file was saved with, 0 when it does not say. old: saved with 1.12 or before. The
   * cells then hold old numbers (add gives them) until finish(), when all blocks and their block entities are there.
   */
  explicit Builder(McStructure &s, std::int64_t version = 0, bool old = false)
      : mS(s), mVersion(old && version <= 0 ? 1343 : version), mOld(old || (version > 0 && version < kNamed)) {}

  /** A block with no Bedrock form: named on the screen, left out. */
  std::int32_t unknown(const std::string &name) {
    if (std::find(mS.javaUnknown.begin(), mS.javaUnknown.end(), name) == mS.javaUnknown.end()) mS.javaUnknown.push_back(name);
    return McStructure::kVoid;
  }

  /** What set() takes for a Java state; kVoid for blocks with no Bedrock form. */
  std::int32_t add(JavaBlock java, bool *wet) {
    *wet = false;
    if (mOld) {
      const auto old = oldJavaBlock(java);
      return old ? *old : unknown(java.name);
    }
    upgradeJava(java, mVersion);
    auto c = javaToBedrock(java);
    if (!c) c = newerJavaBlock(java);
    if (!c) return unknown(java.name);
    if (!c->exact) mS.javaInexact++;
    *wet = c->waterlogged;
    mS.palette.push_back(c->block);
    if (mFit) std::erase_if(mS.palette.back().states, [](const auto &state) { return isFittedState(state.first); });
    if (takesColor(c->block.name)) mS.palette.back().color = std::int8_t(dyeFromName(java.name)); // red_bed
    const auto index = std::int32_t(mS.palette.size() - 1);
    // A double chest's half: the other one is clockwise of its facing for the left half, else counter-clockwise.
    if (java.name.ends_with("chest")) { // plain, trapped, copper; ender chests have no type
      const auto type = java.props.find("type"), facing = java.props.find("facing");
      if (type != java.props.end() && facing != java.props.end() && type->second != "single") {
        static constexpr std::array<std::string_view, 4> kRound = {"north", "east", "south", "west"};
        static constexpr int kDx[4] = {0, 1, 0, -1}, kDz[4] = {-1, 0, 1, 0};
        for (int f = 0; f < 4; f++)
          if (kRound[std::size_t(f)] == facing->second) {
            const bool left = type->second == "left";
            const int d = (f + (left ? 1 : 3)) % 4;
            // Whose 27 slots come first when it is open: the right half's; up to 1.12 the western or northern one's.
            mChestPair[index] = {kDx[d], kDz[d], mFit ? kDx[d] + kDz[d] > 0 : !left};
          }
      }
    }
    if (stateInBlockEntity(java)) mJava.emplace(index, java);
    return index;
  }

  /** Index of still water in the palette, added on first use. */
  std::int32_t water() {
    if (mWater < 0) {
      BlockSpec w;
      w.name = "minecraft:water";
      w.states.emplace("liquid_depth", std::int32_t(0));
      mS.palette.push_back(std::move(w));
      mWater = std::int32_t(mS.palette.size() - 1);
    }
    return mWater;
  }

  /** Adds a block that is already in Bedrock form. */
  std::int32_t addBedrock(BlockSpec block) {
    mS.palette.push_back(std::move(block));
    return std::int32_t(mS.palette.size() - 1);
  }

  /** Keeps what a block entity at a cell has to show. */
  void blockEntity(std::size_t cell, const Compound &c) {
    if (cell >= mS.blocks.size()) return;
    if (mOld) {
      mOldData[cell] = &const_cast<Compound &>(c); // of the tree the caller parsed, which is its own
      return;
    }
    auto extra = mS.javaFormat.empty() ? readBlockEntity(c) : readJava(mS.blocks[cell], c); // empty: a Bedrock .sgpk
    if (extra.empty()) return;
    mS.blockExtras[cell] = std::move(extra);
  }

  /**
   * Once all is read: Java blocks without a block entity in the file (it has none for a note block or a plant in a pot,
   * or was saved without them) whose Bedrock form keeps part of its state there.
   */
  void finish() {
    if (mOld) fitOld();
    if (mJava.empty()) return;
    static constexpr std::size_t kMost = 200'000; // about 40 MB
    const Compound none;
    std::vector<BlockExtra> made(mS.palette.size()); // by palette index: the same for all of them
    std::vector<bool> has(mS.palette.size());
    for (const auto &[index, java] : mJava) {
      made[std::size_t(index)] = readJava(index, none);
      has[std::size_t(index)] = true;
    }
    for (std::size_t cell = 0; cell < mS.blocks.size(); cell++) {
      const auto index = mS.blocks[cell];
      if (index < 0 || !has[std::size_t(index)]) continue;
      if (mS.blockExtras.size() >= kMost) break;
      mS.blockExtras.try_emplace(cell, made[std::size_t(index)]);
    }
  }

  /**
   * An entity, once the blocks are all there. Java's item frames are entities, Bedrock's are blocks: one in a free cell
   * becomes a block.
   */
  void entity(const Compound &c, const std::array<double, 3> &origin, const List *pos = nullptr) {
    if (mFit) upgradeOldEntity(const_cast<Compound &>(c)); // as in blockEntity
    const auto before = mS.entities.size();
    addEntity(mS, c, origin, pos);
    if (mS.entities.size() == before) return;
    const auto &e = mS.entities.back();
    const bool glow = e.id == "minecraft:glow_item_frame";
    if (!glow && e.id != "minecraft:item_frame") return;
    const Compound *inner = compoundAt(c, "Data"); // WorldEdit 3
    const Compound &data = inner ? *inner : c;
    auto facing = intAt(data, "Facing", -1);
    if (facing < 0) facing = intAt(data, "Direction", -1); // before 1.8
    if (mFit || (mVersion > 0 && mVersion < 1519)) // before 1.13: south, west, north, east
      facing = facing >= 0 && facing < 4 ? std::array{3, 4, 2, 5}[std::size_t(facing)] : -1;
    const int x = int(std::floor(e.x)), y = int(std::floor(e.y)), z = int(std::floor(e.z));
    if (facing < 0 || facing > 5 || !inside(mS, x, y, z)) return;
    const auto cell = mS.index(x, y, z);
    if (const auto there = mS.blocks[cell]; there >= 0 && !mS.palette[std::size_t(there)].isAir()) return;
    auto &index = mFrames[std::size_t(facing + (glow ? 6 : 0))];
    if (index < 0)
      index = addBedrock({glow ? "minecraft:glow_frame" : "minecraft:frame",
                          {{"facing_direction", std::int32_t(facing)}, {"item_frame_map_bit", 0}, {"item_frame_photo_bit", 0}}});
    mS.entities.pop_back();
    mS.blocks[cell] = index;
    blockEntity(cell, data);
  }

  /** Puts a block in the second (liquid) layer. */
  void setExtra(std::size_t cell, std::int32_t block) {
    if (block < 0) return;
    if (mS.waterLayer.empty()) mS.waterLayer.assign(mS.blocks.size(), McStructure::kVoid);
    mS.waterLayer[cell] = block;
  }

  void set(std::size_t cell, std::int32_t block, bool wet) {
    mS.blocks[cell] = block;
    if (!mS.blockExtras.empty()) mS.blockExtras.erase(cell); // of a region under this one
    if (!mOldData.empty()) mOldData.erase(cell);
    if (!wet) {
      if (!mS.waterLayer.empty()) mS.waterLayer[cell] = McStructure::kVoid;
      return;
    }
    if (mS.waterLayer.empty()) mS.waterLayer.assign(mS.blocks.size(), McStructure::kVoid);
    mS.waterLayer[cell] = water();
  }

private:
  struct Pair {
    int dx = 0, dz = 0;
    bool lead = false;
  };
  McStructure &mS;
  std::int64_t mVersion;
  bool mOld;         // the cells hold old numbers
  bool mFit = false; // they did: what the blocks around decide is worked out from the structure
  std::unordered_map<std::size_t, Compound *> mOldData; // by cell
  std::int32_t mWater = -1;
  std::array<std::int32_t, 12> mFrames = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1}; // facing; + 6 for glow ones
  std::unordered_map<std::int32_t, Pair> mChestPair; // palette index -> where the other half of the chest is
  std::unordered_map<std::int32_t, JavaBlock> mJava; // palette index -> a state that goes into the block entity

  /** Turns the old numbers in the cells into blocks of today, once all of them are there. */
  void fitOld() {
    mOld = false, mFit = true;
    // A cell done already holds its new index above the old number, which its neighbours still ask for.
    constexpr std::int32_t kDone = kOldBlocks + 1;
    const auto oldIn = [](std::int32_t v) { return v < kDone ? v : v % kDone - 1; };
    int x = 0, y = 0, z = 0;
    const OldAround around = [&](int dx, int dy, int dz) {
      return inside(mS, x + dx, y + dy, z + dz) ? oldIn(mS.blocks[mS.index(x + dx, y + dy, z + dz)]) : -1;
    };
    std::unordered_map<int, std::int32_t> plain; // old number and variant -> index
    std::map<std::pair<std::string, JavaProps>, std::int32_t> byState; // those their block entity decides
    std::array<std::int32_t, kOldBlocks> usual;
    usual.fill(INT_MIN);
    const auto make = [&](int old, int variant, const Compound *data) {
      bool wet = false;
      if (const auto today = todaysJavaBlock(old, variant, data)) return add(*today, &wet);
      return unknown("编号 " + std::to_string(old >> 4) + " 的方块");
    };
    for (x = 0; x < mS.size.x; x++)
      for (y = 0; y < mS.size.y; y++)
        for (z = 0; z < mS.size.z; z++) {
          const auto cell = mS.index(x, y, z);
          const auto old = mS.blocks[cell];
          std::int32_t index = McStructure::kVoid;
          if (old >= 0) {
            const auto found = mOldData.empty() ? mOldData.end() : mOldData.find(cell);
            const Compound *data = found == mOldData.end() ? nullptr : found->second;
            if (data && isKeptInData(old)) {
              auto today = todaysJavaBlock(old, 0, data);
              if (today) {
                const auto [it, fresh] = byState.try_emplace({today->name, today->props}, 0);
                bool wet = false;
                if (fresh) it->second = add(std::move(*today), &wet);
                index = it->second;
              }
            } else if (const int variant = oldVariant(old, around)) {
              const auto [it, fresh] = plain.try_emplace(old * kOldVariants + variant, 0);
              if (fresh) it->second = make(old, variant, nullptr);
              index = it->second;
            } else {
              auto &known = usual[std::size_t(old)];
              if (known == INT_MIN) known = make(old, 0, nullptr);
              index = known;
            }
          }
          mS.blocks[cell] = (index + 2) * kDone + old + 1;
        }
    for (auto &v : mS.blocks) v = v / kDone - 2;
    for (const auto &[cell, data] : mOldData) {
      upgradeOldData(*data);
      blockEntity(cell, *data);
    }
    mOldData.clear();
  }

  BlockExtra readJava(std::int32_t index, const Compound &c) const {
    static const BlockSpec kNone;
    const BlockSpec &block = index >= 0 && std::size_t(index) < mS.palette.size() ? mS.palette[std::size_t(index)] : kNone;
    const auto java = mJava.find(index);
    const auto pair = mChestPair.find(index);
    const Pair p = pair == mChestPair.end() ? Pair{} : pair->second;
    return readJavaBlockEntity(c, block, p.dx, p.dz, p.lead, java == mJava.end() ? nullptr : &java->second);
  }
};

/** An int array or int list of three, as x, y, z. */
std::optional<std::array<int, 3>> int3(const Tag *t) {
  if (!t) return std::nullopt;
  if (const auto *a = std::get_if<std::vector<std::int32_t>>(&t->value); a && a->size() == 3) return {{(*a)[0], (*a)[1], (*a)[2]}};
  if (const List *l = t->asList(); l && l->elementType == TagType::Int && l->ints.size() == 3)
    return {{l->ints[0], l->ints[1], l->ints[2]}};
  return std::nullopt;
}

JavaBlock javaFromCompound(const Compound &c) {
  JavaBlock b;
  if (const Tag *n = c.find("Name"); n && n->asString()) b.name = *n->asString();
  if (b.name.find(':') == std::string::npos) b.name = "minecraft:" + b.name;
  if (const Compound *props = compoundAt(c, "Properties"))
    for (const auto &[k, v] : props->entries)
      if (const auto *str = v->asString()) b.props.emplace(k, *str);
  return b;
}

std::vector<std::uint8_t> readFile(const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) throw LoadError("打不开 " + path.string());
  in.seekg(0, std::ios::end);
  const auto len = in.tellg();
  if (len <= 0) throw LoadError("文件是空的");
  if (len > std::streamoff(512) * 1024 * 1024) throw LoadError("文件太大");
  in.seekg(0);
  std::vector<std::uint8_t> data(static_cast<std::size_t>(len));
  in.read(reinterpret_cast<char *>(data.data()), len);
  if (!in) throw LoadError("读取失败");
  return data;
}

} // namespace

bool isStructureFile(const std::filesystem::path &path) {
  auto ext = path.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
  return ext == ".mcstructure" || ext == ".litematic" || ext == ".schem" || ext == ".schematic" || ext == ".nbt" ||
         ext == ".sgpk";
}

bool looksLikeStructure(const std::filesystem::path &path) {
  const auto name = path.filename().string();
  if (name.empty() || name.front() == '.') return false;
  if (isStructureFile(path)) return true;
  std::ifstream in(path, std::ios::binary);
  unsigned char b[4] = {};
  if (!in.read(reinterpret_cast<char *>(b), 4)) return false;
  if (b[0] == 0x1f && b[1] == 0x8b) return true;                         // gzip: the Java formats
  if (b[0] == 'S' && b[1] == 'G' && b[2] == 'P' && b[3] == 'K') return true; // StructGenPack
  return b[0] == 0x0a && (b[1] == 0 || b[2] == 0);                         // an NBT compound with a short name
}

std::vector<std::uint8_t> gunzipIfNeeded(std::vector<std::uint8_t> data) {
  if (data.size() < 18 || data[0] != 0x1f || data[1] != 0x8b) return data;
  if (data[2] != 8) throw LoadError("不支持的压缩方式");
  const std::uint8_t flags = data[3];
  std::size_t pos = 10;
  if (flags & 4) { // FEXTRA
    if (pos + 2 > data.size()) throw LoadError("压缩文件已损坏");
    pos += 2 + (data[pos] | (std::size_t(data[pos + 1]) << 8));
  }
  for (int bit : {8, 16}) // FNAME, FCOMMENT: zero-terminated
    if (flags & bit) {
      while (pos < data.size() && data[pos]) pos++;
      pos++;
    }
  if (flags & 2) pos += 2; // FHCRC
  if (pos + 8 > data.size()) throw LoadError("压缩文件已损坏");
  const std::size_t n = data.size();
  const std::uint32_t isize = data[n - 4] | (std::uint32_t(data[n - 3]) << 8) | (std::uint32_t(data[n - 2]) << 16) |
                              (std::uint32_t(data[n - 1]) << 24);
  auto out = assets::inflateRaw(std::span(data).subspan(pos, n - 8 - pos), isize, kMaxUnpacked);
  if (!out || out->size() != isize) throw LoadError("解压失败（文件损坏或太大）");
  return std::move(*out);
}

McStructure parseLitematic(std::span<const std::uint8_t> data) {
  const auto root = parseBig(data, ".litematic");
  const Compound &top = *root.tag->asCompound();
  const Compound *regions = compoundAt(top, "Regions");
  if (!regions || regions->entries.empty()) throw LoadError("没有选区（Regions）");

  struct Region {
    const Compound *c;
    std::array<int, 3> min, size; // size is positive here
  };
  std::vector<Region> list;
  std::array<std::int64_t, 3> lo{INT_MAX, INT_MAX, INT_MAX}, hi{INT_MIN, INT_MIN, INT_MIN};
  for (const auto &[name, tag] : regions->entries) {
    const Compound *r = tag->asCompound();
    const Compound *pos = r ? compoundAt(*r, "Position") : nullptr;
    const Compound *size = r ? compoundAt(*r, "Size") : nullptr;
    if (!pos || !size) throw LoadError("选区 " + name + " 缺少位置或大小");
    Region g{r, {}, {}};
    const char *axes[] = {"x", "y", "z"};
    for (int a = 0; a < 3; a++) {
      const auto p = intAt(*pos, axes[a]), s = intAt(*size, axes[a]);
      if (s == 0 || s > 100000 || s < -100000) throw LoadError("选区 " + name + " 大小不对");
      g.min[a] = int(s < 0 ? p + s + 1 : p);
      g.size[a] = int(s < 0 ? -s : s);
      lo[a] = std::min<std::int64_t>(lo[a], g.min[a]);
      hi[a] = std::max<std::int64_t>(hi[a], std::int64_t(g.min[a]) + g.size[a]);
    }
    list.push_back(g);
  }

  McStructure s;
  s.javaFormat = "Litematica";
  s.size = {int(hi[0] - lo[0]), int(hi[1] - lo[1]), int(hi[2] - lo[2])};
  checkSize(s.size);
  s.blocks.assign(std::size_t(s.size.volume()), McStructure::kVoid);
  Builder b(s, intAt(top, "MinecraftDataVersion"));

  for (const auto &g : list) {
    const List *palette = listAt(*g.c, "BlockStatePalette");
    const Tag *statesTag = g.c->find("BlockStates");
    const auto *states = statesTag ? std::get_if<std::vector<std::int64_t>>(&statesTag->value) : nullptr;
    if (!palette || !states || palette->items.empty()) throw LoadError("选区缺少方块数据");
    std::vector<std::int32_t> map(palette->items.size());
    std::vector<bool> wet(palette->items.size());
    for (std::size_t i = 0; i < palette->items.size(); i++) {
      const Compound *c = palette->items[i]->asCompound();
      if (!c) throw LoadError("方块列表已损坏");
      bool w = false;
      map[i] = b.add(javaFromCompound(*c), &w);
      wet[i] = w;
    }
    const int bits = std::max(2, int(std::bit_width(palette->items.size() - 1)));
    const std::uint64_t mask = (1ull << bits) - 1;
    const std::size_t volume = std::size_t(g.size[0]) * g.size[1] * g.size[2];
    if (states->size() * 64 < volume * std::size_t(bits)) throw LoadError("方块数据不完整");
    const auto *words = reinterpret_cast<const std::uint64_t *>(states->data());
    for (int y = 0; y < g.size[1]; y++)
      for (int z = 0; z < g.size[2]; z++)
        for (int x = 0; x < g.size[0]; x++) {
          const std::size_t i = (std::size_t(y) * g.size[2] + z) * g.size[0] + x;
          const std::size_t bit = i * std::size_t(bits), word = bit / 64, off = bit % 64;
          std::uint64_t v = words[word] >> off;
          if (off + bits > 64) v |= words[word + 1] << (64 - off);
          v &= mask;
          if (v >= map.size()) continue;
          const std::size_t cell = s.index(int(g.min[0] - lo[0] + x), int(g.min[1] - lo[1] + y), int(g.min[2] - lo[2] + z));
          b.set(cell, map[v], wet[v]);
        }
    // Block entities: x, y, z from the region's lowest corner.
    if (const List *tiles = listAt(*g.c, "TileEntities"))
      for (const auto &t : tiles->items)
        if (const Compound *c = t->asCompound()) {
          const int x = int(intAt(*c, "x", -1)), y = int(intAt(*c, "y", -1)), z = int(intAt(*c, "z", -1));
          if (x < 0 || y < 0 || z < 0 || x >= g.size[0] || y >= g.size[1] || z >= g.size[2]) continue;
          b.blockEntity(s.index(int(g.min[0] - lo[0] + x), int(g.min[1] - lo[1] + y), int(g.min[2] - lo[2] + z)), *c);
        }
  }
  b.finish();
  for (const auto &g : list) // entities: Pos from the region's Position corner
    if (const List *ents = listAt(*g.c, "Entities")) {
      const Compound &pos = *compoundAt(*g.c, "Position");
      const std::array<double, 3> origin{double(lo[0] - intAt(pos, "x")), double(lo[1] - intAt(pos, "y")),
                                         double(lo[2] - intAt(pos, "z"))};
      for (const auto &t : ents->items)
        if (const Compound *c = t->asCompound()) b.entity(*c, origin);
    }
  return s;
}

namespace {

/**
 * The entities of a WorldEdit file: Pos from the lowest corner, or the place in the world with where that corner was
 * (corner) written next to it. The reading that puts more of them inside is the right one.
 */
void worldEditEntities(Builder &b, const Size &size, const List &ents, const std::array<double, 3> &corner) {
  const auto inside = [&](const std::array<double, 3> &origin) {
    McStructure other;
    other.size = size;
    for (const auto &t : ents.items)
      if (const Compound *c = t->asCompound()) addEntity(other, *c, origin);
    return other.entities.size();
  };
  const std::array<double, 3> here{};
  const auto origin = inside(corner) > inside(here) ? corner : here;
  for (const auto &t : ents.items)
    if (const Compound *c = t->asCompound()) b.entity(*c, origin);
}

/** The .schematic of 1.12 and before (MCEdit, WorldEdit 6, Schematica): a number and a data value for every cell. */
McStructure parseOldSchematic(const Compound &top) {
  const auto bytesAt = [&](std::string_view name) {
    const Tag *t = top.find(name);
    return t ? std::get_if<std::vector<std::int8_t>>(&t->value) : nullptr;
  };
  if (const Tag *m = top.find("Materials"); m && m->asString() && *m->asString() == "Pocket")
    throw LoadError("这是旧版手机版（Pocket）的 .schematic，不支持");
  McStructure s;
  s.javaFormat = "旧版 .schematic";
  s.size = {int(std::uint16_t(intAt(top, "Width"))), int(std::uint16_t(intAt(top, "Height"))),
            int(std::uint16_t(intAt(top, "Length")))};
  checkSize(s.size);
  const auto volume = std::size_t(s.size.volume());
  const auto *blocks = bytesAt("Blocks"), *data = bytesAt("Data"), *more = bytesAt("AddBlocks");
  if (!blocks || blocks->size() < volume || (data && data->size() < volume)) throw LoadError("方块数据不完整");
  // Schematica says which block each number was: those of mods are named by it.
  std::map<int, std::string> names;
  if (const Compound *mapping = compoundAt(top, "SchematicaMapping"))
    for (const auto &[name, number] : mapping->entries) names.emplace(int(number->asInt(-1)), name);
  s.blocks.assign(volume, McStructure::kVoid);
  Builder b(s, 0, true);
  std::vector<std::int8_t> known(std::size_t(4096) * 16, -1); // by number and data value; -1: not asked yet
  for (std::size_t i = 0; i < volume; i++) {
    int number = std::uint8_t((*blocks)[i]);
    if (more && i / 2 < more->size()) number |= (std::uint8_t((*more)[i / 2]) >> (i % 2 * 4) & 15) << 8;
    const int x = int(i % std::size_t(s.size.x)), z = int(i / std::size_t(s.size.x) % std::size_t(s.size.z)),
              y = int(i / (std::size_t(s.size.x) * std::size_t(s.size.z)));
    const int old = number * 16 + (data ? (*data)[i] & 15 : 0);
    auto &is = known[std::size_t(old)];
    if (is < 0) {
      is = old < kOldBlocks && todaysJavaBlock(old);
      const auto name = names.find(number);
      if (!is) b.unknown(name != names.end() ? name->second : "编号 " + std::to_string(number) + " 的方块");
    }
    if (is) b.set(s.index(x, y, z), old, false);
  }
  if (const List *tiles = listAt(top, "TileEntities"))
    for (const auto &t : tiles->items)
      if (const Compound *c = t->asCompound()) {
        const int x = int(intAt(*c, "x", -1)), y = int(intAt(*c, "y", -1)), z = int(intAt(*c, "z", -1));
        if (inside(s, x, y, z)) b.blockEntity(s.index(x, y, z), *c);
      }
  b.finish();
  if (const List *ents = listAt(top, "Entities"))
    worldEditEntities(b, s.size, *ents,
                      {double(intAt(top, "WEOriginX")), double(intAt(top, "WEOriginY")), double(intAt(top, "WEOriginZ"))});
  return s;
}

} // namespace

McStructure parseSpongeSchematic(std::span<const std::uint8_t> data) {
  const auto root = parseBig(data, ".schem");
  const Compound *top = root.tag->asCompound();
  if (const Compound *inner = compoundAt(*top, "Schematic")) top = inner; // version 3
  if (const Tag *numbers = top->find("Blocks"); numbers && numbers->type == TagType::ByteArray) return parseOldSchematic(*top);
  const Compound *blocks = compoundAt(*top, "Blocks"); // version 3 keeps the palette and data here
  const Compound &holder = blocks ? *blocks : *top;
  const Compound *palette = compoundAt(holder, "Palette");
  const Tag *dataTag = holder.find(blocks ? "Data" : "BlockData");
  const auto *bytes = dataTag ? std::get_if<std::vector<std::int8_t>>(&dataTag->value) : nullptr;
  if (!palette || !bytes) throw LoadError("不是有效的 .schem 文件：缺少方块列表");

  McStructure s;
  s.javaFormat = "WorldEdit";
  s.size = {int(std::uint16_t(intAt(*top, "Width"))), int(std::uint16_t(intAt(*top, "Height"))),
            int(std::uint16_t(intAt(*top, "Length")))};
  checkSize(s.size);
  s.blocks.assign(std::size_t(s.size.volume()), McStructure::kVoid);
  const auto version = intAt(*top, "DataVersion");
  std::vector<JavaBlock> states;
  for (const auto &[state, id] : palette->entries) states.push_back(parseJavaState(state));
  Builder b(s, version, version <= 0 && haveOldNames(states)); // version 1 of the format does not say

  std::unordered_map<std::int64_t, std::pair<std::int32_t, bool>> map;
  auto state = states.begin();
  for (const auto &[text, idTag] : palette->entries) {
    bool w = false;
    const auto idx = b.add(std::move(*state++), &w);
    map[idTag->asInt(-1)] = {idx, w};
  }
  std::size_t pos = 0;
  const std::size_t width = std::size_t(s.size.x), length = std::size_t(s.size.z);
  for (std::size_t i = 0; i < std::size_t(s.size.volume()); i++) {
    std::uint32_t id = 0;
    for (int shift = 0;; shift += 7) { // unsigned varint
      if (pos >= bytes->size() || shift > 28) throw LoadError("方块数据不完整");
      const auto byte = std::uint8_t((*bytes)[pos++]);
      id |= std::uint32_t(byte & 0x7f) << shift;
      if (!(byte & 0x80)) break;
    }
    const auto it = map.find(id);
    if (it == map.end()) continue;
    const int x = int(i % width), z = int((i / width) % length), y = int(i / (width * length));
    b.set(s.index(x, y, z), it->second.first, it->second.second);
  }
  // Block entities: {Pos, Id, data} (versions 1 and 2) or {Pos, Id, Data{...}} (version 3).
  const List *tiles = listAt(holder, "BlockEntities");
  if (!tiles) tiles = listAt(holder, "TileEntities"); // version 1
  if (tiles)
    for (const auto &t : tiles->items)
      if (const Compound *c = t->asCompound())
        if (const auto pos = int3(c->find("Pos")); pos && inside(s, (*pos)[0], (*pos)[1], (*pos)[2])) {
          const Compound *d = compoundAt(*c, "Data");
          b.blockEntity(s.index((*pos)[0], (*pos)[1], (*pos)[2]), d ? *d : *c);
        }
  b.finish();
  if (const List *ents = listAt(*top, "Entities")) {
    const auto corner = int3(top->find("Offset")).value_or(std::array<int, 3>{});
    worldEditEntities(b, s.size, *ents, {double(corner[0]), double(corner[1]), double(corner[2])});
  }
  return s;
}

McStructure parseJavaNbtStructure(std::span<const std::uint8_t> data) {
  const auto root = parseBig(data, ".nbt");
  const Compound &top = *root.tag->asCompound();
  const List *size = listAt(top, "size");
  if (!size || size->elementType != TagType::Int || size->ints.size() != 3) throw LoadError("不是有效的 .nbt 结构文件：缺少 size");
  const List *palette = listAt(top, "palette");
  if (!palette)
    if (const List *palettes = listAt(top, "palettes"); palettes && !palettes->items.empty())
      palette = palettes->items[0]->asList(); // random variants (shipwrecks): take the first
  const List *blocks = listAt(top, "blocks");
  if (!palette || !blocks) throw LoadError("不是有效的 .nbt 结构文件：缺少方块列表");

  McStructure s;
  s.javaFormat = "Java 结构方块";
  s.size = {size->ints[0], size->ints[1], size->ints[2]};
  checkSize(s.size);
  s.blocks.assign(std::size_t(s.size.volume()), McStructure::kVoid);
  Builder b(s, intAt(top, "DataVersion"));

  std::vector<std::int32_t> map(palette->items.size());
  std::vector<bool> wet(palette->items.size());
  for (std::size_t i = 0; i < palette->items.size(); i++) {
    const Compound *c = palette->items[i]->asCompound();
    if (!c) throw LoadError("方块列表已损坏");
    bool w = false;
    map[i] = b.add(javaFromCompound(*c), &w);
    wet[i] = w;
  }
  for (const auto &item : blocks->items) {
    const Compound *c = item->asCompound();
    const List *pos = c ? listAt(*c, "pos") : nullptr;
    if (!pos || pos->elementType != TagType::Int || pos->ints.size() != 3) continue;
    const auto state = intAt(*c, "state", -1);
    const int x = pos->ints[0], y = pos->ints[1], z = pos->ints[2];
    if (state < 0 || std::size_t(state) >= map.size() || x < 0 || y < 0 || z < 0 || x >= s.size.x || y >= s.size.y ||
        z >= s.size.z)
      continue;
    b.set(s.index(x, y, z), map[std::size_t(state)], wet[std::size_t(state)]);
    if (const Compound *be = compoundAt(*c, "nbt")) b.blockEntity(s.index(x, y, z), *be);
  }
  b.finish();
  // Entities: {pos: [x, y, z] from the lowest corner, blockPos, nbt: {id, …}}.
  if (const List *ents = listAt(top, "entities"))
    for (const auto &t : ents->items)
      if (const Compound *c = t->asCompound())
        if (const Compound *n = compoundAt(*c, "nbt"); n && listAt(*c, "pos")) b.entity(*n, {0, 0, 0}, listAt(*c, "pos"));
  return s;
}

// ---- StructGenPack (.sgpk) ----
// Format: https://github.com/Cascatelle/StructGenPack (docs/format.md, MIT). Written here from that description and
// its Python reference reader; nothing is linked from it.

namespace {

std::uint32_t crc32(std::span<const std::uint8_t> data) {
  static const auto table = [] {
    std::array<std::uint32_t, 256> t{};
    for (std::uint32_t i = 0; i < 256; i++) {
      std::uint32_t c = i;
      for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      t[i] = c;
    }
    return t;
  }();
  std::uint32_t c = 0xFFFFFFFFu;
  for (const auto b : data) c = table[(c ^ b) & 0xFF] ^ (c >> 8);
  return c ^ 0xFFFFFFFFu;
}

[[noreturn]] void sgpkBroken() { throw LoadError("SGPK 文件已损坏（数据不完整）"); }

/** Little-endian reads that throw on running past the end. */
class Cursor {
public:
  explicit Cursor(std::span<const std::uint8_t> d, std::size_t pos = 0) : mD(d), mPos(pos) {
    if (pos > d.size()) sgpkBroken();
  }
  std::uint64_t le(std::size_t bytes) {
    need(bytes);
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < bytes; i++) v |= std::uint64_t(mD[mPos + i]) << (8 * i);
    mPos += bytes;
    return v;
  }
  std::uint8_t u8() { return std::uint8_t(le(1)); }
  std::uint16_t u16() { return std::uint16_t(le(2)); }
  std::uint32_t u32() { return std::uint32_t(le(4)); }
  std::int32_t i32() { return std::int32_t(u32()); }
  std::uint64_t varint() {
    std::uint64_t v = 0;
    for (int shift = 0; shift < 64; shift += 7) {
      const auto b = u8();
      v |= std::uint64_t(b & 0x7F) << shift;
      if (!(b & 0x80)) return v;
    }
    sgpkBroken();
  }
  std::span<const std::uint8_t> bytes(std::uint64_t n) {
    need(n);
    const auto out = mD.subspan(mPos, std::size_t(n));
    mPos += std::size_t(n);
    return out;
  }
  std::string str() {
    const auto b = bytes(u16());
    return {reinterpret_cast<const char *>(b.data()), b.size()};
  }
  [[nodiscard]] bool done() const { return mPos == mD.size(); }

private:
  void need(std::uint64_t n) const {
    if (n > mD.size() - mPos) sgpkBroken();
  }
  std::span<const std::uint8_t> mD;
  std::size_t mPos;
};

struct SgpkState {
  std::string key, value;
  std::uint8_t type = 8; // NBT tag type: 1 byte, 3 int, 8 string
};
struct SgpkItem {
  std::string name;
  std::vector<SgpkState> states;
};
struct SgpkChunk {
  std::int64_t cx, cy, cz;
  std::uint64_t pack, offset;
};
struct SgpkStructure {
  std::array<int, 3> min{}, size{};
  bool flat = false;
  std::uint64_t flatPack = 0, flatOffset = 0;
  std::vector<SgpkChunk> chunks;
  std::vector<SgpkItem> palette;
  std::vector<std::pair<std::uint64_t, std::uint64_t>> liquids; // (cell, palette id)
  std::vector<std::pair<std::uint64_t, std::span<const std::uint8_t>>> entities; // (cell, big-endian NBT)
};

std::vector<std::vector<SgpkItem>> sgpkPalettes(std::span<const std::uint8_t> raw) {
  std::vector<std::vector<SgpkItem>> out;
  std::vector<std::uint8_t> previous;
  Cursor c(raw);
  while (!c.done()) {
    const auto count = c.u32();
    if (count > raw.size()) sgpkBroken();
    previous.clear(); // front coding starts again for each structure
    auto &items = out.emplace_back();
    for (std::uint32_t i = 0; i < count; i++) {
      const auto common = c.varint();
      const auto suffix = c.bytes(c.varint());
      if (common > previous.size()) sgpkBroken();
      previous.resize(std::size_t(common));
      previous.insert(previous.end(), suffix.begin(), suffix.end());
      Cursor e(previous);
      SgpkItem item;
      item.name = e.str();
      for (auto n = e.u16(); n > 0; n--) {
        SgpkState st;
        st.key = e.str();
        st.type = e.u8();
        st.value = e.str();
        item.states.push_back(std::move(st));
      }
      if (!e.done()) sgpkBroken();
      items.push_back(std::move(item));
    }
  }
  return out;
}

std::int64_t floor16(std::int64_t v) { return v >= 0 ? v / 16 : -((15 - v) / 16); }

std::vector<SgpkStructure> sgpkManifest(std::span<const std::uint8_t> raw) {
  Cursor c(raw);
  if (c.u16() != 1) throw LoadError("SGPK 版本太新，暂不支持");
  c.u16();
  std::vector<SgpkStructure> out(c.u16());
  for (auto &s : out) {
    c.str(); // name
    for (auto &v : s.min) v = c.i32();
    for (auto &v : s.size) {
      v = c.i32();
      if (v <= 0 || v > 100000) throw LoadError("SGPK 结构大小不对");
    }
    c.le(8); // non-default cell count
    const auto flags = c.u8();
    const auto chunkCount = c.u32();
    if (flags & 1) {
      s.flat = true;
      s.flatPack = c.varint();
      s.flatOffset = c.varint();
      continue;
    }
    std::int64_t c0[3], g[3];
    for (int a = 0; a < 3; a++) {
      c0[a] = floor16(s.min[a]);
      g[a] = floor16(std::int64_t(s.min[a]) + s.size[a] - 1) - c0[a] + 1;
    }
    const std::uint64_t bits = std::uint64_t(g[0] * g[1] * g[2]);
    const auto bitmap = c.bytes((bits + 7) / 8);
    std::uint64_t prevPack = 0, prevOff = 0;
    for (std::uint64_t bit = 0; bit < bits; bit++) {
      if (!((bitmap[bit >> 3] >> (bit & 7)) & 1)) continue;
      const auto delta = c.varint(), off = c.varint();
      const auto pack = prevPack + delta;
      const auto at = delta ? off : prevOff + off;
      const std::int64_t rest = std::int64_t(bit) / g[0];
      s.chunks.push_back({c0[0] + std::int64_t(bit) % g[0], c0[1] + rest / g[2], c0[2] + rest % g[2], pack, at});
      prevPack = pack;
      prevOff = at;
    }
    if (s.chunks.size() != chunkCount) sgpkBroken();
  }
  if (!c.done()) sgpkBroken();
  return out;
}

/** Reads `count` values of `width` bits, low bits first. */
template <class F> void sgpkUnpack(Cursor &c, std::uint64_t count, unsigned width, F &&put) {
  if (width > 32) sgpkBroken();
  const std::uint64_t mask = (1ull << width) - 1;
  std::uint64_t acc = 0;
  unsigned bits = 0;
  for (std::uint64_t i = 0; i < count; i++) {
    while (bits < width) {
      acc |= std::uint64_t(c.u8()) << bits;
      bits += 8;
    }
    put(i, std::uint32_t(acc & mask));
    acc >>= width;
    bits -= width;
  }
}

/** Follows a mode-4 reference to the record it repeats. */
Cursor sgpkRecord(const std::vector<std::vector<std::uint8_t>> &packs, std::uint64_t pack, std::uint64_t offset) {
  if (pack >= packs.size() || offset >= packs[pack].size()) sgpkBroken();
  const auto &p = packs[pack];
  if (p[offset] == 4) {
    Cursor ref(p, std::size_t(offset) + 1);
    offset = ref.varint();
    if (offset >= p.size() || p[offset] == 4) sgpkBroken();
  }
  return Cursor(p, std::size_t(offset));
}

/** Global palette ids of one chunk record (y, then z, then x), and its size. */
std::vector<std::uint32_t> sgpkChunk(Cursor c, int &dx, int &dy, int &dz) {
  const auto mode = c.u8();
  dx = c.u8();
  dy = c.u8();
  dz = c.u8();
  if (dx > 16 || dy > 16 || dz > 16) sgpkBroken();
  const std::size_t cells = std::size_t(dx) * dy * dz;
  std::vector<std::uint32_t> out(cells, 0);
  switch (mode) {
  case 0: // one value
    std::fill(out.begin(), out.end(), c.u32());
    return out;
  case 6: // sparse
    for (auto n = c.u16(); n > 0; n--) {
      const auto i = c.varint(), v = c.varint();
      if (i >= cells) sgpkBroken();
      out[std::size_t(i)] = std::uint32_t(v);
    }
    return out;
  case 7: // global ids, bit packed
    sgpkUnpack(c, cells, c.u8(), [&](std::uint64_t i, std::uint32_t v) { out[i] = v; });
    return out;
  case 1:
  case 2:
  case 3:
    break;
  default:
    throw LoadError("SGPK 里有不认识的数据（可能是新版格式）");
  }
  std::vector<std::uint32_t> table(c.u16());
  for (auto &t : table) t = std::uint32_t(c.varint());
  auto local = [&](std::uint64_t i) {
    if (i >= table.size()) sgpkBroken();
    return table[std::size_t(i)];
  };
  if (mode == 1) {
    sgpkUnpack(c, cells, c.u8(), [&](std::uint64_t i, std::uint32_t v) { out[i] = local(v); });
  } else if (mode == 2) { // runs
    for (std::size_t i = 0; i < cells;) {
      const std::uint64_t run = c.varint();
      const auto v = local(c.varint());
      if (run == 0 || run > cells - i) sgpkBroken();
      std::fill_n(out.begin() + std::ptrdiff_t(i), std::size_t(run), v);
      i += std::size_t(run);
    }
  } else { // runs along each (z, x) column
    for (int z = 0; z < dz; z++)
      for (int x = 0; x < dx; x++)
        for (int y = 0; y < dy;) {
          const std::uint64_t run = c.varint();
      const auto v = local(c.varint());
          if (run == 0 || run > std::uint64_t(dy - y)) sgpkBroken();
          for (std::uint64_t k = 0; k < run; k++, y++) out[(std::size_t(y) * dz + z) * dx + x] = v;
        }
  }
  return out;
}

} // namespace

McStructure parseSgpk(std::span<const std::uint8_t> data) {
  if (data.size() < 64) throw LoadError("不是 SGPK 文件");
  Cursor head(data);
  const auto magic = head.bytes(4);
  if (!std::equal(magic.begin(), magic.end(), "SGPK")) throw LoadError("不是 SGPK 文件");
  if (head.u16() != 1) throw LoadError("SGPK 版本太新，暂不支持");
  head.u16(); // minor: only adds things
  if (head.u32() != 64) sgpkBroken();
  const auto flags = head.u32();
  if (head.le(8) != data.size()) sgpkBroken();
  const auto sectionCount = head.u32();
  std::array<std::uint8_t, 60> headCopy;
  std::copy_n(data.begin(), 60, headCopy.begin());
  std::fill_n(headCopy.begin() + 48, 4, std::uint8_t(0));
  if (crc32(headCopy) != Cursor(data, 48).u32()) throw LoadError("SGPK 文件已损坏（头部校验失败）");
  if (sectionCount > (data.size() - 64) / 40) sgpkBroken();

  std::optional<std::vector<std::uint8_t>> manifest, palette, liquid, entities;
  std::vector<std::vector<std::uint8_t>> packs;
  for (std::uint32_t i = 0; i < sectionCount; i++) {
    Cursor e(data, 64 + std::size_t(i) * 40);
    const auto type = e.u32();
    e.u32();
    const auto offset = e.le(8), stored = e.le(8), raw = e.le(8);
    const auto crc = e.u32();
    if (offset > data.size() || stored > data.size() - offset) sgpkBroken();
    if (type != 1 && type != 2 && type != 4 && type != 6 && type != 7) continue; // entities: not needed
    const auto blob = data.subspan(std::size_t(offset), std::size_t(stored));
    if (crc32(blob) != crc) throw LoadError("SGPK 文件已损坏（第 " + std::to_string(i + 1) + " 段校验失败）");
    auto out = raw == 0 ? std::optional<std::vector<std::uint8_t>>(std::vector<std::uint8_t>{})
                        : assets::inflateRaw(blob, raw, kMaxUnpacked);
    if (!out || out->size() != raw) throw LoadError("SGPK 解压失败（文件损坏或太大）");
    if (type == 1) manifest = std::move(out);
    else if (type == 2) palette = std::move(out);
    else if (type == 4) packs.push_back(std::move(*out));
    else if (type == 6) liquid = std::move(out);
    else entities = std::move(out);
  }
  if (!manifest || !palette) throw LoadError("SGPK 缺少结构清单或方块列表");
  auto structures = sgpkManifest(*manifest);
  auto palettes = sgpkPalettes(*palette);
  if (structures.empty()) throw LoadError("SGPK 里没有结构");
  if (palettes.size() != structures.size()) sgpkBroken();
  for (std::size_t i = 0; i < structures.size(); i++) structures[i].palette = std::move(palettes[i]);
  if (liquid) {
    Cursor c(*liquid);
    for (auto &s : structures)
      for (auto n = c.u32(); n > 0; n--) {
        const auto cell = c.varint(), id = c.varint();
        s.liquids.emplace_back(cell, id);
      }
    if (!c.done()) sgpkBroken();
  }
  if (entities) {
    Cursor c(*entities);
    for (auto &s : structures)
      for (auto n = c.u32(); n > 0; n--) {
        const auto cell = c.varint();
        s.entities.emplace_back(cell, c.bytes(c.varint()));
      }
    if (!c.done()) sgpkBroken();
  }

  // Several structures go into one, each at its own corner, like Litematica regions.
  std::array<std::int64_t, 3> lo{INT_MAX, INT_MAX, INT_MAX}, hi{INT_MIN, INT_MIN, INT_MIN};
  for (const auto &st : structures)
    for (int a = 0; a < 3; a++) {
      lo[a] = std::min<std::int64_t>(lo[a], st.min[a]);
      hi[a] = std::max<std::int64_t>(hi[a], std::int64_t(st.min[a]) + st.size[a]);
    }
  for (int a = 0; a < 3; a++)
    if (hi[a] - lo[a] > 100000) throw LoadError("SGPK 里的结构相隔太远");

  // Bedrock names and typed states (what its .mcstructure converter writes as is), or Java names and properties.
  bool bedrock = flags & kSgpkBedrockPalette;
  for (const auto &st : structures)
    for (const auto &item : st.palette)
      for (const auto &state : item.states)
        if (state.type != 8 || state.key.find(':') != std::string::npos) bedrock = true;

  McStructure s;
  if (!bedrock) s.javaFormat = "SGPK";
  s.size = {int(hi[0] - lo[0]), int(hi[1] - lo[1]), int(hi[2] - lo[2])};
  if (lo[0] || lo[1] || lo[2]) s.worldOrigin = std::array<int, 3>{int(lo[0]), int(lo[1]), int(lo[2])}; // saved here
  checkSize(s.size);
  s.blocks.assign(std::size_t(s.size.volume()), McStructure::kVoid);
  Builder b(s);

  for (const auto &st : structures) {
    std::vector<std::int32_t> map(st.palette.size());
    std::vector<char> wet(st.palette.size());
    for (std::size_t i = 0; i < st.palette.size(); i++) { // 0 is the default: air, as in a .litematic
      const auto &item = st.palette[i];
      if (bedrock) {
        BlockSpec spec;
        spec.name = item.name;
        for (const auto &state : item.states) {
          if (state.type == 8) {
            spec.states.emplace(state.key, state.value);
            continue;
          }
          std::int64_t v = 0;
          const auto *end = state.value.data() + state.value.size();
          if (std::from_chars(state.value.data(), end, v).ptr != end) sgpkBroken();
          spec.states.emplace(state.key, std::int32_t(v));
        }
        map[i] = b.addBedrock(std::move(spec));
      } else {
        JavaBlock java;
        java.name = item.name.find(':') == std::string::npos ? "minecraft:" + item.name : item.name;
        for (const auto &state : item.states) java.props.emplace(state.key, state.value);
        bool w = false;
        map[i] = b.add(java, &w);
        wet[i] = w;
      }
    }
    const int ox = int(st.min[0] - lo[0]), oy = int(st.min[1] - lo[1]), oz = int(st.min[2] - lo[2]);
    auto put = [&](int x, int y, int z, std::uint32_t id) {
      if (id >= map.size()) return;
      b.set(s.index(ox + x, oy + y, oz + z), map[id], wet[id]);
    };
    const std::uint64_t sy = std::uint64_t(st.size[1]), sz = std::uint64_t(st.size[2]);
    const std::uint64_t volume = std::uint64_t(st.size[0]) * sy * sz;
    if (st.flat) {
      auto c = sgpkRecord(packs, st.flatPack, st.flatOffset);
      if (c.u8() != 5) sgpkBroken();
      sgpkUnpack(c, volume, c.u8(), [&](std::uint64_t i, std::uint32_t v) {
        put(int(i / (sy * sz)), int(i / sz % sy), int(i % sz), v);
      });
    }
    for (const auto &ch : st.chunks) {
      int dx = 0, dy = 0, dz = 0;
      const auto ids = sgpkChunk(sgpkRecord(packs, ch.pack, ch.offset), dx, dy, dz);
      const std::int64_t bx = ch.cx * 16 - st.min[0], by = ch.cy * 16 - st.min[1], bz = ch.cz * 16 - st.min[2];
      const std::int64_t xs = std::max<std::int64_t>(0, -bx), ys = std::max<std::int64_t>(0, -by),
                         zs = std::max<std::int64_t>(0, -bz);
      std::size_t cell = 0;
      for (std::int64_t y = ys; y < ys + dy; y++)
        for (std::int64_t z = zs; z < zs + dz; z++)
          for (std::int64_t x = xs; x < xs + dx; x++) {
            const auto id = ids[cell++];
            const auto wx = bx + x, wy = by + y, wz = bz + z;
            if (wx < 0 || wy < 0 || wz < 0 || wx >= st.size[0] || wy >= st.size[1] || wz >= st.size[2]) sgpkBroken();
            put(int(wx), int(wy), int(wz), id);
          }
    }
    for (const auto &[cell, id] : st.liquids) {
      if (cell >= volume || id == 0 || id >= map.size()) continue;
      b.setExtra(s.index(ox + int(cell / (sy * sz)), oy + int(cell / sz % sy), oz + int(cell % sz)), map[id]);
    }
    for (const auto &[cell, nbtBytes] : st.entities) {
      if (cell >= volume) continue;
      try {
        const auto root = nbt::parse(nbtBytes, nbt::Endian::Big);
        if (const Compound *c = root.tag ? root.tag->asCompound() : nullptr)
          b.blockEntity(s.index(ox + int(cell / (sy * sz)), oy + int(cell / sz % sy), oz + int(cell % sz)), *c);
      } catch (const nbt::ParseError &) { // one bad block entity: skipped
      }
    }
  }
  b.finish();
  return s;
}

namespace {

McStructure loadAny(const std::filesystem::path &path) {
  auto ext = path.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
  if (ext == ".mcstructure") return loadMcStructure(path);
  auto raw = readFile(path);
  const bool gzip = raw.size() >= 2 && raw[0] == 0x1f && raw[1] == 0x8b;
  const bool sgpk = raw.size() >= 4 && std::equal(raw.begin(), raw.begin() + 4, "SGPK");
  const auto data = gunzipIfNeeded(std::move(raw));
  if (ext == ".litematic") return parseLitematic(data);
  if (ext == ".schem" || ext == ".schematic") return parseSpongeSchematic(data);
  if (ext == ".nbt") return parseJavaNbtStructure(data);
  if (ext == ".sgpk") return parseSgpk(data);
  // Another extension: whichever format reads it. Bedrock's little-endian NBT first (never gzipped).
  if (sgpk) return parseSgpk(data);
  if (!gzip) try {
      return parseMcStructure(data);
    } catch (const std::exception &) {
    }
  for (auto parse : {parseLitematic, parseSpongeSchematic, parseJavaNbtStructure}) try {
      return parse(data);
    } catch (const std::exception &) {
    }
  throw LoadError("认不出这个文件是哪种结构（支持 .mcstructure / .litematic / .schem / .nbt / .sgpk）");
}

} // namespace

McStructure loadStructure(const std::filesystem::path &path) {
  auto s = loadAny(path);
  for (auto &b : s.palette) upgradeBedrockBlock(b); // a file from an older game: today's names
  joinDoorHalves(s);
  fillStairCorners(s);
  pairUnsaidChests(s);
  splitByBlockEntity(s);
  return s;
}

} // namespace lamium::schematic
