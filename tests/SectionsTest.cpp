// 投影网格分块：不管怎么一步步变，分块拼出来的面都和整个重算的一样；只有变了的那几块重新做。
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <vector>

#include "game/BlockSnapshot.h"
#include "render/GhostMesh.h"
#include "render/GhostSections.h"
#include "render/Shapes.h"

namespace {

using namespace lamium;
using render::GhostSections;
using render::MeshCell;
namespace gl = game::ghostgl;

int failures = 0;
#define CHECK(...)                                                                                                     \
  do {                                                                                                                 \
    if (!(__VA_ARGS__)) {                                                                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__);                                               \
      failures++;                                                                                                      \
    }                                                                                                                  \
  } while (0)

/** 每种三角形（整格挡后面的、不满一格挡后面的、面、透明的那部分）有几个，和它们全部数据的和：什么顺序都一样，差一个就不同。 */
using Faces = std::array<std::pair<std::uint64_t, std::uint64_t>, 4>;

void add(Faces &all, const gl::Mesh &m) {
  std::array<std::uint64_t, 3> corner{};
  for (std::size_t i = 0; i + 3 <= m.indices.size(); i += 3) {
    for (std::size_t k = 0; k < 3; k++) {
      std::array<std::uint32_t, sizeof(gl::Vertex) / 4> v;
      std::memcpy(v.data(), &m.vertices[m.indices[i + k]], sizeof(v));
      corner[k] = 1;
      for (const auto part : v) corner[k] = (corner[k] ^ part) * 0x9E3779B97F4A7C15ull, corner[k] ^= corner[k] >> 29;
    }
    std::rotate(corner.begin(), std::min_element(corner.begin(), corner.end()), corner.end()); // 从哪个角数起都一样，转向不变
    auto &[count, sum] = all[i < m.occluderIndexCount ? 0 : i < m.hiding() ? 1 : i < m.indices.size() - m.clearIndexCount ? 2 : 3];
    count++;
    sum += ((corner[0] * 31 ^ corner[1]) * 0x94D049BB133111EBull ^ corner[2]) * 0xBF58476D1CE4E5B9ull;
  }
}

