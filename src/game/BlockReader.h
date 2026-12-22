// Reads the blocks in the world through the renderer's block source (IConstBlockSource::getBlock),
// on the render thread inside the frame hook, a limited number per frame.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "game/BlockTag.h"
#include "schematic/McStructure.h"
#include "schematic/Placement.h"

namespace lamium::game {

class ReadableMap;

inline std::uint64_t packPos(int x, int y, int z) {
  return (std::uint64_t(std::uint32_t(x + (1 << 25)) & 0x3FFFFFF) << 38) |
         (std::uint64_t(std::uint32_t(y + 2048) & 0xFFF) << 26) | (std::uint64_t(std::uint32_t(z + (1 << 25)) & 0x3FFFFFF));
}

/** Results of one full pass over the requested positions. BlockInfo pointers stay valid for the session. */
using BlockSnapshot = std::unordered_map<std::uint64_t, const BlockInfo *>;

/**
 * Positions to read, replacing the previous list (worker thread); `extra`: positions whose second layer (the
 * water of a waterlogged block) is read too.
 */
void setBlockQueries(std::vector<schematic::Vec3i> positions, std::vector<schematic::Vec3i> extra = {});

/** Latest completed pass; null until the first one finishes. */
std::shared_ptr<const BlockSnapshot> blockSnapshot();

/** The second layer at the `extra` positions, from the same pass. */
std::shared_ptr<const BlockSnapshot> extraSnapshot();

/**
 * The positions within a few blocks of the camera, read again every few frames (a whole pass takes up to a
 * second): newer than blockSnapshot there. A new snapshot only when something in it changed.
 */
std::shared_ptr<const BlockSnapshot> nearSnapshot();

/** One-line status for the overlay. */
std::string blockReaderStatus();

/** Text for the debug dump. */
std::string blockReaderReport();

enum class PowerKind : std::uint8_t { Wire, Repeater, Comparator };

/** A redstone dust and its power (0..15); a repeater and its delay (1..4); a comparator (power: 1 subtracting). */
struct PowerCell {
  int x = 0, y = 0, z = 0;
  std::uint8_t power = 0;
  float top = 0;     // its top above the cell's bottom, where the number goes
  bool wire = false; // redstone dust
  PowerKind kind = PowerKind::Wire;
};

struct PowerSnapshot {
  int minX = 0, minY = 0, minZ = 0, sx = 0, sy = 0, sz = 0;
  std::vector<std::uint8_t> kinds; // per cell, index (y * sz + z) * sx + x: 0 empty, 1 full and opaque, 2 other
  std::vector<PowerCell> cells;
  [[nodiscard]] int kindAt(int x, int y, int z) const {
    x -= minX, y -= minY, z -= minZ;
    if (x < 0 || y < 0 || z < 0 || x >= sx || y >= sy || z >= sz) return -1;
    return kinds[(std::size_t(y) * std::size_t(sz) + std::size_t(z)) * std::size_t(sx) + std::size_t(x)];
  }
};

/** What the redstone display wants read around the player (radius across, height up and down); off stops it. */
void setPowerScan(bool on, int radius, int height);

/** Latest reading; null while off or before the first one. */
std::shared_ptr<const PowerSnapshot> powerSnapshot();

/** "" while fine, else why the light levels (info HUD) cannot be read (this game version). */
std::string lightProblem();

/**
 * The floor around the player, one height per column: the top of the highest solid block of the floor nearest the
 * player's height (followed from the player outwards, so it stays in a cave when the player is in one).
 */
struct SurfaceMap {
  static constexpr std::int16_t kUnknown = -32768;
  int minX = 0, minZ = 0, size = 0;
  std::vector<std::int16_t> top; // index z * size + x
  std::vector<std::uint8_t> full; // the same: whether that top block is a full, opaque one
  [[nodiscard]] int at(int x, int z) const {
    x -= minX, z -= minZ;
    if (x < 0 || z < 0 || x >= size || z >= size) return kUnknown;
    return top[std::size_t(z) * std::size_t(size) + std::size_t(x)];
  }
  [[nodiscard]] bool fullAt(int x, int z) const {
    x -= minX, z -= minZ;
    if (x < 0 || z < 0 || x >= size || z >= size) return false;
    const auto i = std::size_t(z) * std::size_t(size) + std::size_t(x);
    return i < full.size() && full[i];
  }
};

/** What the chunk borders want read: columns within radius of the player; off stops it. */
void setSurfaceScan(bool on, int radius);

/** Latest floor reading; null while off or before the first one. */
std::shared_ptr<const SurfaceMap> surfaceSnapshot();

/**
 * Edge guard: each frame, whether the player stands on the ground with a drop within `margin` blocks of the
 * sides of their body (0.6 wide). -1 unknown or not on the ground, 0 no drop near, 1 at an edge.
 */
void setEdgeScan(bool on, float margin);
int edgeState();

/** The ground around the feet for the edge guard, read each frame: the 7 × 7 block columns around them. */
struct SupportGrid {
  bool valid = false;
  int ox = 0, oz = 0, ly = 0; // the grid's first column, the layer the feet stand on
  std::uint8_t here[49]{};    // how high one stands on the block in that layer, in sixteenths (0: not at all)
  std::uint8_t under[49]{};   // the same for the block under it
  std::int64_t atMs = 0;      // steady clock, when read
  /** Whether the column holds someone with their feet at this height: a step down of 0.6 at most, as when sneaking. */
  [[nodiscard]] bool holds(int x, int z, double feet) const {
    const int i = x - ox, k = z - oz;
    if (i < 0 || k < 0 || i >= 7 || k >= 7) return true; // not known: nothing to stop for
    const auto up = here[i * 7 + k], down = under[i * 7 + k];
    return (up && feet - ly - up / 16.0 <= 0.61) || (down && feet - ly + 1 - down / 16.0 <= 0.61);
  }
};
SupportGrid supportGrid();

/** For the info HUD, read every frame: the block under the crosshair and the light at the feet. */
struct HudReads {
  bool valid = false;
  const BlockInfo *target = nullptr; // null: nothing within reach
  int tx = 0, ty = 0, tz = 0;
  bool lightOk = false;
  std::uint8_t blockLight = 0, skyLight = 0;
};
void setHudReads(bool on);
HudReads hudReads();

/** Render thread, from the frame hook: finds the block source once, then reads a batch of queries. */
void blockReaderFrame(const std::uint8_t *renderer, std::size_t rendererLen, const ReadableMap &map,
                      std::uintptr_t moduleLo, std::uintptr_t moduleHi, const float *cameraPos,
                      const float *cameraForward);

} // namespace lamium::game
