// A projection's ghost blocks in pieces: the world cut into cubes, a mesh for each one with something in it. When blocks
// are built, only the pieces they are in or beside are made and sent to the GPU again; a big projection as one mesh is
// tens of megabytes.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

#include "game/GhostGL.h"
#include "render/GhostMesh.h"
#include "schematic/Placement.h"

namespace lamium::render {

class GhostSections {
public:
  struct Block {
    MeshCell cell;
    std::uint64_t look; // of a ghost: any number from kGhost on that tells its looks from others'; or one of these:
    bool there = false; // with a look like a ghost's: a block already there that is no whole cube (MeshWorld::shapes)
  };
  static constexpr std::uint64_t kBuilt = 0;       // a whole cube already there
  static constexpr std::uint64_t kBuiltInside = 1; // the same with nothing unfinished beside it: it may come and go unnoticed
  static constexpr std::uint64_t kGhost = 2;

  static constexpr std::size_t kMost = 64; // pieces

  /**
   * The scene for these blocks: the same one as long as nothing is changed. `about` stands for all that is not in the
   * blocks: the atlas, what shapeOf, joined and fullAt say; see ghostMesh for these. Null: no ghosts.
   */
  const std::shared_ptr<const game::ghostgl::Scene> &
  update(std::uint64_t about, const schematic::Vec3i &origin, const std::vector<Block> &blocks,
         const std::shared_ptr<const game::ghostgl::Atlas> &atlas, const std::function<const Shape &(int)> &shapeOf,
         const std::function<bool(const MeshCell &, Shape &)> &joined, const std::function<bool(int, int, int)> &fullAt);

  void clear() { *this = GhostSections(); }

  [[nodiscard]] const std::shared_ptr<const game::ghostgl::Scene> &scene() const { return mScene; }
  /** How many faces it has. */
  [[nodiscard]] std::size_t faces() const;

private:
  struct Section {
    std::uint64_t blocks = 0; // a sum over those in it and beside it
    std::shared_ptr<const game::ghostgl::Mesh> mesh;
  };
  std::unordered_map<std::uint64_t, Section> mSections; // by packPos of their place, in steps of their size
  int mShift = 0;                                       // they are 1 << this blocks a side; 0: not chosen yet
  std::uint64_t mAbout = 0;
  std::shared_ptr<const game::ghostgl::Scene> mScene;
};

} // namespace lamium::render
