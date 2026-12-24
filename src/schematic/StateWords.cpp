#include "schematic/StateWords.h"

#include <algorithm>
#include <array>

namespace lamium::schematic {

namespace {

std::string_view shortName(std::string_view n) {
  constexpr std::string_view kNs = "minecraft:";
  return n.starts_with(kNs) ? n.substr(kNs.size()) : n;
}

std::string_view strState(const BlockSpec &b, std::string_view key) {
  const auto it = b.states.find(key);
  const auto *v = it == b.states.end() ? nullptr : std::get_if<std::string>(&it->second);
  return v ? std::string_view(*v) : std::string_view();
}

int intState(const BlockSpec &b, std::string_view key, int none = 0) {
  const auto it = b.states.find(key);
  const auto *v = it == b.states.end() ? nullptr : std::get_if<std::int32_t>(&it->second);
  return v ? std::clamp(*v, -1000, 1000) : none; // a damaged file may have any number
}

// Sides as facing_direction numbers them; the opposite one is side ^ 1.
constexpr int kDown = 0, kUp = 1, kNorth = 2, kSouth = 3, kWest = 4, kEast = 5;
constexpr std::array<std::string_view, 6> kNames = {"down", "up", "north", "south", "west", "east"};

std::string word(int side) {
  constexpr const char *kWords[6] = {"下", "上", "北", "南", "西", "东"};
  return kWords[std::size_t(side)];
}

int named(std::string_view name) {
  const auto it = std::find(kNames.begin(), kNames.end(), name);
  return it == kNames.end() ? -1 : int(it - kNames.begin());
}

std::string toward(int side) { return "朝" + word(side); }

/** What it is fixed to. */
std::string fixedTo(int side) { return side == kDown ? "在地上" : side == kUp ? "贴在顶上" : "贴在" + word(side) + "边"; }

/** Turned half round it is the same. */
std::string along(int side) { return side == kNorth || side == kSouth ? "南北向" : "东西向"; }

/** A list of sides: 「南、西」. */
std::string sides(int bits, std::array<int, 6> order) {
  std::string out;
  for (std::size_t i = 0; i < order.size(); i++)
    if (order[i] >= 0 && bits >> i & 1) out += (out.empty() ? "" : "、") + word(order[i]);
  return out;
}

/** The side a direction state names: cardinal or facing direction, or the old direction (0 south … 3 east); -1 none. */
int sideOf(const BlockSpec &b, std::string_view key) {
  if (const auto s = strState(b, key); !s.empty()) return named(s);
  const int v = intState(b, key, -1);
  if (key == "facing_direction") return v >= 0 && v < 6 ? v : -1;
  constexpr int kOld[4] = {kSouth, kWest, kNorth, kEast};
  return v >= 0 && v < 4 ? kOld[v] : -1;
}

std::optional<std::string> directionWords(const BlockSpec &b, std::string_view n, std::string_view key) {
  const int side = sideOf(b, key);
  if (side < 0) return std::nullopt;
  const bool open = intState(b, "open_bit");
  if (n.ends_with("trapdoor")) { // 0 east, 1 west, 2 south, 3 north: away from the side it hangs on
    constexpr int kHangs[4] = {kWest, kEast, kNorth, kSouth};
    return "挂在" + word(kHangs[intState(b, key) & 3]) + "边";
  }
  if (b.states.contains("door_hinge_bit")) { // its panel while it is closed; the old numbers start with facing east
    constexpr int kOld[4] = {kWest, kNorth, kEast, kSouth};
    const int panel = !strState(b, key).empty() ? side == kSouth ? kWest : side == kWest ? kNorth : side == kNorth ? kEast : kSouth
                                                : kOld[intState(b, key) & 3];
    return (open ? "关上时门板在" : "门板在") + word(panel) + "边";
  }
  if (n.ends_with("fence_gate")) return open ? "往" + word(side) + "开" : side == kNorth || side == kSouth ? "朝南北" : "朝东西";
  if (n == "bell" || n == "grindstone") {
    const auto on = strState(b, "attachment");
    if (on == "hanging" && n == "bell") return std::string();
    if (on == "side") return fixedTo(side ^ 1); // both look away from the wall
    if (on == "multiple") return side == kNorth || side == kSouth ? "夹在南北之间" : "夹在东西之间";
    return side == kNorth || side == kSouth ? "朝南北" : "朝东西";
  }
  if (n.ends_with("anvil") || n.ends_with("campfire") || n == "stonecutter_block") return along(side);
  if (n.ends_with("_repeater") || n.ends_with("_comparator")) return "输出朝" + word(side ^ 1); // it names the input's side
  if (n == "piston" || n == "sticky_piston" || n == "end_rod") return toward(side < 2 ? side : side ^ 1); // the wrong way round there
  if (n.ends_with("button") || n == "tripwire_hook") return fixedTo(side ^ 1);
  if (n == "ladder") return fixedTo(side ^ 1);
  if (n == "cocoa") return fixedTo(side);
  if (n.ends_with("bed")) return "床头朝" + word(side);
  if (n == "observer") return "脸朝" + word(side);
  if (n == "hopper" || n == "dispenser" || n == "dropper") return "口朝" + word(side);
  if (n == "barrel") return "盖子朝" + word(side);
  if ((n.ends_with("skull") || n.ends_with("_head")) && side < 2) return "放在地上";
  return toward(side);
}

std::string count(int n, const char *unit) { return std::to_string(n) + " " + unit; }

} // namespace

std::optional<std::string> stateWords(const BlockSpec &b, std::string_view key) {
  const auto it = b.states.find(key);
  if (it == b.states.end()) return std::nullopt;
  const auto n = shortName(b.name);
  const auto text = strState(b, key);
  const int v = intState(b, key, -1);
  const auto bit = [&](const char *yes, const char *no) -> std::optional<std::string> { return v > 0 ? yes : no; };
  const auto among = [&](std::initializer_list<const char *> words) -> std::optional<std::string> {
    if (v < 0 || std::size_t(v) >= words.size()) return std::nullopt;
    return *(words.begin() + v);
  };

  if (key == "minecraft:cardinal_direction" || key == "minecraft:facing_direction" || key == "facing_direction" || key == "direction")
    return directionWords(b, n, key);
  if (key == "weirdo_direction") return among({"高的一边朝东", "高的一边朝西", "高的一边朝南", "高的一边朝北"});
  if (key == "upside_down_bit") return n.ends_with("trapdoor") ? bit("在上半", "在下半") : bit("倒着放", "正着放");
  if (key == "minecraft:vertical_half" && !text.empty()) return text == "top" ? "在上半" : "在下半";
  if (key == "top_slot_bit") return bit("在上半", "在下半");
  if (key == "upper_block_bit") return bit("上半", "下半");
  if (key == "open_bit") return bit("开着", "关着");
  if (key == "door_hinge_bit") return bit("合页在右", "合页在左");
  if (key == "head_piece_bit") return bit("床头这半", "床尾这半");
  if (key == "pillar_axis" || key == "portal_axis") {
    if (text == "x") return "东西向";
    if (text == "z") return "南北向";
    if (text == "y") return "竖着";
    return std::nullopt;
  }
  if (key == "rail_direction")
    return among({"南北向", "东西向", "往东上坡", "往西上坡", "往北上坡", "往南上坡", "弯：南和东", "弯：南和西", "弯：北和西", "弯：北和东"});
  if (key == "torch_facing_direction") {
    const int side = named(text);
    return side < 2 ? "插在地上" : "插在" + word(side) + "边的方块上";
  }
  if (key == "lever_direction") {
    const bool ceiling = text.starts_with("down");
    if (text.ends_with("east_west") || text.ends_with("north_south"))
      return std::string(ceiling ? "贴在顶上" : "在地上") + (text.ends_with("east_west") ? "、东西向" : "、南北向");
    const int side = named(text);
    if (side < 2) return std::nullopt;
    return fixedTo(side ^ 1);
  }
  if (key == "attachment") {
    if (text == "standing") return "放在地上";
    if (text == "hanging") return "吊在上面";
    if (text == "side") return "挂在一面墙上";
    if (text == "multiple") return "夹在两面墙之间";
    return std::nullopt;
  }
  if (key == "hanging") {
    if (n.ends_with("hanging_sign")) return bit("吊在上面的方块下", "挂在旁边的方块上");
    if (n.ends_with("lantern")) return bit("吊着", "放在地上");
    if (n.ends_with("dripstone") || n == "sulfur_spike" || n == "icicle") return bit("朝下", "朝上");
    if (n == "mangrove_propagule") return bit("吊着", "种在地上");
    return std::nullopt;
  }
  if (key == "attached_bit" && n.ends_with("hanging_sign")) return bit("链子收成一点", "两条链子平行");
  if (key == "ground_sign_direction") // which way its front looks, in sixteenths clockwise from the south
    return among({"朝南", "朝南偏西", "朝西南", "朝西偏南", "朝西", "朝西偏北", "朝西北", "朝北偏西", "朝北", "朝北偏东", "朝东北",
                  "朝东偏北", "朝东", "朝东偏南", "朝东南", "朝南偏东"});
  if (key == "coral_direction") return among({"朝西", "朝东", "朝北", "朝南"});
  if (key == "minecraft:block_face") return named(text) < 0 ? std::nullopt : std::optional(toward(named(text)));
  if (key == "orientation") { // "up_east": the front up, its top to the east
    const auto cut = text.find('_');
    const int front = named(text.substr(0, cut)), top = cut == std::string_view::npos ? -1 : named(text.substr(cut + 1));
    if (front < 0 || top < 0) return std::nullopt;
    return front < 2 ? toward(front) + "、上边朝" + word(top) : toward(front);
  }
  if (key == "repeater_delay" && v >= 0) return count(v + 1, "档");
  if (key == "output_subtract_bit") return bit("相减模式", "比较模式");
  if (key == "candles" && v >= 0) return count(v + 1, "根");
  if (key == "cluster_count" && v >= 0) return count(v + 1, "个");
  if (key == "turtle_egg_count") return count(text == "four_egg" ? 4 : text == "three_egg" ? 3 : text == "two_egg" ? 2 : 1, "个");
  if (key == "growth" && v >= 0 && (n == "pink_petals" || n == "wildflowers" || n == "leaf_litter")) return count(v + 1, "片");
  if (key == "height" && n == "snow_layer" && v >= 0) return count(v + 1, "层");
  if (key == "respawn_anchor_charge" && v >= 0) return v ? "充能 " + count(v, "格") : "没充能";
  if (key == "bite_counter" && v >= 0) return v ? "吃了 " + count(v, "口") : "没吃过";
  if (key == "cauldron_liquid") return text == "water" ? "装水" : text == "lava" ? "装岩浆" : "装细雪";
  if (key == "fill_level" && v >= 0) return v == 0 ? "空的" : v >= 6 ? "满的" : "装到 " + std::to_string(v) + "/6";
  if (key == "lit") return n.ends_with("candle") || n.ends_with("candle_cake") ? bit("点着", "没点着") : bit("亮着", "没亮");
  if (key == "extinguished") return bit("灭着", "点着");
  if (key == "end_portal_eye_bit") return bit("有末影之眼", "没有末影之眼");
  if (key == "conditional_bit") return bit("有条件", "无条件");
  if (key == "books_stored" && v >= 0) {
    std::string places;
    for (int i = 0; i < 6; i++)
      if (v >> i & 1) places += (places.empty() ? "" : "、") + std::to_string(i + 1);
    return places.empty() ? "没有书" : "第 " + places + " 格有书";
  }
  if (key == "vine_direction_bits" && v >= 0) {
    const auto on = sides(v, {kSouth, kWest, kNorth, kEast, -1, -1});
    return on.empty() ? "贴在顶上" : "贴在" + on + "边";
  }
  if (key == "multi_face_direction_bits" && v >= 0) {
    const auto on = sides(v, {kDown, kUp, kSouth, kWest, kNorth, kEast});
    return on.empty() ? std::nullopt : std::optional("贴在" + on + "面");
  }
  if (key == "sea_grass_type") return text == "double_top" ? "上半" : text == "double_bot" ? "下半" : "矮的";
  if (key == "structure_block_type") {
    static constexpr std::pair<std::string_view, const char *> kModes[] = {
        {"save", "保存模式"}, {"load", "加载模式"}, {"corner", "角落模式"}, {"data", "数据模式"}, {"export", "3D 导出模式"}};
    for (const auto &[mode, words] : kModes)
      if (text == mode) return words;
  }
  return std::nullopt;
}

} // namespace lamium::schematic
