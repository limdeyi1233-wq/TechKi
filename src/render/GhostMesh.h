// The ghost blocks as one textured mesh for the GL renderer (game/GhostGL): faces between ghosts or against built
// blocks left out, corners shaded like the game's smooth lighting, the built blocks first as occluders.
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>
#include <vector>

#include "game/GhostGL.h"
#include "render/Shapes.h"
#include "schematic/Placement.h"

namespace lamium::render {

struct MeshCell {
  int x, y, z, palette;
};

/**
 * Calls seen(x, y, z) for each block of the structure that one can see: not those with a whole cube on all six sides
 * (glass, leaves and the like only cover each other).
 */
void eachExposed(const schematic::McStructure &s, const std::function<void(int, int, int)> &seen);

/** What is around the ghost blocks (ghostMesh). */
struct MeshWorld {
  std::function<bool(int, int, int)> fullAt; // the finished structure has a whole cube here: shadows in corners
  // Whole cubes of the structure already built: the ghost faces against them are left out, and they hide the
  // ghosts behind them (drawn into the depth only).
  std::vector<schematic::Vec3i> built;
  // Blocks already there that are no whole cubes: they hide the ghosts behind them too, where their texture is not clear.
  // Their shape as for ghosts, from joined() or shapeOf() for the palette index.
  std::vector<MeshCell> shapes;
  // For a piece of a projection, what is there in the other pieces too: the palette index of the ghost at a cell (-1: none
  // there), and whether one of the cubes already built is. Without them: only what is in the lists given.
  std::function<int(int, int, int)> ghostAt;
  std::function<bool(int, int, int)> builtAt;
  std::function<int(int, int, int)> shapeAt; // the palette index of such a block (-1: none): faces between two are left out
};

/**
 * The textured ghost blocks of cells as one mesh (faces between two of them left out), every triangle wound
 * counter-clockwise seen from its front (plants and rails both ways). With a world: corners shaded as the game's
 * smooth lighting does, and the blocks already built first, as occluders.
 */
std::shared_ptr<const game::ghostgl::Mesh>
ghostMesh(const schematic::Vec3i &o, const std::vector<MeshCell> &cells,
          const std::shared_ptr<const game::ghostgl::Atlas> &atlasPtr,
          const std::function<const Shape &(int)> &shapeOf,
          const std::function<bool(const MeshCell &, Shape &)> &joined, const MeshWorld *world = nullptr);

/**
 * Determinant of a 4 x 4 column-major matrix. Below zero for an ordinary camera and projection: then faces wound
 * counter-clockwise seen from their front are counter-clockwise on the screen too (above zero: mirrored).
 */
double determinant(const float m[16]);

/** Whether a box is wholly outside of what a 4 x 4 column-major matrix brings onto the screen. */
bool outOfView(const float mvp[16], const float low[3], const float high[3]);

} // namespace lamium::render
