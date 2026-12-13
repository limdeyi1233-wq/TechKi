#include "schematic/SgpkWriter.h"

#include "nbt/Nbt.h"
#include "schematic/JavaStructure.h"

#include <zlib.h>

#include <algorithm>
#include <bit>
#include <climits>
#include <cstring>
#include <numeric>
#include <span>

namespace lamium::schematic {

namespace {

using Bytes = std::vector<std::uint8_t>;

constexpr std::size_t kPackTarget = 1u << 20; // a pack's records before deflate, as the reference writer does

void putLe(Bytes &o, std::uint64_t v, int n) {
  for (int i = 0; i < n; i++) o.push_back(std::uint8_t(v >> (8 * i)));
}
void putU16(Bytes &o, std::uint16_t v) { putLe(o, v, 2); }
void putU32(Bytes &o, std::uint32_t v) { putLe(o, v, 4); }
void putU64(Bytes &o, std::uint64_t v) { putLe(o, v, 8); }
void putVarint(Bytes &o, std::uint64_t v) {
  for (; v >= 0x80; v >>= 7) o.push_back(std::uint8_t(v | 0x80));
  o.push_back(std::uint8_t(v));
}
std::size_t varintSize(std::uint64_t v) {
  std::size_t n = 1;
  for (; v >= 0x80; v >>= 7) n++;
  return n;
}
void putString(Bytes &o, std::string_view s) {
  const auto n = std::min<std::size_t>(s.size(), 0xFFFF);
  putU16(o, std::uint16_t(n));
  o.insert(o.end(), s.begin(), s.begin() + std::ptrdiff_t(n));
}
void putString(std::string &o, std::string_view s) {
  const auto n = std::min<std::size_t>(s.size(), 0xFFFF);
  o.push_back(char(n & 0xFF));
  o.push_back(char(n >> 8));
  o.append(s.substr(0, n));
}

std::uint64_t fnv(const Bytes &b) {
  std::uint64_t h = 1469598103934665603ull;
  for (const auto c : b) h = (h ^ c) * 1099511628211ull;
  return h;
}

std::uint32_t crcOf(const Bytes &b) {
  uLong c = crc32(0L, Z_NULL, 0);
  for (std::size_t at = 0; at < b.size();) { // crc32 takes an unsigned int length
    const auto n = std::min<std::size_t>(b.size() - at, 1u << 30);
    c = crc32(c, b.data() + at, uInt(n));
    at += n;
  }
  return std::uint32_t(c);
}

bool deflateRaw(const Bytes &in, Bytes &out) {
  z_stream z{};
  if (deflateInit2(&z, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK) return false;
  out.resize(deflateBound(&z, uLong(in.size())));
  z.next_in = const_cast<Bytef *>(in.data());
  z.avail_in = uInt(in.size());
  z.next_out = out.data();
  z.avail_out = uInt(out.size());
  const int r = deflate(&z, Z_FINISH);
  out.resize(z.total_out);
  deflateEnd(&z);
  return r == Z_STREAM_END;
}

/** A compound's entries (no End, the game's bytes) as a parsed tag. */
nbt::NamedRoot parseEntries(const std::string &entries) {
  std::string root("\x0A\x00\x00", 3);
  root += entries;
  root.push_back('\0');
  return nbt::parse(std::span(reinterpret_cast<const std::uint8_t *>(root.data()), root.size()), nbt::Endian::Little);
}

/** A palette entry of the game's (name, states, version) as SGPK keeps it: name, then typed states. */
std::string sgpkEntry(const std::string &gameEntries, bool &air) {
  const auto root = parseEntries(gameEntries);
  const nbt::Compound *c = root.tag ? root.tag->asCompound() : nullptr;
  const nbt::Tag *nameTag = c ? c->find("name") : nullptr;
  const std::string *name = nameTag ? nameTag->asString() : nullptr;
  if (!name || name->empty()) throw nbt::ParseError("palette entry without a name");
  air = *name == "minecraft:air";
  std::string out;
  putString(out, *name);
  std::string states;
  std::uint16_t n = 0;
  if (const nbt::Tag *st = c->find("states"); st && st->asCompound())
    for (const auto &[key, t] : st->asCompound()->entries) {
      std::uint8_t type;
      std::string value;
      switch (t->type) { // the NBT tag type: what the reference writer keeps
      case nbt::TagType::Byte: type = 1, value = std::to_string(int(std::get<std::int8_t>(t->value))); break;
      case nbt::TagType::Short: type = 2, value = std::to_string(std::get<std::int16_t>(t->value)); break;
      case nbt::TagType::Int: type = 3, value = std::to_string(std::get<std::int32_t>(t->value)); break;
      case nbt::TagType::Long: type = 4, value = std::to_string(std::get<std::int64_t>(t->value)); break;
      case nbt::TagType::String: type = 8, value = std::get<std::string>(t->value); break;
      default: continue;
      }
      putString(states, key);
      states.push_back(char(type));
      putString(states, value);
      n++;
    }
  out.push_back(char(n & 0xFF));
  out.push_back(char(n >> 8));
  return out + states;
}

/**
 * One chunk's record: ids in y, z, x order. One value: mode 0; else a table of the ids it has and either runs
 * (mode 2) or bit-packed table indices (mode 1), whichever is smaller. lut: room for every id.
 */
void encodeChunk(const std::vector<std::uint32_t> &ids, int dx, int dy, int dz, std::vector<std::uint16_t> &lut,
                 std::vector<std::uint32_t> &table, Bytes &rec) {
  rec.assign({0, std::uint8_t(dx), std::uint8_t(dy), std::uint8_t(dz)});
  const auto first = ids[0];
  if (std::all_of(ids.begin(), ids.end(), [&](std::uint32_t v) { return v == first; })) {
    putU32(rec, first);
    return;
  }
  table.assign(ids.begin(), ids.end());
  std::sort(table.begin(), table.end());
  table.erase(std::unique(table.begin(), table.end()), table.end());
  std::size_t tableBytes = 0;
  for (std::size_t i = 0; i < table.size(); i++) {
    lut[table[i]] = std::uint16_t(i);
    tableBytes += varintSize(table[i]);
  }
  std::size_t runBytes = 0;
  for (std::size_t i = 0; i < ids.size();) {
    std::size_t j = i + 1;
    while (j < ids.size() && ids[j] == ids[i]) j++;
    runBytes += varintSize(j - i) + varintSize(lut[ids[i]]);
    i = j;
  }
  const unsigned width = unsigned(std::bit_width(table.size() - 1));
  const std::size_t packedBytes = 1 + (ids.size() * width + 7) / 8;
  const bool runs = runBytes < packedBytes;
  rec[0] = runs ? 2 : 1;
  rec.reserve(4 + 2 + tableBytes + std::min(runBytes, packedBytes));
  putU16(rec, std::uint16_t(table.size()));
  for (const auto t : table) putVarint(rec, t);
  if (runs) {
    for (std::size_t i = 0; i < ids.size();) {
      std::size_t j = i + 1;
      while (j < ids.size() && ids[j] == ids[i]) j++;
      putVarint(rec, j - i);
      putVarint(rec, lut[ids[i]]);
      i = j;
    }
    return;
  }
  rec.push_back(std::uint8_t(width));
  std::uint64_t acc = 0;
  unsigned bits = 0;
  for (const auto v : ids) { // low bits first
    acc |= std::uint64_t(lut[v]) << bits;
    bits += width;
    for (; bits >= 8; bits -= 8, acc >>= 8) rec.push_back(std::uint8_t(acc));
  }
  if (bits) rec.push_back(std::uint8_t(acc));
}

int floorDiv16(int v) { return v >= 0 ? v / 16 : -((15 - v) / 16); }

} // namespace

SgpkWriter::SgpkWriter(std::filesystem::path scratch, std::string name, std::array<int, 3> origin, Size size)
    : mScratchPath(std::move(scratch)), mName(std::move(name)), mOrigin(origin), mSize(size) {
  if (size.x <= 0 || size.y <= 0 || size.z <= 0) {
    fail("选区是空的");
    return;
  }
  if (size.x > 100000 || size.y > 100000 || size.z > 100000) {
    fail("选区一边超过 10 万格");
    return;
  }
  const int ext[3] = {size.x, size.y, size.z};
  for (int a = 0; a < 3; a++) {
    mChunk0[std::size_t(a)] = floorDiv16(origin[std::size_t(a)]);
    mChunks[std::size_t(a)] = floorDiv16(origin[std::size_t(a)] + ext[a] - 1) - mChunk0[std::size_t(a)] + 1;
  }
  mRefs.assign(std::size_t(mChunks[0]) * std::size_t(mChunks[1]) * std::size_t(mChunks[2]), {UINT32_MAX, 0});
  std::string air;
  putString(air, "minecraft:air");
  air.append(2, '\0');
  mIds.emplace(air, 0);
  mEntries.push_back(std::move(air));
  mScratch.open(mScratchPath, std::ios::binary | std::ios::trunc);
  if (!mScratch) fail("写不了临时文件 " + mScratchPath.string());
}

SgpkWriter::~SgpkWriter() {
  if (mScratch.is_open()) mScratch.close();
  std::error_code ec;
  std::filesystem::remove(mScratchPath, ec);
}

bool SgpkWriter::fail(std::string why) {
  if (mError.empty()) mError = std::move(why);
  return false;
}

bool SgpkWriter::seal() {
  if (!mError.empty()) return false;
  if (mPack.empty()) return true;
  Bytes z;
  if (!deflateRaw(mPack, z)) return fail("压缩失败");
  mScratch.write(reinterpret_cast<const char *>(z.data()), std::streamsize(z.size()));
  if (!mScratch) return fail("写不了临时文件（存储满了？）");
  mPacks.push_back({mPackFirst, mScratchSize, z.size(), mPack.size(), crcOf(z)});
  mScratchSize += z.size();
  mPack.clear();
  mSeen.clear();
  return true;
}

void SgpkWriter::emit(const Bytes &rec, std::array<int, 3> at, std::size_t chunk) {
  const auto h = fnv(rec);
  std::uint32_t found = UINT32_MAX; // the same record earlier in the pack: a reference to it (mode 4)
  if (const auto it = mSeen.find(h); it != mSeen.end())
    for (const auto off : it->second)
      if (off + rec.size() <= mPack.size() && std::memcmp(mPack.data() + off, rec.data(), rec.size()) == 0) {
        found = off;
        break;
      }
  const std::size_t need = found == UINT32_MAX ? rec.size() : 1 + varintSize(found);
  if (!mPack.empty() && mPack.size() + need > kPackTarget) {
    if (!seal()) return;
    found = UINT32_MAX;
  }
  if (mPack.empty()) mPackFirst = at;
  const auto off = std::uint32_t(mPack.size());
  if (found != UINT32_MAX) {
    mPack.push_back(4);
    putVarint(mPack, found);
  } else {
    mSeen[h].push_back(off);
    mPack.insert(mPack.end(), rec.begin(), rec.end());
  }
  mRefs[chunk] = {std::uint32_t(mPacks.size()), off};
  mChunksDone++;
}

bool SgpkWriter::add(const StructureOut &piece) {
  if (!mError.empty()) return false;
  const int sx = piece.size.x, sy = piece.size.y, sz = piece.size.z;
  const std::size_t volume = std::size_t(piece.size.volume());
  if (sx <= 0 || sy <= 0 || sz <= 0 || piece.blocks.size() != volume) return fail("内部错误：这块的大小不对");
  const int p0[3] = {piece.origin[0], piece.origin[1], piece.origin[2]};
  const int p1[3] = {p0[0] + sx - 1, p0[1] + sy - 1, p0[2] + sz - 1};
  const int b1[3] = {mOrigin[0] + mSize.x - 1, mOrigin[1] + mSize.y - 1, mOrigin[2] + mSize.z - 1};
  for (int a = 0; a < 3; a++)
    if (p0[a] < mOrigin[std::size_t(a)] || p1[a] > b1[a]) return fail("内部错误：这块不在选区里");

  // The piece's palette: the file's ids (one palette for the file), air the default.
  std::vector<std::uint32_t> remap(piece.palette.size(), 0);
  for (std::size_t k = 0; k < piece.palette.size(); k++) {
    bool air = false;
    std::string entry;
    try {
      entry = sgpkEntry(piece.palette[k], air);
    } catch (const std::exception &) {
      return fail("有方块的存档数据读不懂");
    }
    if (air) continue;
    const auto [it, added] = mIds.emplace(std::move(entry), std::uint32_t(mEntries.size()));
    if (added) mEntries.push_back(it->first);
    remap[k] = it->second;
  }
  const auto idAt = [&](std::size_t i) -> std::uint32_t {
    const auto v = piece.blocks[i];
    return v < remap.size() ? remap[v] : 0; // kNone: the default
  };

  // Chunks, in the order readers walk them. A pack holds one layer of the piece (one row of it when the piece is
  // not the box's whole width), so the packs can be put in that order across pieces.
  const bool wholeWidth = sx == mSize.x;
  std::vector<std::uint16_t> lut(mEntries.size());
  std::vector<std::uint32_t> ids, table;
  Bytes rec;
  if (!seal()) return false;
  int lastCy = INT_MIN, lastCz = INT_MIN;
  for (int cy = floorDiv16(p0[1]); cy <= floorDiv16(p1[1]); cy++)
    for (int cz = floorDiv16(p0[2]); cz <= floorDiv16(p1[2]); cz++)
      for (int cx = floorDiv16(p0[0]); cx <= floorDiv16(p1[0]); cx++) {
        const int c[3] = {cx, cy, cz};
        int lo[3], hi[3];
        for (int a = 0; a < 3; a++) {
          lo[a] = std::max(c[a] * 16, p0[a]);
          hi[a] = std::min(c[a] * 16 + 15, p1[a]);
          // The chunk's part of the box must all be in this piece.
          if (std::max(c[a] * 16, mOrigin[std::size_t(a)]) != lo[a] || std::min(c[a] * 16 + 15, b1[a]) != hi[a])
            return fail("内部错误：分块没对齐区块");
        }
        const std::size_t chunk =
            (std::size_t(cy - mChunk0[1]) * std::size_t(mChunks[2]) + std::size_t(cz - mChunk0[2])) *
                std::size_t(mChunks[0]) +
            std::size_t(cx - mChunk0[0]);
        if (mRefs[chunk][0] != UINT32_MAX) return fail("内部错误：同一个区块存了两次");
        const int dx = hi[0] - lo[0] + 1, dy = hi[1] - lo[1] + 1, dz = hi[2] - lo[2] + 1;
        ids.resize(std::size_t(dx) * std::size_t(dy) * std::size_t(dz));
        std::size_t n = 0;
        for (int y = lo[1]; y <= hi[1]; y++)
          for (int z = lo[2]; z <= hi[2]; z++) {
            const std::size_t row = (std::size_t(y - p0[1]) * std::size_t(sz) + std::size_t(z - p0[2]));
            for (int x = lo[0]; x <= hi[0]; x++) {
              const auto id = idAt(std::size_t(x - p0[0]) * std::size_t(sy) * std::size_t(sz) + row);
              mNonDefault += id != 0;
              ids[n++] = id;
            }
          }
        encodeChunk(ids, dx, dy, dz, lut, table, rec);
        if (!mPack.empty() && (cy != lastCy || (!wholeWidth && cz != lastCz)) && !seal()) return false;
        lastCy = cy, lastCz = cz;
        emit(rec, {cy, cz, cx}, chunk);
        if (!mError.empty()) return false;
      }
  if (!seal()) return false;

  // Cells in the whole box: x * SY * SZ + y * SZ + z.
  const std::uint64_t SY = std::uint64_t(mSize.y), SZ = std::uint64_t(mSize.z);
  const auto boxCell = [&](std::uint64_t lx, std::uint64_t ly, std::uint64_t lz) {
    return (lx + std::uint64_t(p0[0] - mOrigin[0])) * SY * SZ + (ly + std::uint64_t(p0[1] - mOrigin[1])) * SZ +
           lz + std::uint64_t(p0[2] - mOrigin[2]);
  };
  if (piece.water.size() == volume)
    for (std::size_t i = 0; i < volume; i++) {
      const auto w = piece.water[i];
      if (w >= remap.size() || remap[w] == 0) continue;
      putVarint(mLiquid, boxCell(i / (std::size_t(sy) * std::size_t(sz)), i / std::size_t(sz) % std::size_t(sy),
                                 i % std::size_t(sz)));
      putVarint(mLiquid, remap[w]);
      mLiquidCount++;
    }
  for (const auto &[cell, entries] : piece.blockEntities) {
    if (cell < 0 || std::size_t(cell) >= volume) continue;
    std::string nbtBytes; // big-endian, a named root compound: what the reference tools read
    try {
      const auto root = parseEntries(entries);
      if (!root.tag) continue;
      nbt::Writer w(nbt::Endian::Big);
      w.tag("", *root.tag);
      nbtBytes = w.bytes();
    } catch (const std::exception &) {
      continue;
    }
    const auto i = std::size_t(cell);
    putVarint(mEntities, boxCell(i / (std::size_t(sy) * std::size_t(sz)), i / std::size_t(sz) % std::size_t(sy),
                                 i % std::size_t(sz)));
    putVarint(mEntities, nbtBytes.size());
    mEntities.insert(mEntities.end(), nbtBytes.begin(), nbtBytes.end());
    mEntityCount++;
  }
  return true;
}

bool SgpkWriter::finish(const std::filesystem::path &path) {
  if (!seal()) return false;
  if (mChunksDone != mRefs.size()) return fail("还有区块没存");
  mScratch.close();
  if (mScratch.fail()) return fail("写不了临时文件（存储满了？）");

  // Packs in the order of their chunks; the manifest then only goes forward.
  std::vector<std::uint32_t> order(mPacks.size()), rank(mPacks.size());
  std::iota(order.begin(), order.end(), 0u);
  std::stable_sort(order.begin(), order.end(),
                   [&](std::uint32_t a, std::uint32_t b) { return mPacks[a].first < mPacks[b].first; });
  for (std::uint32_t k = 0; k < order.size(); k++) rank[order[k]] = k;

  Bytes manifest;
  putU16(manifest, 1); // version 1.1
  putU16(manifest, 1);
  putU16(manifest, 1); // one structure
  putString(manifest, mName);
  for (const int v : mOrigin) putU32(manifest, std::uint32_t(v));
  for (const int v : {mSize.x, mSize.y, mSize.z}) putU32(manifest, std::uint32_t(v));
  putU64(manifest, mNonDefault);
  manifest.push_back(0); // chunked, not one flat record
  putU32(manifest, std::uint32_t(mRefs.size()));
  const std::size_t bits = mRefs.size(); // every chunk of the grid is in the box
  Bytes bitmap((bits + 7) / 8, 0xFF);
  if (bits % 8) bitmap.back() = std::uint8_t((1u << (bits % 8)) - 1);
  manifest.insert(manifest.end(), bitmap.begin(), bitmap.end());
  std::uint32_t prevPack = 0, prevOff = 0;
  for (const auto &ref : mRefs) {
    const auto p = rank[ref[0]], off = ref[1];
    if (p < prevPack || (p == prevPack && off < prevOff)) return fail("内部错误：区块顺序不对");
    if (p == prevPack) {
      putVarint(manifest, 0);
      putVarint(manifest, off - prevOff);
    } else {
      putVarint(manifest, p - prevPack);
      putVarint(manifest, off);
    }
    prevPack = p, prevOff = off;
  }

  Bytes palette;
  putU32(palette, std::uint32_t(mEntries.size()));
  const std::string *prev = nullptr;
  for (const auto &e : mEntries) { // each after what it shares with the one before
    std::size_t common = 0;
    if (prev)
      while (common < prev->size() && common < e.size() && (*prev)[common] == e[common]) common++;
    putVarint(palette, common);
    putVarint(palette, e.size() - common);
    palette.insert(palette.end(), e.begin() + std::ptrdiff_t(common), e.end());
    prev = &e;
  }

  struct Small {
    std::uint32_t type;
    Bytes raw, stored;
  };
  std::vector<Small> small;
  small.push_back({1, std::move(manifest), {}});
  small.push_back({2, std::move(palette), {}});
  if (mLiquidCount) {
    Bytes b;
    putU32(b, mLiquidCount);
    b.insert(b.end(), mLiquid.begin(), mLiquid.end());
    small.push_back({6, std::move(b), {}});
  }
  if (mEntityCount) {
    Bytes b;
    putU32(b, mEntityCount);
    b.insert(b.end(), mEntities.begin(), mEntities.end());
    small.push_back({7, std::move(b), {}});
  }
  for (auto &s : small)
    if (!deflateRaw(s.raw, s.stored)) return fail("压缩失败");

  const std::uint64_t sections = small.size() + mPacks.size();
  const std::uint64_t dataAt = 64 + 40 * sections;
  Bytes table;
  std::uint64_t at = dataAt;
  const auto entry = [&](std::uint32_t type, std::uint64_t offset, std::uint64_t stored, std::uint64_t raw,
                         std::uint32_t crc) {
    putU32(table, type);
    putU32(table, 0);
    putU64(table, offset);
    putU64(table, stored);
    putU64(table, raw);
    putU32(table, crc);
    putU32(table, 0);
  };
  for (const auto &s : small) {
    entry(s.type, at, s.stored.size(), s.raw.size(), crcOf(s.stored));
    at += s.stored.size();
  }
  const std::uint64_t packsAt = at;
  for (const auto k : order) {
    const auto &p = mPacks[k];
    entry(4, packsAt + p.offset, p.stored, p.raw, p.crc);
  }
  mFileSize = packsAt + mScratchSize;

  Bytes header;
  header.insert(header.end(), {'S', 'G', 'P', 'K'});
  putU16(header, 1);
  putU16(header, 1);
  putU32(header, 64);
  putU32(header, kSgpkBedrockPalette); // flags
  putU64(header, mFileSize);
  putU32(header, std::uint32_t(sections));
  putU32(header, 0);
  putU64(header, dataAt); // the manifest: the first section
  putU64(header, small[0].stored.size());
  putU32(header, 0); // crc, below
  putU32(header, 0);
  putU64(header, 0);
  const auto crc = std::uint32_t(crc32(crc32(0L, Z_NULL, 0), header.data(), 60));
  for (int i = 0; i < 4; i++) header[std::size_t(48 + i)] = std::uint8_t(crc >> (8 * i));

  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) return fail("写不了文件 " + path.string());
  const auto write = [&](const Bytes &b) { out.write(reinterpret_cast<const char *>(b.data()), std::streamsize(b.size())); };
  write(header);
  write(table);
  for (const auto &s : small) write(s.stored);
  std::ifstream in(mScratchPath, std::ios::binary);
  std::vector<char> buf(1u << 20);
  std::uint64_t copied = 0;
  while (in && out) {
    in.read(buf.data(), std::streamsize(buf.size()));
    const auto n = in.gcount();
    if (n <= 0) break;
    out.write(buf.data(), n);
    copied += std::uint64_t(n);
  }
  out.close();
  if (copied != mScratchSize || out.fail()) return fail("写不了文件（存储满了？）");
  return true;
}

} // namespace lamium::schematic
