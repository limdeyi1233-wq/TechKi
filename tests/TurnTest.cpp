// 投影旋转、镜像时方块状态跟着变得对不对。拿 Java 对照表当标准答案：每个 Java 状态按 Java 的规则转一下再换成基岩版，应该和
// 先换成基岩版再用 transformStates 转的一样。方块的每一种状态、每一种转法都试。
#include <algorithm>
#include <array>
#include <cstdio>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "assets/Image.h"
#include "schematic/JavaBlocks.h"
#include "schematic/Placement.h"
#include "schematic/Verify.h"

namespace {

using namespace lamium;
using schematic::Transform;

constexpr std::array<std::string_view, 4> kSides{"north", "east", "south", "west"}; // 顺时针

std::string turnedSide(std::string_view side, const Transform &t) {
  for (int i = 0; i < 4; i++)
    if (side == kSides[std::size_t(i)]) {
      int k = i;
      if (t.mirrorX) k = (4 - k) % 4;
      if (t.mirrorZ) k = (6 - k) % 4;
      return std::string(kSides[std::size_t((k + t.rot) % 4)]);
    }
  return std::string(side);
}

/** Java 里一个方块转过以后的状态（Block.rotate / Block.mirror 的规则：先镜像再转）。 */
schematic::JavaBlock turnJava(const schematic::JavaBlock &b, const Transform &t) {
  auto out = b;
  const bool flipped = t.mirrorX != t.mirrorZ;
  for (const auto &[key, v] : b.props) {
    if (key == "facing") {
      out.props[key] = turnedSide(v, t);
    } else if (key == "axis" && (t.rot & 1)) {
      out.props[key] = v == "x" ? "z" : v == "z" ? "x" : v;
    } else if (key == "rotation") {
      int r = std::stoi(v); // 0 朝南，顺时针
      if (t.mirrorX) r = (16 - r) % 16;
      if (t.mirrorZ) r = (24 - r) % 16;
      out.props[key] = std::to_string((r + 4 * t.rot) % 16);
    } else if (std::find(kSides.begin(), kSides.end(), key) != kSides.end()) {
      out.props[turnedSide(key, t)] = v;
    } else if (key == "orientation") { // 合成器、拼图方块：正面_顶面
      const auto bar = v.find('_');
      out.props[key] = turnedSide(v.substr(0, bar), t) + "_" + turnedSide(v.substr(bar + 1), t);
    } else if (key == "hinge" || key == "side_chain" || (key == "type" && (v == "left" || v == "right"))) {
      if (flipped) out.props[key] = v == "left" ? "right" : v == "right" ? "left" : v;
    } else if (key == "shape") {
      if (const auto bar = v.find('_'); v.starts_with("inner") || v.starts_with("outer")) { // 楼梯的拐角
        if (flipped) out.props[key] = v.substr(0, bar) + (v.ends_with("_left") ? "_right" : "_left");
      } else if (v.starts_with("ascending_")) {
        out.props[key] = "ascending_" + turnedSide(v.substr(10), t);
      } else if (bar != std::string::npos) { // 铁轨：north_south、east_west、south_east……
        const auto a = turnedSide(v.substr(0, bar), t), c = turnedSide(v.substr(bar + 1), t);
        static const std::set<std::string> kShapes = {"north_south", "east_west",  "south_east",
                                                      "south_west",  "north_west", "north_east"};
        out.props[key] = kShapes.contains(a + "_" + c) ? a + "_" + c : c + "_" + a;
      }
    }
  }
  return out;
}

/** 这个状态能不能拿来比：Java 里没有的、不起作用的不比。 */
bool comparable(const schematic::JavaBlock &java, const schematic::BlockSpec &b, std::string_view key) {
  const bool side = key == "minecraft:cardinal_direction" || key == "facing_direction" || key == "ground_sign_direction";
  if (side && !schematic::isPlacedState(b, key)) return false; // 普通南瓜的朝向；悬挂告示牌两种挂法各用一个
  if (key == "coral_fan_direction") return false; // Java 的扇子没有朝向
  if (key == "facing_direction" && b.name.ends_with("hanging_sign"))
    if (const auto r = java.props.find("rotation"); r != java.props.end() && std::stoi(r->second) % 4) return false;
  if (key != "huge_mushroom_bits") return true;
  // 蘑菇方块 1..9 是伞盖九宫格里的一块：只有朝外的面有皮。Java 里别的组合基岩版没有，表里写的是最像的
  const int v = std::get<std::int32_t>(b.states.at("huge_mushroom_bits"));
  if (v < 1 || v > 9) return true;
  const int x = (v - 1) % 3, z = (v - 1) / 3;
  const std::pair<std::string_view, bool> faces[] = {{"north", z == 0}, {"south", z == 2}, {"west", x == 0},
                                                     {"east", x == 2},  {"up", true},      {"down", false}};
  return std::all_of(std::begin(faces), std::end(faces), [&](const auto &f) {
    const auto it = java.props.find(f.first);
    return it != java.props.end() && (it->second == "true") == f.second;
  });
}

std::string show(const schematic::StateValue &v) {
  if (const auto *s = std::get_if<std::string>(&v)) return *s;
  return std::to_string(std::get<std::int32_t>(v));
}

} // namespace

