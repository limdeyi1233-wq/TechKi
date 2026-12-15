#include "render/Canvas.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wsign-compare"
#pragma clang diagnostic ignored "-Wimplicit-fallthrough"
#pragma clang diagnostic ignored "-Wunused-parameter"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif
#include "stb_truetype.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace lamium::render {

std::uint32_t nextChar(std::string_view s, std::size_t &i) {
  const auto c = static_cast<unsigned char>(s[i]);
  const int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
  if (n == 0 || i + std::size_t(n) > s.size()) {
    i++;
    return n == 0 && c < 0x80 ? c : 0xFFFD;
  }
  std::uint32_t cp = n == 1 ? c : n == 2 ? (c & 0x1F) : n == 3 ? (c & 0x0F) : (c & 0x07);
  for (int k = 1; k < n; k++) {
    const auto b = static_cast<unsigned char>(s[i + std::size_t(k)]);
    if ((b & 0xC0) != 0x80) {
      i++;
      return 0xFFFD;
    }
    cp = (cp << 6) | (b & 0x3F);
  }
  i += std::size_t(n);
  return cp;
}

// ---- fonts ----

struct Fonts::Face {
  std::shared_ptr<const void> keep;
  stbtt_fontinfo info{};
};

Fonts::Fonts() = default;
Fonts::~Fonts() = default;

int Fonts::facesIn(const std::uint8_t *data, std::size_t size) {
  if (!data || size < 12) return 0;
  if (std::memcmp(data, "ttcf", 4) == 0) {
    const int n = stbtt_GetNumberOfFonts(data);
    // Each face's offset is in the header: all of them inside the file.
    if (n <= 0 || std::size_t(n) > (size - 12) / 4) return 0;
    return n;
  }
  return stbtt_GetNumberOfFonts(data) > 0 ? 1 : 0;
}

std::string Fonts::familyName(const std::uint8_t *data, std::size_t size, int face) {
  if (face < 0 || face >= facesIn(data, size)) return {};
  const int offset = stbtt_GetFontOffsetForIndex(data, face);
  if (offset < 0 || std::size_t(offset) >= size) return {};
  stbtt_fontinfo info{};
  if (!stbtt_InitFont(&info, data, offset)) return {};
  static constexpr int kTries[][4] = {{3, 1, 0x409, 1}, {3, 1, 0x409, 4}, {1, 0, 0, 1}};
  for (const auto &t : kTries) {
    int len = 0;
    const char *s = stbtt_GetFontNameString(&info, &len, t[0], t[1], t[2], t[3]);
    if (!s || len <= 0) continue;
    std::string out;
    const bool wide = t[0] == 3; // UTF-16, big-endian
    for (int k = wide ? 1 : 0; k < len; k += wide ? 2 : 1) {
      const auto c = static_cast<unsigned char>(s[k]);
      if (wide && s[k - 1] != 0) continue;
      if (c >= 0x20 && c < 0x7F) out += char(c);
    }
    if (!out.empty()) return out;
  }
  return {};
}

bool Fonts::add(std::shared_ptr<const void> keep, const std::uint8_t *data, std::size_t size, int face) {
  const int faces = facesIn(data, size);
  if (faces <= 0) return false;
  if (face < 0) {
    face = 0;
    for (int i = 0; i < faces; i++) {
      const auto name = familyName(data, size, i);
      if (name.ends_with(" SC") || name.find(" SC ") != std::string::npos || name.find("Hans") != std::string::npos) {
        face = i;
        break;
      }
    }
  }
  if (face >= faces) return false;
  const int offset = stbtt_GetFontOffsetForIndex(data, face);
  if (offset < 0 || std::size_t(offset) >= size) return false;
  auto f = std::make_unique<Face>();
  if (!stbtt_InitFont(&f->info, data, offset)) return false;
  f->keep = std::move(keep);
  mFaces.push_back(std::move(f));
  return true;
}

