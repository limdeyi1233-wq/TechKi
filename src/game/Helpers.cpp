#include "game/Helpers.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace lamium::game::helpers {

namespace {

using ghostgl::HelperMesh;
using ghostgl::HelperVertex;

struct Rect {
  std::uint8_t x0, z0, x1, z1; // in 1/240 of a block, x east, z south (north at the top)
};
struct Glyph {
  int count;
  Rect rects[12];
};
// What the shader pack draws for each power, measured from its shader: the number (3 × 5 pixels of 1/30 block),
// a line, the four bits, a line.
constexpr Glyph kGlyphs[16] = {
    {6, {{108, 92, 132, 100}, {108, 100, 116, 124}, {124, 100, 132, 124}, {108, 124, 132, 132}, {96, 136, 144, 138}, {96, 146, 144, 148}}},
    {6, {{108, 92, 124, 100}, {116, 100, 124, 124}, {108, 124, 132, 132}, {96, 136, 144, 138}, {132, 140, 144, 144}, {96, 146, 144, 148}}},
    {8, {{108, 92, 132, 100}, {124, 100, 132, 108}, {108, 108, 132, 116}, {108, 116, 116, 124}, {108, 124, 132, 132}, {96, 136, 144, 138}, {120, 140, 132, 144}, {96, 146, 144, 148}}},
    {8, {{108, 92, 132, 100}, {124, 100, 132, 108}, {108, 108, 132, 116}, {124, 116, 132, 124}, {108, 124, 132, 132}, {96, 136, 144, 138}, {120, 140, 144, 144}, {96, 146, 144, 148}}},
    {7, {{108, 92, 116, 108}, {124, 92, 132, 108}, {108, 108, 132, 116}, {124, 116, 132, 132}, {96, 136, 144, 138}, {108, 140, 120, 144}, {96, 146, 144, 148}}},
    {9, {{108, 92, 132, 100}, {108, 100, 116, 108}, {108, 108, 132, 116}, {124, 116, 132, 124}, {108, 124, 132, 132}, {96, 136, 144, 138}, {108, 140, 120, 144}, {132, 140, 144, 144}, {96, 146, 144, 148}}},
    {9, {{108, 92, 132, 100}, {108, 100, 116, 108}, {108, 108, 132, 116}, {108, 116, 116, 124}, {124, 116, 132, 124}, {108, 124, 132, 132}, {96, 136, 144, 138}, {108, 140, 132, 144}, {96, 146, 144, 148}}},
    {6, {{108, 92, 132, 100}, {108, 100, 116, 104}, {124, 100, 132, 132}, {96, 136, 144, 138}, {108, 140, 144, 144}, {96, 146, 144, 148}}},
    {10, {{108, 92, 132, 100}, {108, 100, 116, 108}, {124, 100, 132, 108}, {108, 108, 132, 116}, {108, 116, 116, 124}, {124, 116, 132, 124}, {108, 124, 132, 132}, {96, 136, 144, 138}, {96, 140, 108, 144}, {96, 146, 144, 148}}},
    {10, {{108, 92, 132, 100}, {108, 100, 116, 108}, {124, 100, 132, 108}, {108, 108, 132, 116}, {124, 116, 132, 124}, {108, 124, 132, 132}, {96, 136, 144, 138}, {96, 140, 108, 144}, {132, 140, 144, 144}, {96, 146, 144, 148}}},
    {10, {{96, 92, 112, 100}, {120, 92, 144, 100}, {104, 100, 112, 124}, {120, 100, 128, 124}, {136, 100, 144, 124}, {96, 124, 144, 132}, {96, 136, 144, 138}, {96, 140, 108, 144}, {120, 140, 132, 144}, {96, 146, 144, 148}}},
    {9, {{96, 92, 112, 100}, {120, 92, 136, 100}, {104, 100, 112, 124}, {128, 100, 136, 124}, {96, 124, 144, 132}, {96, 136, 144, 138}, {96, 140, 108, 144}, {120, 140, 144, 144}, {96, 146, 144, 148}}},
    {10, {{96, 92, 112, 100}, {120, 92, 144, 100}, {104, 100, 112, 124}, {136, 100, 144, 108}, {120, 108, 144, 116}, {120, 116, 128, 124}, {96, 124, 144, 132}, {96, 136, 144, 138}, {96, 140, 120, 144}, {96, 146, 144, 148}}},
    {11, {{96, 92, 112, 100}, {120, 92, 144, 100}, {104, 100, 112, 124}, {136, 100, 144, 108}, {120, 108, 144, 116}, {136, 116, 144, 124}, {96, 124, 144, 132}, {96, 136, 144, 138}, {96, 140, 120, 144}, {132, 140, 144, 144}, {96, 146, 144, 148}}},
    {10, {{96, 92, 112, 100}, {120, 92, 128, 108}, {136, 92, 144, 108}, {104, 100, 112, 124}, {120, 108, 144, 116}, {136, 116, 144, 132}, {96, 124, 120, 132}, {96, 136, 144, 138}, {96, 140, 132, 144}, {96, 146, 144, 148}}},
    {10, {{96, 92, 112, 100}, {120, 92, 144, 100}, {104, 100, 112, 124}, {120, 100, 128, 108}, {120, 108, 144, 116}, {136, 116, 144, 124}, {96, 124, 144, 132}, {96, 136, 144, 138}, {96, 140, 144, 144}, {96, 146, 144, 148}}},
};

struct Rgb {
  std::uint8_t r = 0, g = 0, b = 0;
};

struct Builder {
  HelperMesh &m;
  double ox, oy, oz;

