// Models of the structure's entities for the 3D drawing: each entity's geometry and texture, as the game's own
// packs define them (entity/*.entity.json -> models/entity/*.geo.json + textures/entity/...), in the rest pose.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "assets/Image.h"
#include "render/EntityGeo.h"

namespace lamium::game {

struct EntityModel {
  std::vector<render::ModelQuad> quads; // blocks: feet at 0, front toward -z
  assets::Image texture;
  float scale = 1; // the entity file's own scale ("scripts": {"scale": "0.6"})
};

/** Reads the models of these (Bedrock) ids not read yet. Worker thread: the first call reads the packs' files. */
void loadEntityModels(const std::vector<std::string> &ids);

/** Whether loadEntityModels has not looked at some of these ids yet. */
bool entityModelsPending(const std::vector<std::string> &ids);

/** A model loadEntityModels read; null when not read yet or the game has none to draw (dropped items…). */
std::shared_ptr<const EntityModel> entityModel(const std::string &id);

/** Changes whenever models were added (the 3D scene is built again). */
int entityModelsGen();

/** One line for the debug text: how many definitions, models and textures were found. */
std::string entityModelsStatus();

} // namespace lamium::game