std::pair<int, int> Fonts::find(std::uint32_t cp) const {
  if (cp == '\t') cp = ' ';
  for (std::size_t i = 0; i < mFaces.size(); i++)
    if (const int g = stbtt_FindGlyphIndex(&mFaces[i]->info, int(cp)); g > 0) return {int(i), g};
  return {-1, 0};
}

float Fonts::advance(std::uint32_t cp, float size) const {
  const auto [font, glyph] = find(cp);
  if (font < 0) return size * 0.5f;
  int adv = 0, lsb = 0;
  const auto &info = mFaces[std::size_t(font)]->info;
  stbtt_GetGlyphHMetrics(&info, glyph, &adv, &lsb);
  return float(adv) * stbtt_ScaleForMappingEmToPixels(&info, size);
}

float Fonts::width(std::string_view utf8, float size) const {
  float w = 0;
  for (std::size_t i = 0; i < utf8.size();) w += advance(nextChar(utf8, i), size);
  return w;
}

Fonts::Bitmap Fonts::raster(int font, int glyph, float px) const {
  Bitmap b;
  if (font < 0 || std::size_t(font) >= mFaces.size()) return b;
  const auto &info = mFaces[std::size_t(font)]->info;
  const float scale = stbtt_ScaleForMappingEmToPixels(&info, px);
  int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  stbtt_GetGlyphBitmapBox(&info, glyph, scale, scale, &x0, &y0, &x1, &y1);
  if (x1 <= x0 || y1 <= y0 || x1 - x0 > 1024 || y1 - y0 > 1024) return b;
  b.w = x1 - x0;
  b.h = y1 - y0;
  b.x0 = x0;
  b.y0 = y0;
  b.alpha.assign(std::size_t(b.w) * std::size_t(b.h), 0);
  stbtt_MakeGlyphBitmap(&info, b.alpha.data(), b.w, b.h, b.w, scale, scale, glyph);
  return b;
}

// ---- canvas ----

