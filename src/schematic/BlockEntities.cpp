#include "schematic/BlockEntities.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <map>
#include <memory>

#include "schematic/JavaBlocks.h"
#include "schematic/Materials.h"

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

void addItem(BlockExtra &out, std::string id, std::int64_t count, bool java) {
  if (id.empty() || count <= 0) return;
  if (id.find(':') == std::string::npos) id = "minecraft:" + id;
  if (id == "minecraft:air") return;
  if (java) id = javaItemToBedrock(id);
  for (auto &[name, n] : out.items)
    if (name == id) {
      n += count;
      return;
    }
  out.items.emplace_back(std::move(id), count);
}

void readItems(BlockExtra &out, const List *items, int depth, bool java);

/** One item stack: Bedrock {Name, Count, tag{Items}}, Java {id, Count / count, tag{BlockEntityTag{Items}} or
 *  components{"minecraft:container": [{slot, item}]}}. Boxes' contents are counted too. */
void readItem(BlockExtra &out, const Compound &item, int depth, bool java) {
  std::string id = stringAt(item, "Name");
  if (id.empty()) id = stringAt(item, "id");
  const auto count = item.find("Count") ? intAt(item, "Count", 1) : intAt(item, "count", 1);
  addItem(out, id, count, java);
  if (depth >= 2) return;
  for (int k = 0; k < count && k < 64; k++) { // every box in the stack (boxes do not stack, but be safe)
    if (const Compound *tag = compoundAt(item, "tag")) {
      readItems(out, listAt(*tag, "Items"), depth + 1, java);
      if (const Compound *bet = compoundAt(*tag, "BlockEntityTag")) readItems(out, listAt(*bet, "Items"), depth + 1, java);
    }
    if (const Compound *comp = compoundAt(item, "components"))
      if (const List *slots = listAt(*comp, "minecraft:container"))
        for (const auto &s : slots->items)
          if (const Compound *sc = s->asCompound())
            if (const Compound *inner = compoundAt(*sc, "item")) readItem(out, *inner, depth + 1, java);
  }
}