void steps() {
  const std::vector<schematic::BlockSpec> palette = {
      {"minecraft:stone", {}},
      {"minecraft:glass", {}},
      {"minecraft:oak_fence", {}},
      {"minecraft:stone_block_slab", {{"minecraft:vertical_half", schematic::StateValue(std::string("bottom"))}}},
      {"minecraft:poppy", {}},
      {"minecraft:oak_stairs", {}},
  };
  std::vector<render::Shape> shapes;
  for (const auto &b : palette) shapes.push_back(render::blockShape(b));
  auto atlas = std::make_shared<gl::Atlas>();
  atlas->tile = 16, atlas->width = 64, atlas->height = 64;
  atlas->rgba.assign(64 * 64 * 4, 255);
  for (int y = 0; y < 16; y++) // 玻璃那格中间是透明的
    for (int x = 18; x < 30; x++) atlas->rgba[std::size_t(y * 64 + x) * 4 + 3] = 0;
  for (std::size_t i = 0; i < palette.size() * render::kTexFaces; i++) atlas->tileOf.push_back(int(i / render::kTexFaces));
  const auto shapeOf = [&](int i) -> const render::Shape & { return shapes[std::size_t(i)]; };

  std::mt19937 rng(7);
  for (int round = 0; round < 6; round++) {
    // 每一格该是什么（不变），和现在是什么：没有、缺、只剩半块、放好了。
    const bool big = round == 0;
    const int w = big ? 90 : 8 + int(rng() % 50), h = big ? 8 : 4 + int(rng() % 12), d = big ? 90 : 8 + int(rng() % 50);
    const schematic::Vec3i o{int(rng() % 200) - 100, int(rng() % 100) - 64, int(rng() % 200) - 100};
    std::vector<int> want(std::size_t(w) * h * d);
    std::vector<int> now(want.size());
    const auto fill = big ? 6 : rng() % 8 + 1;
    for (auto &x : want) x = rng() % 10 < fill ? int(rng() % (palette.size() + 4)) : -1; // 石头多一些
    for (auto &x : want)
      if (x >= int(palette.size())) x = 0;
    for (auto &x : now) x = int(rng() % 4);
    const auto index = [&](int x, int y, int z) {
      x -= o.x, y -= o.y, z -= o.z;
      return x < 0 || y < 0 || z < 0 || x >= w || y >= h || z >= d ? -1 : (x * h + y) * d + z;
    };
    const auto wantAt = [&](int x, int y, int z) {
      const int i = index(x, y, z);
      return i < 0 ? -1 : want[std::size_t(i)];
    };
    const auto fullAt = [&](int x, int y, int z) { return wantAt(x, y, z) == 0; };
    const auto joined = [&](const MeshCell &c, render::Shape &out) {
      const int i = index(c.x, c.y, c.z);
      if (i >= 0 && now[std::size_t(i)] == 2 && c.palette == 0) return out = shapes[3], true; // 剩下的半块
      if (c.palette != 2) return false;
      out = render::blockShape(palette[2], [&](int dx, int dz) { const int n = wantAt(c.x + dx, c.y, c.z + dz); return n == 2 || n == 0; });
      return true;
    };
    GhostSections sections;
    std::vector<std::shared_ptr<const gl::Mesh>> last;
    int kept = 0, made = 0, wrong = 0, most = 0;
    const int steps = big ? 8 : 15;
    for (int step = 0; step < steps; step++) {
      const std::size_t changes = step == 0 ? 0 : step % 5 == 4 ? 200 : rng() % 4;
      for (std::size_t k = 0; k < changes; k++) now[rng() % now.size()] = int(rng() % 4);
      std::vector<GhostSections::Block> blocks;
      std::vector<MeshCell> ghosts;
      render::MeshWorld world;
      world.fullAt = fullAt;
      std::map<std::array<int, 3>, int> there; // 放好了、又不是整格的
      world.shapeAt = [&](int x, int y, int z) { const auto it = there.find({x, y, z}); return it == there.end() ? -1 : it->second; };
      for (int x = 0; x < w; x++)
        for (int y = 0; y < h; y++)
          for (int z = 0; z < d; z++) {
            const auto i = std::size_t((x * h + y) * d + z);
            const MeshCell c{o.x + x, o.y + y, o.z + z, want[i]};
            if (want[i] < 0 || !now[i]) continue;
            if (now[i] == 3) {
              if (want[i] == 0) blocks.push_back({c, GhostSections::kBuilt}), world.built.push_back({c.x, c.y, c.z});
              else blocks.push_back({c, GhostSections::kGhost + std::uint64_t(want[i]) * 2, true}), world.shapes.push_back(c), there[{c.x, c.y, c.z}] = c.palette;
              continue;
            }
            blocks.push_back({c, GhostSections::kGhost + std::uint64_t(want[i]) * 2 + (now[i] == 2)});
            ghosts.push_back(c);
          }
      if (step % 2) std::shuffle(blocks.begin(), blocks.end(), rng); // 顺序不要紧
      const auto scene = sections.update(5, o, blocks, atlas, shapeOf, joined, fullAt);
      CHECK(bool(scene) == !ghosts.empty());
      if (!scene) continue;
      most = std::max(most, int(scene->size()));
      Faces whole{}, pieces{};
      add(whole, *render::ghostMesh(o, ghosts, atlas, shapeOf, joined, &world));
      for (const auto &m : *scene) {
        add(pieces, *m);
        CHECK(m->bounded && m->frontFaces && m->atlas == atlas && !m->indices.empty());
        for (const auto &v : m->vertices)
          for (int k = 0; k < 3; k++) wrong += v.pos[k] < m->low[k] || v.pos[k] > m->high[k];
        (std::find(last.begin(), last.end(), m) != last.end() ? kept : made)++;
      }
      wrong += whole != pieces;
      last = *scene;
      CHECK(sections.update(5, o, blocks, atlas, shapeOf, joined, fullAt) == scene); // 什么都没变：还是原来那个
      if (step == steps - 1) {
        for (auto &b : blocks) b.look = GhostSections::kBuilt;
        CHECK(!sections.update(5, o, blocks, atlas, shapeOf, joined, fullAt) && !sections.faces()); // 都放好了
      }
    }
    if (wrong) std::printf("  round %d (%d x %d x %d): %d wrong\n", round, w, h, d, wrong);
    CHECK(!wrong && most <= int(GhostSections::kMost));
    if (big && (most <= 8 || kept <= made)) std::printf("  pieces %d kept %d made %d\n", most, kept, made), failures++; // 每次只重做一小部分
  }
}

