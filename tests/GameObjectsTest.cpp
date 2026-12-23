// 照着游戏里的样子搭的假方块、假物品：换了世界，同一个地址上换成了别的，认不认得出来。还有从打开的文件看在哪个世界。
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <variant>
#include <vector>

#include <sys/mman.h>

#include "OpenWorld.h"
#include "game/GameNames.h"
#include "game/Memory.h"

// 类名要和游戏的一样（RTTI 名字按它认）；这几个和 Tests.cpp 里的是同一个写法。
struct CompoundTag { virtual ~CompoundTag() = default; };
struct StringTag { virtual ~StringTag() = default; };
struct IntTag { virtual ~IntTag() = default; };

struct Compound { // libc++ 的 std::map：第一个节点、根（结尾节点的 left）、个数
  CompoundTag tag;
  void *begin = nullptr, *root = nullptr;
  std::uint64_t size = 0;
};
struct Text {
  StringTag tag;
  std::array<std::uint8_t, 24> text{};
};
struct Number {
  IntTag tag;
  std::int32_t value = 0;
};
struct Block {
  virtual ~Block() = default;
  std::array<std::uint64_t, 5> other{};
  Compound tag;
  std::uint64_t hash = 0, ids = 0;
};
struct Item {
  virtual ~Item() = default;
  std::array<std::uint64_t, 3> other{};
  std::array<std::uint8_t, 24> name{};
  std::array<std::uint64_t, 128> rest{}; // 找名字时看前 0x400 字节
};

namespace {

using namespace lamium;

int gFailed = 0;
#define CHECK(...)                                                                                                     \
  do {                                                                                                                 \
    if (!(__VA_ARGS__)) gFailed++, std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__);                  \
  } while (0)

std::uint64_t fnv1a(const std::string &s) {
  std::uint64_t h = 0xcbf29ce484222325ull;
  for (const char c : s) h = (h ^ std::uint8_t(c)) * 0x100000001b3ull;
  return h;
}

std::deque<std::string> gLong; // 长字符串的内容

std::array<std::uint8_t, 24> cxxString(const std::string &s) {
  std::array<std::uint8_t, 24> out{};
  if (s.size() < 23) {
    out[0] = std::uint8_t(s.size() << 1);
    std::memcpy(out.data() + 1, s.data(), s.size());
    return out;
  }
  const auto &kept = gLong.emplace_back(s);
  const std::uint64_t cap = 257, size = kept.size();
  const char *data = kept.c_str();
  std::memcpy(out.data(), &cap, 8);
  std::memcpy(out.data() + 8, &size, 8);
  std::memcpy(out.data() + 16, &data, 8);
  return out;
}

struct Node {
  Node *left = nullptr, *right = nullptr, *parent = nullptr;
  std::uint64_t black = 1;
  std::array<std::uint8_t, 24> key{};
  alignas(8) std::array<std::uint8_t, 48> value{}; // 一个 Tag
};
static_assert(offsetof(Node, value) == 56);

struct World { // 一个世界的方块：退出就全没了
  std::deque<Node> nodes;

  template <class T> T &entry(Compound &in, const std::string &key) {
    auto &n = nodes.emplace_back();
    n.key = cxxString(key);
    n.right = static_cast<Node *>(in.root); // 一条链也是树
    in.root = in.begin = &n;
    in.size++;
    static_assert(sizeof(T) <= sizeof(n.value));
    return *new (n.value.data()) T;
  }
  void build(Block &b, const std::string &name, const std::map<std::string, std::variant<int, std::string>> &states) {
    b.tag.begin = b.tag.root = nullptr, b.tag.size = 0;
    entry<Text>(b.tag, "name").text = cxxString(name);
    auto &st = entry<Compound>(b.tag, "states");
    std::string all = name;
    for (const auto &[key, value] : states) {
      if (const auto *i = std::get_if<int>(&value)) entry<Number>(st, key).value = *i, all += key + std::to_string(*i);
      else entry<Text>(st, key).text = cxxString(std::get<std::string>(value)), all += key + std::get<std::string>(value);
    }
    b.hash = std::hash<std::string>{}(all);
  }
};

