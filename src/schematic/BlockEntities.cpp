#include "schematic/BlockEntities.h"

#include <algorithm>
#include <array>

namespace lamium::schematic {

using nbt::Compound;
using nbt::List;
using nbt::Tag;

namespace {

constexpr std::array<std::string_view, 16> kDyes = {
    "white", "orange", "magenta", "light_blue", "yellow", "lime", "pink", "gray",
    "light_gray", "cyan", "purple", "blue", "brown", "green", "red", "black"};

const Compound *compoundAt(const Compound &c, std::string_view name) {
  const Tag *t = c.find(name);
  return t ? t->asCompound() : nullptr;
}

const List *listAt(const Compound &c, std::string_view name) {
  const Tag *t = c.find(name);
  return t ? t->asList() : nullptr;
}

std::string stringAt(const Compound &c, std::string_view name) {
  const Tag *t = c.find(name);
  const auto *s = t ? t->asString() : nullptr;
  return s ? *s : std::string();
}

std::int64_t intAt(const Compound &c, std::string_view name, std::int64_t fallback) {
  const Tag *t = c.find(name);
  return t ? t->asInt(fallback) : fallback;
}

void addItem(BlockExtra &out, std::string id, std::int64_t count) {
  if (id.empty() || count <= 0) return;
  if (id.find(':') == std::string::npos) id = "minecraft:" + id;
  if (id == "minecraft:air") return;
  for (auto &[name, n] : out.items)
    if (name == id) {
      n += count;
      return;
    }
  out.items.emplace_back(std::move(id), count);
}

void readItems(BlockExtra &out, const List *items, int depth);

/** One item stack: Bedrock {Name, Count, tag{Items}}, Java {id, Count / count, tag{BlockEntityTag{Items}} or
 *  components{"minecraft:container": [{slot, item}]}}. Boxes' contents are counted too. */
void readItem(BlockExtra &out, const Compound &item, int depth) {
  std::string id = stringAt(item, "Name");
  if (id.empty()) id = stringAt(item, "id");
  const auto count = item.find("Count") ? intAt(item, "Count", 1) : intAt(item, "count", 1);
  addItem(out, id, count);
  if (depth >= 2) return;
  for (int k = 0; k < count && k < 64; k++) { // every box in the stack (boxes do not stack, but be safe)
    if (const Compound *tag = compoundAt(item, "tag")) {
      readItems(out, listAt(*tag, "Items"), depth + 1);
      if (const Compound *bet = compoundAt(*tag, "BlockEntityTag")) readItems(out, listAt(*bet, "Items"), depth + 1);
    }
    if (const Compound *comp = compoundAt(item, "components"))
      if (const List *slots = listAt(*comp, "minecraft:container"))
        for (const auto &s : slots->items)
          if (const Compound *sc = s->asCompound())
            if (const Compound *inner = compoundAt(*sc, "item")) readItem(out, *inner, depth + 1);
  }
}

void readItems(BlockExtra &out, const List *items, int depth) {
  if (!items) return;
  for (const auto &t : items->items)
    if (const Compound *c = t->asCompound()) readItem(out, *c, depth);
}

/** Lines of one side of a sign: Bedrock {Text}, Java {messages: [json x4]}. */
std::string signSide(const Compound *side) {
  if (!side) return {};
  if (const Tag *t = side->find("Text"); t && t->asString()) return *t->asString();
  std::string out;
  if (const List *m = listAt(*side, "messages"))
    for (std::size_t i = 0; i < m->items.size(); i++) {
      if (i) out += '\n';
      if (const auto *s = m->items[i]->asString()) out += plainText(*s);
    }
  return out;
}

/** Drops empty lines at the ends; empty when there is no text at all. */
std::string trimLines(std::string s) {
  while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back();
  std::size_t b = 0;
  while (b < s.size() && (s[b] == '\n' || s[b] == ' ')) b++;
  return s.substr(b);
}

/** A JSON string literal starting at s[i] == '"'; i ends after the closing quote. */
std::string jsonString(std::string_view s, std::size_t &i) {
  std::string out;
  for (i++; i < s.size() && s[i] != '"'; i++) {
    if (s[i] != '\\' || i + 1 >= s.size()) {
      out += s[i];
      continue;
    }
    const char e = s[++i];
    switch (e) {
    case 'n': out += '\n'; break;
    case 't': out += ' '; break;
    case 'u': {
      if (i + 4 >= s.size()) return out;
      unsigned cp = 0;
      for (int k = 1; k <= 4; k++) {
        const char h = s[i + k];
        cp = cp * 16 + unsigned(h >= 'a' ? h - 'a' + 10 : h >= 'A' ? h - 'A' + 10 : h - '0');
      }
      i += 4;
      if (cp < 0x80) out += char(cp);
      else if (cp < 0x800) out += char(0xC0 | (cp >> 6)), out += char(0x80 | (cp & 63));
      else out += char(0xE0 | (cp >> 12)), out += char(0x80 | ((cp >> 6) & 63)), out += char(0x80 | (cp & 63));
      break;
    }
    default: out += e;
    }
  }
  i++;
  return out;
}

} // namespace

std::string plainText(std::string_view json) {
  std::size_t b = 0;
  while (b < json.size() && json[b] == ' ') b++;
  if (b >= json.size()) return {};
  if (json[b] == '"') return jsonString(json, b);
  if (json[b] != '{' && json[b] != '[') return std::string(json);
  // Every "text" value, in order (extra parts follow the main one).
  std::string out;
  for (std::size_t i = b; i < json.size(); i++) {
    if (json[i] != '"') continue;
    const auto key = jsonString(json, i);
    std::size_t j = i;
    while (j < json.size() && json[j] == ' ') j++;
    if (j < json.size() && json[j] == ':') {
      j++;
      while (j < json.size() && json[j] == ' ') j++;
      if (j < json.size() && json[j] == '"') {
        const auto value = jsonString(json, j);
        if (key == "text") out += value;
        i = j - 1;
        continue;
      }
    }
    i--;
  }
  return out;
}

BlockExtra readBlockEntity(const Compound &c) {
  BlockExtra out;
  readItems(out, listAt(c, "Items"), 0);
  for (const char *one : {"RecordItem", "book", "Book", "item"}) // jukebox, lectern, decorated pot
    if (const Compound *item = compoundAt(c, one)) readItem(out, *item, 0);
  // Signs: Bedrock FrontText/BackText {Text} (older: Text), Java front_text/back_text (older: Text1..Text4).
  std::string front = signSide(compoundAt(c, "FrontText"));
  if (front.empty()) front = signSide(compoundAt(c, "front_text"));
  if (front.empty()) front = stringAt(c, "Text");
  if (front.empty() && c.find("Text1"))
    for (int i = 1; i <= 4; i++) front += (i > 1 ? "\n" : "") + plainText(stringAt(c, "Text" + std::to_string(i)));
  std::string back = signSide(compoundAt(c, "BackText"));
  if (back.empty()) back = signSide(compoundAt(c, "back_text"));
  front = trimLines(std::move(front));
  back = trimLines(std::move(back));
  out.text = front;
  if (!back.empty()) out.text += (front.empty() ? "" : "\n") + std::string("--\n") + back;
  // Bedrock: beds keep the Java order in "color"; banners' "Base" counts from black (15 = white).
  if (const Tag *t = c.find("color")) out.color = int(t->asInt(-1));
  else if (const Tag *t2 = c.find("Base")) out.color = 15 - int(t2->asInt(0));
  if (out.color < 0 || out.color > 15) out.color = -1;
  return out;
}

int dyeFromName(std::string_view name) {
  if (auto p = name.find(':'); p != std::string_view::npos) name.remove_prefix(p + 1);
  int best = -1;
  std::size_t bestLen = 0;
  for (int i = 0; i < 16; i++) // longest match: light_blue before blue
    if (name.size() > kDyes[i].size() && name.substr(0, kDyes[i].size()) == kDyes[i] &&
        name[kDyes[i].size()] == '_' && kDyes[i].size() > bestLen) {
      best = i;
      bestLen = kDyes[i].size();
    }
  return best;
}

std::uint32_t dyeRgb(int dye) {
  static constexpr std::uint32_t kRgb[16] = {0xF9FFFE, 0xF9801D, 0xC74EBD, 0x3AB3DA, 0xFED83D, 0x80C71F,
                                             0xF38BAA, 0x474F52, 0x9D9D97, 0x169C9C, 0x8932B8, 0x3C44AA,
                                             0x835432, 0x5E7C16, 0xB02E26, 0x1D1D21};
  return dye >= 0 && dye < 16 ? kRgb[dye] : 0xFFFFFF;
}

bool takesColor(std::string_view name) {
  return name == "minecraft:bed" || name == "minecraft:standing_banner" || name == "minecraft:wall_banner";
}

void applyBlockColors(McStructure &s) {
  std::map<std::pair<std::int32_t, int>, std::int32_t> split; // (palette, colour) -> palette entry
  for (const auto &[cell, extra] : s.blockExtras) {
    if (extra.color < 0 || cell >= s.blocks.size()) continue;
    const auto i = s.blocks[cell];
    if (i < 0 || std::size_t(i) >= s.palette.size()) continue;
    const auto &spec = s.palette[std::size_t(i)];
    if (!takesColor(spec.name) || spec.color == extra.color) continue;
    auto [it, fresh] = split.try_emplace({i, extra.color}, 0);
    if (fresh) {
      BlockSpec copy = spec;
      copy.color = std::int8_t(extra.color);
      s.palette.push_back(std::move(copy));
      it->second = std::int32_t(s.palette.size() - 1);
    }
    s.blocks[cell] = it->second;
  }
}

} // namespace lamium::schematic
