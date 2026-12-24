#include "render/BlockIcon.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace lamium::render {

namespace {

using schematic::BlockSpec;

constexpr int kSamples = 2; // each way, for smooth edges

/** What is seen: the inventory's camera looks down 30 degrees at a corner, x and z running into the picture. */
struct Seen {
  double x, y, near; // right, down, towards the eye
};
Seen seen(double x, double y, double z) {
  constexpr double kHalf = 0.70710678118654752, kCos = 0.86602540378443865, kSin = 0.5;
  // Turned 225 degrees about the upright axis: north (-z) ends up at the lower right, east at the lower left.
  const double x1 = -(x + z) * kHalf, z1 = (x - z) * kHalf;
  return {x1, -(y * kCos - z1 * kSin), y * kSin + z1 * kCos};
}

std::string_view shortName(std::string_view n) {
  if (const auto c = n.find(':'); c != std::string_view::npos) n.remove_prefix(c + 1);
  return n;
}

} // namespace

BlockSpec iconBlock(std::string_view name) {
  const auto n = shortName(name);
  BlockSpec b;
  b.name = "minecraft:" + std::string(n);
  const auto is = [&](std::string_view part) { return n.find(part) != std::string_view::npos; };
  if (n.ends_with("_stairs")) b.states["weirdo_direction"] = std::int32_t(2); // up to the back left
  if (is("piston") || is("button") || n == "barrel" || n.ends_with("lightning_rod") || n == "end_rod")
    b.states["facing_direction"] = std::int32_t(1); // up
  if (n == "dispenser" || n == "dropper" || n == "observer" || n == "command_block" || is("_command_block"))
    b.states["facing_direction"] = std::int32_t(2); // north
  if (n.ends_with("_wall")) { // a post with a piece to each side
    b.states["wall_post_bit"] = std::int32_t(1);
    b.states["wall_connection_type_east"] = std::string("short");
    b.states["wall_connection_type_west"] = std::string("short");
  }
  if (n.ends_with("mushroom_block")) b.states["huge_mushroom_bits"] = std::int32_t(14); // the skin all around
  if (n == "crafter") b.states["orientation"] = std::string("north_up");
  if (!b.states.count("facing_direction")) // furnaces, chests, beehives…: without a direction all of their sides are alike
    b.states["minecraft:cardinal_direction"] = std::string("north");
  return b;
}

Shape iconShape(const BlockSpec &block) {
  Shape s = blockShape(block, [](int dx, int) { return dx != 0; }); // fences: rails to both sides
  // The front to the lower right, which is north here.
  for (const auto &q : s.quads) {
    if (q.tex != TexFace::Front || std::abs(q.n.y) > 0.5) continue;
    int turns = 0;
    for (double x = q.n.x, z = q.n.z; z > -0.5 && turns < 4; turns++) x = -std::exchange(z, x);
    if (turns > 0 && turns < 4) transformShape(s, false, false, turns);
    break;
  }
  return s;
}

bool flatIcon(std::string_view name, const Shape &shape) {
  const auto n = shortName(name);
  if (connectFamily(name) == Family::Pane) return true;
  for (const std::string_view flat : {"torch", "ladder", "vine", "lever", "tripwire_hook", "chain", "sea_pickle", "candle",
                                      "pointed_dripstone", "bamboo", "cocoa", "barrier", "structure_void"})
    if (n == flat || (n.ends_with(flat) && n[n.size() - flat.size() - 1] == '_')) return true;
  return !shape.quads.empty() && std::all_of(shape.quads.begin(), shape.quads.end(), [](const Quad &q) { return q.twoSided; });
}

