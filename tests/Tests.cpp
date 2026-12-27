// Host-side tests for the game-independent core. Run: cmake -S . -B build-host && cmake --build build-host && ctest --test-dir build-host
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <new>
#include <optional>
#include <tuple>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "MenuLimits.h"
#include "game/ComparatorCode.h"
#include "game/Helpers.h"
#include "game/SoulLogic.h"
#include "game/LibFile.h"
#include "game/OwnPlayer.h"
#include "game/VillageLogic.h"
#include "bot/BotCommand.h"
#include "game/CameraScan.h"
#include "assets/Image.h"
#include "assets/Zip.h"
#include "assets/BrArchive.h"
#include "game/BlockReader.h"
#include "game/ItemNbt.h"
#include "game/Memory.h"
#include "render/Preview.h"
#include "render/Projection.h"
#include "render/Shapes.h"
#include "render/Figures.h"
#include "ui/Panel.h"
#include "render/Canvas.h"
#include "render/Mips.h"
#include "render/GhostMesh.h"
#include "schematic/Materials.h"
#include "schematic/BlockUpgrade.h"
#include "schematic/JavaBlocks.h"
#include "schematic/BlockEntities.h"
#include "nbt/Nbt.h"
#include "schematic/EasyPlace.h"
#include "schematic/JavaStructure.h"
#include "schematic/McStructure.h"
#include "schematic/Entities.h"
#ifdef LAMIUM_TEST_JSON
#include "render/EntityGeo.h"
#endif
#include "schematic/Names.h"
#include "schematic/PaletteIndex.h"
#include "schematic/Placement.h"
#include "schematic/SgpkWriter.h"
#include "schematic/Verify.h"

using namespace lamium;

static int gFailures = 0;
#define CHECK(cond)                                                                                                    \
  do {                                                                                                                 \
    if (!(cond)) {                                                                                                     \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                                      \
      gFailures++;                                                                                                     \
    }                                                                                                                  \
  } while (0)

// --- tiny little-endian NBT writer -------------------------------------------------
struct W {
  std::vector<std::uint8_t> b;
  template <typename T> void put(T v) {
    std::uint8_t tmp[sizeof(T)];
    std::memcpy(tmp, &v, sizeof(T));
    b.insert(b.end(), tmp, tmp + sizeof(T));
  }
  void str(const std::string &s) {
    put<std::uint16_t>(std::uint16_t(s.size()));
    b.insert(b.end(), s.begin(), s.end());
  }
  void head(std::uint8_t type, const std::string &name) {
    put(type);
    str(name);
  }
  void end() { put<std::uint8_t>(0); }
};

static std::vector<std::uint8_t> makeStructure(int sx, int sy, int sz, const std::vector<std::int32_t> &indices) {
  W w;
  w.head(10, "");
  w.head(3, "format_version");
  w.put<std::int32_t>(1);
  w.head(9, "size");
  w.put<std::uint8_t>(3);
  w.put<std::int32_t>(3);
  w.put<std::int32_t>(sx);
  w.put<std::int32_t>(sy);
  w.put<std::int32_t>(sz);
  w.head(10, "structure");
  {
    w.head(9, "block_indices");
    w.put<std::uint8_t>(9); // list of lists
    w.put<std::int32_t>(2);
    w.put<std::uint8_t>(3);
    w.put<std::int32_t>(std::int32_t(indices.size()));
    for (auto i : indices) w.put<std::int32_t>(i);
    w.put<std::uint8_t>(3);
    w.put<std::int32_t>(std::int32_t(indices.size()));
    for (std::size_t i = 0; i < indices.size(); i++) w.put<std::int32_t>(-1);

    // Entities, at absolute positions (the origin below is 3, 0, 0).
    w.head(9, "entities");
    w.put<std::uint8_t>(10);
    w.put<std::int32_t>(4);
    auto entity = [&](const char *id, float x, float y, float z) {
      w.head(8, "identifier");
      w.str(id);
      w.head(9, "Pos");
      w.put<std::uint8_t>(5);
      w.put<std::int32_t>(3);
      w.put<float>(x);
      w.put<float>(y);
      w.put<float>(z);
    };
    entity("minecraft:hopper_minecart", 4.5f, 0.0f, 2.5f);
    w.end();
    entity("minecraft:item", 3.5f, 1.0f, 0.5f);
    w.head(10, "Item");
    w.head(8, "Name");
    w.str("minecraft:diamond");
    w.end();
    w.end();
    entity("minecraft:chicken", 100.0f, 0.0f, 0.0f); // far outside: left out
    w.end();
    entity("minecraft:chicken", 3.5f, 2.0f, 3.5f);
    w.head(8, "CustomName");
    w.str("小黄");
    w.end();

    w.head(10, "palette");
    w.head(10, "default");
    w.head(9, "block_palette");
    w.put<std::uint8_t>(10);
    w.put<std::int32_t>(3);
    // 0: stone
    w.head(8, "name");
    w.str("minecraft:stone");
    w.head(10, "states");
    w.end();
    w.head(3, "version");
    w.put<std::int32_t>(18168865);
    w.end();
    // 1: air
    w.head(8, "name");
    w.str("minecraft:air");
    w.head(10, "states");
    w.end();
    w.end();
    // 2: oak stairs facing east, upside down (byte state)
    w.head(8, "name");
    w.str("minecraft:oak_stairs");
    w.head(10, "states");
    w.head(3, "weirdo_direction");
    w.put<std::int32_t>(0);
    w.head(1, "upside_down_bit");
    w.put<std::int8_t>(1);
    w.end();
    w.end();
    w.head(10, "block_position_data");
    w.end();
    w.end(); // default
    w.end(); // palette
  }
  w.end(); // structure
  w.head(9, "structure_world_origin");
  w.put<std::uint8_t>(3);
  w.put<std::int32_t>(3);
  w.put<std::int32_t>(3);
  w.put<std::int32_t>(0);
  w.put<std::int32_t>(0);
  w.end(); // root
  return w.b;
}

static void testParse() {
  const int sx = 2, sy = 3, sz = 4;
  std::vector<std::int32_t> idx(std::size_t(sx * sy * sz), 1);
  auto at = [&](int x, int y, int z) -> std::int32_t & { return idx[std::size_t((x * sy + y) * sz + z)]; };
  at(0, 0, 0) = 0;
  at(1, 2, 3) = 2;
  at(1, 0, 2) = -1;
  auto data = makeStructure(sx, sy, sz, idx);
  auto s = schematic::parseMcStructure(data);
  CHECK(s.size.x == 2 && s.size.y == 3 && s.size.z == 4);
  CHECK(s.palette.size() == 3);
  CHECK(s.palette[0].name == "minecraft:stone");
  CHECK(s.at(0, 0, 0) == 0);
  CHECK(s.at(1, 2, 3) == 2);
  CHECK(s.at(1, 0, 2) == schematic::McStructure::kVoid);
  CHECK(s.blockCount() == 2);
  CHECK(s.expectsBlock(0, 0, 0) && !s.expectsBlock(0, 1, 0));
  CHECK(std::get<std::int32_t>(s.palette[2].states.at("upside_down_bit")) == 1);
  CHECK(std::get<std::int32_t>(s.palette[2].states.at("weirdo_direction")) == 0);
  CHECK(s.waterLayer.size() == idx.size());
  CHECK(s.entities.size() == 3);
  if (s.entities.size() == 3) {
    const auto &cart = s.entities[0];
    CHECK((cart.x == 1.5 && cart.y == 0 && cart.z == 2.5));
    CHECK(schematic::entityName(cart) == "漏斗矿车");
    CHECK(schematic::entitySize(cart.id).first > 0.9);
    CHECK(schematic::entityName(s.entities[1]) == "掉落物（钻石）");
    CHECK(schematic::entityName(s.entities[2]) == "鸡「小黄」");
    auto named = [](const char *id) {
      schematic::EntityInfo e;
      e.id = id;
      return schematic::entityName(e);
    };
    CHECK(named("minecraft:allay") == "悦灵");
    CHECK(named("minecraft:villager_v2") == "村民");
    CHECK(named("minecraft:armor_stand") == "盔甲架");
    CHECK(named("minecraft:chicken") == "鸡");
    CHECK(named("minecraft:something_new") == "something_new");
    // Easy Place: minecarts on their rail, armour stands on the block under them; mobs not at all.
    const auto cartPlace = schematic::entityPlacement("minecraft:hopper_minecart");
    CHECK((cartPlace && cartPlace->item == "minecraft:hopper_minecart" && cartPlace->onRail));
    const auto standPlace = schematic::entityPlacement("minecraft:armor_stand");
    CHECK((standPlace && !standPlace->onRail));
    CHECK(!schematic::entityPlacement("minecraft:allay"));
    CHECK((schematic::isEntityItem("minecraft:chest_minecart") && !schematic::isEntityItem("minecraft:rail")));
    CHECK((schematic::entityCell(cart)[0] == 1 && schematic::entityCell(cart)[1] == 0 && schematic::entityCell(cart)[2] == 2));
    { // what it is put on: the block below, or the one in its own cell that it stands on
      schematic::McStructure on;
      on.size = {1, 4, 1};
      const auto blockOf = [](const char *name, std::map<std::string, std::int32_t> st = {}) {
        schematic::BlockSpec b{name, {}};
        for (const auto &[k, v] : st) b.states[k] = v;
        return b;
      };
      on.palette = {blockOf("minecraft:stone"), blockOf("minecraft:air"), blockOf("minecraft:chest"), blockOf("minecraft:rail", {{"rail_direction", 2}}),
                    blockOf("minecraft:water", {{"liquid_depth", 0}}), blockOf("minecraft:stone_pressure_plate", {{"redstone_signal", 0}})};
      const auto support = [&](int second, double y, bool onRail = false) {
        on.blocks = {0, second, 1, 1};
        schematic::EntityInfo e;
        e.x = e.z = 0.5, e.y = y;
        return schematic::entitySupport(on, e, onRail)[1];
      };
      CHECK(support(1, 1.0) == 0 && support(2, 1.875) == 1 && support(1, 0.0) == -1); // on the stone; on the chest; on the ground
      CHECK(support(4, 1.3) == 0 && support(5, 1.0) == 0);   // floating; the plate comes after the stand
      CHECK(support(3, 1.35, true) == 1 && support(3, 2.1, true) == 1); // up the slope
    }
    bool listed = false;
    for (const auto &m : schematic::countMaterials(s, 0, s.size.y - 1))
      if (m.name == "minecraft:hopper_minecart") listed = m.count == 1;
    CHECK(listed);
    CHECK(schematic::stackSize("minecraft:hopper_minecart") == 1);
  }

  // Truncated data must fail cleanly.
  data.resize(data.size() / 2);
  bool threw = false;
  try {
    schematic::parseMcStructure(data);
  } catch (const schematic::LoadError &) {
    threw = true;
  }
  CHECK(threw);
}

#ifdef LAMIUM_TEST_JSON
static void testEntityGeometry() {
  render::GeometryLibrary lib;
  // Old form, with a child that takes its parent's bones.
  CHECK(lib.add(R"({"format_version": "1.8.0",
    "geometry.base": {"texturewidth": 64, "textureheight": 32, "bones": [
      {"name": "body", "pivot": [0, 24, 0], "cubes": [{"origin": [-4, 12, -2], "size": [8, 12, 4], "uv": [16, 16]}]},
      {"name": "cape", "neverRender": true, "cubes": [{"origin": [0, 0, 0], "size": [1, 1, 1], "uv": [0, 0]}]}]},
    "geometry.child:geometry.base": {"bones": [
      {"name": "head", "parent": "body", "pivot": [0, 24, 0], "cubes": [{"origin": [-4, 24, -4], "size": [8, 8, 8], "uv": [0, 0]}]}]}
  })") == 2);
  const auto *child = lib.find("geometry.child");
  CHECK(child && child->bones.size() == 3 && child->texWidth == 64 && child->texHeight == 32);
  if (child) {
    const auto quads = render::modelQuads(*child);
    CHECK(quads.size() == 12); // body and head; the cape is hidden
    bool front = false;
    for (const auto &q : quads)
      if (q.n.z < -0.5 && q.p[0].y < 1.6) { // the body's front: top-left corner at +x (the model faces -z)
        front = true;
        CHECK((std::abs(q.p[0].x - 0.25) < 1e-6 && std::abs(q.p[0].y - 1.5) < 1e-6 && std::abs(q.p[0].z + 0.125) < 1e-6));
        CHECK((std::abs(q.uv[0][0] - 20.0f / 64) < 1e-6f && std::abs(q.uv[0][1] - 20.0f / 32) < 1e-6f));
        CHECK((std::abs(q.uv[2][0] - 28.0f / 64) < 1e-6f && std::abs(q.uv[2][1] - 1.0f) < 1e-6f));
      }
    CHECK(front);
  }
  // New form: a turned bone, faces with their own UV, a flat cube.
  CHECK(lib.add(R"({"format_version": "1.12.0", "minecraft:geometry": [{
    "description": {"identifier": "geometry.turned", "texture_width": 16, "texture_height": 16},
    "bones": [{"name": "arm", "pivot": [0, 0, 0], "rotation": [0, 90, 0], "cubes": [
      {"origin": [0, 0, 0], "size": [1, 1, 4], "uv": {"up": {"uv": [0, 0], "uv_size": [1, 4]}}},
      {"origin": [0, 4, 0], "size": [2, 2, 0], "uv": [0, 0]}]}]}]})") == 1);
  const auto *turned = lib.find("geometry.turned");
  CHECK(turned != nullptr);
  if (turned) {
    const auto quads = render::modelQuads(*turned);
    CHECK(quads.size() == 3); // the up face, and the flat cube's two sides
    if (!quads.empty()) {
      double minX = 9, maxX = -9, minZ = 9, maxZ = -9;
      for (const auto &p : quads[0].p) minX = std::min(minX, p.x), maxX = std::max(maxX, p.x), minZ = std::min(minZ, p.z), maxZ = std::max(maxZ, p.z);
      CHECK((std::abs(maxX - minX - 0.25) < 1e-6 && std::abs(maxZ - minZ - 1.0 / 16) < 1e-6)); // 4 long along x now
      CHECK((quads[0].n.y > 0.99 && std::abs(quads[0].uv[0][0] - 1.0f / 16) < 1e-6f && std::abs(quads[0].uv[0][1] - 0.25f) < 1e-6f));
    }
  }
  // A cow as the game's old model has it: the body is turned 90° about x onto the legs (top at y 12), its front
  // against the back of the head (z -8). The other way round it would float over the legs.
  CHECK(lib.add(R"({"geometry.cow": {"texturewidth": 64, "textureheight": 32, "bones": [
    {"name": "body", "pivot": [0, 19, 2], "bind_pose_rotation": [90, 0, 0],
     "cubes": [{"origin": [-6, 11, -5], "size": [12, 18, 10], "uv": [18, 4]}]},
    {"name": "head", "pivot": [0, 20, -8], "cubes": [{"origin": [-4, 16, -14], "size": [8, 8, 6], "uv": [0, 0]}]}]}})") == 1);
  if (const auto *cow = lib.find("geometry.cow")) {
    const auto quads = render::modelQuads(*cow);
    double minY = 9, maxY = -9, minZ = 9, maxZ = -9;
    for (std::size_t i = 0; i < 6 && i < quads.size(); i++) // the body's faces come first
      for (const auto &p : quads[i].p) minY = std::min(minY, p.y), maxY = std::max(maxY, p.y), minZ = std::min(minZ, p.z), maxZ = std::max(maxZ, p.z);
    CHECK((std::abs(minY - 12.0 / 16) < 1e-6 && std::abs(maxY - 22.0 / 16) < 1e-6));
    CHECK((std::abs(minZ + 8.0 / 16) < 1e-6 && std::abs(maxZ - 10.0 / 16) < 1e-6));
  } else {
    CHECK(false);
  }
  CHECK(lib.find("geometry.missing") == nullptr);
  CHECK(lib.add("not json") == 0);
}
#endif

static void testPointTransform() {
  const schematic::Size size{3, 2, 5};
  for (int rot = 0; rot < 4; rot++)
    for (int m = 0; m < 4; m++) {
      const schematic::Transform t{rot, bool(m & 1), bool(m & 2)};
      for (int x = 0; x < size.x; x++)
        for (int z = 0; z < size.z; z++) {
          const auto cell = schematic::toPlaced(x, 1, z, size, t);
          const auto point = schematic::toPlacedPoint(x + 0.5, 1, z + 0.5, size, t);
          CHECK((point[0] == cell.x + 0.5 && point[1] == 1 && point[2] == cell.z + 0.5));
        }
    }
}

static void testKeepNearest() {
  std::vector<schematic::Vec3i> cells;
  for (int y = 0; y < 40; y++) // the bottom layers first, as the cells are gathered
    for (int z = 0; z < 20; z++)
      for (int x = 0; x < 20; x++) cells.push_back({x, y - 64, z});
  auto near = cells;
  schematic::keepNearest(near, 500, {10, -30, 10});
  CHECK(near.size() == 500);
  int far = 0, left = INT32_MAX;
  const auto d2 = [](const schematic::Vec3i &c) { return (c.x - 10) * (c.x - 10) + (c.y + 30) * (c.y + 30) + (c.z - 10) * (c.z - 10); };
  std::set<std::tuple<int, int, int>> kept;
  for (const auto &c : near) kept.insert({c.x, c.y, c.z}), far = std::max(far, d2(c));
  for (const auto &c : cells)
    if (!kept.count({c.x, c.y, c.z})) left = std::min(left, d2(c));
  CHECK(kept.size() == 500 && far <= left);
  schematic::keepNearest(near, 500, {0, 0, 0});
  CHECK(near.size() == 500);
  schematic::keepNearest(near, 0, {0, 0, 0});
  CHECK(near.empty());
}

/** 完整结构 is checked wherever the player is: a projection placed in another world may be 100 000 blocks away. */
static void testFarProjection() {
  schematic::Placement p;
  p.origin = {-41542, 64, 100};
  p.transform.rot = 1; // 3 x 2 x 5 turned: 5 along x, 3 along z
  const schematic::Size size{3, 2, 5};
  CHECK(schematic::distanceTo(p, size, -41542, 64, 100) == 0);
  CHECK(schematic::distanceTo(p, size, -41537, 66, 103) == 0);
  CHECK(schematic::distanceTo(p, size, -41536, 65, 101) == 1);
  CHECK(schematic::distanceTo(p, size, -41545, 60, 101) == 5);
  CHECK(std::abs(schematic::distanceTo(p, size, 0, 65, 101) - 41537) < 0.001);
  CHECK(schematic::distanceTo(p, size, 3e7, 65, 101) > 3e7);

  CHECK(render::detailLevel(0) == 0 && render::detailLevel(9) == 0);
  CHECK(render::detailLevel(10) == 1 && render::detailLevel(50) == 2 && render::detailLevel(197) == 3);
  for (const double far : {32768.0, 32769.0, 46341.0, 41542.33, 3e7}) { // past 32768 it once read past the table
    const auto level = render::detailLevel(far * far);
    CHECK(level + 1 == std::size(render::kDetailLevels) && render::kDetailLevels[level] == 1);
  }
  CHECK(render::detailLevel(HUGE_VAL) + 1 == std::size(render::kDetailLevels));
}

/** What sticks out of the world is not shown, whatever the layer settings. */
static void testWorldHeight() {
  using schematic::LayerMode;
  schematic::Placement p;
  p.origin = {0, 316, 0};
  CHECK(schematic::layerShown(p, 0) && schematic::layerShown(p, 9) && schematic::layerShown(p, 100000)); // height not known: all
  CHECK((schematic::shownLayers(p, 10) == std::pair{0, 9}));
  p.bottom = -64, p.top = 320;
  CHECK(schematic::layerShown(p, 3) && !schematic::layerShown(p, 4) && !schematic::layerShown(p, 9));
  CHECK((schematic::shownLayers(p, 10) == std::pair{0, 3}));
  p.origin.y = -70;
  CHECK(!schematic::layerShown(p, 0) && !schematic::layerShown(p, 5) && schematic::layerShown(p, 6));
  CHECK((schematic::shownLayers(p, 10) == std::pair{6, 9}));
  p.layerMode = LayerMode::Single, p.layer = 5;
  CHECK(!schematic::layerShown(p, 5) && !schematic::layerShown(p, 6));
  CHECK(schematic::shownLayers(p, 10).first > schematic::shownLayers(p, 10).second);
  p.layer = 6;
  CHECK(schematic::layerShown(p, 6) && !schematic::layerShown(p, 7) && (schematic::shownLayers(p, 10) == std::pair{6, 6}));
  p.layerMode = LayerMode::Below, p.layer = 7;
  CHECK(!schematic::layerShown(p, 5) && schematic::layerShown(p, 6) && schematic::layerShown(p, 7) && !schematic::layerShown(p, 8));
  CHECK((schematic::shownLayers(p, 10) == std::pair{6, 7}));
  p.origin.y = 2000; // far above: nothing
  CHECK(!schematic::layerShown(p, 0) && schematic::shownLayers(p, 10).first > schematic::shownLayers(p, 10).second);
  // Every layer is either in shownLayers or not shown.
  for (const int y : {-100, -68, -64, 0, 311, 316, 319, 320, 400})
    for (const auto mode : {LayerMode::All, LayerMode::Single, LayerMode::Below})
      for (int layer = 0; layer < 10; layer++) {
        p.origin.y = y, p.layerMode = mode, p.layer = layer;
        const auto [first, last] = schematic::shownLayers(p, 10);
        for (int l = 0; l < 10; l++) CHECK(schematic::layerShown(p, l) == (l >= first && l <= last));
      }
}

static void testTransforms() {
  const schematic::Size size{3, 2, 5};
  for (int rot = 0; rot < 4; rot++)
    for (int m = 0; m < 4; m++) {
      schematic::Transform t{rot, bool(m & 1), bool(m & 2)};
      auto fp = schematic::footprint(size, rot);
      int seen = 0;
      for (int x = 0; x < size.x; x++)
        for (int y = 0; y < size.y; y++)
          for (int z = 0; z < size.z; z++) {
            auto p = schematic::toPlaced(x, y, z, size, t);
            CHECK(p.x >= 0 && p.x < fp.x && p.z >= 0 && p.z < fp.z);
            auto back = schematic::toLocal(p.x, p.y, p.z, size, t);
            CHECK(back && back->x == x && back->y == y && back->z == z);
            seen++;
          }
      CHECK(seen == size.x * size.y * size.z);
      CHECK(!schematic::toLocal(-1, 0, 0, size, t));
      CHECK(!schematic::toLocal(fp.x, 0, 0, size, t));
    }
  // A quarter turn clockwise sends +X to +Z.
  schematic::Transform q{1, false, false};
  auto a = schematic::toPlaced(0, 0, 0, size, q);
  auto b = schematic::toPlaced(1, 0, 0, size, q);
  CHECK(b.z - a.z == 1 && b.x == a.x);
}

static void testStates() {
  using schematic::StateMap;
  StateMap stairs{{"weirdo_direction", 0}, {"upside_down_bit", 1}};   // east
  StateMap card{{"minecraft:cardinal_direction", std::string("north")}};
  StateMap log{{"pillar_axis", std::string("x")}};
  StateMap sign{{"ground_sign_direction", 0}};                        // south
  StateMap facing{{"facing_direction", 2}};                           // north

  schematic::Transform r1{1, false, false};
  CHECK(std::get<std::int32_t>(schematic::transformStates(stairs, r1).at("weirdo_direction")) == 2); // east -> south
  CHECK(std::get<std::int32_t>(schematic::transformStates(stairs, r1).at("upside_down_bit")) == 1);
  CHECK(std::get<std::string>(schematic::transformStates(card, r1).at("minecraft:cardinal_direction")) == "east");
  CHECK(std::get<std::string>(schematic::transformStates(log, r1).at("pillar_axis")) == "z");
  CHECK(std::get<std::int32_t>(schematic::transformStates(sign, r1).at("ground_sign_direction")) == 4); // west
  CHECK(std::get<std::int32_t>(schematic::transformStates(facing, r1).at("facing_direction")) == 5);    // east

  schematic::Transform mx{0, true, false};
  CHECK(std::get<std::int32_t>(schematic::transformStates(stairs, mx).at("weirdo_direction")) == 1); // east -> west
  CHECK(std::get<std::string>(schematic::transformStates(card, mx).at("minecraft:cardinal_direction")) == "north");
  schematic::Transform mz{0, false, true};
  CHECK(std::get<std::string>(schematic::transformStates(card, mz).at("minecraft:cardinal_direction")) == "south");
  CHECK(std::get<std::int32_t>(schematic::transformStates(sign, mz).at("ground_sign_direction")) == 8);

  // Rails: straight ones swap axes on odd turns, slopes and curves turn with the placement.
  auto rail = [](int v, const schematic::Transform &t) {
    return std::get<std::int32_t>(schematic::transformStates({{"rail_direction", v}}, t).at("rail_direction"));
  };
  CHECK(rail(0, r1) == 1 && rail(1, r1) == 0);
  CHECK(rail(4, r1) == 2 && rail(2, r1) == 5 && rail(5, r1) == 3 && rail(3, r1) == 4); // rising N->E->S->W
  CHECK(rail(6, r1) == 7 && rail(7, r1) == 8 && rail(8, r1) == 9 && rail(9, r1) == 6); // SE -> SW -> NW -> NE
  CHECK(rail(2, mx) == 3 && rail(6, mx) == 7 && rail(9, mx) == 8 && rail(0, mx) == 0);
  CHECK(rail(4, mz) == 5 && rail(6, mz) == 9 && rail(8, mz) == 7);
  for (int v = 0; v < 10; v++) {
    int w = v;
    for (int i = 0; i < 4; i++) w = rail(w, r1);
    CHECK(w == v);
  }

  // Four quarter turns are the identity.
  StateMap s = stairs;
  for (int i = 0; i < 4; i++) s = schematic::transformStates(s, r1);
  CHECK(s == stairs);
}

static void testProjection() {
  render::Camera cam;
  cam.eye = {0, 0, 0};
  cam.width = 1000;
  cam.height = 500;
  cam.fovYDeg = 90;
  {
    render::Projector p(cam);
    // A unit square straight ahead: four corners around the centre.
    auto sq = p.polygon({{-1, -1, 10}, {1, -1, 10}, {1, 1, 10}, {-1, 1, 10}});
    CHECK(sq.size() == 4);
    for (const auto &v : sq) CHECK(std::fabs(v[0] - 500) <= 26 && std::fabs(v[1] - 250) <= 26);
    // Wholly behind: nothing.
    CHECK(p.polygon({{-1, -1, -5}, {1, -1, -5}, {1, 1, -5}}).empty());
    // A floor quad running from behind the eye to far ahead: cut at the near plane, kept inside the margin.
    auto floor = p.polygon({{-50, -1, -20}, {50, -1, -20}, {50, -1, 80}, {-50, -1, 80}}, 64);
    CHECK(floor.size() >= 3);
    for (const auto &v : floor)
      CHECK(v[0] >= -64.01f && v[0] <= 1064.01f && v[1] >= -64.01f && v[1] <= 564.01f);
  }
  {
    render::Projector p(cam); // yaw 0 looks to +Z
    auto c = p.point({0, 0, 10});
    CHECK(c && std::fabs((*c)[0] - 500) < 1e-3 && std::fabs((*c)[1] - 250) < 1e-3);
    CHECK(!p.point({0, 0, -10}));
    auto r = p.point({-10, 0, 10}); // facing south, west (-X) is on the right
    CHECK(r && (*r)[0] > 500);
    auto u = p.point({0, 5, 10});
    CHECK(u && (*u)[1] < 250 && std::fabs((*u)[1] - 125) < 1e-3); // 45° half-fov: y=5 at z=10 is half way up
  }
  {
    cam.yawDeg = 90; // looks to -X
    render::Projector p(cam);
    auto c = p.point({-10, 0, 0});
    CHECK(c && std::fabs((*c)[0] - 500) < 1e-3);
  }
  {
    cam.yawDeg = 0;
    cam.pitchDeg = 90; // straight down
    render::Projector p(cam);
    auto c = p.point({0, -10, 0});
    CHECK(c && std::fabs((*c)[0] - 500) < 1e-3 && std::fabs((*c)[1] - 250) < 1e-3);
  }
  {
    cam.pitchDeg = 0;
    render::Projector p(cam);
    // Segment crossing the near plane is cut, and the visible half is clipped to the screen.
    auto l = p.segment({0, 0, -5}, {0, 0, 5});
    CHECK(l.has_value());
    auto off = p.segment({1000, 0, 1}, {2000, 0, 1});
    CHECK(!off.has_value());
    auto e = render::boxEdges({0, 0, 0}, {1, 1, 1});
    int len1 = 0;
    for (auto &edge : e) {
      double d = std::fabs(edge[0].x - edge[1].x) + std::fabs(edge[0].y - edge[1].y) + std::fabs(edge[0].z - edge[1].z);
      if (std::fabs(d - 1) < 1e-9) len1++;
    }
    CHECK(len1 == 12);
  }
}

