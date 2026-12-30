// The shape of a block for the see-through ghost blocks: slabs, stairs, rails, plants… as textured quads.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>

#include "render/Projection.h"
#include "schematic/McStructure.h"

namespace lamium::render {

/**
 * Which of the block's textures a quad shows: blocks.json up / down / side; north … west by name; and for blocks
 * with a front (furnaces, chests, observers…) the front, the side opposite it and the sides beside it.
 */
enum class TexFace { Up, Down, Side, North, South, East, West, Front, Back, Beside };
constexpr int kTexFaces = 10;

/** Texture coordinates (s right, t down, 0..1) of a point of a face whose texture is turned rot quarters clockwise. */
inline void turnTexture(float &s, float &t, int rot) {
  for (int i = 0; i < (rot & 3); i++) {
    const float s0 = s;
    s = t, t = 1 - s0;
  }
}

/**
 * A parallelogram in the cell (0..1 on each axis, min corner at 0): corner o, edges u and v. The texture
 * rectangle (t0u, t0v)-(t1u, t1v) (0..1, top-left origin) runs along u and v from o.
 */
struct Quad {
  Vec3 o, u, v;
  Vec3 n; // outward normal (culling, lighting)
  float t0u = 0, t0v = 0, t1u = 1, t1v = 1;
  TexFace tex = TexFace::Side;
  std::uint8_t texRot = 0; // the texture turned this many quarters clockwise (pistons, logs lying down…)
  float shade = 1.0f;
  bool twoSided = false; // plants, rails: seen from both sides
  bool alike = false;    // …and from behind the picture is the right way round too, not mirrored: plants
  bool onSide = false;   // lies on the cell's side toward n: hidden by a full block there
};

struct Shape {
  std::vector<Quad> quads;
  bool full = false;  // a whole cube: hides the faces of blocks next to it
  bool clear = false; // …but one sees through it (glass, leaves, ice…): it only hides others of these
};

/** Blocks joined to their neighbours by arms (fences, panes, trip wire, chorus plants): their shape depends on the cells around. */
enum class Family { None, Fence, BrickFence, Pane, Wire, Chorus };
Family connectFamily(std::string_view name);

/** Whether a block is drawn as a whole cube (neighbouring fences join it, its neighbours hide faces). */
bool isFullCube(const schematic::BlockSpec &b);

/** What a block is to someone looking for the ground, or past it. */
enum class Fill : std::uint8_t {
  None = 0, // nothing to stand on, nothing to hide behind: air, plants, torches, buttons, rails, redstone dust…
  Full = 1, // a cube one cannot see through
  Part = 2, // the rest: slabs, fences, glass, leaves, water…
};
Fill fillOf(const schematic::BlockSpec &b);
/**
 * Whether a block that fillOf calls full really hides what is behind it: not one an add-on or a server made up (it may look
 * like anything: a chair, a sign, nothing at all), nor one on its way with a piston.
 */
bool hidesEntities(std::string_view fullName);

/** Where one stands on a block, in sixteenths: how high above its cell's floor, and on which parts of the cell. */
struct Standing {
  struct Part {
    std::uint8_t x0 = 0, z0 = 0, x1 = 16, z1 = 16;
  };
  std::uint8_t height = 0; // 0: one falls through it, or past it; fences, walls and closed gates 24
  std::uint8_t parts = 1;  // 2: a fence or pane, along x and along z
  Part part[2];
};
/** arms: the sides a fence or pane reaches out to (1 north, 2 east, 4 south, 8 west), used where its states do not tell. */
Standing standingOn(const schematic::BlockSpec &b, unsigned arms = 0);
/** Whether only the blocks around tell which sides a fence or pane reaches out to: game versions without states for it. */
bool armsFromNeighbours(const schematic::BlockSpec &b);

/** Whether the arms of a block of family f reach this neighbour, (dx, dz) from it (in the frame of its states). */
bool joins(Family f, const schematic::BlockSpec &neighbour, int dx, int dz);

/** Side (dx, dz: one of the four horizontal neighbours, in the block's own frame) -> whether an arm goes there. */
using ConnectFn = std::function<bool(int dx, int dz)>;

/** How redstone dust reaches out to a side: not, along the floor, or up the block there as well. */
enum class Reach : std::uint8_t { None, Side, Up };
/** To the north, east, south and west. */
using Reaches = std::array<Reach, 4>;
/** Whether only the blocks around tell how this redstone dust reaches out: game versions without states for it. */
bool reachesFromNeighbours(const schematic::BlockSpec &b);
/** Those of redstone dust, worked out as the game does. around(dx, dy, dz): the block that far away, or null. */
Reaches dustReaches(const std::function<const schematic::BlockSpec *(int dx, int dy, int dz)> &around);
Shape dustShape(const Reaches &reaches);

/** Kelp and the vines that grow in columns have a tip at one end: 1 up, -1 down (0: other blocks). */
int growsTo(const schematic::BlockSpec &b);
/** Such a plant's shape, with the next one that way: without a tip where it goes on. */
Shape grownShape(const schematic::BlockSpec &b, const schematic::BlockSpec *next);

/** Whether two of these side by side can be one double chest: not ender chests. */
bool isPairedChest(std::string_view name);
/** A chest whose other half is that way, in the frame of its states; a single one when that is not beside its front. */
Shape chestHalf(const schematic::BlockSpec &b, int dx, int dz);

/** The block's shape in its own (structure) frame. */
Shape blockShape(const schematic::BlockSpec &b, const ConnectFn &connects = {});

/**
 * A block of the world with all its states right: the game keeps a door's hinge in its upper half only, the rest of it in
 * the lower one. other: the states of its other half (null: not known).
 */
schematic::BlockSpec asSeen(const std::string &name, const schematic::StateMap &states, const schematic::StateMap *other);
/** Whether a block of this name can look otherwise than the projection's and still be right: see standsOtherwise. */
bool hasStances(std::string_view name);
/**
 * Whether a block as seen, the right one there, looks otherwise than the projection's: a door, trapdoor or fence gate opened or
 * turned, stairs and walls whose neighbours are not there yet, fences and panes whose states tell their arms (always).
 */
bool standsOtherwise(const schematic::BlockSpec &seen, const schematic::BlockSpec &want);
/** Its shape: the arms of fences and panes as its states tell. */
Shape seenShape(const schematic::BlockSpec &seen);

/** Whether q, on its cell's side, is pressed against a face of the neighbour there that covers all of it. */
bool hiddenBy(const Quad &q, const Shape &neighbour);

/** Mirrors (x then z, around the cell centre), then turns clockwise seen from above, like a placement. */
void transformShape(Shape &s, bool mirrorX, bool mirrorZ, int rot);

} // namespace lamium::render
