#include "schematic/Neighbours.h"

#include <array>
#include <map>
#include <utility>

namespace lamium::schematic {

namespace {

constexpr std::string_view kCorner = "minecraft:corner";

const std::int32_t *intState(const BlockSpec &b, std::string_view key) {
  const auto it = b.states.find(key);
  return it == b.states.end() ? nullptr : std::get_if<std::int32_t>(&it->second);
}

int intOr0(const BlockSpec &b, std::string_view key) {
  const auto *v = intState(b, key);
  return v ? *v : 0;
}

} // namespace

bool joinsSides(std::string_view name) {
  return name.ends_with("fence") || name.ends_with("glass_pane") || name.ends_with("bars");
}

bool isFittedState(std::string_view key) {
  return key == kCorner || key.starts_with("minecraft:connection_") ||
         key == "redstone_north" || key == "redstone_east" || key == "redstone_south" || key == "redstone_west";
}

void fillStairCorners(McStructure &s) {
  // The side a stair's high half is on, clockwise from north; -1: not stairs.
  std::vector<int> facing(s.palette.size(), -1);
  bool any = false;
  for (std::size_t i = 0; i < s.palette.size(); i++) {
    const auto &b = s.palette[i];
    const auto *d = b.name.ends_with("_stairs") ? intState(b, "weirdo_direction") : nullptr;
    if (!d || *d < 0 || *d > 3) continue;
    constexpr int kCard[4] = {1, 3, 2, 0}; // east, west, south, north
    facing[i] = kCard[*d];
    any |= !b.states.contains(kCorner);
  }
  if (!any) return;
  constexpr int kDx[4] = {0, 1, 0, -1}, kDz[4] = {-1, 0, 1, 0};
  const std::size_t entries = facing.size();
  std::vector<std::array<std::int32_t, 5>> made(entries, {-1, -1, -1, -1, -1}); // the entry for each corner
  std::vector<std::int32_t> fileEntry;                                          // of ours, those from `entries` on
  auto at = [&](int x, int y, int z) -> std::int32_t { // the stairs there as the file has them, or -1
    if (x < 0 || z < 0 || x >= s.size.x || z >= s.size.z) return -1;
    auto i = s.at(x, y, z);
    if (i >= 0 && std::size_t(i) >= entries) i = std::size_t(i) < s.palette.size() ? fileEntry[std::size_t(i) - entries] : -1;
    return i >= 0 && facing[std::size_t(i)] >= 0 ? i : -1;
  };
  auto same = [&](std::int32_t a, std::int32_t b) { // the same stairs facing the same way
    if (a < 0 || facing[std::size_t(a)] != facing[std::size_t(b)]) return false;
    const auto &p = s.palette[std::size_t(a)], &q = s.palette[std::size_t(b)];
    return p.name == q.name && intOr0(p, "upside_down_bit") == intOr0(q, "upside_down_bit");
  };
  constexpr std::string_view kCorners[5] = {"none", "inner_left", "inner_right", "outer_left", "outer_right"};
  for (int x = 0; x < s.size.x; x++)
    for (int y = 0; y < s.size.y; y++)
      for (int z = 0; z < s.size.z; z++) {
        const auto i = at(x, y, z);
        if (i < 0 || s.palette[std::size_t(i)].states.contains(kCorner)) continue;
        const int f = facing[std::size_t(i)], upside = intOr0(s.palette[std::size_t(i)], "upside_down_bit");
        std::size_t corner = 0;
        // Outer: stairs across in front, toward the high half. Inner: across behind.
        for (const bool front : {true, false}) {
          const int side = front ? f : (f + 2) % 4;
          const auto j = at(x + kDx[side], y, z + kDz[side]);
          if (j < 0 || intOr0(s.palette[std::size_t(j)], "upside_down_bit") != upside) continue;
          const int g = facing[std::size_t(j)];
          if (g % 2 == f % 2) continue;
          const int free = front ? (g + 2) % 4 : g; // a stair like this one there: they stay in line
          if (same(at(x + kDx[free], y, z + kDz[free]), i)) continue;
          corner = (front ? 3 : 1) + (g == (f + 3) % 4 ? 0 : 1);
          break;
        }
        auto &entry = made[std::size_t(i)][corner];
        if (entry < 0) {
          auto b = s.palette[std::size_t(i)];
          b.states.emplace(std::string(kCorner), std::string(kCorners[corner]));
          s.palette.push_back(std::move(b));
          fileEntry.push_back(i);
          entry = std::int32_t(s.palette.size() - 1);
        }
        s.blocks[s.index(x, y, z)] = entry;
      }
}

void joinDoorHalves(McStructure &s) {
  std::vector<char> door(s.palette.size(), 0); // 1 the lower half, 2 the upper one
  bool any = false;
  for (std::size_t i = 0; i < s.palette.size(); i++)
    if (intState(s.palette[i], "door_hinge_bit"))
      door[i] = intOr0(s.palette[i], "upper_block_bit") ? 2 : 1, any = true;
  if (!any) return;
  std::map<std::pair<std::int32_t, std::int32_t>, std::pair<std::int32_t, std::int32_t>> joined;
  auto half = [&](std::int32_t i) { return i >= 0 && std::size_t(i) < door.size() ? door[std::size_t(i)] : 0; };
  for (int x = 0; x < s.size.x; x++)
    for (int y = 0; y + 1 < s.size.y; y++)
      for (int z = 0; z < s.size.z; z++) {
        auto &lower = s.blocks[s.index(x, y, z)], &upper = s.blocks[s.index(x, y + 1, z)];
        if (half(lower) != 1 || half(upper) != 2 ||
            s.palette[std::size_t(lower)].name != s.palette[std::size_t(upper)].name)
          continue;
        const auto [it, added] = joined.try_emplace({lower, upper});
        if (added) {
          const auto lo = s.palette[std::size_t(lower)], up = s.palette[std::size_t(upper)]; // copies: the palette grows
          auto take = [](BlockSpec &to, const BlockSpec &from, std::string_view key) {
            const auto v = from.states.find(key);
            const auto mine = to.states.find(key);
            if (v != from.states.end() && mine != to.states.end()) mine->second = v->second;
          };
          auto newLower = lo, newUpper = up;
          take(newLower, up, "door_hinge_bit");
          for (const auto key : {"minecraft:cardinal_direction", "direction", "open_bit"}) take(newUpper, lo, key);
          auto indexOf = [&](std::int32_t old, BlockSpec now) {
            if (now.states == s.palette[std::size_t(old)].states) return old;
            for (std::size_t k = door.size(); k < s.palette.size(); k++)
              if (s.palette[k].name == now.name && s.palette[k].states == now.states) return std::int32_t(k);
            s.palette.push_back(std::move(now));
            return std::int32_t(s.palette.size() - 1);
          };
          it->second = {indexOf(lower, std::move(newLower)), indexOf(upper, std::move(newUpper))};
        }
        lower = it->second.first, upper = it->second.second;
      }
}

} // namespace lamium::schematic
