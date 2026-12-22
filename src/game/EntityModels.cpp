#include "game/EntityModels.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <unordered_map>

#include <nlohmann/json.hpp>

#include "game/Textures.h"

namespace lamium::game {

namespace {

using json = nlohmann::json;

struct Def {
  std::string texture, geometry;
  float scale = 1;
};

std::mutex gLoadMutex; // the reading (worker thread)
bool gIndexed = false;
std::chrono::steady_clock::time_point gIndexedAt;
std::unordered_map<std::string, Def> gDefs;
render::GeometryLibrary gGeo;

std::mutex gMutex; // the results
std::unordered_map<std::string, std::shared_ptr<const EntityModel>> gModels; // null: none
std::atomic_int gGen{0};
std::string gStatus = "实体模型：还没读";

/** "default", else the first: a map of names to strings ("textures": {"default": "textures/entity/cow/cow"}). */
std::string pick(const json &d, const char *key) {
  const auto it = d.find(key);
  if (it == d.end() || !it->is_object() || it->empty()) return {};
  if (const auto def = it->find("default"); def != it->end() && def->is_string()) return def->get<std::string>();
  for (const auto &v : *it)
    if (v.is_string()) return v.get<std::string>();
  return {};
}

void readDefinition(const json &j) {
  const auto ce = j.find("minecraft:client_entity");
  if (ce == j.end() || !ce->is_object()) return;
  const auto d = ce->find("description");
  if (d == ce->end() || !d->is_object()) return;
  const auto id = d->value("identifier", std::string());
  if (id.empty()) return;
  Def def;
  def.texture = pick(*d, "textures");
  def.geometry = pick(*d, "geometry");
  if (const auto sc = d->find("scripts"); sc != d->end() && sc->is_object())
    if (const auto scale = sc->find("scale"); scale != sc->end()) {
      if (scale->is_number()) def.scale = scale->get<float>();
      else if (scale->is_string()) { // a plain number; expressions ("query.is_baby ? …") are left at 1
        const auto text = scale->get<std::string>();
        char *end = nullptr;
        const float v = std::strtof(text.c_str(), &end);
        if (end != text.c_str() && *end == 0 && v > 0.05f && v < 20) def.scale = v;
      }
    }
  if (def.geometry.empty() || def.texture.empty()) return;
  gDefs[id] = std::move(def); // later packs (version overlays) win
}

void indexPacks() {
  gDefs.clear();
  gGeo = render::GeometryLibrary();
  const auto files = packFiles([](const std::string &) { return true; });
  for (const auto &f : files) {
    std::string_view text(reinterpret_cast<const char *>(f.data.data()), f.data.size());
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    if (text.find("minecraft:client_entity") != std::string_view::npos) {
      const auto j = json::parse(text.begin(), text.end(), nullptr, false, true);
      if (!j.is_discarded() && j.is_object()) try {
          readDefinition(j);
        } catch (const json::exception &) { // a text where a number belongs, say: that one is left out
        }
    } else {
      gGeo.add(text);
    }
  }
  std::lock_guard lock(gMutex);
  gStatus = "实体模型：" + std::to_string(files.size()) + " 个文件，" + std::to_string(gDefs.size()) + " 种实体，" +
            std::to_string(gGeo.size()) + " 个模型";
}

std::shared_ptr<const EntityModel> build(const std::string &id) {
  const auto def = gDefs.find(id);
  if (def == gDefs.end()) return nullptr;
  const auto *geo = gGeo.find(def->second.geometry);
  if (!geo) return nullptr;
  auto model = std::make_shared<EntityModel>();
  model->quads = render::modelQuads(*geo);
  if (model->quads.empty()) return nullptr;
  auto image = packImage(def->second.texture);
  if (!image || image->width <= 0 || image->height <= 0) return nullptr;
  model->texture = std::move(*image);
  model->scale = def->second.scale;
  return model;
}

} // namespace

void loadEntityModels(const std::vector<std::string> &ids) {
  {
    std::lock_guard lock(gMutex);
    bool missing = false;
    for (const auto &id : ids) missing = missing || !gModels.count(id);
    if (!missing) return;
  }
  std::lock_guard load(gLoadMutex);
  const auto now = std::chrono::steady_clock::now();
  // Nothing found: look again now and then (the game may not have opened its files yet).
  if (!gIndexed || (gDefs.empty() && now - gIndexedAt > std::chrono::seconds(20))) {
    indexPacks();
    gIndexed = true;
    gIndexedAt = now;
  }
  if (gDefs.empty()) return; // nothing to go by yet: these ids are asked for again
  int added = 0;
  for (const auto &id : ids) {
    {
      std::lock_guard lock(gMutex);
      if (gModels.count(id)) continue;
    }
    auto model = build(id);
    std::lock_guard lock(gMutex);
    if (model) added++;
    gModels[id] = std::move(model);
  }
  if (added) gGen++;
}

bool entityModelsPending(const std::vector<std::string> &ids) {
  std::lock_guard lock(gMutex);
  for (const auto &id : ids)
    if (!gModels.count(id)) return true;
  return false;
}

std::shared_ptr<const EntityModel> entityModel(const std::string &id) {
  std::lock_guard lock(gMutex);
  const auto it = gModels.find(id);
  return it == gModels.end() ? nullptr : it->second;
}

int entityModelsGen() { return gGen.load(); }

std::string entityModelsStatus() {
  std::lock_guard lock(gMutex);
  int drawn = 0;
  for (const auto &[id, m] : gModels) drawn += m != nullptr;
  return gStatus + "；能画 " + std::to_string(drawn) + "/" + std::to_string(gModels.size()) + " 种";
}

} // namespace lamium::game
