#include "schematic/DataDiff.h"

#include <array>
#include <cmath>
#include <variant>

#include "schematic/BlockEntities.h"
#include "schematic/Chests.h"
#include "schematic/Materials.h"
#include "schematic/Names.h"
#include "schematic/Verify.h"

namespace lamium::schematic {

namespace {

constexpr std::string_view kNoteBlock = "minecraft:noteblock", kPot = "minecraft:flower_pot";

bool isBox(std::string_view name) { return name.ends_with("shulker_box"); }

/** 方块实体里「看哪边」的一格：0 下 … 5 东。 */
std::string faceWord(int face) {
  static constexpr const char *kTo[6] = {"下", "上", "北", "南", "西", "东"};
  return face >= 0 && face < 6 ? kTo[face] : "";
}

BlockSpec turnedTo(const BlockSpec &b, int turn) {
  BlockSpec out;
  out.name = b.name;
  out.turn = std::int8_t(turn);
  return out;
}

} // namespace

BlockSpec withData(BlockSpec b, const BlockExtra &extra) {
  // 1.21.40 以前的文件里头颅都是这一个方块，哪一种在方块实体里
  static constexpr std::array<const char *, 7> kHeads = {"skeleton_skull", "wither_skeleton_skull", "zombie_head", "player_head",
                                                         "creeper_head",   "dragon_head",           "piglin_head"};
  if (extra.head > 0 && extra.head < int(kHeads.size()) && b.name == "minecraft:skeleton_skull")
    b.name = std::string("minecraft:") + kHeads[std::size_t(extra.head)];
  if (extra.color >= 0 && takesColor(b.name)) b.color = std::int8_t(extra.color);
  if (extra.facing >= 0 && isBox(b.name)) b.turn = extra.facing;
  if (extra.yaw)
    if (const auto it = b.states.find("facing_direction"); it != b.states.end())
      if (const auto *up = std::get_if<std::int32_t>(&it->second); up && *up == 1) // 放在地上的
        b.turn = std::int8_t(int(std::lround(std::remainder(*extra.yaw, 360.0f) / 22.5f)) & 15);
  if (b.name == kPot && !extra.plant.empty()) b.inside = extra.plant;
  if (b.name == "minecraft:frame" || b.name == "minecraft:glow_frame") b.inside = extra.framed, b.spin = extra.spin;
  return b;
}

bool mayHaveData(const BlockSpec &want) {
  return want.color >= 0 || want.turn >= 0 || want.name == kNoteBlock || want.name == kPot || chestKind(want.name);
}

bool hasData(const BlockSpec &want, const BlockExtra *file) {
  if (want.color >= 0 || want.turn >= 0) return true;
  if (want.name == kNoteBlock) return file && file->note >= 0;
  if (want.name == kPot) return !want.inside.empty() || (file && file->nbt);
  return chestKind(want.name) && file && file->nbt;
}

DataDiff dataDiff(const BlockSpec &want, const BlockExtra *file, const BlockSpec &have, const BlockExtra &world) {
  DataDiff d;
  const auto differs = [&](DataDiff::What what, int a, int b) {
    if (a < 0 || b < 0 || a == b) return false;
    d.what = what, d.want = a, d.have = b;
    return true;
  };
  if (differs(DataDiff::What::Colour, want.color, have.color) || differs(DataDiff::What::Turn, want.turn, have.turn)) return d;
  if (want.name == kNoteBlock) {
    differs(DataDiff::What::Pitch, file ? file->note : -1, world.note);
  } else if (want.name == kPot && hasData(want, file) && runningName(want.inside) != runningName(have.inside)) {
    d.what = DataDiff::What::Plant;
    d.wantPlant = want.inside, d.havePlant = have.inside;
  }
  return d;
}

std::string turnWords(const BlockSpec &b) {
  if (b.turn < 0) return {};
  if (isBox(b.name)) return "朝" + faceWord(b.turn);
  static constexpr const char *kTo[16] = {"北", "北偏东", "东北", "东偏北", "东", "东偏南", "东南", "南偏东",
                                          "南", "南偏西", "西南", "西偏南", "西", "西偏北", "西北", "北偏西"};
  return std::string("朝") + kTo[b.turn & 15];
}

std::string dataWord(const BlockSpec &want, const DataDiff &d) {
  switch (d.what) {
  case DataDiff::What::Colour: return "颜色不对";
  case DataDiff::What::Turn: return isBox(want.name) ? "开口不对" : "朝向不对";
  case DataDiff::What::Pitch: return "音高不对";
  case DataDiff::What::Plant: return d.havePlant.empty() ? "没种" : d.wantPlant.empty() ? "多种了" : "种错了";
  case DataDiff::What::Pair: return d.have <= 0 ? "没连上" : d.want <= 0 ? "不该连" : "连错了";
  case DataDiff::What::None: break;
  }
  return {};
}

namespace {

std::string colouredName(const BlockSpec &b, int color, bool chinese) {
  BlockSpec c;
  c.name = b.name;
  c.color = std::int8_t(color);
  return displayName(shownAs(c), chinese);
}

} // namespace

std::string dataChange(const BlockSpec &want, const DataDiff &d, bool chinese) {
  const std::string name = displayName(want.name, chinese);
  switch (d.what) {
  case DataDiff::What::Colour: return colouredName(want, d.have, chinese) + " → " + colouredName(want, d.want, chinese);
  case DataDiff::What::Turn: return name + " " + turnWords(turnedTo(want, d.have)) + " → " + turnWords(turnedTo(want, d.want));
  case DataDiff::What::Pitch: return name + " " + std::to_string(d.have) + " → " + std::to_string(d.want);
  case DataDiff::What::Plant:
    if (d.havePlant.empty()) return name + "：" + displayName(d.wantPlant, chinese);
    if (d.wantPlant.empty()) return name + "：" + displayName(d.havePlant, chinese);
    return name + "：" + displayName(d.havePlant, chinese) + " → " + displayName(d.wantPlant, chinese);
  case DataDiff::What::Pair:
    if (d.want <= 0) return name + "（" + faceWord(d.have) + "边那个）";
    return name + "（该连" + faceWord(d.want) + "边那个）";
  case DataDiff::What::None: break;
  }
  return name;
}

std::string dataLine(const BlockSpec &want, const DataDiff &d, bool chinese) {
  switch (d.what) {
  case DataDiff::What::Colour:
    return "颜色不对：应该是" + colouredName(want, d.want, chinese) + "，现在是" + colouredName(want, d.have, chinese);
  case DataDiff::What::Turn:
    return dataWord(want, d) + "：应该" + turnWords(turnedTo(want, d.want)) + "，现在" + turnWords(turnedTo(want, d.have));
  case DataDiff::What::Pitch:
    return "音高不对：应该是 " + std::to_string(d.want) + "，现在是 " + std::to_string(d.have) + "，再点 " +
           std::to_string((d.want - d.have + 25) % 25) + " 下";
  case DataDiff::What::Plant:
    if (d.havePlant.empty()) return "还没种：应该种着" + displayName(d.wantPlant, chinese);
    if (d.wantPlant.empty()) return "应该是空的，现在种着" + displayName(d.havePlant, chinese);
    return "种错了：应该是" + displayName(d.wantPlant, chinese) + "，现在是" + displayName(d.havePlant, chinese);
  case DataDiff::What::Pair:
    if (d.want <= 0) return "应该是单个的，现在和" + faceWord(d.have) + "边那个连成了大箱子";
    if (d.have <= 0) return "还没和" + faceWord(d.want) + "边那个连成大箱子：拆掉这个再放";
    return "连错了：应该和" + faceWord(d.want) + "边那个连成大箱子，现在连着" + faceWord(d.have) + "边的，拆掉这个再放";
  case DataDiff::What::None: break;
  }
  return {};
}

} // namespace lamium::schematic
