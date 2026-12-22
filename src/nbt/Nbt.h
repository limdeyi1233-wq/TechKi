// Minimal NBT reader (uncompressed): little-endian for Bedrock .mcstructure files, big-endian for the Java
// edition's structure files.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <span>
#include <string_view>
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

/**
 * Writes little-endian NBT, the way Bedrock keeps it: the entries of one compound (what the game's
 * CompoundTag::load reads), finished by End. Entries go into the innermost open compound; inside an open list,
 * values have no name (the name given is ignored) and the list's length is filled in by endList. Big-endian (Java's
 * NBT) when asked.
 */
class Writer {
public:
  explicit Writer(Endian endian = Endian::Little) : mBig(endian == Endian::Big) {}
  void byteTag(std::string_view name, std::int8_t v);
  void shortTag(std::string_view name, std::int16_t v);
  void intTag(std::string_view name, std::int32_t v);
  void floatTag(std::string_view name, float v);
  void stringTag(std::string_view name, std::string_view v);
  /** Any tag, copied as it is. */
  void tag(std::string_view name, const Tag &t);
  /** Entries written by another Writer (its bytes before finish), added to the open compound. */
  void raw(std::string_view entries) { mOut.append(entries); }
  void beginCompound(std::string_view name);
  void endCompound();
  void beginList(std::string_view name, TagType element);
  void endList();
  /** Bytes so far: the open compound's entries, without End. */
  [[nodiscard]] const std::string &bytes() const { return mOut; }
  /** The finished payload: closes what is open and adds the outer compound's End. */
  std::string finish();

private:
  struct Open {
    bool list = false;
    std::size_t countAt = 0; // lists: where the length goes
    std::int32_t count = 0;
  };
  std::string mOut;
  std::vector<Open> mOpen;
  bool mBig = false;

  void header(TagType type, std::string_view name);
  void payload(const Tag &t);
  template <typename T> void put(T v) {
    char b[sizeof v];
    std::memcpy(b, &v, sizeof v);
    if (mBig) std::reverse(b, b + sizeof v);
    mOut.append(b, sizeof v);
  }
  void putString(std::string_view s);
};

} // namespace lamium::nbt
