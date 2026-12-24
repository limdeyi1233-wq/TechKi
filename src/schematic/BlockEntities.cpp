#include "schematic/BlockEntities.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <map>
#include <memory>
#include <optional>
#include <tuple>

#include "schematic/BlockUpgrade.h"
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

std::string_view shortOf(std::string_view name) {
  if (const auto p = name.find(':'); p != std::string_view::npos) name.remove_prefix(p + 1);
  return name;
}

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

void addItem(BlockExtra &out, std::string id, std::int64_t damage, std::int64_t count, bool java) {
  if (id.empty() || count <= 0) return;
  if (java && id.find(':') == std::string::npos) id = "minecraft:" + id;
  if (id == "minecraft:air") return;
  id = java ? javaItemToBedrock(id) : upgradeBedrockItem(std::move(id), damage);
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
  addItem(out, id, intAt(item, "Damage", 0), count, java);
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
      out += textOf(m->items[i].get());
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

void appendUtf8(std::string &out, unsigned cp) {
  if (cp < 0x80) out += char(cp);
  else if (cp < 0x800) out += char(0xC0 | (cp >> 6)), out += char(0x80 | (cp & 63));
  else if (cp < 0x10000) out += char(0xE0 | (cp >> 12)), out += char(0x80 | ((cp >> 6) & 63)), out += char(0x80 | (cp & 63));
  else
    out += char(0xF0 | (cp >> 18)), out += char(0x80 | ((cp >> 12) & 63)), out += char(0x80 | ((cp >> 6) & 63)),
        out += char(0x80 | (cp & 63));
}

/** The text of a JSON text component: "…", {"text": …, "extra": […]} or a list of those. */
class JsonText {
public:
  explicit JsonText(std::string_view s) : mS(s) {}

  /** Nothing when it is not JSON: a name that only begins like it ("[Storage]"). */
  std::optional<std::string> read() {
    std::string out;
    if (!value(out, 0)) return std::nullopt;
    space();
    return mAt == mS.size() ? std::optional(std::move(out)) : std::nullopt;
  }

private:
  std::string_view mS;
  std::size_t mAt = 0;

  void space() {
    while (mAt < mS.size() && (mS[mAt] == ' ' || mS[mAt] == '\t' || mS[mAt] == '\n' || mS[mAt] == '\r')) mAt++;
  }
  bool take(char c) {
    space();
    if (mAt >= mS.size() || mS[mAt] != c) return false;
    mAt++;
    return true;
  }

  std::optional<unsigned> hex4() {
    if (mAt + 4 > mS.size()) return std::nullopt;
    unsigned v = 0;
    const auto r = std::from_chars(mS.data() + mAt, mS.data() + mAt + 4, v, 16);
    if (r.ptr != mS.data() + mAt + 4) return std::nullopt;
    mAt += 4;
    return v;
  }

  bool string(std::string &out) {
    if (!take('"')) return false;
    while (mAt < mS.size()) {
      const char c = mS[mAt++];
      if (c == '"') return true;
      if (c != '\\') {
        out += c;
        continue;
      }
      if (mAt >= mS.size()) return false;
      switch (const char e = mS[mAt++]) {
      case 'n': out += '\n'; break;
      case 't': out += ' '; break;
      case 'r':
      case 'b':
      case 'f': break;
      case 'u': {
        const auto cp = hex4();
        if (!cp) return false;
        if (*cp < 0xD800 || *cp > 0xDFFF) {
          if (*cp) appendUtf8(out, *cp);
        } else if (*cp < 0xDC00 && mS.substr(mAt, 2) == "\\u") { // two halves of one character
          const auto back = mAt;
          mAt += 2;
          const auto low = hex4();
          if (!low) return false;
          if (*low >= 0xDC00 && *low <= 0xDFFF) appendUtf8(out, 0x10000 + ((*cp - 0xD800) << 10) + (*low - 0xDC00));
          else mAt = back;
        }
        break;
      }
      default: out += e;
      }
    }
    return false;
  }

  bool value(std::string &out, int depth) {
    space();
    if (depth > 32 || mAt >= mS.size()) return false;
    const char c = mS[mAt];
    if (c == '"') return string(out);
    if (c == '[') {
      mAt++;
      space();
      // Lists of text begin with text: "[1]" is a name.
      if (mAt >= mS.size() || (depth == 0 && mS[mAt] != '"' && mS[mAt] != '{' && mS[mAt] != '[')) return false;
      if (take(']')) return true;
      do {
        if (!value(out, depth + 1)) return false;
      } while (take(','));
      return take(']');
    }
    if (c == '{') {
      mAt++;
      std::string text, extra;
      if (!take('}')) {
        do {
          std::string key, other;
          if (!string(key) || !take(':')) return false;
          if (!value(key == "text" ? text : key == "extra" ? extra : other, depth + 1)) return false;
        } while (take(','));
        if (!take('}')) return false;
      }
      out += text + extra;
      return true;
    }
    const auto from = mAt;
    while (mAt < mS.size() && (std::isalnum(static_cast<unsigned char>(mS[mAt])) || mS[mAt] == '-' || mS[mAt] == '+' || mS[mAt] == '.'))
      mAt++;
    const auto word = mS.substr(from, mAt - from);
    if (word.empty() || !(word == "true" || word == "false" || word == "null" || word[0] == '-' || (word[0] >= '0' && word[0] <= '9')))
      return false;
    if (word != "null") out += word;
    return true;
  }
};

} // namespace

