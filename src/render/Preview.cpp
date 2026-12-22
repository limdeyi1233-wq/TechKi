#include "render/Preview.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <unordered_set>

namespace lamium::render {

namespace {

constexpr int kEveryBlock = 32;           // the longest side up to which every block is outlined
constexpr std::size_t kMostLumps = 50000; // more take too long to go through

struct Part { // a piece of an edge, one lump long, for one face
  std::uint64_t line; // which line of the lattice: its axis and its place on the other two
  std::int32_t along;
  PreviewEdge::Face face;
};

std::uint64_t packed(int x, int y, int z) {
  return std::uint64_t(std::uint32_t(x)) << 42 | std::uint64_t(std::uint32_t(y)) << 21 | std::uint32_t(z);
}

/** Nothing when that many lumps would take too long, and too much memory. */
std::optional<std::vector<PreviewEdge>> edgesOf(const std::vector<std::array<int, 3>> &cells, const std::array<int, 3> &size,
                                                const std::function<bool(int, int, int)> &solid, int lump,
                                                bool everyBlock) {
  std::unordered_set<std::uint64_t> taken;
  std::vector<std::array<int, 3>> lumps;
  for (const auto &c : cells) {
    const std::array<int, 3> l{c[0] / lump, c[1] / lump, c[2] / lump};
    if (!taken.insert(packed(l[0], l[1], l[2])).second) continue;
    if (lumps.size() == kMostLumps) return std::nullopt;
    lumps.push_back(l);
  }
  const auto place = [&](int axis, int l) { return float(std::min(l * lump, size[std::size_t(axis)])); };
  std::vector<Part> parts;
  for (const auto &l : lumps)
    for (int axis = 0; axis < 3; axis++)
      for (const bool plus : {false, true}) {
        auto n = l;
        n[std::size_t(axis)] += plus ? 1 : -1;
        const int at = n[std::size_t(axis)];
        if (at >= 0 && at * lump < size[std::size_t(axis)] &&
            (taken.count(packed(n[0], n[1], n[2])) || // or one with no free side at all: a single cell tells
             solid(n[0] * lump, n[1] * lump, n[2] * lump)))
          continue;
        const int plane = l[std::size_t(axis)] + (plus ? 1 : 0);
        const PreviewEdge::Face face{std::int8_t(axis), plus, place(axis, plane)};
        for (const int run : {(axis + 1) % 3, (axis + 2) % 3}) { // its four sides
          const int other = 3 - axis - run;
          for (int side = 0; side < 2; side++) {
            std::array<int, 3> p{};
            p[std::size_t(axis)] = plane;
            p[std::size_t(other)] = l[std::size_t(other)] + side;
            const int u = p[std::size_t((run + 1) % 3)], v = p[std::size_t((run + 2) % 3)];
            parts.push_back({std::uint64_t(run) << 60 | std::uint64_t(u) << 30 | std::uint64_t(v), l[std::size_t(run)], face});
          }
        }
      }
  std::sort(parts.begin(), parts.end(), [](const Part &a, const Part &b) {
    if (a.line != b.line) return a.line < b.line;
    if (a.along != b.along) return a.along < b.along;
    if (a.face.axis != b.face.axis) return a.face.axis < b.face.axis;
    if (a.face.plus != b.face.plus) return a.face.plus < b.face.plus;
    return a.face.at < b.face.at;
  });
  std::vector<PreviewEdge> out;
  std::uint64_t line = ~std::uint64_t(0); // of the last edge
  std::int32_t end = 0;                   // where it ends so far
  for (std::size_t i = 0; i < parts.size();) {
    PreviewEdge e;
    std::size_t n = 0, j = i;
    for (; j < parts.size() && parts[j].line == parts[i].line && parts[j].along == parts[i].along; j++)
      if (n < e.faces.size()) e.faces[n++] = parts[j].face;
    const auto &p = parts[i];
    i = j;
    if (!everyBlock && n == 2 && e.faces[0] == e.faces[1]) continue; // a flat side goes on
    const int run = int(p.line >> 60), u = int(p.line >> 30 & 0x3FFFFFFF), v = int(p.line & 0x3FFFFFFF);
    const auto point = [&](int along) {
      std::array<double, 3> q{};
      q[std::size_t(run)] = place(run, along);
      q[std::size_t((run + 1) % 3)] = place((run + 1) % 3, u);
      q[std::size_t((run + 2) % 3)] = place((run + 2) % 3, v);
      return Vec3{q[0], q[1], q[2]};
    };
    if (p.line == line && p.along == end && out.back().faces == e.faces) {
      out.back().b = point(p.along + 1); // straight on
    } else {
      e.a = point(p.along);
      e.b = point(p.along + 1);
      out.push_back(e);
    }
    line = p.line;
    end = p.along + 1;
  }
  return out;
}

} // namespace

bool PreviewEdge::seenFrom(const Vec3 &eye) const {
  const double e[3] = {eye.x, eye.y, eye.z};
  return std::any_of(faces.begin(), faces.end(), [&](const Face &f) {
    return f.axis >= 0 && (f.plus ? e[f.axis] > f.at : e[f.axis] < f.at);
  });
}

PreviewModel previewModel(const std::vector<std::array<int, 3>> &cells, const std::array<int, 3> &size,
                          const std::function<bool(int, int, int)> &solid, std::size_t maxEdges) {
  PreviewModel m;
  if (cells.empty()) return m;
  m.lump = std::max(1, int(std::ceil(std::sqrt(double(cells.size()) / double(kMostLumps)))));
  const int longest = std::max({size[0], size[1], size[2], 1});
  bool everyBlock = m.lump == 1 && longest <= kEveryBlock;
  while (true) {
    auto edges = edgesOf(cells, size, solid, m.lump, everyBlock);
    if (edges && (edges->size() <= maxEdges || (m.lump >= longest && !everyBlock))) {
      m.edges = std::move(*edges);
      return m;
    }
    if (everyBlock) everyBlock = false;
    else m.lump += std::max(1, m.lump / 3);
  }
}

} // namespace lamium::render
