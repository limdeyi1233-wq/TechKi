#include "render/Projection.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace lamium::render {

namespace {

constexpr double kPi = 3.14159265358979323846;

Vec3 sub(const Vec3 &a, const Vec3 &b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
double dot(const Vec3 &a, const Vec3 &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(const Vec3 &a, const Vec3 &b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Vec3 normalize(const Vec3 &v) {
  double l = std::sqrt(dot(v, v));
  return l > 0 ? Vec3{v.x / l, v.y / l, v.z / l} : v;
}

// Liang–Barsky clip of a 2D segment to [xmin,xmax]x[ymin,ymax].
bool clip2d(double &x0, double &y0, double &x1, double &y1, double xmin, double ymin, double xmax, double ymax) {
  double t0 = 0, t1 = 1;
  const double dx = x1 - x0, dy = y1 - y0;
  const double p[4] = {-dx, dx, -dy, dy};
  const double q[4] = {x0 - xmin, xmax - x0, y0 - ymin, ymax - y0};
  for (int i = 0; i < 4; i++) {
    if (p[i] == 0) {
      if (q[i] < 0) return false;
      continue;
    }
    double r = q[i] / p[i];
    if (p[i] < 0) {
      if (r > t1) return false;
      if (r > t0) t0 = r;
    } else {
      if (r < t0) return false;
      if (r < t1) t1 = r;
    }
  }
  const double nx0 = x0 + t0 * dx, ny0 = y0 + t0 * dy;
  const double nx1 = x0 + t1 * dx, ny1 = y0 + t1 * dy;
  x0 = nx0;
  y0 = ny0;
  x1 = nx1;
  y1 = ny1;
  return true;
}

} // namespace

Projector::Projector(const Camera &cam) : mCam(cam) {
  const double yaw = cam.yawDeg * kPi / 180.0;
  const double pitch = cam.pitchDeg * kPi / 180.0;
  mForward = cam.useForward
                 ? normalize(cam.forward)
                 : normalize({-std::sin(yaw) * std::cos(pitch), -std::sin(pitch), std::cos(yaw) * std::cos(pitch)});
  Vec3 worldUp{0, 1, 0};
  Vec3 right = cross(mForward, worldUp);
  if (dot(right, right) < 1e-12) {
    // Looking straight up or down: take right from yaw alone.
    right = {-std::cos(yaw), 0, -std::sin(yaw)};
  }
  mRight = normalize(right);
  mUp = normalize(cross(mRight, mForward));
  const double fov = std::clamp(double(cam.fovYDeg), 1.0, 179.0) * kPi / 180.0;
  mFocal = ((cam.fovHorizontal ? cam.width : cam.height) / 2.0) / std::tan(fov / 2.0);
}

Vec3 Projector::toView(const Vec3 &p) const {
  Vec3 d = sub(p, mCam.eye);
  return {dot(d, mRight), dot(d, mUp), dot(d, mForward)};
}

double Projector::depth(const Vec3 &p) const { return dot(sub(p, mCam.eye), mForward); }

std::optional<std::array<float, 2>> Projector::point(const Vec3 &p) const {
  Vec3 v = toView(p);
  if (v.z < kNear) return std::nullopt;
  return std::array<float, 2>{float(mCam.width / 2.0 + v.x / v.z * mFocal),
                              float(mCam.height / 2.0 - v.y / v.z * mFocal)};
}

std::optional<Line2> Projector::segment(const Vec3 &a, const Vec3 &b) const {
  Vec3 va = toView(a);
  Vec3 vb = toView(b);
  if (va.z < kNear && vb.z < kNear) return std::nullopt;
  // Clip against the near plane.
  if (va.z < kNear || vb.z < kNear) {
    const double t = (kNear - va.z) / (vb.z - va.z);
    Vec3 cut{va.x + (vb.x - va.x) * t, va.y + (vb.y - va.y) * t, kNear};
    (va.z < kNear ? va : vb) = cut;
  }
  double x0 = mCam.width / 2.0 + va.x / va.z * mFocal;
  double y0 = mCam.height / 2.0 - va.y / va.z * mFocal;
  double x1 = mCam.width / 2.0 + vb.x / vb.z * mFocal;
  double y1 = mCam.height / 2.0 - vb.y / vb.z * mFocal;
  if (!clip2d(x0, y0, x1, y1, 0, 0, mCam.width, mCam.height)) return std::nullopt;
  return Line2{float(x0), float(y0), float(x1), float(y1)};
}

std::vector<std::array<float, 2>> Projector::polygon(const std::vector<Vec3> &corners, float margin) const {
  // Sutherland–Hodgman: near plane in view space, then the four screen edges.
  std::vector<Vec3> view, cut;
  view.reserve(corners.size());
  for (const auto &c : corners) view.push_back(toView(c));
  for (std::size_t i = 0; i < view.size(); i++) {
    const Vec3 &a = view[i], &b = view[(i + 1) % view.size()];
    const bool ain = a.z >= kNear, bin = b.z >= kNear;
    if (ain) cut.push_back(a);
    if (ain != bin) {
      const double t = (kNear - a.z) / (b.z - a.z);
      cut.push_back({a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, kNear});
    }
  }
  using P = std::array<double, 2>;
  std::vector<P> poly, next;
  for (const auto &v : cut)
    poly.push_back({mCam.width / 2.0 + v.x / v.z * mFocal, mCam.height / 2.0 - v.y / v.z * mFocal});
  const double lo[2] = {-margin, -margin}, hi[2] = {mCam.width + margin, mCam.height + margin};
  for (int axis = 0; axis < 2 && !poly.empty(); axis++)
    for (int side = 0; side < 2 && !poly.empty(); side++) {
      const double edge = side ? hi[axis] : lo[axis];
      auto inside = [&](const P &p) { return side ? p[axis] <= edge : p[axis] >= edge; };
      next.clear();
      for (std::size_t i = 0; i < poly.size(); i++) {
        const P &a = poly[i], &b = poly[(i + 1) % poly.size()];
        if (inside(a)) next.push_back(a);
        if (inside(a) != inside(b)) {
          const double t = (edge - a[axis]) / (b[axis] - a[axis]);
          P q{a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t};
          q[std::size_t(axis)] = edge;
          next.push_back(q);
        }
      }
      poly.swap(next);
    }
  std::vector<std::array<float, 2>> out;
  if (poly.size() < 3) return out;
  for (const auto &p : poly) out.push_back({float(p[0]), float(p[1])});
  return out;
}

std::size_t detailLevel(double d2) {
  constexpr double kWithin[] = {3 * 3, 7 * 7, 14 * 14}; // for every level but the last
  std::size_t level = 0;
  while (level < std::size(kWithin) && d2 > kWithin[level]) level++;
  static_assert(std::size(kWithin) + 1 == std::size(kDetailLevels));
  return level;
}

std::array<std::array<Vec3, 2>, 12> boxEdges(const Vec3 &a, const Vec3 &b) {
  const Vec3 c[8] = {{a.x, a.y, a.z}, {b.x, a.y, a.z}, {b.x, a.y, b.z}, {a.x, a.y, b.z},
                     {a.x, b.y, a.z}, {b.x, b.y, a.z}, {b.x, b.y, b.z}, {a.x, b.y, b.z}};
  return {{{c[0], c[1]}, {c[1], c[2]}, {c[2], c[3]}, {c[3], c[0]},
           {c[4], c[5]}, {c[5], c[6]}, {c[6], c[7]}, {c[7], c[4]},
           {c[0], c[4]}, {c[1], c[5]}, {c[2], c[6]}, {c[3], c[7]}}};
}

} // namespace lamium::render

namespace lamium::render {

std::vector<Cell> rayCells(const Vec3 &o, const Vec3 &d, double maxDistance, std::size_t maxCells) {
  std::vector<Cell> out;
  const double len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
  if (!(len > 1e-9)) return out;
  const double dir[3] = {d.x / len, d.y / len, d.z / len};
  const double org[3] = {o.x, o.y, o.z};
  int cell[3], step[3];
  double tMax[3], tDelta[3];
  for (int i = 0; i < 3; i++) {
    cell[i] = int(std::floor(org[i]));
    if (dir[i] > 0) {
      step[i] = 1;
      tMax[i] = (cell[i] + 1 - org[i]) / dir[i];
      tDelta[i] = 1 / dir[i];
    } else if (dir[i] < 0) {
      step[i] = -1;
      tMax[i] = (org[i] - cell[i]) / -dir[i];
      tDelta[i] = -1 / dir[i];
    } else {
      step[i] = 0;
      tMax[i] = tDelta[i] = INFINITY;
    }
  }
  double t = 0;
  while (t <= maxDistance && out.size() < maxCells) {
    out.push_back({cell[0], cell[1], cell[2]});
    const int axis = tMax[0] < tMax[1] ? (tMax[0] < tMax[2] ? 0 : 2) : (tMax[1] < tMax[2] ? 1 : 2);
    t = tMax[axis];
    cell[axis] += step[axis];
    tMax[axis] += tDelta[axis];
  }
  return out;
}

} // namespace lamium::render