static void testCameraScan() {
  // Fake object: noise, then a camera block at 0x1a4, then noise.
  std::vector<std::uint8_t> mem(0x400);
  for (std::size_t i = 0; i < mem.size(); i++) mem[i] = std::uint8_t(i * 37 + 11);
  const float s2 = std::sqrt(0.5f);
  const float block[16] = {-s2, 0, s2, 0, 1, 0, -s2, 0, -s2, 120.5f, 70.62f, -33.25f, 2.1667f, 1.2217f, 0.025f, 2500.0f};
  std::memcpy(mem.data() + 0x1a4, block, sizeof(block));
  auto found = game::scanCameraBlocks(mem.data(), mem.size());
  CHECK(found.size() == 1);
  CHECK(!found.empty() && found[0].offset == 0x1a4);
  CHECK(!found.empty() && std::fabs(found[0].position[1] - 70.62f) < 1e-4 && std::fabs(found[0].fov - 1.2217f) < 1e-5);
  game::CameraBlock b;
  CHECK(game::readCameraBlock(mem.data(), mem.size(), 0x1a4, b));
  CHECK(!game::readCameraBlock(mem.data(), mem.size(), 0x1a8, b));
  CHECK(!game::readCameraBlock(mem.data(), mem.size(), 0x3f0, b)); // past the end

  // The looser scans find the basis and a rotation matrix.
  auto triples = game::scanOrthonormalTriples(mem.data(), mem.size());
  CHECK(triples.size() == 1 && triples[0] == 0x1a4);
  std::vector<std::uint8_t> mm(0x200, 0x55);
  const float mat[16] = {-s2, 0, s2, 0, 0, 1, 0, 0, -s2, 0, -s2, 0, 10, 20, 30, 1};
  std::memcpy(mm.data() + 0x40, mat, sizeof(mat));
  auto mats = game::scanRotationMatrices(mm.data(), mm.size());
  CHECK(mats.size() == 1 && mats[0] == 0x40);

  // The 1.26 Android layout: right, up, forward, position (values from a real game), no projection values.
  {
    std::vector<std::uint8_t> m2(0x900, 0);
    for (std::size_t i = 0; i < 0x400; i++) m2[i] = std::uint8_t(i * 37 + 11);
    const float n = 1.0f / std::sqrt(0.97f * 0.97f + 0.25f * 0.25f);
    const float basis[13] = {0.97f * n, 0, 0.25f * n, -0.25f * n, 0, 0.97f * n, 0, 1, 0, -41.54f, 92.62f, 176.83f, 0};
    std::memcpy(m2.data() + 0x818, basis, sizeof(basis));
    auto bases = game::scanCameraBases(m2.data(), m2.size());
    CHECK(bases.size() == 1 && bases[0].offset == 0x818 && std::fabs(bases[0].position[2] - 176.83f) < 1e-3);
    CHECK(game::scanCameraBlocks(m2.data(), m2.size()).empty());
    // Axis-aligned views are skipped by the scan but accepted once the offset is known.
    const float axes[12] = {1, 0, 0, 0, 1, 0, 0, 0, -1, 5, 70, 5};
    std::memcpy(m2.data() + 0x818, axes, sizeof(axes));
    game::CameraBlock cb;
    CHECK(game::scanCameraBases(m2.data(), m2.size()).empty());
    CHECK(game::readCameraBasis(m2.data(), m2.size(), 0x818, cb) && cb.forward[2] == -1);
    // A bare rotation matrix (position 0) is not a camera.
    std::vector<std::uint8_t> rot(0x100, 0);
    const float r12[12] = {0.6f, 0, 0.8f, 0, 1, 0, -0.8f, 0, 0.6f, 0, 0, 0};
    std::memcpy(rot.data() + 0x20, r12, sizeof(r12));
    CHECK(game::scanCameraBases(rot.data(), rot.size()).empty());

    // Projection matrices: OpenGL column-major, its transpose, with jitter; fov 70 deg, aspect 1.6.
    const float f = 1.0f / std::tan(35.0f * 3.14159265f / 180.0f), asp = 1.6f, zn = 0.025f, zf = 2500.0f;
    const float gl[16] = {f / asp, 0, 0, 0, 0, f, 0, 0, 0.001f, -0.002f, -(zf + zn) / (zf - zn), -1,
                          0, 0, -2 * zf * zn / (zf - zn), 0};
    float row[16];
    for (int i = 0; i < 4; i++)
      for (int j = 0; j < 4; j++) row[i * 4 + j] = gl[j * 4 + i];
    std::vector<std::uint8_t> pm(0x300);
    for (std::size_t i = 0; i < pm.size(); i++) pm[i] = std::uint8_t(i * 53 + 7);
    std::memcpy(pm.data() + 0x44, gl, sizeof(gl));
    std::memcpy(pm.data() + 0x1c0, row, sizeof(row));
    auto projs = game::scanProjectionMatrices(pm.data(), pm.size());
    CHECK(projs.size() == 2);
    for (const auto &p : projs) {
      CHECK(p.offset == 0x44 || p.offset == 0x1c0);
      CHECK(std::fabs(p.fovY * 180.0f / 3.14159265f - 70.0f) < 0.01f && std::fabs(p.aspect - 1.6f) < 1e-4f);
    }
    game::ProjectionInfo pi;
    CHECK(game::readProjectionMatrix(pm.data(), pm.size(), 0x44, pi));
    CHECK(!game::readProjectionMatrix(pm.data(), pm.size(), 0x48, pi));
    // The identity and rotation matrices are not projections.
    std::vector<std::uint8_t> id(0x40, 0);
    const float ident[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    std::memcpy(id.data(), ident, sizeof(ident));
    CHECK(game::scanProjectionMatrices(id.data(), id.size()).empty());
  }

  // An all-zero region has no camera.
  std::vector<std::uint8_t> zeros(0x200);
  CHECK(game::scanCameraBlocks(zeros.data(), zeros.size()).empty());

  // The forward-vector camera agrees with the yaw/pitch one.
  render::Camera a;
  a.eye = {1, 2, 3};
  a.yawDeg = 30;
  a.pitchDeg = 20;
  a.width = 800;
  a.height = 600;
  render::Camera b2 = a;
  b2.useForward = true;
  const double yr = 30 * 3.14159265358979 / 180, pr = 20 * 3.14159265358979 / 180;
  b2.forward = {-std::sin(yr) * std::cos(pr), -std::sin(pr), std::cos(yr) * std::cos(pr)};
  render::Projector pa(a), pb(b2);
  for (render::Vec3 p : {render::Vec3{0, 0, 10}, render::Vec3{-5, 1, 8}, render::Vec3{3, -2, 12}}) {
    auto qa = pa.point(p), qb = pb.point(p);
    CHECK(qa.has_value() == qb.has_value());
    if (qa && qb) CHECK(std::fabs((*qa)[0] - (*qb)[0]) < 1e-3 && std::fabs((*qa)[1] - (*qb)[1]) < 1e-3);
  }
}

/** The preview in the corner: all of the structure, whatever its size, in no more lines than there is room for. */
static void testPreviewModel() {
  using Cells = std::vector<std::array<int, 3>>;
  const auto model = [](std::array<int, 3> size, const std::function<bool(int, int, int)> &block, std::size_t most) {
    const auto at = [&](int x, int y, int z) {
      return x >= 0 && y >= 0 && z >= 0 && x < size[0] && y < size[1] && z < size[2] && block(x, y, z);
    };
    Cells free; // with a side that is open, as the mod keeps them
    for (int x = 0; x < size[0]; x++)
      for (int y = 0; y < size[1]; y++)
        for (int z = 0; z < size[2]; z++)
          if (at(x, y, z) && !(at(x - 1, y, z) && at(x + 1, y, z) && at(x, y - 1, z) && at(x, y + 1, z) && at(x, y, z - 1) && at(x, y, z + 1)))
            free.push_back({x, y, z});
    return render::previewModel(free, size, at, most);
  };
  const auto seen = [](const render::PreviewModel &m, render::Vec3 eye) {
    return std::count_if(m.edges.begin(), m.edges.end(), [&](const auto &e) { return e.seenFrom(eye); });
  };
  const auto all = [](int, int, int) { return true; };
  const auto one = model({1, 1, 1}, all, 100);
  CHECK((one.lump == 1 && one.edges.size() == 12 && seen(one, {5, 5, 5}) == 9 && seen(one, {5, 0.5, 0.5}) == 4));
  CHECK(model({2, 2, 2}, all, 100).edges.size() == 24); // every block to be seen: a line across each side both ways
  const auto big = model({40, 30, 50}, all, 100);
  CHECK((big.lump == 1 && big.edges.size() == 12)); // no block of a bigger one
  CHECK(model({40, 40, 40}, [](int x, int y, int) { return x < 20 || y < 20; }, 100).edges.size() == 18); // where it bends
  const auto holes = [](int x, int y, int z) { return (x * 7 + y * 3 + z * 5) % 4 != 0; };
  const auto rough = model({60, 45, 50}, holes, 2500);
  double hi[3] = {}, lo[3] = {99, 99, 99};
  for (const auto &e : rough.edges)
    for (const auto &v : {e.a, e.b}) {
      const double p[3] = {v.x, v.y, v.z};
      for (int i = 0; i < 3; i++) hi[i] = std::max(hi[i], p[i]), lo[i] = std::min(lo[i], p[i]);
    }
  CHECK((rough.lump > 1 && rough.edges.size() <= 2500 && rough.edges.size() >= 12));
  CHECK((lo[0] == 0 && lo[1] == 0 && lo[2] == 0 && hi[0] == 60 && hi[1] == 45 && hi[2] == 50)); // to its last block
  const auto scattered = model({300, 60, 300}, [](int x, int y, int z) { return (x * 31 + y * 17 + z * 7) % 40 == 0; }, 2500);
  CHECK((scattered.lump > 1 && !scattered.edges.empty() && scattered.edges.size() <= 2500));
  CHECK(model({3, 3, 3}, [](int, int, int) { return false; }, 100).edges.empty());
}

static void testBlockForItem() {
  const std::vector<std::string> all{
      "minecraft:oak_planks", "minecraft:oak_slab", "minecraft:oak_double_slab", "minecraft:birch_slab",
      "minecraft:birch_double_slab", "minecraft:water", "minecraft:flowing_water", "minecraft:bubble_column",
      "minecraft:lava", "minecraft:flowing_lava", "minecraft:powered_repeater", "minecraft:unpowered_repeater",
      "minecraft:powered_comparator", "minecraft:unpowered_comparator", "minecraft:redstone_lamp",
      "minecraft:lit_redstone_lamp", "minecraft:redstone_wire", "minecraft:standing_sign", "minecraft:wall_sign",
      "minecraft:acacia_standing_sign", "minecraft:acacia_wall_sign", "minecraft:standing_banner", "minecraft:wall_banner",
      "minecraft:wheat", "minecraft:barrier", "minecraft:powered_rail", "minecraft:golden_rail", "addon:thing"};
  const auto to = [&](const char *item, const char *from = "minecraft:oak_planks") {
    return schematic::blockForItem(std::string(item).find(':') == std::string::npos ? "minecraft:" + std::string(item) : item, from, all);
  };
  CHECK(to("oak_slab") == "minecraft:oak_slab" && to("birch_slab", "minecraft:oak_double_slab") == "minecraft:birch_double_slab");
  CHECK(to("birch_slab", "minecraft:oak_slab") == "minecraft:birch_slab");
  CHECK(to("water_bucket") == "minecraft:water" && to("lava_bucket") == "minecraft:lava");
  CHECK(to("repeater") == "minecraft:unpowered_repeater" && to("comparator") == "minecraft:unpowered_comparator");
  CHECK(to("redstone_lamp") == "minecraft:redstone_lamp" && to("redstone") == "minecraft:redstone_wire");
  CHECK(to("oak_sign") == "minecraft:standing_sign" && to("oak_sign", "minecraft:acacia_wall_sign") == "minecraft:wall_sign");
  CHECK(to("acacia_sign", "minecraft:wall_sign") == "minecraft:acacia_wall_sign" && to("banner") == "minecraft:standing_banner");
  CHECK(to("wheat").empty() && to("wheat_seeds") == "minecraft:wheat" && to("barrier") == "minecraft:barrier");
  CHECK(to("golden_rail") == "minecraft:golden_rail" && to("addon:thing") == "addon:thing" && to("diamond").empty());
  CHECK(schematic::blockForItem("", "minecraft:stone", all).empty());
}

static void testMaterials() {
  schematic::McStructure s;
  s.size = {2, 2, 1};
  auto spec = [](std::string name, std::initializer_list<std::pair<const char *, int>> st = {}) {
    schematic::BlockSpec b;
    b.name = std::move(name);
    for (auto &[k, v] : st) b.states[k] = v;
    return b;
  };
  s.palette = {spec("minecraft:air"),
               spec("minecraft:oak_door", {{"upper_block_bit", 0}}),
               spec("minecraft:oak_door", {{"upper_block_bit", 1}}),
               spec("minecraft:oak_double_slab"),
               spec("minecraft:double_stone_block_slab")};
  // index = (x*sy + y)*sz + z: (0,0) door bottom, (0,1) door top, (1,0) oak double slab, (1,1) stone double slab
  s.blocks = {1, 2, 3, 4};
  auto m = schematic::countMaterials(s, 0, 1);
  CHECK(m.size() == 3);
  auto find = [&](const std::string &n) {
    for (auto &l : m)
      if (l.name == n) return l.count;
    return std::int64_t(-1);
  };
  CHECK(find("minecraft:oak_door") == 1);
  CHECK(find("minecraft:oak_slab") == 2);
  CHECK(find("minecraft:stone_block_slab") == 2);
  auto bottom = schematic::countMaterials(s, 0, 0);
  CHECK(bottom.size() == 2 && bottom[0].name == "minecraft:oak_slab");
  { // the palette with blocks replaced (替换方块): counted as the new ones
    auto replaced = s.palette;
    replaced[4] = spec("minecraft:stone_bricks");
    auto r = schematic::countMaterials(s, 0, 1, &replaced);
    std::int64_t bricks = 0, stoneSlabs = 0;
    for (auto &l : r) {
      if (l.name == "minecraft:stone_bricks") bricks = l.count;
      if (l.name == "minecraft:stone_block_slab") stoneSlabs = l.count;
    }
    CHECK(bricks == 1 && stoneSlabs == 0);
    std::vector<schematic::BlockSpec> wrongSize(2);
    CHECK(schematic::countMaterials(s, 0, 1, &wrongSize).size() == 3); // not this structure's: its own palette
  }
  CHECK(schematic::stacksText(5) == "5");
  CHECK(schematic::stacksText(64) == "1 组");
  CHECK(schematic::stacksText(1234) == "19 组 + 18");
  CHECK(schematic::stacksText(1728) == "1 潜影盒");
  CHECK(schematic::stacksText(1728 + 3 * 64 + 18) == "1 潜影盒 + 3 组 + 18");
  CHECK(schematic::stacksText(2 * 1728 + 5) == "2 潜影盒 + 5");
  CHECK(schematic::stacksText(40, 16) == "2 组 + 8");
  CHECK(schematic::stacksText(432, 16) == "1 潜影盒");
  CHECK(schematic::stacksText(20, 1) == "20");
  CHECK(schematic::stacksText(30, 1) == "1 潜影盒 + 3");
  CHECK(schematic::stackSize("minecraft:water_bucket") == 1 && schematic::stackSize("minecraft:oak_sign") == 16);
  CHECK(schematic::stackSize("minecraft:stone") == 64);

  // Waterlogged: the second layer holds water under a slab and a door; a bucket each, not under air.
  s.palette.push_back(spec("minecraft:water", {{"liquid_depth", 0}}));
  s.palette.push_back(spec("minecraft:flowing_water", {{"liquid_depth", 2}}));
  s.waterLayer = {5, 6, 5, -1};
  CHECK(schematic::waterIn(s, 0, 0, 0) == 5 && schematic::waterIn(s, 1, 0, 0) == 5);
  CHECK(schematic::waterIn(s, 0, 1, 0) == -1 && schematic::waterIn(s, 1, 1, 0) == -1);
  auto wet = schematic::countMaterials(s, 0, 1);
  std::int64_t buckets = 0;
  for (auto &l : wet)
    if (l.name == "minecraft:water_bucket") buckets = l.count;
  CHECK(buckets == 2);
  s.palette.push_back(spec("minecraft:bubble_column", {{"drag_down", 0}}));
  s.blocks[2] = 7; // a bubble column is still water itself: placed as water, no second layer
  CHECK(schematic::waterIn(s, 1, 0, 0) == -1);
  s.blocks[2] = 5; // water itself does not
  CHECK(schematic::waterIn(s, 1, 0, 0) == -1);
  s.blocks[0] = 0; // air does not hold water
  CHECK(schematic::waterIn(s, 0, 0, 0) == -1);
}

static void testVerify() {
  using schematic::CellStatus;
  schematic::BlockSpec stairs;
  stairs.name = "minecraft:oak_stairs";
  stairs.states["weirdo_direction"] = 2;
  stairs.states["upside_down_bit"] = 0;
  schematic::StateMap good{{"weirdo_direction", 2}, {"upside_down_bit", 0}};
  schematic::StateMap turned{{"weirdo_direction", 3}, {"upside_down_bit", 0}};
  CHECK(schematic::compareBlock(stairs, "minecraft:oak_stairs", good) == CellStatus::Correct);
  CHECK(schematic::compareBlock(stairs, "minecraft:oak_stairs", turned) == CellStatus::WrongState);
  CHECK(schematic::compareBlock(stairs, "minecraft:stone", {}) == CellStatus::WrongBlock);
  CHECK(schematic::compareBlock(stairs, "minecraft:air", {}) == CellStatus::Missing);
  // A running machine: power, lit, locked hoppers and powered rails are not mistakes; the direction still is.
  {
    using schematic::BlockSpec;
    using schematic::StateMap;
    const BlockSpec rep{"minecraft:powered_repeater",
                        {{"minecraft:cardinal_direction", std::string("north")}, {"repeater_delay", 1}}};
    CHECK(schematic::compareBlock(rep, "minecraft:unpowered_repeater",
                                  {{"minecraft:cardinal_direction", std::string("north")}, {"repeater_delay", 1}}) ==
          CellStatus::Correct);
    CHECK(schematic::compareBlock(rep, "minecraft:unpowered_repeater",
                                  {{"minecraft:cardinal_direction", std::string("south")}, {"repeater_delay", 1}}) ==
          CellStatus::WrongState);
    CHECK(schematic::compareBlock({"minecraft:redstone_torch", {}}, "minecraft:unlit_redstone_torch", {}) ==
          CellStatus::Correct);
    CHECK(schematic::compareBlock({"minecraft:lit_furnace", {}}, "minecraft:furnace", {}) == CellStatus::Correct);
    CHECK(schematic::compareBlock({"minecraft:carved_pumpkin", {}}, "minecraft:lit_pumpkin", {}) ==
          CellStatus::WrongBlock); // a jack o'lantern is another block
    CHECK(schematic::compareBlock({"minecraft:daylight_detector", {}}, "minecraft:daylight_detector_inverted", {}) ==
          CellStatus::WrongState); // the same block clicked once: placed with the same item, set by easy place's fix
    CHECK(schematic::compareBlock({"minecraft:hopper", StateMap{{"facing_direction", 2}, {"toggle_bit", 0}}},
                                  "minecraft:hopper", StateMap{{"facing_direction", 2}, {"toggle_bit", 1}}) ==
          CellStatus::Correct);
    CHECK(schematic::compareBlock({"minecraft:golden_rail", StateMap{{"rail_direction", 0}, {"rail_data_bit", 1}}},
                                  "minecraft:golden_rail", StateMap{{"rail_direction", 0}, {"rail_data_bit", 0}}) ==
          CellStatus::Correct);
    CHECK(schematic::compareBlock({"minecraft:redstone_wire", StateMap{{"redstone_signal", 15}}},
                                  "minecraft:redstone_wire", StateMap{{"redstone_signal", 0}}) == CellStatus::Correct);
    CHECK(schematic::compareBlock(
              {"minecraft:observer", {{"minecraft:facing_direction", std::string("up")}, {"powered_bit", 1}}},
              "minecraft:observer", {{"minecraft:facing_direction", std::string("up")}, {"powered_bit", 0}}) ==
          CellStatus::Correct);
  }
  CHECK(schematic::compareBlock(stairs, "minecraft:water", {}) == CellStatus::Missing);
  schematic::BlockSpec air;
  air.name = "minecraft:air";
  CHECK(schematic::compareBlock(air, "minecraft:short_grass", {}) == CellStatus::Correct);
  CHECK(schematic::compareBlock(air, "minecraft:dirt", {}) == CellStatus::Extra);
  schematic::BlockSpec leaves;
  leaves.name = "minecraft:oak_leaves";
  leaves.states["persistent_bit"] = 1;
  CHECK(schematic::compareBlock(leaves, "minecraft:oak_leaves", {{"persistent_bit", 0}}) == CellStatus::Correct);
  // Still water and lava are built with buckets: air there is missing, flowing water too.
  schematic::BlockSpec water{"minecraft:water", {{"liquid_depth", 0}}};
  CHECK(schematic::isLiquidSource(water) && schematic::isLiquidSource({"minecraft:lava", {}}));
  CHECK(!schematic::isLiquidSource({"minecraft:flowing_water", {{"liquid_depth", 3}}}));
  CHECK(schematic::compareBlock(water, "minecraft:air", {}) == CellStatus::Missing);
  CHECK(schematic::compareBlock(water, "minecraft:water", {{"liquid_depth", 0}}) == CellStatus::Correct);
  CHECK(schematic::compareBlock(water, "minecraft:flowing_water", {{"liquid_depth", 0}}) == CellStatus::Correct);
  CHECK(schematic::compareBlock(water, "minecraft:flowing_water", {{"liquid_depth", 2}}) == CellStatus::Missing);
  CHECK(schematic::compareBlock(water, "minecraft:lava", {{"liquid_depth", 0}}) == CellStatus::Missing);
  CHECK(schematic::compareBlock(water, "minecraft:stone", {}) == CellStatus::WrongBlock);
  // Bubble columns: still water is enough (the game turns it into the column over soul sand or magma).
  schematic::BlockSpec column{"minecraft:bubble_column", {{"drag_down", 1}}};
  CHECK(schematic::compareBlock(column, "minecraft:bubble_column", {{"drag_down", 0}}) == CellStatus::Correct);
  CHECK(schematic::compareBlock(column, "minecraft:water", {{"liquid_depth", 0}}) == CellStatus::Correct);
  CHECK(schematic::compareBlock(column, "minecraft:flowing_water", {{"liquid_depth", 3}}) == CellStatus::Missing);
  CHECK(schematic::compareBlock(column, "minecraft:air", {}) == CellStatus::Missing);
  CHECK(schematic::compareBlock(column, "minecraft:stone", {}) == CellStatus::WrongBlock);
  CHECK(schematic::compareBlock(water, "minecraft:bubble_column", {{"drag_down", 0}}) == CellStatus::Correct);
  CHECK(schematic::heldItemFor(column).first == "minecraft:water_bucket");
  // Flowing liquid in the structure: whatever flows there, nothing to place.
  CHECK(schematic::compareBlock({"minecraft:flowing_water", {{"liquid_depth", 3}}}, "minecraft:air", {}) ==
        CellStatus::Correct);
}

// Stand-ins with the game's RTTI names, for the NBT reader.
struct CompoundTag { virtual ~CompoundTag() = default; };
struct ListTag { virtual ~ListTag() = default; };
struct StringTag { virtual ~StringTag() = default; };
struct ByteTag { virtual ~ByteTag() = default; };

static void testItemNbt() {
  auto vptrOf = [](const auto &o) { std::uint64_t v; std::memcpy(&v, &o, 8); return v; };
  const CompoundTag compound;
  const ListTag list;
  const StringTag string;
  const ByteTag byte;
  // libc++ layouts: a map node is left, right, parent, colour, key (std::string), value (the Tag, in a variant).
  struct Node { std::uint64_t w[14]{}; };
  struct Object { std::uint64_t w[4]{}; };
  auto shortString = [](std::uint64_t *at, const char *text) {
    auto *b = reinterpret_cast<unsigned char *>(at);
    const auto n = std::strlen(text);
    b[0] = static_cast<unsigned char>(n << 1);
    std::memcpy(b + 1, text, n + 1);
  };
  auto key = [&](Node &node, const char *k) { shortString(&node.w[4], k); };
  auto makeCompound = [&](Object &o, Node *root, int size) {
    o.w[0] = vptrOf(compound);
    o.w[2] = reinterpret_cast<std::uint64_t>(root);
    o.w[3] = std::uint64_t(size);
  };
  // Two shulker entries: 30 stone, 12 oak planks (names with and without the namespace).
  Node name[2], count[2];
  Object entry[2];
  const char *names[] = {"minecraft:stone", "oak_planks"};
  const unsigned char counts[] = {30, 12};
  for (int i = 0; i < 2; i++) {
    key(name[i], "Name");
    name[i].w[7] = vptrOf(string);
    shortString(&name[i].w[8], names[i]);
    key(count[i], "Count");
    count[i].w[7] = vptrOf(byte);
    reinterpret_cast<unsigned char *>(&count[i].w[8])[0] = counts[i];
    name[i].w[0] = reinterpret_cast<std::uint64_t>(&count[i]); // Count < Name: the left child
    makeCompound(entry[i], &name[i], 2);
  }
  std::uint64_t pointers[2] = {reinterpret_cast<std::uint64_t>(&entry[0]), reinterpret_cast<std::uint64_t>(&entry[1])};
  Node items;
  key(items, "Items");
  items.w[7] = vptrOf(list);
  items.w[8] = reinterpret_cast<std::uint64_t>(&pointers[0]);
  items.w[9] = reinterpret_cast<std::uint64_t>(&pointers[2]);
  Object user;
  makeCompound(user, &items, 1);

  game::ReadableMap map;
  map.load();
  std::unordered_map<std::string, int> got;
  CHECK(game::addContainedItems(map, reinterpret_cast<std::uintptr_t>(&user), got) == 2);
  CHECK(got["minecraft:stone"] == 30 && got["minecraft:oak_planks"] == 12);
  // Not a CompoundTag, or no "Items": nothing.
  CHECK(game::addContainedItems(map, reinterpret_cast<std::uintptr_t>(&entry[0]) + 8, got) == 0);
  CHECK(game::addContainedItems(map, reinterpret_cast<std::uintptr_t>(&entry[0]), got) == 0);
  CHECK(got.size() == 2);
}

static void testMemory() {
  game::ReadableMap map;
  map.load();
  alignas(8) std::uint8_t shortStr[24] = {};
  shortStr[0] = 5 << 1;
  std::memcpy(shortStr + 1, "stone", 6);
  auto s1 = game::readCxxString(map, reinterpret_cast<std::uintptr_t>(shortStr));
  CHECK(s1 && *s1 == "stone");
  static const char kLong[] = "minecraft:polished_blackstone_bricks";
  alignas(8) std::uint8_t longStr[24] = {};
  const std::uint64_t cap = 48 | 1, size = sizeof(kLong) - 1;
  const auto data = reinterpret_cast<std::uintptr_t>(kLong);
  std::memcpy(longStr, &cap, 8);
  std::memcpy(longStr + 8, &size, 8);
  std::memcpy(longStr + 16, &data, 8);
  auto s2 = game::readCxxString(map, reinterpret_cast<std::uintptr_t>(longStr));
  CHECK(s2 && *s2 == kLong);
  shortStr[3] = 1; // control character: not a string
  CHECK(!game::readCxxString(map, reinterpret_cast<std::uintptr_t>(shortStr)));
  CHECK(!map.readable(8, 8));
  CHECK(game::packPos(1, 2, 3) != game::packPos(3, 2, 1) && game::packPos(-5, -64, 7) != game::packPos(-5, -63, 7));
  {
    std::vector<schematic::Vec3i> cells;
    for (int x = -40; x < 40; x++)
      for (int y = -64; y < -56; y++)
        for (int z = 30'000; z < 30'040; z++) cells.push_back({x, y, z});
    cells.push_back({-40, -64, 30'000}); // a second time
    const auto list = std::make_shared<const game::CellList>(cells);
    std::vector<game::BlockInfo> kinds(7);
    std::vector<const game::BlockInfo *> blocks;
    for (std::size_t i = 0; i < cells.size(); i++) blocks.push_back(i % 8 == 7 ? nullptr : &kinds[i % 8]);
    const game::BlockSnapshot seen(list, blocks), none(std::make_shared<const game::CellList>(), {});
    int wrong = 0;
    for (std::size_t i = 0; i + 1 < cells.size(); i++) {
      const auto pos = game::packPos(cells[i].x, cells[i].y, cells[i].z);
      wrong += list->find(pos) != i || seen.at(pos) != blocks[i] || seen[i] != blocks[i] || none.at(pos) ||
               game::seenIn({nullptr, &none, &seen}, pos) != blocks[i];
    }
    CHECK(!wrong && list->find(game::packPos(40, -64, 30'000)) == cells.size() && !seen.at(40, -64, 30'000) && !none.at(0, 0, 0));
    CHECK(seen.known() == cells.size() - cells.size() / 8 && none.known() == 0);
  }
}

static void testRay() {
  // Straight along +x from the middle of cell (0,0,0).
  auto a = render::rayCells({0.5, 0.5, 0.5}, {1, 0, 0}, 3.0);
  CHECK(a.size() == 4 && a[0] == (render::Cell{0, 0, 0}) && a[3] == (render::Cell{3, 0, 0}));
  // Diagonal down: every step changes one axis, cells stay connected.
  auto b = render::rayCells({0.2, 10.7, -0.3}, {0.6, -0.5, 0.4}, 6.0);
  CHECK(b.size() > 5 && b[0] == (render::Cell{0, 10, -1}));
  for (std::size_t i = 1; i < b.size(); i++) {
    const int d = std::abs(b[i].x - b[i - 1].x) + std::abs(b[i].y - b[i - 1].y) + std::abs(b[i].z - b[i - 1].z);
    CHECK(d == 1);
  }
  CHECK(render::rayCells({0, 0, 0}, {0, 0, 0}, 5).empty());
}

static void testZip(const char *dir) {
  auto zip = assets::ZipFile::open(std::string(dir) + "/sample.zip");
  CHECK(zip.has_value());
  if (!zip) return;
  auto hello = zip->read("hello.txt");
  CHECK(hello && std::string(hello->begin(), hello->end()) == "hello zip");
  auto json = zip->read("assets/resource_packs/vanilla/blocks.json");
  CHECK(json && json->size() > 20 && (*json)[0] == '{');
  CHECK(!zip->read("missing.png"));
  CHECK(zip->list("assets/resource_packs/").size() == 2);
  auto pngData = zip->read("assets/resource_packs/vanilla/textures/blocks/stone.png");
  CHECK(pngData.has_value());
  if (!pngData) return;
  auto img = assets::decodeImage(*pngData);
  CHECK(img && img->width == 16 && img->height == 32);
  if (!img) return;
  auto icon = assets::iconFrom(*img, 64);
  CHECK(icon.width == 64 && icon.rgba.size() == 64u * 64u * 4u);
  // Pixel (0,0) is red, (4,0) -> source (1,0) is green, nothing from the blue bottom frame.
  CHECK(icon.rgba[0] == 255 && icon.rgba[1] == 0 && icon.rgba[2] == 0);
  CHECK(icon.rgba[4 * 4 + 1] == 255 && icon.rgba[4 * 4 + 0] == 0);
  CHECK(icon.rgba[(63u * 64u + 63u) * 4u + 2] == 0);
  CHECK(!assets::decodeImage(*hello));
  // Top frame: red/green checker -> one cell averages to olive, alpha full; 2x2 keeps the checker mean too.
  auto grid = assets::texelGrid(*img, 1);
  CHECK(grid.size() == 1 && grid[0] >> 24 == 255 && ((grid[0] >> 16) & 255) == 127 && ((grid[0] >> 8) & 255) == 127 &&
        (grid[0] & 255) == 0);
  CHECK(assets::texelGrid(*img, 4).size() == 16);
  // Half red, half invisible blue: the colour ignores the invisible pixels, the alpha does not.
  assets::Image half{2, 2, {255, 0, 0, 255, 0, 0, 255, 0, 255, 0, 0, 255, 0, 0, 255, 0}};
  auto g1 = assets::texelGrid(half, 1);
  CHECK(g1.size() == 1 && g1[0] == 0x7FFF0000u);

  // Same archive with a wrapped (wrong) entry count in the end record: every entry is still found.
  std::ifstream in(std::string(dir) + "/sample.zip", std::ios::binary);
  std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  for (std::size_t i = bytes.size() - 22; i + 1 > 0; i--)
    if (bytes[i] == 'P' && bytes[i + 1] == 'K' && bytes[i + 2] == 5 && bytes[i + 3] == 6) {
      bytes[i + 8] = bytes[i + 10] = 1;
      bytes[i + 9] = bytes[i + 11] = 0;
      break;
    }
  const auto wrapped = std::filesystem::temp_directory_path() / "lamium_wrapped.zip";
  std::ofstream(wrapped, std::ios::binary).write(bytes.data(), std::streamsize(bytes.size()));
  auto zip2 = assets::ZipFile::open(wrapped);
  CHECK(zip2 && zip2->list("assets/resource_packs/").size() == 2 && zip2->read("hello.txt"));
  std::filesystem::remove(wrapped);
}

static std::vector<std::uint8_t> brArchive(const std::vector<std::pair<std::string, std::string>> &files) {
  auto put32 = [](std::vector<std::uint8_t> &v, std::size_t at, std::uint32_t x) {
    for (int i = 0; i < 4; i++) v[at + std::size_t(i)] = std::uint8_t(x >> (8 * i));
  };
  std::vector<std::uint8_t> v(16 + 256 * files.size());
  put32(v, 0, 0xB125277Du);
  put32(v, 4, 0x267052A0u);
  put32(v, 8, std::uint32_t(files.size()));
  put32(v, 12, 1);
  std::size_t content = 0;
  for (std::size_t i = 0; i < files.size(); i++) {
    const std::size_t r = 16 + 256 * i;
    v[r] = std::uint8_t(files[i].first.size());
    std::memcpy(&v[r + 1], files[i].first.data(), files[i].first.size());
    put32(v, r + 248, std::uint32_t(content));
    put32(v, r + 252, std::uint32_t(files[i].second.size()));
    content += files[i].second.size();
  }
  for (const auto &f : files) v.insert(v.end(), f.second.begin(), f.second.end());
  return v;
}

static void testBrArchive() {
  auto bytes = brArchive({{"stone.png", "PNGDATA"}, {"sub/glass.tga", "TGA"}, {"empty.json", ""}});
  auto entries = assets::readBrArchive(bytes);
  CHECK(entries && entries->size() == 3);
  if (!entries || entries->size() != 3) return;
  CHECK((*entries)[0].name == "stone.png" && (*entries)[0].size == 7);
  CHECK(std::string(bytes.begin() + std::ptrdiff_t((*entries)[1].offset),
                    bytes.begin() + std::ptrdiff_t((*entries)[1].offset + (*entries)[1].size)) == "TGA");
  CHECK((*entries)[2].size == 0);
  auto bad = bytes;
  bad[0] ^= 1;
  CHECK(!assets::readBrArchive(bad)); // magic
  bad = bytes;
  bad[16 + 252] = 200; // first entry runs past the end
  CHECK(!assets::readBrArchive(bad));
  CHECK(!assets::readBrArchive(std::span<const std::uint8_t>(bytes.data(), 20))); // records cut off
}

static void testMenuLimits() {
  namespace ml = menulimits;
  CHECK(ml::fit("abc", 3) == "abc");
  const std::string zh = "投影投影投影"; // 18 bytes, 3 each
  const std::string cut = ml::fit(zh, 10);
  CHECK(cut.size() <= 10);
  CHECK(cut == "投影…"); // 6 + 3: never half a character
  CHECK(ml::fit(std::string(3000, 'a'), ml::kMaxString).size() == ml::kMaxString);
  const std::vector<std::string> opts = {"aa", "bbb", "c"};
  CHECK(ml::optionsThatFit(opts, 100) == 3);
  CHECK(ml::optionsThatFit(opts, 6) == 2); // "aa,bbb"
  CHECK(ml::optionsThatFit(opts, 5) == 1);
  CHECK(ml::join(opts, 2) == "aa,bbb");
  std::vector<std::string> many(400, "some/folder/a long structure name.mcstructure");
  const auto n = ml::optionsThatFit(many, ml::kMaxString);
  CHECK(n > 0 && n < many.size() && ml::join(many, n).size() <= ml::kMaxString);
}

static void testNames() {
  CHECK(schematic::zhName("minecraft:white_stained_glass") == "白色玻璃");
  CHECK(schematic::zhName("hopper") == "漏斗");
  CHECK(schematic::zhName("minecraft:unpowered_comparator") == "比较器");
  CHECK(schematic::zhName("minecraft:no_such_block").empty());
  CHECK(schematic::displayName("minecraft:no_such_block") == "no_such_block");
  CHECK(schematic::displayName("minecraft:stone", false) == "stone");
  CHECK(schematic::displayName("minecraft:stone") == "石头");
  // Newer than the table: from the game's own language file.
  schematic::nameMissed();
  CHECK(schematic::zhName("minecraft:stone") == "石头" && !schematic::nameMissed());
  CHECK(schematic::zhName("minecraft:test_bricks").empty() && schematic::nameMissed() && !schematic::nameMissed());
  const std::string lang = "\xEF\xBB\xBFitem.test_bricks.name=物品\r\n## 注释\n\ntile.test_bricks.name=测试砖 \t# 注释\r\n"
                           "tile.test.old.name=旧写法\nitem.spawn_egg.entity.tester.name=测试员生成蛋\nitem.test_ball=测试球\n"
                           "tile.minecraft:test_pillar.name=测试柱\ntile.stone.name=别的名字\ntile.test_empty.name=\n没有等号\ntile..name=空\nitem.test_ball.desc=说明\n"
                           "entity.test_ball.name=飞着的测试球\nentity.test_cushion.name=测试坐垫";
  CHECK(schematic::addNames(lang) == 5 && schematic::zhName("test_cushion") == "测试坐垫");
  CHECK(schematic::zhName("minecraft:test_bricks") == "测试砖" && schematic::zhName("tester_spawn_egg") == "测试员生成蛋");
  CHECK(schematic::zhName("test_ball") == "测试球" && schematic::displayName("minecraft:test_pillar") == "测试柱");
  CHECK(schematic::zhName("stone") == "石头" && schematic::zhName("test_empty").empty() && schematic::zhName("test").empty());
  CHECK(schematic::addNames("tile.test_bricks.name=后来的") == 0 && schematic::zhName("test_bricks") == "测试砖");
}

static void testSampleFile(const char *dir) {
  auto s = schematic::loadMcStructure(std::string(dir) + "/test_house.mcstructure");
  CHECK(s.size.x == 7 && s.size.y == 5 && s.size.z == 7);
  CHECK(s.palette.size() == 6);
  CHECK(s.palette[size_t(s.at(0, 0, 0))].name == "minecraft:stone");
  CHECK(s.palette[size_t(s.at(0, 1, 0))].name == "minecraft:oak_log");
  CHECK(s.palette[size_t(s.at(3, 1, 0))].isAir()); // door
  CHECK(s.palette[size_t(s.at(3, 2, 6))].name == "minecraft:glass");
  CHECK(s.blockCount() == 49 + 49 + 3 * 24 - 2); // floor, roof, walls minus the door
  std::int64_t total = 0;
  for (const auto &l : schematic::countMaterials(s, 0, s.size.y - 1)) total += l.count;
  CHECK(total == s.blockCount());
}

template <typename V> static nbt::TagPtr tagOf(nbt::TagType t, V v) {
  auto p = std::make_unique<nbt::Tag>();
  p->type = t;
  p->value = std::move(v);
  return p;
}

static void testJavaEntities() {
  using nbt::TagType;
  schematic::McStructure s;
  s.size = {4, 4, 4};
  auto doubles = [](double x, double y, double z) {
    nbt::List l;
    l.elementType = TagType::Double;
    for (double d : {x, y, z}) l.items.push_back(tagOf(TagType::Double, d));
    return l;
  };
  // Java 结构方块: nbt {id, CustomName (JSON), Pos in the world}, pos from the corner beside it.
  nbt::Compound villager;
  villager.entries.emplace("id", tagOf(TagType::String, std::string("minecraft:villager")));
  villager.entries.emplace("CustomName", tagOf(TagType::String, std::string("{\"text\":\"老王\"}")));
  villager.entries.emplace("Pos", tagOf(TagType::List, doubles(1000, 64, 1000)));
  const auto pos = doubles(0.5, 1, 2.5);
  schematic::addEntity(s, villager, {0, 0, 0}, &pos);
  // WorldEdit 3: {Id, Pos, Data{…}}.
  nbt::Compound stand, data;
  data.entries.emplace("id", tagOf(TagType::String, std::string("minecraft:armor_stand")));
  stand.entries.emplace("Id", tagOf(TagType::String, std::string("minecraft:armor_stand")));
  stand.entries.emplace("Pos", tagOf(TagType::List, doubles(3.5, 0, 3.5)));
  stand.entries.emplace("Data", tagOf(TagType::Compound, std::move(data)));
  schematic::addEntity(s, stand, {0, 0, 0});
  CHECK(s.entities.size() == 2);
  if (s.entities.size() == 2) {
    CHECK((s.entities[0].x == 0.5 && s.entities[0].z == 2.5));
    CHECK(schematic::entityName(s.entities[0]) == "村民「老王」");
    CHECK(schematic::entityName(s.entities[1]) == "盔甲架");
  }
}

static void testUpgradeBedrock() {
  using schematic::BlockSpec;
  auto up = [](BlockSpec b) {
    const bool changed = schematic::upgradeBedrockBlock(b);
    return std::pair{b, changed};
  };
  auto str = [](const BlockSpec &b, const char *k) { return std::get<std::string>(b.states.at(k)); };
  // 旧的状态名：中继器、箱子、侦测器、台阶
  auto [rep, c1] = up({"minecraft:unpowered_repeater", {{"direction", 2}, {"repeater_delay", 3}}});
  CHECK((c1 && str(rep, "minecraft:cardinal_direction") == "north" && !rep.states.count("direction") &&
         std::get<std::int32_t>(rep.states.at("repeater_delay")) == 3));
  auto [chest, c2] = up({"minecraft:chest", {{"facing_direction", 4}}});
  CHECK((c2 && str(chest, "minecraft:cardinal_direction") == "west" && chest.states.size() == 1));
  auto [obs, c3] = up({"minecraft:observer", {{"facing_direction", 1}, {"powered_bit", 0}}});
  CHECK((c3 && str(obs, "minecraft:facing_direction") == "up"));
  auto [ame, c4] = up({"minecraft:amethyst_cluster", {{"facing_direction", 0}}});
  CHECK((c4 && str(ame, "minecraft:block_face") == "down"));
  // 旧的方块名：颜色、木头、石台阶
  auto [wool, c5] = up({"minecraft:wool", {{"color", std::string("silver")}}});
  CHECK((c5 && wool.name == "minecraft:light_gray_wool" && wool.states.empty()));
  auto [chain, c5b] = up({"minecraft:chain", {{"pillar_axis", std::string("y")}}});
  CHECK((c5b && chain.name == "minecraft:iron_chain" && str(chain, "pillar_axis") == "y"));
  CHECK((schematic::isBlockItem("minecraft:stone") && schematic::isBlockItem("minecraft:redstone") &&
         schematic::isBlockItem("minecraft:repeater") && schematic::isBlockItem("minecraft:iron_chain") &&
         !schematic::isBlockItem("minecraft:diamond_sword") && !schematic::isBlockItem("minecraft:bread")));
  // Fire and soul fire: lit with flint and steel, which is not a block item and is not used up.
  CHECK((schematic::heldItemFor({"minecraft:soul_fire", {}}).first == "minecraft:flint_and_steel" &&
         schematic::heldItemFor({"minecraft:fire", {{"age", 3}}}).first == "minecraft:flint_and_steel" &&
         schematic::keptItem("minecraft:flint_and_steel") && !schematic::keptItem("minecraft:stone") &&
         !schematic::isBlockItem("minecraft:flint_and_steel")));
  CHECK(schematic::compareBlock({"minecraft:soul_fire", {{"age", 0}}}, "minecraft:soul_fire", {{"age", 9}}) ==
        schematic::CellStatus::Correct);
  auto [log, c6] = up({"minecraft:log", {{"old_log_type", std::string("spruce")}, {"pillar_axis", std::string("x")}}});
  CHECK((c6 && log.name == "minecraft:spruce_log" && str(log, "pillar_axis") == "x" && log.states.size() == 1));
  auto [slab, c7] = up({"minecraft:stone_slab", {{"stone_slab_type", std::string("stone_brick")}, {"top_slot_bit", 1}}});
  CHECK((c7 && slab.name == "minecraft:stone_brick_slab" && str(slab, "minecraft:vertical_half") == "top"));
  auto [dbl, c8] = up({"minecraft:double_stone_slab", {{"stone_slab_type", std::string("wood")}, {"top_slot_bit", 0}}});
  CHECK((c8 && dbl.name == "minecraft:petrified_oak_double_slab"));
  auto [wood, c9] = up({"minecraft:wood", {{"wood_type", std::string("birch")}, {"stripped_bit", 1},
                                           {"pillar_axis", std::string("y")}}});
  CHECK((c9 && wood.name == "minecraft:stripped_birch_wood" && wood.states.size() == 1));
  auto [wall, c10] = up({"minecraft:cobblestone_wall", {{"wall_block_type", std::string("mossy_cobblestone")},
                                                        {"wall_post_bit", 1}}});
  CHECK((c10 && wall.name == "minecraft:mossy_cobblestone_wall" && wall.states.size() == 1));
  // 更早的写法：stone_block_slab、珊瑚扇、末地石砖墙
  auto [s4, c11] = up({"minecraft:stone_block_slab4", {{"stone_slab_type_4", std::string("smooth_quartz")},
                                                       {"minecraft:vertical_half", std::string("top")}}});
  CHECK((c11 && s4.name == "minecraft:smooth_quartz_slab" && str(s4, "minecraft:vertical_half") == "top" &&
         s4.states.size() == 1));
  auto [ds, c12] = up({"minecraft:double_stone_block_slab", {{"stone_slab_type", std::string("quartz")},
                                                            {"minecraft:vertical_half", std::string("bottom")}}});
  CHECK((c12 && ds.name == "minecraft:quartz_double_slab"));
  auto [ds2, c13] = up({"minecraft:double_stone_block_slab3", {{"stone_slab_type_3", std::string("end_stone_brick")}}});
  CHECK((c13 && ds2.name == "minecraft:end_stone_brick_double_slab"));
  auto [fan, c14] = up({"minecraft:coral_fan_hang2", {{"coral_direction", 0}, {"coral_hang_type_bit", 1}, {"dead_bit", 1}}});
  CHECK((c14 && fan.name == "minecraft:dead_fire_coral_wall_fan" && fan.states.size() == 1 &&
         std::get<std::int32_t>(fan.states.at("coral_direction")) == 0));
  auto [live, c15] = up({"minecraft:coral_fan_hang", {{"coral_direction", 2}, {"coral_hang_type_bit", 0}, {"dead_bit", 0}}});
  CHECK((c15 && live.name == "minecraft:tube_coral_wall_fan"));
  auto [endWall, c16] = up({"minecraft:cobblestone_wall", {{"wall_block_type", std::string("end_brick")}}});
  CHECK((c16 && endWall.name == "minecraft:end_stone_brick_wall" && endWall.states.empty()));
  auto [grass, c17] = up({"minecraft:grass", {}});
  CHECK((c17 && grass.name == "minecraft:grass_block"));
  // 已经是现在的名字：不动
  for (const BlockSpec &now : {BlockSpec{"minecraft:hopper", {{"facing_direction", 3}, {"toggle_bit", 0}}},
                               BlockSpec{"minecraft:beehive", {{"direction", 1}, {"honey_level", 0}}},
                               BlockSpec{"minecraft:bed", {{"direction", 2}, {"head_piece_bit", 1}}},
                               BlockSpec{"minecraft:cobblestone_wall", {{"wall_post_bit", 1}}},
                               BlockSpec{"minecraft:chest", {{"minecraft:cardinal_direction", std::string("east")}}},
                               BlockSpec{"minecraft:modded_thing", {{"direction", 1}}}}) {
    auto [same, changed] = up(now);
    CHECK((!changed && same.name == now.name && same.states == now.states));
  }
}

static void testJavaBlocks() {
  using schematic::javaToBedrock;
  using schematic::parseJavaState;
  auto j = parseJavaState("minecraft:oak_stairs[facing=east,half=top,shape=straight,waterlogged=true]");
  CHECK(j.name == "minecraft:oak_stairs" && j.props.size() == 4 && j.props.at("half") == "top");
  auto c = javaToBedrock(j);
  CHECK(c && c->exact && c->waterlogged && c->block.name == "minecraft:oak_stairs");
  CHECK(c && std::get<std::int32_t>(c->block.states.at("upside_down_bit")) == 1);
  CHECK(c && std::get<std::int32_t>(c->block.states.at("weirdo_direction")) == 0);
  // Powered repeaters are another block in Bedrock; delays count from 0.
  c = javaToBedrock(parseJavaState("repeater[delay=2,facing=north,locked=false,powered=true]"));
  CHECK(c && c->block.name == "minecraft:powered_repeater");
  CHECK(c && std::get<std::int32_t>(c->block.states.at("repeater_delay")) == 1);
  CHECK(c && std::get<std::string>(c->block.states.at("minecraft:cardinal_direction")) == "north");
  // Missing properties: the closest state, marked as not exact.
  c = javaToBedrock(parseJavaState("minecraft:oak_stairs[facing=west]"));
  CHECK(c && !c->exact && c->block.name == "minecraft:oak_stairs");
  // Old names, always-wet plants, water itself, unknown blocks.
  c = javaToBedrock(parseJavaState("minecraft:grass"));
  CHECK(c && c->block.name == "minecraft:short_grass");
  c = javaToBedrock(parseJavaState("minecraft:kelp[age=3]"));
  CHECK(c && c->waterlogged);
  c = javaToBedrock(parseJavaState("minecraft:water[level=0]"));
  CHECK(c && c->block.name == "minecraft:water" && !c->waterlogged);
  c = javaToBedrock(parseJavaState("minecraft:cave_air"));
  CHECK(c && c->block.isAir());
  CHECK(!javaToBedrock(parseJavaState("somemod:machine")));
  // Newer than the table: like the others of their kind.
  using schematic::newerJavaBlock;
  const auto newer = [&](const char *state) {
    CHECK(!javaToBedrock(parseJavaState(state)));
    const auto b = newerJavaBlock(parseJavaState(state));
    std::string s = b ? b->block.name.substr(10) : "none";
    if (b)
      for (const auto &[key, value] : b->block.states)
        s += "|" + key + "=" + (value.index() == 0 ? std::to_string(std::get<std::int32_t>(value)) : std::get<std::string>(value));
    return s + (b && b->waterlogged ? " wet" : "") + (b && !b->exact ? " about" : "");
  };
  CHECK(newer("minecraft:snow_brick_stairs[facing=east,half=top,shape=inner_left,waterlogged=true]") ==
        "snow_brick_stairs|minecraft:corner=inner_left|upside_down_bit=1|weirdo_direction=0 wet");
  CHECK(newer("minecraft:red_wool_slab[type=double,waterlogged=false]") == "red_wool_double_slab|minecraft:vertical_half=bottom");
  CHECK(newer("minecraft:red_wool_slab[type=top,waterlogged=false]") == "red_wool_slab|minecraft:vertical_half=top");
  CHECK(newer("minecraft:packed_ice_brick_wall[east=low,north=none,south=tall,up=true,waterlogged=false,west=none]") ==
        "packed_ice_brick_wall|wall_connection_type_east=short|wall_connection_type_north=none|wall_connection_type_south=tall|"
        "wall_connection_type_west=none|wall_post_bit=1");
  CHECK(newer("minecraft:stripped_poplar_log[axis=x]") == "stripped_poplar_log|pillar_axis=x");
  CHECK(newer("minecraft:poplar_planks") == "poplar_planks" && newer("minecraft:snow_bricks") == "snow_bricks");
  CHECK(newer("minecraft:poplar_sign[rotation=4,waterlogged=false]") == "poplar_standing_sign|ground_sign_direction=4");
  CHECK(newer("minecraft:poplar_wall_sign[facing=north,waterlogged=false]") == "poplar_wall_sign|facing_direction=2");
  CHECK(newer("minecraft:poplar_wall_hanging_sign[facing=north,waterlogged=false]").starts_with("poplar_hanging_sign|"));
  CHECK(newer("minecraft:calcite_pillar[axis=z]") == "calcite_pillar|pillar_axis=z" && newer("minecraft:brittle_ice[age=2]") == "brittle_ice|age=2");
  CHECK(newer("minecraft:straw_bed[facing=west,occupied=false,part=head]") ==
        "straw_bed|head_piece_bit=1|minecraft:cardinal_direction=west|occupied_bit=0");
  CHECK(newer("minecraft:ice_crystal[facing=down,waterlogged=true]") == "ice_crystal|minecraft:block_face=down wet");
  CHECK(newer("minecraft:potted_poplar_sapling") == "flower_pot|update_bit=0" && newer("minecraft:some_thing[power=3]") == "some_thing about");
  CHECK(!newerJavaBlock(parseJavaState("somemod:machine_stairs[facing=east]")) && !newerJavaBlock(parseJavaState("minecraft:")));
}

static void testSgpk(const char *dir) {
  std::printf("  sgpk_sample.sgpk\n");
  // StructGenPack's conformance file: two 9x5x7 structures at (0,0,0) and (100,-20,7), Bedrock states.
  const auto s = schematic::loadStructure(std::string(dir) + "/sgpk_sample.sgpk");
  CHECK(s.javaFormat.empty());
  CHECK(s.size.x == 109 && s.size.y == 25 && s.size.z == 14);
  // Each structure's palette whole, its default (0) air as in a .litematic.
  CHECK(s.palette.size() >= 8 && s.palette[0].name == "minecraft:air" && s.palette[1].name == "minecraft:stone");
  CHECK(s.palette[2].name == "minecraft:oak_stairs" &&
        std::get<std::int32_t>(s.palette[2].states.at("weirdo_direction")) == 2 &&
        std::get<std::int32_t>(s.palette[2].states.at("upside_down_bit")) == 1);
  CHECK(std::get<std::string>(s.palette[3].states.at("variant")) == "demo");
  CHECK(s.worldOrigin && *s.worldOrigin == (std::array<int, 3>{0, -20, 0})); // the lowest corner
  // The reference grid hash: palette ids as in the file (ours - base, base 0 then 4), -1 for the default.
  auto hash = [&](int ox, int oy, int oz, int base) {
    std::uint64_t h = 1469598103934665603ull;
    for (int x = 0; x < 9; x++)
      for (int y = 0; y < 5; y++)
        for (int z = 0; z < 7; z++) {
          auto i = s.at(ox + x, oy + y, oz + z);
          if (i >= 8) { // stairs whose corner was worked out: the file's entry they came from
            auto states = s.palette[std::size_t(i)].states;
            CHECK(states.erase("minecraft:corner") == 1);
            for (i = base; i < base + 4 && s.palette[std::size_t(i)].states != states; i++) {}
            CHECK(i < base + 4);
          }
          const auto raw = std::uint32_t(i < 0 || i == base ? -1 : i - base);
          for (int b = 0; b < 32; b += 8) {
            h ^= (raw >> b) & 0xFF;
            h *= 1099511628211ull;
          }
        }
    return h;
  };
  CHECK(hash(0, 20, 0, 0) == 0x251709607b4dd9b6ull);
  CHECK(hash(100, 0, 7, 4) == 0x251709607b4dd9b6ull);
  CHECK(s.at(50, 10, 3) < 0);
  CHECK(schematic::isStructureFile("a.SGPK"));

  // Java names and properties, one whole-volume record, and water in the liquid layer.
  const auto j = schematic::loadStructure(std::string(dir) + "/sgpk_java.sgpk");
  auto name = [&](int x, int y, int z) {
    const auto i = j.at(x, y, z);
    return i < 0 ? std::string("void") : j.palette[std::size_t(i)].name;
  };
  CHECK(j.javaFormat == "SGPK" && j.size.x == 3 && j.size.y == 2 && j.size.z == 2);
  CHECK(name(0, 0, 0) == "minecraft:stone" && name(1, 1, 1) == "minecraft:stone");
  CHECK(name(2, 0, 1) == "minecraft:oak_slab" && j.extraAt(2, 0, 1) >= 0);
  CHECK(name(2, 0, 0) == "minecraft:air" && j.extraAt(2, 0, 0) >= 0 &&
        j.palette[std::size_t(j.extraAt(2, 0, 0))].name == "minecraft:water");
  CHECK(name(2, 1, 1) == "minecraft:air" && j.javaUnknown.empty());
  std::vector<std::uint8_t> bad(100, 0);
  bool threw = false;
  try {
    (void)schematic::parseSgpk(bad);
  } catch (const schematic::LoadError &) {
    threw = true;
  }
  CHECK(threw);
}

static void testBlockEntities(const char *dir) {
  std::printf("  block entities\n");
  using schematic::McStructure;
  auto nameAt = [](const McStructure &s, int x, int y, int z) {
    const auto i = s.at(x, y, z);
    return i < 0 ? std::string("void") : s.palette[std::size_t(i)].name;
  };
  auto count = [](const std::vector<schematic::MaterialLine> &m, const char *name) {
    for (const auto &l : m)
      if (l.name == name) return l.count;
    return std::int64_t(0);
  };
  // Java: chest with a box inside, a sign with JSON text on both sides, a red bed (colour from the name).
  const auto j = schematic::loadStructure(std::string(dir) + "/sgpk_java_be.sgpk");
  CHECK(j.blockExtras.size() == 3); // the chest, the sign, and the bed's colour, which its state has in Java
  const auto &chest = j.blockExtras.at(j.index(0, 0, 0));
  CHECK(chest.items.size() == 3);
  const auto jm = schematic::countMaterials(j, 0, 0);
  CHECK(count(jm, "minecraft:iron_ingot") == 67 && count(jm, "minecraft:diamond") == 5 &&
        count(jm, "minecraft:undyed_shulker_box") == 1 && count(jm, "minecraft:chest") == 1);
  CHECK(j.blockExtras.at(j.index(1, 0, 0)).text == "Hello\n\xe4\xb8\x96\xe7\x95\x8c\n--\nback");
  CHECK(nameAt(j, 2, 0, 0) == "minecraft:bed" && j.palette[std::size_t(j.at(2, 0, 0))].color == 14);
  CHECK(schematic::countMaterials(j, 1, 0).empty());

  // Bedrock: two beds of one palette entry, blue and red, get entries of their own; Name / Count; FrontText.
  const auto b = schematic::loadStructure(std::string(dir) + "/sgpk_bedrock_be.sgpk");
  CHECK(b.javaFormat.empty());
  CHECK(b.at(0, 0, 0) != b.at(0, 0, 1));
  CHECK(b.palette[std::size_t(b.at(0, 0, 0))].color == 11 && b.palette[std::size_t(b.at(0, 0, 1))].color == 14);
  CHECK(nameAt(b, 0, 0, 1) == "minecraft:bed");
  CHECK(count(schematic::countMaterials(b, 0, 0), "minecraft:apple") == 3);
  CHECK(b.blockExtras.at(b.index(2, 0, 0)).text == "A\nB");

  CHECK(schematic::dyeFromName("minecraft:light_blue_banner") == 3 && schematic::dyeFromName("minecraft:blue_bed") == 11 &&
        schematic::dyeFromName("minecraft:oak_sign") == -1);
  CHECK(schematic::plainText("\"a\\\"b\"") == "a\"b" && schematic::plainText("plain") == "plain" &&
        schematic::plainText("{\"color\":\"red\",\"text\":\"x\"}") == "x");
  const auto house = schematic::loadStructure(std::string(dir) + "/test_house.mcstructure");
  (void)house;

  // Another extension (a download saved as .bin, "x.litematic (1)"): read by content.
  const auto tmp = std::filesystem::temp_directory_path();
  for (const char *name : {"test_house.mcstructure", "java_test.litematic", "java_test.schem", "java_test.nbt",
                           "sgpk_sample.sgpk"}) {
    const auto renamed = tmp / (std::string(name) + " (1)");
    std::filesystem::copy_file(std::string(dir) + "/" + name, renamed, std::filesystem::copy_options::overwrite_existing);
    CHECK(schematic::looksLikeStructure(renamed));
    const auto a = schematic::loadStructure(renamed), b = schematic::loadStructure(std::string(dir) + "/" + name);
    CHECK((a.size.x == b.size.x && a.size.y == b.size.y && a.size.z == b.size.z && a.palette.size() == b.palette.size()));
    std::filesystem::remove(renamed);
  }
  CHECK(!schematic::looksLikeStructure(std::string(dir) + "/sample.zip"));
  CHECK(!schematic::looksLikeStructure(std::string(dir) + "/sgpk_sample.LICENSE"));
}

/** Entries from nbt::Writer, parsed back as a compound. */
static nbt::NamedRoot parseEntries(std::string_view payload) {
  std::vector<std::uint8_t> b{10, 0, 0};
  b.insert(b.end(), payload.begin(), payload.end());
  return nbt::parse(b, nbt::Endian::Little);
}

/** writeMcStructure: what it writes reads back as the same structure (blocks, water, palette, block entities). */
static void testWriteStructure() {
  std::printf("  write .mcstructure\n");
  auto entries = [](const std::string &name, std::initializer_list<std::pair<const char *, int>> bytes,
                    std::initializer_list<std::pair<const char *, int>> ints = {}) {
    nbt::Writer w;
    w.stringTag("name", name);
    w.beginCompound("states");
    for (auto &[k, v] : bytes) w.byteTag(k, std::int8_t(v));
    for (auto &[k, v] : ints) w.intTag(k, v);
    w.endCompound();
    w.intTag("version", 18168865);
    return w.bytes();
  };
  schematic::StructureOut out;
  out.size = {2, 1, 3};
  out.origin[0] = 10, out.origin[1] = 64, out.origin[2] = -5;
  out.palette = {entries("minecraft:air", {}), entries("minecraft:oak_stairs", {{"upside_down_bit", 1}}, {{"weirdo_direction", 2}}),
                 entries("minecraft:water", {}, {{"liquid_depth", 0}}), entries("minecraft:chest", {}, {{"facing_direction", 3}})};
  constexpr auto kN = schematic::StructureOut::kNone;
  out.blocks = {0, 1, 3, 1, 0, 0};
  out.water = {kN, 2, kN, kN, kN, kN};
  nbt::Writer chest;
  chest.stringTag("id", "Chest");
  chest.beginList("Items", nbt::TagType::Compound);
  chest.beginCompound("");
  chest.stringTag("Name", "minecraft:diamond");
  chest.byteTag("Count", 5);
  chest.byteTag("Slot", 0);
  chest.endCompound();
  chest.endList();
  out.blockEntities.push_back({2, chest.bytes()});
  const std::string bytes = schematic::writeMcStructure(out);
  const auto st = schematic::parseMcStructure(
      std::span(reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()));
  CHECK(st.size.x == 2 && st.size.y == 1 && st.size.z == 3);
  CHECK(st.worldOrigin && (*st.worldOrigin)[0] == 10 && (*st.worldOrigin)[1] == 64 && (*st.worldOrigin)[2] == -5);
  CHECK(st.blocks == std::vector<std::int32_t>({0, 1, 3, 1, 0, 0}));
  CHECK(st.waterLayer == std::vector<std::int32_t>({-1, 2, -1, -1, -1, -1}));
  CHECK(st.palette.size() == 4 && st.palette[1].name == "minecraft:oak_stairs" && st.palette[1].version == 18168865);
  CHECK(st.palette[1].states.count("upside_down_bit") && st.palette[1].states.count("weirdo_direction"));
  CHECK(st.blockExtras.size() == 1 && st.blockExtras.count(2));
  if (st.blockExtras.count(2)) {
    const auto &e = st.blockExtras.at(2);
    CHECK(e.slots.size() == 1 && e.slots[0].id == "minecraft:diamond" && e.slots[0].count == 5);
  }
  // No second layer given: all void.
  out.water.clear();
  const std::string dry = schematic::writeMcStructure(out);
  const auto st2 = schematic::parseMcStructure(std::span(reinterpret_cast<const std::uint8_t *>(dry.data()), dry.size()));
  CHECK(st2.waterLayer.size() == 6 && st2.waterLayer[1] == schematic::McStructure::kVoid);
}

static void testWriteSgpk() {
  std::printf("  write .sgpk\n");
  namespace fs = std::filesystem;
  using Pairs = std::initializer_list<std::pair<const char *, int>>;
  auto entries = [](const std::string &name, Pairs bytes, Pairs ints = {},
                    std::initializer_list<std::pair<const char *, const char *>> strings = {}) {
    nbt::Writer w;
    w.stringTag("name", name);
    w.beginCompound("states");
    for (auto &[k, v] : bytes) w.byteTag(k, std::int8_t(v));
    for (auto &[k, v] : ints) w.intTag(k, v);
    for (auto &[k, v] : strings) w.stringTag(k, v);
    w.endCompound();
    w.intTag("version", 18168865);
    return w.bytes();
  };
  // Kinds 0..4 have no number in their states: still read as Bedrock (the file says so). 5, 6: water, a chest.
  const std::vector<std::string> kinds = {
      entries("minecraft:air", {}),
      entries("minecraft:stone", {}),
      entries("minecraft:oak_log", {}, {}, {{"pillar_axis", "x"}}),
      entries("minecraft:oak_log", {}, {}, {{"pillar_axis", "z"}}),
      entries("minecraft:glass", {}),
      entries("minecraft:water", {}, {{"liquid_depth", 0}}),
      entries("minecraft:chest", {}, {{"facing_direction", 3}})};
  const auto kindAt = [](int x, int y, int z) {
    if (y >= 30) return 0;                     // air: uniform chunks
    if (y < 10) return 1;                      // stone: uniform, the same record again and again
    if ((x + z) % 7 == 0) return 2 + (y % 2);  // logs
    return (x * 3 + y + z * 5) % 11 == 0 ? 4 : 0;
  };
  const std::array<int, 3> origin{-20, 60, 5};
  const schematic::Size size{40, 40, 37};
  const int chestAt[3] = {25, 15, 20}, waterAt[3] = {5, 12, 6};
  const fs::path dir = fs::temp_directory_path();
  const fs::path file = dir / "techki_test.sgpk", scratch = dir / "techki_test.sgpk.packs";
  for (const bool extras : {true, false}) {
    // Pieces on the world's chunk lines, added backwards: the packs still go in order. Without extras the pieces
    // are the box's whole width (a pack holds several rows).
    const std::vector<std::array<int, 2>> xs =
        extras ? std::vector<std::array<int, 2>>{std::array{-20, -17}, std::array{-16, -1}, std::array{0, 15}, std::array{16, 19}}
               : std::vector<std::array<int, 2>>{std::array{-20, 19}};
    const std::vector<std::array<int, 2>> zs = {std::array{5, 15}, std::array{16, 31}, std::array{32, 41}};
    {
      schematic::SgpkWriter w(scratch, "test", origin, size);
      int k = 0;
      for (auto ix = xs.rbegin(); ix != xs.rend(); ++ix)
        for (auto iz = zs.rbegin(); iz != zs.rend(); ++iz, ++k) {
          schematic::StructureOut p;
          p.size = {(*ix)[1] - (*ix)[0] + 1, size.y, (*iz)[1] - (*iz)[0] + 1};
          p.origin[0] = (*ix)[0], p.origin[1] = origin[1], p.origin[2] = (*iz)[0];
          const int n = extras ? 7 : 5; // without extras, no state with a number anywhere
          for (int j = 0; j < n; j++) p.palette.push_back(kinds[std::size_t((j + k) % n)]); // each its own order
          const auto at = [&](int kind) { return std::uint16_t((kind - k % n + n) % n); };
          p.blocks.resize(std::size_t(p.size.volume()));
          for (int x = 0; x < p.size.x; x++)
            for (int y = 0; y < p.size.y; y++)
              for (int z = 0; z < p.size.z; z++) {
                const int bx = p.origin[0] + x - origin[0], bz = p.origin[2] + z - origin[2];
                const std::size_t i = (std::size_t(x) * std::size_t(p.size.y) + std::size_t(y)) * std::size_t(p.size.z) + std::size_t(z);
                const bool chest = extras && bx == chestAt[0] && y == chestAt[1] && bz == chestAt[2];
                p.blocks[i] = at(chest ? 6 : kindAt(bx, y, bz));
                if (extras && bx == waterAt[0] && y == waterAt[1] && bz == waterAt[2]) {
                  p.water.assign(p.blocks.size(), schematic::StructureOut::kNone);
                  p.water[i] = at(5);
                }
                if (chest) {
                  nbt::Writer c;
                  c.stringTag("id", "Chest");
                  c.beginList("Items", nbt::TagType::Compound);
                  c.beginCompound("");
                  c.stringTag("Name", "minecraft:diamond");
                  c.byteTag("Count", 5);
                  c.byteTag("Slot", 0);
                  c.endCompound();
                  c.endList();
                  p.blockEntities.push_back({std::int64_t(i), c.bytes()});
                }
              }
          CHECK(w.add(p));
        }
      CHECK(w.finish(file));
      CHECK(w.error().empty());
    }
    CHECK(!fs::exists(scratch));
    std::ifstream in(file, std::ios::binary);
    const std::vector<std::uint8_t> data{std::istreambuf_iterator<char>(in), {}};
    const auto st = schematic::parseSgpk(data);
    CHECK(st.size.x == size.x && st.size.y == size.y && st.size.z == size.z);
    CHECK(st.worldOrigin && *st.worldOrigin == origin);
    CHECK(st.javaFormat.empty());
    int bad = 0;
    for (int x = 0; x < size.x; x++)
      for (int y = 0; y < size.y; y++)
        for (int z = 0; z < size.z; z++) {
          const bool chest = extras && x == chestAt[0] && y == chestAt[1] && z == chestAt[2];
          const int kind = chest ? 6 : kindAt(x, y, z);
          static const char *kNames[] = {"minecraft:air", "minecraft:stone", "minecraft:oak_log", "minecraft:oak_log",
                                         "minecraft:glass", "minecraft:water", "minecraft:chest"};
          const auto idx = st.at(x, y, z);
          if (idx < 0 || std::size_t(idx) >= st.palette.size() || st.palette[std::size_t(idx)].name != kNames[kind]) {
            bad++;
            continue;
          }
          if (kind == 2 || kind == 3) {
            const auto &states = st.palette[std::size_t(idx)].states;
            const auto it = states.find("pillar_axis");
            const auto *v = it == states.end() ? nullptr : std::get_if<std::string>(&it->second);
            if (!v || *v != (kind == 2 ? "x" : "z")) bad++;
          }
        }
    CHECK(bad == 0);
    if (extras) {
      const auto w = st.extraAt(waterAt[0], waterAt[1], waterAt[2]);
      CHECK(w >= 0 && st.palette[std::size_t(w)].name == "minecraft:water");
      CHECK(st.extraAt(waterAt[0] + 1, waterAt[1], waterAt[2]) == schematic::McStructure::kVoid);
      const auto cell = std::size_t(st.index(chestAt[0], chestAt[1], chestAt[2]));
      CHECK(st.blockExtras.count(cell) == 1);
      if (st.blockExtras.count(cell)) {
        const auto &e = st.blockExtras.at(cell);
        CHECK(e.slots.size() == 1 && e.slots[0].id == "minecraft:diamond" && e.slots[0].count == 5);
      }
    }
    fs::remove(file);
  }
  // A chunk left out: no file.
  {
    schematic::SgpkWriter w(scratch, "test", {0, 0, 0}, {20, 1, 1});
    schematic::StructureOut p;
    p.size = {16, 1, 1};
    p.palette = {kinds[1]};
    p.blocks.assign(16, 0);
    CHECK(w.add(p));
    CHECK(!w.finish(file));
  }
  CHECK(!fs::exists(scratch));
  fs::remove(file);
}

static void testBlockEntityData(const char *dir) {
  std::printf("  block entity data\n");
  using nbt::TagType;
  // Writer: nested compounds and lists come back as written.
  {
    nbt::Writer w;
    w.intTag("a", -5);
    w.beginList("L", TagType::Compound);
    for (int i = 0; i < 3; i++) {
      w.beginCompound("ignored");
      w.byteTag("Slot", std::int8_t(i));
      w.stringTag("Name", "minecraft:stone");
      w.endCompound();
    }
    w.endList();
    w.beginCompound("c");
    w.shortTag("s", 300);
    w.endCompound();
    const auto r = parseEntries(w.finish());
    const auto &c = *r.tag->asCompound();
    CHECK(c.find("a") && c.find("a")->asInt() == -5);
    const auto *l = c.find("L") ? c.find("L")->asList() : nullptr;
    CHECK(l && l->items.size() == 3 && l->items[2]->asCompound()->find("Slot")->asInt() == 2);
    CHECK(c.find("c") && c.find("c")->asCompound()->find("s")->asInt() == 300);
    // tag(): any parsed tag copied, int lists included.
    nbt::Writer w2;
    for (const auto &[k, t] : c.entries) w2.tag(k, *t);
    const auto again = parseEntries(w2.finish());
    CHECK(again.tag->asCompound()->entries.size() == 3);
  }
  auto build = [](auto &&fill) {
    nbt::Writer w;
    fill(w);
    return parseEntries(w.finish());
  };
  auto itemsOf = [](const schematic::BlockExtra &e) -> nbt::NamedRoot {
    return e.nbt ? parseEntries(*e.nbt + std::string(1, '\0')) : nbt::NamedRoot{};
  };
  // Java hopper: a renamed item (JSON name), an enchanted sword, a door; Bedrock ids, counts and slots.
  {
    const auto java = build([](nbt::Writer &w) {
      w.stringTag("id", "minecraft:hopper");
      w.intTag("x", 7);
      w.stringTag("CustomName", "{\"text\":\"Sorter\"}");
      w.beginList("Items", TagType::Compound);
      w.beginCompound({});
      w.byteTag("Slot", 0);
      w.stringTag("id", "minecraft:redstone");
      w.intTag("count", 41);
      w.beginCompound("components");
      w.stringTag("minecraft:custom_name", "\"Sort A\"");
      w.endCompound();
      w.endCompound();
      w.beginCompound({});
      w.byteTag("Slot", 1);
      w.stringTag("id", "minecraft:diamond_sword");
      w.byteTag("Count", 1);
      w.beginCompound("components");
      w.beginCompound("minecraft:enchantments");
      w.beginCompound("levels");
      w.intTag("minecraft:sharpness", 5);
      w.endCompound();
      w.endCompound();
      w.intTag("minecraft:damage", 12);
      w.endCompound();
      w.endCompound();
      w.beginCompound({});
      w.byteTag("Slot", 4);
      w.stringTag("id", "minecraft:oak_door");
      w.byteTag("Count", 3);
      w.endCompound();
      w.endList();
    });
    schematic::BlockSpec hopper{"minecraft:hopper", {}};
    const auto e = schematic::readJavaBlockEntity(*java.tag->asCompound(), hopper);
    CHECK(e.slots.size() == 3 && e.slots[0].name == "Sort A" && e.slots[0].count == 41 && e.slots[2].slot == 4 &&
          e.slots[2].id == "minecraft:wooden_door");
    const auto r = itemsOf(e);
    const auto *c = r.tag ? r.tag->asCompound() : nullptr;
    CHECK(c && c->find("CustomName") && *c->find("CustomName")->asString() == "Sorter" && !c->find("x"));
    const auto *items = c && c->find("Items") ? c->find("Items")->asList() : nullptr;
    CHECK(items && items->items.size() == 3);
    if (items && items->items.size() == 3) {
      const auto &a = *items->items[0]->asCompound();
      CHECK(*a.find("Name")->asString() == "minecraft:redstone" && a.find("Count")->asInt() == 41 &&
            a.find("Slot")->asInt() == 0);
      const auto *tag = a.find("tag")->asCompound();
      CHECK(*tag->find("display")->asCompound()->find("Name")->asString() == "Sort A");
      const auto &sword = *items->items[1]->asCompound();
      const auto *st = sword.find("tag")->asCompound();
      CHECK(st->find("Damage")->asInt() == 12);
      const auto *ench = st->find("ench")->asList();
      CHECK(ench && ench->items.size() == 1 && ench->items[0]->asCompound()->find("id")->asInt() == 9 &&
            ench->items[0]->asCompound()->find("lvl")->asInt() == 5);
      CHECK(*items->items[2]->asCompound()->find("Name")->asString() == "minecraft:wooden_door");
    }
  }
  // Java brewing stand: the ingredient goes from slot 3 to Bedrock's slot 0; a box keeps its contents.
  {
    const auto java = build([](nbt::Writer &w) {
      w.beginList("Items", TagType::Compound);
      w.beginCompound({});
      w.byteTag("Slot", 3);
      w.stringTag("id", "minecraft:nether_wart");
      w.byteTag("Count", 2);
      w.endCompound();
      w.endList();
    });
    const auto e = schematic::readJavaBlockEntity(*java.tag->asCompound(), {"minecraft:brewing_stand", {}});
    const auto r = itemsOf(e);
    CHECK(r.tag && r.tag->asCompound()->find("Items")->asList()->items[0]->asCompound()->find("Slot")->asInt() == 0);
    const auto chest = build([](nbt::Writer &w) {
      w.beginList("Items", TagType::Compound);
      w.beginCompound({});
      w.byteTag("Slot", 0);
      w.stringTag("id", "minecraft:red_shulker_box");
      w.byteTag("Count", 1);
      w.beginCompound("components");
      w.beginList("minecraft:container", TagType::Compound);
      w.beginCompound({});
      w.intTag("slot", 26);
      w.beginCompound("item");
      w.stringTag("id", "minecraft:iron_ingot");
      w.intTag("count", 64);
      w.endCompound();
      w.endCompound();
      w.endList();
      w.endCompound();
      w.endCompound();
      w.endList();
    });
    const auto e2 = schematic::readJavaBlockEntity(*chest.tag->asCompound(), {"minecraft:chest", {}}, 1, 0, true);
    CHECK(e2.pairDx == 1 && e2.pairDz == 0);
    const auto r2 = itemsOf(e2);
    const auto &box = *r2.tag->asCompound()->find("Items")->asList()->items[0]->asCompound();
    const auto &inner = *box.find("tag")->asCompound()->find("Items")->asList()->items[0]->asCompound();
    CHECK(*inner.find("Name")->asString() == "minecraft:iron_ingot" && inner.find("Slot")->asInt() == 26 &&
          inner.find("Count")->asInt() == 64);
    CHECK(e2.pairLead && !r2.tag->asCompound()->find("pairlead"));
  }
  // Bedrock: kept as it is, without x, y, z and the pair's coordinates; the pair as an offset.
  {
    const auto bed = build([](nbt::Writer &w) {
      w.stringTag("id", "Chest");
      w.intTag("x", 100);
      w.intTag("y", 64);
      w.intTag("z", -20);
      w.intTag("pairx", 100);
      w.intTag("pairz", -21);
      w.byteTag("pairlead", 0);
      w.byteTag("forceunpair", 1);
      w.beginList("Items", TagType::Compound);
      w.beginCompound({});
      w.byteTag("Slot", 5);
      w.stringTag("Name", "minecraft:hopper");
      w.byteTag("Count", 7);
      w.beginCompound("tag");
      w.beginCompound("display");
      w.stringTag("Name", "Box");
      w.endCompound();
      w.endCompound();
      w.endCompound();
      w.endList();
    });
    const auto e = schematic::readBlockEntity(*bed.tag->asCompound());
    CHECK(e.pairDx == 0 && e.pairDz == -1);
    CHECK(e.slots.size() == 1 && e.slots[0].slot == 5 && e.slots[0].name == "Box" && e.slots[0].count == 7);
    const auto r = itemsOf(e);
    const auto &c = *r.tag->asCompound();
    CHECK(!c.find("x") && !c.find("pairx") && !c.find("pairlead") && !c.find("forceunpair") && !e.pairLead && c.find("Items") && c.find("id"));
    const auto arm = build([](nbt::Writer &w) { w.stringTag("id", "PistonArm"); });
    CHECK(!schematic::readBlockEntity(*arm.tag->asCompound()).nbt);
  }
  // Files: the Java chest's items and the bed's colour go to the game; the Bedrock file's block entities as they are.
  const auto j = schematic::loadStructure(std::string(dir) + "/sgpk_java_be.sgpk");
  const auto &chest = j.blockExtras.at(j.index(0, 0, 0));
  CHECK(chest.nbt && chest.slots.size() >= 2);
  {
    const auto r = itemsOf(j.blockExtras.at(j.index(2, 0, 0)));
    CHECK(r.tag && r.tag->asCompound()->find("color") && r.tag->asCompound()->find("color")->asInt() == 14);
  }
  const auto b = schematic::loadStructure(std::string(dir) + "/sgpk_bedrock_be.sgpk");
  for (const auto &[cell, extra] : b.blockExtras) CHECK(extra.nbt != nullptr);
  CHECK(schematic::javaItemToBedrock("minecraft:sugar_cane") == "minecraft:sugar_cane" &&
        schematic::javaItemToBedrock("minecraft:map") == "minecraft:empty_map" &&
        schematic::javaItemToBedrock("minecraft:repeater") == "minecraft:repeater");
  int aux = 0;
  CHECK(schematic::javaItemToBedrock("minecraft:blue_bed", &aux) == "minecraft:bed" && aux == 11);
  CHECK(schematic::bedrockEnchantment("minecraft:mending") == 26 && schematic::bedrockEnchantment("x:y") == -1);
}

static void testJavaFiles(const char *dir) {
  for (const char *name : {"java_test.litematic", "java_test.schem", "java_test.nbt"}) {
    std::printf("  %s\n", name);
    const auto s = schematic::loadStructure(std::string(dir) + "/" + name);
    CHECK(!s.javaFormat.empty());
    CHECK(s.size.x == 5 && s.size.y == 2 && s.size.z == 3);
    auto nameAt = [&](int x, int y, int z) {
      const auto i = s.at(x, y, z);
      return i < 0 ? std::string("void") : s.palette[std::size_t(i)].name;
    };
    for (int x = 0; x < 5; x++)
      for (int z = 0; z < 3; z++) CHECK(nameAt(x, 0, z) == "minecraft:stone");
    CHECK(nameAt(1, 1, 0) == "minecraft:oak_stairs");
    CHECK(std::get<std::int32_t>(s.palette[std::size_t(s.at(1, 1, 0))].states.at("weirdo_direction")) == 0);
    CHECK(nameAt(2, 1, 1) == "minecraft:oak_slab");
    CHECK(s.extraAt(2, 1, 1) >= 0 && s.palette[std::size_t(s.extraAt(2, 1, 1))].name == "minecraft:water");
    CHECK(s.extraAt(1, 1, 0) < 0);
    CHECK(nameAt(1, 1, 1) == "minecraft:dirt");
    CHECK(nameAt(3, 1, 2) == "void"); // no Bedrock block: left out and reported
    CHECK(s.javaUnknown.size() == 1 && s.javaUnknown[0] == "somemod:machine");
    CHECK(nameAt(4, 1, 2) == "minecraft:glass");
    // Air cells: written as air by Litematica and WorldEdit; left out (kept as they are) by the structure block.
    CHECK(nameAt(0, 1, 0) == (std::string(name).ends_with(".nbt") ? "void" : "minecraft:air"));
    CHECK(s.blockCount() == 15 + 4);
  }
  CHECK(schematic::isStructureFile("a/b.LITEMATIC") && schematic::isStructureFile("x.schem") &&
        schematic::isStructureFile("x.nbt") && !schematic::isStructureFile("x.txt"));
  std::vector<std::uint8_t> plain{10, 0, 0, 0};
  CHECK(schematic::gunzipIfNeeded(plain) == plain);
}

void testPaletteIndex() {
  using schematic::BlockSpec;
  using schematic::StateMap;
  schematic::PaletteIndex idx;
  // oak_stairs: 4 directions x upside down; leaves with and without persistence.
  std::uintptr_t h = 100;
  for (int dir = 0; dir < 4; dir++)
    for (int up = 0; up < 2; up++)
      idx.add("minecraft:oak_stairs", StateMap{{"weirdo_direction", dir}, {"upside_down_bit", up}}, h++);
  idx.add("minecraft:oak_leaves", StateMap{{"persistent_bit", 0}, {"update_bit", 0}}, 200);
  idx.add("minecraft:oak_leaves", StateMap{{"persistent_bit", 1}, {"update_bit", 0}}, 201);
  idx.add("minecraft:air", {}, 1);
  idx.add("minecraft:water", StateMap{{"liquid_depth", 0}}, 2);
  CHECK(idx.size() == 12 && idx.names() == 4);

  BlockSpec stairs{"minecraft:oak_stairs", {{"weirdo_direction", 2}, {"upside_down_bit", 1}}};
  auto m = idx.find(stairs);
  CHECK(m && m->exact && m->handle == 100 + 2 * 2 + 1);
  // A state the game does not know (old name): closest one, flagged.
  BlockSpec odd{"minecraft:oak_stairs", {{"weirdo_direction", 3}, {"facing", std::string("north")}}};
  m = idx.find(odd);
  CHECK(m && !m->exact && (m->handle == 106 || m->handle == 107));
  // Turned placements drop states they cannot turn: any permutation with the rest.
  BlockSpec partial{"minecraft:oak_stairs", {{"upside_down_bit", 1}}};
  m = idx.find(partial);
  CHECK(m && m->exact && (m->handle - 100) % 2 == 1);
  // Volatile states are matched when they can be.
  BlockSpec leaves{"minecraft:oak_leaves", {{"persistent_bit", 1}, {"update_bit", 0}}};
  m = idx.find(leaves);
  CHECK(m && m->exact && m->handle == 201);
  CHECK(!idx.find(BlockSpec{"minecraft:nope", {}}));
  auto rep = idx.replaceable();
  std::sort(rep.begin(), rep.end());
  CHECK(rep.size() == 2 && rep[0] == 1 && rep[1] == 2);
  CHECK(idx.nameOf(103) == "minecraft:oak_stairs" && idx.nameOf(201) == "minecraft:oak_leaves");
  CHECK(idx.nameOf(1) == "minecraft:air" && idx.nameOf(999).empty());
  {
    const auto spec = idx.specOf(201);
    CHECK((spec && spec->name == "minecraft:oak_leaves" && std::get<std::int32_t>(spec->states.at("persistent_bit")) == 1));
    CHECK(!idx.specOf(999));
  }

  idx.add("minecraft:rail", StateMap{{"rail_direction", 0}}, 300);
  idx.add("minecraft:golden_rail", StateMap{{"rail_direction", 1}, {"rail_data_bit", 0}}, 301);
  auto rails = idx.handlesWhere(&schematic::isRail);
  std::sort(rails.begin(), rails.end());
  CHECK(rails.size() == 2 && rails[0] == 300 && rails[1] == 301);
  CHECK(schematic::isRail("minecraft:activator_rail") && schematic::isRail("detector_rail"));
  CHECK(!schematic::isRail("minecraft:rail_block") && !schematic::isRail("minecraft:railing"));
}

void testHeldItem() {
  using schematic::BlockSpec;
  auto item = [](const char *name, schematic::StateMap states = {}) {
    return schematic::heldItemFor(BlockSpec{name, std::move(states)});
  };
  CHECK(item("minecraft:stone").first == "minecraft:stone");
  CHECK(item("minecraft:redstone_wire").first == "minecraft:redstone");
  CHECK(item("minecraft:unpowered_repeater").first == "minecraft:repeater");
  CHECK(item("minecraft:powered_comparator").first == "minecraft:comparator");
  CHECK(item("minecraft:spruce_wall_sign").first == "minecraft:spruce_sign");
  CHECK(item("minecraft:wall_sign").first == "minecraft:oak_sign");
  CHECK(item("minecraft:oak_hanging_sign").first == "minecraft:oak_hanging_sign");
  CHECK(item("minecraft:air").first.empty());
  CHECK(item("minecraft:water", {{"liquid_depth", 0}}).first == "minecraft:water_bucket");
  CHECK(item("minecraft:lava").first == "minecraft:lava_bucket");
  CHECK(item("minecraft:flowing_water", {{"liquid_depth", 0}}).first == "minecraft:water_bucket");
  CHECK(item("minecraft:water", {{"liquid_depth", 4}}).first.empty());
  CHECK(item("minecraft:flowing_lava", {{"liquid_depth", 1}}).first.empty());
  CHECK(schematic::itemFor({"minecraft:water", {}}).first == "minecraft:water_bucket");
  auto slab = item("minecraft:oak_double_slab");
  CHECK(slab.first == "minecraft:oak_slab" && slab.second == 2);
  CHECK(item("minecraft:wooden_door", {{"upper_block_bit", 1}}).first.empty());
  CHECK(item("minecraft:wooden_door", {{"upper_block_bit", 0}}).first == "minecraft:wooden_door");
}

void testShapes() {
  using render::Quad;
  using render::Shape;
  using render::TexFace;
  using schematic::BlockSpec;
  using schematic::StateMap;
  auto upArea = [](const Shape &s, double atY) {
    double a = 0;
    for (const auto &q : s.quads)
      if (q.n.y > 0.9 && std::abs(q.o.y - atY) < 1e-9) a += std::abs(q.u.x * q.v.z - q.u.z * q.v.x);
    return a;
  };
  auto bounds = [](const Shape &s, double &lo, double &hi, char axis) {
    lo = 1e9, hi = -1e9;
    for (const auto &q : s.quads)
      for (const auto &p : {q.o, render::Vec3{q.o.x + q.u.x + q.v.x, q.o.y + q.u.y + q.v.y, q.o.z + q.u.z + q.v.z}}) {
        const double v = axis == 'x' ? p.x : axis == 'y' ? p.y : p.z;
        lo = std::min(lo, v), hi = std::max(hi, v);
      }
  };

  const auto stone = render::blockShape({"minecraft:stone", {}});
  CHECK(stone.full && stone.quads.size() == 6);
  for (const auto &q : stone.quads) CHECK(q.onSide && !q.twoSided);

  const auto slab = render::blockShape({"minecraft:oak_slab", {{"minecraft:vertical_half", std::string("bottom")}}});
  CHECK(!slab.full && slab.quads.size() == 6 && std::abs(upArea(slab, 0.5) - 1) < 1e-9);
  const auto top = render::blockShape({"minecraft:oak_slab", {{"minecraft:vertical_half", std::string("top")}}});
  CHECK(std::abs(upArea(top, 1.0) - 1) < 1e-9);
  CHECK(render::isFullCube({"minecraft:double_stone_block_slab", {}}));

  // Stairs: the faces pressed together are left out; half the top at 0.5, half at 1.
  const auto east = render::blockShape({"minecraft:oak_stairs", StateMap{{"weirdo_direction", 0}}});
  CHECK(east.quads.size() == 11 && std::abs(upArea(east, 0.5) - 0.5) < 1e-9 && std::abs(upArea(east, 1) - 0.5) < 1e-9);
  for (const auto &q : east.quads)
    if (q.n.y > 0.9 && q.o.y > 0.9) CHECK(q.o.x >= 0.5 - 1e-9); // high half to the east
  const auto north = render::blockShape({"minecraft:oak_stairs", StateMap{{"weirdo_direction", 3}}});
  for (const auto &q : north.quads)
    if (q.n.y > 0.9 && q.o.y > 0.9) CHECK(q.o.z + q.v.z <= 0.5 + 1e-9 && q.o.z <= 0.5 + 1e-9);
  const auto upside = render::blockShape({"minecraft:oak_stairs", StateMap{{"upside_down_bit", 1}}});
  CHECK(std::abs(upArea(upside, 1) - 1) < 1e-9); // flat top

  // Rails: flat, sloped toward the named side, curves use the turned texture.
  const auto ns = render::blockShape({"minecraft:rail", StateMap{{"rail_direction", 0}}});
  CHECK(ns.quads.size() == 1 && ns.quads[0].tex == TexFace::Side && ns.quads[0].twoSided);
  CHECK(std::abs(ns.quads[0].v.z - 1) < 1e-9); // texture runs north-south
  const auto ew = render::blockShape({"minecraft:rail", StateMap{{"rail_direction", 1}}});
  CHECK(std::abs(std::abs(ew.quads[0].v.x) - 1) < 1e-9);
  const auto curve = render::blockShape({"minecraft:rail", StateMap{{"rail_direction", 8}}});
  CHECK(curve.quads[0].tex == TexFace::Up);
  const auto risingEast = render::blockShape({"minecraft:rail", StateMap{{"rail_direction", 2}}});
  {
    const auto &q = risingEast.quads[0];
    const render::Vec3 corners[4] = {q.o, {q.o.x + q.u.x, q.o.y + q.u.y, q.o.z + q.u.z},
                                     {q.o.x + q.v.x, q.o.y + q.v.y, q.o.z + q.v.z},
                                     {q.o.x + q.u.x + q.v.x, q.o.y + q.u.y + q.v.y, q.o.z + q.u.z + q.v.z}};
    for (const auto &c : corners) CHECK((c.y > 0.5) == (c.x > 0.5));
  }
  const auto powered = render::blockShape({"minecraft:golden_rail", StateMap{{"rail_direction", 0}, {"rail_data_bit", 1}}});
  CHECK(powered.quads[0].tex == TexFace::Up);

  // Textures by facing: the face toward the facing shows the front, turned blocks turn their textures.
  auto texToward = [](const Shape &s, int x, int y, int z) -> const Quad * {
    for (const auto &q : s.quads)
      if (std::lround(q.n.x) == x && std::lround(q.n.y) == y && std::lround(q.n.z) == z && q.onSide) return &q;
    return nullptr;
  };
  const auto furnace = render::blockShape({"minecraft:furnace", {{"minecraft:cardinal_direction", std::string("east")}}});
  CHECK(texToward(furnace, 1, 0, 0)->tex == TexFace::Front && texToward(furnace, -1, 0, 0)->tex == TexFace::Back);
  CHECK(texToward(furnace, 0, 0, 1)->tex == TexFace::Beside && texToward(furnace, 0, 1, 0)->tex == TexFace::Up);
  CHECK(texToward(furnace, 1, 0, 0)->texRot == 0); // upright
  const auto beehive = render::blockShape({"minecraft:beehive", StateMap{{"direction", 2}}}); // north
  CHECK(texToward(beehive, 0, 0, -1)->tex == TexFace::Front);
  const auto observerUp = render::blockShape({"minecraft:observer", {{"minecraft:facing_direction", std::string("up")}}});
  CHECK(texToward(observerUp, 0, 1, 0)->tex == TexFace::Front && texToward(observerUp, 0, -1, 0)->tex == TexFace::Back);
  CHECK(texToward(observerUp, 1, 0, 0)->tex == TexFace::Beside && texToward(observerUp, 1, 0, 0)->texRot % 2 == 1);
  CHECK(texToward(observerUp, 0, 0, 1)->tex == TexFace::Up || texToward(observerUp, 0, 0, 1)->tex == TexFace::Down);
  { // the arrow on an observer's top (the top of its texture) points to its back, where the signal comes out
    const auto obs = render::blockShape({"minecraft:observer", {{"minecraft:facing_direction", std::string("north")}}});
    CHECK(texToward(obs, 0, 1, 0)->texRot == 2 && texToward(obs, 0, 0, -1)->tex == TexFace::Front);
    const auto obsEast = render::blockShape({"minecraft:observer", {{"minecraft:facing_direction", std::string("east")}}});
    CHECK(texToward(obsEast, 0, 1, 0)->texRot == 3); // texture top drawn on the west (left) edge
    CHECK(texToward(observerUp, 0, 0, 1)->texRot == 2 && texToward(observerUp, 0, 0, -1)->texRot == 2);
  }
  // Piston facing_direction 3 is a head toward the north (Java north); its sides' texture tops point there.
  const auto piston = render::blockShape({"minecraft:piston", StateMap{{"facing_direction", 3}}});
  CHECK(texToward(piston, 0, 0, -1)->tex == TexFace::Up && texToward(piston, 0, 0, 1)->tex == TexFace::Down);
  {
    const auto *q = texToward(piston, 1, 0, 0); // east side: texture right is -z (north) when upright
    CHECK(q->tex == TexFace::Side && q->texRot == 1);
    float s = 0.5f, t = 0.0f; // the top middle of the face shows the left middle of the texture
    render::turnTexture(s, t, 1);
    CHECK(std::abs(s - 0.0f) < 1e-6 && std::abs(t - 0.5f) < 1e-6);
  }
  CHECK(texToward(render::blockShape({"minecraft:piston", StateMap{{"facing_direction", 1}}}), 0, 1, 0)->tex == TexFace::Up);
  const auto dispenserUp = render::blockShape({"minecraft:dispenser", StateMap{{"facing_direction", 1}}});
  CHECK(texToward(dispenserUp, 0, 1, 0)->tex == TexFace::East && texToward(dispenserUp, 1, 0, 0)->tex == TexFace::Up);
  const auto dispenserWest = render::blockShape({"minecraft:dispenser", StateMap{{"facing_direction", 4}}});
  CHECK(texToward(dispenserWest, -1, 0, 0)->tex == TexFace::Front);
  const auto barrel = render::blockShape({"minecraft:barrel", StateMap{{"facing_direction", 5}}});
  CHECK(texToward(barrel, 1, 0, 0)->tex == TexFace::North && texToward(barrel, -1, 0, 0)->tex == TexFace::South);
  CHECK(texToward(barrel, 0, 1, 0)->tex == TexFace::East);
  const auto log = render::blockShape({"minecraft:oak_log", {{"pillar_axis", std::string("x")}}});
  CHECK(texToward(log, 1, 0, 0)->tex != TexFace::Side && texToward(log, 0, 1, 0)->tex == TexFace::Side);
  CHECK(texToward(log, 0, 0, 1)->texRot % 2 == 1); // bark lines lying down
  CHECK(texToward(render::blockShape({"minecraft:oak_log", {{"pillar_axis", std::string("y")}}}), 0, 1, 0)->tex == TexFace::Up);
  {
    // Repeater facing (input) north: the top of its texture (the output end) is drawn toward the south.
    const auto rep = render::blockShape({"minecraft:unpowered_repeater", {{"minecraft:cardinal_direction", std::string("north")}}});
    const Quad *top = nullptr;
    for (const auto &q : rep.quads)
      if (q.n.y > 0.9 && q.t1u - q.t0u > 0.9f) top = &q; // not the torches
    CHECK(top && top->tex == TexFace::Up && top->texRot == 0 && top->o.z == 1 && top->v.z == -1);
    const auto repSouth = render::blockShape({"minecraft:unpowered_repeater", {{"minecraft:cardinal_direction", std::string("south")}}});
    for (const auto &q : repSouth.quads)
      if (q.n.y > 0.9) CHECK(q.texRot == 0 && q.v.z > 0);
  }
  // Hopper: spout toward its facing.
  {
    const auto h = render::blockShape({"minecraft:hopper", StateMap{{"facing_direction", 2}}});
    double lo2, hi2;
    bounds(h, lo2, hi2, 'z');
    CHECK(!h.full && lo2 < 1e-9);
    const auto down = render::blockShape({"minecraft:hopper", StateMap{{"facing_direction", 0}}});
    bounds(down, lo2, hi2, 'y');
    CHECK(lo2 < 1e-9);
  }
  CHECK(texToward(stone, 1, 0, 0)->tex == TexFace::Side && texToward(stone, 1, 0, 0)->texRot == 0);

  // Plants cross; a torch is a post, leaning away from the wall it is on.
  CHECK(render::blockShape({"minecraft:poppy", {}}).quads.size() == 2);
  CHECK(render::blockShape({"minecraft:oak_sapling", {}}).quads.size() == 2);
  {
    double lo2, hi2;
    const auto torch = render::blockShape({"minecraft:torch", {}});
    bounds(torch, lo2, hi2, 'x');
    CHECK(std::abs(lo2 - 7 / 16.0) < 1e-9 && std::abs(hi2 - 9 / 16.0) < 1e-9);
    bounds(render::blockShape({"minecraft:torch", {{"torch_facing_direction", std::string("west")}}}), lo2, hi2, 'x');
    CHECK(lo2 < 0.05 && hi2 < 0.5);
    bounds(render::blockShape({"minecraft:torch", {{"torch_facing_direction", std::string("south")}}}), lo2, hi2, 'z');
    CHECK(lo2 > 0.5 && hi2 > 0.95);
  }
  CHECK(render::blockShape({"minecraft:melon_stem", {}}).quads.size() == 2);
  CHECK(render::blockShape({"minecraft:crimson_stem", {}}).full);

  // Fences: arms only where connects says.
  CHECK(render::connectFamily("minecraft:oak_fence") == render::Family::Fence);
  CHECK(render::connectFamily("minecraft:glass_pane") == render::Family::Pane);
  CHECK(render::connectFamily("minecraft:oak_fence_gate") == render::Family::None);
  double lo, hi;
  const auto post = render::blockShape({"minecraft:oak_fence", {}}, [](int, int) { return false; });
  bounds(post, lo, hi, 'z');
  CHECK(lo > 0.3 && hi < 0.7);
  const auto armN = render::blockShape({"minecraft:oak_fence", {}}, [](int dx, int dz) { return dx == 0 && dz == -1; });
  bounds(armN, lo, hi, 'z');
  CHECK(lo < 1e-9 && hi < 0.7);
  CHECK(render::joins(render::Family::Fence, {"minecraft:stone", {}}, 1, 0));
  CHECK(render::joins(render::Family::Fence, {"minecraft:spruce_fence", {}}, 1, 0));
  CHECK(!render::joins(render::Family::Fence, {"minecraft:air", {}}, 1, 0));
  CHECK(!render::joins(render::Family::Pane, {"minecraft:oak_slab", {}}, 1, 0));

  // Doors: facing east, closed, against the west side; trapdoors closed lie flat.
  const auto door = render::blockShape({"minecraft:oak_door", StateMap{{"direction", 0}}});
  bounds(door, lo, hi, 'x');
  CHECK(lo < 1e-9 && hi < 0.2);
  const auto trap = render::blockShape({"minecraft:oak_trapdoor", {}});
  bounds(trap, lo, hi, 'y');
  CHECK(lo < 1e-9 && hi < 0.2);
  const auto trapOpen = render::blockShape({"minecraft:oak_trapdoor", StateMap{{"open_bit", 1}, {"direction", 3}}});
  bounds(trapOpen, lo, hi, 'z');
  CHECK(lo > 0.8); // facing north: against the south side

  // Turning a shape like a placement: east stairs turned once face south.
  auto turned = east;
  render::transformShape(turned, false, false, 1);
  for (const auto &q : turned.quads)
    if (q.n.y > 0.9 && q.o.y > 0.9) CHECK(q.o.z >= 0.5 - 1e-9 || q.o.z + q.v.z >= 0.5 - 1e-9);
  // Faces pressed together: hidden when the neighbour's face covers them.
  auto eastFace = [](const Shape &s) {
    for (const auto &q : s.quads)
      if (q.onSide && q.n.x > 0.9) return q;
    return Quad{};
  };
  CHECK(render::hiddenBy(eastFace(slab), slab));
  CHECK(render::hiddenBy(eastFace(slab), stone));
  CHECK(!render::hiddenBy(eastFace(stone), slab));
  CHECK(!render::hiddenBy(eastFace(east), east)); // full-height side against the low step
  CHECK(!render::hiddenBy(eastFace(slab), top));
  auto mirrored = east;
  render::transformShape(mirrored, true, false, 0);
  for (const auto &q : mirrored.quads)
    if (q.n.y > 0.9 && q.o.y > 0.9) CHECK(q.o.x + q.u.x <= 0.5 + 1e-9 && q.o.x <= 0.5 + 1e-9);
}

static void testFigures() {
  using render::Figure;
  using render::FigureKind;
  const auto area = [](const std::vector<render::FigureQuad> &qs) {
    long a = 0;
    for (const auto &q : qs) a += long(q.u1 - q.u0) * long(q.v1 - q.v0);
    return a;
  };
  Figure sphere;
  sphere.kind = FigureKind::Sphere, sphere.radius = 1, sphere.x = 10, sphere.y = 64, sphere.z = -5;
  auto qs = render::figureQuads(sphere, 100000);
  CHECK(area(qs) == 30); // a plus shape: 7 blocks
  for (const auto &q : qs) {
    if (q.axis == 1) CHECK(q.plane >= 63 && q.plane <= 66);
    if (q.axis == 0) CHECK(q.plane >= 9 && q.plane <= 12);
  }
  Figure box;
  box.kind = FigureKind::Box, box.radius = 1, box.height = 2;
  qs = render::figureQuads(box, 100000);
  CHECK(qs.size() == 6);
  CHECK(area(qs) == 42);
  // Lying along X: the tops face east and west.
  box.axis = 1;
  qs = render::figureQuads(box, 100000);
  CHECK(qs.size() == 6 && area(qs) == 42);
  int xFaces = 0;
  for (const auto &q : qs)
    if (q.axis == 0) {
      xFaces++;
      CHECK((q.u1 - q.u0) * (q.v1 - q.v0) == 9);
      CHECK(q.plane == (q.high ? 2 : 0));
    }
  CHECK(xFaces == 2);
  // A circle keeps its ring: no block at the centre.
  Figure circle;
  circle.kind = FigureKind::Circle, circle.radius = 3;
  qs = render::figureQuads(circle, 100000);
  for (const auto &q : qs)
    if (q.axis == 1) CHECK(!(q.u0 <= 0 && q.u1 > 0 && q.v0 <= 0 && q.v1 > 0));
  // A cone narrows: the top is one block.
  Figure cone;
  cone.kind = FigureKind::Cone, cone.radius = 3, cone.height = 4;
  qs = render::figureQuads(cone, 100000);
  int topY = -100;
  for (const auto &q : qs)
    if (q.axis == 1 && q.high) topY = std::max(topY, q.plane);
  CHECK(topY == 4);
  for (const auto &q : qs)
    if (q.axis == 1 && q.high && q.plane == 4) CHECK(q.u0 == 0 && q.u1 == 1 && q.v0 == 0 && q.v1 == 1);
  // A dome starts at the centre block.
  Figure dome;
  dome.kind = FigureKind::Dome, dome.radius = 4, dome.y = 70;
  qs = render::figureQuads(dome, 100000);
  for (const auto &q : qs)
    if (q.axis == 1 && !q.high) CHECK(q.plane == 70);
  // Planes: filled at spacing 1, a grid with a border otherwise.
  Figure plane;
  plane.kind = FigureKind::Plane, plane.width = 4, plane.depth = 3, plane.y = 5;
  qs = render::figureQuads(plane, 100000);
  CHECK(area(qs) == 2 * 12 + 2 * (4 + 3));
  plane.width = plane.depth = 5, plane.spacing = 2;
  qs = render::figureQuads(plane, 100000);
  long tops = 0;
  for (const auto &q : qs)
    if (q.axis == 1 && q.high) tops += long(q.u1 - q.u0) * long(q.v1 - q.v0);
  CHECK(tops == 21); // 3 rows and 3 columns of 5, crossing 9 times
  plane.plane = 1; // upright, facing north and south
  qs = render::figureQuads(plane, 100000);
  for (const auto &q : qs)
    if (q.axis == 2) CHECK(q.plane == (q.high ? 1 : 0));
  // Too many faces.
  Figure big;
  big.kind = FigureKind::Sphere, big.radius = 200;
  std::string error;
  CHECK(render::figureQuads(big, 1000, &error).empty() && !error.empty());
  CHECK(render::figureUses(FigureKind::Frustum, "topRadius") && !render::figureUses(FigureKind::Cone, "topRadius"));
  CHECK(!render::figureUses(FigureKind::Sphere, "axis") && render::figureUses(FigureKind::Plane, "plane"));
  // The mesh: four corners per rectangle, lines only when asked.
  box = Figure{};
  box.kind = FigureKind::Box, box.radius = 1, box.height = 2, box.x = 100, box.style = 1;
  const double eye[3] = {100.5, 70.6, 0.5};
  std::vector<std::string> skipped;
  auto mesh = game::helpers::buildFigures({box, big}, eye, &skipped);
  CHECK(mesh && mesh->vertices.size() == 24 && mesh->indices.size() == 36);
  CHECK(skipped.size() == 1);
  for (const auto &v : mesh->vertices) {
    CHECK(v.color[3] == 0);
    CHECK(v.pos[0] >= -1.01f && v.pos[0] <= 2.01f && v.pos[1] >= -70.01f && v.pos[1] <= -67.99f);
  }
  CHECK(!game::helpers::buildFigures({}, eye));
}

static void testMips() {
  using lamium::render::atlasMips;
  // Two 4 px tiles: solid red, and green leaves on one pixel of every 2 x 2 (the rest clear black).
  const int w = 8, h = 4;
  std::vector<std::uint8_t> rgba(std::size_t(w) * h * 4, 0);
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      auto *px = &rgba[(std::size_t(y) * w + std::size_t(x)) * 4];
      if (x < 4) px[0] = 255, px[3] = 255;
      else if (x % 2 == 0 && y % 2 == 0) px[1] = 255, px[3] = 255;
    }
  const auto levels = atlasMips(rgba, w, h, 4);
  CHECK(levels.size() == 2);
  CHECK(levels.size() == 2 && levels[0].size() == 4u * 2 * 4 && levels[1].size() == 2u * 1 * 4);
  if (levels.size() != 2) return;
  for (const auto &level : levels) {
    const int lw = level.size() == 32 ? 4 : 2, lt = lw / 2;
    int shown = 0;
    for (std::size_t i = 0; i < level.size() / 4; i++) {
      const auto *px = &level[i * 4];
      if (int(i % std::size_t(lw)) < lt) { // the red tile: nothing of the green one
        CHECK(px[0] == 255 && px[1] == 0 && px[3] == 255);
      } else if (px[3] >= 128) { // leaves: still there, and green, not darkened by the clear pixels
        shown++;
        CHECK(px[1] == 255 && px[0] == 0);
      }
    }
    CHECK(shown >= 1); // a quarter of the pixels: without the scaling the alpha test drops them all
  }
  CHECK(atlasMips(rgba, w, h, 3).empty());     // not a power of two
  CHECK(atlasMips(rgba, w, h + 1, 4).empty()); // not whole tiles
}

static void testGhostMesh() {
  using namespace lamium;
  namespace gl = game::ghostgl;
  const auto stone = render::blockShape({"minecraft:stone", {}});
  auto atlas = std::make_shared<gl::Atlas>();
  atlas->width = atlas->height = atlas->tile = 16;
  atlas->rgba.assign(16 * 16 * 4, 255);
  atlas->tileOf.assign(render::kTexFaces, 0);
  auto shapeOf = [&](int) -> const render::Shape & { return stone; };
  auto noJoin = [](const render::MeshCell &, render::Shape &) { return false; };
  const std::vector<render::MeshCell> cells = {{0, 0, 0, 0}};
  // The top face of the ghost (y = 1 at every corner): its corners' light by x and z.
  auto top = [](const gl::Mesh &m, std::size_t from) {
    std::map<std::pair<int, int>, float> light;
    for (std::size_t i = from; i + 4 <= m.vertices.size(); i += 4) {
      bool up = true;
      for (std::size_t k = 0; k < 4; k++) up = up && m.vertices[i + k].pos[1] == 1;
      if (up)
        for (std::size_t k = 0; k < 4; k++)
          light[{int(m.vertices[i + k].pos[0]), int(m.vertices[i + k].pos[2])}] = m.vertices[i + k].shade;
    }
    return light;
  };

  // A built stone east of the ghost, a stone of the structure on top of it (not built yet).
  render::MeshWorld world;
  world.built = {{1, 0, 0}};
  world.fullAt = [](int x, int y, int z) { return (x == 1 && y == 0 && z == 0) || (x == 1 && y == 1 && z == 0); };
  auto m = render::ghostMesh({0, 0, 0}, cells, atlas, shapeOf, noJoin, &world);
  CHECK(m->occluderIndexCount == 36);               // the built stone's six faces
  CHECK(m->indices.size() == 36 + 5 * 6);            // the ghost's face against it left out
  CHECK(m->vertices.size() == 24 + 5 * 4);
  auto light = top(*m, 24);
  CHECK(light.size() == 4);
  CHECK(std::abs(light[std::make_pair(1, 0)] - 0.85f) < 1e-4f && std::abs(light[std::make_pair(1, 1)] - 0.85f) < 1e-4f); // the stone beside
  CHECK(light[std::make_pair(0, 0)] == 1 && light[std::make_pair(0, 1)] == 1);

  // Only a corner: that vertex darker, and the quad split so it is in one triangle only.
  world.built.clear();
  world.fullAt = [](int x, int y, int z) { return x == 1 && y == 1 && z == 1; };
  m = render::ghostMesh({0, 0, 0}, cells, atlas, shapeOf, noJoin, &world);
  CHECK(m->occluderIndexCount == 0 && m->indices.size() == 36);
  light = top(*m, 0);
  CHECK(std::abs(light[std::make_pair(1, 1)] - 0.85f) < 1e-4f && light[std::make_pair(0, 0)] == 1 && light[std::make_pair(1, 0)] == 1 && light[std::make_pair(0, 1)] == 1);
  for (std::size_t i = 0; i < m->indices.size(); i += 6) {
    std::uint32_t dark = ~0u;
    for (std::size_t k = i; k < i + 6; k++)
      if (m->vertices[m->indices[k]].shade < m->vertices[m->indices[i]].shade - 0.01f ||
          m->vertices[m->indices[k]].shade > m->vertices[m->indices[i]].shade + 0.01f)
        dark = 0;
    if (dark == ~0u) continue; // all alike
    std::map<std::uint32_t, int> uses;
    for (std::size_t k = i; k < i + 6; k++) uses[m->indices[k]]++;
    float least = 2;
    std::uint32_t at = 0;
    for (auto [v, n] : uses)
      if (m->vertices[v].shade < least) least = m->vertices[v].shade, at = v;
    CHECK(uses[at] == 1);
  }

  // Without a world: as before, no shading and no occluders.
  m = render::ghostMesh({0, 0, 0}, cells, atlas, shapeOf, noJoin);
  CHECK(m->occluderIndexCount == 0 && m->indices.size() == 36);
  for (const auto &[at, l] : top(*m, 0)) CHECK(l == 1);

  // Every triangle counter-clockwise seen from outside (back faces can be skipped), the occluders too.
  world.built = {{1, 0, 0}};
  world.fullAt = {};
  m = render::ghostMesh({0, 0, 0}, cells, atlas, shapeOf, noJoin, &world);
  CHECK(m->frontFaces);
  int outward = 0, inward = 0;
  for (std::size_t i = 0; i + 3 <= m->indices.size(); i += 3) {
    const float *p[3];
    for (int k = 0; k < 3; k++) p[k] = m->vertices[m->indices[i + std::size_t(k)]].pos;
    const float e1[3] = {p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]};
    const float e2[3] = {p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]};
    const float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
    const float centre = i < m->occluderIndexCount ? 1.5f : 0.5f; // the cube's centre along x
    const float mid[3] = {(p[0][0] + p[1][0] + p[2][0]) / 3 - centre, (p[0][1] + p[1][1] + p[2][1]) / 3 - 0.5f,
                          (p[0][2] + p[1][2] + p[2][2]) / 3 - 0.5f};
    (n[0] * mid[0] + n[1] * mid[1] + n[2] * mid[2] > 0 ? outward : inward)++;
  }
  CHECK(inward == 0 && outward == int(m->indices.size() / 3));
  // Blocks already there that are no whole cubes hide too: after the cubes, without shading; not those one sees through.
  {
    render::MeshWorld part;
    const std::vector<schematic::BlockSpec> kinds = {{"minecraft:stone", {}}, {"minecraft:glass", {}},
        {"minecraft:oak_stairs", {{"weirdo_direction", 0}, {"upside_down_bit", 0}}}, {"minecraft:red_stained_glass", {}}};
    std::vector<render::Shape> kindShapes;
    for (const auto &k : kinds) kindShapes.push_back(render::blockShape(k));
    auto pictures = std::make_shared<gl::Atlas>();
    pictures->tile = 16, pictures->width = 64, pictures->height = 16;
    pictures->rgba.assign(64 * 16 * 4, 255);
    for (int y = 0; y < 16; y++)
      for (int x = 0; x < 16; x++) {
        if (x > 1 && x < 14) pictures->rgba[std::size_t(y * 64 + 16 + x) * 4 + 3] = 0;
        pictures->rgba[std::size_t(y * 64 + 48 + x) * 4 + 3] = 102;
      }
    for (int i = 0; i < int(kinds.size()) * render::kTexFaces; i++) pictures->tileOf.push_back(i / render::kTexFaces);
    const auto kindOf = [&](int i) -> const render::Shape & { return kindShapes[std::size_t(i)]; };
    const auto noArms = [](const render::MeshCell &, render::Shape &) { return false; };
    const auto stairs = kindShapes[2].quads.size() * 6;
    part.shapes = {{1, 0, 0, 2}};
    m = render::ghostMesh({0, 0, 0}, cells, pictures, kindOf, noArms, &part);
    CHECK(m->occluderIndexCount == 0 && m->cutoutIndexCount == stairs && m->hiding() == stairs && m->indices.size() == stairs + 36);
    part.built = {{2, 0, 0}}; // a cube against one of its sides
    m = render::ghostMesh({0, 0, 0}, cells, pictures, kindOf, noArms, &part);
    CHECK(m->occluderIndexCount == 36 && m->cutoutIndexCount < stairs && m->cutoutIndexCount >= stairs - 12);
    part.built.clear();
    part.shapes = {{1, 0, 0, 1}, {2, 0, 0, 1}, {0, 5, 0, 3}}; // two glass blocks side by side; stained glass hides nothing
    part.shapeAt = [](int x, int y, int z) { return y == 0 && z == 0 && (x == 1 || x == 2) ? 1 : -1; };
    m = render::ghostMesh({0, 0, 0}, cells, pictures, kindOf, noArms, &part);
    CHECK(m->cutoutIndexCount == 60 && m->clearIndexCount == 0 && m->indices.size() == 96);
    m = render::ghostMesh({0, 0, 0}, {}, pictures, kindOf, noArms, &part);
    CHECK(m->cutoutIndexCount == 60 && m->hiding() == m->indices.size());
  }
  // How a block of the world stands: a door's halves each know a part of it.
  {
    const schematic::StateMap lower = {{"minecraft:cardinal_direction", std::string("east")}, {"open_bit", 1}, {"door_hinge_bit", 0}, {"upper_block_bit", 0}};
    const schematic::StateMap upper = {{"minecraft:cardinal_direction", std::string("south")}, {"open_bit", 0}, {"door_hinge_bit", 1}, {"upper_block_bit", 1}};
    for (const bool top : {false, true}) {
      const auto seen = render::asSeen("minecraft:wooden_door", top ? upper : lower, top ? &lower : &upper);
      CHECK(seen.states.at("open_bit") == schematic::StateValue(1) && seen.states.at("door_hinge_bit") == schematic::StateValue(1));
      CHECK(seen.states.at("minecraft:cardinal_direction") == schematic::StateValue(std::string("east")));
      CHECK(seen.states.at("upper_block_bit") == schematic::StateValue(int(top)));
      auto want = seen;
      CHECK(!render::standsOtherwise(seen, want));
      want.states["open_bit"] = 0;
      CHECK(render::standsOtherwise(seen, want));
    }
    CHECK(render::asSeen("minecraft:wooden_door", upper, nullptr).states == upper);
    CHECK(!render::standsOtherwise({"minecraft:barrel", {{"open_bit", 1}}}, {"minecraft:barrel", {{"open_bit", 0}}}));
    // The right block, its neighbours not there yet: as the world has it.
    CHECK(render::standsOtherwise({"minecraft:fence_gate", {{"in_wall_bit", 0}}}, {"minecraft:fence_gate", {{"in_wall_bit", 1}}}));
    const schematic::BlockSpec turn = {"minecraft:oak_stairs", {{"minecraft:corner", std::string("outer_left")}, {"weirdo_direction", 0}}},
                               straight = {"minecraft:oak_stairs", {{"minecraft:corner", std::string("none")}, {"weirdo_direction", 0}}},
                               before = {"minecraft:oak_stairs", {{"weirdo_direction", 0}}}; // an older game does not say
    CHECK(render::standsOtherwise(straight, turn) && !render::standsOtherwise(turn, turn) && !render::standsOtherwise(straight, before));
    CHECK(render::standsOtherwise(turn, before) && !render::standsOtherwise(before, turn));
    schematic::BlockSpec wall = {"minecraft:cobblestone_wall", {{"wall_post_bit", 1}, {"wall_connection_type_east", std::string("short")}}}, post = wall;
    post.states["wall_connection_type_east"] = std::string("none");
    CHECK(render::standsOtherwise(post, wall) && !render::standsOtherwise(wall, wall));
    const schematic::BlockSpec old = {"minecraft:oak_fence", {}};
    schematic::BlockSpec fence = old;
    for (const auto side : {"north", "east", "south", "west"}) fence.states["minecraft:connection_" + std::string(side)] = std::string(side) == "east";
    CHECK(!render::standsOtherwise(old, old) && render::standsOtherwise(fence, old));
    CHECK(render::seenShape(old).quads.size() == render::blockShape(old).quads.size());
    const auto arm = render::seenShape(fence);
    CHECK(arm.quads.size() == render::blockShape(old, [](int dx, int) { return dx > 0; }).quads.size() && arm.quads.size() > render::blockShape(old).quads.size());
    double east = 0, west = 1;
    for (const auto &q : arm.quads) east = std::max({east, q.o.x, q.o.x + q.u.x, q.o.x + q.v.x}), west = std::min({west, q.o.x, q.o.x + q.u.x, q.o.x + q.v.x});
    CHECK(east == 1 && west > 0.3);
  }
  // A texture with clear parts (glass): each face once more at the end, to fill.
  {
    auto glass = std::make_shared<gl::Atlas>(*atlas);
    glass->rgba[3] = 0;
    m = render::ghostMesh({0, 0, 0}, cells, glass, shapeOf, noJoin);
    CHECK(m->clearIndexCount == 36 && m->indices.size() == 72);
    CHECK(std::equal(m->indices.begin(), m->indices.begin() + 36, m->indices.begin() + 36));
  }
  // Stone next to glass: one sees the stone's face through it, not the glass's against the stone. Glass next to glass: neither.
  {
    const std::vector<render::Shape> shapes = {stone, render::blockShape({"minecraft:glass", {}}), render::blockShape({"minecraft:oak_leaves", {}})};
    const auto faces = [&](int left, int right) {
      const std::vector<render::MeshCell> two = {{0, 0, 0, left}, {1, 0, 0, right}};
      auto four = std::make_shared<gl::Atlas>(*atlas);
      four->tileOf.assign(shapes.size() * render::kTexFaces, 0);
      return render::ghostMesh({0, 0, 0}, two, four, [&](int i) -> const render::Shape & { return shapes[std::size_t(i)]; }, noJoin)->indices.size() / 6;
    };
    CHECK(!shapes[0].clear && shapes[1].full && shapes[1].clear && shapes[2].clear);
    CHECK(faces(0, 0) == 10 && faces(0, 1) == 11 && faces(1, 0) == 11 && faces(1, 1) == 10 && faces(1, 2) == 10);
  }
  // Two panes side by side, and two fences: no ends between their arms.
  for (const char *name : {"minecraft:glass_pane", "minecraft:oak_fence"}) {
    const auto alone = render::blockShape({name, {}});
    const std::vector<render::MeshCell> two = {{0, 0, 0, 0}, {1, 0, 0, 0}};
    const auto join = [&](const render::MeshCell &c, render::Shape &out) {
      out = render::blockShape({name, {}}, [&](int dx, int dz) { return dz == 0 && dx == (c.x ? -1 : 1); });
      return true;
    };
    m = render::ghostMesh({0, 0, 0}, two, atlas, [&](int) -> const render::Shape & { return alone; }, join);
    int between = 0, quads = 0;
    for (std::size_t i = 0; i + 4 <= m->vertices.size(); i += 4, quads++) {
      bool on = true;
      for (std::size_t k = 0; k < 4; k++) on = on && m->vertices[i + k].pos[0] == 1;
      between += on;
    }
    render::Shape arm;
    join({0, 0, 0, 0}, arm);
    int ends = 0;
    for (const auto &q : arm.quads) ends += q.onSide && q.n.x > 0.5;
    CHECK(ends > 0 && between == 0 && quads == 2 * (int(arm.quads.size()) - ends));
  }
  // Which blocks of a 3 x 3 x 3 cube one can see: the middle one only through something that is not a whole opaque cube.
  {
    const auto middle = [](const char *in, const char *around, const char *top) {
      schematic::McStructure s;
      s.size = {3, 3, 3};
      s.palette = {{std::string("minecraft:") + around, {}}, {std::string("minecraft:") + in, {}}, {std::string("minecraft:") + top, {}}};
      s.blocks.assign(27, 0);
      s.blocks[s.index(1, 1, 1)] = 1;
      s.blocks[s.index(1, 2, 1)] = 2;
      int count = 0;
      bool seen = false;
      render::eachExposed(s, [&](int x, int y, int z) { count++, seen = seen || (x == 1 && y == 1 && z == 1); });
      CHECK(count == (seen ? 27 : 26) - (std::string_view(top) == "air"));
      return seen;
    };
    CHECK(!middle("chest", "stone", "stone") && middle("chest", "stone", "air") && middle("chest", "stone", "unpowered_repeater"));
    CHECK(middle("stone", "glass", "stone") && middle("chest", "glass", "glass") && !middle("glass", "glass", "stone"));
    CHECK(!middle("oak_leaves", "oak_leaves", "oak_leaves") && middle("unpowered_repeater", "stone", "redstone_wire"));
  }
  // A plant: seen from both sides, so each of its quads both ways round.
  const auto grass = render::blockShape({"minecraft:short_grass", {}});
  auto grassOf = [&](int) -> const render::Shape & { return grass; };
  m = render::ghostMesh({0, 0, 0}, cells, atlas, grassOf, noJoin);
  CHECK(!grass.quads.empty() && grass.quads[0].twoSided && m->indices.size() == grass.quads.size() * 12);

  // The camera's matrix: below zero as it is, above zero mirrored.
  {
    const float t = 1.0f / std::tan(35.0f * 3.14159265f / 180.0f), n = 0.05f, f = 200;
    const float proj[16] = {t / 1.5f, 0, 0, 0, 0, t, 0, 0, 0, 0, (f + n) / (n - f), -1, 0, 0, 2 * f * n / (n - f), 0};
    CHECK(render::determinant(proj) < 0);
    float mirrored[16];
    std::copy(proj, proj + 16, mirrored);
    mirrored[0] = -mirrored[0];
    CHECK(render::determinant(mirrored) > 0);
    const float turned[16] = {0, 0, -1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 3, -2, 7, 1}; // a quarter turn and a move
    float both[16];
    for (int c = 0; c < 4; c++)
      for (int r = 0; r < 4; r++) {
        float sum = 0;
        for (int k = 0; k < 4; k++) sum += proj[k * 4 + r] * turned[c * 4 + k];
        both[c * 4 + r] = sum;
      }
    CHECK(render::determinant(both) < 0);
  }

  for (const char *n : {"glass", "red_stained_glass", "oak_leaves", "ice", "slime", "honey_block"})
    CHECK(render::blockShape({std::string("minecraft:") + n, {}}).clear);
  for (const char *n : {"packed_ice", "blue_ice", "stone", "hay_block", "glass_pane"})
    CHECK(!render::blockShape({std::string("minecraft:") + n, {}}).clear);
}

static void testHelpers() {
  using namespace lamium::game;
  // A stone block with redstone dust (power 15) on it, and dust with no power next to it.
  PowerSnapshot ps;
  ps.minX = 0, ps.minY = 63, ps.minZ = 0, ps.sx = 2, ps.sy = 2, ps.sz = 1;
  ps.kinds = {1, 1, 0, 0};
  ps.cells.push_back({0, 64, 0, 15, 0.0f, true});
  ps.cells.push_back({1, 64, 0, 0, 0.0f, true});
  helpers::Options o;
  o.redstone = true;
  auto m = helpers::build(&ps, nullptr, o);
  // 15: 10 pieces, 0: 6, as the shader pack draws them.
  CHECK(m && (m->indices.size() - m->occluderIndexCount) / 6 == 16);
  CHECK(m->occluderIndexCount / 6 == 2); // the two tops; the rest of the neighbours are outside the box
  // In the middle of each block's top, just above it.
  double minX = 1e9, maxX = -1e9, minY = 1e9, minZ = 1e9, maxZ = -1e9;
  for (std::size_t i = m->occluderIndexCount; i < m->indices.size(); i++) {
    const auto &v = m->vertices[m->indices[i]];
    minX = std::min(minX, v.pos[0] + m->origin[0]);
    maxX = std::max(maxX, v.pos[0] + m->origin[0]);
    minZ = std::min(minZ, v.pos[2] + m->origin[2]);
    maxZ = std::max(maxZ, v.pos[2] + m->origin[2]);
    minY = std::min(minY, double(v.pos[1]) + m->origin[1]);
  }
  CHECK(minX > 0.39 && maxX < 1.61 && minZ > 0.38 && maxZ < 0.62 && minY > 64.0 && minY < 64.1);
  o.hideZero = true;
  auto m2 = helpers::build(&ps, nullptr, o);
  CHECK(m2 && (m2->indices.size() - m2->occluderIndexCount) / 6 == 10);
  ps.cells.pop_back();
  ps.cells.back().power = 0;
  CHECK(!helpers::build(&ps, nullptr, o));
  CHECK(helpers::font()->rgba[3] == 255);
  CHECK(m->kinds == ghostgl::kHelperWhite);

  // Chunk borders on a flat floor (tops at y 65, inside a section) around x, z 0..32: lines 1/32 wide on each side
  // of the borders in the contrast colour; blue only at the chunk corners (the sections' upright edges).
  SurfaceMap sm;
  sm.minX = 0, sm.minZ = 0, sm.size = 33;
  sm.top.assign(33 * 33, 64);
  sm.full.assign(33 * 33, 1);
  helpers::Options oc;
  oc.chunks = true;
  oc.eye[0] = 10, oc.eye[1] = 67, oc.eye[2] = 10;
  auto mc = helpers::build(nullptr, &sm, oc);
  CHECK(mc && (mc->kinds & ghostgl::kHelperContrast));
  std::size_t blueQuads = 0;
  for (std::size_t i = mc->occluderIndexCount; i < mc->indices.size(); i += 6)
    blueQuads += mc->vertices[mc->indices[i]].color[0] == 0 && mc->vertices[mc->indices[i]].color[2] == 255;
  CHECK(blueQuads > 0 && blueQuads <= 9 * 8); // each corner: four blocks, two pieces each
  bool nearBorder = true;
  for (std::size_t i = mc->occluderIndexCount; i < mc->indices.size(); i++) {
    const auto &v = mc->vertices[mc->indices[i]];
    const double x = v.pos[0] + mc->origin[0], z = v.pos[2] + mc->origin[2];
    const auto near = [](double a) {
      const double r = std::fmod(a + 1600.0, 16.0);
      return r <= 3 / 32.0 + 1e-6 || r >= 16 - 3 / 32.0 - 1e-6 || std::fmod(a + 1600.0, 1.0) < 1e-6;
    };
    if (!near(x) && !near(z)) nearBorder = false;
  }
  CHECK(nearBorder);
  // A floor whose tops are on a section edge (y 64 = 4 × 16): the chunk edge strips there turn blue.
  sm.top.assign(33 * 33, 63);
  auto mb = helpers::build(nullptr, &sm, oc);
  std::size_t blueB = 0;
  for (std::size_t i = mb->occluderIndexCount; i < mb->indices.size(); i += 6)
    blueB += mb->vertices[mb->indices[i]].color[0] == 0 && mb->vertices[mb->indices[i]].color[2] == 255;
  CHECK(blueB > blueQuads * 4);
  // Tops that are not full blocks (a campfire, a slab) are not outlined.
  sm.full.assign(33 * 33, 0);
  auto mn = helpers::build(nullptr, &sm, oc);
  CHECK(!mn || mn->indices.size() == mn->occluderIndexCount);
}

// 灵魂出窍的纯逻辑（来自 SoulFreecam 的测试）
static bool soulNear(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) < eps; }

