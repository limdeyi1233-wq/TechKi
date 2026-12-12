#include "schematic/McStructure.h"

#include <cstdlib>
#include <fstream>

#include "nbt/Nbt.h"
#include "schematic/BlockEntities.h"
#include "schematic/Entities.h"

namespace lamium::schematic {

using nbt::Compound;
using nbt::List;
using nbt::Tag;
using nbt::TagType;

bool McStructure::expectsBlock(int x, int y, int z) const {
  auto i = at(x, y, z);
  if (i < 0 || std::size_t(i) >= palette.size()) return false;
  const auto &b = palette[std::size_t(i)];
  return !b.isAir() && !b.isVoid();
}

std::int64_t McStructure::blockCount() const {
  std::vector<bool> solid(palette.size());
  for (std::size_t i = 0; i < palette.size(); i++) solid[i] = !palette[i].isAir() && !palette[i].isVoid();
  std::int64_t n = 0;
  for (auto i : blocks)
    if (i >= 0 && std::size_t(i) < solid.size() && solid[std::size_t(i)]) n++;
  return n;
}

namespace {

const Compound &requireCompound(const Compound &c, std::string_view name) {
  const Tag *t = c.find(name);
  const Compound *r = t ? t->asCompound() : nullptr;
  if (!r) throw LoadError("missing compound \"" + std::string(name) + "\"");
  return *r;
}

const List &requireList(const Compound &c, std::string_view name) {
  const Tag *t = c.find(name);
  const List *r = t ? t->asList() : nullptr;
  if (!r) throw LoadError("missing list \"" + std::string(name) + "\"");
  return *r;
}

StateMap readStates(const Compound *states) {
  StateMap out;
  if (!states) return out;
  for (const auto &[name, tag] : states->entries) {
    if (const auto *s = tag->asString()) {
      out.emplace(name, *s);
    } else {
      out.emplace(name, static_cast<std::int32_t>(tag->asInt()));
    }
  }
  return out;
}

} // namespace

std::string writeMcStructure(const StructureOut &s) {
  using nbt::TagType;
  nbt::Writer w;
  w.intTag("format_version", 1);
  w.beginList("size", TagType::Int);
  w.intTag("", s.size.x);
  w.intTag("", s.size.y);
  w.intTag("", s.size.z);
  w.endList();
  w.beginCompound("structure");
  w.beginList("block_indices", TagType::List);
  w.beginList("", TagType::Int);
  for (const auto i : s.blocks) w.intTag("", i);
  w.endList();
  w.beginList("", TagType::Int);
  if (s.water.size() == s.blocks.size())
    for (const auto i : s.water) w.intTag("", i);
  else
    for (std::size_t i = 0; i < s.blocks.size(); i++) w.intTag("", McStructure::kVoid);
  w.endList();
  w.endList();
  w.beginList("entities", TagType::Compound);
  w.endList();
  w.beginCompound("palette");
  w.beginCompound("default");
  w.beginList("block_palette", TagType::Compound);
  for (const auto &entries : s.palette) {
    w.beginCompound("");
    w.raw(entries);
    w.endCompound();
  }
  w.endList();
  w.beginCompound("block_position_data");
  for (const auto &[cell, entries] : s.blockEntities) {
    w.beginCompound(std::to_string(cell));
    w.beginCompound("block_entity_data");
    w.raw(entries);
    w.endCompound();
    w.endCompound();
  }
  w.endCompound();
  w.endCompound(); // default
  w.endCompound(); // palette
  w.endCompound(); // structure
  w.beginList("structure_world_origin", TagType::Int);
  for (const auto v : s.origin) w.intTag("", v);
  w.endList();
  std::string out("\x0a\x00\x00", 3); // the root: a compound with an empty name
  out += w.finish();
  return out;
}

McStructure parseMcStructure(std::span<const std::uint8_t> data) {
  nbt::NamedRoot root;
  try {
    root = nbt::parse(data);
  } catch (const nbt::ParseError &e) {
    throw LoadError(std::string("not a valid .mcstructure: ") + e.what());
  }
  const Compound &top = *root.tag->asCompound();

  McStructure s;
  if (const Tag *v = top.find("format_version")) s.formatVersion = static_cast<std::int32_t>(v->asInt());

  const List &sizeList = requireList(top, "size");
  if (sizeList.size() != 3 || sizeList.elementType != TagType::Int) throw LoadError("bad size");
  s.size = {sizeList.ints[0], sizeList.ints[1], sizeList.ints[2]};
  if (s.size.x <= 0 || s.size.y <= 0 || s.size.z <= 0) throw LoadError("empty structure");
  if (s.size.volume() > McStructure::kMaxVolume) throw LoadError("structure too large");

  const Compound &structure = requireCompound(top, "structure");
  const List &layers = requireList(structure, "block_indices");
  if (layers.size() < 1 || layers.elementType != TagType::List) throw LoadError("bad block_indices");

  auto takeLayer = [&](std::size_t i) -> std::vector<std::int32_t> {
    const List *l = layers.items[i]->asList();
    if (!l) throw LoadError("bad block_indices layer");
    if (l->size() == 0) return {};
    if (l->elementType != TagType::Int || std::int64_t(l->ints.size()) != s.size.volume())
      throw LoadError("block_indices size does not match structure size");
    return l->ints;
  };
  s.blocks = takeLayer(0);
  if (s.blocks.empty()) throw LoadError("no blocks");
  if (layers.size() > 1) s.waterLayer = takeLayer(1);

  const Compound &paletteRoot = requireCompound(structure, "palette");
  const Compound &def = requireCompound(paletteRoot, "default");
  const List &blockPalette = requireList(def, "block_palette");
  s.palette.reserve(blockPalette.size());
  for (const auto &item : blockPalette.items) {
    const Compound *c = item->asCompound();
    if (!c) throw LoadError("bad palette entry");
    BlockSpec b;
    if (const Tag *n = c->find("name"); n && n->asString()) b.name = *n->asString();
    if (const Tag *st = c->find("states")) b.states = readStates(st->asCompound());
    if (const Tag *v = c->find("version")) b.version = static_cast<std::int32_t>(v->asInt());
    s.palette.push_back(std::move(b));
  }
  for (auto &i : s.blocks)
    if (i >= std::int32_t(s.palette.size())) i = McStructure::kVoid;
  // Block entities: {"<cell index>": {block_entity_data: {...}}}.
  if (const Tag *t = def.find("block_position_data"); t && t->asCompound())
    for (const auto &[key, tag] : t->asCompound()->entries) {
      const Compound *pos = tag->asCompound();
      const Tag *data = pos ? pos->find("block_entity_data") : nullptr;
      if (!data || !data->asCompound()) continue;
      char *end = nullptr;
      const auto cell = std::strtoull(key.c_str(), &end, 10);
      if (end == key.c_str() || *end || cell >= s.blocks.size()) continue;
      auto extra = readBlockEntity(*data->asCompound());
      if (!extra.empty()) s.blockExtras[cell] = std::move(extra);
    }
  // Entities: absolute positions; the structure's lowest corner was at structure_world_origin when it was saved.
  if (const Tag *t = structure.find("entities"); t && t->asList()) {
    std::array<double, 3> origin{};
    if (const Tag *o = top.find("structure_world_origin"))
      if (const List *l = o->asList(); l && l->elementType == TagType::Int && l->ints.size() == 3)
        origin = {double(l->ints[0]), double(l->ints[1]), double(l->ints[2])};
    for (const auto &e : t->asList()->items)
      if (const Compound *c = e->asCompound()) addEntity(s, *c, origin);
  }
  return s;
}

McStructure loadMcStructure(const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) throw LoadError("cannot open " + path.string());
  in.seekg(0, std::ios::end);
  auto len = in.tellg();
  if (len <= 0) throw LoadError("empty file");
  if (len > std::streamoff(512) * 1024 * 1024) throw LoadError("file too large");
  in.seekg(0);
  std::vector<std::uint8_t> data(static_cast<std::size_t>(len));
  in.read(reinterpret_cast<char *>(data.data()), len);
  if (!in) throw LoadError("read failed");
  return parseMcStructure(data);
}

} // namespace lamium::schematic
