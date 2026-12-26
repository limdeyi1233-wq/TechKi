// 轻松放置（Easy Place）：点投影里还没放的格子，就在那一格放上它。这里只有和游戏无关的判断：
// 沿着点击的射线找目标格、看手上的物品对不对、选点哪个邻居方块的哪一面（原木的轴向、半砖和楼梯的上下、
// 火把和梯子贴哪面墙都由点的面和位置决定，和手动放一样）。游戏里的钩子在 game/EasyPlace.cpp。
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "schematic/McStructure.h"
#include "schematic/Placement.h"

namespace lamium::schematic::easy {

/** 基岩版的面：0 下，1 上，2 北（-z），3 南（+z），4 西（-x），5 东（+x）。 */
inline constexpr int kFaceDir[6][3] = {{0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}};
inline int oppositeFace(int f) { return f ^ 1; }

enum class Half : std::uint8_t { Any, Bottom, Top };

/** 要得到这个方块的状态，可以点哪些面（每面一位），从侧面点时点上半还是下半。 */
struct Rule {
  std::uint8_t faces = 0x3f;
  Half half = Half::Any;
};
Rule ruleFor(const BlockSpec &want);

/** 游戏让不让放下这种方块，不管方向对不对（照 1.26.66 自己放方块的代码一种一种核对过）。 */
struct Fit {
  static constexpr std::uint8_t kAlways = 0x40;
  std::uint8_t faces = 0x3f;   // 点哪几面放得下它；别的面游戏不理，或者放出来是另一种方块（点侧面的旗帜贴在墙上）
  std::uint8_t needs = 0;      // 这几面后面至少要有一个方块（和 faces 一样按点的面记：bit 1 下面，bit 0 上面）；0 不用
  std::uint8_t air = kAlways;  // 能不能对着这格的空气点：0 不能，kAlways 都能，别的：这几面后面有一个方块才能
};
Fit fitOf(const BlockSpec &want);

/**
 * 放歪了以后单人世界里能不能改成投影的方向。潜影盒的方向在它的附加数据里，生存里不去动（里面可能装着东西），要一次点对。
 */
bool turnsLater(const BlockSpec &want, bool creative);

/** 点了会打开、切换的方块（箱子、门、按钮……），只看名字；拿着什么点、点哪一面算不算看 reactsTo。 */
bool isInteractive(std::string_view name);
/**
 * 会打开的方块里，当作潜行点就不打开、直接贴着放的（箱子、漏斗、熔炉、中继器……）：单人「站立不互动」用。
 * 门、拉杆、按钮、花盆、炼药锅这类不算（照旧互动）。
 */
bool sneakClickable(std::string_view name);
/**
 * 贴在、吊在别的方块上的（火把、红石火把、按钮、拉杆、梯子、绊线钩、墙上的告示牌和旗帜、展示框、紫水晶芽、可可豆，吊着的
 * 灯笼、钟、告示牌……）。只给名字不给状态时，吊着、立着都行的（灯笼、钟）算 false。
 */
bool attaches(const BlockSpec &want);
/** 要站在方块上的（铁轨、红石线、中继器、地毯、压力板、花草、门、床、珊瑚块……）：下面没有方块时游戏不让放。 */
bool needsFloor(const BlockSpec &want);

/**
 * 世界里这个方块能不能当作「点它的一面放方块」的那个方块：中继器、比较器、红石线、铁轨、压力板、地毯、火把、按钮、
 * 花草、藤蔓这类不行（点了游戏不放，或者服务器不收）。会打开的另外看（isInteractive）。
 */
bool canSupport(std::string_view name);

/**
 * 方块挡视线的那一块：一格里的一个长方体，单位是十六分之一格。照游戏里的外形框（点击碰到的就是它；1.26.66 每种方块的每个状态
 * 都比过）。没有高度（none）：火把、按钮、拉杆、花草、告示牌这类小东西，不挡。准星从旁边过去时，后面的格子照样对得着：
 * 看得穿开着的门、掀起来的活板门，看得到上半砖下面。
 */
struct Sight {
  std::uint8_t lo[3] = {0, 0, 0}, hi[3] = {16, 16, 16};
  bool none() const { return hi[1] == 0; }
  bool operator==(const Sight &) const = default;
};
/**
 * states 是 null：只知道名字，当作最大的那种。other：门的另一半（上半的是下面那格，下半的是上面那格）的状态——朝向、开关只有
 * 下半的准，合页只有上半的准；不知道就当作一整格。栅栏、玻璃板接到哪边状态里没写的版本，也当作一整格。
 */
Sight sightOf(std::string_view name, const StateMap *states = nullptr, const StateMap *other = nullptr);
/** 门的另一半在哪边：上半的 -1（下面那格），下半的 1；不是门 0。 */
int otherHalf(std::string_view name, const StateMap *states);
/**
 * 准星的射线（from 起，沿 dir）到 cell 这格停不停：里面的方块挡 s 这么大一块。from 或 dir 是 null 时有方块就停；
 * hit：游戏说准星正点在这格的方块上（没有时 null），那它再小也停。
 */
bool stopsSight(const Sight &s, const Vec3i &cell, const float *from, const float *dir, const Vec3i *hit = nullptr);

/** 世界里一格的方块。name 是 null：不知道；states 是 null：只知道名字。 */
struct WorldBlock {
  const std::string *name = nullptr;
  const StateMap *states = nullptr;
  WorldBlock() = default;
  WorldBlock(const std::string *n, const StateMap *s = nullptr) : name(n), states(s) {}
  explicit operator bool() const { return name; }
  const std::string &operator*() const { return *name; }
};

/** 点一个方块，是用它（打开、切换），还是贴着它放手上的方块。 */
enum class Reacts : std::uint8_t {
  No,    // 不理：手上的是方块就贴着它放
  Maybe, // 看不出来：要看里面有没有书、唱片，人饿不饿（讲台、唱片机、蛋糕）
  Yes,   // 打开、切换、把手上的放进去
};
/**
 * 拿着 held（"" 空手）点 b 的 face 面，游戏怎么做。照 1.26.66 自己的代码：铁门、铁活板门手点没反应；架子、雕纹书架只有正面会；
 * 炼药锅、营火、堆肥桶、没充能的重生锚只认几样东西，拿着别的方块点就是贴着放。手上拿的不是方块时放不出东西来，一律交给游戏。
 */
Reacts reactsTo(const WorldBlock &b, int face, std::string_view held);
/** 能扔进堆肥桶的方块（树叶、树苗、花草、南瓜、干草块……）。 */
bool composts(std::string_view item);

/** 点哪个方块（support）的哪一面：目标格 = support + kFaceDir[face]。hit 是点中的位置（世界坐标）。 */
struct Click {
  Vec3i support;
  int face = 1;
  float hit[3]{};
  bool exact = true; // 点这一面放出来的状态和投影一样（false：没有合适的面，随便贴了一面）
  bool air = false;  // 点的是目标格本身（空气）：游戏把方块放进被点的可替换格子里，当作点了顶面
  bool onto = false; // 点的是目标格里已经有的那块（第二层半砖、再加一根蜡烛）：叠上去
  int rest = 0;      // 这一下之后这格还差几个（双层半砖的第一块：1）
  bool early = false; // 点的那块现在看到的可能不是服务器那边的样子（Query::early）：等它更新过来再点
};

/** 这一格现在要放什么。 */
struct Need {
  std::string item;  // ""：不用放（放好了、被别的方块占着、投影不管它）
  int left = 0;      // 还差几个
  bool part = false; // 已经有一部分了：再加上去
};
/**
 * 投影里要 want 的格子，世界里是 there：还要放什么。草、雪这类自己会长的（isWild）只在手上（held）正好拿着时才算要放。
 * creative：耕地、土径在创造里是物品，生存里先放泥土再锄（heldItemFor）。
 */
Need needAt(const BlockSpec &want, const WorldBlock &there, std::string_view held, bool creative);

/** 原版拿着 held 点 there 的 face 面（-1：点别处、放进这一格），会加进这一块里（第二层半砖、再一根蜡烛……）。 */
bool joins(const WorldBlock &there, std::string_view held, int face);

/**
 * 选一个能点的邻居。canClick(x,y,z)：世界里那格的方块能点着放（实心、不是会打开的方块）。
 * preferFace：先试这一面（-1 没有），一般是玩家实际点的方块贴着目标格的那一面。
 * 先找放出来和投影一样的面；没有就随便贴一面（exact = false），方向之后再改。
 * allowAir：旁边一个方块都没有时，直接点目标格本身（空中放置）。
 * hasBlock(x,y,z)：世界里那格有方块（会打开的也算）；给了的话，要站在方块上的（needsFloor）下面没方块就不点。
 */
std::optional<Click> chooseClick(const BlockSpec &want, const Vec3i &target,
                                 const std::function<bool(int, int, int)> &canClick, int preferFace = -1,
                                 bool allowAir = false, const std::function<bool(int, int, int)> &hasBlock = {});

/** 放下去要靠着旁边哪几格才不掉。按点的面记：bit f 是第 f 面后面的那格（bit 1 下面，bit 0 上面……）。 */
struct Leans {
  std::uint8_t any = 0; // 这几格里有一格放了东西就行；0：不用
  std::uint8_t all = 0; // 这几格都要放了东西
  explicit operator bool() const { return any || all; }
};
/** 投影在那一格要的方块；没有（空气、投影外面、不会放的）是 null。 */
using Asked = std::function<const BlockSpec *(const Vec3i &)>;
/** 下面空了会掉下去的：沙子、沙砾、混凝土粉末、铁砧、龙蛋。 */
bool fallsDown(std::string_view name);

/**
 * want 放在 at 要靠着哪几格，按一碰就会掉的算。floats（创造）：只算投影自己放了东西的那几格，本来就悬空的照样放；生存里掉下来就少一个，
 * 不管投影里有没有都要靠。沙子这类下面空着马上就掉，两种都要。
 */
Leans leansOn(const BlockSpec &want, const Vec3i &at, const Asked &asked, bool floats);
/** 靠着的那几格现在够不够。there：那一格放了东西没有。 */
bool isHeld(const Leans &l, const Vec3i &at, const std::function<bool(const Vec3i &)> &there);
/**
 * 没有水就掉下来、死掉的方块，水要在哪几格（相对它自己），有一格是水就行：自己这格（海带、海草），自己这格和挨着的六格（活的珊瑚），
 * 下面（睡莲、青蛙卵），下面那格的旁边（甘蔗）。别的方块空。
 */
std::span<const Vec3i> waterCells(std::string_view name);

enum class Action : std::uint8_t {
  Vanilla,  // 照原样放
  Redirect, // 改成点 click
  Block,    // 拦下
};

enum class Why : std::uint8_t {
  None,
  WrongItem, // 手上不是这格要的物品（item）
  NoSupport, // 目标格旁边没有能贴着放的方块
  WantsAir,  // 投影里这格是空的
  Turned,    // 放了，但旁边没有合适的面，方向可能和投影不一样（不是拦下）
  WantsLiquid, // 投影里这格是水或岩浆（item：对应的桶）
  NoFloor,     // 要站在方块上的（铁轨、红石线……），下面还没有方块
  Follows,     // 投影里这格是活塞头、门的上半这类：自己会出来，不用放东西进去
  WaitSupport, // 方向放不对：它要贴着的那格投影里有方块、还没放（那格现在就放得对），先放那格
  WrongHalf,   // 箱子现在放下会和旁边的箱子连错成大箱子（schematic/Chests.h）：先放旁边哪一格（hint）
  FaceBed,     // 床头朝人面朝的方向：人朝向和投影里的床不一样，放下去床头会进别的格子
  InBody,      // 游戏不让放：人站在这一格里
  Refused,     // 游戏不让放：有生物挡着、够不着……
  Full,        // 这格已经放够了（两根蜡烛的已经有两根）：再点会多出来
  NoCeiling,   // 要吊在方块下的（吊着的灯笼、孢子花……），上面还没有方块
  Stand,       // 方向看人怎么站的（楼梯、箱子、活塞……），现在这么站着放会放错，放好了也改不了（服务器上）
  NoFace,      // 旁边没有能让方向放对的面，放好了也改不了（服务器上）：先在它哪一边放好方块
  Sneak,       // 能放对的那面是箱子、漏斗这类点了会打开的方块：要蹲下才贴得上
  TooFar,      // 能点的方块离人太远，服务器不收：走近一点
  Dry,         // 长在水里、浮在水面上的（海带、睡莲），那里还没有静止的水（hint：哪一格）
  Soaks,       // 水桶点在装得下水的方块上（台阶、栅栏、树叶……）：水灌进它自己里面，投影里它不带水
};

/** 人站在哪、面朝哪边。 */
struct Stance {
  bool known = false;
  float yaw = 0;   // 0 南、90 西、180 北、270 东
  float box[6]{};  // 碰撞箱：x0 y0 z0 x1 y1 z1
};

/** 人怎么站，放下去的方向才和投影一样（游戏自己按人算方向的那些方块）。 */
struct Look {
  static constexpr std::uint32_t kAnyYaw = 0xffffffff;
  static constexpr int kAnyLevel = 2;
  std::uint32_t yaws = kAnyYaw; // 面朝哪边行：从正南开始顺时针，一位 11.25°
  int level = kAnyLevel;        // 1：在它上面（脚比它的底高）；-1：在它下面（头比它的底低）；0：都不是，或者离它一格半以外
};
Look lookFor(const BlockSpec &want);
/** 剑、锄头、打火石、骨粉、食物、烟花、扔出去的……：拿着点方块是去用它们，不是往旁边那格放东西。 */
bool usedOnBlocks(std::string_view item);
/** 现在这么站着，把要 l 的方块放在 t 对不对（不知道怎么站的：当作对）。 */
bool looksRight(const Look &l, const Stance &s, const Vec3i &t);
/** 哪几边有方块可以贴，方向才放得对：「东边或西边」「上面」……。 */
std::string sideHint(const BlockSpec &want);
/** 该怎么站：「面朝北」「站到它上面」……，现在就对的那部分不说。 */
std::string standHint(const Look &l, const Stance &s, const Vec3i &t);

struct Decision {
  Action action = Action::Vanilla;
  Why why = Why::None;
  Vec3i target;       // Redirect：放进去的格子
  int palette = -1;   // 目标格在结构调色板里的序号
  Click click;        // Redirect
  std::string item;   // 这格要的物品
  bool onRay = false; // 目标格是准星射线直接穿过的（不是点中那面外面的格子），或「点歪了」找的旁边那格
  bool near = false;  // 射线没穿过要放的格子，放的是射线旁边最近的那格（tolerance）
  /** 只差物品：手上换成 item 就能放。 */
  [[nodiscard]] bool wantsItem() const { return palette >= 0 && why == Why::WrongItem; }
  std::string hint;   // Stand：该怎么站（「面朝北」）；NoFace：哪一边要先有方块；Dry：哪一格要有水；WrongHalf：先放哪格
  // WaitSupport、WrongHalf：先放这一格（投影里还空着的），放好后这格就能一次放对
  bool hasFirst = false;
  Vec3i first;
  bool openable = false; // 没放：点着的那块空手点就打开，「站立不互动」把拿着方块点它当作要贴着放
};

struct Query {
  std::vector<Vec3i> ray;  // 射线经过的格子，从眼睛那格的下一格开始
  bool hitBlock = false;   // 游戏点中了方块（hit、hitFace 有效）
  Vec3i hit;
  int hitFace = 1;
  std::string held;        // 手上的物品（"" 空手）
  bool protect = true;     // 拦下放错的
  bool redirectOnly = false; // 只在能改成放对时动手，其他一律照原样（点空中时用：吃东西、扔东西不受影响）
  bool airPlace = false;   // 目标格旁边没有方块时直接放在空中
  // 点歪了也能放（手机点不准）：射线没穿过要放的格子时，离射线 tolerance 格以内最近的那格也算。0 不找。
  // from、dir：射线的起点和方向（单位向量），ray 是它穿过的格子
  float tolerance = 0;
  float from[3]{}, dir[3]{};
  // 单人「站立不互动」开着、手上是方块：箱子、漏斗这类（sneakClickable）点了当作潜行，也能拿来贴着放
  bool sneakClicks = false;
  bool sneaking = false; // 人真的蹲着：手上拿着东西点什么都不会打开，都能贴着放
  // 不要点的方块（这些格子点过了、游戏说放了却没留下）；里面有目标格本身时也不对着空气放
  std::vector<Vec3i> avoid;
  // 火把、按钮这些（attaches）后放：它该贴着的那格投影里有方块、还没放时先不放它（不随便贴一面）
  bool attachLast = true;
  // 放下后能改成投影的方向（单人的改方向）。false（服务器）时，方向放不对、而先放旁边一格就放得对的格子拦下
  bool canFix = true;
  // 自动放的（扫放）：方向放不对、先放旁边一格就放得对的格子这次不放（单人也是，省得放了再改）
  bool patient = false;
  // 没有人点（扫放）：放下去方向一定错、又改不了的不放（Why::NoFace），关着「防止放错」也是
  bool untapped = false;
  Stance stance; // 人怎么站的：改不了方向时（canFix = false），站得不对的先不放
  // 人面朝的水平方向（面号 2 北、3 南、4 西、5 东），-1 不知道：床头朝这边
  int facing = -1;
  // 这次先不放的格子：找射线上的目标时跳过（还算投影里要放的，贴着它的火把照样等它）
  std::function<bool(int, int, int)> skip;
  bool creative = true; // 创造模式：耕地、土径有物品；生存里放泥土
  // 服务器只收离人不远的点击：人的位置（眼睛那么高）到点的那块最小的角超过 range 格就退回，放了又没了。0 不管
  float body[3]{};
  float range = 0;
  // 单人：放下后方向马上会被改对的方块，改完的样子（没有就空的）。点到的时候可能已经改过了，两种样子都点不开的面才点
  std::function<WorldBlock(int, int, int)> turned;
  // 这块刚放下，服务器那边可能已经改过了（改方向、栅栏接起来），这边还没收到：点击里带着点的方块和它的状态，对不上就被
  // 退回。先点别的、对着空气放；只有它能点时照样给出来，写上 Click::early
  std::function<bool(const Vec3i &)> early;
  // 投影里这格的方块要带水：水桶点在它上面，水是灌进它里面的（不是点的那一面外面），照原样倒
  std::function<bool(const Vec3i &)> wet;
  // 投影里这格的箱子和哪一格连成大箱子（otherHalf）；单个的、不是箱子的空
  std::function<std::optional<Vec3i>(const Vec3i &)> half;
};

/** 床脚（投影里的）要人面朝的方向（面号 2..5），不是床脚 -1。 */
int bedFacing(const BlockSpec &want);

/** 投影里这格要什么：调色板序号，-1 不在投影里（外面、隐藏的层、结构空位）。 */
using ExpectedFn = std::function<int(int, int, int)>;
/** 世界里这格的方块。 */
using WorldFn = std::function<WorldBlock(int, int, int)>;

/** 门、两格高的花、床：want 放在 at 时跟着出来的另一半（上半、床头）在哪格；别的空。 */
std::optional<Vec3i> secondHalf(const BlockSpec &want, const Vec3i &at);
/** 反过来：投影里 c 这格是上半、床头时，放哪一格它就出来（投影里得有那一格）；别的空。 */
std::optional<Vec3i> firstHalf(const Vec3i &c, const std::vector<BlockSpec> &palette, const ExpectedFn &expected);

/**
 * 射线先穿过的、投影要放方块而世界里还空着（或只放了一部分，needAt）的格子：返回调色板序号并写进 out，没有返回 -1。
 * 穿过的是还没有的上半、床头时，是它的另一半（firstHalf）：放那一格，整扇门、整张床就出来了。
 * 射线停在世界里的真方块上（不满一格的从旁边过去不停，见 stopsSight；没给 from、dir 时都停）；投影里已经有的水
 * （和别的能直接放进去的东西）看得穿。用 q 的 ray、from、dir、hit、skip、held、creative。
 */
int findTarget(const Query &q, const std::vector<BlockSpec> &palette, const ExpectedFn &expected, const WorldFn &world,
               Vec3i &out);

/** 点 c 这块，服务器会嫌远退回来（q 的 body、range）。 */
bool tooFar(const Query &q, const Vec3i &c);

/** 拿着 q.held 点 hit 的 q.hitFace 这一面，会不会打开它、改它的状态，而不是往旁边放（reactsTo，加上 q 的 sneaking、sneakClicks）。 */
Reacts opens(const Query &q, const WorldBlock &hit);

/**
 * 往定好的 target 这格放投影要的 want，点哪里：空着的贴着邻居放（chooseClick），有了一部分的叠上去。这格放好了、被别的
 * 方块占着、没有能点的地方：nullopt。用 q 的 sneakClicks、airPlace、avoid、held、creative。
 */
std::optional<Click> clickInto(const Query &q, const BlockSpec &want, const Vec3i &target, const WorldFn &world,
                               int preferFace = -1);

Decision decide(const Query &q, const std::vector<BlockSpec> &palette, const ExpectedFn &expected,
                const WorldFn &world);

/**
 * 投影要的 want 是箱子，现在放在 t 会和旁边的箱子连错：先放哪一格（投影里要的、现在空着的）；不是箱子、不用等的空。
 * 用 q 的 half、turned、held、creative。
 */
std::optional<Vec3i> halfFirst(const Query &q, const BlockSpec &want, const Vec3i &t, const std::vector<BlockSpec> &palette,
                               const ExpectedFn &expected, const WorldFn &world);

/** 贴着别的方块的 want 放在 t 时该贴的那一面，后面世界里已经有方块了（点不了它的话，先贴别处、放好再改方向也站得住）。 */
bool leansThere(const BlockSpec &want, const Vec3i &t, const WorldFn &world);

/** 两个方块名算不算同一种：充能/没充能、亮/不亮的变体（中继器、红石火把、熔炉……）算一种。 */
bool sameKind(std::string_view a, std::string_view b);
/** 管朝向的状态：朝向、轴、上下半、贴哪面，还有中继器档位、比较器模式。 */
bool isTurnState(std::string_view key);
/**
 * 单人改方向：世界里放下的 have 和投影要的 want 是同一种方块时，把 want 里管朝向的状态换到 have 上
 * （名字和充能、开关这类状态留世界里的；手能打开的门、活板门、栅栏门，投影里开着的也打开）；不用改或不是同一种时 nullopt。
 */
std::optional<BlockSpec> turnedLike(const BlockSpec &have, const BlockSpec &want);

/**
 * 改方向时要先拿掉再放（像新放下一样）的：红石元件（中继器、比较器、红石火把、活塞、侦测器、拉杆、按钮、绊线钩、避雷针……）
 * 游戏在放下时按方向把它接进红石电路，只改方块状态的话电路里还是原来的方向，激活不了；箱子、陷阱箱放下时才和旁边朝向一样的
 * 箱子合成大箱子。不含发射器这类（里面的东西会掉）；箱子刚放下是空的，结构里的东西等改完方向再放进去。
 */
bool rewireOnTurn(std::string_view name);

} // namespace lamium::schematic::easy
