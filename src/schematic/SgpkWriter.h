// Writes StructGenPack (.sgpk) files. Format: https://github.com/Cascatelle/StructGenPack (docs/format.md, MIT),
// written here from that description and its reference writer; nothing is linked from it.
#pragma once

#include "schematic/McStructure.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace lamium::schematic {

/**
 * Writes one structure into a .sgpk from pieces that come in any order: the box is saved a piece at a time, and a
 * piece holds every 16³ chunk of the box it touches (pieces split the box on the world's chunk lines). Block
 * records go into packs, each deflated into a scratch file once done, so only the piece being added is in memory;
 * finish puts the file together, the packs in the order readers walk the chunks (y, then z, then x).
 */
class SgpkWriter {
public:
  /** origin: the box's lowest corner in the world. */
  SgpkWriter(std::filesystem::path scratch, std::string name, std::array<int, 3> origin, Size size);
  ~SgpkWriter();
  SgpkWriter(const SgpkWriter &) = delete;
  SgpkWriter &operator=(const SgpkWriter &) = delete;

  /** Adds a piece; its palette is the game's own entries (name, states, version), as StructureOut keeps them. */
  bool add(const StructureOut &piece);
  /** Writes the file once every piece is in; the scratch file goes away. */
  bool finish(const std::filesystem::path &path);
  [[nodiscard]] const std::string &error() const { return mError; }
  [[nodiscard]] std::uint64_t fileSize() const { return mFileSize; }
  [[nodiscard]] std::size_t paletteSize() const { return mEntries.size(); }

private:
  struct Pack {
    std::array<int, 3> first{}; // chunk (y, z, x) of its first record: the order packs go in
    std::uint64_t offset = 0, stored = 0, raw = 0; // where in the scratch file
    std::uint32_t crc = 0;
  };
  bool fail(std::string why);
  bool seal();
  /** Puts a block record into the open pack (one is begun for chunk `at` when none is). */
  void emit(const std::vector<std::uint8_t> &record, std::array<int, 3> at, std::size_t chunk);

  std::filesystem::path mScratchPath;
  std::ofstream mScratch;
  std::uint64_t mScratchSize = 0;
  std::string mName;
  std::array<int, 3> mOrigin{};
  Size mSize;
  std::array<int, 3> mChunk0{}, mChunks{}; // the chunk grid: lowest chunk, count on each axis
  std::vector<std::uint8_t> mPack;          // the pack being filled
  std::array<int, 3> mPackFirst{};
  std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> mSeen; // record hash -> where in mPack
  std::vector<Pack> mPacks;
  std::vector<std::array<std::uint32_t, 2>> mRefs; // per chunk (y, z, x order): pack made, offset
  std::size_t mChunksDone = 0;
  std::unordered_map<std::string, std::uint32_t> mIds; // palette entry bytes -> id
  std::vector<std::string> mEntries;                   // by id; 0 is air, the default
  std::uint64_t mNonDefault = 0;
  std::vector<std::uint8_t> mLiquid, mEntities;
  std::uint32_t mLiquidCount = 0, mEntityCount = 0;
  std::string mError;
  std::uint64_t mFileSize = 0;
};

} // namespace lamium::schematic