std::string plainText(std::string_view s) {
  const auto b = s.find_first_not_of(' ');
  if (b == std::string_view::npos || s == "null") return {};
  if (s[b] == '"' || s[b] == '{' || s[b] == '[')
    if (auto text = JsonText(s.substr(b)).read()) return std::move(*text);
  return std::string(s);
}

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

namespace {

/** The name an item was given (an anvil, a name tag): Bedrock tag.display.Name, Java custom_name / display.Name. */
std::string itemName(const Compound &item) {
  if (item.find("Name")) { // Bedrock: the name as it is
    const Compound *tag = compoundAt(item, "tag");
    const Compound *display = tag ? compoundAt(*tag, "display") : nullptr;
    return display ? stringAt(*display, "Name") : std::string();
  }
  if (const Compound *comp = compoundAt(item, "components"))
    if (const Tag *n = comp->find("minecraft:custom_name")) return textOf(n);
  if (const Compound *tag = compoundAt(item, "tag"))
    if (const Compound *display = compoundAt(*tag, "display"))
      if (const Tag *n = display->find("Name")) return textOf(n);
  return {};
}

/** Blocks whose items' slots are their places in the list (no "Slot"): chiseled bookshelves, shelves. */
bool byPlace(std::string_view b) { return b == "chiseled_bookshelf" || b.ends_with("_shelf"); }

/** Bedrock blocks whose Java "Items" list converts slot for slot. */
bool holdsItems(std::string_view b) {
  auto has = [&](std::string_view part) { return b.find(part) != std::string_view::npos; };
  return (has("chest") && !has("ender")) || has("barrel") || b == "hopper" || b == "dispenser" || b == "dropper" ||
         has("furnace") || has("smoker") || b == "brewing_stand" || has("shulker_box") || b == "crafter" || byPlace(b);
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

/** The game's number for a potion, from its Java id; 0 is water, and what Bedrock has not (luck). */
int potionNumber(std::string_view javaId) {
  static constexpr std::array<std::string_view, 47> kIds = {
      "water", "mundane", "long_mundane", "thick", "awkward", "night_vision", "long_night_vision", "invisibility",
      "long_invisibility", "leaping", "long_leaping", "strong_leaping", "fire_resistance", "long_fire_resistance",
      "swiftness", "long_swiftness", "strong_swiftness", "slowness", "long_slowness", "water_breathing",
      "long_water_breathing", "healing", "strong_healing", "harming", "strong_harming", "poison", "long_poison",
      "strong_poison", "regeneration", "long_regeneration", "strong_regeneration", "strength", "long_strength",
      "strong_strength", "weakness", "long_weakness", "wither", "turtle_master", "long_turtle_master",
      "strong_turtle_master", "slow_falling", "long_slow_falling", "strong_slowness", "wind_charged", "weaving",
      "oozing", "infested"};
  const auto it = std::find(kIds.begin(), kIds.end(), shortOf(javaId));
  return it == kIds.end() ? 0 : int(it - kIds.begin());
}

/** What Java keeps in the item's data and Bedrock in its number: which potion, which goat horn. */
int javaItemNumber(const Compound &item) {
  const auto id = stringAt(item, "id");
  const auto kind = shortOf(id);
  const Compound *comp = compoundAt(item, "components"), *tag = compoundAt(item, "tag");
  const bool arrow = kind == "tipped_arrow";
  if (arrow || kind == "potion" || kind == "splash_potion" || kind == "lingering_potion") {
    std::string which = tag ? stringAt(*tag, "Potion") : std::string();
    if (const Tag *contents = comp ? comp->find("minecraft:potion_contents") : nullptr) // {potion: …}, or just the potion
      which = contents->asCompound() ? stringAt(*contents->asCompound(), "potion")
                                     : contents->asString() ? *contents->asString() : std::string();
    const int number = potionNumber(which);
    return arrow ? (number > 4 ? number + 1 : 0) : number; // one with water or nothing in it is a plain arrow
  }
  if (kind == "goat_horn") {
    static constexpr std::array<std::string_view, 8> kHorns = {"ponder", "sing", "seek", "feel",
                                                               "admire", "call", "yearn", "dream"};
    const auto which = comp ? stringAt(*comp, "minecraft:instrument") : tag ? stringAt(*tag, "instrument") : std::string();
    const auto name = shortOf(which);
    for (std::size_t i = 0; i < kHorns.size(); i++)
      if (name.starts_with(kHorns[i])) return int(i);
  }
  if (kind == "ominous_bottle" && comp) return int(std::clamp<std::int64_t>(intAt(*comp, "minecraft:ominous_bottle_amplifier", 0), 0, 4));
  return 0;
}

/** A Java book's own compound: its component (1.20.5+) or tag. */
const Compound *javaBook(const Compound &item) {
  if (const Compound *comp = compoundAt(item, "components"))
    for (const char *key : {"minecraft:written_book_content", "minecraft:writable_book_content"})
      if (const Compound *book = compoundAt(*comp, key)) return book;
  return compoundAt(item, "tag");
}

/** A book's pages, title and author. */
void writeJavaBook(nbt::Writer &w, const Compound &item) {
  const Compound *book = javaBook(item);
  const List *pages = book ? listAt(*book, "pages") : nullptr;
  if (!pages) return;
  const auto text = [](const Tag *t) { // the text, or {raw: the text, filtered}
    const Compound *c = t ? t->asCompound() : nullptr;
    const Tag *raw = c ? c->find("raw") : nullptr;
    return textOf(raw ? raw : t);
  };
  w.beginList("pages", nbt::TagType::Compound);
  for (const auto &page : pages->items) {
    w.beginCompound({});
    w.stringTag("photoname", "");
    w.stringTag("text", text(page.get()));
    w.endCompound();
  }
  w.endList();
  if (const auto title = text(book->find("title")); !title.empty()) {
    w.stringTag("title", title);
    w.stringTag("author", stringAt(*book, "author"));
    w.intTag("generation", std::int32_t(intAt(*book, "generation", 0)));
  }
}

/** One item in Bedrock form, into the open compound: Name, Count, Damage (aux), Slot, tag {display, Damage, ench, Items}. */
void writeJavaItem(nbt::Writer &w, const Compound &item, int slot, int depth) {
  int aux = 0;
  const auto id = javaItemToBedrock(stringAt(item, "id"), &aux);
  if (!aux) aux = javaItemNumber(item);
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
  if (id == "minecraft:written_book" || id == "minecraft:writable_book") writeJavaBook(inner, item);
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
  for (const char *one : {"RecordItem", "book", "Book", "item", "Item"}) // jukebox, lectern, decorated pot, item frame
    if (const Compound *item = compoundAt(c, one)) readItem(out, *item, 0, java);
  if (const List *items = listAt(c, "Items"))
    for (const auto &t : items->items)
      if (const Compound *item = t->asCompound()) {
        ItemSlot slot;
        slot.id = stringAt(*item, "Name");
        if (slot.id.empty()) slot.id = stringAt(*item, "id");
        if (slot.id.empty()) continue;
        if (java && slot.id.find(':') == std::string::npos) slot.id = "minecraft:" + slot.id;
        slot.id = java ? javaItemToBedrock(slot.id) : upgradeBedrockItem(std::move(slot.id), intAt(*item, "Damage", 0));
        if (slot.id == "minecraft:air") continue;
        slot.count = int(item->find("Count") ? intAt(*item, "Count", 1) : intAt(*item, "count", 1));
        slot.slot = int(intAt(*item, "Slot", std::int64_t(out.slots.size())));
        slot.name = itemName(*item);
        out.slots.push_back(std::move(slot));
      }
  for (int i = 0; i < 4; i++) // Bedrock's campfires
    if (const Compound *item = compoundAt(c, "Item" + std::to_string(i + 1))) {
      ItemSlot slot;
      slot.id = upgradeBedrockItem(stringAt(*item, "Name"), intAt(*item, "Damage", 0));
      slot.count = int(intAt(*item, "Count", 1));
      if (stringAt(*item, "Name").empty() || slot.count <= 0) continue;
      readItem(out, *item, 0, false);
      slot.slot = i;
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
  else if (const Tag *t2 = c.find("Base"))
    if (const auto base = t2->asInt(0); base >= 0 && base <= 15) out.color = 15 - int(base);
  if (out.color < 0 || out.color > 15) out.color = -1;
  return out;
}

/** A plant that stands in a pot, as the one item it is. */
void addPlant(BlockExtra &out, BlockSpec plant) {
  upgradeBedrockBlock(plant);
  if (const auto item = heldItemFor(plant).first; !item.empty()) addItem(out, item, 0, 1, false);
  out.plant = std::move(plant.name);
}

/** Where a head on the floor looks: "Rotation" in degrees, or "Rot" in sixteenths (old files). */
float headYaw(const Compound &c) {
  if (const Tag *t = c.find("Rot")) return float(t->asInt(0)) * 22.5f;
  const Tag *t = c.find("Rotation");
  const auto *yaw = t ? std::get_if<float>(&t->value) : nullptr;
  return yaw && std::isfinite(*yaw) ? *yaw : 0;
}

} // namespace

BlockExtra readBlockEntity(const Compound &c) {
  BlockExtra out = readShown(c, false);
  const auto id = stringAt(c, "id");
  const bool box = id == "ShulkerBox", head = id == "Skull", piston = id == "PistonArm";
  if (box) out.facing = std::int8_t(std::clamp<std::int64_t>(intAt(c, "facing", 0), 0, 5));
  if (head) {
    out.head = int(intAt(c, "SkullType", -1));
    out.yaw = headYaw(c);
  }
  if (id == "Music") out.note = int(std::clamp<std::int64_t>(intAt(c, "note", 0), 0, 24));
  if (const Compound *plant = compoundAt(c, "PlantBlock")) {
    BlockSpec b;
    b.name = stringAt(*plant, "name");
    b.version = std::int32_t(intAt(*plant, "version", 0));
    if (const Compound *states = compoundAt(*plant, "states"))
      for (const auto &[k, v] : states->entries) {
        if (const auto *str = v->asString()) b.states.emplace(k, *str);
        else b.states.emplace(k, std::int32_t(v->asInt()));
      }
    if (!b.name.empty()) addPlant(out, std::move(b));
  }
  // A block on its way holds places in the world; a piston all the way out only the names of what it pushed there.
  const bool still = piston && intAt(c, "State", 0) == 2 && intAt(c, "NewState", 0) == 2;
  if (id != "MovingBlock" && (!piston || still)) {
    nbt::Writer w;
    for (const auto &[k, t] : c.entries) {
      if (k == "x" || k == "y" || k == "z" || k == "pairx" || k == "pairz") continue;
      if ((box && k == "facing") || (head && (k == "Rotation" || k == "Rot"))) continue; // turned with the placement
      if (piston && (k == "AttachedBlocks" || k == "BreakBlocks")) continue;
      w.tag(k, *t);
    }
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

namespace {

std::string_view propOf(const JavaBlock &java, std::string_view key) {
  const auto it = java.props.find(key);
  return it == java.props.end() ? std::string_view() : std::string_view(it->second);
}

int numberOf(std::string_view s) {
  int v = 0;
  return std::from_chars(s.data(), s.data() + s.size(), v).ec == std::errc() ? v : 0;
}

/** Heads and skulls, on the floor (rotation) or a wall. */
bool isJavaHead(std::string_view n) { return (n.ends_with("_head") || n.ends_with("_skull")) && n != "piston_head"; }

/** The plant of a "potted_oak_sapling", as a block of its own. */
std::optional<BlockSpec> pottedPlant(std::string_view javaName) {
  constexpr std::string_view kPotted = "potted_";
  if (!javaName.starts_with(kPotted)) return std::nullopt;
  std::string plant(javaName.substr(kPotted.size()));
  if (plant.ends_with("azalea_bush")) plant.resize(plant.size() - 5);
  // As in the hand: a sapling not grown yet, bamboo without leaves.
  const JavaBlock java{"minecraft:" + plant,
                       {{"age", "0"}, {"stage", "0"}, {"leaves", "none"}, {"hanging", "false"}, {"waterlogged", "false"}}};
  auto c = javaToBedrock(java);
  if (!c) c = newerJavaBlock(java);
  return c ? std::optional(c->block) : std::nullopt;
}

/** The game version the names and states of Java blocks are converted to (1.21.60), as blocks in NBT say it. */
constexpr std::int32_t kStatesVersion = 18168865;

/** The code Bedrock (and Java until 1.20.4) has for a banner pattern's name. */
std::string_view patternCode(std::string_view name) {
  static const std::map<std::string_view, std::string_view> kCodes = {
      {"border", "bo"},           {"bricks", "bri"},           {"circle", "mc"},
      {"creeper", "cre"},         {"skull", "sku"},            {"cross", "cr"},
      {"curly_border", "cbo"},    {"diagonal_left", "ld"},     {"diagonal_up_right", "rd"},
      {"diagonal_up_left", "lud"}, {"diagonal_right", "rud"},  {"flower", "flo"},
      {"gradient", "gra"},        {"gradient_up", "gru"},      {"half_horizontal", "hh"},
      {"half_horizontal_bottom", "hhb"}, {"half_vertical", "vh"}, {"half_vertical_right", "vhr"},
      {"mojang", "moj"},          {"rhombus", "mr"},           {"small_stripes", "ss"},
      {"square_bottom_left", "bl"}, {"square_bottom_right", "br"}, {"square_top_left", "tl"},
      {"square_top_right", "tr"}, {"straight_cross", "sc"},    {"stripe_bottom", "bs"},
      {"stripe_center", "cs"},    {"stripe_downleft", "dls"},  {"stripe_downright", "drs"},
      {"stripe_left", "ls"},      {"stripe_middle", "ms"},     {"stripe_right", "rs"},
      {"stripe_top", "ts"},       {"triangle_bottom", "bt"},   {"triangle_top", "tt"},
      {"triangles_bottom", "bts"}, {"triangles_top", "tts"},   {"piglin", "pig"},
      {"globe", "glb"},           {"flow", "flw"},             {"guster", "gus"}};
  const auto it = kCodes.find(shortOf(name));
  return it == kCodes.end() ? std::string_view() : it->second;
}

/** A banner's patterns: patterns [{pattern: name, color: "red"}] (1.20.5+) or Patterns [{Pattern: code, Color: 14}]. */
void writeJavaPatterns(nbt::Writer &w, const Compound &c) {
  std::vector<std::pair<std::string, int>> found; // code, colour in Java order
  if (const List *l = listAt(c, "patterns")) {
    for (const auto &t : l->items)
      if (const Compound *p = t->asCompound()) {
        const auto color = stringAt(*p, "color");
        const auto dye = std::find(kDyes.begin(), kDyes.end(), color);
        if (const auto code = patternCode(stringAt(*p, "pattern")); !code.empty() && dye != kDyes.end())
          found.emplace_back(code, int(dye - kDyes.begin()));
      }
  } else if (const List *old = listAt(c, "Patterns")) {
    for (const auto &t : old->items)
      if (const Compound *p = t->asCompound())
        if (const auto code = stringAt(*p, "Pattern"); !code.empty() && code != "b")
          found.emplace_back(code, int(std::clamp<std::int64_t>(intAt(*p, "Color", 0), 0, 15)));
  }
  if (found.empty()) return;
  w.beginList("Patterns", nbt::TagType::Compound);
  for (const auto &[code, dye] : found) {
    w.beginCompound({});
    w.stringTag("Pattern", code);
    w.intTag("Color", 15 - dye);
    w.endCompound();
  }
  w.endList();
}

/** What Java has in the block's state and Bedrock in the block entity. */
void writeJavaState(nbt::Writer &w, BlockExtra &out, const JavaBlock &java) {
  const auto n = shortOf(java.name);
  if (n.ends_with("shulker_box")) {
    static constexpr std::array<std::string_view, 6> kFaces = {"down", "up", "north", "south", "west", "east"};
    const auto face = std::find(kFaces.begin(), kFaces.end(), propOf(java, "facing"));
    out.facing = std::int8_t(face == kFaces.end() ? 1 : face - kFaces.begin());
  } else if (isJavaHead(n)) {
    if (n.find("wall_") == std::string_view::npos) out.yaw = float(numberOf(propOf(java, "rotation")) & 15) * 22.5f;
  } else if (n == "note_block") {
    out.note = std::clamp(numberOf(propOf(java, "note")), 0, 24);
    w.byteTag("note", std::int8_t(out.note));
  } else if (const auto plant = pottedPlant(n)) {
    w.beginCompound("PlantBlock");
    w.stringTag("name", plant->name);
    w.beginCompound("states");
    for (const auto &[k, v] : plant->states) {
      if (const auto *str = std::get_if<std::string>(&v)) w.stringTag(k, *str);
      else if (k.ends_with("_bit") || k == "hanging") w.byteTag(k, std::int8_t(std::get<std::int32_t>(v)));
      else w.intTag(k, std::get<std::int32_t>(v));
    }
    w.endCompound();
    w.intTag("version", kStatesVersion);
    w.endCompound();
    addPlant(out, *plant);
  } else if ((n == "piston" || n == "sticky_piston") && propOf(java, "extended") == "true") {
    w.floatTag("Progress", 1);
    w.floatTag("LastProgress", 1);
    w.byteTag("State", 2); // out
    w.byteTag("NewState", 2);
    w.byteTag("Sticky", n == "sticky_piston" ? 1 : 0);
  }
}

} // namespace

bool stateInBlockEntity(const JavaBlock &java) {
  const auto n = shortOf(java.name);
  return n.ends_with("shulker_box") || n.ends_with("_bed") || n.ends_with("_banner") || n.starts_with("potted_") ||
         (isJavaHead(n) && n.find("wall_") == std::string_view::npos) ||
         (n == "note_block" && numberOf(propOf(java, "note"))) ||
         ((n == "piston" || n == "sticky_piston") && propOf(java, "extended") == "true");
}

BlockExtra readJavaBlockEntity(const Compound &c, const BlockSpec &block, int pairDx, int pairDz, bool lead,
                               const JavaBlock *java) {
  BlockExtra out = readShown(c, true);
  const auto b = shortOf(block.name);
  nbt::Writer w;
  if (java) writeJavaState(w, out, *java);
  // Java counts a brewing stand's slots from the bottles, Bedrock from the ingredient.
  const auto slotOf = [brewing = b == "brewing_stand"](int slot) {
    return brewing && slot >= 0 && slot <= 4 ? std::array{1, 2, 3, 0, 4}[std::size_t(slot)] : slot;
  };
  for (auto &slot : out.slots) slot.slot = slotOf(slot.slot);
  if (holdsItems(b)) {
    std::map<int, const Compound *> at;
    if (const List *items = listAt(c, "Items"))
      for (const auto &t : items->items)
        if (const Compound *item = t->asCompound(); item && javaItemOk(*item)) at[slotOf(int(intAt(*item, "Slot", 0)))] = item;
    w.beginList("Items", nbt::TagType::Compound);
    int next = 0;
    for (const auto &[slot, item] : at) {
      if (byPlace(b)) {
        if (slot < next || slot >= 6) continue;
        for (; next < slot; next++) { // an empty place
          w.beginCompound({});
          w.stringTag("Name", "");
          w.byteTag("Count", 0);
          w.shortTag("Damage", 0);
          w.byteTag("WasPickedUp", 0);
          w.endCompound();
        }
        next++;
      }
      w.beginCompound({});
      writeJavaItem(w, *item, byPlace(b) ? -1 : slot, 0);
      w.endCompound();
    }
    w.endList();
  }
  if (b.ends_with("campfire"))
    if (const List *items = listAt(c, "Items"))
      for (const auto &t : items->items)
        if (const Compound *item = t->asCompound(); item && javaItemOk(*item))
          if (const auto slot = intAt(*item, "Slot", -1); slot >= 0 && slot < 4) {
            const auto n = std::to_string(slot + 1);
            w.beginCompound("Item" + n);
            writeJavaItem(w, *item, -1, 0);
            w.endCompound();
            w.intTag("ItemTime" + n, 0);
          }
  if (b == "chiseled_bookshelf") w.intTag("LastInteractedSlot", std::int32_t(intAt(c, "last_interacted_slot", -1)) + 1);
  if (b == "crafter")
    if (const Tag *t = c.find("disabled_slots"))
      if (const auto *slots = std::get_if<std::vector<std::int32_t>>(&t->value)) {
        int off = 0;
        for (const auto slot : *slots)
          if (slot >= 0 && slot < 9) off |= 1 << slot;
        w.shortTag("disabled_slots", std::int16_t(off));
      }
  if (b == "lectern")
    if (const Compound *book = compoundAt(c, "Book"); book && javaItemOk(*book)) {
      const Compound *inside = javaBook(*book);
      const List *pages = inside ? listAt(*inside, "pages") : nullptr;
      w.byteTag("hasBook", 1);
      w.beginCompound("book");
      writeJavaItem(w, *book, -1, 0);
      w.endCompound();
      w.intTag("page", std::int32_t(intAt(c, "Page", 0)));
      w.intTag("totalPages", std::int32_t(pages ? std::max<std::size_t>(pages->size(), 1) : 1));
    }
  if (b == "decorated_pot") {
    if (const List *sherds = listAt(c, "sherds"); sherds && !sherds->items.empty()) {
      w.beginList("sherds", nbt::TagType::String);
      for (const auto &t : sherds->items)
        if (const auto *name = t->asString()) w.stringTag({}, *name);
      w.endList();
    }
    if (const Compound *item = compoundAt(c, "item"); item && javaItemOk(*item)) {
      w.beginCompound("item");
      writeJavaItem(w, *item, -1, 0);
      w.endCompound();
    }
  }
  if (b == "frame" || b == "glow_frame") // a map's picture stays in its world: an empty frame
    if (const Compound *item = compoundAt(c, "Item"); item && javaItemOk(*item) && !stringAt(*item, "id").ends_with("filled_map")) {
      w.beginCompound("Item");
      writeJavaItem(w, *item, -1, 0);
      w.endCompound();
      w.floatTag("ItemRotation", float(intAt(c, "ItemRotation", 0) & 7) * 45);
      w.floatTag("ItemDropChance", 1);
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
    writeJavaPatterns(w, c);
  }
  if (std::abs(pairDx) + std::abs(pairDz) == 1 && b.ends_with("chest") && b != "ender_chest") {
    out.pairDx = std::int8_t(pairDx);
    out.pairDz = std::int8_t(pairDz);
    w.byteTag("pairlead", lead ? 1 : 0);
  }
  // As the block says: without it the game takes a skeleton's.
  if ((b.ends_with("_head") || b.ends_with("_skull")) && (out.yaw || !w.bytes().empty())) w.byteTag("SkullType", -1);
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
  // (palette, colour, head, turn, plant) -> palette entry
  std::map<std::tuple<std::int32_t, int, int, int, std::string>, std::int32_t> split;
  for (const auto &[cell, extra] : s.blockExtras) {
    if (cell >= s.blocks.size()) continue;
    const auto i = s.blocks[cell];
    if (i < 0 || std::size_t(i) >= s.palette.size()) continue;
    const auto &spec = s.palette[std::size_t(i)];
    const int head = extra.head > 0 && extra.head < int(kHeads.size()) && spec.name == "minecraft:skeleton_skull" ? extra.head : -1;
    const int color = extra.color >= 0 && takesColor(spec.name) && spec.color != extra.color ? extra.color : -1;
    int turn = -1;
    if (extra.facing >= 0 && spec.name.ends_with("shulker_box")) turn = extra.facing;
    if (extra.yaw)
      if (const auto it = spec.states.find("facing_direction"); it != spec.states.end())
        if (const auto *up = std::get_if<std::int32_t>(&it->second); up && *up == 1) // on the floor
          turn = int(std::lround(std::remainder(*extra.yaw, 360.0f) / 22.5f)) & 15;
    const std::string plant = spec.name == "minecraft:flower_pot" ? extra.plant : std::string();
    if (head < 0 && color < 0 && turn < 0 && plant.empty()) continue;
    auto [it, fresh] = split.try_emplace({i, color, head, turn, plant}, 0);
    if (fresh) {
      BlockSpec copy = spec;
      if (head >= 0) copy.name = std::string("minecraft:") + kHeads[std::size_t(head)];
      if (color >= 0) copy.color = std::int8_t(color);
      copy.turn = std::int8_t(turn);
      copy.inside = plant;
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
      {"minecraft:spectral_arrow", "minecraft:arrow"}, // Java's own
      {"minecraft:cactus_green", "minecraft:green_dye"}, // 1.13
      {"minecraft:rose_red", "minecraft:red_dye"},
      {"minecraft:dandelion_yellow", "minecraft:yellow_dye"},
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
  static constexpr std::array<std::string_view, 42> kIds = {
      "protection", "fire_protection", "feather_falling", "blast_protection", "projectile_protection", "thorns",
      "respiration", "depth_strider", "aqua_affinity", "sharpness", "smite", "bane_of_arthropods", "knockback",
      "fire_aspect", "looting", "efficiency", "silk_touch", "unbreaking", "fortune", "power", "punch", "flame",
      "infinity", "luck_of_the_sea", "lure", "frost_walker", "mending", "binding_curse", "vanishing_curse",
      "impaling", "riptide", "loyalty", "channeling", "multishot", "piercing", "quick_charge", "soul_speed",
      "swift_sneak", "wind_burst", "density", "breach", "lunge"};
  for (std::size_t i = 0; i < kIds.size(); i++)
    if (kIds[i] == javaId) return int(i);
  return -1;
}

} // namespace lamium::schematic
