#include "Settings.h"

#include <algorithm>
#include <cmath>
#include <fstream>

#include <nlohmann/json.hpp>

namespace lamium {

using nlohmann::json;

Settings loadSettings(const std::filesystem::path &file) {
  Settings s;
  std::ifstream in(file);
  if (!in) return s;
  json j = json::parse(in, nullptr, false);
  if (j.is_discarded() || !j.is_object()) return s;
  auto &p = s.placement;
  if (auto it = j.find("placement"); it != j.end() && it->is_object()) {
    const json &q = *it;
    p.file = q.value("file", p.file);
    p.dimension = q.value("dimension", p.dimension);
    p.origin.x = q.value("x", 0);
    p.origin.y = q.value("y", 64);
    p.origin.z = q.value("z", 0);
    p.transform.rot = q.value("rot", 0) & 3;
    p.transform.mirrorX = q.value("mirrorX", false);
    p.transform.mirrorZ = q.value("mirrorZ", false);
    p.visible = q.value("visible", true);
    p.layerMode = static_cast<schematic::LayerMode>(std::clamp(q.value("layerMode", 0), 0, 2));
    p.layer = std::max(0, q.value("layer", 0));
  }
  if (auto it = j.find("extras"); it != j.end() && it->is_array())
    for (const auto &q : *it) {
      if (!q.is_object() || s.extras.size() >= Settings::kMaxExtras) continue;
      schematic::Placement e;
      e.file = q.value("file", std::string());
      e.origin.x = q.value("x", 0);
      e.origin.y = q.value("y", 64);
      e.origin.z = q.value("z", 0);
      e.transform.rot = q.value("rot", 0) & 3;
      e.transform.mirrorX = q.value("mirrorX", false);
      e.transform.mirrorZ = q.value("mirrorZ", false);
      e.visible = q.value("visible", true);
      if (!e.file.empty()) s.extras.push_back(std::move(e));
    }
  s.extrasShown = j.value("extrasShown", s.extrasShown);
  if (auto it = j.find("placedEntities"); it != j.end() && it->is_object()) {
    s.placedEntitiesFor = it->value("for", std::string());
    if (auto d = it->find("done"); d != it->end() && d->is_array())
      for (const auto &v : *d)
        if (v.is_number_integer() && v.get<int>() >= 0 && s.placedEntities.size() < 4096)
          s.placedEntities.push_back(v.get<int>());
  }
  if (auto it = j.find("replace"); it != j.end() && it->is_object()) {
    s.replaceFor = it->value("for", std::string());
    if (auto d = it->find("pairs"); d != it->end() && d->is_array())
      for (const auto &v : *d)
        if (v.is_array() && v.size() == 2 && v[0].is_string() && v[1].is_string() && s.replaceBlocks.size() < 512)
          s.replaceBlocks.emplace_back(v[0].get<std::string>(), v[1].get<std::string>());
  }
  s.preview = j.value("preview", s.preview);
  s.maxBoxes = std::clamp(j.value("maxBoxes", s.maxBoxes), 10, 2000);
  s.radius = std::clamp(j.value("radius", s.radius), 2, 64);
  s.showAll = j.value("showAll", s.showAll);
  s.fovY = std::clamp(j.value("fovY", s.fovY), 30.0f, 170.0f);
  s.fovSource = std::clamp(j.value("fovSource", s.fovSource), 0, 7);
  s.lineWidth = std::clamp(j.value("lineWidth", s.lineWidth), 1.0f, 8.0f);
  s.fovHorizontal = j.value("fovHorizontal", s.fovHorizontal);
  s.flipForward = j.value("flipForward", s.flipForward);
  s.alignTest = j.value("alignTest", s.alignTest);
  s.debugText = j.value("debugInfo", s.debugText); // (was "debugText", on by default: now off for everyone)
  s.showPanel = j.value("showPanel", s.showPanel);
  s.materials = j.value("materials", s.materials);
  s.signText = j.value("signText", s.signText);
  s.entities = j.value("entities", s.entities);
  s.showExtra = j.value("showExtra", s.showExtra);
  s.errorAlert = j.value("errorAlert", s.errorAlert);
  s.errorList = j.value("errorList", s.errorList);
  s.errorListExtra = j.value("errorListExtra", s.errorListExtra);
  s.hotReload = j.value("hotReload", s.hotReload);
  s.ownUi = j.value("ownUi", s.ownUi);
  s.moduleOn = j.value("moduleOn", s.moduleOn);
  s.showSwitch = j.value("showSwitch", s.showSwitch);
  s.showSweep = j.value("showSweep", s.showSweep);
  s.showMat = j.value("showMat", s.showMat);
  s.switchOn = j.value("switchOn", s.switchOn);
  s.sweepOn = j.value("sweepOn", s.sweepOn);
  s.matOn = j.value("matOn", s.matOn);
  s.screenButtons = j.value("screenButtons", s.screenButtons);
  s.hideInMenus = j.value("hideInMenus", s.hideInMenus);
  s.menuAll = j.value("menuAll", s.menuAll);
  s.menuHints = j.value("menuHints", s.menuHints);
  for (auto [key, v] : {std::pair{"panelScale", &s.panelScale}, {"ballScale", &s.ballScale}}) {
    const float f = j.value(key, *v);
    if (std::isfinite(f)) *v = std::clamp(f, 0.5f, 2.0f);
  }
  for (auto [key, v] : {std::pair{"ballX", &s.ballX}, {"ballY", &s.ballY}, {"switchX", &s.switchX},
                        {"switchY", &s.switchY}, {"sweepX", &s.sweepX}, {"sweepY", &s.sweepY}, {"matX", &s.matX},
                        {"matY", &s.matY}}) {
    const float f = j.value(key, *v);
    if (std::isfinite(f)) *v = std::clamp(f, 0.0f, 1.0f);
  }
  s.waypoints = j.value("waypoints", s.waypoints);
  s.deathPoints = j.value("deathPoints", s.deathPoints);
  s.deathTemporary = j.value("deathTemporary", s.deathTemporary);
  s.chineseNames = j.value("chineseNames", s.chineseNames);
  s.nightVision = j.value("nightVision", s.nightVision);
  s.nightStrength = std::clamp(j.value("nightStrength", s.nightStrength), 0, 100);
  s.restock = j.value("restock", s.restock);
  s.toolSwitch = j.value("toolSwitch", s.toolSwitch);
  s.toolGuard = j.value("toolGuard", s.toolGuard);
  s.noBreakCooldown = j.value("noBreakCooldown", s.noBreakCooldown);
  s.toolGuardLeft = std::clamp(j.value("toolGuardLeft", s.toolGuardLeft), 1, 50);
  s.autoElytra = j.value("autoElytraDefault", s.autoElytra);
  s.autoElytraDurability = std::clamp(j.value("autoElytraDurability", s.autoElytraDurability), 0, 1000);
  s.containerPreview = j.value("containerPreview", s.containerPreview);
  s.soul = j.value("soul", s.soul);
  s.soulSpeed = std::clamp(j.value("soulSpeed", s.soulSpeed), 1.0f, 100.0f);
  s.soulMaxDistance = std::clamp(j.value("soulMaxDistance", s.soulMaxDistance), 8, 256);
  s.soulRestoreLook = j.value("soulRestoreLook", s.soulRestoreLook);
  s.soulFlyBack = j.value("soulFlyBack", s.soulFlyBack);
  s.soulSeeBody = j.value("soulSeeBody", s.soulSeeBody);
  s.soulHideHand = j.value("soulHideHand", s.soulHideHand);
  s.soulHideHud = j.value("soulHideHud", s.soulHideHud);
  s.soulLeaveOnHit = j.value("soulLeaveOnHit", s.soulLeaveOnHit);
  s.shulkerTip = j.value("shulkerTip", s.shulkerTip);
  s.infoHud = j.value("infoHud", s.infoHud);
  s.hudCorner = std::clamp(j.value("hudCorner", s.hudCorner), 0, 2);
  s.hudSize = std::clamp(j.value("hudSize", s.hudSize), 12, 36);
  s.hudCoords = j.value("hudCoords", s.hudCoords);
  s.hudScaled = j.value("hudScaled", s.hudScaled);
  s.hudChunk = j.value("hudChunk", s.hudChunk);
  s.hudFacing = j.value("hudFacing", s.hudFacing);
  s.hudSpeed = j.value("hudSpeed", s.hudSpeed);
  s.hudTarget = j.value("hudTarget", s.hudTarget);
  s.hudLight = j.value("hudLight", s.hudLight);
  s.hudFps = j.value("hudFps", s.hudFps);
  s.hudTps = j.value("hudTps", s.hudTps);
  s.hudClock = j.value("hudClock", s.hudClock);
  s.redstonePower = j.value("redstonePower", s.redstonePower);
  s.chunkBorders = j.value("chunkBorders", s.chunkBorders);
  s.villages = j.value("villages", s.villages);
  s.villageLinks = j.value("villageLinks", s.villageLinks);
  s.villageGolem = j.value("villageGolem", s.villageGolem);
  s.redstoneRadius = std::clamp(j.value("redstoneRadius", s.redstoneRadius), 4, 24);
  s.redstoneHideZero = j.value("redstoneHideZero", s.redstoneHideZero);
  s.shapes = j.value("shapes", s.shapes);
  s.autoSprint = j.value("autoSprint", s.autoSprint);
  s.edgeGuard = j.value("edgeGuard", s.edgeGuard);
  s.edgeMargin = std::clamp(j.value("edgeMargin", s.edgeMargin), 5, 60);
  s.attackTicks = std::clamp(j.value("attackTicks", s.attackTicks), 1, 40);
  s.useTicks = std::clamp(j.value("useTicks", s.useTicks), 1, 40);
  s.locked = j.value("locked", s.locked);
  s.ghostStyle = std::clamp(j.value("ghostStyle", s.ghostStyle), 0, 1);
  s.ghostDetail = std::clamp(j.value("ghostDetail", s.ghostDetail), 0, 16);
  s.ghostAlpha = std::clamp(j.value("ghostAlpha", s.ghostAlpha), 0.1f, 1.0f);
  s.ghostBlue = j.value("ghostBlue", s.ghostBlue);
  s.gl3d = j.value("gl3d", s.gl3d);
  s.gl3dSmooth = j.value("gl3dSmooth", s.gl3dSmooth);
  s.gl3dLag = std::clamp(j.value("gl3dLag", s.gl3dLag), 0, 4);
  s.showTarget = j.value("showTarget", s.showTarget);
  s.autoSelect = j.value("autoSelect", s.autoSelect);
  s.easyPlace = j.value("easyPlace", s.easyPlace);
  s.easyProtect = j.value("easyProtect", s.easyProtect);
  s.easyFix = j.value("easyFix", s.easyFix);
  s.easyAir = j.value("easyAir", s.easyAir);
  s.easyPick = j.value("easyPick", s.easyPick);
  s.easyNear = j.value("easyNear", s.easyNear);
  s.easyLook = j.value("easyLook", s.easyLook);
  s.easyAuto = j.value("easyAuto", s.easyAuto);
  s.easyAttachLast = j.value("easyAttachLast", s.easyAttachLast);
  s.placeRestrict = std::clamp(j.value("placeRestrict", s.placeRestrict), 0, 4);
  s.selX1 = j.value("selX1", s.selX1);
  s.selY1 = j.value("selY1", s.selY1);
  s.selZ1 = j.value("selZ1", s.selZ1);
  s.selX2 = j.value("selX2", s.selX2);
  s.selY2 = j.value("selY2", s.selY2);
  s.selZ2 = j.value("selZ2", s.selZ2);
  s.selShow = j.value("selShow", s.selShow);
  s.saveName = j.value("saveName", s.saveName);
  s.saveFormat = std::clamp(j.value("saveFormat", s.saveFormat), 0, 1);
  s.hopperCounter = j.value("hopperCounter", s.hopperCounter);
  s.noInteract = j.value("noInteract", s.noInteract);
  s.easyRate = std::clamp(j.value("easyRate", s.easyRate), 5, 40);
  s.printer = j.value("printer", s.printer);
  s.printerSpeed = std::clamp(j.value("printerSpeed", s.printerSpeed), 1, 60);
  s.printerHand = j.value("printerHand", s.printerHand);
  s.reach = std::clamp(j.value("reach", s.reach), 2.0f, 8.0f);
  s.pasteAir = j.value("pasteAir", s.pasteAir);
  return s;
}

bool saveSettings(const std::filesystem::path &file, const Settings &s) {
  const auto &p = s.placement;
  json extrasJson = json::array();
  for (const auto &e : s.extras)
    extrasJson.push_back({{"file", e.file},
                          {"x", e.origin.x},
                          {"y", e.origin.y},
                          {"z", e.origin.z},
                          {"rot", e.transform.rot},
                          {"mirrorX", e.transform.mirrorX},
                          {"mirrorZ", e.transform.mirrorZ},
                          {"visible", e.visible}});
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
      {"replace", {{"for", s.replaceFor}, {"pairs", s.replaceBlocks}}},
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
      {"easyRate", s.easyRate},
      {"printer", s.printer},
      {"printerSpeed", s.printerSpeed},
      {"printerHand", s.printerHand},
      {"reach", s.reach},
      {"pasteAir", s.pasteAir},
  };
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  const auto tmp = file.string() + ".tmp";
  {
    std::ofstream out(tmp, std::ios::trunc);
    if (!out) return false;
    out << j.dump(2);
    if (!out) return false;
  }
  std::filesystem::rename(tmp, file, ec);
  return !ec;
}

} // namespace lamium
