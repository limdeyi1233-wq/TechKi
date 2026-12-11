#include "assets/Image.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_TGA
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_MAX_DIMENSIONS 8192
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wsign-compare"
#pragma clang diagnostic ignored "-Wimplicit-fallthrough"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#endif
#include "stb_image.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace lamium::assets {

std::optional<Image> decodeImage(std::span<const std::uint8_t> data) {
  if (data.empty() || data.size() > (64u << 20)) return std::nullopt;
  int w = 0, h = 0, n = 0;
  unsigned char *px = stbi_load_from_memory(data.data(), int(data.size()), &w, &h, &n, 4);
  if (!px) return std::nullopt;
  Image img;
  img.width = w;
  img.height = h;
  img.rgba.assign(px, px + std::size_t(w) * std::size_t(h) * 4);
  stbi_image_free(px);
  return img;
}

std::optional<std::vector<std::uint8_t>> inflateRaw(std::span<const std::uint8_t> data, std::uint64_t expectedSize,
                                                    std::uint64_t maxSize) {
  if (expectedSize > maxSize || data.size() > maxSize || expectedSize >= 0x7fffffff) return std::nullopt;
  std::vector<std::uint8_t> out(std::size_t(expectedSize) + 1);
  const int n = stbi_zlib_decode_noheader_buffer(reinterpret_cast<char *>(out.data()), int(out.size()),
                                                 reinterpret_cast<const char *>(data.data()), int(data.size()));
  if (n < 0) return std::nullopt;
  out.resize(std::size_t(n));
  return out;
}

std::optional<std::vector<std::uint8_t>> inflateRawAny(std::span<const std::uint8_t> data, std::uint64_t maxSize) {
  if (data.size() > maxSize || data.size() >= 0x7fffffff) return std::nullopt;
  int n = 0;
  char *out = stbi_zlib_decode_noheader_malloc(reinterpret_cast<const char *>(data.data()), int(data.size()), &n);
  if (!out) return std::nullopt;
  std::optional<std::vector<std::uint8_t>> r;
  if (n >= 0 && std::uint64_t(n) <= maxSize) r.emplace(reinterpret_cast<std::uint8_t *>(out), reinterpret_cast<std::uint8_t *>(out) + n);
  STBI_FREE(out);
  return r;
}

Image iconFrom(const Image &t, int size) {
  Image out;
  out.width = out.height = size;
  out.rgba.assign(std::size_t(size) * std::size_t(size) * 4, 0);
  const int side = std::min(t.width, t.height);
  if (side <= 0) return out;
  for (int y = 0; y < size; y++)
    for (int x = 0; x < size; x++) {
      const int sx = x * side / size, sy = y * side / size;
      std::memcpy(&out.rgba[(std::size_t(y) * std::size_t(size) + std::size_t(x)) * 4],
                  &t.rgba[(std::size_t(sy) * std::size_t(t.width) + std::size_t(sx)) * 4], 4);
    }
  return out;
}

std::vector<std::uint32_t> texelGrid(const Image &t, int d) {
  std::vector<std::uint32_t> out;
  const int side = std::min(t.width, t.height);
  if (d <= 0 || side <= 0) return out;
  out.reserve(std::size_t(d) * std::size_t(d));
  for (int cy = 0; cy < d; cy++)
    for (int cx = 0; cx < d; cx++) {
      const int x0 = cx * side / d, x1 = std::max(x0 + 1, (cx + 1) * side / d);
      const int y0 = cy * side / d, y1 = std::max(y0 + 1, (cy + 1) * side / d);
      std::uint64_t r = 0, g = 0, b = 0, weight = 0, alpha = 0, n = 0;
      for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
          const std::uint8_t *p = &t.rgba[(std::size_t(y) * std::size_t(t.width) + std::size_t(x)) * 4];
          r += std::uint64_t(p[0]) * p[3];
          g += std::uint64_t(p[1]) * p[3];
          b += std::uint64_t(p[2]) * p[3];
          weight += p[3];
          alpha += p[3];
          n++;
        }
      const std::uint32_t a = std::uint32_t(alpha / n);
      const std::uint32_t R = weight ? std::uint32_t(r / weight) : 0, G = weight ? std::uint32_t(g / weight) : 0,
                          B = weight ? std::uint32_t(b / weight) : 0;
      out.push_back(a << 24 | R << 16 | G << 8 | B);
    }
  return out;
}

} // namespace lamium::assets
