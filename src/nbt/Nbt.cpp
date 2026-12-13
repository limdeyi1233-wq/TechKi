#include "nbt/Nbt.h"

#include <algorithm>
#include <cstring>

namespace lamium::nbt {

const Tag *Compound::find(std::string_view name) const {
  auto it = entries.find(name);
  return it == entries.end() ? nullptr : it->second.get();
}

std::int64_t Tag::asInt(std::int64_t fallback) const {
  switch (type) {
  case TagType::Byte:
    return std::get<std::int8_t>(value);
  case TagType::Short:
    return std::get<std::int16_t>(value);
  case TagType::Int:
    return std::get<std::int32_t>(value);
  case TagType::Long:
    return std::get<std::int64_t>(value);
  default:
    return fallback;
  }
}

namespace {

constexpr int kMaxDepth = 512;

class Reader {
public:
  Reader(std::span<const std::uint8_t> data, Endian endian) : mData(data), mBig(endian == Endian::Big) {}

  template <typename T> T read() {
    need(sizeof(T));
    T v;
    std::memcpy(&v, mData.data() + mPos, sizeof(T)); // Android/x86 hosts are little-endian.
    if (mBig) swap(&v, 1);
    mPos += sizeof(T);
    return v;
  }

  /** Reverses the bytes of each of n values when the file is big-endian (Java edition). */
  template <typename T> static void swap(T *v, std::size_t n) {
    auto *b = reinterpret_cast<std::uint8_t *>(v);
    for (std::size_t i = 0; i < n; i++) std::reverse(b + i * sizeof(T), b + (i + 1) * sizeof(T));
  }

  std::string readString() {
    auto len = read<std::uint16_t>();
    need(len);
    std::string s(reinterpret_cast<const char *>(mData.data() + mPos), len);
    mPos += len;
    return s;
  }

  std::int32_t readLength() {
    auto n = read<std::int32_t>();
    if (n < 0) throw ParseError("negative length");
    return n;
  }

  TagPtr readPayload(TagType type, int depth) {
    if (depth > kMaxDepth) throw ParseError("nesting too deep");
    auto tag = std::make_unique<Tag>();
    tag->type = type;
    switch (type) {
    case TagType::Byte:
      tag->value = read<std::int8_t>();
      break;
    case TagType::Short:
      tag->value = read<std::int16_t>();
      break;
    case TagType::Int:
      tag->value = read<std::int32_t>();
      break;
    case TagType::Long:
      tag->value = read<std::int64_t>();
      break;
    case TagType::Float:
      tag->value = read<float>();
      break;
    case TagType::Double:
      tag->value = read<double>();
      break;
    case TagType::ByteArray: {
      auto n = readLength();
      need(static_cast<std::size_t>(n));
      std::vector<std::int8_t> v(static_cast<std::size_t>(n));
      std::memcpy(v.data(), mData.data() + mPos, v.size());
      mPos += v.size();
      tag->value = std::move(v);
      break;
    }
    case TagType::String:
      tag->value = readString();
      break;
    case TagType::List: {
      List list;
      list.elementType = static_cast<TagType>(read<std::uint8_t>());
      auto n = readLength();
      if (list.elementType == TagType::End && n > 0) throw ParseError("list of End");
      // Each element takes at least one byte except empty compounds/lists; cap by remaining size.
      if (static_cast<std::size_t>(n) > remaining() + 1) throw ParseError("list too long");
      if (list.elementType == TagType::Int) {
        need(static_cast<std::size_t>(n) * 4);
        list.ints.resize(static_cast<std::size_t>(n));
        std::memcpy(list.ints.data(), mData.data() + mPos, list.ints.size() * 4);
        if (mBig) swap(list.ints.data(), list.ints.size());
        mPos += list.ints.size() * 4;
      } else {
        list.items.reserve(static_cast<std::size_t>(n));
        for (std::int32_t i = 0; i < n; i++) list.items.push_back(readPayload(list.elementType, depth + 1));
      }
      tag->value = std::move(list);
      break;
    }
    case TagType::Compound: {
      Compound c;
      for (;;) {
        auto childType = static_cast<TagType>(read<std::uint8_t>());
        if (childType == TagType::End) break;
        auto name = readString();
        c.entries[std::move(name)] = readPayload(childType, depth + 1);
      }
      tag->value = std::move(c);
      break;
    }
    case TagType::IntArray: {
      auto n = readLength();
      need(static_cast<std::size_t>(n) * 4);
      std::vector<std::int32_t> v(static_cast<std::size_t>(n));
      std::memcpy(v.data(), mData.data() + mPos, v.size() * 4);
      if (mBig) swap(v.data(), v.size());
      mPos += v.size() * 4;
      tag->value = std::move(v);
      break;
    }
    case TagType::LongArray: {
      auto n = readLength();
      need(static_cast<std::size_t>(n) * 8);
      std::vector<std::int64_t> v(static_cast<std::size_t>(n));
      std::memcpy(v.data(), mData.data() + mPos, v.size() * 8);
      if (mBig) swap(v.data(), v.size());
      mPos += v.size() * 8;
      tag->value = std::move(v);
      break;
    }
    default:
      throw ParseError("unknown tag type " + std::to_string(static_cast<int>(type)));
    }
    return tag;
  }

private:
  std::span<const std::uint8_t> mData;
  bool mBig = false;
  std::size_t mPos = 0;