/** 分成 parts 份来跑（方块状态太多），这是第 part 份。 */
int testTurning(int part, int parts) {
  const auto raw = assets::inflateRaw(std::span(schematic::detail::kJavaBlocksDeflated, schematic::detail::kJavaBlocksDeflatedSize),
                                      schematic::detail::kJavaBlocksSize);
  if (!raw) return std::printf("FAIL TurnTest: 对照表解不开\n"), 1;
  std::map<std::string, std::pair<int, std::string>> wrong; // 状态名（方块）→ 几次、第一个例子
  long checked = 0, nth = 0;
  const std::string_view text(reinterpret_cast<const char *>(raw->data()), raw->size());
  for (std::size_t pos = 0; pos < text.size();) {
    const auto end = std::min(text.find('\n', pos), text.size());
    const auto line = text.substr(pos, end - pos);
    pos = end + 1;
    const auto tab = line.find('\t');
    if (line.starts_with("B ") || tab == std::string_view::npos || nth++ % parts != part) continue;
    const auto java = schematic::parseJavaState(line.substr(0, tab));
    const auto from = schematic::javaToBedrock(java);
    if (!from) continue;
    for (int k = 1; k < 16; k++) {
      const Transform t{k & 3, (k & 4) != 0, (k & 8) != 0};
      const auto turned = turnJava(java, t);
      const auto want = turned.props == java.props ? from : schematic::javaToBedrock(turned);
      if (!want || !want->exact || want->block.name != from->block.name) continue; // Java 里没有这个状态
      const auto got = schematic::transformStates(from->block.states, t);
      checked++;
      for (const auto &[key, value] : want->block.states) {
        const auto it = got.find(key);
        if ((it != got.end() && it->second == value) || !comparable(java, from->block, key)) continue;
        auto &w = wrong[key + "  " + from->block.name];
        if (!w.first++)
          w.second = std::string(line.substr(0, tab)) + "  转 " + std::to_string(t.rot * 90) + (t.mirrorX ? " 镜像X" : "") +
                     (t.mirrorZ ? " 镜像Z" : "") + "：" + show(from->block.states.at(key)) + " 应变成 " + show(value) + "，变成了 " +
                     (it == got.end() ? "没有" : show(it->second));
      }
    }
  }
  for (const auto &[key, w] : wrong) std::printf("FAIL TurnTest: %s ×%d  %s\n", key.c_str(), w.first, w.second.c_str());
  if (checked < 100000 / parts) wrong["太少"], std::printf("FAIL TurnTest: 只比了 %ld 个\n", checked);
  return int(wrong.size());
}
