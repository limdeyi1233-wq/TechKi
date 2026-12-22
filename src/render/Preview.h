// The small turning model of a structure in the corner of the screen: which lines it is drawn with.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

#include "render/Projection.h"

namespace lamium::render {

/** An edge between outer faces of the blocks. */
struct PreviewEdge {
  Vec3 a, b;
  struct Face {
    std::int8_t axis = -1; // 0 x, 1 y, 2 z: what the face looks along; -1: no face
    bool plus = false;     // … towards plus or minus
    float at = 0;          // where on that axis it is
    bool operator==(const Face &) const = default;
  };
  std::array<Face, 4> faces; // those it belongs to
  /** One of its faces is turned to the eye (another block may still be in front of it). */
  [[nodiscard]] bool seenFrom(const Vec3 &eye) const;
};

struct PreviewModel {
  int lump = 1; // blocks to a side of what is drawn as one
  std::vector<PreviewEdge> edges;
};

/**
 * The model of the blocks at cells (all that have a free side; in a box of size, from 0). solid: a block is there, for
 * the ones inside. A small one shows every block; a bigger one only where the shape bends, and past maxEdges lines
 * lumps of blocks are drawn as one: it is always all of it.
 */
PreviewModel previewModel(const std::vector<std::array<int, 3>> &cells, const std::array<int, 3> &size,
                          const std::function<bool(int, int, int)> &solid, std::size_t maxEdges);

} // namespace lamium::render
