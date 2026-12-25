// Reads the blocks in the world through the renderer's block source (IConstBlockSource::getBlock),
// on the render thread inside the frame hook, a limited number per frame.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "game/BlockSnapshot.h"
#include "game/BlockTag.h"
#include "game/CameraProbe.h"
#include "game/EdgeGuard.h"
#include "schematic/McStructure.h"
#include "schematic/Placement.h"

namespace lamium::game {

class ReadableMap;

/**
 * Positions to read, replacing the previous list (worker thread); `extra`: positions whose second layer (the
 * water of a waterlogged block) is read too.
 */
void setBlockQueries(std::vector<schematic::Vec3i> positions, std::vector<schematic::Vec3i> extra = {});

/**
 * Latest completed pass; null until the first one finishes. A cell whose chunk is not loaded (too far away) is in it as it
 * was seen last, and is left out if it never was.
 */
std::shared_ptr<const BlockSnapshot> blockSnapshot();

/** How many positions that pass left out for that reason. */
std::size_t cellsAway();

/**
 * More positions, farther from the player: read as well, but slower, so that a long list costs little a frame. Returns
 * the list's number.
 */
std::uint64_t setFarQueries(std::vector<schematic::Vec3i> positions);

struct FarBlocks {
  std::shared_ptr<const BlockSnapshot> blocks; // as blockSnapshot, of a list set before as long as `list` is not the last one's
  std::uint64_t list = 0;                      // the list the latest completed pass was over; 0: none yet
  bool operator==(const FarBlocks &) const = default;
};
FarBlocks farBlocks();

/** The second layer at the `extra` positions, from the same pass. */
std::shared_ptr<const BlockSnapshot> extraSnapshot();

/**
 * The positions within a few blocks of the camera, read again every few frames (a whole pass takes up to a
 * second): newer than blockSnapshot there. A new snapshot only when something in it changed.
 */
std::shared_ptr<const BlockSnapshot> nearSnapshot();

/** The lowest y of the world the player is in, and the one above its highest; null while not known. */
std::optional<std::pair<int, int>> worldHeight();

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

/** The ground around the feet, for the edge guard; read each frame. */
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
                      std::uintptr_t moduleLo, std::uintptr_t moduleHi, const CameraState &camera);

} // namespace lamium::game
