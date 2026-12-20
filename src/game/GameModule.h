// Finds libminecraftpe.so in memory and its classes' virtual tables through RTTI,
// so nothing depends on fixed addresses of one game build.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lamium::game {

struct Segment {
  std::uintptr_t start = 0;
  std::size_t size = 0;
  bool exec = false;
  bool write = false;
};

class GameModule {
public:
  /** Locates the loaded game library; nullopt if it is not loaded. */
  static std::optional<GameModule> find(std::string_view libName = "libminecraftpe.so");

  [[nodiscard]] std::uintptr_t base() const { return mBase; }
  [[nodiscard]] const std::vector<Segment> &segments() const { return mSegments; }

  /**
   * Primary virtual table of a class, found from its RTTI name ("LevelRendererPlayer").
   * Returns the address of the first function slot, or 0.
   */
  [[nodiscard]] std::uintptr_t findVtable(std::string_view className) const;

  /**
   * Every table that looks like a primary virtual table of the class (first function slots). Builds without RTTI
   * names (1.26.71) give the one listed in KnownVtables.h.
   */
  [[nodiscard]] std::vector<std::uintptr_t> findVtables(std::string_view className) const;
  [[nodiscard]] std::vector<std::uintptr_t> findVtablesByRtti(std::string_view className) const;

  [[nodiscard]] bool contains(std::uintptr_t addr) const;
  [[nodiscard]] bool isCode(std::uintptr_t addr) const;

private:
  std::uintptr_t mBase = 0;
  std::vector<Segment> mSegments;

  [[nodiscard]] std::vector<std::uintptr_t> findStrings(std::string_view bytes) const;
  [[nodiscard]] std::vector<std::uintptr_t> findPointers(std::uintptr_t value) const;
};

} // namespace lamium::game