/** 一大片，放掉一块：只重做它在的那块，在边上的话还有旁边那块。 */
void few() {
  const auto stone = render::blockShape({"minecraft:stone", {}});
  auto atlas = std::make_shared<gl::Atlas>();
  atlas->width = atlas->height = atlas->tile = 16;
  atlas->rgba.assign(16 * 16 * 4, 255);
  atlas->tileOf.assign(render::kTexFaces, 0);
  std::vector<GhostSections::Block> blocks;
  for (int x = 0; x < 96; x++)
    for (int z = 0; z < 96; z++)
      for (int y = 0; y < 4; y++) blocks.push_back({{x, y, z, 0}, GhostSections::kGhost});
  GhostSections sections;
  const auto update = [&] {
    return sections.update(1, {0, 0, 0}, blocks, atlas, [&](int) -> const render::Shape & { return stone; },
                           [](const MeshCell &, render::Shape &) { return false; }, [](int, int, int) { return false; });
  };
  const auto before = update();
  CHECK(before->size() > 4 && before->size() <= GhostSections::kMost);
  const auto at = [](int x, int y, int z) { return std::size_t((x * 96 + z) * 4 + y); };
  blocks[at(5, 1, 7)].look = GhostSections::kBuilt;
  const auto one = update();
  int other = 0;
  for (std::size_t i = 0; i < one->size(); i++) other += std::count(before->begin(), before->end(), (*one)[i]) == 0;
  CHECK(one->size() == before->size() && other == 1);
  blocks[at(31, 1, 7)].look = GhostSections::kBuilt; // 32 x 32 的边上
  const auto two = update();
  other = 0;
  for (std::size_t i = 0; i < two->size(); i++) other += std::count(one->begin(), one->end(), (*two)[i]) == 0;
  CHECK(other == 2);
  blocks[at(40, 1, 40)].look = GhostSections::kBuiltInside;
  const auto three = update();
  CHECK(three != two);
  blocks.erase(blocks.begin() + std::ptrdiff_t(at(40, 1, 40))); // 里面放好了的：读到没读到都一样
  CHECK(update() == three);
}

void view() {
  // 朝 -z 看的普通相机（90 度，画面 1:1，近 0.1 远 100）
  const float a = -(100 + 0.1f) / (100 - 0.1f), b = -2 * 100 * 0.1f / (100 - 0.1f);
  const float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, a, -1, 0, 0, b, 0};
  const auto out = [&](std::array<float, 3> low, std::array<float, 3> high) { return render::outOfView(m, low.data(), high.data()); };
  CHECK(!out({-1, -1, -6}, {1, 1, -5}));     // 正前面
  CHECK(!out({-100, -100, -60}, {100, 100, 50})); // 人在里面
  CHECK(out({-1, -1, 5}, {1, 1, 6}));        // 背后
  CHECK(out({20, -1, -6}, {22, 1, -5}));     // 右边画面外
  CHECK(out({-1, 20, -6}, {1, 22, -5}));     // 上面
  CHECK(!out({4, -1, -6}, {22, 1, -5}));     // 露一角
  CHECK(out({-1, -1, -300}, {1, 1, -200}));  // 太远
  CHECK(!out({-50, -1, -5}, {50, 1, -4}));   // 横跨画面，角都在外面
}

} // namespace

int testSections() {
  steps();
  few();
  view();
  return failures;
}
