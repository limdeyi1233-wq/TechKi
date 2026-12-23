// 坏掉的文件：把测试用的结构文件随机改坏再读，只能报错，不能越界、不能死循环（测试是带 ASan 和 UBSan 编的）。
#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <random>
#include <string>
#include <vector>

#include <zlib.h>

#include "nbt/Nbt.h"
#include "render/Shapes.h"
#include "schematic/BlockEntities.h"
#include "schematic/BlockUpgrade.h"
#include "schematic/JavaStructure.h"
#include "schematic/Materials.h"
#include "schematic/McStructure.h"
#include "schematic/Neighbours.h"
#include "schematic/Placement.h"
#include "schematic/Verify.h"

namespace {

using namespace lamium;
using Bytes = std::vector<std::uint8_t>;

Bytes slurp(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  return Bytes(std::istreambuf_iterator<char>(in), {});
}

struct Damage {
  std::mt19937_64 rng;

  std::size_t below(std::size_t n) { return n ? std::size_t(rng() % n) : 0; }

  void operator()(Bytes &b) {
    for (std::size_t times = 1 + below(6); times > 0 && !b.empty(); times--) {
      const auto at = below(b.size());
      const auto pos = b.begin() + std::ptrdiff_t(at);
      switch (below(8)) {
      case 0: *pos ^= std::uint8_t(1u << below(8)); break;
      case 1: *pos = std::uint8_t(rng()); break;
      case 2: *pos = std::uint8_t(below(13)); break; // NBT 的类型
      case 3:
      case 4: { // 长度、尺寸里容易出事的数
        static constexpr std::int64_t kNumbers[] = {0, 1, -1, 127, 255, 256, 32767, 65535, 65536, 100000, INT_MAX, INT_MIN,
                                                    INT_MAX - 1, INT64_MAX, INT64_MIN};
        const auto v = kNumbers[below(std::size(kNumbers))];
        const std::size_t n = std::size_t(1) << below(4);
        std::uint8_t bytes[8];
        std::memcpy(bytes, &v, 8);
        if (below(2)) std::reverse(bytes, bytes + n);
        std::copy_n(bytes, std::min(n, b.size() - at), pos);
        break;
      }
      case 5: b.erase(pos, pos + std::ptrdiff_t(std::min(1 + below(16), b.size() - at))); break;
      case 6: {
        const Bytes piece(pos, pos + std::ptrdiff_t(std::min(1 + below(64), b.size() - at)));
        b.insert(b.begin() + std::ptrdiff_t(below(b.size())), piece.begin(), piece.end());
        break;
      }
      case 7:
        if (below(8) == 0) b.resize(at);
        break;
      }
    }
  }
};

template <class T> T get(const Bytes &b, std::size_t at) {
  T v{};
  std::memcpy(&v, b.data() + at, sizeof v);
  return v;
}
template <class T> void set(Bytes &b, std::size_t at, T v) { std::memcpy(b.data() + at, &v, sizeof v); }

std::uint32_t crcOf(const Bytes &b) { return std::uint32_t(crc32(0, b.data(), uInt(b.size()))); }

/** 解压（inflate）或压缩，都不带 zlib 的头。 */
Bytes unpack(const std::uint8_t *in, std::size_t n, std::size_t size) {
  Bytes out(size + 1);
  z_stream z{};
  inflateInit2(&z, -15);
  z.next_in = const_cast<Bytef *>(in), z.avail_in = uInt(n), z.next_out = out.data(), z.avail_out = uInt(out.size());
  inflate(&z, Z_FINISH);
  out.resize(z.total_out);
  inflateEnd(&z);
  return out;
}
Bytes pack(Bytes in) {
  Bytes out(in.size() + in.size() / 100 + 64);
  z_stream z{};
  deflateInit2(&z, 1, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
  z.next_in = in.data(), z.avail_in = uInt(in.size()), z.next_out = out.data(), z.avail_out = uInt(out.size());
  deflate(&z, Z_FINISH);
  out.resize(z.total_out);
  deflateEnd(&z);
  return out;
}

/** 改坏 .sgpk 每段里的内容，校验和照新内容算：不然第一步就被拦下了。 */
Bytes damageSgpk(const Bytes &in, Damage &damage) {
  const auto count = get<std::uint32_t>(in, 24);
  Bytes out(in.begin(), in.begin() + 64 + std::ptrdiff_t(count) * 40);
  const auto which = damage.below(count);
  for (std::size_t i = 0; i < count; i++) {
    const std::size_t e = 64 + i * 40;
    const auto raw = std::size_t(get<std::uint64_t>(in, e + 24));
    Bytes body;
    if (raw) body = unpack(in.data() + get<std::uint64_t>(in, e + 8), std::size_t(get<std::uint64_t>(in, e + 16)), raw);
    if (i == which) damage(body);
    const auto packed = body.empty() ? Bytes{} : pack(body);
    set<std::uint64_t>(out, e + 8, out.size());
    set<std::uint64_t>(out, e + 16, packed.size());
    set<std::uint64_t>(out, e + 24, body.size());
    set<std::uint32_t>(out, e + 32, crcOf(packed));
    out.insert(out.end(), packed.begin(), packed.end());
  }
  set<std::uint64_t>(out, 16, out.size());
  Bytes head(out.begin(), out.begin() + 60);
  std::fill_n(head.begin() + 48, 4, std::uint8_t(0));
  set<std::uint32_t>(out, 48, crcOf(head));
  return out;
}

/** 读出来的东西，照加载后的步骤走一遍。 */
void use(schematic::McStructure s, Damage &damage) {
  using namespace schematic;
  for (auto &b : s.palette) upgradeBedrockBlock(b);
  joinDoorHalves(s);
  fillStairCorners(s);
  splitByBlockEntity(s);
  for (std::size_t i = 0; i < s.palette.size() && i < 40; i++) {
    const auto &b = s.palette[i];
    Transform t;
    t.rot = int(damage.below(4)), t.mirrorX = damage.below(2), t.mirrorZ = damage.below(2);
    (void)heldItemFor(b);
    (void)itemFor(b);
    (void)wrongStates(b, transformStates(b.states, t));
    (void)render::blockShape(b);
  }
}

} // namespace

/** 第 part 份（一种格式）；坏文件读了 runs 次。返回出错的个数。 */
int testDamagedFiles(const std::string &dir, int part, int runs) {
  using namespace schematic;
  using Parse = McStructure (*)(std::span<const std::uint8_t>);
  struct Format {
    const char *name;
    std::vector<const char *> files;
    Parse parse;
  };
  static const Format kFormats[] = {
      {"mcstructure", {"test_house.mcstructure"}, parseMcStructure},
      {"litematic", {"java_test.litematic"}, parseLitematic},
      {"schem", {"java_test.schem", "java_old.schematic"}, parseSpongeSchematic},
      {"nbt", {"java_test.nbt", "java_old.nbt"}, parseJavaNbtStructure},
      {"sgpk", {"sgpk_bedrock_be.sgpk", "sgpk_java.sgpk", "sgpk_java_be.sgpk", "sgpk_sample.sgpk"}, parseSgpk},
      {"gzip", {"java_test.litematic", "java_test.schem", "java_test.nbt"}, nullptr},
  };
  if (std::size_t(part) >= std::size(kFormats)) return -1;
  const auto &format = kFormats[part];
  Damage damage{std::mt19937_64(std::uint64_t(20261 + part))};
  std::vector<Bytes> files;
  for (const auto *f : format.files) {
    files.push_back(slurp(dir + "/" + f));
    if (format.parse && format.parse != parseSgpk) files.back() = gunzipIfNeeded(std::move(files.back()));
  }
  int failed = 0, read = 0;
  double worst = 0;
  for (int i = 0; i < runs; i++) {
    Bytes b = files[damage.below(files.size())];
    if (format.parse == parseSgpk) b = damageSgpk(b, damage);
    else damage(b);
    const auto start = std::chrono::steady_clock::now();
    try {
      if (format.parse) use(format.parse(b), damage);
      else (void)gunzipIfNeeded(std::move(b));
      read++;
    } catch (const std::exception &) { // 认出来是坏的
    }
    worst = std::max(worst, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
  }
  std::printf("  damaged %s: %d of %d still read, slowest %.2f s\n", format.name, read, runs, worst);
  if (worst > 20) failed++, std::printf("FAIL damaged %s: too slow\n", format.name);
  if (part == 0) { // 尺寸相乘超出 64 位：不能绕回来变成一个小数
    for (const Size s : {Size{INT_MAX, INT_MAX, INT_MAX}, Size{1 << 21, 1 << 21, 1 << 22}, Size{INT_MAX, INT_MAX, 4}})
      if (s.volume() <= McStructure::kMaxVolume) failed++, std::printf("FAIL volume of %d x %d x %d\n", s.x, s.y, s.z);
    if (Size{3, 4, 5}.volume() != 60) failed++, std::printf("FAIL volume of 3 x 4 x 5\n");
  }
  return failed;
}