static void testSoul() {
  using namespace soul;
    // 单位四元数：前方 = (0,0,-1)
    {
        const Vec3 f = forwardOf(Quat{});
        CHECK(soulNear(f.x, 0) && soulNear(f.y, 0) && soulNear(f.z, -1));
    }
    // 绕 Y 轴转 90°：(0,0,-1) -> (-1,0,0)
    {
        const float s = std::sqrt(0.5f);
        const Vec3 f = forwardOf(Quat{0, s, 0, s});
        CHECK(soulNear(f.x, -1) && soulNear(f.y, 0) && soulNear(f.z, 0));
    }
    // 没开时 step 不动
    {
        Soul so;
        const Vec3 p = so.step(Quat{}, Input{0, -1, 0}, 1.f, Settings{});
        CHECK(!so.active() && soulNear(p.z, 0));
    }
    // 向前飞 1 秒 = speed 格
    {
        Soul so;
        so.start({10, 64, 10});
        Settings st;
        st.speed = 8;
        const Vec3 p = so.step(Quat{}, Input{0, -1, 0}, 1.f, st);
        CHECK(soulNear(p.x, 10) && soulNear(p.y, 64) && soulNear(p.z, 2));
    }
    // 前+上 归一化：总位移仍为 speed*dt
    {
        Soul so;
        so.start({0, 64, 0});
        Settings st;
        st.speed = 10;
        so.step(Quat{}, Input{0, -1, 1}, 0.5f, st);
        CHECK(soulNear(so.distance(), 5.f, 1e-3f));
    }
    // 半径拴绳
    {
        Soul so;
        so.start({0, 64, 0});
        Settings st;
        st.speed = 100;
        st.maxDistance = 16;
        for (int i = 0; i < 10; ++i) so.step(Quat{}, Input{0, 0, 1}, 1.f, st);
        CHECK(soulNear(so.distance(), 16.f, 1e-3f));
        CHECK(soulNear(so.position().y, 80.f, 1e-3f));
    }
    // 摇杆推一半 = 半速；视角转 90° 后前进方向跟着转，竖直不受视角影响
    {
        Soul so;
        so.start({0, 64, 0});
        Settings st;
        st.speed = 10;
        const float r = std::sqrt(0.5f);
        so.step(Quat{0, r, 0, r}, Input{0, -0.5f, 0}, 1.f, st);
        CHECK(soulNear(so.position().x, -5.f, 1e-3f) && soulNear(so.position().z, 0.f, 1e-3f));
        so.step(Quat{0, r, 0, r}, Input{0, 0, -1}, 0.5f, st);
        CHECK(soulNear(so.position().y, 59.f, 1e-3f));
    }
    // 关掉后保持 inactive
    {
        Soul so;
        so.start({1, 2, 3});
        so.stop();
        CHECK(!so.active());
    }
    // 校验器：30 帧稳定才通过；跳变/换相机/非法值都重来
    {
        PosValidator v;
        int cam = 0;
        for (int i = 0; i < 29; ++i) v.feed(&cam, {100.f + i * 0.1f, 70, -50});
        CHECK(!v.ok());
        v.feed(&cam, {103, 70, -50});
        CHECK(v.ok());
        v.feed(&cam, {500, 70, -50});  // 一帧跳 397 格
        CHECK(!v.ok());
        v.reset();
        for (int i = 0; i < 40; ++i) v.feed(&cam, {0, 0, 0});  // 全零不算
        CHECK(!v.ok());
        int cam2 = 0;
        for (int i = 0; i < 40; ++i) v.feed(&cam, {5, 70, 5});
        v.feed(&cam2, {5, 70, 5});
        CHECK(!v.ok());
        float nan = std::nanf("");
        v.reset();
        for (int i = 0; i < 40; ++i) v.feed(&cam, {nan, 70, 5});
        CHECK(!v.ok());
    }

    // 飞回：几帧内到达身体，到达后 inactive；途中不响应移动输入
    {
        Soul so;
        so.start({0, 64, 0});
        Settings st;
        st.speed = 10;
        so.step(Quat{}, Input{0, -1, 0}, 2.f, st);  // 飞到 z=-20
        so.beginReturn();
        CHECK(so.returning() && so.active());
        const Vec3 before = so.position();
        so.step(Quat{}, Input{0, -1, 0}, 1.f, st);
        CHECK(soulNear(so.position().z, before.z));
        const Vec3 body{0, 64, 0};
        bool arrived = false;
        int frames = 0;
        float lastD = 1e9f;
        bool monotonic = true;
        while (!arrived && frames < 1000) {
            arrived = so.stepReturn(body, 1.f / 60.f);
            const float d = length(so.position() - body);
            if (d > lastD + 1e-5f) monotonic = false;
            lastD = d;
            ++frames;
        }
        CHECK(arrived && !so.active() && !so.returning());
        CHECK(monotonic);
        CHECK(frames <= 91);  // maxTime 1.5s
        CHECK(soulNear(so.position().z, 0.f));
    }
    // 飞回途中身体移动：追着新位置走
    {
        Soul so;
        so.start({0, 64, 0});
        so.step(Quat{}, Input{0, -1, 0}, 1.f, Settings{});
        so.beginReturn();
        for (int i = 0; i < 5; ++i) so.stepReturn({0, 64, 0}, 1.f / 60.f);
        bool arrived = false;
        for (int i = 0; i < 200 && !arrived; ++i) arrived = so.stepReturn({3, 60, 1}, 1.f / 60.f);
        CHECK(arrived && soulNear(so.position().x, 3) && soulNear(so.position().y, 60));
    }
    // 飞回途中取消：继续自由飞
    {
        Soul so;
        so.start({0, 64, 0});
        so.step(Quat{}, Input{0, -1, 0}, 1.f, Settings{});
        so.beginReturn();
        so.stepReturn({0, 64, 0}, 1.f / 60.f);
        so.cancelReturn();
        CHECK(so.active() && !so.returning());
        const float z = so.position().z;
        so.step(Quat{}, Input{0, -1, 0}, 0.5f, Settings{});
        CHECK(so.position().z < z);
    }
    // 超时直接贴回去
    {
        Soul so;
        so.start({0, 64, 0});
        Settings st;
        st.speed = 1000;
        st.maxDistance = 1000;
        so.step(Quat{}, Input{0, -1, 0}, 1.f, st);
        so.beginReturn();
        ReturnSettings r;
        r.rate = 0.01f;
        r.minSpeed = 0.01f;
        bool arrived = false;
        for (int i = 0; i < 100 && !arrived; ++i) arrived = so.stepReturn({0, 64, 0}, 0.1f, r);
        CHECK(arrived && soulNear(so.position().z, 0.f));
    }
    // 角度靠近：偏航走最短路（跨 ±π）
    {
        float y = 3.0f, p = 0.5f;
        approachAngles(y, p, -3.0f, -0.5f, 1.f);
        CHECK(soulNear(wrapPi(y), -3.0f, 1e-4f) && soulNear(p, -0.5f));
        y = 3.0f;
        approachAngles(y, p, -3.0f, -0.5f, 0.5f);  // 走 0.283 而不是 -3
        CHECK(y > 3.0f && soulNear(wrapPi(y - 3.0f), 0.1416f, 1e-3f));
        CHECK(soulNear(wrapPi(7.f), 7.f - 6.2831853f, 1e-4f));
    }

    // 疾跑：水平翻倍，上升速度不变
    {
        Soul so;
        so.start({0, 64, 0});
        Settings st;
        st.speed = 10;
        st.maxDistance = 1000;
        Input in{0, -1, 0};
        in.sprint = true;
        so.step(Quat{}, in, 1.f, st);
        CHECK(soulNear(so.position().z, -20.f));
        Soul up;
        up.start({0, 64, 0});
        Input v{0, 0, 1};
        v.sprint = true;
        up.step(Quat{}, v, 1.f, st);
        CHECK(soulNear(up.position().y, 74.f));
    }
    // 疾跑锁存
    {
        SprintLatch l;
        CHECK(!l.update(false, false, true));
        CHECK(l.update(true, false, true));    // 往前推着按下
        CHECK(l.update(false, false, true));   // 松开键仍保持
        CHECK(!l.update(false, false, false));  // 不再往前 → 结束
        CHECK(!l.update(true, false, false));   // 没往前推时按下不算
        CHECK(!l.update(true, false, true));    // 一直按着不是新的按下
        CHECK(l.update(false, true, true));     // 游戏自己的疾跑状态
    }
    // /fc 指令解析
    {
        auto P = [](const char *s) { return parseFcCommand(s, std::char_traits<char>::length(s)); };
        CHECK(P("/fc").kind == FcCommand::Toggle);
        CHECK(P(" fc ").kind == FcCommand::Toggle);
        CHECK(P("/FC").kind == FcCommand::Toggle);
        CHECK(P("/fcx").kind == FcCommand::None);
        CHECK(P("/f").kind == FcCommand::None);
        CHECK(P("/say hi").kind == FcCommand::None);
        CHECK(P("/fc speed 20").kind == FcCommand::Speed && soulNear(P("/fc speed 20").value, 20.f));
        CHECK(P("/fc Speed 2.5").kind == FcCommand::Speed && soulNear(P("/fc Speed 2.5").value, 2.5f));
        CHECK(soulNear(P("/fc speed 999").value, kMaxSpeed));
        CHECK(soulNear(P("/fc speed 0.2").value, kMinSpeed));
        CHECK(P("/fc speed").kind == FcCommand::BadSpeed);
        CHECK(P("/fc speed abc").kind == FcCommand::BadSpeed);
        CHECK(P("/fc fly").kind == FcCommand::BadSpeed);
    }
}