assets::Image blockPicture(const Shape &shape, const FaceImageFn &image, int size) {
  assets::Image out;
  if (size <= 0 || shape.quads.empty()) return out;
  const int side = size * kSamples;
  struct Sample {
    float r = 0, g = 0, b = 0, a = 0; // straight colour
    float near = -std::numeric_limits<float>::infinity();
  };
  std::vector<Sample> samples(std::size_t(side) * std::size_t(side));
  // A whole cube is a little under a slot high: 1.57 blocks from its lowest corner to its highest.
  const double scale = side * 0.625, mid = side * 0.5;
  bool any = false;
  for (const auto &q : shape.quads) {
    const auto o = seen(q.o.x - 0.5, q.o.y - 0.5, q.o.z - 0.5), u = seen(q.u.x, q.u.y, q.u.z), v = seen(q.v.x, q.v.y, q.v.z);
    const auto facing = seen(q.n.x, q.n.y, q.n.z);
    if (!q.twoSided && facing.near <= 1e-6) continue;
    const double ux = u.x * scale, uy = u.y * scale, vx = v.x * scale, vy = v.y * scale;
    const double ox = o.x * scale + mid, oy = o.y * scale + mid, det = ux * vy - uy * vx;
    if (std::abs(det) < 1e-9) continue; // seen from its edge
    const auto *img = image(q.tex);
    if (!img || img->width <= 0 || img->height <= 0 ||
        img->rgba.size() < std::size_t(img->width) * std::size_t(img->height) * 4)
      continue;
    any = true;
    // The light: from above and a little from the left, as the inventory has it.
    const double ny = q.n.y, nx = std::abs(q.n.x), nz = std::abs(q.n.z), sum = std::abs(ny) + nx + nz;
    const float light = q.shade * float(sum > 0 ? ((ny > 0 ? 1.0 : 0.5) * std::abs(ny) + 0.8 * nx + 0.6 * nz) / sum : 1.0);
    const auto [minX, maxX] = std::minmax({ox, ox + ux, ox + vx, ox + ux + vx});
    const auto [minY, maxY] = std::minmax({oy, oy + uy, oy + vy, oy + uy + vy});
    const int x0 = std::clamp(int(std::floor(minX)), 0, side), x1 = std::clamp(int(std::ceil(maxX)), 0, side);
    const int y0 = std::clamp(int(std::floor(minY)), 0, side), y1 = std::clamp(int(std::ceil(maxY)), 0, side);
    for (int y = y0; y < y1; y++)
      for (int x = x0; x < x1; x++) {
        const double px = x + 0.5 - ox, py = y + 0.5 - oy;
        const double a = (px * vy - py * vx) / det, b = (ux * py - uy * px) / det;
        if (a < 0 || a >= 1 || b < 0 || b >= 1) continue;
        const float near = float(o.near + a * u.near + b * v.near);
        auto &d = samples[std::size_t(y) * std::size_t(side) + std::size_t(x)];
        if (near <= d.near) continue;
        float s = q.t0u + float(q.alike && facing.near < 0 ? 1 - a : a) * (q.t1u - q.t0u), t = q.t0v + float(b) * (q.t1v - q.t0v);
        turnTexture(s, t, q.texRot);
        const int tx = std::clamp(int(s * float(img->width)), 0, img->width - 1);
        const int ty = std::clamp(int(t * float(img->height)), 0, img->height - 1);
        const auto *c = &img->rgba[(std::size_t(ty) * std::size_t(img->width) + std::size_t(tx)) * 4];
        if (c[3] < 26) continue; // a hole
        d = {float(c[0]) * light, float(c[1]) * light, float(c[2]) * light, float(c[3]), near};
      }
  }
  if (!any) return out;
  out.width = out.height = size;
  out.rgba.assign(std::size_t(size) * std::size_t(size) * 4, 0);
  for (int y = 0; y < size; y++)
    for (int x = 0; x < size; x++) {
      float r = 0, g = 0, b = 0, a = 0;
      for (int k = 0; k < kSamples * kSamples; k++) {
        const auto &d = samples[std::size_t(y * kSamples + k / kSamples) * std::size_t(side) + std::size_t(x * kSamples + k % kSamples)];
        r += d.r * d.a, g += d.g * d.a, b += d.b * d.a, a += d.a;
      }
      if (a <= 0) continue;
      auto *p = &out.rgba[(std::size_t(y) * std::size_t(size) + std::size_t(x)) * 4];
      p[0] = std::uint8_t(std::min(255.0f, r / a + 0.5f)), p[1] = std::uint8_t(std::min(255.0f, g / a + 0.5f));
      p[2] = std::uint8_t(std::min(255.0f, b / a + 0.5f)), p[3] = std::uint8_t(a / float(kSamples * kSamples) + 0.5f);
    }
  return out;
}

} // namespace lamium::render
