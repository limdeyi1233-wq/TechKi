#include "render/EntityGeo.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

#include <nlohmann/json.hpp>

namespace lamium::render {

namespace {

using json = nlohmann::json;

std::array<float, 3> vec3(const json &o, const char *key, std::array<float, 3> fallback = {}) {
  const auto it = o.find(key);
  if (it == o.end() || !it->is_array() || it->size() < 3) return fallback;
  std::array<float, 3> v{};
  for (int i = 0; i < 3; i++) v[std::size_t(i)] = (*it)[std::size_t(i)].is_number() ? (*it)[std::size_t(i)].get<float>() : 0.0f;
  return v;
}

float number(const json &o, const char *key, float fallback) {
  const auto it = o.find(key);
  return it != o.end() && it->is_number() ? it->get<float>() : fallback;
}

GeoCube readCube(const json &c) {
  GeoCube cube;
  cube.origin = vec3(c, "origin");
  cube.size = vec3(c, "size");
  if (c.contains("pivot")) cube.pivot = vec3(c, "pivot"), cube.hasPivot = true;
  if (c.contains("rotation")) cube.rotation = vec3(c, "rotation"), cube.hasRotation = true;
  if (const auto it = c.find("inflate"); it != c.end() && it->is_number())
    cube.inflate = it->get<float>(), cube.hasInflate = true;
  if (const auto it = c.find("mirror"); it != c.end() && it->is_boolean()) cube.mirror = it->get<bool>(), cube.hasMirror = true;
  if (const auto it = c.find("uv"); it != c.end()) {
    if (it->is_array() && it->size() >= 2 && (*it)[0].is_number() && (*it)[1].is_number()) {
      cube.uv = {(*it)[0].get<float>(), (*it)[1].get<float>()};
    } else if (it->is_object()) {
      cube.boxUv = false;
      static const char *kNames[] = {"north", "east", "south", "west", "up", "down"};
      for (int f = 0; f < 6; f++) {
        const auto face = it->find(kNames[f]);
        if (face == it->end() || !face->is_object()) continue;
        const auto uv = face->find("uv");
        if (uv == face->end() || !uv->is_array() || uv->size() < 2) continue;
        auto &out = cube.faces[std::size_t(f)];
        out.u = (*uv)[0].get<float>(), out.v = (*uv)[1].get<float>();
        if (const auto sz = face->find("uv_size"); sz != face->end() && sz->is_array() && sz->size() >= 2)
          out.w = (*sz)[0].get<float>(), out.h = (*sz)[1].get<float>();
        out.set = true;
      }
    }
  }
  return cube;
}

std::vector<GeoBone> readBones(const json &g) {
  std::vector<GeoBone> bones;
  const auto list = g.find("bones");
  if (list == g.end() || !list->is_array()) return bones;
  for (const auto &b : *list) {
    if (!b.is_object()) continue;
    GeoBone bone;
    bone.name = b.value("name", std::string());
    bone.parent = b.value("parent", std::string());
    bone.pivot = vec3(b, "pivot");
    bone.rotation = b.contains("rotation") ? vec3(b, "rotation") : vec3(b, "bind_pose_rotation");
    if (const auto it = b.find("mirror"); it != b.end() && it->is_boolean()) bone.mirror = it->get<bool>();
    if (const auto it = b.find("neverRender"); it != b.end() && it->is_boolean()) bone.hidden = it->get<bool>();
    bone.inflate = number(b, "inflate", 0);
    if (const auto cubes = b.find("cubes"); cubes != b.end() && cubes->is_array())
      for (const auto &c : *cubes)
        if (c.is_object()) bone.cubes.push_back(readCube(c));
    bones.push_back(std::move(bone));
  }
  return bones;
}

// ---- maths: Blockbench's space (x = -file x), rotations as Blockbench turns them (ZYX order) ----

struct Affine {
  double m[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
  Vec3 t;

  [[nodiscard]] Vec3 apply(const Vec3 &p) const {
    return {m[0] * p.x + m[1] * p.y + m[2] * p.z + t.x, m[3] * p.x + m[4] * p.y + m[5] * p.z + t.y,
            m[6] * p.x + m[7] * p.y + m[8] * p.z + t.z};
  }
  [[nodiscard]] Vec3 turn(const Vec3 &p) const {
    return {m[0] * p.x + m[1] * p.y + m[2] * p.z, m[3] * p.x + m[4] * p.y + m[5] * p.z,
            m[6] * p.x + m[7] * p.y + m[8] * p.z};
  }
  /** this after b: p -> this(b(p)). */
  [[nodiscard]] Affine after(const Affine &b) const {
    Affine r;
    for (int i = 0; i < 3; i++)
      for (int j = 0; j < 3; j++)
        r.m[i * 3 + j] = m[i * 3] * b.m[j] + m[i * 3 + 1] * b.m[3 + j] + m[i * 3 + 2] * b.m[6 + j];
    r.t = apply(b.t);
    return r;
  }
};

/** A turn about pivot (Blockbench space) by the file's rotation (degrees, x and y the other way round). */
Affine turnAbout(const std::array<float, 3> &rotation, const Vec3 &pivot) {
  const double k = 3.14159265358979323846 / 180.0;
  const double a = -rotation[0] * k, b = -rotation[1] * k, c = rotation[2] * k;
  const double ca = std::cos(a), sa = std::sin(a), cb = std::cos(b), sb = std::sin(b), cc = std::cos(c),
               sc = std::sin(c);
  // Rz(c) * Ry(b) * Rx(a)
  Affine r;
  r.m[0] = cc * cb, r.m[1] = cc * sb * sa - sc * ca, r.m[2] = cc * sb * ca + sc * sa;
  r.m[3] = sc * cb, r.m[4] = sc * sb * sa + cc * ca, r.m[5] = sc * sb * ca - cc * sa;
  r.m[6] = -sb, r.m[7] = cb * sa, r.m[8] = cb * ca;
  const Vec3 turned = r.turn(pivot);
  r.t = {pivot.x - turned.x, pivot.y - turned.y, pivot.z - turned.z};
  return r;
}

Vec3 pivotOf(const std::array<float, 3> &p) { return {-double(p[0]), double(p[1]), double(p[2])}; }

bool nonZero(const std::array<float, 3> &r) { return r[0] != 0 || r[1] != 0 || r[2] != 0; }

} // namespace

int GeometryLibrary::add(std::string_view text) {
  const auto j = json::parse(text.begin(), text.end(), nullptr, false, true);
  if (j.is_discarded() || !j.is_object()) return 0;
  int added = 0;
  auto put = [&](std::string id, const json &g, int texW, int texH, bool hasTex) {
    std::string parent;
    if (id.rfind("geometry.", 0) == 0)
      if (const auto colon = id.find(':'); colon != std::string::npos) parent = id.substr(colon + 1), id.resize(colon);
    Raw raw;
    raw.g.texWidth = texW, raw.g.texHeight = texH, raw.g.hasTexSize = hasTex;
    raw.g.bones = readBones(g);
    raw.parent = std::move(parent);
    mRaw[id] = std::move(raw);
    mResolved.clear();
    added++;
  };
  auto each = [&] {
    if (const auto list = j.find("minecraft:geometry"); list != j.end() && list->is_array()) {
      for (const auto &g : *list) {
        if (!g.is_object()) continue;
        const auto d = g.find("description");
        if (d == g.end() || !d->is_object()) continue;
        const auto id = d->value("identifier", std::string());
        if (id.empty()) continue;
        put(id, g, int(number(*d, "texture_width", 64)), int(number(*d, "texture_height", 64)),
            d->contains("texture_width"));
      }
      return;
    }
    for (auto it = j.begin(); it != j.end(); ++it)
      if (it.key().rfind("geometry.", 0) == 0 && it->is_object())
        put(it.key(), *it, int(number(*it, "texturewidth", 64)), int(number(*it, "textureheight", 64)),
            it->contains("texturewidth"));
  };
  try {
    each();
  } catch (const json::exception &) { // text where a number belongs, say: the rest of the file is left out
  }
  return added;
}

const Geometry *GeometryLibrary::find(const std::string &id) { return resolve(id, 0); }

const Geometry *GeometryLibrary::resolve(const std::string &id, int depth) {
  if (auto it = mResolved.find(id); it != mResolved.end()) return &it->second;
  const auto raw = mRaw.find(id);
  if (raw == mRaw.end() || depth > 8) return nullptr;
  Geometry g = raw->second.g;
  if (!raw->second.parent.empty())
    if (const Geometry *parent = resolve(raw->second.parent, depth + 1)) {
      Geometry merged = *parent;
      if (g.hasTexSize) merged.texWidth = g.texWidth, merged.texHeight = g.texHeight, merged.hasTexSize = true;
      for (auto &b : g.bones) {
        auto same = std::find_if(merged.bones.begin(), merged.bones.end(), [&](const GeoBone &m) { return m.name == b.name; });
        if (same != merged.bones.end()) *same = std::move(b);
        else merged.bones.push_back(std::move(b));
      }
      g = std::move(merged);
    }
  return &mResolved.emplace(id, std::move(g)).first->second;
}

std::vector<ModelQuad> modelQuads(const Geometry &g) {
  std::vector<ModelQuad> out;
  std::unordered_map<std::string, const GeoBone *> byName;
  for (const auto &b : g.bones) byName[b.name] = &b;
  std::unordered_map<const GeoBone *, Affine> placed;
  auto boneAffine = [&](auto &self, const GeoBone &b, int depth) -> Affine {
    if (auto it = placed.find(&b); it != placed.end()) return it->second;
    Affine own = nonZero(b.rotation) ? turnAbout(b.rotation, pivotOf(b.pivot)) : Affine{};
    if (!b.parent.empty() && depth < 32)
      if (auto p = byName.find(b.parent); p != byName.end() && p->second != &b) own = self(self, *p->second, depth + 1).after(own);
    placed[&b] = own;
    return own;
  };
  auto hiddenByParent = [&](const GeoBone &b) {
    const GeoBone *at = &b;
    for (int i = 0; at && i < 32; i++) {
      if (at->hidden) return true;
      auto p = byName.find(at->parent);
      at = p == byName.end() || p->second == at ? nullptr : p->second;
    }
    return false;
  };
  const float tw = float(std::max(1, g.texWidth)), th = float(std::max(1, g.texHeight));
  for (const auto &b : g.bones) {
    if (b.cubes.empty() || hiddenByParent(b)) continue;
    const Affine bone = boneAffine(boneAffine, b, 0);
    for (const auto &c : b.cubes) {
      const float inflate = c.hasInflate ? c.inflate : b.inflate;
      const bool mirror = c.hasMirror ? c.mirror : b.mirror;
      // Corners in Blockbench's space.
      const double x0 = -(c.origin[0] + c.size[0]) - inflate, x1 = -c.origin[0] + inflate;
      const double y0 = c.origin[1] - inflate, y1 = c.origin[1] + c.size[1] + inflate;
      const double z0 = c.origin[2] - inflate, z1 = c.origin[2] + c.size[2] + inflate;
      Affine cube = bone;
      if (c.hasRotation && nonZero(c.rotation))
        cube = bone.after(turnAbout(c.rotation, pivotOf(c.hasPivot ? c.pivot : b.pivot)));
      // Each face: top-left corner, the texture's right and down directions, the outward normal.
      struct Face {
        Vec3 o, u, v, n;
      };
      const Face faces[6] = {
          {{x1, y1, z0}, {x0 - x1, 0, 0}, {0, y0 - y1, 0}, {0, 0, -1}}, // north
          {{x1, y1, z1}, {0, 0, z0 - z1}, {0, y0 - y1, 0}, {1, 0, 0}},  // east
          {{x0, y1, z1}, {x1 - x0, 0, 0}, {0, y0 - y1, 0}, {0, 0, 1}},  // south
          {{x0, y1, z0}, {0, 0, z1 - z0}, {0, y0 - y1, 0}, {-1, 0, 0}}, // west
          {{x0, y1, z0}, {x1 - x0, 0, 0}, {0, 0, z1 - z0}, {0, 1, 0}},  // up
          {{x0, y0, z1}, {x1 - x0, 0, 0}, {0, 0, z0 - z1}, {0, -1, 0}}, // down
      };
      // Texture rectangles (u1, v1 at the top-left corner; u2, v2 at the bottom-right), pixels.
      std::array<std::array<float, 4>, 6> rect{};
      std::array<bool, 6> has{};
      if (c.boxUv) {
        const float w = std::floor(c.size[0] + 1e-4f), h = std::floor(c.size[1] + 1e-4f),
                    d = std::floor(c.size[2] + 1e-4f), u = c.uv[0], v = c.uv[1];
        rect[kEast] = {u, v + d, u + d, v + d + h};
        rect[kNorth] = {u + d, v + d, u + d + w, v + d + h};
        rect[kWest] = {u + d + w, v + d, u + d + w + d, v + d + h};
        rect[kSouth] = {u + d + w + d, v + d, u + 2 * d + 2 * w, v + d + h};
        rect[kUp] = {u + d + w, v + d, u + d, v};
        rect[kDown] = {u + d + 2 * w, v, u + d + w, v + d};
        if (mirror) {
          std::swap(rect[kEast], rect[kWest]);
          for (auto &r : rect) std::swap(r[0], r[2]);
        }
        has.fill(true);
      } else {
        for (int f = 0; f < 6; f++) {
          const auto &fu = c.faces[std::size_t(f)];
          if (!fu.set) continue;
          has[std::size_t(f)] = true;
          rect[std::size_t(f)] = {fu.u, fu.v, fu.u + fu.w, fu.v + fu.h};
          if (f == kUp || f == kDown) rect[std::size_t(f)] = {fu.u + fu.w, fu.v + fu.h, fu.u, fu.v};
        }
      }
      for (int f = 0; f < 6; f++) {
        if (!has[std::size_t(f)]) continue;
        const Face &fc = faces[f];
        const double lu = std::abs(fc.u.x) + std::abs(fc.u.y) + std::abs(fc.u.z);
        const double lv = std::abs(fc.v.x) + std::abs(fc.v.y) + std::abs(fc.v.z);
        if (lu < 1e-6 || lv < 1e-6) continue; // a flat cube: only its two big faces
        const auto &r = rect[std::size_t(f)];
        ModelQuad q;
        const Vec3 corners[4] = {fc.o,
                                 {fc.o.x + fc.u.x, fc.o.y + fc.u.y, fc.o.z + fc.u.z},
                                 {fc.o.x + fc.u.x + fc.v.x, fc.o.y + fc.u.y + fc.v.y, fc.o.z + fc.u.z + fc.v.z},
                                 {fc.o.x + fc.v.x, fc.o.y + fc.v.y, fc.o.z + fc.v.z}};
        const float uvs[4][2] = {{r[0], r[1]}, {r[2], r[1]}, {r[2], r[3]}, {r[0], r[3]}};
        for (int k = 0; k < 4; k++) {
          const Vec3 p = cube.apply(corners[k]);
          q.p[std::size_t(k)] = {p.x / 16.0, p.y / 16.0, p.z / 16.0};
          q.uv[std::size_t(k)] = {uvs[k][0] / tw, uvs[k][1] / th};
        }
        q.n = cube.turn(fc.n);
        out.push_back(q);
      }
    }
  }
  return out;
}

} // namespace lamium::render
