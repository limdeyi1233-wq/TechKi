// Draws the see-through ghost blocks with OpenGL ES inside the game's own frame: hooks eglSwapBuffers, renders
// the blocks with a depth buffer into a texture of its own, then blends it over the finished frame. No limit on
// the number of blocks and full texture detail, unlike the overlay's draw commands.
#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lamium::game::ghostgl {

struct Vertex {
  float pos[3];   // relative to Mesh::origin
  float local[2]; // 0..1 across the texture tile
  float tile[2];  // the tile's top-left corner in the atlas (0..1)
  float shade;    // face light
  float edge[2];  // distance along the quad's two edges (blocks), for the outline
  float size[2];  // the quad's edge lengths (blocks)
};

struct Atlas {
  int width = 0, height = 0; // pixels
  int tile = 16;             // tile side in pixels
  // Smaller copies for far away, each half the size of the one before (render::atlasMips; made with the atlas, off
  // the render thread).
  std::vector<std::vector<std::uint8_t>> mips;
  std::vector<std::uint8_t> rgba;
  std::vector<int> tileOf; // filled by the caller: which tile shows what (for the ghosts: palette * faces + face)
};

struct Mesh {
  double origin[3]{};
  std::vector<Vertex> vertices;
  std::vector<std::uint32_t> indices;  // two triangles per quad
  std::uint32_t occluderIndexCount = 0; // the first indices: blocks already in the world, drawn into the depth only
  // The next ones: such blocks that are no whole cubes (doors, stairs, panes), into the depth where their texture is not clear
  std::uint32_t cutoutIndexCount = 0;
  bool frontFaces = false; // triangles wound counter-clockwise seen from their front: their backs need not be drawn
  // The last indices: the faces whose texture has clear parts once more, those parts filled with a see-through light
  // blue when the view is tinted (glass shows as a light blue cube, as in Java's projection mods).
  std::uint32_t clearIndexCount = 0;
  std::shared_ptr<const Atlas> atlas;
  /** How many of the first indices only hide what is behind them. */
  [[nodiscard]] std::size_t hiding() const { return std::min(std::size_t(occluderIndexCount) + cutoutIndexCount, indices.size()); }
  bool bounded = false; // low and high are set: the box, relative to origin, all vertices are in. Not drawn while out of view
  float low[3]{}, high[3]{};
};

/** What is drawn as one: the pieces of a projection. Each is a few calls more for every frame. */
using Scene = std::vector<std::shared_ptr<const Mesh>>;

struct View {
  bool flipForward = false;
  bool gameFov = true; // the game's projection matrix (else fovY / fovHorizontal)
  float fovY = 70;
  bool fovHorizontal = false;
  float alpha = 0.55f;
  bool outlines = true;
  bool smooth = true; // 4x multisampling and mipmapped textures (no jagged edges, no shimmer far away)
  float tint = 0; // 0..1: how far the textured blocks turn light blue (as Java's projection mods draw them)
  int lagFrames = 0; // draw with the camera of this many frames before the latest
  // The overlay's screen size: its width / height is the aspect the overlay's outlines line up with in the game.
  float overlayW = 0, overlayH = 0;
};

/** Chunk borders and light numbers painted on the block tops. */
struct HelperVertex {
  float pos[3];             // relative to HelperMesh::origin
  float uv[2];              // in the font (Atlas below)
  std::uint8_t color[4];
};

/**
 * Kinds of helper pixels, by the colour drawn into the helpers' own buffer: white is drawn white, blue tints the
 * game's colour 20 % blue, magenta turns the game's colour c into c * 2.5 * (1 - c) (as the shader pack does).
 */
constexpr std::uint8_t kHelperWhite = 1, kHelperBlue = 2, kHelperContrast = 4;

struct HelperMesh {
  std::uint8_t kinds = 0; // which of the kinds above it has
  double origin[3]{};
  std::vector<HelperVertex> vertices;
  std::vector<std::uint32_t> indices;     // two triangles per quad
  std::uint32_t occluderIndexCount = 0;    // the first indices: terrain faces, drawn into the depth only
  std::shared_ptr<const Atlas> font;       // white glyphs; alpha < 0.5 is not drawn
};

/** The player's shapes: see-through faces with a line along every block edge on them. */
struct ShapeVertex {
  float pos[3];          // relative to ShapeMesh::origin
  float edge[2];         // blocks along the quad's two edges: the block grid is where these are whole numbers
  std::uint8_t color[4]; // alpha: the faces' opacity (0: only the lines)
};

struct ShapeMesh {
  double origin[3]{};
  std::vector<ShapeVertex> vertices;
  std::vector<std::uint32_t> indices; // two triangles per quad
};

/** Worker thread: hooks the frame swap once the graphics library is loaded. True when hooked or given up. */
bool install(std::string &status);

/**
 * What to draw from the next frame on; null draws nothing. Meshes that were in the last one too are on the GPU already,
 * only the others are sent there.
 */
void setScene(std::shared_ptr<const Scene> scene, const View &view);

/** The helpers to draw from the next frame on; null draws none. */
void setHelpers(std::shared_ptr<const HelperMesh> mesh, const View &view);

/** The entities' boxes (game/EntityBoxes.h), read anew each frame. width: of the lines, in the overlay's units; 0 draws none. */
void setBoxes(float width, const View &view);

/** The shapes to draw from the next frame on; null draws none. */
void setShapes(std::shared_ptr<const ShapeMesh> mesh, const View &view);

/**
 * The structure's entities to draw from the next frame on (null: none). Same vertices as the ghost blocks; the
 * atlas is one square image (tile = width = height), so a vertex's local is its place in the whole atlas.
 */
void setEntities(std::shared_ptr<const Mesh> mesh, const View &view);

/** The other projections' ghost blocks (one mesh each, at most kMaxExtraMeshes), drawn like the scene. */
constexpr std::size_t kMaxExtraMeshes = 8;
void setExtraScenes(std::vector<std::shared_ptr<const Mesh>> meshes, const View &view);

/** Whether the frame swap is hooked. */
bool installed();

/** Whether the game's frame swap goes through the hook (install found the game's import of eglSwapBuffers). */
bool swapHooked();

/** Whether frames were drawn in the last second (else the overlay draws the blocks). */
bool active();
/** Whether something should have been drawn in the last second and was not: status() says why. */
bool stuck();

/** Frames drawn so far. */
std::uint64_t frames();

/** One line for the debug text. */
std::string status();

} // namespace lamium::game::ghostgl