static void testBot() {
  using namespace lamium::bot;
  CHECK(parse("/say hi").verb == Verb::None);
  CHECK(parse("/bots").verb == Verb::None);
  CHECK(parse("/bot").verb == Verb::Panel);
  CHECK(parse("/假人 面板").verb == Verb::Panel);
  CHECK(parse("/bot help").verb == Verb::Help);
  CHECK(parse("/假人 帮助").verb == Verb::Help);
  CHECK(parse("/bot list").verb == Verb::List);
  {
    auto c = parse("/bot spawn");
    CHECK(c.verb == Verb::Spawn && c.name.empty());
    c = parse("/bot  spawn  小明");
    CHECK(c.verb == Verb::Spawn && c.name == "小明");
    CHECK(parse("/bot spawn all").verb == Verb::Bad);
    CHECK(parse("/bot spawn a b").verb == Verb::Bad);
    CHECK(parse("/bot spawn @p").verb == Verb::Bad);
    CHECK(parse("/bot spawn 一二三四五六七八九十一二三四五六七").verb == Verb::Bad);
  }
  {
    auto c = parse("/bot Steve attack");
    CHECK(c.verb == Verb::Attack && c.target == "Steve" && c.interval == 0);
    c = parse("/bot Steve attack 连续");
    CHECK(c.verb == Verb::Attack && c.interval == 1);
    c = parse("/bot Steve 攻击 20");
    CHECK(c.verb == Verb::Attack && c.interval == 20);
    CHECK(parse("/bot Steve attack 0").verb == Verb::Bad);
    CHECK(parse("/bot Steve attack x").verb == Verb::Bad);
    c = parse("/bot 全部 use c");
    CHECK(c.verb == Verb::Use && c.target == "all" && c.interval == 1);
    CHECK(parse("/bot Steve jump").verb == Verb::Jump);
  }
  {
    auto c = parse("/bot a move 前");
    CHECK(c.verb == Verb::Move && c.moveZ == 1.f && c.moveX == 0.f);
    c = parse("/bot a move left");
    CHECK(c.verb == Verb::Move && c.moveX == 1.f);
    c = parse("/bot a move right");
    CHECK(c.verb == Verb::Move && c.moveX == -1.f);
    CHECK(parse("/bot a move").verb == Verb::Bad);
    CHECK(parse("/bot a move up").verb == Verb::Bad);
  }
  {
    auto c = parse("/bot a slot 9");
    CHECK(c.verb == Verb::Slot && c.slot == 8);
    CHECK(parse("/bot a slot 0").verb == Verb::Bad);
    CHECK(parse("/bot a slot 10").verb == Verb::Bad);
  }
  CHECK(parse("/bot a kill").verb == Verb::Kill);
  CHECK(parse("/bot a kill now").verb == Verb::Bad);
  CHECK(parse("/bot a tp").verb == Verb::Tp);
  CHECK(parse("/bot a 看我").verb == Verb::LookMe);
  CHECK(parse("/bot a look").verb == Verb::Look);
  CHECK(parse("/bot a stop").verb == Verb::Stop);
  CHECK(parse("/bot a drop").verb == Verb::Drop);
  CHECK(parse("/bot a dropall").verb == Verb::DropAll);
  CHECK(parse("/bot a respawn").verb == Verb::Respawn);
  CHECK(parse("/bot a dance").verb == Verb::Bad);
  CHECK(parse("/bot a").verb == Verb::Bad);
  CHECK(validName("Bot_1") && !validName("") && !validName("a b"));
  // A word of the commands as a name: /bot list attack would be a list, never an order to it.
  for (const char *word : {"all", "全部", "list", "列表", "help", "spawn", "生成", "panel", "面板"}) {
    CHECK(!validName(word));
    CHECK(parse(std::string("/bot spawn ") + word).verb == Verb::Bad);
  }
  CHECK(validName("listener") && parse("/bot listener attack").target == "listener");
}

