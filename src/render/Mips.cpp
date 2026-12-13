#include "render/Mips.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace lamium::render {

std::vector<std::vector<std::uint8_t>> atlasMips(const std::vector<std::uint8_t> &rgba, int width, int height,
                                                 int tile) {
  std::vector<std::vector<std::uint8_t>> levels;
  if (tile < 2 || (tile & (tile - 1)) || width <= 0 || height <= 0 || width % tile || height % tile ||
      rgba.size() != std::size_t(width) * std::size_t(height) * 4)
    return levels;
  const int cols = width / tile, rows = height / tile;
  // Share of each tile's pixels shown at full size.
  std::vector<double> shown(std::size_t(cols) * std::size_t(rows), 0);
  for (int y = 0; y < height; y++)
    for (int x = 0; x < width; x++)
      if (rgba[(std::size_t(y) * std::size_t(width) + std::size_t(x)) * 4 + 3] >= 128)
        shown[std::size_t(y / tile) * std::size_t(cols) + std::size_t(x / tile)] += 1;
  for (auto &v : shown) v /= double(tile) * double(tile);
  // Colour times opacity, and opacity (0..1), averaged down level by level.
  std::vector<float> cur(rgba.size());
  for (std::size_t i = 0; i < rgba.size(); i += 4) {
    const float a = float(rgba[i + 3]) / 255.0f;
    for (int c = 0; c < 3; c++) cur[i + std::size_t(c)] = float(rgba[i + std::size_t(c)]) / 255.0f * a;
    cur[i + 3] = a;
  }
  int w = width, h = height, t = tile;
  auto byte = [](float v) { return std::uint8_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
  while (t > 1) {
    const int nw = w / 2, nh = h / 2;
    t /= 2;
    std::vector<float> next(std::size_t(nw) * std::size_t(nh) * 4, 0);
    for (int y = 0; y < nh; y++)
      for (int x = 0; x < nw; x++)
        for (int c = 0; c < 4; c++) {
          float sum = 0;
          for (int dy = 0; dy < 2; dy++)
            for (int dx = 0; dx < 2; dx++)
              sum += cur[(std::size_t(2 * y + dy) * std::size_t(w) + std::size_t(2 * x + dx)) * 4 + std::size_t(c)];
          next[(std::size_t(y) * std::size_t(nw) + std::size_t(x)) * 4 + std::size_t(c)] = sum / 4;
        }
    std::vector<std::uint8_t> out(next.size());
    for (std::size_t i = 0; i < next.size(); i += 4) {
      const float a = next[i + 3];
      for (int c = 0; c < 3; c++) out[i + std::size_t(c)] = a > 0 ? byte(next[i + std::size_t(c)] / a) : 0;
    }
    // Each tile's opacity scaled by the least factor that shows as many pixels as at full size.
    const int n = t * t;
    std::vector<float> alpha(static_cast<std::size_t>(n));
    for (int ty = 0; ty < rows; ty++)
      for (int tx = 0; tx < cols; tx++) {
        for (int y = 0; y < t; y++)
          for (int x = 0; x < t; x++)
            alpha[std::size_t(y * t + x)] =
                next[(std::size_t(ty * t + y) * std::size_t(nw) + std::size_t(tx * t + x)) * 4 + 3];
        const double part = shown[std::size_t(ty) * std::size_t(cols) + std::size_t(tx)];
        const int want = part > 0 ? std::max(1, int(std::lround(part * n))) : 0; // a sparse plant: still a pixel
        auto count = [&](float scale) {
          int k = 0;
          for (float a : alpha) k += byte(a * scale) >= 128;
          return k;
        };
        float scale = 1;
        if (count(1) != want) {
          float lo = 0, hi = 255;
          for (int i = 0; i < 24; i++) {
            const float mid = (lo + hi) / 2;
            (count(mid) >= want ? hi : lo) = mid;
          }
          scale = hi;
        }
        for (int y = 0; y < t; y++)
          for (int x = 0; x < t; x++)
            out[(std::size_t(ty * t + y) * std::size_t(nw) + std::size_t(tx * t + x)) * 4 + 3] =
                byte(alpha[std::size_t(y * t + x)] * scale);
      }
    levels.push_back(std::move(out));
    cur = std::move(next);
    w = nw, h = nh;
  }
  return levels;
}

} // namespace lamium::render
