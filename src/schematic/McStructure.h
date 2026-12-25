// A Bedrock .mcstructure file: size, block palette and per-cell indices.
#pragma once

#include <array>
#include <optional>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace lamium::schematic {

/** Block state values: bytes and bools are stored as ints, like the file does. */
using StateValue = std::variant<std::int32_t, std::string>;
using StateMap = std::map<std::string, StateValue, std::less<>>;

struct BlockSpec {
  std::string name; // "minecraft:stone"
  StateMap states;
  std::int32_t version = 0;
  std::int8_t color = -1; // beds and banners: dye colour from the block entity (0..15, Java order), -1 = none
  // Directions only the block entity has, -1 = none. Shulker boxes: the face they open to, as facing_direction (0 down
  // … 5 east). Heads on the floor: where they look, in sixteenths of a turn clockwise from north.
  std::int8_t turn = -1;
  // From the block entity, "": empty. Flower pots: the plant in it ("minecraft:poppy"); item frames: the item, with the
  // number of its kind (ItemKinds.h), and how far it is turned there, in eighths clockwise.
  std::string inside = {};
  std::int8_t spin = 0;

  [[nodiscard]] bool isAir() const { return name == "minecraft:air"; }
  [[nodiscard]] bool isVoid() const { return name == "minecraft:structure_void"; }
};

struct Size {
  int x = 0, y = 0, z = 0;
  /** The cells in it; the greatest number there is when they are more (a damaged file's size). */
  [[nodiscard]] std::int64_t volume() const {
    std::int64_t v = 0;
    return __builtin_mul_overflow(std::int64_t(x) * y, std::int64_t(z), &v) ? INT64_MAX : v;
  }
};

/** One slot of a container, as the structure has it. */
struct ItemSlot {
  int slot = 0;
  std::string id;   // Bedrock item id ("minecraft:redstone")
  int count = 0;
  std::string name; // renamed in an anvil: the name, else empty
};

/** What a block entity holds that the projection uses (see schematic/BlockEntities.h). */
struct BlockExtra {
  std::vector<std::pair<std::string, std::int64_t>> items; // container contents (and boxes' contents), item ids
  std::string text;                                        // sign text: lines joined by '\n', back side after "--"
  int color = -1;                                          // beds and banners: 0..15 in Java dye order
  int head = -1;                                           // heads: SkullType, 0 skeleton … 6 piglin
  int note = -1;                                           // note blocks: 0..24
  std::int8_t facing = -1;                                 // shulker boxes: the face they open to, 0 down … 5 east
  std::optional<float> yaw;                                // heads on the floor: degrees, 0 looks north, 90 east
  std::vector<ItemSlot> slots;                             // the container's own slots, in file order
  std::string plant;                                       // flower pots: the block that stands in it
  std::string framed;                                      // item frames: the item in it…
  std::int8_t spin = 0;                                    // …and how far it is turned, in eighths clockwise
  std::string loot;                                        // a container nobody has opened yet: the loot table it is filled from
  /**
   * The block entity as the game loads it: the entries of a Bedrock NBT compound (little-endian, no End), without
   * what depends on where and how it is placed: x, y, z, a double chest's other half, and facing and yaw above.
   * Null when there is none.
   */
  std::shared_ptr<const std::string> nbt;
  std::int8_t pairDx = 0, pairDz = 0; // double chest: where the other half is, in the structure's own frame
  bool pairLead = false;              // and this half's 27 slots are the first ones when it is open

  [[nodiscard]] bool empty() const {
    return items.empty() && text.empty() && color < 0 && slots.empty() && note < 0 && facing < 0 && !yaw && !nbt;
  }
};

/** An entity saved with the structure (mob, minecart, armour stand…): shown on the projection, never placed. */
struct EntityInfo {
  std::string id;             // "minecraft:allay", as the file has it (Java files keep Java ids)
  double x = 0, y = 0, z = 0; // feet, in the structure's own frame (0..size on each axis)
  float yaw = 0;              // degrees, 0 = facing +z (south), 90 = -x (west)
  std::string customName;     // name tag
  std::string carries;        // the item of a dropped item / item frame, the block of a falling block
};

class McStructure {
public:
  static constexpr std::int32_t kVoid = -1;
  /** Refuse anything larger than this many cells (about 256 MB of indices). */
  static constexpr std::int64_t kMaxVolume = 64'000'000;

  Size size;
  std::vector<BlockSpec> palette;
  std::vector<std::int32_t> blocks;      // primary layer, kVoid = keep whatever is there
  std::vector<std::int32_t> waterLayer;  // second layer (waterlogging), may be empty
  std::int32_t formatVersion = 0;
  std::string javaFormat;               // "Litematica" etc. when converted from a Java edition file, else empty
  std::vector<std::string> javaUnknown; // Java blocks with no Bedrock equivalent: left out (kept as void)
  int javaInexact = 0;                  // Java states whose properties did not all match: closest state taken
  std::map<std::size_t, BlockExtra> blockExtras; // by cell index; block entities with something to show or paste
  std::vector<EntityInfo> entities;
  // Where its lowest corner was in the world when it was saved (.mcstructure's structure_world_origin), if known.
  std::optional<std::array<int, 3>> worldOrigin;

  [[nodiscard]] std::size_t index(int x, int y, int z) const {
    return (std::size_t(x) * size.y + y) * size.z + z;
  }
  /** The cell at an index: {x, y, z}. */
  [[nodiscard]] std::array<int, 3> position(std::size_t cell) const {
    const std::size_t yz = std::size_t(size.y) * size.z;
    return {int(cell / yz), int(cell / std::size_t(size.z) % std::size_t(size.y)), int(cell % size.z)};
  }
  /** Palette index at a cell, or kVoid; air and structure_void palette entries come back as-is. */
  [[nodiscard]] std::int32_t at(int x, int y, int z) const { return blocks[index(x, y, z)]; }
  /** Palette index in the second layer (the water of a waterlogged block), or kVoid. */
  [[nodiscard]] std::int32_t extraAt(int x, int y, int z) const {
    return waterLayer.empty() ? kVoid : waterLayer[index(x, y, z)];
  }
  /** True when the cell expects a real block (not void, air or structure_void). */
  [[nodiscard]] bool expectsBlock(int x, int y, int z) const;
  /** Cells that expect a block. */
  [[nodiscard]] std::int64_t blockCount() const;
};

class LoadError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

McStructure parseMcStructure(std::span<const std::uint8_t> data);
McStructure loadMcStructure(const std::filesystem::path &path);

/** A part of the world to save as a .mcstructure, as the game's own structure block writes it. */
struct StructureOut {
  static constexpr std::uint16_t kNone = 0xFFFF; // a cell's void (written as -1); also the palette's size limit
  Size size;
  std::int32_t origin[3] = {0, 0, 0}; // its lowest corner in the world
  // The palette's compounds (name, states, version) as entries without the closing End, the game's own bytes.
  std::vector<std::string> palette;
  std::vector<std::uint16_t> blocks; // per cell, index (x * sy + y) * sz + z; two bytes a cell
  std::vector<std::uint16_t> water;  // the second layer, kNone where none; empty: none at all
  std::vector<std::pair<std::int64_t, std::string>> blockEntities; // cell, its compound's entries (no End)
};

/** Writes the .mcstructure (little-endian NBT, root compound named "") as it goes, never all in memory. */
bool writeMcStructure(const StructureOut &s, std::ostream &out);
/** The .mcstructure file's bytes. */
std::string writeMcStructure(const StructureOut &s);

} // namespace lamium::schematic