/** 伸着的活塞，推杆在哪一格；没有推杆的、推杆是别的活塞的不算。 */
static void testPistonArm() {
  using namespace schematic;
  McStructure s;
  s.size = {3, 3, 3};
  s.blocks.assign(27, 0);
  s.palette = {BlockSpec{"minecraft:air", {}, {}}};
  const auto put = [&](int x, int y, int z, const char *name, std::int32_t facing) {
    s.blocks[s.index(x, y, z)] = std::int32_t(s.palette.size());
    s.palette.push_back({name, {{"facing_direction", facing}}, {}});
  };
  const Vec3i kWay[6] = {{1, 0, 1}, {1, 2, 1}, {1, 1, 2}, {1, 1, 0}, {2, 1, 1}, {0, 1, 1}}; // 2～5 存的是反的
  for (int f = 0; f < 6; f++) {
    for (auto &b : s.blocks) b = 0;
    put(1, 1, 1, "minecraft:sticky_piston", f);
    CHECK(!pistonArm(s, 1, 1, 1));
    put(kWay[f].x, kWay[f].y, kWay[f].z, "minecraft:sticky_piston_arm_collision", f);
    CHECK(pistonArm(s, 1, 1, 1) == kWay[f]);
    put(kWay[f].x, kWay[f].y, kWay[f].z, "minecraft:sticky_piston_arm_collision", f ^ 1);
    CHECK(!pistonArm(s, 1, 1, 1));
    put(kWay[f].x, kWay[f].y, kWay[f].z, "minecraft:moving_block", f);
    CHECK(!pistonArm(s, 1, 1, 1));
  }
  put(0, 0, 0, "minecraft:piston", 0); // 推杆在结构外面
  CHECK(!pistonArm(s, 0, 0, 0) && !pistonArm(s, 2, 2, 2));
  put(0, 0, 0, "minecraft:dispenser", 1);
  CHECK(!pistonArm(s, 0, 0, 0));
}