namespace {

std::uint32_t rgba(std::uint32_t argb) {
  const std::uint32_t a = argb >> 24, r = (argb >> 16) & 0xFF, g = (argb >> 8) & 0xFF, b = argb & 0xFF;
  return r | (g << 8) | (b << 16) | (a << 24);
}

void tri(std::vector<Vertex> &v, const Vertex &a, const Vertex &b, const Vertex &c) {
  v.push_back(a);
  v.push_back(b);
  v.push_back(c);
}

void quad(std::vector<Vertex> &v, const Vertex (&q)[4]) {
  tri(v, q[0], q[1], q[2]);
  tri(v, q[0], q[2], q[3]);
}

/** A box (rounded corners, or an outline) centred on (cx, cy), its width along (ux, uy): drawn by its distance to
 *  the edge in the shader, so every edge is smooth. */
void shape(std::vector<Vertex> &v, float cx, float cy, float ux, float uy, float hx, float hy, float radius,
           float stroke, std::uint32_t color) {
  if (!(hx > 0) || !(hy > 0) || !std::isfinite(cx) || !std::isfinite(cy)) return;
  radius = std::clamp(radius, 0.0f, std::min(hx, hy));
  const float ex = hx + 1, ey = hy + 1; // a pixel more for the smooth edge
  static constexpr float kCorner[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
  Vertex q[4];
  for (int k = 0; k < 4; k++) {
    const float lx = kCorner[k][0] * ex, ly = kCorner[k][1] * ey;
    q[k] = {{cx + ux * lx - uy * ly, cy + uy * lx + ux * ly}, {lx, ly}, {hx, hy}, radius, stroke, color, 1};
  }
  quad(v, q);
}

} // namespace

Canvas::Canvas(int atlasSize) : mSize(std::clamp(atlasSize, 64, 4096)) {
  mAtlas.assign(std::size_t(mSize) * std::size_t(mSize), 0);
  mDirtyTo = mSize;
}

void Canvas::setFonts(std::shared_ptr<const Fonts> fonts) {
  mFonts = std::move(fonts);
  reset();
}

std::pair<int, int> Canvas::takeDirtyRows() {
  const std::pair<int, int> r{mDirtyFrom, mDirtyTo};
  mDirtyFrom = mDirtyTo = 0;
  return r.second > r.first ? r : std::pair<int, int>{0, 0};
}

void Canvas::reset() {
  mGlyphs.clear();
  std::fill(mAtlas.begin(), mAtlas.end(), std::uint8_t(0));
  mShelfX = mShelfY = mShelfH = 0;
  mDirtyFrom = 0;
  mDirtyTo = mSize;
  mResets++;
}

bool Canvas::place(int w, int h, int &x, int &y) {
  if (w > mSize || h > mSize) return false;
  if (mShelfX + w > mSize) {
    mShelfY += mShelfH;
    mShelfX = mShelfH = 0;
  }
  if (mShelfY + h > mSize) return false;
  x = mShelfX;
  y = mShelfY;
  mShelfX += w;
  mShelfH = std::max(mShelfH, h);
  if (mDirtyTo <= mDirtyFrom) {
    mDirtyFrom = y;
    mDirtyTo = y + h;
  } else {
    mDirtyFrom = std::min(mDirtyFrom, y);
    mDirtyTo = std::max(mDirtyTo, y + h);
  }
  return true;
}

const Canvas::Glyph *Canvas::glyph(int font, int g, float size) {
  const int px = std::clamp(int(std::lround(size)), 4, 256);
  const std::uint64_t key = (std::uint64_t(font) << 48) | (std::uint64_t(std::uint32_t(g)) << 16) | std::uint64_t(px);
  if (auto it = mGlyphs.find(key); it != mGlyphs.end()) return &it->second;
  Glyph out;
  out.px = float(px);
  const auto bmp = mFonts->raster(font, g, float(px));
  if (bmp.w > 0) {
    int x = 0, y = 0;
    if (!place(bmp.w + 2, bmp.h + 2, x, y)) { // one clear pixel round each glyph: no bleeding when smoothed
      mOverflow = true;
      return nullptr;
    }
    for (int row = 0; row < bmp.h; row++)
      std::memcpy(&mAtlas[std::size_t(y + 1 + row) * std::size_t(mSize) + std::size_t(x + 1)],
                  &bmp.alpha[std::size_t(row) * std::size_t(bmp.w)], std::size_t(bmp.w));
    const float s = 1.0f / float(mSize);
    out.u0 = float(x + 1) * s;
    out.v0 = float(y + 1) * s;
    out.u1 = float(x + 1 + bmp.w) * s;
    out.v1 = float(y + 1 + bmp.h) * s;
    out.w = bmp.w;
    out.h = bmp.h;
    out.x0 = bmp.x0;
    out.y0 = bmp.y0;
  }
  return &mGlyphs.emplace(key, out).first->second;
}

void Canvas::build(const std::vector<const std::vector<Cmd> *> &layers,
                   const std::function<bool(const std::string &)> &hasImage, std::vector<Vertex> &verts,
                   std::vector<Batch> &batches) {
  mOverflow = false;
  buildOnce(layers, hasImage, verts, batches);
  if (!mOverflow) return;
  reset(); // the atlas is full: start it again with only what this frame shows
  mOverflow = false;
  buildOnce(layers, hasImage, verts, batches);
}

void Canvas::buildOnce(const std::vector<const std::vector<Cmd> *> &layers,
                       const std::function<bool(const std::string &)> &hasImage, std::vector<Vertex> &verts,
                       std::vector<Batch> &batches) {
  verts.clear();
  batches.clear();
  const auto use = [&](const std::string &image) {
    if (batches.empty() || batches.back().image != image) batches.push_back({image, std::uint32_t(verts.size()), 0});
  };
  for (const auto *layer : layers) {
    if (!layer) continue;
    for (const auto &c : *layer) {
      const std::uint32_t color = rgba(c.color);
      if ((c.color >> 24) == 0) continue;
      switch (c.type) {
      case CmdType::RectFilled:
      case CmdType::Rect: {
        if (!(c.w > 0) || !(c.h > 0)) break;
        use({});
        const float stroke = c.type == CmdType::Rect ? std::max(c.size, 1.0f) : 0.0f;
        shape(verts, c.x + c.w / 2, c.y + c.h / 2, 1, 0, c.w / 2, c.h / 2, c.x3, stroke, color);
        break;
      }
      case CmdType::CircleFilled:
        if (!(c.size > 0)) break;
        use({});
        shape(verts, c.x, c.y, 1, 0, c.size, c.size, c.size, 0, color);
        break;
      case CmdType::Line: {
        const float len = std::hypot(c.w, c.h), t = std::max(c.size, 1.0f);
        if (!std::isfinite(len)) break;
        use({});
        const float ux = len > 1e-4f ? c.w / len : 1, uy = len > 1e-4f ? c.h / len : 0;
        shape(verts, c.x + c.w / 2, c.y + c.h / 2, ux, uy, len / 2 + t / 2, t / 2, t / 2, 0, color);
        break;
      }
      case CmdType::TriangleFilled: {
        use({});
        const auto at = [&](float x, float y) { return Vertex{{x, y}, {0, 0}, {0, 0}, 0, 0, color, 0}; };
        tri(verts, at(c.x, c.y), at(c.w, c.h), at(c.x3, c.y3));
        break;
      }
      case CmdType::Image: {
        if (c.imageId.empty() || !(c.w > 0) || !(c.h > 0) || !hasImage || !hasImage(c.imageId)) break;
        use(c.imageId);
        const Vertex q[4] = {{{c.x, c.y}, {0, 0}, {0, 0}, 0, 0, color, 3},
                             {{c.x + c.w, c.y}, {1, 0}, {0, 0}, 0, 0, color, 3},
                             {{c.x + c.w, c.y + c.h}, {1, 1}, {0, 0}, 0, 0, color, 3},
                             {{c.x, c.y + c.h}, {0, 1}, {0, 0}, 0, 0, color, 3}};
        quad(verts, q);
        break;
      }
      case CmdType::Text: {
        if (!mFonts || mFonts->count() == 0 || c.text.empty() || !(c.size > 1) || c.size > 1000) break;
        use({});
        float penX = c.x, baseY = c.y;
        for (std::size_t i = 0; i < c.text.size();) {
          const std::uint32_t cp = nextChar(c.text, i);
          if (cp == '\n') {
            penX = c.x;
            baseY += c.size * 1.3f;
            continue;
          }
          const auto [font, g] = mFonts->find(cp);
          const float adv = mFonts->advance(cp, c.size);
          if (font >= 0) {
            if (const Glyph *gl = glyph(font, g, c.size); gl && gl->w > 0) {
              const float k = c.size / gl->px;
              const float x0 = std::round(penX) + float(gl->x0) * k, y0 = std::round(baseY) + float(gl->y0) * k;
              const float x1 = x0 + float(gl->w) * k, y1 = y0 + float(gl->h) * k;
              const Vertex q[4] = {{{x0, y0}, {gl->u0, gl->v0}, {0, 0}, 0, 0, color, 2},
                                   {{x1, y0}, {gl->u1, gl->v0}, {0, 0}, 0, 0, color, 2},
                                   {{x1, y1}, {gl->u1, gl->v1}, {0, 0}, 0, 0, color, 2},
                                   {{x0, y1}, {gl->u0, gl->v1}, {0, 0}, 0, 0, color, 2}};
              quad(verts, q);
            }
          }
          penX += adv;
        }
        break;
      }
      }
    }
  }
  for (std::size_t i = 0; i < batches.size(); i++)
    batches[i].count =
        (i + 1 < batches.size() ? batches[i + 1].first : std::uint32_t(verts.size())) - batches[i].first;
  std::erase_if(batches, [](const Batch &b) { return b.count == 0; });
}

} // namespace lamium::render