void testBlocks() {
  game::ReadableMap map;
  auto blocks = std::make_unique<std::array<Block, 3>>();
  auto first = std::make_unique<World>();
  first->build((*blocks)[0], "minecraft:stone", {});
  first->build((*blocks)[1], "minecraft:oak_stairs", {{"weirdo_direction", 2}, {"upside_down_bit", 0}});
  first->build((*blocks)[2], "minecraft:waxed_oxidized_cut_copper_stairs", {{"minecraft:corner", std::string("outer_left")}});
  auto next = std::make_unique<World>(); // 现在就分配好，内存表里才有
  auto item = std::make_unique<Item>();
  item->name = cxxString("minecraft:stone");
  gLong.emplace_back(300, 'x');
  map.load();
  const auto at = [&](int i) { return reinterpret_cast<std::uintptr_t>(&(*blocks)[std::size_t(i)]); };

  game::BlockCache cache;
  const auto *stone = cache.get(map, at(0));
  const auto *stairs = cache.get(map, at(1));
  CHECK(stone && stone->name == "minecraft:stone" && stone->states.empty());
  CHECK(stairs && stairs->name == "minecraft:oak_stairs" && stairs->states.size() == 2 &&
        std::get<std::int32_t>(stairs->states.at("weirdo_direction")) == 2);
  const auto *copper = cache.get(map, at(2));
  CHECK(copper && copper->name == "minecraft:waxed_oxidized_cut_copper_stairs" &&
        std::get<std::string>(copper->states.at("minecraft:corner")) == "outer_left");
  CHECK(cache.get(map, at(0)) == stone && cache.kinds() == 3);
  CHECK(cache.get(map, 0) == nullptr);

  // 换了世界：同样的地址，方块换了位置，方向也变了
  next->build((*blocks)[1], "minecraft:stone", {});
  next->build((*blocks)[0], "minecraft:oak_stairs", {{"weirdo_direction", 3}, {"upside_down_bit", 0}});
  map.load();
  CHECK(cache.get(map, at(1)) == stone); // 同样的方块还是同一份：按指针记着的东西照样对
  const auto *turned = cache.get(map, at(0));
  CHECK(turned && turned != stairs && std::get<std::int32_t>(turned->states.at("weirdo_direction")) == 3);
  CHECK(cache.kinds() == 4 && stairs->name == "minecraft:oak_stairs"); // 旧的那份还能用
  // 节点碰巧也在老地方，只有哈希不一样
  (*blocks)[0].hash++;
  reinterpret_cast<Number *>(next->nodes.back().value.data())->value = 1;
  CHECK(cache.get(map, at(0)) != turned);

  game::ItemNames names;
  const auto i = reinterpret_cast<std::uintptr_t>(item.get());
  CHECK(names.get(map, i) == "minecraft:stone" && names.get(map, i) == "minecraft:stone" && names.get(map, 0).empty());
  item->name = cxxString("minecraft:dirt");
  CHECK(names.get(map, i) == "minecraft:dirt");
  item->name = cxxString("addon:thing");
  CHECK(names.get(map, i) == "addon:thing");
  item->name = cxxString("Not a name");
  CHECK(names.get(map, i).empty());
  item->name = cxxString("minecraft:torch"); // 上次没读出来：不记着
  CHECK(names.get(map, i) == "minecraft:torch");
  item->name = cxxString("Not a name");
  item->name = cxxString("item.addon:my-Thing"); // 附加包的物品：前面是显示名字用的键，名字在后面，带着哈希
  item->rest[3] = fnv1a("addon:my-Thing");
  const auto name = cxxString("addon:my-Thing");
  std::memcpy(&item->rest[4], name.data(), name.size());
  CHECK(names.get(map, i) == "addon:my-Thing" && names.get(map, i) == "addon:my-Thing");
  std::memset(&item->rest, 0, sizeof(item->rest)); // 换了世界，这里成了别的物品
  item->name = cxxString("minecraft:torch");
  CHECK(names.get(map, i) == "minecraft:torch");
}