/** 打印机：放下去靠着哪几格才不掉，要不要先有水。 */
static void testLeans() {
  using namespace schematic;
  using namespace schematic::easy;
  std::map<std::array<int, 3>, BlockSpec> plan;
  const Asked asked = [&](const Vec3i &p) -> const BlockSpec * {
    const auto it = plan.find({p.x, p.y, p.z});
    return it == plan.end() ? nullptr : &it->second;
  };
  const Vec3i at{0, 0, 0};
  const auto b = [](std::string name, StateMap states = {}) { return BlockSpec{std::move(name), std::move(states), {}}; };
  const auto is = [&](const BlockSpec &w, bool floats, int any, int all) {
    const auto l = leansOn(w, at, asked, floats);
    return l.any == any && l.all == all;
  };
  constexpr int kUnder = 2, kOver = 1, kNorth = 1 << 3, kSouth = 1 << 2, kWest = 1 << 5, kEast = 1 << 4; // 靠着哪边的方块
  const auto torch = b("minecraft:redstone_torch", {{"torch_facing_direction", std::string("west")}});
  const auto button = b("minecraft:stone_button", {{"facing_direction", 3}, {"button_pressed_bit", 0}});
  // 生存：不管投影里那边有没有方块，都要靠
  CHECK(is(torch, false, kWest, 0) && is(button, false, kNorth, 0));
  CHECK(is(b("minecraft:lantern", {{"hanging", 1}}), false, kOver, 0) && is(b("minecraft:lantern", {{"hanging", 0}}), false, kUnder, 0));
  CHECK(is(b("minecraft:redstone_wire", {{"redstone_signal", 0}}), false, kUnder, 0) && is(b("minecraft:stone"), false, 0, 0));
  CHECK(is(b("minecraft:wooden_door", {{"upper_block_bit", 0}}), false, kUnder, 0) && is(b("minecraft:wooden_door", {{"upper_block_bit", 1}}), false, 0, 0));
  CHECK(is(b("minecraft:rail", {{"rail_direction", 0}}), false, kUnder, 0));
  CHECK(is(b("minecraft:rail", {{"rail_direction", 2}}), false, 0, kUnder | kEast) && is(b("minecraft:rail", {{"rail_direction", 3}}), false, 0, kUnder | kWest));
  CHECK(is(b("minecraft:rail", {{"rail_direction", 4}}), false, 0, kUnder | kNorth) && is(b("minecraft:rail", {{"rail_direction", 5}}), false, 0, kUnder | kSouth));
  CHECK(is(b("minecraft:glow_lichen", {{"multi_face_direction_bits", 1 | 8}}), false, kUnder | kWest, 0));
  // 放好了悬空也不掉的
  CHECK(is(b("minecraft:conduit"), false, 0, 0) && is(b("minecraft:bed", {{"head_piece_bit", 0}}), false, 0, 0) && is(b("minecraft:end_rod", {{"facing_direction", 1}}), false, 0, 0));
  CHECK(is(b("minecraft:skeleton_skull", {{"facing_direction", 2}}), false, 0, 0));
  // 创造：投影里本来就悬空的照样放，沙子除外（马上就掉）
  CHECK(is(torch, true, 0, 0) && is(button, true, 0, 0) && is(b("minecraft:sand"), true, 0, kUnder) && is(b("minecraft:white_concrete_powder"), true, 0, kUnder));
  plan[{-1, 0, 0}] = b("minecraft:stone");
  plan[{0, 0, -1}] = b("minecraft:short_grass"); // 会被换掉的东西靠不住
  CHECK(is(torch, true, kWest, 0) && is(button, true, 0, 0));
  plan[{0, 0, -1}] = b("minecraft:glass");
  CHECK(is(button, true, kNorth, 0));
  // 一格连一格的：旁边要是同一种
  CHECK(is(b("minecraft:scaffolding"), false, kUnder, 0) && is(b("minecraft:scaffolding"), true, 0, 0));
  plan[{1, 0, 0}] = b("minecraft:scaffolding");
  plan[{0, -1, 0}] = b("minecraft:dirt");
  CHECK(is(b("minecraft:scaffolding"), true, kUnder | kEast, 0));
  CHECK(is(b("minecraft:kelp"), true, kUnder, 0));
  plan[{0, 1, 0}] = b("minecraft:weeping_vines");
  CHECK(is(b("minecraft:weeping_vines"), true, kOver, 0));

  std::set<std::array<int, 3>> world;
  const auto there = [&](const Vec3i &p) { return world.count({p.x, p.y, p.z}) > 0; };
  const Leans both{0, std::uint8_t(kUnder | kEast)}, either{std::uint8_t(kUnder | kEast), 0};
  CHECK(isHeld({}, at, there) && !isHeld(both, at, there) && !isHeld(either, at, there));
  world.insert({1, 0, 0});
  CHECK(!isHeld(both, at, there) && isHeld(either, at, there));
  world.insert({0, -1, 0});
  CHECK(isHeld(both, at, there));

  CHECK((waterCells("minecraft:kelp").size() == 1 && waterCells("minecraft:kelp")[0] == Vec3i{0, 0, 0}));
  CHECK((waterCells("minecraft:waterlily").size() == 1 && waterCells("minecraft:waterlily")[0] == Vec3i{0, -1, 0}));
  CHECK(waterCells("minecraft:reeds").size() == 4 && waterCells("minecraft:tube_coral_block").size() == 7 && waterCells("minecraft:tube_coral_wall_fan").size() == 7);
  CHECK(waterCells("minecraft:dead_tube_coral").empty() && waterCells("minecraft:stone").empty() && waterCells("minecraft:sea_pickle").empty());
}