  void flat(double x0, double z0, double x1, double z1, double y, Rgb c = {}) {
    const double p[4][3] = {{x0, y, z0}, {x1, y, z0}, {x1, y, z1}, {x0, y, z1}};
    put(p, c);
  }
  void wallX(double x, double z0, double z1, double y0, double y1, Rgb c = {}) {
    const double p[4][3] = {{x, y0, z0}, {x, y0, z1}, {x, y1, z1}, {x, y1, z0}};
    put(p, c);
  }
  void wallZ(double z, double x0, double x1, double y0, double y1, Rgb c = {}) {
    const double p[4][3] = {{x0, y0, z}, {x1, y0, z}, {x1, y1, z}, {x0, y1, z}};
    put(p, c);
  }
  void put(const double p[4][3], Rgb c) {
    const auto base = std::uint32_t(m.vertices.size());
    for (int i = 0; i < 4; i++) {
      HelperVertex v{};
      v.pos[0] = float(p[i][0] - ox);
      v.pos[1] = float(p[i][1] - oy);
      v.pos[2] = float(p[i][2] - oz);
      v.uv[0] = v.uv[1] = 0.5f;
      v.color[0] = c.r, v.color[1] = c.g, v.color[2] = c.b;
      v.color[3] = 255;
      m.vertices.push_back(v);
    }
    for (std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) m.indices.push_back(base + i);
  }
};

void occludersFromSurface(Builder &b, const SurfaceMap &s) {
  constexpr int kU = SurfaceMap::kUnknown;
  for (int z = 0; z < s.size; z++) {
    // Tops, runs of the same height in one quad.
    for (int x = 0; x < s.size;) {
      const int t = s.top[std::size_t(z) * std::size_t(s.size) + std::size_t(x)];
      int e = x + 1;
      while (e < s.size && s.top[std::size_t(z) * std::size_t(s.size) + std::size_t(e)] == t) e++;
      if (t != kU) b.flat(s.minX + x, s.minZ + z, s.minX + e, s.minZ + z + 1, t + 1);
      x = e;
    }
    // Sides down to a lower neighbour.
    for (int x = 0; x < s.size; x++) {
      const int wx = s.minX + x, wz = s.minZ + z, t = s.at(wx, wz);
      if (t == kU) continue;
      const int nx1 = s.at(wx + 1, wz), nx0 = s.at(wx - 1, wz), nz1 = s.at(wx, wz + 1), nz0 = s.at(wx, wz - 1);
      if (nx1 != kU && nx1 < t) b.wallX(wx + 1, wz, wz + 1, nx1 + 1, t + 1);
      if (nx0 != kU && nx0 < t) b.wallX(wx, wz, wz + 1, nx0 + 1, t + 1);
      if (nz1 != kU && nz1 < t) b.wallZ(wz + 1, wx, wx + 1, nz1 + 1, t + 1);
      if (nz0 != kU && nz0 < t) b.wallZ(wz, wx, wx + 1, nz0 + 1, t + 1);
    }
  }
}

// ---- chunk borders, by the shader pack's rules ----

constexpr Rgb kWhite{255, 255, 255}, kBlue{0, 0, 255}, kContrast{255, 0, 255};
constexpr double kChunkRange = 48; // the pack draws them this near the camera

int floorDiv16(int v) { return v >= 0 ? v / 16 : -((15 - v) / 16); }
int mod16(int v) { return ((v % 16) + 16) % 16; }

/** 0 nothing, 1 tinted blue, 2 contrast, at point p on a face of the block whose section starts at origin. */
int paintAt(const double p[3], const int origin[3]) {
  int near1 = 0;
  bool near3 = false;
  for (int k = 0; k < 3; k++) {
    const double l = p[k] - origin[k];
    near1 += l < 0.0625 || l > 15.9375;
    if (k != 1) near3 |= l < 0.09375 || l > 15.90625;
  }
  if (near1 >= 2) return 1;
  if (!near3) return 0;
  int edges = 0;
  for (int k = 0; k < 3; k++) {
    const double f = p[k] - std::floor(p[k]);
    edges += f < 0.03125 || f > 0.96875;
  }
  return edges >= 2 ? 2 : 0;
}

/** The face of block (bx, by, bz) across `axis` on its `high` side, painted where the pack paints it. */
void paintFace(Builder &b, HelperMesh &m, const int blk[3], int axis, bool high, const Options &o) {
  static constexpr double kBreaks[8] = {0, 1 / 32.0, 1 / 16.0, 3 / 32.0, 29 / 32.0, 15 / 16.0, 31 / 32.0, 1};
  const int u = axis == 0 ? 2 : 0, v = axis == 1 ? 2 : 1;
  const int origin[3] = {floorDiv16(blk[0]) * 16, floorDiv16(blk[1]) * 16, floorDiv16(blk[2]) * 16};
  double centre[3] = {blk[0] + 0.5, blk[1] + 0.5, blk[2] + 0.5};
  centre[axis] = blk[axis] + (high ? 1.0 : 0.0);
  const double dx = centre[0] - o.eye[0], dy = centre[1] - o.eye[1], dz = centre[2] - o.eye[2];
  const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
  if (d >= kChunkRange) return;
  const double plane = centre[axis] + (high ? 1 : -1) * (0.003 + d * 0.0005);
  for (int j = 0; j < 7; j++) {
    int i = 0;
    while (i < 7) {
      const auto modeAt = [&](int ii) {
        double p[3];
        p[axis] = blk[axis] + (high ? 1.0 : 0.0);
        p[u] = blk[u] + (kBreaks[ii] + kBreaks[ii + 1]) / 2;
        p[v] = blk[v] + (kBreaks[j] + kBreaks[j + 1]) / 2;
        return paintAt(p, origin);
      };
      const int mode = modeAt(i);
      int e = i + 1;
      while (e < 7 && modeAt(e) == mode) e++;
      if (mode) {
        const Rgb c = mode == 1 ? kBlue : kContrast;
        m.kinds |= mode == 1 ? ghostgl::kHelperBlue : ghostgl::kHelperContrast;
        const double u0 = blk[u] + kBreaks[i], u1 = blk[u] + kBreaks[e], v0 = blk[v] + kBreaks[j],
                     v1 = blk[v] + kBreaks[j + 1];
        if (axis == 1) b.flat(u0, v0, u1, v1, plane, c);         // u x, v z
        else if (axis == 0) b.wallX(plane, u0, u1, v0, v1, c);   // u z, v y
        else b.wallZ(plane, u0, u1, v0, v1, c);                  // u x, v y
      }
      i = e;
    }
  }
}

void chunkBorders(Builder &b, HelperMesh &m, const SurfaceMap &s, const Options &o) {
  constexpr int kU = SurfaceMap::kUnknown;
  for (int z = 0; z < s.size; z++)
    for (int x = 0; x < s.size; x++) {
      const int wx = s.minX + x, wz = s.minZ + z, t = s.at(wx, wz);
      if (t == kU) continue;
      const int mx = mod16(wx), mz = mod16(wz);
      if (mx != 0 && mx != 15 && mz != 0 && mz != 15) continue; // nothing to paint inside a chunk
      if (std::hypot(wx + 0.5 - o.eye[0], wz + 0.5 - o.eye[2]) > kChunkRange + 1) continue;
      // Only full blocks: a campfire, slab or water would be outlined as a whole block.
      const bool full = s.fullAt(wx, wz);
      const int top[3] = {wx, t, wz};
      if (full) paintFace(b, m, top, 1, true, o);
      // The sides down to a lower neighbour.
      static constexpr int kSides[4][3] = {{1, 0, 1}, {-1, 0, 0}, {0, 1, 1}, {0, -1, 0}}; // dx, dz, high
      for (const auto &sd : kSides) {
        const int n = s.at(wx + sd[0], wz + sd[1]);
        if (n == kU || n >= t) continue;
        for (int y = std::max(n + 1, t - 24); y <= (full ? t : t - 1); y++) {
          const int blk[3] = {wx, y, wz};
          paintFace(b, m, blk, sd[0] != 0 ? 0 : 2, sd[2] != 0, o);
        }
      }
    }
}

/** The full blocks' faces that can be seen: they hide the numbers behind them. */
void occluders(Builder &b, const PowerSnapshot &l) {
  static constexpr int kDirs[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
  for (int y = 0; y < l.sy; y++)
    for (int z = 0; z < l.sz; z++)
      for (int x = 0; x < l.sx; x++) {
        const int wx = l.minX + x, wy = l.minY + y, wz = l.minZ + z;
        if (l.kindAt(wx, wy, wz) != 1) continue;
        for (const auto &d : kDirs) {
          const int k = l.kindAt(wx + d[0], wy + d[1], wz + d[2]);
          if (k == 1 || k < 0) continue; // hidden, or not known
          if (d[1] == 1) b.flat(wx, wz, wx + 1, wz + 1, wy + 1);
          else if (d[1] == -1) b.flat(wx, wz, wx + 1, wz + 1, wy);
          else if (d[0] != 0) b.wallX(d[0] > 0 ? wx + 1 : wx, wz, wz + 1, wy, wy + 1);
          else b.wallZ(d[2] > 0 ? wz + 1 : wz, wx, wx + 1, wy, wy + 1);
        }
      }
}

} // namespace

std::shared_ptr<const ghostgl::Atlas> font() {
  static const auto atlas = [] {
    auto a = std::make_shared<ghostgl::Atlas>();
    a->width = a->height = a->tile = 4;
    a->rgba.assign(4 * 4 * 4, 255);
    return std::shared_ptr<const ghostgl::Atlas>(a);
  }();
  return atlas;
}

std::shared_ptr<HelperMesh> build(const PowerSnapshot *power, const SurfaceMap *surface, const Options &o) {
  if (!o.redstone) power = nullptr;
  if (!o.chunks) surface = nullptr;
  bool any = surface && surface->size > 0;
  // Comparators: their signal when it was read (cell -> signal)
  std::unordered_map<std::uint64_t, int> signals;
  const auto key = [](int x, int y, int z) {
    return (std::uint64_t(std::uint32_t(x) & 0x3FFFFFF) << 38) | (std::uint64_t(std::uint32_t(z) & 0x3FFFFFF) << 12) |
           std::uint64_t(std::uint32_t(y) & 0xFFF);
  };
  if (o.signals)
    for (const auto &r : *o.signals) signals[key(r.x, r.y, r.z)] = r.signal;
  // What a cell shows: dust its power, a repeater its delay (the number only), a comparator its signal (and a
  // minus when subtracting); -1 nothing.
  const auto shown = [&](const PowerCell &c) {
    if (c.kind == PowerKind::Repeater) return int(c.power);
    if (c.kind == PowerKind::Comparator) {
      const auto it = signals.find(key(c.x, c.y, c.z));
      return it == signals.end() ? (c.power ? 0 : -1) : it->second;
    }
    return o.hideZero && c.power == 0 ? -1 : int(c.power);
  };
  if (power)
    for (const auto &c : power->cells) any |= shown(c) >= 0;
  if (!any) return nullptr;
  auto mesh = std::make_shared<HelperMesh>();
  mesh->origin[0] = std::floor(o.eye[0]);
  mesh->origin[1] = 0;
  mesh->origin[2] = std::floor(o.eye[2]);
  mesh->font = font();
  Builder b{*mesh, mesh->origin[0], mesh->origin[1], mesh->origin[2]};
  if (surface) occludersFromSurface(b, *surface);
  if (power) occluders(b, *power);
  mesh->occluderIndexCount = std::uint32_t(mesh->indices.size());
  if (power)
    for (const auto &c : power->cells) {
      const int v = shown(c);
      if (v < 0) continue;
      const double dx = c.x + 0.5 - o.eye[0], dy = c.y - o.eye[1], dz = c.z + 0.5 - o.eye[2];
      const double y = c.y + double(c.top) + 0.02 + std::sqrt(dx * dx + dy * dy + dz * dz) * 0.0006;
      const bool known = c.kind != PowerKind::Comparator || signals.count(key(c.x, c.y, c.z));
      const auto &g = kGlyphs[std::clamp(v, 0, 15)];
      for (int i = 0; i < g.count && known; i++) {
        const auto &r = g.rects[i];
        if (c.kind == PowerKind::Repeater && r.z0 >= 134) continue; // the delay: no binary under it
        b.flat(c.x + r.x0 / 240.0, c.z + r.z0 / 240.0, c.x + r.x1 / 240.0, c.z + r.z1 / 240.0, y, kWhite);
      }
      if (c.kind == PowerKind::Comparator && c.power) // subtracting: a minus left of the number
        b.flat(c.x + 78 / 240.0, c.z + 108 / 240.0, c.x + 92 / 240.0, c.z + 116 / 240.0, y, kWhite);
      mesh->kinds |= ghostgl::kHelperWhite;
    }
  if (surface) chunkBorders(b, *mesh, *surface, o);
  if (mesh->indices.size() == mesh->occluderIndexCount) return nullptr;
  return mesh;
}

std::shared_ptr<ghostgl::ShapeMesh> buildFigures(const std::vector<render::Figure> &figures, const double origin[3],
                                                 std::vector<std::string> *skipped) {
  constexpr std::size_t kFacesPerFigure = 400000, kQuadsTotal = 250000;
  auto mesh = std::make_shared<ghostgl::ShapeMesh>();
  mesh->origin[0] = std::floor(origin[0]);
  mesh->origin[1] = std::floor(origin[1]);
  mesh->origin[2] = std::floor(origin[2]);
  std::size_t quads = 0;
  for (const auto &f : figures) {
    std::string error;
    const auto qs = render::figureQuads(f, kFacesPerFigure, &error);
    if (qs.empty() || quads + qs.size() > kQuadsTotal) {
      if (skipped) skipped->push_back(f.name + "：" + (error.empty() ? std::string("太大了") : error));
      continue;
    }
    quads += qs.size();
    const auto argb = render::kFigureColors[std::clamp(f.color, 0, render::kFigureColorCount - 1)];
    const std::uint8_t faceAlpha = f.style == 1 ? 0 : 60;
    for (const auto &q : qs) {
      // A little light per side, so the shape reads as solid.
      const float shade = q.axis == 1 ? (q.high ? 1.0f : 0.6f) : q.axis == 0 ? 0.82f : 0.7f;
      const std::uint8_t color[4] = {std::uint8_t(float((argb >> 16) & 0xFF) * shade),
                                     std::uint8_t(float((argb >> 8) & 0xFF) * shade),
                                     std::uint8_t(float(argb & 0xFF) * shade), faceAlpha};
      const int a = q.axis, ua = a == 0 ? 1 : 0, va = a == 2 ? 1 : 2;
      const auto base = std::uint32_t(mesh->vertices.size());
      const int us[4] = {q.u0, q.u1, q.u1, q.u0}, vs[4] = {q.v0, q.v0, q.v1, q.v1};
      for (int c = 0; c < 4; c++) {
        double p[3];
        p[a] = q.plane;
        p[ua] = us[c];
        p[va] = vs[c];
        ghostgl::ShapeVertex v{};
        for (int k = 0; k < 3; k++) v.pos[k] = float(p[k] - mesh->origin[k]);
        v.edge[0] = float(us[c] - q.u0);
        v.edge[1] = float(vs[c] - q.v0);
        std::copy(color, color + 4, v.color);
        mesh->vertices.push_back(v);
      }
      for (const std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) mesh->indices.push_back(base + i);
    }
  }
  if (mesh->indices.empty()) return nullptr;
  return mesh;
}

} // namespace lamium::game::helpers
