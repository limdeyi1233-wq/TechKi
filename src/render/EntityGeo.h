// Bedrock entity models (models/entity/*.geo.json): both the old form ({"geometry.cow": {...}}, with
// "geometry.zombie:geometry.humanoid" inheritance) and the 1.12+ form ({"minecraft:geometry": [...]}), turned into
// textured quads in the model's rest pose. Animations are not played.
#pragma once

#include <array>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "render/Projection.h"

namespace lamium::render {

struct GeoFaceUv {
  float u = 0, v = 0, w = 0, h = 0; // pixels; w / h may be negative (flipped)
  bool set = false;
};

struct GeoCube {
  std::array<float, 3> origin{}, size{}, pivot{}, rotation{}; // Bedrock's model space, pixels / degrees
  bool hasPivot = false, hasRotation = false;
  bool hasInflate = false, hasMirror = false;
  float inflate = 0;
  bool mirror = false;
  bool boxUv = true;
  std::array<float, 2> uv{};      // box UV: the corner of its unfolded layout
  std::array<GeoFaceUv, 6> faces; // per face, in GeoFace order
};

enum GeoFace { kNorth, kEast, kSouth, kWest, kUp, kDown };

struct GeoBone {
  std::string name, parent;
  std::array<float, 3> pivot{}, rotation{};
  bool mirror = false, hidden = false;
  float inflate = 0;
  std::vector<GeoCube> cubes;
};

struct Geometry {
  int texWidth = 64, texHeight = 64;
  bool hasTexSize = false;
  std::vector<GeoBone> bones;
};

/** The geometries of the game's packs, by identifier ("geometry.cow"). */
class GeometryLibrary {
public:
  /** Reads one file; a later file replaces geometries of the same name. Returns how many it had. */
  int add(std::string_view json);
  /** A geometry with its parents' bones merged in; nullptr when unknown. */
  const Geometry *find(const std::string &id);
  [[nodiscard]] std::size_t size() const { return mRaw.size(); }

private:
  struct Raw {
    Geometry g;
    std::string parent;
  };
  std::map<std::string, Raw, std::less<>> mRaw;
  std::map<std::string, Geometry, std::less<>> mResolved;
  const Geometry *resolve(const std::string &id, int depth);
};

/**
 * One face of a model. Corners in blocks: feet at 0, +y up, the model's front toward -z (Blockbench's view, so
 * x is the other way round from the file's numbers). Texture coordinates 0..1 over the whole texture.
 */
struct ModelQuad {
  std::array<Vec3, 4> p;
  std::array<std::array<float, 2>, 4> uv;
  Vec3 n;
};

std::vector<ModelQuad> modelQuads(const Geometry &g);

} // namespace lamium::render