void readItems(BlockExtra &out, const List *items, int depth, bool java) {
  if (!items) return;
  for (const auto &t : items->items)
    if (const Compound *c = t->asCompound()) readItem(out, *c, depth, java);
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

namespace {

/** Text of a name or sign line: a JSON string (older Java), a text compound (Java 1.21.5+) or plain text. */
std::string textOf(const Tag *t) {
  if (!t) return {};
  if (const auto *s = t->asString()) return plainText(*s);
  std::string out;
  if (const Compound *c = t->asCompound()) {
    out = stringAt(*c, "text");
    if (const List *extra = listAt(*c, "extra"))
      for (const auto &e : extra->items) out += textOf(e.get());
  } else if (const List *l = t->asList()) {
    for (const auto &e : l->items) out += textOf(e.get());
  }
  return out;
}

/** The name an item was given (an anvil, a name tag): Bedrock tag.display.Name, Java custom_name / display.Name. */
std::string itemName(const Compound &item) {
  if (const Compound *comp = compoundAt(item, "components"))
    if (const Tag *n = comp->find("minecraft:custom_name")) return textOf(n);
  if (const Compound *tag = compoundAt(item, "tag"))
    if (const Compound *display = compoundAt(*tag, "display"))
      if (const Tag *n = display->find("Name")) return textOf(n);
  return {};
}

/** Bedrock blocks whose Java "Items" list converts slot for slot. */
bool holdsItems(std::string_view b) {
  auto has = [&](std::string_view part) { return b.find(part) != std::string_view::npos; };
  return (has("chest") && !has("ender")) || has("barrel") || b == "hopper" || b == "dispenser" || b == "dropper" ||
         has("furnace") || has("smoker") || b == "brewing_stand" || has("shulker_box") || b == "chiseled_bookshelf" ||
         b == "crafter";
}

bool javaItemOk(const Compound &item) {
  auto id = stringAt(item, "id");
  if (id.empty() || id == "minecraft:air" || id == "air") return false;
  return (item.find("Count") ? intAt(item, "Count", 1) : intAt(item, "count", 1)) > 0;
}

/** Java enchantments of an item: components {levels: {id: lvl}} / {id: lvl}, or tag [{id, lvl}]. */
void javaEnchantments(const Compound &item, std::vector<std::pair<int, int>> &out) {
  if (const Compound *comp = compoundAt(item, "components"))
    for (const char *key : {"minecraft:enchantments", "minecraft:stored_enchantments"})
      if (const Compound *e = compoundAt(*comp, key)) {
        const Compound *levels = compoundAt(*e, "levels");
        for (const auto &[id, lvl] : (levels ? levels : e)->entries)
          if (const int b = bedrockEnchantment(id); b >= 0 && lvl->asInt(-1) > 0) out.emplace_back(b, int(lvl->asInt()));
      }
  if (const Compound *tag = compoundAt(item, "tag"))
    for (const char *key : {"Enchantments", "StoredEnchantments"})
      if (const List *l = listAt(*tag, key))
        for (const auto &t : l->items)
          if (const Compound *e = t->asCompound())
            if (const int b = bedrockEnchantment(stringAt(*e, "id")); b >= 0) out.emplace_back(b, int(intAt(*e, "lvl", 1)));
}

void writeJavaItem(nbt::Writer &w, const Compound &item, int slot, int depth);

/** A Java box's contents in an item: components container [{slot, item}] or tag.BlockEntityTag.Items. */
void writeJavaContents(nbt::Writer &w, const Compound &item, int depth) {
  std::vector<std::pair<int, const Compound *>> inside;
  if (const Compound *comp = compoundAt(item, "components"))
    if (const List *l = listAt(*comp, "minecraft:container"))
      for (const auto &t : l->items)
        if (const Compound *e = t->asCompound())
          if (const Compound *in = compoundAt(*e, "item"); in && javaItemOk(*in)) inside.emplace_back(int(intAt(*e, "slot", 0)), in);
  if (const Compound *tag = compoundAt(item, "tag"))
    if (const Compound *bet = compoundAt(*tag, "BlockEntityTag"))
      if (const List *l = listAt(*bet, "Items"))
        for (const auto &t : l->items)
          if (const Compound *in = t->asCompound(); in && javaItemOk(*in)) inside.emplace_back(int(intAt(*in, "Slot", 0)), in);
  if (inside.empty() || depth >= 3) return;
  w.beginList("Items", nbt::TagType::Compound);
  for (const auto &[slot, in] : inside) {
    w.beginCompound({});
    writeJavaItem(w, *in, slot, depth + 1);
    w.endCompound();
  }
  w.endList();
}

/** One item in Bedrock form, into the open compound: Name, Count, Damage (aux), Slot, tag {display, Damage, ench, Items}. */
void writeJavaItem(nbt::Writer &w, const Compound &item, int slot, int depth) {
  int aux = 0;
  const auto id = javaItemToBedrock(stringAt(item, "id"), &aux);
  const auto count = item.find("Count") ? intAt(item, "Count", 1) : intAt(item, "count", 1);
  w.stringTag("Name", id);
  w.byteTag("Count", std::int8_t(std::clamp<std::int64_t>(count, 1, 127)));
  w.shortTag("Damage", std::int16_t(aux));
  w.byteTag("WasPickedUp", 0);
  if (slot >= 0) w.byteTag("Slot", std::int8_t(slot));
  const auto name = itemName(item);
  std::int64_t damage = 0;
  if (const Compound *comp = compoundAt(item, "components")) damage = intAt(*comp, "minecraft:damage", 0);
  if (const Compound *tag = compoundAt(item, "tag"); tag && !damage) damage = intAt(*tag, "Damage", 0);
  std::vector<std::pair<int, int>> ench;
  javaEnchantments(item, ench);
  nbt::Writer inner;
  writeJavaContents(inner, item, depth);
  if (name.empty() && damage <= 0 && ench.empty() && inner.bytes().empty()) return;
  w.beginCompound("tag");
  if (!name.empty()) {
    w.beginCompound("display");
    w.stringTag("Name", name);
    w.endCompound();
  }
  if (damage > 0) w.intTag("Damage", std::int32_t(damage));
  if (!ench.empty()) {
    w.beginList("ench", nbt::TagType::Compound);
    for (const auto &[e, lvl] : ench) {
      w.beginCompound({});
      w.shortTag("id", std::int16_t(e));
      w.shortTag("lvl", std::int16_t(std::clamp(lvl, 1, 255)));
      w.endCompound();
    }
    w.endList();
  }
  w.raw(inner.bytes());
  w.endCompound();
}

/** Sign text colour as Bedrock keeps it (ARGB), from a Java dye name. */
std::int32_t signColor(std::string_view dye) {
  for (int i = 0; i < 16; i++)
    if (kDyes[std::size_t(i)] == dye) return i == 15 ? std::int32_t(0xFF000000u) : std::int32_t(0xFF000000u | dyeRgb(i));
  return std::int32_t(0xFF000000u);
}

/** One side of a Java sign (1.20+: {messages, color, has_glowing_text}; older: Text1..4, Color, GlowingText). */
void writeSignSide(nbt::Writer &w, std::string_view key, const Compound *side, const Compound &sign) {
  std::string text, color;
  bool glow = false;
  if (side) {
    if (const List *m = listAt(*side, "messages"))
      for (std::size_t i = 0; i < m->items.size(); i++) text += (i ? "\n" : "") + textOf(m->items[i].get());
    color = stringAt(*side, "color");
    glow = intAt(*side, "has_glowing_text", 0) != 0;
  } else {
    for (int i = 1; i <= 4; i++) text += (i > 1 ? "\n" : "") + textOf(sign.find("Text" + std::to_string(i)));
    color = stringAt(sign, "Color");
    glow = intAt(sign, "GlowingText", 0) != 0;
  }
  while (!text.empty() && text.back() == '\n') text.pop_back();
  w.beginCompound(key);
  w.stringTag("Text", text);
  w.intTag("SignTextColor", signColor(color.empty() ? "black" : color));
  w.byteTag("IgnoreLighting", glow ? 1 : 0);
  w.byteTag("HideGlowOutline", 0);
  w.byteTag("PersistFormatting", 1);
  w.stringTag("TextOwner", "");
  w.endCompound();
}

void writeJavaSign(nbt::Writer &w, const Compound &c) {
  const Compound *front = compoundAt(c, "front_text");
  if (!front && !c.find("Text1")) return;
  writeSignSide(w, "FrontText", front, c);
  if (const Compound *back = compoundAt(c, "back_text")) writeSignSide(w, "BackText", back, c);
  w.byteTag("IsWaxed", intAt(c, "is_waxed", 0) ? 1 : 0);
}

/** What both editions show: contents (materials), sign text, colour, and the container's slots. */
BlockExtra readShown(const Compound &c, bool java) {
  BlockExtra out;
  readItems(out, listAt(c, "Items"), 0, java);
  for (const char *one : {"RecordItem", "book", "Book", "item"}) // jukebox, lectern, decorated pot
    if (const Compound *item = compoundAt(c, one)) readItem(out, *item, 0, java);
  if (const List *items = listAt(c, "Items"))
    for (const auto &t : items->items)
      if (const Compound *item = t->asCompound()) {
        ItemSlot slot;
        slot.id = stringAt(*item, "Name");
        if (slot.id.empty()) slot.id = stringAt(*item, "id");
        if (slot.id.empty()) continue;
        if (slot.id.find(':') == std::string::npos) slot.id = "minecraft:" + slot.id;
        if (slot.id == "minecraft:air") continue;
        if (java) slot.id = javaItemToBedrock(slot.id);
        slot.count = int(item->find("Count") ? intAt(*item, "Count", 1) : intAt(*item, "count", 1));
        slot.slot = int(intAt(*item, "Slot", std::int64_t(out.slots.size())));
        slot.name = itemName(*item);
        out.slots.push_back(std::move(slot));
      }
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

} // namespace

BlockExtra readBlockEntity(const Compound &c) {
  BlockExtra out = readShown(c, false);
  const auto id = stringAt(c, "id");
  if (id == "Skull") out.head = int(intAt(c, "SkullType", -1));
  if (id != "PistonArm" && id != "MovingBlock") {
    nbt::Writer w;
    for (const auto &[k, t] : c.entries)
      if (k != "x" && k != "y" && k != "z" && k != "pairx" && k != "pairz") w.tag(k, *t);
    out.nbt = std::make_shared<const std::string>(w.bytes());
  }
  if (c.find("pairx") && c.find("pairz") && c.find("x") && c.find("z")) {
    const auto dx = intAt(c, "pairx", 0) - intAt(c, "x", 0), dz = intAt(c, "pairz", 0) - intAt(c, "z", 0);
    if (std::abs(dx) + std::abs(dz) == 1) {
      out.pairDx = std::int8_t(dx);
      out.pairDz = std::int8_t(dz);
    }
  }
  return out;
}

BlockExtra readJavaBlockEntity(const Compound &c, const BlockSpec &block, int pairDx, int pairDz, bool lead) {
  BlockExtra out = readShown(c, true);
  std::string_view b = block.name;
  if (b.substr(0, 10) == "minecraft:") b.remove_prefix(10);
  nbt::Writer w;
  const bool brewing = b == "brewing_stand";
  if (holdsItems(b)) {
    w.beginList("Items", nbt::TagType::Compound);
    if (const List *items = listAt(c, "Items"))
      for (const auto &t : items->items)
        if (const Compound *item = t->asCompound(); item && javaItemOk(*item)) {
          int slot = int(intAt(*item, "Slot", 0));
          if (brewing && slot >= 0 && slot <= 4) slot = std::array{1, 2, 3, 0, 4}[std::size_t(slot)];
          w.beginCompound({});
          writeJavaItem(w, *item, slot, 0);
          w.endCompound();
        }
    w.endList();
  }
  if (b == "jukebox")
    if (const Compound *record = compoundAt(c, "RecordItem"); record && javaItemOk(*record)) {
      w.beginCompound("RecordItem");
      writeJavaItem(w, *record, -1, 0);
      w.endCompound();
    }
  if (const Tag *name = c.find("CustomName")) {
    const auto text = textOf(name);
    if (!text.empty()) w.stringTag("CustomName", text);
  }
  if (b.size() >= 4 && b.substr(b.size() - 4) == "sign") writeJavaSign(w, c);
  if (b == "bed" && block.color >= 0) w.byteTag("color", std::int8_t(block.color));
  if ((b == "standing_banner" || b == "wall_banner") && block.color >= 0) {
    w.intTag("Base", 15 - block.color);
    w.intTag("Type", 0);
  }
  if (std::abs(pairDx) + std::abs(pairDz) == 1 && (b == "chest" || b == "trapped_chest")) {
    out.pairDx = std::int8_t(pairDx);
    out.pairDz = std::int8_t(pairDz);
    w.byteTag("pairlead", lead ? 1 : 0);
  }
  if (!w.bytes().empty()) out.nbt = std::make_shared<const std::string>(w.bytes());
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

void splitByBlockEntity(McStructure &s) {
  static constexpr std::array<const char *, 7> kHeads = {"skeleton_skull", "wither_skeleton_skull", "zombie_head", "player_head",
                                                         "creeper_head",   "dragon_head",           "piglin_head"};
  std::map<std::pair<std::int32_t, int>, std::int32_t> split; // (palette, colour or head) -> palette entry
  for (const auto &[cell, extra] : s.blockExtras) {
    if (cell >= s.blocks.size()) continue;
    const auto i = s.blocks[cell];
    if (i < 0 || std::size_t(i) >= s.palette.size()) continue;
    const auto &spec = s.palette[std::size_t(i)];
    const bool head = extra.head > 0 && extra.head < int(kHeads.size()) && spec.name == "minecraft:skeleton_skull";
    if (!head && (extra.color < 0 || !takesColor(spec.name) || spec.color == extra.color)) continue;
    auto [it, fresh] = split.try_emplace({i, head ? extra.head : extra.color}, 0);
    if (fresh) {
      BlockSpec copy = spec;
      if (head) copy.name = std::string("minecraft:") + kHeads[std::size_t(extra.head)];
      else copy.color = std::int8_t(extra.color);
      s.palette.push_back(std::move(copy));
      it->second = std::int32_t(s.palette.size() - 1);
    }
    s.blocks[cell] = it->second;
  }
}

std::string javaItemToBedrock(std::string_view javaId, int *aux) {
  if (aux) *aux = 0;
  std::string id(javaId);
  if (id.find(':') == std::string::npos) id = "minecraft:" + id;
  // Items that are no block, under another name in Bedrock.
  static const std::map<std::string, std::string, std::less<>> kRenamed = {
      {"minecraft:map", "minecraft:empty_map"},
      {"minecraft:nether_brick", "minecraft:netherbrick"},
      {"minecraft:item_frame", "minecraft:frame"},
      {"minecraft:glow_item_frame", "minecraft:glow_frame"},
      {"minecraft:scute", "minecraft:turtle_scute"},
      {"minecraft:zombified_piglin_spawn_egg", "minecraft:zombie_pigman_spawn_egg"},
      {"minecraft:tipped_arrow", "minecraft:arrow"},
  };
  if (auto it = kRenamed.find(id); it != kRenamed.end()) return it->second;
  JavaBlock java;
  java.name = id;
  if (const auto c = javaToBedrock(java)) {
    BlockSpec block;
    block.name = c->block.name; // its default state: the lower half of a door, a single slab
    auto [item, n] = heldItemFor(block);
    if (item.empty()) item = itemFor(block).first;
    if (!item.empty() && item != "minecraft:air") {
      if (aux && item == "minecraft:bed") *aux = std::max(0, dyeFromName(id));
      if (aux && item == "minecraft:banner") *aux = 15 - std::max(0, dyeFromName(id));
      return item;
    }
  }
  return id;
}

int bedrockEnchantment(std::string_view javaId) {
  if (auto p = javaId.find(':'); p != std::string_view::npos) javaId.remove_prefix(p + 1);
  static constexpr std::array<std::string_view, 41> kIds = {
      "protection", "fire_protection", "feather_falling", "blast_protection", "projectile_protection", "thorns",
      "respiration", "depth_strider", "aqua_affinity", "sharpness", "smite", "bane_of_arthropods", "knockback",
      "fire_aspect", "looting", "efficiency", "silk_touch", "unbreaking", "fortune", "power", "punch", "flame",
      "infinity", "luck_of_the_sea", "lure", "frost_walker", "mending", "binding_curse", "vanishing_curse",
      "impaling", "riptide", "loyalty", "channeling", "multishot", "piercing", "quick_charge", "soul_speed",
      "swift_sneak", "wind_burst", "density", "breach"};
  for (std::size_t i = 0; i < kIds.size(); i++)
    if (kIds[i] == javaId) return int(i);
  return -1;
}

} // namespace lamium::schematic