  [[nodiscard]] std::size_t remaining() const { return mData.size() - mPos; }
  void need(std::size_t n) const {
    if (n > remaining()) throw ParseError("unexpected end of data");
  }
};

} // namespace

NamedRoot parse(std::span<const std::uint8_t> data, Endian endian) {
  Reader r(data, endian);
  auto type = static_cast<TagType>(r.read<std::uint8_t>());
  if (type != TagType::Compound) throw ParseError("root is not a compound");
  NamedRoot root;
  root.name = r.readString();
  root.tag = r.readPayload(type, 0);
  return root;
}

void Writer::header(TagType type, std::string_view name) {
  if (!mOpen.empty() && mOpen.back().list) {
    mOpen.back().count++;
    return;
  }
  put(static_cast<std::uint8_t>(type));
  putString(name);
}

void Writer::putString(std::string_view s) {
  const auto n = static_cast<std::uint16_t>(std::min<std::size_t>(s.size(), 0xFFFF));
  put(n);
  mOut.append(s.data(), n);
}

void Writer::byteTag(std::string_view name, std::int8_t v) {
  header(TagType::Byte, name);
  put(v);
}

void Writer::shortTag(std::string_view name, std::int16_t v) {
  header(TagType::Short, name);
  put(v);
}

void Writer::intTag(std::string_view name, std::int32_t v) {
  header(TagType::Int, name);
  put(v);
}

void Writer::stringTag(std::string_view name, std::string_view v) {
  header(TagType::String, name);
  putString(v);
}

void Writer::tag(std::string_view name, const Tag &t) {
  header(t.type, name);
  payload(t);
}

void Writer::payload(const Tag &t) {
  switch (t.type) {
  case TagType::Byte: put(std::get<std::int8_t>(t.value)); break;
  case TagType::Short: put(std::get<std::int16_t>(t.value)); break;
  case TagType::Int: put(std::get<std::int32_t>(t.value)); break;
  case TagType::Long: put(std::get<std::int64_t>(t.value)); break;
  case TagType::Float: put(std::get<float>(t.value)); break;
  case TagType::Double: put(std::get<double>(t.value)); break;
  case TagType::ByteArray: {
    const auto &v = std::get<std::vector<std::int8_t>>(t.value);
    put(static_cast<std::int32_t>(v.size()));
    mOut.append(reinterpret_cast<const char *>(v.data()), v.size());
    break;
  }
  case TagType::String: putString(std::get<std::string>(t.value)); break;
  case TagType::List: {
    const auto &l = std::get<List>(t.value);
    put(static_cast<std::uint8_t>(l.elementType));
    put(static_cast<std::int32_t>(l.size()));
    if (l.elementType == TagType::Int)
      for (const auto v : l.ints) put(v);
    else
      for (const auto &item : l.items) payload(*item);
    break;
  }
  case TagType::Compound:
    for (const auto &[name, child] : std::get<Compound>(t.value).entries) {
      put(static_cast<std::uint8_t>(child->type));
      putString(name);
      payload(*child);
    }
    put(static_cast<std::uint8_t>(TagType::End));
    break;
  case TagType::IntArray: {
    const auto &v = std::get<std::vector<std::int32_t>>(t.value);
    put(static_cast<std::int32_t>(v.size()));
    for (const auto x : v) put(x);
    break;
  }
  case TagType::LongArray: {
    const auto &v = std::get<std::vector<std::int64_t>>(t.value);
    put(static_cast<std::int32_t>(v.size()));
    for (const auto x : v) put(x);
    break;
  }
  default: break;
  }
}

void Writer::beginCompound(std::string_view name) {
  header(TagType::Compound, name);
  mOpen.push_back({});
}

void Writer::endCompound() {
  if (mOpen.empty() || mOpen.back().list) return;
  mOpen.pop_back();
  put(static_cast<std::uint8_t>(TagType::End));
}

void Writer::beginList(std::string_view name, TagType element) {
  header(TagType::List, name);
  put(static_cast<std::uint8_t>(element));
  mOpen.push_back({true, mOut.size(), 0});
  put(std::int32_t(0));
}

void Writer::endList() {
  if (mOpen.empty() || !mOpen.back().list) return;
  const auto n = mOpen.back().count;
  char b[sizeof n];
  std::memcpy(b, &n, sizeof n);
  if (mBig) std::reverse(b, b + sizeof n);
  std::memcpy(mOut.data() + mOpen.back().countAt, b, sizeof n);
  mOpen.pop_back();
}

std::string Writer::finish() {
  while (!mOpen.empty()) {
    if (mOpen.back().list) endList();
    else endCompound();
  }
  put(static_cast<std::uint8_t>(TagType::End));
  return std::move(mOut);
}

} // namespace lamium::nbt
