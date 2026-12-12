// Builds what the "红区亮显夜矿透" shader pack draws on the terrain, as a mesh drawn by ghostgl:
// - redstone power: on the top of every redstone dust its power as a small white number, with two lines and the
//   power in binary (four marks, the highest bit on the left) under it; fixed to the world, read facing north;
// - chunk borders, within 48 blocks: the edges of the 16 × 16 × 16 sections tinted blue, and the block outlines
//   along the chunk edges in a contrasting colour.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "game/BlockReader.h"
#include "game/ServerBridge.h"
#include "game/GhostGL.h"
#include "render/Figures.h"

namespace lamium::game::helpers {

struct Options {
  bool redstone = false;
  bool hideZero = false; // leave out the dust without power
  // comparators' output signals by cell (single player), drawn like a dust's power; null: not known
  const std::vector<server::ComparatorReading> *signals = nullptr;
  bool chunks = false;
  double eye[3]{};       // camera position
};

/** A white patch to draw with. */
std::shared_ptr<const ghostgl::Atlas> font();

/** Null when there is nothing to draw. */
std::shared_ptr<ghostgl::HelperMesh> build(const PowerSnapshot *power, const SurfaceMap *surface, const Options &o);

/**
 * The shapes' mesh around `origin` (the camera), null when none is shown. A shape too big to draw is left out and
 * named in `skipped`.
 */
std::shared_ptr<ghostgl::ShapeMesh> buildFigures(const std::vector<render::Figure> &figures, const double origin[3],
                                                 std::vector<std::string> *skipped = nullptr);

} // namespace lamium::game::helpers
