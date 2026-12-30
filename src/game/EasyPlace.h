// 轻松放置：钩住客户端的 GameMode::buildBlock（点方块放东西）和 GameMode::useItem（对着空中用东西），
// 点到投影里缺的格子时，改成“点它旁边某个方块的某一面”——和手动放一模一样的操作发给服务器，所以单人和
// 服务器都能用。手上的东西不对、或者会放到投影里该空着的地方时拦下（提示「由轻松放置模式阻止的操作」）。
// 单人（本机开的世界）放下后，方向和投影不一样的再在服务器那边改对（楼梯、熔炉这类按玩家朝向放的）。
// 地址按 build-id 选（1.26.52 / 1.26.66 / 1.26.71），别的版本不装钩子。
#pragma once

#include <atomic>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "schematic/EasyPlace.h"
#include "schematic/McStructure.h"
#include "schematic/Placement.h"

namespace lamium::game::easy {

/** 当前投影：放在哪、要什么。worker 线程在投影变了时换一个新的。 */
struct Plan {
  std::shared_ptr<const schematic::McStructure> structure;
  schematic::Placement placement;
  std::vector<schematic::BlockSpec> expected; // 调色板，带摆放的旋转
  std::vector<std::uintptr_t> handles;        // 单人：服务器那边对应的 Block（0 没有），用来改方向
  std::uint64_t serial = ++sMade;             // 每份一个号：新的一份可能正好放在旧的那份的地址上
  static inline std::atomic<std::uint64_t> sMade = 0;
};

/** worker 线程；装好或确定装不了返回 true。 */
bool install(std::string &status);
/** worker 线程，每圈调：需要时重读一次内存表（不在放方块的时候读，免得卡一下）。 */
void workerUpdate();

struct Options {
  bool on = false;
  bool protect = true; // 拦下放错的
  bool fix = true;     // 单人：放下后把方向改成投影的
  bool air = true;     // 旁边没有方块时直接放在空中
  int perSecond = 10;  // 按住放置键时，准星扫过的投影格子每秒最多放几个（游戏自己大约 5 个；<= 5 不改）
  // 单人：手上不是准星对着的格子要的（或空手）时，自动把要的拿到手上，到手的那一刻放进去（像 Java 版投影的
  // 轻松放置）。手上拿着投影外的东西（剑、吃的、工具……）时不换
  bool pick = true;
  // 点歪了也能放（手机）：准星没正对着要放的格子时，射线旁边一格以内最近的缺的格子也算
  bool nearby = true;
  // 放置限制（像 Tweakeroo）：按住放置键连着放时，只放在和按下去那一下同一平面 1 / 同一直线 2 / 同一列 3 的格子，
  // 或只点同一面 4；0 关。按下去的那一下不限
  int restrict = 0;
  // 照视线放：目标格沿相机朝向（屏幕中间，和白框一样）找，不照手指点的地方；点哪里都放进看着的那格
  bool look = true;
  // 火把、按钮、拉杆、梯子这些贴在方块上的后放：它要贴着的方块（投影里的）还没放时先不放它
  bool attachLast = true;
};
/** Client thread: the game's Block at p, as that player (the client's own) has it; null: not known here. */
const void *clientBlock(void *player, const schematic::Vec3i &p);
void set(const Options &o);
void setPlan(std::shared_ptr<const Plan> plan);

/** 轻松放置放下了的实体（结构里的序号，这个结构和摆放的）：投影里就不画了。 */
std::vector<std::size_t> placedEntities();
/** 上次取过以后新放下的（给 worker 存进设置）；取一次就清掉。 */
std::vector<std::size_t> takePlacedEntities();
/** 存着的、以前放下的（这个结构和摆放的）：不再放。 */
void addPlacedEntities(const std::vector<int> &indices);

/**
 * 打印机「像手放一样」：游戏每刻在客户端点一下，和玩家自己点的一样（挥手、放置声音、扣物品、发给服务器），
 * 放 ops 里第一个现在放得下的；手上拿着的那种先放，都不是就让服务器那边把下一种拿到手上。
 * 方向不对的放下后改（单人，同轻松放置的改方向）。
 */
struct HandOp {
  schematic::Vec3i cell;  // 方块：放进去的格子；实体：点它顶面的那格（矿车的铁轨、盔甲架站在上面的方块）
  int palette = -1;       // 方块：调色板序号；-1 是实体
  std::string item;       // 要拿在手上的
  std::size_t entity = 0; // 实体：结构里的序号
  bool onRail = false;
};
void setHandPrinter(bool on, int perSecond);
/** 近的、低的在前（worker 线程，约每 0.1 秒）。 */
void setHandOps(std::vector<HandOp> ops);
/** 每刻的钩子挂上了：没挂上时打印机照旧在服务器那边直接放。 */
bool handReady();
std::string handStatus();

/**
 * 站立时不和熔炉、箱子这类方块互动（单人或本机开的世界）：手上拿着方块点它们时，游戏决定「互动还是放」那一下
 * 当作潜行着，像潜行那样放在点的那一面外面；人不蹲。门、拉杆、按钮、花盆这类照旧互动。
 */
void setNoInteract(bool on);
/**
 * 扫放（手机点不过来）：开着时准星扫到投影里缺的格子，就替玩家按一下使用键放进去（和手动点的一样，按轻松放置
 * 的速度；手上不是要的照「自动换物品」换）。只放投影里的：对着生物、投影外面、箱子这些时不按。要轻松放置开着，
 * 自动按键挂上了（handReady）才有用。
 */
void setSweep(bool on, bool flipForward);
/**
 * 扫放看的（worker 线程，约每 0.15 秒；从检查结果来）：附近投影里缺的、现在放得下的格子，和世界里有方块的格子
 * （射线停在那里；挡多大一块见 schematic::easy::sightOf）。
 */
void setSweepCells(const std::vector<schematic::Vec3i> &missing,
                   const std::vector<std::pair<schematic::Vec3i, schematic::easy::Sight>> &solid);
/** 准星放得到多远（格，从眼睛算）：白框、扫放都按这个。联机时点过一下才知道是不是创造。 */
double lookReach();
bool noInteractReady();
std::string noInteractStatus();
/** 点了几次没放成、先不点的方块格子（种子要耕地、有生物挡着这类）：打印机改成直接放；过一阵再点。换了结构或摆放就清掉。 */
std::set<std::array<int, 3>> handGaveUp();

/** 被拦下的一次（最多每 0.4 秒一条）；取一次就清掉。 */
struct Note {
  schematic::easy::Why why = schematic::easy::Why::None;
  std::string item; // 这格要的物品
  schematic::Vec3i cell;
  bool openable = false; // 点着的那块空手点就打开（schematic::easy::Decision）
};
std::optional<Note> takeNote();

/** 最近 1.5 秒里动过的格子：放了（placed）或拦下，用来在世界里框出来。 */
struct Mark {
  schematic::Vec3i cell;
  bool placed = false;
};
std::optional<Mark> lastMark();

/**
 * 最近 ms 毫秒里放下了方块的投影格子（轻松放置改道放的、照原样点着放的）：方块读取还没看到之前，虚影就先不画。
 */
std::vector<schematic::Vec3i> recentlyPlaced(int ms);

/**
 * 玩家自己最近（半分钟内）点着放过这一格没有：报错模式的提醒只说这些，活塞推来的、掉下来的、别人放的不说。
 * 钩子没装上时不知道，都算点过。
 */
bool clickedLately(const schematic::Vec3i &cell);

/** 一行状态：装上没有、改了几次、拦了几次。 */
std::string status();

} // namespace lamium::game::easy