static void testEasyPlace() {
  using namespace schematic;
  using namespace schematic::easy;
  auto spec = [](const char *n, StateMap st = {}) { return BlockSpec{n, std::move(st)}; };
  CHECK((ruleFor(spec("minecraft:oak_log", {{"pillar_axis", std::string("x")}})).faces == 0x30));
  CHECK((ruleFor(spec("minecraft:oak_log", {{"pillar_axis", std::string("y")}})).faces == 0x03));
  CHECK((ruleFor(spec("minecraft:oak_slab", {{"minecraft:vertical_half", std::string("top")}})).half == Half::Top));
  CHECK((ruleFor(spec("minecraft:oak_double_slab", {{"minecraft:vertical_half", std::string("top")}})).half == Half::Any));
  CHECK((ruleFor(spec("minecraft:oak_stairs", {{"upside_down_bit", 0}})).half == Half::Bottom));
  CHECK((ruleFor(spec("minecraft:torch", {{"torch_facing_direction", std::string("west")}})).faces == 1 << 5));
  CHECK((ruleFor(spec("minecraft:torch", {{"torch_facing_direction", std::string("top")}})).faces == 1 << 1));
  CHECK((ruleFor(spec("minecraft:ladder", {{"facing_direction", 5}})).faces == 1 << 5));
  CHECK((ruleFor(spec("minecraft:stone_button", {{"facing_direction", 0}})).faces == 1 << 0));
  CHECK((ruleFor(spec("minecraft:end_rod", {{"facing_direction", 4}})).faces == 1 << 5));
  CHECK((ruleFor(spec("minecraft:end_rod", {{"facing_direction", 1}})).faces == 1 << 1)); // only sideways the other way round
  CHECK((ruleFor(spec("minecraft:end_rod", {{"facing_direction", 0}})).faces == 1 << 0));
  CHECK((ruleFor(spec("minecraft:waxed_exposed_lightning_rod", {{"facing_direction", 4}})).faces == 1 << 4));
  CHECK((ruleFor(spec("minecraft:hopper", {{"facing_direction", 0}})).faces == 0x03)); // the top and the bottom both point it down
  CHECK((ruleFor(spec("minecraft:furnace", {{"facing_direction", 3}})).faces == 0x3f));
  CHECK((ruleFor(spec("minecraft:lever", {{"lever_direction", std::string("up_east_west")}})).faces == 1 << 1));
  { // fire: only on the top of the block under it, never in the air or from the side
    auto solidAt = [](int sx, int sy, int sz) { return [=](int x, int y, int z) { return x == sx && y == sy && z == sz; }; };
    const auto fire = spec("minecraft:soul_fire", {{"age", 0}});
    const auto below = chooseClick(fire, {0, 1, 0}, solidAt(0, 0, 0), -1, true);
    CHECK((below && below->face == 1 && below->support == Vec3i{0, 0, 0} && below->exact));
    CHECK(!chooseClick(fire, {0, 1, 0}, solidAt(1, 1, 0), -1, true));
    CHECK(!chooseClick(fire, {0, 1, 0}, solidAt(9, 9, 9), -1, true));
  }
  CHECK((isInteractive("minecraft:chest") && isInteractive("minecraft:spruce_trapdoor") && !isInteractive("minecraft:stone") &&
        !isInteractive("minecraft:bedrock")));

  // A small world: stone floor at y = -1, the rest air; the structure wants stone at (0,0,0), air at (1,0,0),
  // an x log at (0,1,0) and a top slab at (2,0,0).
  std::vector<BlockSpec> pal = {spec("minecraft:air"), spec("minecraft:stone"),
                                spec("minecraft:oak_log", {{"pillar_axis", std::string("x")}}),
                                spec("minecraft:oak_slab", {{"minecraft:vertical_half", std::string("top")}})};
  std::map<std::tuple<int, int, int>, std::string> placed;
  const std::string stone = "minecraft:stone", air = "minecraft:air";
  WorldFn world = [&](int x, int y, int z) -> const std::string * {
    if (auto it = placed.find({x, y, z}); it != placed.end()) return &it->second;
    return y < 0 ? &stone : &air;
  };
  ExpectedFn expected = [](int x, int y, int z) {
    if (z != 0) return -1;
    if (x == 0 && y == 0) return 1;
    if (x == 1 && y == 0) return 0;
    if (x == 0 && y == 1) return 2;
    if (x == 2 && y == 0) return 3;
    return -1;
  };
  Query q;
  q.ray = {{-2, 0, 0}, {-1, 0, 0}, {0, 0, 0}, {1, 0, 0}};
  q.held = "minecraft:stone";
  auto d = decide(q, pal, expected, world);
  CHECK((d.action == Action::Redirect && d.target == Vec3i{0, 0, 0} && d.click.face == 1 &&
        d.click.support == Vec3i{0, -1, 0} && std::fabs(d.click.hit[1]) < 1e-6f));
  q.held = "minecraft:dirt";
  d = decide(q, pal, expected, world);
  CHECK((d.action == Action::Block && d.why == Why::WrongItem && d.item == "minecraft:stone"));

  { // 漏斗朝东放进旁边的漏斗：单人站立不互动时可以点那个漏斗（一次放对），不然只能先随便贴一面
    std::vector<BlockSpec> palH = {spec("minecraft:air"), spec("minecraft:hopper", {{"facing_direction", 5}})};
    std::map<std::tuple<int, int, int>, std::string> w2{{{6, 0, 0}, "minecraft:hopper"}};
    WorldFn worldH = [&](int x, int y, int z) -> const std::string * {
      if (auto it = w2.find({x, y, z}); it != w2.end()) return &it->second;
      return y < 0 ? &stone : &air;
    };
    ExpectedFn expH = [](int x, int y, int z) { return x == 5 && y == 0 && z == 0 ? 1 : -1; };
    Query h;
    h.ray = {{3, 0, 0}, {4, 0, 0}, {5, 0, 0}, {6, 0, 0}};
    h.held = "minecraft:hopper";
    auto hd = decide(h, palH, expH, worldH);
    CHECK((hd.action == Action::Redirect && !hd.click.exact && hd.click.support == Vec3i{5, -1, 0}));
    h.sneakClicks = true;
    hd = decide(h, palH, expH, worldH);
    CHECK((hd.action == Action::Redirect && hd.click.exact && hd.click.face == 4 && hd.click.support == Vec3i{6, 0, 0}));
    CHECK((sneakClickable("minecraft:hopper") && sneakClickable("minecraft:chest") &&
           !sneakClickable("minecraft:lever") && !sneakClickable("minecraft:oak_door") && !sneakClickable("minecraft:stone")));
  }
  { // 火把、按钮这些后放：红石火把贴在西边那格，那格（投影里是石头）还没放时先等着；放好后一次贴对
    std::vector<BlockSpec> palT = {spec("minecraft:air"), spec("minecraft:stone"),
                                   spec("minecraft:redstone_torch", {{"torch_facing_direction", std::string("west")}})};
    std::map<std::tuple<int, int, int>, std::string> w5;
    WorldFn worldT = [&](int x, int y, int z) -> const std::string * {
      if (auto it = w5.find({x, y, z}); it != w5.end()) return &it->second;
      return y < 0 ? &stone : &air;
    };
    ExpectedFn expT = [](int x, int y, int z) { return y != 0 || z != 0 ? -1 : x == 5 ? 2 : x == 4 ? 1 : -1; };
    Query tq;
    tq.ray = {{5, 2, 0}, {5, 1, 0}, {5, 0, 0}};
    tq.held = "minecraft:redstone_torch";
    auto td = decide(tq, palT, expT, worldT);
    CHECK((td.action == Action::Block && td.why == Why::WaitSupport && td.target == Vec3i{5, 0, 0}));
    CHECK((td.hasFirst && td.first == Vec3i{4, 0, 0}));
    tq.attachLast = false;
    td = decide(tq, palT, expT, worldT);
    CHECK((td.action == Action::Redirect));
    tq.attachLast = true;
    w5[{4, 0, 0}] = "minecraft:stone";
    td = decide(tq, palT, expT, worldT);
    CHECK((td.action == Action::Redirect && td.click.exact && td.click.face == 5 && td.click.support == Vec3i{4, 0, 0}));
    CHECK((attaches(palT[2]) && !attaches(palT[1])));
    CHECK((!canSupport("minecraft:powered_repeater") && !canSupport("minecraft:unpowered_comparator") &&
           !canSupport("minecraft:redstone_wire") && !canSupport("minecraft:golden_rail") &&
           !canSupport("minecraft:stone_button") && !canSupport("minecraft:redstone_torch") &&
           !canSupport("minecraft:water") && !canSupport("minecraft:iron_trapdoor") && canSupport("minecraft:stone") &&
           canSupport("minecraft:chest") && canSupport("minecraft:glass") && canSupport("minecraft:hopper")));
    CHECK((rewireOnTurn("minecraft:powered_repeater") && rewireOnTurn("minecraft:unlit_redstone_torch") &&
           rewireOnTurn("minecraft:stone_button") && rewireOnTurn("minecraft:sticky_piston") &&
           rewireOnTurn("minecraft:chest") && rewireOnTurn("minecraft:trapped_chest") && rewireOnTurn("minecraft:waxed_exposed_copper_chest") && !rewireOnTurn("minecraft:ender_chest") && !rewireOnTurn("minecraft:barrel") && !rewireOnTurn("minecraft:dispenser") && !rewireOnTurn("minecraft:oak_stairs")));
  }
  { // 东西向的铁链：贴着它的那格（东西方向）还没放、那格现在就放得对时，服务器上和扫放先放那格；单人直接点照放再改
    std::vector<BlockSpec> palC = {spec("minecraft:air"), spec("minecraft:iron_chain", {{"pillar_axis", std::string("x")}})};
    std::map<std::tuple<int, int, int>, std::string> w4{{{8, 0, 0}, "minecraft:stone"}}; // 西头的柱子
    WorldFn worldC = [&](int x, int y, int z) -> const std::string * {
      if (auto it = w4.find({x, y, z}); it != w4.end()) return &it->second;
      return y < 0 ? &stone : &air;
    };
    ExpectedFn expC = [](int x, int y, int z) { return (x == 9 || x == 10) && y == 0 && z == 0 ? 1 : -1; };
    Query cq;
    cq.ray = {{10, 2, 0}, {10, 1, 0}, {10, 0, 0}};
    cq.held = "minecraft:iron_chain";
    auto cd = decide(cq, palC, expC, worldC);
    CHECK((cd.action == Action::Redirect && !cd.click.exact && cd.click.support == Vec3i{10, -1, 0}));
    cq.canFix = false;
    cd = decide(cq, palC, expC, worldC);
    CHECK((cd.action == Action::Block && cd.why == Why::WaitSupport && cd.target == Vec3i{10, 0, 0}));
    CHECK((cd.hasFirst && cd.first == Vec3i{9, 0, 0})); // 先放挨着柱子的那节
    cq.canFix = true;
    cq.patient = cq.redirectOnly = true;
    cd = decide(cq, palC, expC, worldC);
    CHECK((cd.action == Action::Vanilla && cd.why == Why::WaitSupport));
    cq.ray = {{9, 2, 0}, {9, 1, 0}, {9, 0, 0}}; // 挨着柱子的那格：点柱子的东面，一次放对
    cd = decide(cq, palC, expC, worldC);
    CHECK((cd.action == Action::Redirect && cd.click.exact && cd.click.face == 5 && cd.click.support == Vec3i{8, 0, 0}));
    w4.erase({8, 0, 0}); // 没有柱子：两格互相等不出来，照放（单人放下后改方向）
    cq.ray = {{10, 2, 0}, {10, 1, 0}, {10, 0, 0}};
    cd = decide(cq, palC, expC, worldC);
    CHECK((cd.action == Action::Redirect && !cd.click.exact));
  }
  { // 门只能点下面方块的顶（点旁边墙的侧面游戏不放）；活板门点它挂的那一面；床头朝人面朝的方向
    std::map<std::tuple<int, int, int>, std::string> w5{{{6, 0, 0}, "minecraft:stone"}, {{6, 1, 0}, "minecraft:stone"}};
    WorldFn world5 = [&](int x, int y, int z) -> const std::string * {
      if (auto it = w5.find({x, y, z}); it != w5.end()) return &it->second;
      return y < 0 ? &stone : &air;
    };
    std::vector<BlockSpec> palD = {spec("minecraft:air"), spec("minecraft:wooden_door", {{"upper_block_bit", 0}}),
                                   spec("minecraft:wooden_door", {{"upper_block_bit", 1}})};
    ExpectedFn expD = [](int x, int y, int z) { return x == 5 && z == 0 ? (y == 0 ? 1 : y == 1 ? 2 : -1) : -1; };
    Query dq;
    dq.ray = {{3, 0, 0}, {4, 0, 0}, {5, 0, 0}, {6, 0, 0}};
    dq.hitBlock = true;
    dq.hit = {6, 0, 0};
    dq.hitFace = 4;
    dq.held = "minecraft:wooden_door";
    auto dd = decide(dq, palD, expD, world5);
    CHECK((dd.action == Action::Redirect && dd.click.face == 1 && dd.click.support == Vec3i{5, -1, 0}));
    w5[{5, -1, 0}] = "minecraft:chest"; // 下面是箱子（点了会打开）：不从墙的侧面点，对着空气放
    dq.airPlace = true;
    dd = decide(dq, palD, expD, world5);
    CHECK((dd.action == Action::Redirect && dd.click.air));
    w5.erase({5, -1, 0});
    CHECK(needsFloor(spec("minecraft:sunflower", {{"upper_block_bit", 0}})));

    std::vector<BlockSpec> palT = {spec("minecraft:air"),
                                   spec("minecraft:oak_trapdoor", {{"direction", 0}, {"upside_down_bit", 1}, {"open_bit", 0}})};
    ExpectedFn expT = [](int x, int y, int z) { return x == 5 && y == 0 && z == 0 ? 1 : -1; };
    Query tq;
    tq.ray = {{3, 0, 0}, {4, 0, 0}, {5, 0, 0}, {6, 0, 0}};
    tq.held = "minecraft:oak_trapdoor";
    auto td = decide(tq, palT, expT, world5);
    // The way it faces is the way the player looks, whatever is clicked: any side will do, in its upper half.
    CHECK((td.action == Action::Redirect && td.click.exact && !td.click.air && td.click.hit[1] > (td.click.face == 0 ? -0.1f : 0.5f)));
    w5[{4, 0, 0}] = "minecraft:stone";
    tq.ray = {{5, 2, 0}, {5, 1, 0}, {5, 0, 0}};
    td = decide(tq, palT, expT, world5);
    CHECK((td.action == Action::Redirect && td.click.exact && td.click.face != 1 && (td.click.face == 0 || td.click.hit[1] > 0.5f)));

    std::vector<BlockSpec> palB = {spec("minecraft:air"), spec("minecraft:bed", {{"direction", 3}, {"head_piece_bit", 0}}),
                                   spec("minecraft:bed", {{"direction", 3}, {"head_piece_bit", 1}})};
    ExpectedFn expB = [](int x, int y, int z) { return y == 0 && z == 3 ? (x == 1 ? 1 : x == 2 ? 2 : -1) : -1; };
    Query bq;
    bq.ray = {{1, 2, 3}, {1, 1, 3}, {1, 0, 3}};
    bq.held = "minecraft:bed";
    bq.facing = 2; // 面朝北，床要床头朝东
    auto bd = decide(bq, palB, expB, world5);
    CHECK((bd.action == Action::Block && bd.why == Why::FaceBed));
    bq.facing = 5;
    bd = decide(bq, palB, expB, world5);
    CHECK((bd.action == Action::Redirect && bd.target == Vec3i{1, 0, 3}));
    CHECK((bedFacing(palB[1]) == 5 && bedFacing(palB[2]) == -1));
    // 准星穿过的是床头那半，点到投影外面的地上：放的是那张床，不是照原样放到外面去
    bq.ray = {{2, 2, 3}, {2, 1, 3}, {2, 0, 3}};
    bq.hitBlock = true, bq.hit = {2, -1, 3}, bq.hitFace = 1;
    bd = decide(bq, palB, expB, world5);
    CHECK((bd.action == Action::Redirect && bd.onRay && bd.target == Vec3i{1, 0, 3}));
    bq.facing = 2; // 朝向不对：说该面朝哪边，一样不往外放
    bd = decide(bq, palB, expB, world5);
    CHECK((bd.action == Action::Block && bd.why == Why::FaceBed && bd.target == Vec3i{1, 0, 3}));
    bq.facing = 5;
    bq.skip = [](int x, int y, int z) { return x == 1 && y == 0 && z == 3; }; // 那张床刚放不下（扫放先跳过）
    Vec3i bt;
    CHECK((findTarget(bq, palB, expB, world5, bt) == -1));
    bq.skip = nullptr;
    ExpectedFn headOnly = [&](int x, int y, int z) { return x == 1 ? -1 : expB(x, y, z); }; // 床脚不在投影里（在藏起来的层）
    CHECK((findTarget(bq, palB, headOnly, world5, bt) == -1));
    w5[{2, 0, 3}] = "minecraft:stone"; // 床头那格被别的占着
    CHECK((findTarget(bq, palB, expB, world5, bt) == -1));
    w5.erase({2, 0, 3});
  }
  { // 看着门的上半（人眼睛的高度）：放的是那扇门；向日葵的上半也一样
    for (const char *name : {"minecraft:oak_door", "minecraft:sunflower"}) {
      std::vector<BlockSpec> pal = {spec("minecraft:air"), spec(name, {{"upper_block_bit", 0}}), spec(name, {{"upper_block_bit", 1}})};
      ExpectedFn exp = [](int x, int y, int z) { return x == 5 && z == 0 && (y == 0 || y == 1) ? y + 1 : -1; };
      WorldFn world = [&](int, int y, int) -> const std::string * { return y < 0 ? &stone : &air; };
      Query dq;
      dq.ray = {{3, 1, 0}, {4, 1, 0}, {5, 1, 0}, {6, 1, 0}};
      dq.hitBlock = false;
      dq.held = name;
      const auto dd = decide(dq, pal, exp, world);
      CHECK((dd.action == Action::Redirect && dd.target == Vec3i{5, 0, 0} && dd.palette == 1 && dd.click.support == Vec3i{5, -1, 0}));
      CHECK((secondHalf(pal[1], {5, 0, 0}) == Vec3i{5, 1, 0} && !secondHalf(pal[2], {5, 1, 0})));
      CHECK((firstHalf({5, 1, 0}, pal, exp) == Vec3i{5, 0, 0} && !firstHalf({5, 0, 0}, pal, exp) && !firstHalf({9, 9, 9}, pal, exp)));
    }
    for (int dir = 0; dir < 4; dir++) { // 床的四个方向：去了再回来是同一格
      std::vector<BlockSpec> pal = {spec("minecraft:bed", {{"direction", dir}, {"head_piece_bit", 0}}),
                                    spec("minecraft:bed", {{"direction", dir}, {"head_piece_bit", 1}})};
      const auto head = secondHalf(pal[0], {0, 7, 0});
      CHECK((head && head->y == 7 && std::abs(head->x) + std::abs(head->z) == 1 && !secondHalf(pal[1], {0, 7, 0})));
      ExpectedFn exp = [&](int x, int y, int z) { return Vec3i{x, y, z} == Vec3i{0, 7, 0} ? 0 : Vec3i{x, y, z} == *head ? 1 : -1; };
      CHECK((firstHalf(*head, pal, exp) == Vec3i{0, 7, 0}));
    }
    CHECK((!secondHalf(spec("minecraft:stone"), {0, 0, 0}) && !secondHalf(spec("minecraft:oak_trapdoor", {{"direction", 1}}), {0, 0, 0})));
  }
  { // 红石类：点亮的灯、反相阳光探测器、铜灯、绊线
    CHECK((schematic::heldItemFor(spec("minecraft:trip_wire")).first == "minecraft:string"));
    const auto inverted = spec("minecraft:daylight_detector_inverted", {{"redstone_signal", 0}});
    CHECK(schematic::compareBlock(inverted, "minecraft:daylight_detector", {{"redstone_signal", 0}}) ==
          schematic::CellStatus::WrongState);
    auto turned = turnedLike(spec("minecraft:daylight_detector", {{"redstone_signal", 3}}), inverted);
    CHECK((turned && turned->name == "minecraft:daylight_detector_inverted"));
    CHECK(schematic::compareBlock(spec("minecraft:copper_bulb", {{"lit", 1}, {"powered_bit", 0}}), "minecraft:copper_bulb",
                                  {{"lit", 0}, {"powered_bit", 0}}) == schematic::CellStatus::Correct);
    // 点着放好的灯（投影里是点亮的灯）往外放：不是往灯里叠东西，照常看外面那格（投影里是空的：拦下）
    std::vector<BlockSpec> palL = {spec("minecraft:air"), spec("minecraft:lit_redstone_lamp")};
    std::map<std::tuple<int, int, int>, std::string> w6{{{2, 0, 0}, "minecraft:redstone_lamp"}};
    WorldFn world6 = [&](int x, int y, int z) -> const std::string * {
      if (auto it = w6.find({x, y, z}); it != w6.end()) return &it->second;
      return y < 0 ? &stone : &air;
    };
    ExpectedFn expL = [](int x, int y, int z) { return y == 0 && z == 0 && (x == 2 || x == 3) ? (x == 2 ? 1 : 0) : -1; };
    Query lq;
    lq.hitBlock = true;
    lq.hit = {2, 0, 0};
    lq.hitFace = 5;
    lq.held = "minecraft:redstone_lamp";
    auto ld = decide(lq, palL, expL, world6);
    CHECK((ld.action == Action::Block && ld.why == Why::WantsAir && ld.target == Vec3i{3, 0, 0}));
  }
  { // 铁轨要站在方块上：下面空着时不从旁边点（游戏不让放），拦下说下面要先有方块
    std::vector<BlockSpec> palR = {spec("minecraft:air"), spec("minecraft:golden_rail", {{"rail_direction", 1}})};
    std::map<std::tuple<int, int, int>, std::string> w3{{{6, 3, 0}, "minecraft:stone"}};
    WorldFn worldR = [&](int x, int y, int z) -> const std::string * {
      if (auto it = w3.find({x, y, z}); it != w3.end()) return &it->second;
      return y < 0 ? &stone : &air;
    };
    ExpectedFn expR = [](int x, int y, int z) { return x == 5 && y == 3 && z == 0 ? 1 : -1; };
    Query r;
    r.ray = {{3, 3, 0}, {4, 3, 0}, {5, 3, 0}};
    r.held = "minecraft:golden_rail";
    auto rd = decide(r, palR, expR, worldR);
    CHECK((rd.action == Action::Block && rd.why == Why::NoFloor && rd.target == Vec3i{5, 3, 0}));
    w3[{5, 2, 0}] = "minecraft:hopper"; // 下面有了（漏斗也行）：点漏斗的顶要潜行，不然从旁边的石头点
    rd = decide(r, palR, expR, worldR);
    CHECK((rd.action == Action::Redirect && rd.click.support == Vec3i{6, 3, 0}));
    CHECK((needsFloor(palR[1]) && needsFloor(spec("minecraft:redstone_wire")) &&
           needsFloor(spec("minecraft:oak_door", {{"upper_block_bit", 0}})) &&
           !needsFloor(spec("minecraft:oak_door", {{"upper_block_bit", 1}})) && !needsFloor(spec("minecraft:stone")) &&
           !needsFloor(spec("minecraft:lantern", {{"hanging", 1}})) && !needsFloor(spec("minecraft:sea_lantern"))));
  }
  { // 活塞头：不用放，点活塞的面放东西进那格会堵上（拦下）；空着算放对，材料不算
    std::vector<BlockSpec> palP = {spec("minecraft:air"), spec("minecraft:piston_arm_collision", {{"facing_direction", 1}})};
    ExpectedFn expP = [](int x, int y, int z) { return x == 0 && y == 0 && z == 5 ? 1 : -1; };
    Query pq;
    pq.ray = {{0, 1, 5}};
    pq.hitBlock = true;
    pq.hit = {0, -1, 5};
    pq.hitFace = 1;
    pq.held = "minecraft:stone";
    auto pd = decide(pq, palP, expP, world);
    CHECK((pd.action == Action::Block && pd.why == Why::Follows));
    CHECK(schematic::compareBlock(palP[1], "minecraft:air", {}) == schematic::CellStatus::Correct);
    CHECK(schematic::itemFor(palP[1]).second == 0);
    CHECK(schematic::comesByItself("minecraft:sticky_piston_arm_collision"));
    CHECK(schematic::compareBlock(palP[0], "minecraft:piston_arm_collision", {}) == schematic::CellStatus::Correct);
    CHECK(schematic::compareBlock(palP[0], "minecraft:stone", {}) == schematic::CellStatus::Extra);
  }
  { // 点歪了：射线从 (3,0,0) 上面 0.8 格过去，没穿过它
    std::vector<BlockSpec> pal2 = {spec("minecraft:air"), spec("minecraft:stone")};
    int wantZ = 0;
    ExpectedFn exp2 = [&](int x, int y, int z) { return x == 3 && y == 0 && z == wantZ ? 1 : -1; };
    Query n;
    n.ray = {{1, 1, 0}, {2, 1, 0}, {3, 1, 0}, {4, 1, 0}, {5, 1, 0}};
    n.held = "minecraft:stone";
    n.from[0] = 0.5f, n.from[1] = 1.3f, n.from[2] = 0.5f;
    n.dir[0] = 1.0f;
    CHECK((decide(n, pal2, exp2, world).action == Action::Vanilla)); // 没开
    n.tolerance = 1.0f;
    auto nd = decide(n, pal2, exp2, world);
    CHECK((nd.action == Action::Redirect && nd.near && nd.target == Vec3i{3, 0, 0} && nd.click.support == Vec3i{3, -1, 0}));
    n.held = "minecraft:dirt"; // 要的是石头：换物品或拦下
    nd = decide(n, pal2, exp2, world);
    CHECK((nd.action == Action::Block && nd.why == Why::WrongItem && nd.item == "minecraft:stone" && nd.onRay));
    n.held = "minecraft:stone";
    wantZ = 3; // 离射线太远
    CHECK((decide(n, pal2, exp2, world).action == Action::Vanilla));
  }
  { // 准星从矮的、小的方块旁边过去：后面的格子照样对得着
    const auto high = [](const char *n) { return int(sightOf(n).hi[1]); };
    CHECK((high("minecraft:unpowered_repeater") == 2 && high("minecraft:redstone_wire") == 1 && high("minecraft:golden_rail") == 1 &&
           sightOf("minecraft:redstone_torch").none() && sightOf("minecraft:stone_button").none() &&
           sightOf("minecraft:oak_standing_sign").none()));
    for (const char *n : {"stone", "hopper", "cactus", "iron_door", "oak_trapdoor", "oak_slab", "ladder", "cobblestone_wall", "oak_fence", "azalea"})
      CHECK((sightOf(std::string("minecraft:") + n) == Sight{})); // 只知道名字：一整格
    std::vector<BlockSpec> palS = {spec("minecraft:air"), spec("minecraft:stone")};
    ExpectedFn expS = [](int x, int y, int z) { return x == 4 && y == 0 && z == 0 ? 1 : -1; };
    std::string mid = "minecraft:unpowered_repeater"; // (2,0,0) 上的
    const std::string air = "minecraft:air", stoneName = "minecraft:stone";
    WorldFn worldS = [&](int x, int y, int z) -> const std::string * {
      return y < 0 ? &stoneName : x == 2 && y == 0 && z == 0 ? &mid : &air;
    };
    Query sq;
    sq.ray = {{1, 0, 0}, {2, 0, 0}, {3, 0, 0}, {4, 0, 0}};
    sq.held = "minecraft:stone";
    sq.redirectOnly = true;
    sq.from[0] = 0.5f, sq.from[1] = 0.6f, sq.from[2] = 0.5f;
    sq.dir[0] = 1.0f;
    auto sd = decide(sq, palS, expS, worldS); // 从中继器上面过去
    CHECK((sd.action == Action::Redirect && sd.target == Vec3i{4, 0, 0}));
    sq.from[1] = 0.05f; // 正对着中继器
    CHECK((decide(sq, palS, expS, worldS).palette < 0));
    sq.from[1] = 0.6f;
    mid = "minecraft:redstone_torch";
    CHECK((decide(sq, palS, expS, worldS).target == Vec3i{4, 0, 0}));
    sq.hitBlock = true; // 游戏说准星就在火把上：停在这里
    sq.hit = {2, 0, 0};
    CHECK((decide(sq, palS, expS, worldS).palette < 0));
    sq.hitBlock = false;
    mid = "minecraft:hopper"; // 一整格的：挡住
    CHECK((decide(sq, palS, expS, worldS).palette < 0));
    // 斜着往下看，过中继器那格时还在它上面
    const float eye[3] = {0.5f, 1.6f, 0.5f}, down[3] = {0.94f, -0.34f, 0};
    const Sight thin{{0, 0, 0}, {16, 2, 16}}, whole{};
    CHECK((!stopsSight(thin, {2, 0, 0}, eye, down) && stopsSight(thin, {4, 0, 0}, eye, down) &&
           stopsSight(whole, {2, 0, 0}, eye, down) && stopsSight(thin, {2, 0, 0}, nullptr, nullptr)));
    // 上半砖：从它下面看过去；沿着射线的方向不挡，横着的薄板挡
    const float level[3] = {1, 0, 0}, under[3] = {0.5f, 0.3f, 0.5f}, over[3] = {0.5f, 0.7f, 0.5f};
    const Sight top{{0, 8, 0}, {16, 16, 16}}, along{{0, 0, 0}, {16, 16, 3}}, across{{13, 0, 0}, {16, 16, 16}};
    CHECK((!stopsSight(top, {2, 0, 0}, under, level) && stopsSight(top, {2, 0, 0}, over, level)));
    CHECK((!stopsSight(along, {2, 0, 0}, under, level) && stopsSight(across, {2, 0, 0}, under, level)));
  }
  { // 先不放的格子（刚放不下的）：射线看过去；贴着它的火把还是等它，不随便贴一面
    std::vector<BlockSpec> palK = {spec("minecraft:air"), spec("minecraft:stone"),
                                   spec("minecraft:redstone_torch", {{"torch_facing_direction", std::string("east")}})};
    ExpectedFn expK = [](int x, int y, int z) { return y || z ? -1 : x == 2 ? 2 : x == 3 ? 1 : -1; };
    const std::string air = "minecraft:air", stoneName = "minecraft:stone";
    WorldFn worldK = [&](int, int y, int) -> const std::string * { return y < 0 ? &stoneName : &air; };
    Query kq;
    kq.ray = {{1, 0, 0}, {2, 0, 0}, {3, 0, 0}};
    kq.held = "minecraft:redstone_torch";
    kq.redirectOnly = true;
    auto kd = decide(kq, palK, expK, worldK);
    CHECK((kd.why == Why::WaitSupport && kd.hasFirst && kd.first == Vec3i{3, 0, 0}));
    kq.skip = [](int x, int, int) { return x == 3; };
    kd = decide(kq, palK, expK, worldK);
    CHECK((kd.why == Why::WaitSupport && kd.target == Vec3i{2, 0, 0}));
    kq.held = "minecraft:stone";
    kq.skip = [](int x, int, int) { return x == 2; };
    kd = decide(kq, palK, expK, worldK);
    CHECK((kd.action == Action::Redirect && kd.target == Vec3i{3, 0, 0}));
    // 只改道的（对着空中点、扫放）：放不下时照原样，也说得出为什么
    WorldFn nothing = [&](int, int, int) -> const std::string * { return &air; };
    kd = decide(kq, palK, expK, nothing);
    CHECK((kd.action == Action::Vanilla && kd.why == Why::NoSupport && kd.target == Vec3i{3, 0, 0}));
  }
  q.redirectOnly = true;
  CHECK((decide(q, pal, expected, world).action == Action::Vanilla));
  q.redirectOnly = false;
  q.held.clear();
  CHECK((decide(q, pal, expected, world).action == Action::Vanilla));
  // The log above: only the x faces give its axis; with nothing to the side it goes on the block below,
  // turned the wrong way (fixed afterwards in single player).
  q.ray = {{0, 1, 0}};
  q.held = "minecraft:oak_log";
  CHECK((decide(q, pal, expected, world).why == Why::NoSupport));
  q.airPlace = true; // nothing around: click the air cell itself
  d = decide(q, pal, expected, world);
  CHECK((d.action == Action::Redirect && d.click.air && d.click.support == Vec3i{0, 1, 0} && d.click.face == 1 &&
         !d.click.exact && std::fabs(d.click.hit[1] - 2.0f) < 1e-6f));
  q.airPlace = false;
  placed[{0, 0, 0}] = stone;
  d = decide(q, pal, expected, world);
  CHECK((d.action == Action::Redirect && d.click.face == 1 && !d.click.exact));
  placed[{-1, 1, 0}] = stone;
  d = decide(q, pal, expected, world);
  CHECK((d.action == Action::Redirect && d.click.face == 5 && d.click.support == Vec3i{-1, 1, 0} && d.click.exact));
  // Placed stone: a click on its east face would put a block where the structure wants air.
  q.ray = {{-1, 0, 0}, {0, 0, 0}};
  q.hitBlock = true;
  q.hit = {0, 0, 0};
  q.hitFace = 5;
  q.held = "minecraft:stone";
  d = decide(q, pal, expected, world);
  CHECK((d.action == Action::Block && d.why == Why::WantsAir && d.target == Vec3i{1, 0, 0}));
  q.protect = false;
  CHECK((decide(q, pal, expected, world).action == Action::Vanilla));
  q.protect = true;
  // Outside the projection: as usual.
  q.hitFace = 3;
  CHECK((decide(q, pal, expected, world).action == Action::Vanilla));
  // The top slab at (2,0,0): its west neighbour is air, the floor gives a bottom slab, so (3,0,0) is better.
  q.ray = {{2, 0, 0}};
  q.hitBlock = false;
  q.held = "minecraft:oak_slab";
  d = decide(q, pal, expected, world);
  CHECK((d.action == Action::Redirect && d.click.face == 1 && !d.click.exact));
  placed[{3, 0, 0}] = stone;
  d = decide(q, pal, expected, world);
  CHECK((d.action == Action::Redirect && d.click.face == 4 && std::fabs(d.click.hit[1] - 0.75f) < 1e-6f &&
        std::fabs(d.click.hit[0] - 3.0f) < 1e-6f));
  // Water: looked through when it is there, and a block may not go where the structure wants water.
  {
    std::vector<BlockSpec> wpal = {spec("minecraft:water", {{"liquid_depth", 1}}), spec("minecraft:dirt")};
    const std::string water = "minecraft:flowing_water";
    WorldFn wet = [&](int, int y, int) -> const std::string * { return y < 0 ? &stone : &water; };
    ExpectedFn wexp = [](int x, int y, int z) { return y == 0 && z == 0 ? (x == 5 ? 1 : 0) : -1; };
    Vec3i t;
    Query wq;
    wq.ray = {{4, 0, 0}, {5, 0, 0}, {5, -1, 0}};
    CHECK((findTarget(wq, wpal, wexp, wet, t) == 1 && t == Vec3i{5, 0, 0}));
    wq.ray = {{4, 0, 0}, {4, -1, 0}};
    CHECK((findTarget(wq, wpal, wexp, wet, t) == -1));
    wq.ray = {{4, 0, 0}, {4, -1, 0}};
    wq.hitBlock = true;
    wq.hit = {4, -1, 0};
    wq.hitFace = 1;
    wq.held = "minecraft:oak_log";
    auto wd = decide(wq, wpal, wexp, wet);
    CHECK((wd.action == Action::Block && wd.why == Why::WantsLiquid && wd.item == "minecraft:water_bucket"));
    wq.held = "minecraft:water_bucket";
    CHECK((decide(wq, wpal, wexp, wet).action == Action::Vanilla));
  }
  // A chest next to the target is not clicked.
  placed[{3, 0, 0}] = "minecraft:chest";
  d = decide(q, pal, expected, world);
  CHECK((d.action == Action::Redirect && d.click.support == Vec3i{2, -1, 0} && !d.click.exact));
  // 单人改方向：同一种方块只换朝向这类状态
  {
    CHECK(sameKind("minecraft:powered_repeater", "minecraft:unpowered_repeater"));
    CHECK(sameKind("minecraft:lit_furnace", "minecraft:furnace"));
    CHECK(sameKind("minecraft:unlit_redstone_torch", "minecraft:redstone_torch"));
    CHECK(!sameKind("minecraft:chest", "minecraft:trapped_chest"));
    const auto have = spec("minecraft:unpowered_repeater",
                           {{"minecraft:cardinal_direction", std::string("north")}, {"repeater_delay", 0}});
    const auto want = spec("minecraft:powered_repeater",
                           {{"minecraft:cardinal_direction", std::string("east")}, {"repeater_delay", 2}});
    const auto t = turnedLike(have, want);
    CHECK((t && t->name == "minecraft:unpowered_repeater" &&
           std::get<std::string>(t->states.at("minecraft:cardinal_direction")) == "east" &&
           std::get<std::int32_t>(t->states.at("repeater_delay")) == 2));
    CHECK(!turnedLike(want, want)); // 一样：不用改
    CHECK(!turnedLike(spec("minecraft:piston", {{"facing_direction", 1}}),
                      spec("minecraft:chest", {{"minecraft:cardinal_direction", std::string("south")}})));
    // 充能、开关这类留世界里的
    const auto o = turnedLike(
        spec("minecraft:observer", {{"minecraft:facing_direction", std::string("up")}, {"powered_bit", 1}}),
        spec("minecraft:observer", {{"minecraft:facing_direction", std::string("west")}, {"powered_bit", 0}}));
    CHECK((o && std::get<std::string>(o->states.at("minecraft:facing_direction")) == "west" &&
           std::get<std::int32_t>(o->states.at("powered_bit")) == 1));
    // 铁轨：游戏接成弯的，改回投影的方向；充能的位留着
    const auto r = turnedLike(spec("minecraft:golden_rail", {{"rail_direction", 1}, {"rail_data_bit", 1}}),
                              spec("minecraft:golden_rail", {{"rail_direction", 0}, {"rail_data_bit", 0}}));
    CHECK((r && std::get<std::int32_t>(r->states.at("rail_direction")) == 0 &&
           std::get<std::int32_t>(r->states.at("rail_data_bit")) == 1));
    // 门：朝向和合页改；红石打开的不关上
    const auto door = turnedLike(
        spec("minecraft:wooden_door", {{"minecraft:cardinal_direction", std::string("north")}, {"door_hinge_bit", 0},
                                       {"open_bit", 1}, {"upper_block_bit", 1}}),
        spec("minecraft:wooden_door", {{"minecraft:cardinal_direction", std::string("east")}, {"door_hinge_bit", 1},
                                       {"open_bit", 0}, {"upper_block_bit", 1}}));
    CHECK((door && std::get<std::string>(door->states.at("minecraft:cardinal_direction")) == "east" &&
           std::get<std::int32_t>(door->states.at("door_hinge_bit")) == 1 &&
           std::get<std::int32_t>(door->states.at("open_bit")) == 1));
    // 投影里开着的：放下后也打开，铁的不动（要红石）
    const auto opened = [&](const char *name, int have, int want) {
      const auto t = turnedLike(spec(name, {{"direction", 2}, {"open_bit", have}}), spec(name, {{"direction", 2}, {"open_bit", want}}));
      return t && std::get<std::int32_t>(t->states.at("open_bit")) == 1;
    };
    CHECK(opened("minecraft:spruce_trapdoor", 0, 1) && opened("minecraft:fence_gate", 0, 1) && opened("minecraft:copper_door", 0, 1));
    CHECK(!opened("minecraft:spruce_trapdoor", 1, 0) && !opened("minecraft:spruce_trapdoor", 1, 1) && !opened("minecraft:iron_trapdoor", 0, 1));
    CHECK(!turnedLike(spec("minecraft:lever", {{"open_bit", 0}}), spec("minecraft:lever", {{"open_bit", 1}})));
  }
  {
    const auto h = javaToBedrock(parseJavaState("minecraft:hopper[enabled=true,facing=down]"));
    CHECK((h && std::get<std::int32_t>(h->block.states.at("toggle_bit")) == 0));
    const auto l = javaToBedrock(parseJavaState("minecraft:hopper[enabled=false,facing=east]"));
    CHECK((l && std::get<std::int32_t>(l->block.states.at("toggle_bit")) == 1 &&
           std::get<std::int32_t>(l->block.states.at("facing_direction")) == 5));
  }
}

#ifdef LAMIUM_TEST_JSON
int testSettingsEntities(); // tests/SettingsTest.cpp: failures
int testSettingsWorlds();
int testBadJson();
#endif

static void testFloaters() {
  using namespace lamium::ui;
  Floaters f;
  f.set({{"ball", "", true, false, 0.1f, 0.3f}, {"sw", "投影", false, false, 0.9f, 0.4f}});
  CHECK(!f.touch(Panel::kDown, 0, 192, 324)); // nothing laid out yet: the game's
  const auto draws = f.frame(1920, 1080);
  CHECK(draws.size() > 30); // the ball's block and the switch
  // A tap on the ball.
  CHECK(f.touch(Panel::kDown, 0, 192, 324));
  CHECK(f.touch(Panel::kUp, 0, 193, 325));
  CHECK(f.takeTaps() == std::vector<std::string>{"ball"});
  CHECK(f.takeMoved().empty());
  // Beside every button: the game's.
  CHECK(!f.touch(Panel::kDown, 0, 960, 540));
  CHECK(!f.touch(Panel::kUp, 0, 960, 540));
  // Dragged: moves, no tap; kept on the screen.
  CHECK(f.touch(Panel::kDown, 0, 1728, 432));
  CHECK(f.touch(Panel::kMove, 0, 1728 - 400, 432 + 100));
  f.set({{"ball", "", true, false, 0.1f, 0.3f}, {"sw", "投影", false, false, 0.9f, 0.4f}}); // a refresh mid-drag
  CHECK(std::abs(f.list()[1].fx - (0.9f - 400.0f / 1920)) < 1e-3f);
  CHECK(f.touch(Panel::kMove, 0, 1728 + 900, 432));
  CHECK(f.touch(Panel::kUp, 0, 1728 + 900, 432));
  CHECK(f.takeTaps().empty());
  const auto moved = f.takeMoved();
  CHECK(moved.size() == 1 && moved[0].id == "sw" && moved[0].fx < 1 && moved[0].fx * 1920 + 40 <= 1920 && moved[0].fx * 1920 + 50 > 1920);
  // A second finger on a button while the first holds another.
  CHECK(f.touch(Panel::kDown, 3, 192, 324));
  CHECK(f.touch(Panel::kPointerDown, 4, moved[0].fx * 1920, 432));
  CHECK(f.touch(Panel::kPointerUp, 4, moved[0].fx * 1920, 432));
  CHECK(f.touch(Panel::kUp, 3, 192, 324));
  CHECK(f.takeTaps().size() == 2);
  CHECK(f.touch(Panel::kDown, 0, 192, 324) && !f.touch(Panel::kCancel, 0, 192, 324)); // the game hears of it too
  CHECK(!f.touch(Panel::kUp, 0, 192, 324) && f.takeTaps().empty());
}

static void testCanvas(const std::filesystem::path &) {
  using namespace lamium::render;
  std::size_t i = 0;
  const std::string s = "a中\xF0\x9F\x98\x80\xFF";
  CHECK(nextChar(s, i) == 'a' && nextChar(s, i) == 0x4E2D && nextChar(s, i) == 0x1F600 && nextChar(s, i) == 0xFFFD &&
        i == s.size());
  // Shapes without fonts.
  Canvas canvas(256);
  std::vector<Cmd> layer;
  Cmd r;
  r.type = CmdType::RectFilled;
  r.x = 10, r.y = 20, r.w = 100, r.h = 40, r.x3 = 8, r.color = 0x80FF0000u;
  layer.push_back(r);
  Cmd l;
  l.type = CmdType::Line;
  l.x = 0, l.y = 0, l.w = 30, l.h = 40, l.size = 4, l.color = 0xFFFFFFFFu;
  layer.push_back(l);
  Cmd img;
  img.type = CmdType::Image;
  img.x = 5, img.y = 5, img.w = 16, img.h = 16, img.color = 0xFFFFFFFFu, img.imageId = "icon";
  layer.push_back(img);
  layer.push_back(r);
  Cmd clear = r;
  clear.color = 0x00FFFFFFu; // fully clear: left out
  layer.push_back(clear);
  std::vector<Vertex> verts;
  std::vector<Batch> batches;
  canvas.build({&layer}, [](const std::string &id) { return id == "icon"; }, verts, batches);
  CHECK(verts.size() == 6 * 4);
  CHECK(batches.size() == 3 && batches[0].image.empty() && batches[0].count == 12 && batches[1].image == "icon" &&
        batches[2].count == 6);
  CHECK(verts[0].mode == 1 && verts[0].half[0] == 50 && verts[0].half[1] == 20 && verts[0].radius == 8);
  CHECK(verts[0].color == 0x800000FFu); // r first in memory
  CHECK(std::abs(verts[0].pos[0] - 9) < 1e-4f && std::abs(verts[0].pos[1] - 19) < 1e-4f); // a pixel out for the edge
  // The line: a capsule along (30, 40), 50 long.
  CHECK(std::abs(verts[6].half[0] - 27) < 1e-4f && verts[6].half[1] == 2 && verts[6].radius == 2);
  canvas.build({&layer}, [](const std::string &) { return false; }, verts, batches);
  CHECK(batches.size() == 1 && verts.size() == 18);

  // Text with a font from this computer, if it has one.
  const char *latin[] = {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                         "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf"};
  const char *cjk[] = {"/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc",
                       "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"};
  auto load = [](const char *path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::shared_ptr<std::vector<std::uint8_t>>();
    return std::make_shared<std::vector<std::uint8_t>>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  };
  auto fonts = std::make_shared<Fonts>();
  CHECK(!fonts->add(nullptr, reinterpret_cast<const std::uint8_t *>("not a font at all"), 17));
  for (const char *p : latin)
    if (auto d = load(p); d && fonts->add(d, d->data(), d->size())) break;
  bool chinese = false;
  for (const char *p : cjk)
    if (auto d = load(p); d && Fonts::facesIn(d->data(), d->size()) > 0) {
      CHECK(!Fonts::familyName(d->data(), d->size(), 0).empty());
      chinese = fonts->add(d, d->data(), d->size());
      break;
    }
  if (fonts->count() == 0) {
    std::printf("  (no font on this computer: text not tested)\n");
    return;
  }
  CHECK(fonts->find('A').first == 0);
  CHECK(fonts->advance('A', 20) > 8 && fonts->advance('A', 20) < 18);
  CHECK(std::abs(fonts->width("AA", 20) - 2 * fonts->advance('A', 20)) < 1e-4f);
  CHECK(fonts->find(0x10FFFE).first == -1);
  CHECK(fonts->advance(0x10FFFE, 20) == 10);
  if (chinese) {
    CHECK(fonts->find(0x4E2D).first == int(fonts->count()) - 1);
    CHECK(std::abs(fonts->advance(0x4E2D, 30) - 30) < 3);
  }
  Canvas text(256);
  text.setFonts(fonts);
  text.takeDirtyRows();
  std::vector<Cmd> words;
  Cmd t;
  t.type = CmdType::Text;
  t.x = 100, t.y = 50, t.size = 24, t.color = 0xFFFFFFFFu, t.text = chinese ? "Ab 中文" : "Ab c";
  words.push_back(t);
  text.build({&words}, {}, verts, batches);
  const std::size_t letters = chinese ? 4 : 3;
  CHECK(verts.size() == 6 * letters); // the space has no picture
  CHECK(text.glyphCount() == letters + 1);
  const auto rows = text.takeDirtyRows();
  CHECK(rows.second > rows.first);
  CHECK(text.takeDirtyRows().second == 0);
  CHECK(verts[0].mode == 2 && verts[0].pos[1] < 50 && verts[2].pos[1] > 40); // 'A' stands on the baseline
  CHECK(verts[0].pos[0] >= 100 && verts[0].pos[0] < 104);
  int lit = 0;
  for (auto a : text.atlas()) lit += a > 128;
  CHECK(lit > 40);
  // Drawn again: nothing new in the atlas.
  text.build({&words}, {}, verts, batches);
  CHECK(text.glyphCount() == letters + 1 && text.takeDirtyRows().second == 0);
  // More sizes than the atlas holds: started again with this frame's glyphs.
  std::vector<Cmd> many;
  for (int k = 0; k < 60; k++) {
    Cmd m = t;
    m.text = "WMQ";
    m.size = 20 + float(k);
    many.push_back(m);
  }
  text.build({&many}, {}, verts, batches);
  CHECK(text.resets() >= 2);
  CHECK(!verts.empty());
}

