// Minimal NBT reader (uncompressed): little-endian for Bedrock .mcstructure files, big-endian for the Java
// edition's structure files.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace lamium::nbt {

enum class TagType : std::uint8_t {
  End = 0,
  Byte = 1,
  Short = 2,
  Int = 3,
  Long = 4,
  Float = 5,
  Double = 6,
  ByteArray = 7,
  String = 8,
  List = 9,
  Compound = 10,
  IntArray = 11,
  LongArray = 12,
};

struct Tag;
using TagPtr = std::unique_ptr<Tag>;

struct List {
  TagType elementType = TagType::End;
  std::vector<TagPtr> items; // empty when elementType is Int
  std::vector<std::int32_t> ints; // Int lists are stored flat (block indices can be millions long)

  [[nodiscard]] std::size_t size() const { return elementType == TagType::Int ? ints.size() : items.size(); }
};

struct Compound {
  std::map<std::string, TagPtr, std::less<>> entries;

  [[nodiscard]] const Tag *find(std::string_view name) const;
};

struct Tag {
  TagType type = TagType::End;
  std::variant<std::monostate, std::int8_t, std::int16_t, std::int32_t, std::int64_t, float, double,
               std::vector<std::int8_t>, std::string, List, Compound, std::vector<std::int32_t>,
               std::vector<std::int64_t>>
      value;

  [[nodiscard]] const Compound *asCompound() const { return std::get_if<Compound>(&value); }
  [[nodiscard]] const List *asList() const { return std::get_if<List>(&value); }
  [[nodiscard]] const std::string *asString() const { return std::get_if<std::string>(&value); }
  /** Any integer tag as int64, or fallback. */
  [[nodiscard]] std::int64_t asInt(std::int64_t fallback = 0) const;
};

class ParseError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

struct NamedRoot {
  std::string name;
  TagPtr tag;
};

enum class Endian { Little, Big };

/** Parses one named root tag. Throws ParseError on malformed input. */
NamedRoot parse(std::span<const std::uint8_t> data, Endian endian = Endian::Little);
/** The same, saying how many bytes the tag took (several tags one after another). */
NamedRoot parse(std::span<const std::uint8_t> data, Endian endian, std::size_t &used);

} // namespace lamium::nbt
