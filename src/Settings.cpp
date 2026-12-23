#include "Settings.h"

#include <algorithm>
#include <cmath>

#include "JsonFile.h"

namespace lamium {

using jsonfile::get;
using nlohmann::json;

Settings loadSettings(const std::filesystem::path &file) {
  Settings s;
  const auto read = jsonfile::read(file);
  if (!read) return s;
  const json &j = *read;
  auto &p = s.placement;
  if (auto it = j.find("placement"); it != j.end() && it->is_object()) {
    const json &q = *it;
    p.file = get(q, "file", p.file);
    p.dimension = std::clamp(get(q, "dimension", -1), -1, 2); // before 0.91 always the same word: not known
    p.origin.x = get(q, "x", 0);
    p.origin.y = get(q, "y", 64);
    p.origin.z = get(q, "z", 0);
    p.transform.rot = get(q, "rot", 0) & 3;
    p.transform.mirrorX = get(q, "mirrorX", false);
    p.transform.mirrorZ = get(q, "mirrorZ", false);
    p.visible = get(q, "visible", true);
    p.layerMode = static_cast<schematic::LayerMode>(std::clamp(get(q, "layerMode", 0), 0, 2));
    p.layer = std::max(0, get(q, "layer", 0));
  }
  if (auto it = j.find("extras"); it != j.end() && it->is_array())
    for (const auto &q : *it) {
      if (!q.is_object() || s.extras.size() >= Settings::kMaxExtras) continue;
      schematic::Placement e;
      e.file = get(q, "file", std::string());
      e.dimension = std::clamp(get(q, "dimension", -1), -1, 2);
      e.origin.x = get(q, "x", 0);
      e.origin.y = get(q, "y", 64);
      e.origin.z = get(q, "z", 0);
      e.transform.rot = get(q, "rot", 0) & 3;
      e.transform.mirrorX = get(q, "mirrorX", false);
      e.transform.mirrorZ = get(q, "mirrorZ", false);
      e.visible = get(q, "visible", true);
      if (!e.file.empty()) s.extras.push_back(std::move(e));
    }
  s.extrasShown = get(j, "extrasShown", s.extrasShown);
  if (auto it = j.find("placedEntities"); it != j.end() && it->is_object()) {
    s.placedEntitiesFor = get(*it, "for", std::string());
    if (auto d = it->find("done"); d != it->end() && d->is_array())
      for (const auto &v : *d)
        if (v.is_number_integer() && v.get<int>() >= 0 && s.placedEntities.size() < 4096)
          s.placedEntities.push_back(v.get<int>());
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
  s.alignTest = get(j, "alignTest", s.alignTest);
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
  s.selX1 = get(j, "selX1", s.selX1);
  s.selY1 = get(j, "selY1", s.selY1);
  s.selZ1 = get(j, "selZ1", s.selZ1);
  s.selX2 = get(j, "selX2", s.selX2);
  s.selY2 = get(j, "selY2", s.selY2);
  s.selZ2 = get(j, "selZ2", s.selZ2);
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
  const auto &p = s.placement;
  json extrasJson = json::array();
  for (const auto &e : s.extras)
    extrasJson.push_back({{"file", e.file},
                          {"dimension", e.dimension},
                          {"x", e.origin.x},
                          {"y", e.origin.y},
                          {"z", e.origin.z},
                          {"rot", e.transform.rot},
                          {"mirrorX", e.transform.mirrorX},
                          {"mirrorZ", e.transform.mirrorZ},
                          {"visible", e.visible}});
  json replacedJson = json::object();
  for (const auto &[file, pairs] : s.replaced)
    if (!file.empty() && !pairs.empty()) replacedJson[file] = pairs;
  json j = {
      {"placement",
       {{"file", p.file},
        {"dimension", p.dimension},
        {"x", p.origin.x},
        {"y", p.origin.y},
        {"z", p.origin.z},
        {"rot", p.transform.rot},
        {"mirrorX", p.transform.mirrorX},
        {"mirrorZ", p.transform.mirrorZ},
        {"visible", p.visible},
        {"layerMode", static_cast<int>(p.layerMode)},
        {"layer", p.layer}}},
      {"placedEntities", {{"for", s.placedEntitiesFor}, {"done", s.placedEntities}}},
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
      {"alignTest", s.alignTest},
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
