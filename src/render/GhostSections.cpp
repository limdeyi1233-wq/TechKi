#include "render/GhostSections.h"

#include <algorithm>
#include <unordered_set>

#include "game/BlockSnapshot.h"

namespace lamium::render {

namespace {

constexpr int kSmallest = 4; // 16 blocks a side

std::uint64_t scrambled(std::uint64_t v) {
  v = (v ^ v >> 30) * 0xBF58476D1CE4E5B9ull;
  v = (v ^ v >> 27) * 0x94D049BB133111EBull;
  return v ^ v >> 31;
}

/** The section a cell is in, for sections of 1 << shift. */
std::uint64_t sectionOf(int x, int y, int z, int shift) { return game::packPos(x >> shift, y >> shift, z >> shift); }

} // namespace

std::size_t GhostSections::faces() const {
  std::size_t indices = 0;
  if (mScene)
    for (const auto &m : *mScene) indices += m->indices.size();
  return indices / 6;
}

const std::shared_ptr<const game::ghostgl::Scene> &
GhostSections::update(std::uint64_t about, const schematic::Vec3i &origin, const std::vector<Block> &blocks,
                      const std::shared_ptr<const game::ghostgl::Atlas> &atlas, const std::function<const Shape &(int)> &shapeOf,
                      const std::function<bool(const MeshCell &, Shape &)> &joined,
                      const std::function<bool(int, int, int)> &fullAt) {
  if (std::none_of(blocks.begin(), blocks.end(), [](const Block &b) { return b.look >= kGhost && !b.there; })) {
    clear(); // the blocks already built hide nothing
    return mScene;
  }
  if (about != mAbout) clear(), mAbout = about;

  // The smallest cubes with something in them, and which of them each block is in.
  std::vector<schematic::Vec3i> cubes;
  std::vector<std::uint32_t> cubeOf(blocks.size());
  {
    std::unordered_map<std::uint64_t, std::uint32_t> places;
    std::uint64_t last = 0;
    std::uint32_t at = 0;
    for (std::size_t i = 0; i < blocks.size(); i++) {
      const auto &c = blocks[i].cell;
      if (const auto key = sectionOf(c.x, c.y, c.z, kSmallest); !i || key != last) { // mostly the last one's again
        const auto [it, fresh] = places.try_emplace(key, std::uint32_t(cubes.size()));
        if (fresh) cubes.push_back({c.x >> kSmallest, c.y >> kSmallest, c.z >> kSmallest});
        at = it->second, last = key;
      }
      cubeOf[i] = at;
    }
  }
  // Small ones are quicker to make again, but each is a few more calls for every frame: some hundred blocks or more in one.
  // Their size stays as it is until there are too many of them.
  const auto countFor = [&](int shift) {
    std::unordered_set<std::uint64_t> found;
    for (const auto &c : cubes) found.insert(sectionOf(c.x, c.y, c.z, shift - kSmallest));
    return found.size();
  };
  if (!mShift || countFor(mShift) > kMost) {
    mSections.clear();
    const auto most = std::clamp<std::size_t>(blocks.size() / 400, 1, kMost);
    for (mShift = kSmallest; mShift < 30 && countFor(mShift) > most;) mShift++;
  }

  struct Now {
    std::uint64_t key = 0, blocks = 0;
    std::vector<MeshCell> ghosts;
    std::vector<schematic::Vec3i> built;
    std::vector<MeshCell> shapes;
    bool again = false;
  };
  std::vector<Now> now;
  std::unordered_map<std::uint64_t, std::uint32_t> places;
  std::vector<std::uint32_t> sectionOfCube;
  for (const auto &c : cubes) {
    const auto key = sectionOf(c.x, c.y, c.z, mShift - kSmallest);
    const auto [it, fresh] = places.try_emplace(key, std::uint32_t(now.size()));
    if (fresh) now.emplace_back().key = key;
    sectionOfCube.push_back(it->second);
  }
  // What each section is made of: the blocks in it, and those of others against its sides.
  const int inside = (1 << mShift) - 1;
  for (std::size_t i = 0; i < blocks.size(); i++) {
    const auto &[c, look, there] = blocks[i];
    if (look == kBuiltInside) continue;
    const auto what = scrambled(scrambled(game::packPos(c.x, c.y, c.z) + (there ? 2 : 1)) + look);
    now[sectionOfCube[cubeOf[i]]].blocks += what;
    const auto beside = [&](int x, int y, int z) {
      if (const auto it = places.find(sectionOf(x, y, z, mShift)); it != places.end())
        now[it->second].blocks += scrambled(what + 1);
    };
    if ((c.x & inside) == 0) beside(c.x - 1, c.y, c.z);
    if ((c.x & inside) == inside) beside(c.x + 1, c.y, c.z);
    if ((c.y & inside) == 0) beside(c.x, c.y - 1, c.z);
    if ((c.y & inside) == inside) beside(c.x, c.y + 1, c.z);
    if ((c.z & inside) == 0) beside(c.x, c.y, c.z - 1);
    if ((c.z & inside) == inside) beside(c.x, c.y, c.z + 1);
  }
  bool changed = now.size() != mSections.size();
  for (auto &n : now) {
    const auto it = mSections.find(n.key);
    n.again = it == mSections.end() || it->second.blocks != n.blocks;
    changed |= n.again;
  }
  if (!changed && mScene) return mScene;

  std::vector<schematic::Vec3i> cells;
  cells.reserve(blocks.size());
  for (std::size_t i = 0; i < blocks.size(); i++) {
    const auto &c = blocks[i].cell;
    cells.push_back({c.x, c.y, c.z});
    if (auto &n = now[sectionOfCube[cubeOf[i]]]; n.again) {
      if (blocks[i].look >= kGhost) (blocks[i].there ? n.shapes : n.ghosts).push_back(c);
      else n.built.push_back(cells.back());
    }
  }
  const game::CellList all(std::move(cells));
  MeshWorld world;
  world.fullAt = fullAt;
  world.ghostAt = [&](int x, int y, int z) {
    const auto i = all.find(game::packPos(x, y, z));
    return i < blocks.size() && blocks[i].look >= kGhost && !blocks[i].there ? blocks[i].cell.palette : -1;
  };
  world.shapeAt = [&](int x, int y, int z) {
    const auto i = all.find(game::packPos(x, y, z));
    return i < blocks.size() && blocks[i].there ? blocks[i].cell.palette : -1;
  };
  world.builtAt = [&](int x, int y, int z) {
    const auto i = all.find(game::packPos(x, y, z));
    return i < blocks.size() && blocks[i].look < kGhost;
  };
  auto scene = std::make_shared<game::ghostgl::Scene>();
  std::unordered_map<std::uint64_t, Section> sections;
  for (auto &n : now) {
    auto &s = sections[n.key];
    if (n.again) {
      world.built = std::move(n.built);
      world.shapes = std::move(n.shapes);
      s = {n.blocks, ghostMesh(origin, n.ghosts, atlas, shapeOf, joined, &world)};
    } else {
      s = std::move(mSections[n.key]);
    }
    if (!s.mesh->indices.empty()) scene->push_back(s.mesh);
  }
  mSections = std::move(sections);
  mScene = std::move(scene);
  return mScene;
}

} // namespace lamium::render
