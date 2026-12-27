#include "render/GhostMesh.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <unordered_map>
#include <unordered_set>

#include "game/BlockReader.h"

namespace lamium::render {

void eachExposed(const schematic::McStructure &s, const std::function<void(int, int, int)> &seen) {
  enum : std::uint8_t { kNothing, kOpen, kClear, kSolid }; // no block; not a whole cube; one seen through; one that hides
  std::vector<std::uint8_t> kinds;
  kinds.reserve(s.palette.size());
  for (const auto &b : s.palette) {
    if (b.isAir() || b.isVoid()) {
      kinds.push_back(kNothing);
      continue;
    }
    const auto shape = blockShape(b);
    kinds.push_back(!shape.full ? kOpen : shape.clear ? kClear : kSolid);
  }
  const auto kindAt = [&](std::size_t cell) {
    const auto i = s.blocks[cell];
    return i >= 0 && std::size_t(i) < kinds.size() ? kinds[std::size_t(i)] : std::uint8_t(kNothing);
  };
  if (std::int64_t(s.blocks.size()) < s.size.volume()) return;
  const std::size_t dy = std::size_t(s.size.z), dx = dy * std::size_t(s.size.y);
  std::size_t cell = 0;
  for (int x = 0; x < s.size.x; x++)
    for (int y = 0; y < s.size.y; y++)
      for (int z = 0; z < s.size.z; z++, cell++) {
        const auto me = kindAt(cell);
        if (me == kNothing) continue;
        const auto hides = [&](std::size_t n) { return kindAt(n) >= (me == kClear ? kClear : kSolid); };
        const bool inside = x > 0 && y > 0 && z > 0 && x + 1 < s.size.x && y + 1 < s.size.y && z + 1 < s.size.z;
        if (!inside || !hides(cell - 1) || !hides(cell + 1) || !hides(cell - dy) || !hides(cell + dy) || !hides(cell - dx) ||
            !hides(cell + dx))
          seen(x, y, z);
      }
}

std::shared_ptr<const game::ghostgl::Mesh>
ghostMesh(const schematic::Vec3i &o, const std::vector<MeshCell> &cells,
          const std::shared_ptr<const game::ghostgl::Atlas> &atlasPtr,
          const std::function<const Shape &(int)> &shapeOf,
          const std::function<bool(const MeshCell &, Shape &)> &joined, const MeshWorld *world) {
  auto mesh = std::make_shared<game::ghostgl::Mesh>();
  mesh->origin[0] = o.x, mesh->origin[1] = o.y, mesh->origin[2] = o.z;
  mesh->atlas = atlasPtr;
  mesh->frontFaces = true;
  std::unordered_map<std::uint64_t, int> ghosts;
  std::unordered_set<std::uint64_t> built;
  if (!world || !world->ghostAt)
    for (const auto &c : cells) ghosts[game::packPos(c.x, c.y, c.z)] = c.palette;
  if (world && !world->builtAt) {
    built.reserve(world->built.size());
    for (const auto &b : world->built) built.insert(game::packPos(b.x, b.y, b.z));
  }
  const auto ghostAt = [&](int x, int y, int z) {
    if (world && world->ghostAt) return world->ghostAt(x, y, z);
    const auto it = ghosts.find(game::packPos(x, y, z));
    return it == ghosts.end() ? -1 : it->second;
  };
  const auto builtAt = [&](int x, int y, int z) {
    return world && world->builtAt ? world->builtAt(x, y, z) : built.count(game::packPos(x, y, z)) != 0;
  };
  if (world) {
    // Their faces not against another one.
    for (const auto &b : world->built)
      for (int axis = 0; axis < 3; axis++)
        for (int side = 0; side < 2; side++) {
          int n[3] = {b.x, b.y, b.z};
          n[axis] += side ? 1 : -1;
          if (builtAt(n[0], n[1], n[2])) continue;
          const auto base = std::uint32_t(mesh->vertices.size());
          for (int k = 0; k < 4; k++) {
            float at[3];
            at[axis] = float(side);
            at[(axis + 1) % 3] = k == 1 || k == 2 ? 1.0f : 0.0f;
            at[(axis + 2) % 3] = k >= 2 ? 1.0f : 0.0f;
            game::ghostgl::Vertex v{};
            v.pos[0] = float(b.x - o.x) + at[0], v.pos[1] = float(b.y - o.y) + at[1], v.pos[2] = float(b.z - o.z) + at[2];
            v.shade = 1;
            v.edge[0] = v.edge[1] = 0.5f, v.size[0] = v.size[1] = 1;
            mesh->vertices.push_back(v);
          }
          // u x v is the axis: counter-clockwise from outside on the far side, the other way round on the near one.
          static constexpr std::uint32_t kOut[2][6] = {{0, 2, 1, 0, 3, 2}, {0, 1, 2, 0, 2, 3}};
          for (std::uint32_t k : kOut[side]) mesh->indices.push_back(base + k);
        }
    mesh->occluderIndexCount = std::uint32_t(mesh->indices.size());
  }
  const auto &atlas = *atlasPtr;
  // Tiles with clear pixels (glass, leaves, doors' windows): their faces again at the end, to fill.
  std::vector<signed char> clearTile;
  auto hasClear = [&](int tile) {
    if (clearTile.empty()) clearTile.assign(std::size_t(std::max(1, (atlas.width / atlas.tile) * (atlas.height / atlas.tile))), -1);
    if (tile < 0 || std::size_t(tile) >= clearTile.size()) return false;
    auto &known = clearTile[std::size_t(tile)];
    if (known < 0) {
      known = 0;
      const int cols = atlas.width / atlas.tile, ox = (tile % cols) * atlas.tile, oy = (tile / cols) * atlas.tile;
      for (int y = 0; y < atlas.tile && !known; y++)
        for (int x = 0; x < atlas.tile && !known; x++) {
          const std::size_t i = (std::size_t(oy + y) * std::size_t(atlas.width) + std::size_t(ox + x)) * 4 + 3;
          if (i < atlas.rgba.size() && atlas.rgba[i] < 128) known = 1;
        }
    }
    return known == 1;
  };
  // Tiles the game blends over what is behind them (stained glass, ice, slime): these hide nothing.
  std::vector<signed char> thinTile;
  auto isThin = [&](int tile) {
    if (thinTile.empty()) thinTile.assign(std::size_t(std::max(1, (atlas.width / atlas.tile) * (atlas.height / atlas.tile))), -1);
    if (tile < 0 || std::size_t(tile) >= thinTile.size()) return false;
    auto &known = thinTile[std::size_t(tile)];
    if (known < 0) {
      const int cols = atlas.width / atlas.tile, ox = (tile % cols) * atlas.tile, oy = (tile / cols) * atlas.tile;
      int between = 0;
      for (int y = 0; y < atlas.tile; y++)
        for (int x = 0; x < atlas.tile; x++) {
          const std::size_t i = (std::size_t(oy + y) * std::size_t(atlas.width) + std::size_t(ox + x)) * 4 + 3;
          if (i < atlas.rgba.size()) between += atlas.rgba[i] > 25 && atlas.rgba[i] < 250;
        }
      known = between * 4 > atlas.tile * atlas.tile;
    }
    return known == 1;
  };
  std::vector<std::uint32_t> clear;
  const int cols = atlas.width / atlas.tile;
  Shape joinedOut, joinedNext;
  const std::size_t there = world ? world->shapes.size() : 0; // the blocks already there first
  for (std::size_t i = 0; i < there + cells.size(); i++) {
    const bool hides = i < there;
    if (i == there) mesh->cutoutIndexCount = std::uint32_t(mesh->indices.size()) - mesh->occluderIndexCount;
    const auto *c = hides ? &world->shapes[i] : &cells[i - there];
    const bool shadows = !hides && world && world->fullAt;
    const Shape *shape = &shapeOf(c->palette);
    if (joined(*c, joinedOut)) shape = &joinedOut;
    for (const auto &q : shape->quads) {
      if (hides && q.onSide) {
        const int nx = c->x + int(std::lround(q.n.x)), ny = c->y + int(std::lround(q.n.y)), nz = c->z + int(std::lround(q.n.z));
        if (const int other = world->shapeAt ? world->shapeAt(nx, ny, nz) : -1; other >= 0)
          if (hiddenBy(q, shapeOf(other))) { // that one may stand otherwise than it should
            const Shape &next = joined({nx, ny, nz, other}, joinedNext) ? joinedNext : shapeOf(other);
            if (hiddenBy(q, next) && (!next.clear || shape->clear)) continue;
          }
        if (builtAt(nx, ny, nz)) continue;
      } else if (q.onSide) {
        const int nx = int(std::lround(q.n.x)), ny = int(std::lround(q.n.y)), nz = int(std::lround(q.n.z));
        if (const int other = ghostAt(c->x + nx, c->y + ny, c->z + nz); other >= 0) {
          if (const auto &next = shapeOf(other); hiddenBy(q, next) && (!next.clear || shape->clear)) continue;
          // An arm's end against the next pane's or fence's arm.
          if (shape == &joinedOut && joined({c->x + nx, c->y + ny, c->z + nz, other}, joinedNext) && hiddenBy(q, joinedNext))
            continue;
        }
        if (builtAt(c->x + nx, c->y + ny, c->z + nz)) continue; // against a whole block already there
      }
      // Smooth lighting: each corner of a face on the block's side darker for each whole cube touching it in front.
      float ao[4] = {1, 1, 1, 1};
      if (shadows && q.onSide) {
        static constexpr float kAo[4] = {0.55f, 0.7f, 0.85f, 1.0f};
        const int axis = std::abs(q.n.x) > 0.5 ? 0 : std::abs(q.n.y) > 0.5 ? 1 : 2;
        const int t1 = (axis + 1) % 3, t2 = (axis + 2) % 3;
        const int front[3] = {c->x + int(std::lround(q.n.x)), c->y + int(std::lround(q.n.y)),
                              c->z + int(std::lround(q.n.z))};
        signed char seen[3][3] = {{-1, -1, -1}, {-1, -1, -1}, {-1, -1, -1}}; // the 8 cells around, each asked once
        auto full = [&](int d1, int d2) {
          auto &known = seen[d1 + 1][d2 + 1];
          if (known < 0) {
            int at[3] = {front[0], front[1], front[2]};
            at[t1] += d1, at[t2] += d2;
            known = world->fullAt(at[0], at[1], at[2]);
          }
          return known == 1;
        };
        for (int k = 0; k < 4; k++) {
          const double a = k == 1 || k == 2 ? 1 : 0, b = k >= 2 ? 1 : 0;
          const double at[3] = {q.o.x + q.u.x * a + q.v.x * b, q.o.y + q.u.y * a + q.v.y * b,
                                q.o.z + q.u.z * a + q.v.z * b};
          const int s1 = at[t1] < 0.25 ? -1 : at[t1] > 0.75 ? 1 : 0, s2 = at[t2] < 0.25 ? -1 : at[t2] > 0.75 ? 1 : 0;
          const bool side1 = s1 && full(s1, 0), side2 = s2 && full(0, s2), corner = s1 && s2 && full(s1, s2);
          ao[k] = kAo[side1 && side2 ? 0 : 3 - int(side1) - int(side2) - int(corner)];
        }
      }
      const std::size_t at = std::size_t(c->palette) * kTexFaces;
      int tile = at + std::size_t(q.tex) < atlas.tileOf.size() ? atlas.tileOf[at + std::size_t(q.tex)] : -1;
      if (tile < 0 && at + 2 < atlas.tileOf.size()) tile = atlas.tileOf[at + 2]; // the side
      tile = std::max(tile, 0);
      if (hides && isThin(tile)) continue;
      const float tu = float((tile % cols) * atlas.tile) / float(atlas.width);
      const float tv = float((tile / cols) * atlas.tile) / float(atlas.height);
      const float bx = float(c->x - o.x + q.o.x), by = float(c->y - o.y + q.o.y),
                  bz = float(c->z - o.z + q.o.z);
      const float lu = float(std::sqrt(q.u.x * q.u.x + q.u.y * q.u.y + q.u.z * q.u.z));
      const float lv = float(std::sqrt(q.v.x * q.v.x + q.v.y * q.v.y + q.v.z * q.v.z));
      const bool outline = !q.twoSided; // plants and rails: the quad's edge is not the block's
      const auto base = std::uint32_t(mesh->vertices.size());
      const double facing = (q.u.y * q.v.z - q.u.z * q.v.y) * q.n.x + (q.u.z * q.v.x - q.u.x * q.v.z) * q.n.y +
                            (q.u.x * q.v.y - q.u.y * q.v.x) * q.n.z;
      auto vert = [&](float a, float b, float light, bool behind = false) {
        game::ghostgl::Vertex v{};
        v.pos[0] = bx + float(q.u.x) * a + float(q.v.x) * b;
        v.pos[1] = by + float(q.u.y) * a + float(q.v.y) * b;
        v.pos[2] = bz + float(q.u.z) * a + float(q.v.z) * b;
        v.local[0] = q.t0u + (q.t1u - q.t0u) * (behind ? 1 - a : a);
        v.local[1] = q.t0v + (q.t1v - q.t0v) * b;
        turnTexture(v.local[0], v.local[1], q.texRot);
        v.tile[0] = tu, v.tile[1] = tv;
        v.shade = q.shade * light;
        v.edge[0] = outline ? lu * a : 0.5f, v.edge[1] = outline ? lv * b : 0.5f;
        v.size[0] = outline ? lu : 1.0f, v.size[1] = outline ? lv : 1.0f;
        mesh->vertices.push_back(v);
      };
      vert(0, 0, ao[0]), vert(1, 0, ao[1]), vert(1, 1, ao[2]), vert(0, 1, ao[3]);
      // Split along the diagonal whose ends are alike, so a dark corner stays a corner, not a stripe; turned so the
      // front (n) sees the triangles counter-clockwise, both ways for plants and rails.
      static constexpr std::uint32_t kSplit[2][2][6] = {{{0, 1, 2, 0, 2, 3}, {0, 1, 3, 1, 2, 3}},
                                                       {{0, 2, 1, 0, 3, 2}, {0, 3, 1, 1, 3, 2}}};
      const bool other = std::abs(ao[0] - ao[2]) > std::abs(ao[1] - ao[3]) + 1e-4f;
      const int front = facing >= 0 ? 0 : 1;
      for (std::uint32_t k : kSplit[front][other]) mesh->indices.push_back(base + k);
      if (q.twoSided) { // from behind the same corners, with the picture the right way round for plants
        if (q.alike) vert(0, 0, ao[0], true), vert(1, 0, ao[1], true), vert(1, 1, ao[2], true), vert(0, 1, ao[3], true);
        for (std::uint32_t k : kSplit[1 - front][other]) mesh->indices.push_back(base + k + (q.alike ? 4 : 0));
      }
      if (!hides && !q.twoSided && hasClear(tile)) // plants and rails: their clear parts are not the block's
        for (std::uint32_t k : kSplit[front][other]) clear.push_back(base + k);
    }
  }
  if (cells.empty()) mesh->cutoutIndexCount = std::uint32_t(mesh->indices.size()) - mesh->occluderIndexCount;
  mesh->clearIndexCount = std::uint32_t(clear.size());
  mesh->indices.insert(mesh->indices.end(), clear.begin(), clear.end());
  for (const auto &v : mesh->vertices)
    for (int i = 0; i < 3; i++) {
      mesh->low[i] = mesh->bounded ? std::min(mesh->low[i], v.pos[i]) : v.pos[i];
      mesh->high[i] = mesh->bounded ? std::max(mesh->high[i], v.pos[i]) : v.pos[i];
      mesh->bounded |= i == 2;
    }
  return mesh;
}

double determinant(const float m[16]) {
  auto at = [&](int c, int r) { return double(m[c * 4 + r]); };
  auto det3 = [&](int c0, int c1, int c2) { // rows 0..2 of these columns
    return at(c0, 0) * (at(c1, 1) * at(c2, 2) - at(c2, 1) * at(c1, 2)) -
           at(c1, 0) * (at(c0, 1) * at(c2, 2) - at(c2, 1) * at(c0, 2)) +
           at(c2, 0) * (at(c0, 1) * at(c1, 2) - at(c1, 1) * at(c0, 2));
  };
  return -at(0, 3) * det3(1, 2, 3) + at(1, 3) * det3(0, 2, 3) - at(2, 3) * det3(0, 1, 3) + at(3, 3) * det3(0, 1, 2);
}

bool outOfView(const float mvp[16], const float low[3], const float high[3]) {
  int past[6] = {}; // of the 8 corners: how many are outside of each side of the view
  for (int k = 0; k < 8; k++) {
    float at[4];
    for (int r = 0; r < 4; r++)
      at[r] = mvp[r] * (k & 1 ? high : low)[0] + mvp[4 + r] * (k & 2 ? high : low)[1] + mvp[8 + r] * (k & 4 ? high : low)[2] +
              mvp[12 + r];
    for (int i = 0; i < 3; i++) past[i * 2] += at[i] < -at[3], past[i * 2 + 1] += at[i] > at[3];
  }
  return std::any_of(std::begin(past), std::end(past), [](int n) { return n == 8; });
}

} // namespace lamium::render
