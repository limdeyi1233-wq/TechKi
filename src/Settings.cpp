#include "Settings.h"

#include <algorithm>
#include <cmath>

#include "JsonFile.h"

namespace lamium {

using jsonfile::coordinate;
using jsonfile::get;
using nlohmann::json;

namespace {

constexpr std::size_t kMaxKept = 200;       // extras of all worlds; worlds
constexpr std::size_t kMaxEntityLists = 40; // placements whose entities are remembered

schematic::Placement readPlacement(const json &q) {
  schematic::Placement p;
  p.file = get(q, "file", std::string());
  p.world = get(q, "world", std::string());
  p.dimension = std::clamp(get(q, "dimension", -1), -1, 2); // before 0.91 always the same word: not known
  p.origin.x = coordinate(q, "x", 0);
  p.origin.y = coordinate(q, "y", 64);
  p.origin.z = coordinate(q, "z", 0);
  p.transform.rot = get(q, "rot", 0) & 3;
  p.transform.mirrorX = get(q, "mirrorX", false);
  p.transform.mirrorZ = get(q, "mirrorZ", false);
  p.visible = get(q, "visible", true);
  p.layerMode = static_cast<schematic::LayerMode>(std::clamp(get(q, "layerMode", 0), 0, 2));
  p.layer = std::max(0, get(q, "layer", 0));
  return p;
}

json writePlacement(const schematic::Placement &p) {
  return {{"file", p.file},
          {"world", p.world},
          {"dimension", p.dimension},
          {"x", p.origin.x},
          {"y", p.origin.y},
          {"z", p.origin.z},
          {"rot", p.transform.rot},
          {"mirrorX", p.transform.mirrorX},
          {"mirrorZ", p.transform.mirrorZ},
          {"visible", p.visible},
          {"layerMode", static_cast<int>(p.layerMode)},
          {"layer", p.layer}};
}

std::vector<int> readIndices(const json &o) {
  std::vector<int> out;
  if (auto d = o.find("done"); d != o.end() && d->is_array())
    for (const auto &v : *d)
      if (v.is_number_integer() && v.get<int>() >= 0 && out.size() < 4096) out.push_back(v.get<int>());
  return out;
}

} // namespace

void Settings::putDown(const std::string &world, const std::string &name, int dimension) {
  auto &p = placement;
  if (p.world != world) {
    if (!p.world.empty()) worlds[p.world].placement = p;
    p.world = world;
  }
  if (!world.empty()) worlds[world] = {name, std::nullopt};
  p.dimension = dimension;
}

bool Settings::comeInto(const std::string &world) {
  auto &p = placement;
  if (world.empty() || p.world.empty() || p.world == world) return false;
  const auto it = worlds.find(world);
  if (it == worlds.end() || !it->second.placement) return false;
  auto back = std::move(*it->second.placement);
  it->second.placement.reset();
  worlds[p.world].placement = std::move(p);
  p = std::move(back);
  return true;
}

bool Settings::trackEntities(const std::string &key, const std::vector<std::size_t> &fresh) {
  bool changed = false;
  for (const auto i : fresh)
    if (placedEntities.size() < 4096 &&
        std::find(placedEntities.begin(), placedEntities.end(), int(i)) == placedEntities.end()) {
      placedEntities.push_back(int(i));
      changed = true;
    }
  if (key == placedEntitiesFor) return changed;
  changed = changed || !placedEntities.empty();
  if (!placedEntities.empty()) placedElsewhere.emplace_back(std::move(placedEntitiesFor), std::move(placedEntities));
  if (placedElsewhere.size() > kMaxEntityLists) placedElsewhere.erase(placedElsewhere.begin());
  placedEntitiesFor = key;
  placedEntities.clear();
  const auto it = std::find_if(placedElsewhere.begin(), placedElsewhere.end(), [&](const auto &l) { return l.first == key; });
  if (it != placedElsewhere.end()) {
    placedEntities = std::move(it->second);
    placedElsewhere.erase(it);
    changed = true;
  }
  return changed;
}

Settings loadSettings(const std::filesystem::path &file) {
  Settings s;
  const auto read = jsonfile::read(file);
  if (!read) return s;
  const json &j = *read;
  if (auto it = j.find("placement"); it != j.end() && it->is_object()) s.placement = readPlacement(*it);
  if (auto it = j.find("worlds"); it != j.end() && it->is_object())
    for (const auto &[id, w] : it->items()) {
      if (id.empty() || !w.is_object() || s.worlds.size() >= kMaxKept) continue;
      auto &to = s.worlds[id];
      to.name = get(w, "name", std::string());
      if (auto q = w.find("placement"); q != w.end() && q->is_object() && id != s.placement.world) {
        to.placement = readPlacement(*q);
        to.placement->world = id;
      }
    }
  if (auto it = j.find("extras"); it != j.end() && it->is_array())
    for (const auto &q : *it) {
      if (!q.is_object() || s.extras.size() >= kMaxKept) continue;
      if (auto e = readPlacement(q); !e.file.empty()) s.extras.push_back(std::move(e));
    }
  s.extrasShown = get(j, "extrasShown", s.extrasShown);
  if (auto it = j.find("placedEntities"); it != j.end() && it->is_object()) {
    s.placedEntitiesFor = get(*it, "for", std::string());
    s.placedEntities = readIndices(*it);
  }
  if (auto it = j.find("placedElsewhere"); it != j.end() && it->is_array())
    for (const auto &q : *it) {
      if (!q.is_object() || s.placedElsewhere.size() >= kMaxEntityLists) continue;
      auto key = get(q, "for", std::string());
      if (auto done = readIndices(q); !done.empty()) s.placedElsewhere.emplace_back(std::move(key), std::move(done));
    }
  const auto readReplaced = [&](const std::string &file, const json &pairs) {
    if (file.empty() || !pairs.is_array() || s.replaced.size() >= 500) return;
    Settings::Replaced list;
    for (const auto &v : pairs)
      if (v.is_array() && v.size() == 2 && v[0].is_string() && v[1].is_string() && list.size() < 512)
        list.emplace_back(v[0].get<std::string>(), v[1].get<std::string>());
    if (!list.empty()) s.replaced[file] = std::move(list);
  };
  if (auto it = j.find("replace"); it != j.end() && it->is_object()) // before 0.91: the last file's only
    if (auto d = it->find("pairs"); d != it->end()) readReplaced(get(*it, "for", std::string()), *d);
  if (auto it = j.find("replaced"); it != j.end() && it->is_object())
    for (const auto &[file, pairs] : it->items()) readReplaced(file, pairs);
  s.preview = get(j, "preview", s.preview);
  s.maxBoxes = std::clamp(get(j, "maxBoxes", s.maxBoxes), 10, 2000);
  s.radius = std::clamp(get(j, "radius", s.radius), 2, 64);
  s.showAll = get(j, "showAll", s.showAll);
  s.fovY = std::clamp(get(j, "fovY", s.fovY), 30.0f, 170.0f);
  s.fovSource = std::clamp(get(j, "fovSource", s.fovSource), 0, 7);
  s.lineWidth = std::clamp(get(j, "lineWidth", s.lineWidth), 1.0f, 8.0f);
  s.fovHorizontal = get(j, "fovHorizontal", s.fovHorizontal);
  s.flipForward = get(j, "flipForward", s.flipForward);
  s.alignTest = get(j, "footBox", s.alignTest); // (was "alignTest", on by default: now off for everyone)
  s.debugText = get(j, "debugInfo", s.debugText); // (was "debugText", on by default: now off for everyone)
  s.showPanel = get(j, "showPanel", s.showPanel);
  s.materials = get(j, "materials", s.materials);
  s.signText = get(j, "signText", s.signText);
  s.entities = get(j, "entities", s.entities);
  s.showExtra = get(j, "showExtra", s.showExtra);
  s.errorAlert = get(j, "errorAlert", s.errorAlert);
  s.errorList = get(j, "errorList", s.errorList);
  s.errorListExtra = get(j, "errorListExtra", s.errorListExtra);
  s.hotReload = get(j, "hotReload", s.hotReload);
  s.ownUi = get(j, "ownUi", s.ownUi);
  s.moduleOn = get(j, "moduleOn", s.moduleOn);
  s.showSwitch = get(j, "showSwitch", s.showSwitch);
  s.showSweep = get(j, "showSweep", s.showSweep);
  s.showMat = get(j, "showMat", s.showMat);
  s.switchOn = get(j, "switchOn", s.switchOn);
  s.sweepOn = get(j, "sweepOn", s.sweepOn);
  s.matOn = get(j, "matOn", s.matOn);
  s.screenButtons = get(j, "screenButtons", s.screenButtons);
  s.hideInMenus = get(j, "hideInMenus", s.hideInMenus);
  s.menuAll = get(j, "menuAll", s.menuAll);
  s.menuHints = get(j, "menuHints", s.menuHints);
  for (auto [key, v] : {std::pair{"panelScale", &s.panelScale}, {"ballScale", &s.ballScale}}) {
    const float f = get(j, key, *v);
    if (std::isfinite(f)) *v = std::clamp(f, 0.5f, 2.0f);
  }
  for (auto [key, v] : {std::pair{"ballX", &s.ballX}, {"ballY", &s.ballY}, {"switchX", &s.switchX},
                        {"switchY", &s.switchY}, {"sweepX", &s.sweepX}, {"sweepY", &s.sweepY}, {"matX", &s.matX},
                        {"matY", &s.matY}}) {
    const float f = get(j, key, *v);
    if (std::isfinite(f)) *v = std::clamp(f, 0.0f, 1.0f);
  }
  s.waypoints = get(j, "waypoints", s.waypoints);
  s.deathPoints = get(j, "deathPoints", s.deathPoints);
  s.deathTemporary = get(j, "deathTemporary", s.deathTemporary);
  s.chineseNames = get(j, "chineseNames", s.chineseNames);
  s.nightVision = get(j, "nightVision", s.nightVision);
  s.nightStrength = std::clamp(get(j, "nightStrength", s.nightStrength), 0, 100);
  s.restock = get(j, "restock", s.restock);
  s.toolSwitch = get(j, "toolSwitch", s.toolSwitch);
  s.toolGuard = get(j, "toolGuard", s.toolGuard);
  s.noBreakCooldown = get(j, "noBreakCooldown", s.noBreakCooldown);
  s.toolGuardLeft = std::clamp(get(j, "toolGuardLeft", s.toolGuardLeft), 1, 50);
  s.autoElytra = get(j, "autoElytraDefault", s.autoElytra);
  s.autoElytraDurability = std::clamp(get(j, "autoElytraDurability", s.autoElytraDurability), 0, 1000);
  s.containerPreview = get(j, "containerPreview", s.containerPreview);
  s.soul = get(j, "soul", s.soul);
  s.soulSpeed = std::clamp(get(j, "soulSpeed", s.soulSpeed), 1.0f, 100.0f);
  s.soulMaxDistance = std::clamp(get(j, "soulMaxDistance", s.soulMaxDistance), 8, 256);
  s.soulRestoreLook = get(j, "soulRestoreLook", s.soulRestoreLook);
  s.soulFlyBack = get(j, "soulFlyBack", s.soulFlyBack);
  s.soulSeeBody = get(j, "soulSeeBody", s.soulSeeBody);
  s.soulHideHand = get(j, "soulHideHand", s.soulHideHand);
  s.soulHideHud = get(j, "soulHideHud", s.soulHideHud);
  s.soulLeaveOnHit = get(j, "soulLeaveOnHit", s.soulLeaveOnHit);
  s.shulkerTip = get(j, "shulkerTip", s.shulkerTip);
  s.shulkerGrid = get(j, "shulkerGrid", s.shulkerGrid);
  s.infoHud = get(j, "infoHud", s.infoHud);
  s.hudCorner = std::clamp(get(j, "hudCorner", s.hudCorner), 0, 2);
  s.hudSize = std::clamp(get(j, "hudSize", s.hudSize), 12, 36);
  s.hudCoords = get(j, "hudCoords", s.hudCoords);
  s.hudScaled = get(j, "hudScaled", s.hudScaled);
  s.hudChunk = get(j, "hudChunk", s.hudChunk);
  s.hudFacing = get(j, "hudFacing", s.hudFacing);
  s.hudSpeed = get(j, "hudSpeed", s.hudSpeed);
  s.hudTarget = get(j, "hudTarget", s.hudTarget);
  s.hudLight = get(j, "hudLight", s.hudLight);
  s.hudFps = get(j, "hudFps", s.hudFps);
  s.hudTps = get(j, "hudTps", s.hudTps);
  s.hudClock = get(j, "hudClock", s.hudClock);
  s.redstonePower = get(j, "redstonePower", s.redstonePower);
  s.chunkBorders = get(j, "chunkBorders", s.chunkBorders);
  s.entityBoxes = get(j, "entityBoxes", s.entityBoxes);
  s.entityBoxRange = std::clamp(get(j, "entityBoxRange", s.entityBoxRange), 8, 64);
  s.entityBoxThrough = get(j, "entityBoxThrough", s.entityBoxThrough);
  s.villages = get(j, "villages", s.villages);
  s.villageLinks = get(j, "villageLinks", s.villageLinks);
  s.villageGolem = get(j, "villageGolem", s.villageGolem);
  s.redstoneRadius = std::clamp(get(j, "redstoneRadius", s.redstoneRadius), 4, 24);
  s.redstoneHideZero = get(j, "redstoneHideZero", s.redstoneHideZero);
  s.shapes = get(j, "shapes", s.shapes);
  s.autoSprint = get(j, "autoSprint", s.autoSprint);
  s.edgeGuard = get(j, "edgeGuard", s.edgeGuard);
  s.edgeMargin = std::clamp(get(j, "edgeMargin", s.edgeMargin), 5, 60);
  s.attackTicks = std::clamp(get(j, "attackTicks", s.attackTicks), 1, 40);
  s.useTicks = std::clamp(get(j, "useTicks", s.useTicks), 1, 40);
  s.locked = get(j, "locked", s.locked);
  s.ghostStyle = std::clamp(get(j, "ghostStyle", s.ghostStyle), 0, 1);
  s.ghostDetail = std::clamp(get(j, "ghostDetail", s.ghostDetail), 0, 16);
  s.ghostAlpha = std::clamp(get(j, "ghostAlpha", s.ghostAlpha), 0.1f, 1.0f);
  s.ghostBlue = get(j, "ghostBlue", s.ghostBlue);
  s.gl3d = get(j, "gl3d", s.gl3d);
  s.gl3dSmooth = get(j, "gl3dSmooth", s.gl3dSmooth);
  s.gl3dLag = std::clamp(get(j, "gl3dLag", s.gl3dLag), 0, 4);
  s.showTarget = get(j, "showTarget", s.showTarget);
  s.autoSelect = get(j, "autoSelect", s.autoSelect);
  s.easyPlace = get(j, "easyPlace", s.easyPlace);
  s.easyProtect = get(j, "easyProtect", s.easyProtect);
  s.easyFix = get(j, "easyFix", s.easyFix);
  s.easyAir = get(j, "easyAir", s.easyAir);
  s.easyPick = get(j, "easyPick", s.easyPick);
  s.easyNear = get(j, "easyNear", s.easyNear);
  s.easyLook = get(j, "easyLook", s.easyLook);
  s.easyAuto = get(j, "easyAuto", s.easyAuto);
  s.easyAttachLast = get(j, "easyAttachLast", s.easyAttachLast);
  s.placeRestrict = std::clamp(get(j, "placeRestrict", s.placeRestrict), 0, 4);
  s.selX1 = coordinate(j, "selX1", s.selX1);
  s.selY1 = coordinate(j, "selY1", s.selY1);
  s.selZ1 = coordinate(j, "selZ1", s.selZ1);
  s.selX2 = coordinate(j, "selX2", s.selX2);
  s.selY2 = coordinate(j, "selY2", s.selY2);
  s.selZ2 = coordinate(j, "selZ2", s.selZ2);
  s.selWorld = get(j, "selWorld", s.selWorld);
  s.selDimension = get(j, "selDimension", s.selDimension);
  s.selShow = get(j, "selShow", s.selShow);
  s.saveName = get(j, "saveName", s.saveName);
  s.saveFormat = std::clamp(get(j, "saveFormat", s.saveFormat), 0, 1);
  s.hopperCounter = get(j, "hopperCounter", s.hopperCounter);
  s.noInteract = get(j, "noInteract", s.noInteract);
  s.quietObservers = get(j, "quietObservers", s.quietObservers);
  s.easyRate = std::clamp(get(j, "easyRate", s.easyRate), 5, 40);
  s.printer = get(j, "printer", s.printer);
  s.printerSpeed = std::clamp(get(j, "printerSpeed", s.printerSpeed), 1, 60);
  s.printerHand = get(j, "printerHand", s.printerHand);
  s.reach = std::clamp(get(j, "reach", s.reach), 2.0f, 8.0f);
  s.pasteAir = get(j, "pasteAir", s.pasteAir);
  return s;
}

bool saveSettings(const std::filesystem::path &file, const Settings &s) {
  json extrasJson = json::array();
  for (const auto &e : s.extras) extrasJson.push_back(writePlacement(e));
  json worldsJson = json::object();
  for (const auto &[id, w] : s.worlds) { // those nothing is in any more are left out
    const bool used = w.placement || s.placement.world == id ||
                      std::any_of(s.extras.begin(), s.extras.end(), [&](const auto &e) { return e.world == id; });
    if (id.empty() || !used) continue;
    json o = {{"name", w.name}};
    if (w.placement) o["placement"] = writePlacement(*w.placement);
    worldsJson[id] = std::move(o);
  }
  json listsJson = json::array();
  for (const auto &[key, done] : s.placedElsewhere) listsJson.push_back({{"for", key}, {"done", done}});
  json replacedJson = json::object();
  for (const auto &[file, pairs] : s.replaced)
    if (!file.empty() && !pairs.empty()) replacedJson[file] = pairs;
  json j = {
      {"placement", writePlacement(s.placement)},
      {"worlds", worldsJson},
      {"placedEntities", {{"for", s.placedEntitiesFor}, {"done", s.placedEntities}}},
      {"placedElsewhere", listsJson},
      {"extras", extrasJson},
      {"extrasShown", s.extrasShown},
      {"replaced", replacedJson},
      {"preview", s.preview},
      {"maxBoxes", s.maxBoxes},
      {"radius", s.radius},
      {"showAll", s.showAll},
      {"fovY", s.fovY},
      {"fovSource", s.fovSource},
      {"lineWidth", s.lineWidth},
      {"fovHorizontal", s.fovHorizontal},
      {"flipForward", s.flipForward},
      {"footBox", s.alignTest},
      {"debugInfo", s.debugText},
      {"showPanel", s.showPanel},
      {"materials", s.materials},
      {"signText", s.signText},
      {"entities", s.entities},
      {"showExtra", s.showExtra},
      {"errorAlert", s.errorAlert},
      {"errorList", s.errorList},
      {"errorListExtra", s.errorListExtra},
      {"hotReload", s.hotReload},
      {"ownUi", s.ownUi},
      {"moduleOn", s.moduleOn},
      {"showSwitch", s.showSwitch},
      {"showSweep", s.showSweep},
      {"showMat", s.showMat},
      {"switchOn", s.switchOn},
      {"sweepOn", s.sweepOn},
      {"matOn", s.matOn},
      {"screenButtons", s.screenButtons},
      {"hideInMenus", s.hideInMenus},
      {"menuAll", s.menuAll},
      {"menuHints", s.menuHints},
      {"panelScale", s.panelScale},
      {"ballScale", s.ballScale},
      {"ballX", s.ballX},
      {"ballY", s.ballY},
      {"switchX", s.switchX},
      {"switchY", s.switchY},
      {"sweepX", s.sweepX},
      {"sweepY", s.sweepY},
      {"matX", s.matX},
      {"matY", s.matY},
      {"waypoints", s.waypoints},
      {"deathPoints", s.deathPoints},
      {"deathTemporary", s.deathTemporary},
      {"chineseNames", s.chineseNames},
      {"nightVision", s.nightVision},
      {"nightStrength", s.nightStrength},
      {"restock", s.restock},
      {"toolSwitch", s.toolSwitch},
      {"toolGuard", s.toolGuard},
      {"noBreakCooldown", s.noBreakCooldown},
      {"toolGuardLeft", s.toolGuardLeft},
      {"autoElytraDefault", s.autoElytra},
      {"autoElytraDurability", s.autoElytraDurability},
      {"containerPreview", s.containerPreview},
      {"soul", s.soul},
      {"soulSpeed", s.soulSpeed},
      {"soulMaxDistance", s.soulMaxDistance},
      {"soulRestoreLook", s.soulRestoreLook},
      {"soulFlyBack", s.soulFlyBack},
      {"soulSeeBody", s.soulSeeBody},
      {"soulHideHand", s.soulHideHand},
      {"soulHideHud", s.soulHideHud},
      {"soulLeaveOnHit", s.soulLeaveOnHit},
      {"shulkerTip", s.shulkerTip},
      {"shulkerGrid", s.shulkerGrid},
      {"infoHud", s.infoHud},
      {"hudCorner", s.hudCorner},
      {"hudSize", s.hudSize},
      {"hudCoords", s.hudCoords},
      {"hudScaled", s.hudScaled},
      {"hudChunk", s.hudChunk},
      {"hudFacing", s.hudFacing},
      {"hudSpeed", s.hudSpeed},
      {"hudTarget", s.hudTarget},
      {"hudLight", s.hudLight},
      {"hudFps", s.hudFps},
      {"hudTps", s.hudTps},
      {"hudClock", s.hudClock},
      {"redstonePower", s.redstonePower},
      {"chunkBorders", s.chunkBorders},
      {"entityBoxes", s.entityBoxes},
      {"entityBoxRange", s.entityBoxRange},
      {"entityBoxThrough", s.entityBoxThrough},
      {"villages", s.villages},
      {"villageLinks", s.villageLinks},
      {"villageGolem", s.villageGolem},
      {"redstoneRadius", s.redstoneRadius},
      {"redstoneHideZero", s.redstoneHideZero},
      {"shapes", s.shapes},
      {"autoSprint", s.autoSprint},
      {"edgeGuard", s.edgeGuard},
      {"edgeMargin", s.edgeMargin},
      {"attackTicks", s.attackTicks},
      {"useTicks", s.useTicks},
      {"locked", s.locked},
      {"ghostStyle", s.ghostStyle},
      {"ghostDetail", s.ghostDetail},
      {"ghostAlpha", s.ghostAlpha},
      {"ghostBlue", s.ghostBlue},
      {"gl3d", s.gl3d},
      {"gl3dSmooth", s.gl3dSmooth},
      {"gl3dLag", s.gl3dLag},
      {"showTarget", s.showTarget},
      {"autoSelect", s.autoSelect},
      {"easyPlace", s.easyPlace},
      {"easyProtect", s.easyProtect},
      {"easyFix", s.easyFix},
      {"easyAir", s.easyAir},
      {"easyPick", s.easyPick},
      {"easyNear", s.easyNear},
      {"easyLook", s.easyLook},
      {"easyAuto", s.easyAuto},
      {"easyAttachLast", s.easyAttachLast},
      {"placeRestrict", s.placeRestrict},
      {"selX1", s.selX1},
      {"selY1", s.selY1},
      {"selZ1", s.selZ1},
      {"selX2", s.selX2},
      {"selY2", s.selY2},
      {"selZ2", s.selZ2},
      {"selWorld", s.selWorld},
      {"selDimension", s.selDimension},
      {"selShow", s.selShow},
      {"saveName", s.saveName},
      {"saveFormat", s.saveFormat},
      {"hopperCounter", s.hopperCounter},
      {"noInteract", s.noInteract},
      {"quietObservers", s.quietObservers},
      {"easyRate", s.easyRate},
      {"printer", s.printer},
      {"printerSpeed", s.printerSpeed},
      {"printerHand", s.printerHand},
      {"reach", s.reach},
      {"pasteAir", s.pasteAir},
  };
  return jsonfile::write(file, j);
}

} // namespace lamium