static void testPanel() {
  using namespace lamium::ui;
  CHECK(formatNumber(0.55, 0.01, false) == "0.55");
  CHECK(formatNumber(2.0, 0.05, false) == "2");
  CHECK(formatNumber(12.4, 1, true) == "12");
  CHECK(niceStep(0.9, 20) == 0.05);
  CHECK(wrapText("一二三四五六", 10, 30, 1).front() == "一二…");
  CHECK(wrapText("ab\ncd", 10, 100, 3).size() == 2);
  using Lines = std::vector<std::string>;
  CHECK((wrapText("一二三」四", 10, 30, 3) == Lines{"一二", "三」四"})); // no line starts with a closing bracket…
  CHECK((wrapText("一二「三四", 10, 30, 3) == Lines{"一二", "「三四"})); // …or ends with an opening one
  CHECK((wrapText("一二三。」四", 10, 40, 3) == Lines{"一二", "三。」四"}));
  CHECK((wrapText("一二三四", 10, 20, 3) == Lines{"一二", "三四"}));
  CHECK((wrapText("。。。。。", 10, 20, 9).size() <= 5)); // nothing but these: still goes on
  CHECK((wrapText("」」」", 10, 10, 9) == Lines{"」", "」", "」"}));

  std::vector<Tab> tabs = {{"a", "第一页", ""}, {"b", "第二页", ""}};
  std::vector<Item> items;
  auto add = [&](std::string tab, std::string key, Kind kind, std::string value, std::vector<std::string> options = {},
                 std::vector<Condition> when = {}) {
    Item it;
    it.tab = tab;
    it.section = "组";
    it.key = key;
    it.title = key;
    it.kind = kind;
    it.value = value;
    it.options = options;
    it.shownWhen = when;
    if (kind == Kind::SliderInt) {
      it.min = "0";
      it.max = "10";
    }
    items.push_back(it);
  };
  add("a", "on", Kind::Toggle, "false");
  add("a", "detail", Kind::SliderInt, "5", {}, {{"on", Op::Truthy, ""}});
  add("a", "rot", Kind::Choice, "0", {"0°", "90°", "180°", "270°"});
  add("a", "file", Kind::Choice, "0", {"一个很长很长的文件名.mcstructure", "b", "c", "d", "e", "f", "g"});
  add("a", "x", Kind::Text, "10");
  add("a", "name", Kind::Text, "家");
  add("a", "go", Kind::Button, "");
  for (int i = 0; i < 30; i++) add("b", "t" + std::to_string(i), Kind::Toggle, "false");
  Panel p;
  p.setContent(tabs, items);
  CHECK(!p.touch(Panel::kDown, 0, 500, 500)); // shut: the game's
  p.setOpen(true);
  p.frame(1920, 1080);
  const auto box = [&](const std::string &what, const std::string &key, int arg = 0) -> std::optional<HitBox> {
    for (const auto &b : p.hitBoxes())
      if (b.what == what && b.key == key && b.arg == arg) return b;
    return std::nullopt;
  };
  const auto tap = [&](const std::optional<HitBox> &b) {
    CHECK(b.has_value());
    if (!b) return;
    CHECK(p.touch(Panel::kDown, 0, b->x + b->w / 2, b->y + b->h / 2));
    CHECK(p.touch(Panel::kUp, 0, b->x + b->w / 2, b->y + b->h / 2));
    p.frame(1920, 1080);
  };
  CHECK(!p.touch(Panel::kDown, 0, 2, 2)); // beside the panel: the game's
  p.touch(Panel::kUp, 0, 2, 2);
  { // A finger that went down in the game stays the game's when it slides onto the panel: it must hear it lifted.
    const auto boxes = p.hitBoxes();
    CHECK(!boxes.empty());
    const float x = boxes[0].x + boxes[0].w / 2, y = boxes[0].y + boxes[0].h / 2;
    CHECK(!p.touch(Panel::kDown, 0, 2, 2) && !p.touch(Panel::kMove, 0, x, y));
    CHECK(p.touch(Panel::kPointerDown, 1, x, y) && p.touch(Panel::kMove, 1, 2, 2) && !p.touch(Panel::kMove, 0, x, y));
    CHECK(!p.touch(Panel::kPointerUp, 0, x, y) && p.touch(Panel::kUp, 1, 2, 2) && !p.touch(Panel::kUp, 1, 2, 2));
    CHECK(p.touch(Panel::kDown, 0, x, y) && !p.touch(Panel::kCancel, 0, x, y) && !p.touch(Panel::kMove, 0, x, y));
  }
  CHECK(!box("slider", "detail")); // hidden while "on" is off
  tap(box("toggle", "on"));
  auto ch = p.takeChanges();
  CHECK(ch.size() == 1 && ch[0].key == "on" && ch[0].value == "true");
  CHECK(box("slider", "detail").has_value());
  tap(box("minus", "detail"));
  ch = p.takeChanges();
  CHECK(ch.size() == 1 && ch[0].value == "4");
  tap(box("option", "rot", 2)); // four short options: side by side
  ch = p.takeChanges();
  CHECK(ch.size() == 1 && ch[0].key == "rot" && ch[0].value == "2");
  tap(box("dropdown", "file")); // seven: a list that drops down
  CHECK(p.dropKey() == "file");
  tap(box("popup", "file", 3));
  ch = p.takeChanges();
  CHECK(ch.size() == 1 && ch[0].key == "file" && ch[0].value == "3");
  CHECK(p.dropKey().empty());
  tap(box("dropdown", "file"));
  tap(box("toggle", "on")); // beside the open list: only shuts it
  CHECK(p.dropKey().empty() && p.takeChanges().empty());
  tap(box("plus", "x"));
  ch = p.takeChanges();
  CHECK(ch.size() == 1 && ch[0].key == "x" && ch[0].value == "11");
  // A number being typed: + goes on from it, and nothing is left to overwrite that; the same with a slider's value.
  tap(box("field", "x"));
  CHECK(p.editing());
  p.setEditText("25");
  tap(box("plus", "x"));
  ch = p.takeChanges();
  CHECK(!p.editing() && ch.size() == 2 && ch[0].value == "25" && ch[1].key == "x" && ch[1].value == "26");
  tap(box("field", "detail"));
  p.setEditText("1");
  tap(box("slider", "detail"));
  ch = p.takeChanges();
  CHECK(!p.editing() && ch.size() == 1 && ch[0].key == "detail" && ch[0].value != "1");
  tap(box("field", "name"));
  CHECK(p.editing() && p.editText() == "家");
  CHECK(p.textInput("门口"));
  CHECK(p.key(Panel::kKeyDel, 0, true));
  CHECK(p.editText() == "家门");
  p.frame(1920, 1080);
  tap(box("ok", "name"));
  ch = p.takeChanges();
  CHECK(!p.editing() && ch.size() == 1 && ch[0].key == "name" && ch[0].value == "家门");
  // The system's input method sends the whole text; each tap on the box asks for it again.
  const unsigned asks = p.keyboardAsks();
  tap(box("field", "name"));
  tap(box("field", "name"));
  CHECK(p.keyboardAsks() == asks + 2 && p.editText() == "家门");
  p.setEditText("新\n的名字");
  CHECK(p.editText() == "新的名字");
  p.setEditText(std::string(200, 'a'));
  CHECK(p.editText().size() == 120);
  p.setEditText("仓库");
  p.finishEdit();
  ch = p.takeChanges();
  CHECK(!p.editing() && ch.size() == 1 && ch[0].key == "name" && ch[0].value == "仓库");
  CHECK(!p.textInput("x"));
  tap(box("button", "go"));
  ch = p.takeChanges();
  CHECK(ch.size() == 1 && ch[0].key == "go" && ch[0].value.empty());
  { // 简洁菜单：不常用的藏起来，打开「显示全部设置」才有
    auto few = items;
    for (auto &it : few)
      if (it.key == "x") it.advanced = true;
    p.setView(false, false);
    p.setContent(tabs, few);
    p.frame(1920, 1080);
    CHECK(!box("plus", "x").has_value() && box("toggle", "on").has_value());
    p.setView(true, false);
    p.frame(1920, 1080);
    CHECK(box("plus", "x").has_value());
    p.setView(true, true);
    p.setContent(tabs, items);
    p.frame(1920, 1080);
  }
  // A long page scrolls with a drag, and a drag presses nothing.
  tap(box("tab", "b"));
  CHECK(p.tab() == "b");
  const auto before = box("toggle", "t3");
  CHECK(before.has_value());
  if (before) {
    const float x = before->x + 40, y = before->y + 10;
    p.touch(Panel::kDown, 0, x, y);
    for (int i = 1; i <= 10; i++) p.touch(Panel::kMove, 0, x, y - 30.0f * float(i));
    p.touch(Panel::kUp, 0, x, y - 300);
    p.frame(1920, 1080);
    const auto after = box("toggle", "t3");
    CHECK(!after || after->y < before->y - 200);
    CHECK(p.takeChanges().empty());
  }
  // Holding + steps on.
  tap(box("tab", "a"));
  if (const auto plus = box("plus", "x")) {
    p.touch(Panel::kDown, 0, plus->x + 5, plus->y + 5);
    for (int i = 0; i <= 10; i++) p.frame(1920, 1080, 0.1 * i);
    p.touch(Panel::kUp, 0, plus->x + 5, plus->y + 5);
    CHECK(p.takeChanges().size() >= 5);
  }
  tap(box("close", ""));
  CHECK(!p.isOpen());
}

// Which player of a hosted world is the one who plays here: friends and the host's way through a portal.
static void testOwnPlayer() {
  using game::OwnPlayer;
  using namespace std::chrono_literals;
  const int host = 0, again = 0, friend1 = 0, friend2 = 0;
  const auto t0 = OwnPlayer::Clock::time_point{} + 1h;
  { // The first to tick, before a picture was drawn; friends next to and far from the host are none of it.
    OwnPlayer own;
    CHECK(own.tick(&host, -1, t0));
    for (int i = 1; i < 400; i++) {
      const auto t = t0 + i * 50ms;
      CHECK(own.tick(&host, 0.1f, t));
      CHECK(!own.tick(&friend1, 1.5f, t));
      CHECK(!own.tick(&friend2, 900, t));
    }
    CHECK(own.player() == &host);
  }
  { // The host goes to the nether: nothing drawn meanwhile, or the old place still.
    OwnPlayer own;
    CHECK(own.tick(&host, 0, t0));
    for (int i = 1; i < 300; i++) {
      const auto t = t0 + i * 50ms;
      CHECK(!own.tick(&friend1, i < 20 ? 300.f : -1.f, t));
    }
    CHECK(own.tick(&host, -1, t0 + 15s));
    CHECK(own.player() == &host);
  }
  { // A friend stood right beside the portal and was taken for the host: put right three seconds after it is back.
    OwnPlayer own;
    CHECK(own.tick(&host, 0, t0));
    CHECK(!own.tick(&friend1, 3, t0 + 1900ms));
    CHECK(own.tick(&friend1, 3, t0 + 2100ms));
    int until = 0;
    for (int i = 0; i < 100 && own.player() != &host; i++, until++) {
      const auto t = t0 + 2150ms + i * 50ms;
      if (own.player() == &friend1) own.tick(&friend1, 2000, t);
      own.tick(&host, 0.5f, t);
    }
    CHECK(until >= 59 && until <= 62);
    CHECK(!own.tick(&friend1, 2000, t0 + 6s));
  }
  { // Nearer for a moment only (a teleport the device has not shown yet): no change.
    OwnPlayer own;
    CHECK(own.tick(&host, 0, t0));
    for (int i = 1; i < 400; i++) {
      const auto t = t0 + i * 50ms;
      const bool away = i % 60 < 40; // two seconds of three
      CHECK(own.tick(&host, away ? 500.f : 0.f, t));
      CHECK(!own.tick(&friend1, 4, t));
    }
  }
  { // The game marks the host: nothing else counts, wherever anyone stands and however long the host is gone.
    OwnPlayer own;
    CHECK(own.tick(&friend1, 0, t0)); // not seen yet that players are marked
    CHECK(own.tick(&host, 500, t0 + 50ms, true));
    for (int i = 2; i < 200; i++) CHECK(!own.tick(&friend1, 0, t0 + i * 1s));
    CHECK(own.player() == &host);
    CHECK(own.tick(&again, -1, t0 + 300s, true)); // another world: at once
    CHECK(own.player() == &again);
    CHECK(!own.tick(&host, 0, t0 + 301s)); // a friend at the address the old host had
  }
  { // Another world: the new host once the first picture is drawn, and without a picture after a minute.
    OwnPlayer own;
    CHECK(own.tick(&host, 0, t0));
    CHECK(!own.tick(&again, -1, t0 + 3s));
    CHECK(!own.tick(&again, -1, t0 + 5s));
    CHECK(own.tick(&again, 0, t0 + 5050ms));
    CHECK(!own.tick(&host, -1, t0 + 60s));
    CHECK(own.tick(&host, -1, t0 + 66s));
  }
  { // No telling how far anyone is (0 for all): the first, and after two seconds without it the next, as ever.
    OwnPlayer own;
    CHECK(own.tick(&host, 0, t0));
    CHECK(!own.tick(&friend1, 0, t0 + 1s));
    CHECK(own.tick(&friend1, 0, t0 + 2s));
    CHECK(!own.tick(&host, 0, t0 + 3s));
    CHECK(own.player() == &friend1);
  }
}

static void testVillage() {
  using namespace lamium::game::village;
  const float b[6] = {-40.0f, 50.0f, 10.0f, 25.0f, 90.0f, 75.0f};
  const auto c = centerOf(b);
  CHECK(c[0] == -8 && c[1] == 70 && c[2] == 42);
  const float neg[6] = {-11.0f, -64.0f, -11.0f, -4.0f, -60.0f, -4.0f};
  const auto n = centerOf(neg);
  CHECK(n[0] == -8 && n[1] == -62 && n[2] == -8); // floor(-7.5) = -8
  const auto z = golemZone(c);
  CHECK(z.x1 - z.x0 + 1 == 17 && z.y1 - z.y0 + 1 == 13 && z.z1 - z.z0 + 1 == 17);
  CHECK(z.x0 == -16 && z.y0 == 64 && z.z0 == 34);
  const auto needs = [](int residents, int beds, int golems, int worked) {
    VillageData d;
    d.residents = residents, d.beds = beds, d.golems = golems, d.worked = worked;
    return golemNeeds(d);
  };
  CHECK(needs(10, 20, 0, 8).ok && needs(10, 20, 0, 8).verdict == "能刷铁傀儡");
  CHECK(needs(10, 20, 0, 8).counts == "村民 10/10  床 20/20  上过班 8/8");
  CHECK(!needs(10, 20, 0, 7).ok && needs(10, 20, 0, 7).verdict == "不刷铁傀儡：还差 1 个村民去上班");
  CHECK(needs(10, 20, 0, -1).ok && needs(10, 20, 0, -1).counts == "村民 10/10  床 20/20"); // 没读到上班的：不说
  CHECK(!needs(10, 20, 1, 10).ok && needs(10, 20, 1, 10).verdict.starts_with("铁傀儡够了"));
  CHECK(needs(20, 20, 1, 20).ok && !needs(19, 20, 1, 19).ok);
  CHECK(!needs(9, 30, 0, 9).ok && needs(9, 30, 0, 9).verdict == "不刷铁傀儡：还差 1 个村民");
  CHECK(!needs(25, 24, 0, 25).ok && needs(25, 24, 0, 25).counts.find("床 24/25") != std::string::npos); // 床不能比村民少
  CHECK(needs(0, 0, 0, 0).verdict == "不刷铁傀儡：还差 10 个村民、还差 20 张床");
  CHECK(std::string(poiName(0)) == "床" && std::string(poiName(1)) == "钟" && std::string(poiName(2)) == "工作方块");
}

/** 假内存：只有登记过的块能读（像游戏里的 ReadableMap）。 */
struct FakeVillageMem {
  std::vector<std::pair<std::uintptr_t, std::size_t>> ranges;
  template <class T> std::optional<T> read(std::uintptr_t a) const {
    for (const auto &[b, n] : ranges)
      if (a >= b && a + sizeof(T) <= b + n) {
        T v;
        std::memcpy(&v, reinterpret_cast<const void *>(a), sizeof(T));
        return v;
      }
    return std::nullopt;
  }
};

/** 一块 8 字节对齐的内存，按偏移写。 */
struct FakeBlock {
  std::vector<std::uint64_t> w;
  explicit FakeBlock(std::size_t bytes, FakeVillageMem &mem) : w(bytes / 8 + 1, 0) { mem.ranges.emplace_back(addr(), bytes); }
  std::uintptr_t addr() const { return reinterpret_cast<std::uintptr_t>(w.data()); }
  void put64(std::size_t off, std::uint64_t v) { std::memcpy(reinterpret_cast<char *>(w.data()) + off, &v, 8); }
  void put32(std::size_t off, std::int32_t v) { std::memcpy(reinterpret_cast<char *>(w.data()) + off, &v, 4); }
  void putf(std::size_t off, float v) { std::memcpy(reinterpret_cast<char *>(w.data()) + off, &v, 4); }
};

/** poiOff：POIInstance → 位置（各版本不一样）。 */
static void testVillageRead(std::size_t poiOff) {
  namespace v = lamium::game::village;
  FakeVillageMem mem;
  FakeBlock village(0x280, mem), work(0x40, mem), buckets(0x40, mem), poiNode(0x60, mem), dwNode(0x40, mem), bed(0xe0, mem),
      bell(0xe0, mem), bed2(0xe0, mem), ctrlBed(0x20, mem), ctrlBell(0x20, mem), ctrlBed2(0x20, mem), vec(0x40, mem);
  const float b[6] = {-40.0f, 50.0f, 10.0f, 25.0f, 90.0f, 75.0f};
  for (int i = 0; i < 6; i++) village.putf(0x128 + 4 * std::size_t(i), b[i]);
  // 认领表 +0x60：一个村民（ID 42）认领了床和钟
  village.put64(0x60, buckets.addr());
  village.put64(0x68, 1);
  village.put64(0x70, poiNode.addr());
  village.put64(0x78, 1);
  village.putf(0x80, 1.0f);
  poiNode.put64(0x10, 42);
  poiNode.put64(0x18, bed.addr());
  poiNode.put64(0x20, ctrlBed.addr());
  poiNode.put64(0x28, bell.addr());
  poiNode.put64(0x30, ctrlBell.addr());
  auto poi = [&](FakeBlock &o, int x, int y, int z, int type) {
    o.put32(poiOff, x);
    o.put32(poiOff + 4, y);
    o.put32(poiOff + 8, z);
    o.put64(poiOff + 0x10, 1);
    o.put64(poiOff + 0x18, 2);
    o.put32(poiOff + 0x2c, type);
  };
  poi(bed, 1, 64, 2, 0);
  poi(bell, 5, 64, 5, 1);
  poi(bed2, 2, 64, 2, 0);
  // 住户表 +0x88：村民一个，铁傀儡、袭击者、猫没有
  village.put64(0x88, buckets.addr());
  village.put64(0x90, 1);
  village.put64(0x98, dwNode.addr());
  village.put64(0xa0, 1);
  for (int role = 0; role < 4; role++) village.putf(0x88 + 0x28 * std::size_t(role) + 0x20, 1.0f);
  dwNode.put64(0x10, 42);
  dwNode.put32(0x20, 3);
  dwNode.put32(0x24, 64);
  dwNode.put32(0x28, 3);
  // 没人认领的床 +0x18
  village.put64(0x18, vec.addr());
  village.put64(0x20, vec.addr() + 16);
  village.put64(0x28, vec.addr() + 32);
  vec.put64(0, bed2.addr());
  vec.put64(8, ctrlBed2.addr());
  // 上过班的 +0x1f0：两个，一个是昨天的；现在的刻 +0x160
  village.put64(0x160, 100000);
  village.put64(0x1f0, work.addr());
  village.put64(0x1f8, work.addr() + 32);
  village.put64(0x200, work.addr() + 64);
  work.put64(0, 42);
  work.put64(8, 76001);
  work.put64(16, 43);
  work.put64(24, 76000);

  {
    v::Reader<FakeVillageMem> r(mem);
    const auto d = v::readVillage(r, village.addr(), poiOff);
    CHECK(!r.failed());
    CHECK(d.villagers.size() == 1 && d.villagers[0].id == 42 && d.villagers[0].hasPos && d.villagers[0].x == 3);
    CHECK(d.pois.size() == 3 && d.beds == 2 && d.golems == 0 && d.cats == 0 && d.residents == 1 && d.worked == 1);
    const auto &got = d.villagers[0].poi;
    CHECK(got[0] >= 0 && d.pois[std::size_t(got[0])].type == 0 && d.pois[std::size_t(got[0])].claimed &&
          d.pois[std::size_t(got[0])].x == 1);
    CHECK(got[1] >= 0 && d.pois[std::size_t(got[1])].type == 1 && d.pois[std::size_t(got[1])].z == 5);
    CHECK(got[2] == -1);
    CHECK(std::count_if(d.pois.begin(), d.pois.end(), [](const v::VillagePoi &p) { return !p.claimed; }) == 1);
    CHECK(d.pois[0].owners == 1 && d.pois[0].capacity == 2);
  }
  { // 上过班的那段不像：别的照样
    village.put64(0x1f8, work.addr() + 7);
    v::Reader<FakeVillageMem> r(mem);
    const auto d = v::readVillage(r, village.addr(), poiOff);
    CHECK(!r.failed() && d.worked == -1 && d.beds == 2);
    village.put64(0x1f8, work.addr() + 32);
  }
  { // POI 的位置用错了版本的偏移：不像
    v::Reader<FakeVillageMem> r(mem);
    v::readVillage(r, village.addr(), poiOff == 0x80 ? 0x98 : 0x80);
    CHECK(r.failed());
  }
  { // 钟已经没了（共享计数 -1）：跳过，不算错
    ctrlBell.put64(8, std::uint64_t(-1));
    v::Reader<FakeVillageMem> r(mem);
    const auto d = v::readVillage(r, village.addr(), poiOff);
    CHECK(!r.failed() && d.pois.size() == 2 && d.villagers[0].poi[1] == -1);
    ctrlBell.put64(8, 0);
  }
  { // 钟放在类型 2 的格子里不对：数据不像
    bell.put32(poiOff + 0x2c, 2);
    v::Reader<FakeVillageMem> r(mem);
    v::readVillage(r, village.addr(), poiOff);
    CHECK(r.checkFail);
    bell.put32(poiOff + 0x2c, 1);
  }
  { // 记的个数比链表长：不像
    village.put64(0x78, 2);
    v::Reader<FakeVillageMem> r(mem);
    v::readVillage(r, village.addr(), poiOff);
    CHECK(r.checkFail);
    village.put64(0x78, 1);
  }
  { // 链表绕回自己：不像
    poiNode.put64(0, poiNode.addr());
    v::Reader<FakeVillageMem> r(mem);
    v::readVillage(r, village.addr(), poiOff);
    CHECK(r.checkFail);
    poiNode.put64(0, 0);
  }
  { // vector 结尾在开头前面：不像
    village.put64(0x20, vec.addr() - 16);
    v::Reader<FakeVillageMem> r(mem);
    v::readVillage(r, village.addr(), poiOff);
    CHECK(r.checkFail);
    village.put64(0x20, vec.addr() + 16);
  }
  { // 指到读不了的地方：读不到，不是不像
    poiNode.put64(0x18, 0x100000);
    v::Reader<FakeVillageMem> r(mem);
    v::readVillage(r, village.addr(), poiOff);
    CHECK(r.readFail && !r.checkFail);
    poiNode.put64(0x18, bed.addr());
  }
  { // 偏移错了 8 字节（别的版本多了个字段）：读出来不像
    v::Reader<FakeVillageMem> r(mem);
    v::readVillage(r, village.addr() + 8, poiOff);
    CHECK(r.failed());
  }
  { // 恢复后又能读
    v::Reader<FakeVillageMem> r(mem);
    const auto d = v::readVillage(r, village.addr(), poiOff);
    CHECK(!r.failed() && d.pois.size() == 3);
  }
}

static void testComparatorCode() {
  using lamium::game::comparatorSignalOffset;
  // ComparatorBlockActor::load 的真实机器码
  const std::vector<std::uint32_t> v130 = {
      0xD10143FF, 0xA9027BFD, 0xF9001BF5, 0xA9044FF4, 0x910083FD, 0xD53BD055, 0xAA0203F4, 0xAA0003F3, 0xF94016A8, 0xF81F83A8,
      0x97FF3C11, 0xF0F93608, 0x911A5108, 0x52800189, 0x91002280, 0x910023E1, 0xA900A7E8, 0x97055E77, 0x91004288, 0xEB00011F,
      0x540000C0, 0xB9406008, 0x71000D1F, 0x54000061, 0xB9404008, 0x14000002, 0x2A1F03E8, 0xB9008A68, 0xF94016A8, 0xF85F83A9,
      0xEB09011F, 0x540000C1, 0xA9444FF4, 0xF9401BF5, 0xA9427BFD, 0x910143FF, 0xD65F03C0};
  const std::vector<std::uint32_t> v66 = {0xA9BE7BFD, 0xA9014FF4, 0x910003FD, 0xAA0203F3, 0xAA0003F4, 0x97FC7957, 0x90F8BD01, 0x910A7821,
                                          0xAA1303E0, 0x52800182, 0x94315E74, 0xB900E280, 0xA9414FF4, 0xA8C27BFD, 0xD65F03C0};
  auto v71 = v66;
  v71[11] = 0xB900E680;
  CHECK(comparatorSignalOffset(v130) == 0x88u);
  CHECK(comparatorSignalOffset(v66) == 0xe0u);
  CHECK(comparatorSignalOffset(v71) == 0xe4u);
  auto two = v66; // 往自己里写了两处：认不出是哪个
  two[9] = 0xB900EA80;
  CHECK(!comparatorSignalOffset(two));
  auto none = v66; // 没有往自己里写
  none[11] = 0xD503201F;
  CHECK(!comparatorSignalOffset(none));
  CHECK(!comparatorSignalOffset(std::span(v66).first(12))); // 没到结尾
  auto low = v66; // 偏移小得像是基类的头
  low[11] = 0xB9000A80;
  CHECK(!comparatorSignalOffset(low));
  CHECK(!comparatorSignalOffset({}));
}

int testVersions(); // tests/VersionsTest.cpp: failures
int testTurning(int part, int parts); // tests/TurnTest.cpp: failures
int testBlockStates(); // tests/StatesTest.cpp: failures
int testPieces(); // tests/PiecesTest.cpp: failures
int testKinds();  // tests/KindsTest.cpp: failures
int testPlaceRules(); // tests/PlaceRulesTest.cpp: failures
int testChests(); // tests/ChestsTest.cpp: failures
int testSections(); // tests/SectionsTest.cpp: failures
int testEntityBoxes(); // tests/EntityBoxesTest.cpp: failures
int testDataDiff(); // tests/DataDiffTest.cpp: failures
int testBlockData(); // tests/BlockDataTest.cpp: failures
int testOldJava();   // tests/OldJavaTest.cpp: failures
int testShapesTurning(int part, int parts);
int testGameObjects(); // tests/GameObjectsTest.cpp: failures
int testItems(); // tests/ItemsTest.cpp: failures
int testDamagedFiles(const std::string &dir, int part, int runs); // tests/DamagedTest.cpp: failures, 6 parts
int testBlockUpgrade(const std::string &dir); // tests/UpgradeTest.cpp: failures

static void testLibFile() {
  using namespace lamium::game;
  // /proc/self/maps 的行
  auto e = parseMapsLine("7a1b200000-7a1b9e5000 r--p 00000000 fd:2e 131095                     /data/app/x/lib/arm64/libminecraftpe.so\n");
  CHECK(e && e->start == 0x7a1b200000 && e->end == 0x7a1b9e5000 && e->offset == 0 &&
        e->path == "/data/app/x/lib/arm64/libminecraftpe.so");
  e = parseMapsLine("7a1b9e5000-7a1c000000 r-xp 07e1c000 fd:2e 131095  /data/app/x/base.apk (deleted)");
  CHECK(e && e->offset == 0x7e1c000 && e->path == "/data/app/x/base.apk (deleted)");
  e = parseMapsLine("7ffd1000-7ffd2000 rw-p 00000000 00:00 0");
  CHECK(e && e->path.empty());
  CHECK(!parseMapsLine("garbage"));
  CHECK(!parseMapsLine("1000-2000 r-xp zz 00:00 0"));

  // 真的找一个这个进程加载的库，复制出来，和原文件逐字节比
  std::string why;
  const auto lib = findLoadedLib("libc.so.6", why);
  if (!lib) {
    std::printf("  (libc.so.6 not loaded here: %s; copy not tested)\n", why.c_str());
    return;
  }
  namespace fs = std::filesystem;
  std::error_code ec;
  CHECK(lib->offset == 0 && lib->path == lib->openPath && lib->size == fs::file_size(lib->path, ec));
  CHECK(lib->buildId.empty() || lib->buildId.size() >= 16);
  const auto to = fs::temp_directory_path() / "lamium-libfile-test" / "copy.so";
  CHECK(copyLoadedLib(*lib, to, why));
  CHECK(!fs::exists(fs::path(to.string() + ".part"), ec));
  std::ifstream a(lib->path, std::ios::binary), b(to, std::ios::binary);
  const std::string da((std::istreambuf_iterator<char>(a)), {}), db((std::istreambuf_iterator<char>(b)), {});
  CHECK(!da.empty() && da == db);
  // 同一个文件放在一个更大的文件中间（像直接从 APK 加载）：按 offset 读出来的大小一样
  {
    std::ofstream big(to.parent_path() / "big.bin", std::ios::binary);
    big << std::string(4096, 'x') << da << std::string(1000, 'y');
  }
  std::ifstream big(to.parent_path() / "big.bin", std::ios::binary);
  const auto sz = elfSize(big, 4096);
  CHECK(sz && *sz == da.size());
  CHECK(!elfSize(big, 4095));
  fs::remove_all(to.parent_path(), ec);
}

/** Every test, by name. dir: tests/data. */
static std::vector<std::pair<const char *, std::function<void()>>> allTests(const char *dir) {
  std::vector<std::pair<const char *, std::function<void()>>> out;
#define TEST(...) out.emplace_back(#__VA_ARGS__, [=] { __VA_ARGS__; })
  for (int part = 0; part < 4; part++) { // the slowest first
    TEST(gFailures += testTurning(part, 4));
    TEST(gFailures += testShapesTurning(part, 4));
  }
  if (dir) {
    TEST(testSampleFile(dir));
    TEST(testZip(dir));
    TEST(testJavaFiles(dir));
    TEST(testSgpk(dir));
    TEST(testBlockEntities(dir));
    TEST(testBlockEntityData(dir));
    for (int part = 0; part < 6; part++) TEST(gFailures += testDamagedFiles(dir, part, 400));
    TEST(gFailures += testBlockUpgrade(dir));
  }
  TEST(testWriteStructure());
  TEST(testOwnPlayer());
  TEST(testVillage());
  TEST(testVillageRead(0x80));
  TEST(testVillageRead(0x98)); // 1.26.71
  TEST(testComparatorCode());
  TEST(testLibFile());
  TEST(gFailures += testVersions());
  TEST(gFailures += testBlockStates());
  TEST(gFailures += testPieces());
  TEST(gFailures += testKinds());
  TEST(gFailures += testPlaceRules());
  TEST(gFailures += testChests());
  TEST(gFailures += testSections());
  TEST(gFailures += testEntityBoxes());
  TEST(gFailures += testDataDiff());
  TEST(gFailures += testBlockData());
  TEST(gFailures += testOldJava());
  TEST(gFailures += testGameObjects());
  TEST(gFailures += testItems());
  TEST(testWriteSgpk());
  TEST(testMips());
  TEST(testPanel());
  TEST(testFloaters());
  TEST(testCanvas({}));
  TEST(testGhostMesh());
  TEST(testCameraScan());
  TEST(testJavaBlocks());
  TEST(testUpgradeBedrock());
  TEST(testJavaEntities());
  TEST(testPointTransform());
#ifdef LAMIUM_TEST_JSON
  TEST(testEntityGeometry());
  TEST(gFailures += testSettingsEntities());
  TEST(gFailures += testSettingsWorlds());
  TEST(gFailures += testBadJson());
#else
  std::printf("(entity models not tested: no nlohmann/json)\n");
#endif
  TEST(testMaterials());
  TEST(testPreviewModel());
  TEST(testBlockForItem());
  TEST(testPaletteIndex());
  TEST(testHeldItem());
  TEST(testShapes());
  TEST(testNames());
  TEST(testMenuLimits());
  TEST(testBrArchive());
  TEST(testVerify());
  TEST(testMemory());
  TEST(testItemNbt());
  TEST(testRay());
  TEST(testParse());
  TEST(testTransforms());
  TEST(testKeepNearest());
  TEST(testFarProjection());
  TEST(testWorldHeight());
  TEST(testStates());
  TEST(testProjection());
  TEST(testHelpers());
  TEST(testFigures());
  TEST(testSoul());
  TEST(testBot());
  TEST(testEasyPlace());
  TEST(testPistonArm());
  TEST(testLeans());
#undef TEST
  return out;
}

/** Runs the tests in several processes at once, each taking the next one not started yet. */
int main(int argc, char **argv) {
  const auto tests = allTests(argc > 1 ? argv[1] : nullptr);
  auto *next = static_cast<std::atomic<std::size_t> *>(
      mmap(nullptr, sizeof(std::atomic<std::size_t>), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0));
  if (next == MAP_FAILED) return std::printf("mmap failed\n"), 1;
  new (next) std::atomic<std::size_t>(0);
  std::fflush(nullptr);
  const unsigned workers = std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
  std::vector<pid_t> children;
  for (unsigned w = 0; w < workers; w++) {
    const pid_t child = fork();
    if (child < 0) return std::printf("fork failed\n"), 1;
    if (child == 0) {
      for (std::size_t i; (i = next->fetch_add(1)) < tests.size();) {
        const auto t0 = std::chrono::steady_clock::now();
        tests[i].second();
        const std::chrono::duration<double> took = std::chrono::steady_clock::now() - t0;
        if (took.count() > 5) std::printf("  %s: %.0f s\n", tests[i].first, took.count());
      }
      if (gFailures) std::printf("%d check(s) failed\n", gFailures);
      std::fflush(nullptr);
      std::exit(gFailures ? 1 : 0); // not _exit: leaks are looked for at the end
    }
    children.push_back(child);
  }
  bool ok = true;
  for (const pid_t child : children) {
    int status = 0;
    ok &= waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
  }
  std::printf(ok ? "all tests passed\n" : "some tests failed\n");
  return ok ? 0 : 1;
}
