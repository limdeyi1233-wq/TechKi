#pragma once

// TechKi's own 2D drawing (the HUD, the floating ball, the menu panel) turned into triangles for OpenGL: text in the
// phone's own fonts (stb_truetype, glyphs packed into one atlas), boxes with rounded corners, circles and lines with
// smooth edges. No OpenGL here, so it is tested on a computer; game/Overlay draws the result over the game's frame.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lamium::render {

/** The same kinds, in the same order, as the launcher's overlay draw commands. */
enum class CmdType { Text, Rect, Line, RectFilled, CircleFilled, TriangleFilled, Image };

/**
 * One draw command, with the launcher's field names: text sits on its baseline at (x, y), `size` pixels to the em;
 * Rect / RectFilled are x, y, w, h with corner radius x3 (Rect: an outline `size` wide); a line goes from (x, y) by
 * the offset (w, h), `size` wide; a circle is centred on (x, y) with radius `size`; a triangle's corners are (x, y),
 * (w, h), (x3, y3); an image fills x, y, w, h. Colour 0xAARRGGBB.
 */
struct Cmd {
  CmdType type{};
  float x{}, y{}, w{}, h{}, x3{}, y3{};
  std::uint32_t color{};
  float size{};
  std::string text;
  std::string fontId; // unused: kept so code written for the launcher's commands builds unchanged
  std::string imageId;
};

/** Decodes the UTF-8 character at s[i] and moves i past it (a broken byte: U+FFFD, one byte). */
std::uint32_t nextChar(std::string_view s, std::size_t &i);

/** Fonts tried in order for each character: a Latin one first, then one with Chinese. */
class Fonts {
public:
  Fonts();
  ~Fonts();
  Fonts(const Fonts &) = delete;
  Fonts &operator=(const Fonts &) = delete;

  /**
   * A font file's bytes, kept alive by `keep` (an mmap, a vector). face: the font in a collection (.ttc); -1 picks
   * the one named for simplified Chinese, else the first. False when it is not a font stb_truetype can read.
   */
  bool add(std::shared_ptr<const void> keep, const std::uint8_t *data, std::size_t size, int face = -1);
  [[nodiscard]] std::size_t count() const { return mFaces.size(); }
  /** The first font with the character and its glyph there; {-1, 0} when none has it. */
  [[nodiscard]] std::pair<int, int> find(std::uint32_t cp) const;
  /** Pen advance for the character at `size` pixels to the em (a missing one: half the size). */
  [[nodiscard]] float advance(std::uint32_t cp, float size) const;
  [[nodiscard]] float width(std::string_view utf8, float size) const;

  struct Bitmap {
    int w = 0, h = 0, x0 = 0, y0 = 0; // x0, y0: the top-left corner from the pen on the baseline
    std::vector<std::uint8_t> alpha;
  };
  [[nodiscard]] Bitmap raster(int font, int glyph, float px) const;

  /** How many fonts a file holds (1 for a plain .ttf / .otf, 0 when it is not a font). */
  static int facesIn(const std::uint8_t *data, std::size_t size);
  /** A font's family name (ASCII letters only), for picking a collection's face. */
  static std::string familyName(const std::uint8_t *data, std::size_t size, int face);

private:
  struct Face;
  std::vector<std::unique_ptr<Face>> mFaces;
};

struct Vertex {
  float pos[2];        // pixels from the top-left corner
  float uv[2];         // texture place (glyph, image); for a shape, the point from the shape's centre (pixels)
  float half[2];       // shape: half its width and height
  float radius;        // shape: corner radius
  float stroke;        // shape: outline width (0: filled)
  std::uint32_t color; // bytes r, g, b, a (not premultiplied)
  float mode;          // 0 flat, 1 shape with smooth edges, 2 glyph, 3 image
};

/** Vertices first .. first + count - 1 drawn with one texture: the glyph atlas (image empty) or an image. */
struct Batch {
  std::string image;
  std::uint32_t first = 0, count = 0;
};

class Canvas {
public:
  explicit Canvas(int atlasSize = 2048);

  void setFonts(std::shared_ptr<const Fonts> fonts);

  /**
   * Triangles (three vertices each, no indices) for the layers' commands, in order. `hasImage` says which image ids
   * can be drawn; others are left out. Glyphs not drawn before are added to the atlas.
   */
  void build(const std::vector<const std::vector<Cmd> *> &layers, const std::function<bool(const std::string &)> &hasImage,
             std::vector<Vertex> &verts, std::vector<Batch> &batches);

  /** The glyph atlas: one byte a pixel, atlasSize() on each side. */
  [[nodiscard]] int atlasSize() const { return mSize; }
  [[nodiscard]] const std::vector<std::uint8_t> &atlas() const { return mAtlas; }
  /** Rows [first, last) changed since the last call; {0, 0} when none. */
  std::pair<int, int> takeDirtyRows();
  [[nodiscard]] std::size_t glyphCount() const { return mGlyphs.size(); }
  [[nodiscard]] int resets() const { return mResets; }

private:
  struct Glyph {
    float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
    int w = 0, h = 0, x0 = 0, y0 = 0;
    float px = 0;
  };
  const Glyph *glyph(int font, int g, float size);
  bool place(int w, int h, int &x, int &y);
  void reset();
  void buildOnce(const std::vector<const std::vector<Cmd> *> &layers,
                 const std::function<bool(const std::string &)> &hasImage, std::vector<Vertex> &verts,
                 std::vector<Batch> &batches);

  int mSize;
  std::vector<std::uint8_t> mAtlas;
  std::shared_ptr<const Fonts> mFonts;
  std::unordered_map<std::uint64_t, Glyph> mGlyphs;
  int mShelfX = 0, mShelfY = 0, mShelfH = 0;
  int mDirtyFrom = 0, mDirtyTo = 0;
  bool mOverflow = false;
  int mResets = 0;
};

} // namespace lamium::render
