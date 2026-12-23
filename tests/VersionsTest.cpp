// 各版本的数据（versions/）：每份都在、名字和 build-id 对得上、该填的都填了、版本之间没有抄串。
#include <cstdio>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "bot/BotData.h"
#include "game/GameData.h"
#include "game/LibFile.h"
#include "itemflat/ItemFlatData.h"
#include "versions/Games.h"

namespace {

/** 库里的地址：不是 0，4 字节对齐。 */
bool code(std::uintptr_t va) { return va > 0x1000 && va % 4 == 0; }
/** 数据（虚表这些）：8 字节对齐。 */
bool data(std::uintptr_t va) { return va > 0x1000 && va % 8 == 0; }

std::string idOf(std::string_view name) {
  for (const auto &g : techki::kKnownGames)
    if (g.name == name) return std::string(g.buildId);
  return {};
}

} // namespace

int testVersions() {
  int failures = 0;
#define CHECK(cond)                                                                                                    \
  do {                                                                                                                 \
    if (!(cond)) {                                                                                                     \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                                      \
      failures++;                                                                                                      \
    }                                                                                                                  \
  } while (0)
  using namespace lamium::game;
  // ---- 版本表
  const std::size_t count = std::size(techki::kKnownGames);
  std::set<std::string_view> ids, names;
  for (const auto &g : techki::kKnownGames) {
    CHECK(g.buildId.size() == 40 && g.buildId.find_first_not_of("0123456789abcdef") == std::string_view::npos);
    CHECK(techki::gameNameOf(g.buildId) == g.name);
    ids.insert(g.buildId), names.insert(g.name);
  }
  CHECK(ids.size() == count && names.size() == count);
  CHECK(techki::gameNameOf("e96ddd68541814923c35460f8b99f27a66c51232") == "1.26.66");
  CHECK(techki::gameNameOf("FE42AF0577971740C92FF18CD32978EF4287D824") == "1.26.71");
  CHECK(techki::gameNameOf("a1d9a1bc8bbbef3a96cb9f28fb050ebc2e137433") == "1.21.130");
  CHECK(techki::gameNameOf("e96ddd68").empty() && techki::gameNameOf("").empty());
  // ---- 装错安装包时说的话
  CHECK(techki::wrongPackageText("1.26.66", "1.21.130") ==
        "现在的游戏是 1.21.130，这个安装包只能用在 1.26.66，没有启用\n请下载 1.21.130 的安装包，导入到启动器的这个版本里");
  CHECK(techki::wrongPackageText("1.26.66", "") == "现在的游戏版本还没适配，没有启用\n这个安装包只能用在 1.26.66");

  // ---- TechKi：测试程序里是全部版本
  CHECK(packagedGames().size() == count && packageFor().empty());
  CHECK(runningGame().empty() && !gameData() && wrongPackage().empty()); // 电脑上没有游戏
  CHECK(std::string_view(gameDataOrNearest().name) == "1.26.66");
  std::set<std::string_view> seen;
  std::set<std::uintptr_t> ticks, upfcs, regions;
  std::map<std::string_view, std::size_t> hosting;
  for (const auto *g : packagedGames()) {
    CHECK(names.count(g->name) == 1);
    seen.insert(g->name);
    const auto &s = g->server;
    for (const auto slot : {s.sendInventory, s.sendSelected, s.setBlock, s.setExtraBlock, s.removeBlock, s.minHeight,
                            s.maxHeight, s.getChunkXZ, s.lastDeathPos, s.lastDeathDim, s.hasDiedBefore, s.setArmor,
                            s.handEquipment, s.allEquipment, s.sendArmor, s.canDestroySpecial, s.maxDamage, s.destroySpeed})
      CHECK(slot >= 20 && slot < 400);
    // 相邻的函数在每个版本里都相邻
    CHECK(s.setExtraBlock == s.setBlock + 1 && s.removeBlock == s.setBlock + 2 && s.maxHeight == s.minHeight + 1);
    CHECK(s.lastDeathDim == s.lastDeathPos + 1 && s.hasDiedBefore == s.lastDeathPos + 2);
    CHECK(s.allEquipment == s.handEquipment + 1 && s.sendArmor + 1 == s.handEquipment && s.maxDamage == s.canDestroySpecial + 3);
    CHECK(s.isValid == -1 ? s.validOff == 0x23 && s.itemOff == 8 : s.isValid > 0 && !s.validOff && !s.itemOff);
    const auto &b = g->blockData;
    CHECK(!b.tagLoad == !b.tagWrite && !b.actorLoad == !b.actorSave);
    CHECK(code(g->input.tick) && g->input.worldInput > 100 && g->input.useDelaySet > g->input.worldInput);
    ticks.insert(g->input.tick);
    const auto &e = g->easy;
    CHECK(e.levelOff && !e.isClientSide != !e.clientSlot && !e.carried != !e.carriedSlot); // 两种读法正好一种
    CHECK(code(e.region) && e.hitResultSlot > 300 && e.pos > e.levelOff);
    CHECK(e.noHand || e.sneakInput); // 有 hand 参数的版本都有单独的问潜行的函数
    regions.insert(e.region);
    const auto &o = g->soul;
    for (const auto va : {o.upfc, o.inputTick, o.send, o.clientUpdate, o.hideHud, o.hideHand, o.visTick, o.sparsePush, o.entityEvent})
      CHECK(code(va));
    CHECK(o.getMoveInput || o.clientEntitySlot);
    CHECK(o.writers[0] && data(o.gameModeVt) && data(o.survivalVt) && o.gameModeVt != o.survivalVt);
    int same = 0;
    for (std::size_t i = 0; i < kGuardSlotCount; i++) {
      CHECK(code(o.gameModeSlots[i]) && code(o.survivalSlots[i]));
      same += o.gameModeSlots[i] == o.survivalSlots[i];
    }
    CHECK(same == 2); // SurvivalMode 只有两格没改写（槽 4、8）
    CHECK(o.gameModeSlots[2] == o.survivalSlots[2] && o.gameModeSlots[5] == o.survivalSlots[5]);
    upfcs.insert(o.upfc);
    CHECK(g->hovertextSlot == 54 || g->hovertextSlot == 55);
    CHECK(g->hostingFlag > 0xb00 && g->hostingFlag < 0xc80);
    hosting[g->name] = g->hostingFlag;
    // 没有 RTTI 的版本才有虚表表；表里不能有重复的名字或地址
    std::set<std::string_view> classes;
    std::set<std::uintptr_t> vas;
    const auto known = g->knownVtables();
    for (const auto &k : known) {
      CHECK(k.mangled[0] >= '1' && k.mangled[0] <= '9' && data(k.va));
      classes.insert(k.mangled), vas.insert(k.va);
    }
    CHECK(classes.size() == known.size() && vas.size() == known.size());
    const std::string_view name = g->name;
    if (name == "1.26.71") CHECK(classes.size() > 40 && classes.count("12ServerPlayer") && classes.count("8GameMode") && classes.count("20ComparatorBlockActor") && classes.count("13ObserverBlock"));
    else CHECK(classes.empty());
    CHECK(g->observer.moved > 50 && g->observer.moved < 70 && g->observer.changed >= g->observer.moved + 18 && g->observer.changed < 90);
    CHECK(g->villagePoi == (name == "1.26.71" ? 0x98u : 0x80u)); // 1.26.71 的 POIInstance 前面多了 0x18 字节
  }
  CHECK(seen == names); // 每个版本一份
  CHECK(ticks.size() == count && upfcs.size() == count && regions.size() == count); // 没有两个版本抄成一样的

  // ---- 假人
  seen.clear();
  std::set<std::uintptr_t> handles;
  for (const auto *b : techki::bot::packagedBuilds()) {
    seen.insert(b->version);
    CHECK(b->buildId == idOf(b->version) && b->noteVa % 4 == 0 && b->noteVa);
    for (const auto va : {b->handle, b->getServerPlayer, b->onTick, b->create, b->simDtor, b->setSelectedSlot, b->getDim, b->jump,
                          b->attack, b->useItemInSlot, b->interact, b->disconnect, b->lookAt, b->playerDtor})
      CHECK(code(va));
    CHECK(data(b->simVt) && b->rot == b->pos + 0x10 && b->teleportSlot == 22);
    CHECK(b->hosting == hosting[b->version]); // 和本体用的是同一个字节
    CHECK(b->in ? !b->localMove && !b->respawn : b->localMove && b->stopMoving && b->respawn);
    handles.insert(b->handle);
  }
  CHECK(seen == names && handles.size() == count);

  // ---- 平躺掉落物
  seen.clear();
  std::set<std::uintptr_t> renders;
  for (const auto *b : techki::itemflat::packagedBuilds()) {
    seen.insert(b->version);
    CHECK(b->buildId == idOf(b->version));
    CHECK(code(b->render) && code(b->rotate) && code(b->sinCalls[0]) && code(b->sinCalls[1]) && code(b->blockGraphics));
    CHECK(code(b->shapeIs3D) && code(b->stackHasTag) && data(b->tag3D) && b->skipFlag > b->bobOffset && b->stack < b->bobOffset);
    renders.insert(b->render);
  }
  CHECK(seen == names && renders.size() == count);
  // 三个模组用的是同一份 build-id，note 的位置也要一样
  std::map<std::string_view, std::uintptr_t> notes;
  for (const auto *b : techki::bot::packagedBuilds()) notes[b->version] = b->noteVa;
  for (const auto *b : techki::itemflat::packagedBuilds()) CHECK(notes[b->version] == b->noteVa);
#undef CHECK
  return failures;
}