/** 内存表比这个世界旧，有的东西放在后来才有的内存里：读不全就当没读到，等新的表，不能拿半个方块、旁边的方块当成它。 */
void testOldMap() {
  constexpr std::size_t kPage = 0x10000;
  auto blocks = std::make_unique<std::array<Block, 3>>();
  auto world = std::make_unique<World>();
  world->build((*blocks)[0], "minecraft:furnace", {{"minecraft:cardinal_direction", std::string("south")}});
  world->build((*blocks)[1], "minecraft:oak_stairs", {{"upside_down_bit", 1}, {"weirdo_direction", 2}});
  world->build((*blocks)[2], "minecraft:stone", {});
  auto item = std::make_unique<Item>();
  const auto group = cxxString("minecraft:itemGroup.name.planks"); // 物品里排在名字后面的
  std::memcpy(&item->rest[8], group.data(), group.size());
  const auto find = [&](std::size_t from, const char *key) {
    for (auto i = from; i < world->nodes.size(); i++)
      if (const auto k = cxxString(key); world->nodes[i].key == k) return &world->nodes[i];
    return static_cast<Node *>(nullptr);
  };
  game::ReadableMap old;
  old.load();
  const auto from = ::mmap(nullptr, 4 * kPage, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  CHECK(from != MAP_FAILED);
  if (from == MAP_FAILED) return;
  auto *late = reinterpret_cast<Node *>(static_cast<std::uint8_t *>(from) + kPage);
  CHECK(!old.readable(reinterpret_cast<std::uintptr_t>(late), 8));
  const auto at = [&](int i) { return reinterpret_cast<std::uintptr_t>(&(*blocks)[std::size_t(i)]); };
  // 第一个方块的名字、第二个方块的一个状态搬过去
  auto *name = find(0, "name"), *turn = find(0, "weirdo_direction");
  CHECK(name && turn);
  if (!name || !turn) return;
  const auto move = [&](Node *n) {
    auto *to = new (late++) Node(*n);
    for (auto &other : world->nodes)
      if (other.right == n) other.right = to;
    for (auto &b : *blocks)
      if (b.tag.root == n) b.tag.root = to;
    for (auto &other : world->nodes)
      if (auto *c = reinterpret_cast<Compound *>(other.value.data()); &other != n && c->root == n) c->root = to;
    return to;
  };
  move(name);
  move(turn);
  const std::string itemName = "minecraft:light_weighted_pressure_plate";
  auto *text = reinterpret_cast<char *>(late + 4);
  std::strcpy(text, itemName.c_str());
  item->name = cxxString(itemName);
  std::memcpy(item->name.data() + 16, &text, 8);
  item->other[2] = fnv1a(itemName);

  game::BlockCache cache;
  game::ItemNames names;
  CHECK(!cache.get(old, at(0)) && cache.tagOffset() == SIZE_MAX); // 没有认成后面那个方块的
  const auto *stone = cache.get(old, at(2));
  CHECK(stone && stone->name == "minecraft:stone");
  CHECK(!cache.get(old, at(0)) && !cache.get(old, at(1)));
  CHECK(names.get(old, reinterpret_cast<std::uintptr_t>(item.get())).empty());
  auto now = old;
  now.load();
  const auto *furnace = cache.get(now, at(0)), *stairs = cache.get(now, at(1));
  CHECK(furnace && furnace->name == "minecraft:furnace" && furnace->states.size() == 1);
  CHECK(stairs && stairs->name == "minecraft:oak_stairs" && stairs->states.size() == 2);
  CHECK(names.get(now, reinterpret_cast<std::uintptr_t>(item.get())) == itemName);
  ::munmap(from, 4 * kPage);
}

/** 读过内存表以后才还给系统的内存（退出世界、换维度时常有）：旧指针还指着它，读的时候不能崩。 */
void testGoneMemory() {
  constexpr std::size_t kPage = 0x10000; // 哪种页大小都够
  auto *m = static_cast<std::uint8_t *>(::mmap(nullptr, 4 * kPage, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
  CHECK(m != MAP_FAILED);
  if (m == MAP_FAILED) return;
  for (std::size_t i = 0; i < 4 * kPage; i++) m[i] = std::uint8_t(i * 7 + i / 256);
  std::strcpy(reinterpret_cast<char *>(m + kPage - 4), "5Block"); // 跨页
  game::ReadableMap map;
  map.load();
  ::munmap(m + 2 * kPage, kPage);
  const auto at = reinterpret_cast<std::uintptr_t>(m);
  std::vector<std::uint8_t> to(4 * kPage);
  CHECK(game::copyMemory(to.data(), at + 3, 2 * kPage - 3) && !std::memcmp(to.data(), m + 3, 2 * kPage - 3));
  CHECK(!game::copyMemory(to.data(), at + 2 * kPage - 4, 8) && !game::copyMemory(to.data(), at, 4 * kPage));
  auto safe = map;
  safe.careful(true);
  CHECK(safe.readable(at + 2 * kPage, 8) && !safe.read<std::uint64_t>(at + 2 * kPage)); // 旧表里有，其实没了
  CHECK(!safe.copy(to.data(), at + 2 * kPage - 100, 200) && !safe.read<std::uint64_t>(at + 2 * kPage - 4));
  CHECK(safe.copy(to.data(), at + 100, kPage + 5000) && !std::memcmp(to.data(), m + 100, kPage + 5000));
  CHECK(safe.text(at + kPage - 4, 7) == "5Block" && map.text(at + kPage - 4, 7) == "5Block" && safe.text(at + kPage - 4, 6).empty());
  m[kPage] = 1; // 抄来的那一页不会变；不小心的时候读的是现在的
  CHECK(safe.read<std::uint8_t>(at + kPage) == std::uint8_t('c') && map.read<std::uint8_t>(at + kPage) == 1);
  safe.careful(false);
  CHECK(safe.read<std::uint8_t>(at + kPage) == 1);
  ::munmap(m, 2 * kPage);
  ::munmap(m + 3 * kPage, kPage);
}

void testOpenWorld() {
  const std::string w = "/data/user/0/org.levimc.launcher/games/com.mojang/minecraftWorlds/";
  std::vector<std::string> files{"/dev/null", "/system/fonts/Roboto.ttf"};
  auto now = worldAmong(files);
  CHECK(now.id.empty() && now.opening.empty());
  files.push_back(w + "AbC123=/world_icon.jpeg"); // 世界列表在读图标
  now = worldAmong(files);
  CHECK(now.id == "AbC123=" && now.opening.empty() && now.dir == w + "AbC123=");
  files.push_back(w + "Other/db/LOCK");
  files.push_back(w + "Other/db/MANIFEST-000031");
  now = worldAmong(files);
  CHECK(now.id == "Other" && now.opening == "MANIFEST-000031" && now.dir == w + "Other");
  files.back() = w + "Other/db/MANIFEST-000033"; // 退出来又进了同一个世界
  CHECK(worldAmong(files).opening != now.opening && worldAmong(files).id == now.id);
  CHECK(openWorld() && openWorld()->id.empty());
}

} // namespace

int testGameObjects() {
  std::printf("  game objects\n");
  gFailed = 0;
  testBlocks();
  testOldMap();
  testGoneMemory();
  testOpenWorld();
  return gFailed;
}
