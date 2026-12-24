#include "schematic/ItemKinds.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <charconv>

namespace lamium::schematic {

namespace {

constexpr std::string_view kBed = "minecraft:bed", kBanner = "minecraft:banner", kArrow = "minecraft:arrow";
constexpr int kColors = 16;

// Java order, as BlockSpec::color.
constexpr std::array<std::string_view, kColors> kDyes = {"white", "orange", "magenta", "light_blue", "yellow", "lime",
                                                         "pink",  "gray",   "light_gray", "cyan",    "purple", "blue",
                                                         "brown", "green",  "red",        "black"};
constexpr std::array<std::string_view, kColors> kZhDyes = {"白", "橙", "品红", "淡蓝", "黄", "黄绿", "粉", "灰",
                                                           "淡灰", "青", "紫", "蓝", "棕", "绿", "红", "黑"};

struct Potion {
  std::string_view id; // Java's
  std::string_view zh; // what the game puts before 药水 and 之箭
};
// In the order of the game's numbers.
constexpr std::array<Potion, 47> kPotions = {{
    {"water", ""}, {"mundane", "平凡"}, {"long_mundane", "长久平凡"}, {"thick", "浓稠"}, {"awkward", "粗制"},
    {"night_vision", "夜视"}, {"long_night_vision", "夜视"}, {"invisibility", "隐身"}, {"long_invisibility", "隐身"},
    {"leaping", "跳跃"}, {"long_leaping", "跳跃"}, {"strong_leaping", "跳跃"}, {"fire_resistance", "抗火"},
    {"long_fire_resistance", "抗火"}, {"swiftness", "迅捷"}, {"long_swiftness", "迅捷"}, {"strong_swiftness", "迅捷"},
    {"slowness", "迟缓"}, {"long_slowness", "迟缓"}, {"water_breathing", "水肺"}, {"long_water_breathing", "水肺"},
    {"healing", "治疗"}, {"strong_healing", "治疗"}, {"harming", "伤害"}, {"strong_harming", "伤害"}, {"poison", "剧毒"},
    {"long_poison", "剧毒"}, {"strong_poison", "剧毒"}, {"regeneration", "再生"}, {"long_regeneration", "再生"},
    {"strong_regeneration", "再生"}, {"strength", "力量"}, {"long_strength", "力量"}, {"strong_strength", "力量"},
    {"weakness", "虚弱"}, {"long_weakness", "虚弱"}, {"wither", "衰变"}, {"turtle_master", "神龟"},
    {"long_turtle_master", "神龟"}, {"strong_turtle_master", "神龟"}, {"slow_falling", "缓降"},
    {"long_slow_falling", "缓降"}, {"strong_slowness", "迟缓"}, {"wind_charged", "蓄风"}, {"weaving", "盘丝"},
    {"oozing", "渗浆"}, {"infested", "虫蚀"},
}};

bool isPotion(std::string_view id) {
  return id == "minecraft:potion" || id == "minecraft:splash_potion" || id == "minecraft:lingering_potion";
}

struct Kinds { std::atomic<std::uint32_t> there{0}, wanted{0}; }; // setAtHand, setWanted
Kinds gBeds, gBanners;

Kinds *kindsOf(std::string_view id) { return id == kBed ? &gBeds : id == kBanner ? &gBanners : nullptr; }

} // namespace

bool hasKinds(std::string_view id) { return id == kBed || id == kBanner || id == kArrow || isPotion(id); }

std::string withKind(std::string_view id, int number) {
  std::string out(id);
  if (!hasKinds(id)) return out;
  const int end = isPotion(id) || id == kArrow ? 256 : kColors; // potions: newer ones than here too
  if (number < (id == kArrow ? 1 : 0) || number >= end) return out;
  return out + "#" + std::to_string(number);
}

std::pair<std::string_view, int> splitKind(std::string_view item) {
  const auto at = item.find('#');
  if (at == std::string_view::npos) return {item, -1};
  int number = -1;
  const auto digits = item.substr(at + 1);
  const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), number);
  return {item.substr(0, at), error == std::errc() && end == digits.data() + digits.size() ? number : -1};
}

bool anyKind(std::string_view item) { return item == kBed || item == kBanner; }

std::string kindName(std::string_view item, bool chinese) {
  const auto [id, number] = splitKind(item);
  if (number < 0) return {};
  if (id == kBed || id == kBanner) {
    if (number >= kColors) return {};
    const bool bed = id == kBed;
    const auto dye = std::size_t(bed ? number : kColors - 1 - number);
    if (!chinese) return std::string(kDyes[dye]) + (bed ? "_bed" : "_banner");
    return std::string(kZhDyes[dye]) + (bed ? "床" : dye == 6 ? "红色旗帜" : "色旗帜"); // 粉床, but 粉红色旗帜
  }
  const bool arrow = id == kArrow;
  const auto which = std::size_t(arrow ? number - 1 : number);
  if (!(arrow || isPotion(id)) || which >= kPotions.size() || (arrow && which < 5)) return {};
  const auto &p = kPotions[which];
  const auto what = id.substr(std::string_view("minecraft:").size());
  if (!chinese) return std::string(p.id) + (arrow ? "_arrow" : "_" + std::string(what));
  const std::string_view how = arrow || what == "potion" ? "" : what == "splash_potion" ? "喷溅" : "滞留";
  if (!which) return std::string(how) + "水瓶";
  std::string out(how);
  if (!how.empty()) out += "型";
  out += p.zh;
  out += arrow ? "之箭" : "药水";
  if (p.id.starts_with("strong_")) out += " II";
  else if (p.id.starts_with("long_") && which > 4) out += "（长效）";
  return out;
}

int potionNumber(std::string_view javaId) {
  if (const auto at = javaId.find(':'); at != std::string_view::npos) javaId.remove_prefix(at + 1);
  const auto it = std::find_if(kPotions.begin(), kPotions.end(), [&](const Potion &p) { return p.id == javaId; });
  return it == kPotions.end() ? 0 : int(it - kPotions.begin());
}

int bedNumber(int color) { return color >= 0 && color < kColors ? color : -1; }
int bannerNumber(int color) { return color >= 0 && color < kColors ? kColors - 1 - color : -1; }

void setAtHand(std::string_view id, std::uint32_t numbers) {
  if (auto *k = kindsOf(id)) k->there.store(numbers, std::memory_order_relaxed);
}

void setWanted(std::string_view id, std::uint32_t numbers) {
  if (auto *k = kindsOf(id)) k->wanted.store(numbers, std::memory_order_relaxed);
}

std::string atHand(std::string item, std::string_view held) {
  const auto [id, number] = splitKind(item);
  const auto *k = kindsOf(id);
  if (!k) return item;
  const auto have = k->there.load(std::memory_order_relaxed), wanted = k->wanted.load(std::memory_order_relaxed);
  if (number >= 0 && (have >> number & 1u)) return item;
  const auto [inHand, n] = splitKind(held);
  if (inHand == id && (number < 0 || n < 0 || !(wanted >> n & 1u))) return std::string(held);
  if (number >= 0) return have & ~wanted ? withKind(id, std::countr_zero(have & ~wanted)) : item;
  // No colour told: a red bed, a black banner, as the game makes them then; better none that is wanted elsewhere.
  const int usual = id == kBed ? 14 : 0;
  const auto from = have & ~wanted ? have & ~wanted : have;
  return !from ? item : withKind(id, from >> usual & 1u ? usual : std::countr_zero(from));
}

} // namespace lamium::schematic
