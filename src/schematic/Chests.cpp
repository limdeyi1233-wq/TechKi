#include "schematic/Chests.h"

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <variant>
#include <vector>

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

BlockSpec chestFacing(BlockSpec b, int front) {
  if (front < 2 || front > 5) return b;
  if (const auto it = b.states.find("minecraft:cardinal_direction"); it != b.states.end())
    it->second = std::string(std::array{"north", "south", "west", "east"}[std::size_t(front - 2)]);
  else if (const auto old = b.states.find("facing_direction"); old != b.states.end()) old->second = std::int32_t(front);
  return b;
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

namespace {

Chest chestIn(const McStructure &st, std::size_t cell) {
  const int i = st.blocks[cell];
  return i >= 0 && std::size_t(i) < st.palette.size() ? chestOf(st.palette[std::size_t(i)]) : Chest{};
}

/** Where the file says cell's other half is, whatever stands there. */
std::optional<std::size_t> otherHalfSaid(const McStructure &st, std::size_t cell) {
  const auto it = st.blockExtras.find(cell);
  if (it == st.blockExtras.end() || (!it->second.pairDx && !it->second.pairDz)) return std::nullopt;
  const auto a = st.position(cell);
  const int x = a[0] + it->second.pairDx, z = a[2] + it->second.pairDz;
  if (x < 0 || z < 0 || x >= st.size.x || z >= st.size.z) return std::nullopt;
  return st.index(x, a[1], z);
}

} // namespace

std::optional<std::size_t> otherHalf(const McStructure &st, std::size_t cell) {
  const auto b = otherHalfSaid(st, cell);
  if (!b) return std::nullopt;
  if (const auto c = chestIn(st, cell); !c || c != chestIn(st, *b)) return std::nullopt;
  const auto o = st.blockExtras.find(*b);
  const bool says = o != st.blockExtras.end() && (o->second.pairDx || o->second.pairDz);
  return !says || otherHalfSaid(st, *b) == cell ? b : std::nullopt;
}

std::optional<Vec3i> otherHalf(const McStructure &st, const Placement &p, const Vec3i &cell) {
  const auto a = toLocal(cell.x - p.origin.x, cell.y - p.origin.y, cell.z - p.origin.z, st.size, p.transform);
  const auto other = a ? otherHalf(st, st.index(a->x, a->y, a->z)) : std::nullopt;
  if (!other) return std::nullopt;
  const auto b = st.position(*other);
  const auto w = toPlaced(b[0], b[1], b[2], st.size, p.transform);
  return Vec3i{p.origin.x + w.x, p.origin.y + w.y, p.origin.z + w.z};
}

void pairUnsaidChests(McStructure &st) {
  static constexpr std::size_t kMost = 200'000; // about 40 MB
  std::vector<bool> chest(st.palette.size());
  for (std::size_t i = 0; i < chest.size(); i++) chest[i] = bool(chestOf(st.palette[i]));
  if (std::find(chest.begin(), chest.end(), true) == chest.end()) return;
  std::vector<std::size_t> unsaid; // cells, in order
  for (std::size_t cell = 0; cell < st.blocks.size() && st.blockExtras.size() + unsaid.size() < kMost; cell++) {
    const auto i = st.blocks[cell];
    if (i < 0 || std::size_t(i) >= chest.size() || !chest[std::size_t(i)]) continue;
    if (const auto it = st.blockExtras.find(cell); it == st.blockExtras.end() || !it->second.nbt) unsaid.push_back(cell);
  }
  // The cell k steps along the row of `cell`'s chest, if one like it stands there.
  const auto beside = [&](std::size_t cell, int k) -> std::optional<std::size_t> {
    const auto own = chestIn(st, cell);
    const auto row = chestRow(own.front);
    const auto a = st.position(cell);
    const int x = a[0] + row.x * k, z = a[2] + row.z * k;
    if (x < 0 || z < 0 || x >= st.size.x || z >= st.size.z) return std::nullopt;
    const auto o = st.index(x, a[1], z);
    return chestIn(st, o) == own ? std::optional(o) : std::nullopt;
  };
  const auto pair = [&](std::size_t cell, std::size_t with, bool lead) {
    const auto a = st.position(cell), b = st.position(with);
    auto &e = st.blockExtras[cell];
    e.pairDx = std::int8_t(b[0] - a[0]), e.pairDz = std::int8_t(b[2] - a[2]);
    e.pairLead = lead;
  };
  std::vector<bool> paired(unsaid.size());
  for (std::size_t n = 0; n < unsaid.size(); n++)
    for (const int k : {1, -1}) {
      const auto o = beside(unsaid[n], k);
      const auto it = o ? st.blockExtras.find(*o) : st.blockExtras.end();
      if (it == st.blockExtras.end() || !it->second.nbt || otherHalfSaid(st, *o) != unsaid[n]) continue;
      pair(unsaid[n], *o, !it->second.pairLead);
      paired[n] = true;
      break;
    }
  for (std::size_t n = 0; n < unsaid.size(); n++)
    for (const int k : {1, -1}) { // as in the game: the first like it that stands there already and is still alone
      const auto o = paired[n] ? std::nullopt : beside(unsaid[n], k);
      if (!o || *o > unsaid[n]) continue;
      const auto at = std::lower_bound(unsaid.begin(), unsaid.begin() + std::ptrdiff_t(n), *o);
      const auto m = std::size_t(at - unsaid.begin());
      if (m == n || *at != *o || paired[m]) continue;
      pair(*o, unsaid[n], true);
      pair(unsaid[n], *o, false);
      paired[n] = paired[m] = true;
    }
  const auto nothing = std::make_shared<const std::string>();
  for (const auto cell : unsaid) st.blockExtras[cell].nbt = nothing;
}

int sideOf(int dx, int dz) { return dz < 0 ? 2 : dz > 0 ? 3 : dx < 0 ? 4 : dx > 0 ? 5 : 0; }

std::optional<int> chestSide(const McStructure &st, const Placement &p, const Vec3i &cell) {
  if (const auto other = otherHalf(st, p, cell)) return sideOf(other->x - cell.x, other->z - cell.z);
  const auto a = toLocal(cell.x - p.origin.x, cell.y - p.origin.y, cell.z - p.origin.z, st.size, p.transform);
  if (!a) return std::nullopt;
  const auto it = st.blockExtras.find(st.index(a->x, a->y, a->z));
  if (it == st.blockExtras.end() || !it->second.nbt || it->second.pairDx || it->second.pairDz) return std::nullopt;
  return 0;
}

Opened openedAt(const McStructure &st, std::size_t cell) {
  Opened out;
  const auto mine = st.blockExtras.find(cell);
  if (mine == st.blockExtras.end()) return out;
  const auto other = otherHalf(st, cell);
  const auto theirs = other ? st.blockExtras.find(*other) : st.blockExtras.end();
  out.both = other.has_value();
  // 文件里两半都说自己领头、或者都没说：坐标小的在前
  const bool lead = theirs == st.blockExtras.end() || mine->second.pairLead != theirs->second.pairLead ? mine->second.pairLead
                                                                                                       : cell < *other;
  const auto add = [&](const BlockExtra &e, bool second) {
    for (auto s : e.slots) {
      if (out.both && (s.slot < 0 || std::size_t(s.slot) >= kChestSlots)) continue;
      s.slot += second ? int(kChestSlots) : 0;
      out.slots.push_back(std::move(s));
    }
  };
  if (theirs != st.blockExtras.end() && !lead) add(theirs->second, false);
  add(mine->second, out.both && !lead);
  if (theirs != st.blockExtras.end() && lead) add(theirs->second, true);
  return out;
}

bool sameContents(const std::vector<std::pair<std::string, int>> &world, const Opened &file) {
  if (file.both && world.size() != 2 * kChestSlots) return false;
  const auto same = [&](std::size_t turned) { // 世界里从第 turned 格起算
    std::vector<std::pair<std::string, int>> want(world.size());
    for (const auto &s : file.slots) {
      if (s.slot < 0 || std::size_t(s.slot) >= want.size()) return false;
      want[(std::size_t(s.slot) + turned) % want.size()] = {s.id, s.count};
    }
    return want == world;
  };
  return same(0) || (file.both && same(kChestSlots));
}

} // namespace lamium::schematic
