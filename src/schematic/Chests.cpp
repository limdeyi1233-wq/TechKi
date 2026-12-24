#include "schematic/Chests.h"

#include <string>
#include <variant>

namespace lamium::schematic {

int chestKind(std::string_view name) {
  if (name.starts_with("minecraft:")) name.remove_prefix(10);
  if (name == "chest") return 1;
  if (name == "trapped_chest") return 2;
  return name.ends_with("copper_chest") ? 3 : 0;
}

Chest chestOf(std::string_view name, const StateMap &states) {
  Chest c{chestKind(name), -1};
  if (!c.kind) return c;
  if (const auto it = states.find("minecraft:cardinal_direction"); it != states.end()) {
    if (const auto *side = std::get_if<std::string>(&it->second))
      c.front = *side == "north" ? 2 : *side == "south" ? 3 : *side == "west" ? 4 : *side == "east" ? 5 : -1;
  } else if (const auto old = states.find("facing_direction"); old != states.end()) {
    if (const auto *face = std::get_if<std::int32_t>(&old->second)) c.front = *face >= 2 && *face <= 5 ? *face : -1;
  }
  return c;
}

Vec3i chestRow(int front) { return front < 4 ? Vec3i{1, 0, 0} : Vec3i{0, 0, -1}; }

namespace {

/** 放 at 以前先放哪一格，只看一步；at：现在就放。 */
int stepBefore(const ChestRow &row, int at) {
  // at 旁边（side 那边）的箱子还单着：再过去那格空着，或者那格和更外面的连成了一个
  const auto alone = [&](int side) {
    const auto z = row(at + side), next = row(at + 2 * side);
    return z.stands && (!next.stands || (z.half != side && next.half == side && row(at + 3 * side).stands));
  };
  const int mine = row(at).half;
  const int joins = alone(1) ? 1 : alone(-1) ? -1 : 0;
  if (joins) {
    if (joins == mine) return at;
    if (row(at + joins).half == joins && row(at + 2 * joins).asked) return at + 2 * joins; // 它自己的另一半放好了就不连别的
    if (joins == -1 && mine == 1 && row(at + 1).asked) return at + 1; // 自己的另一半在先看的那边：它在的话先连它
    return at;
  }
  // 单个的放下以后，后看的那边再放大箱子的一半，会先来连这一个：那边的先放
  if (!mine)
    if (const auto z = row(at - 1); z.asked && z.half == -1) return at - 1;
  return at;
}

} // namespace

int chestFirst(const ChestRow &row) {
  int at = 0;
  for (int i = 0; i < 64; i++) { // 一排里一个等一个，到头为止
    const int next = stepBefore(row, at);
    if (next == at) return at;
    at = next;
  }
  return 0;
}

bool chestWaits(const ChestRow &row) { return stepBefore(row, 0) != 0; }

std::optional<Vec3i> otherHalf(const McStructure &st, const Placement &p, const Vec3i &cell) {
  const auto a = toLocal(cell.x - p.origin.x, cell.y - p.origin.y, cell.z - p.origin.z, st.size, p.transform);
  if (!a) return std::nullopt;
  const auto it = st.blockExtras.find(st.index(a->x, a->y, a->z));
  if (it == st.blockExtras.end()) return std::nullopt;
  const int dx = it->second.pairDx, dz = it->second.pairDz;
  const Vec3i b{a->x + dx, a->y, a->z + dz};
  if ((!dx && !dz) || b.x < 0 || b.z < 0 || b.x >= st.size.x || b.z >= st.size.z) return std::nullopt;
  const auto chestAt = [&](const Vec3i &c) {
    const int i = st.at(c.x, c.y, c.z);
    return i >= 0 && std::size_t(i) < st.palette.size() ? chestOf(st.palette[std::size_t(i)]) : Chest{};
  };
  if (const auto c = chestAt(*a); !c || c != chestAt(b)) return std::nullopt;
  if (const auto o = st.blockExtras.find(st.index(b.x, b.y, b.z)); o != st.blockExtras.end())
    if (const int ox = o->second.pairDx, oz = o->second.pairDz; (ox || oz) && (ox != -dx || oz != -dz)) return std::nullopt;
  const auto w = toPlaced(b.x, b.y, b.z, st.size, p.transform);
  return Vec3i{p.origin.x + w.x, p.origin.y + w.y, p.origin.z + w.z};
}

} // namespace lamium::schematic
