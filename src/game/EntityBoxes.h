// 实体碰撞箱：客户端看得到的每个生物、玩家、掉落物……现在的碰撞箱和朝向。只读游戏自己的组件（game/Components.h），
// 不调用游戏函数，也不用每个版本的地址；怎么核对的见 docs/开发.md「实体碰撞箱」。
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace lamium::game::entities {

using Point = std::array<float, 3>;

struct Body {
  std::uint32_t entity = 0; // 在组件表里的编号
  std::uint32_t type = 0; // 实体种类的编号（ActorType）：低 8 位是哪种，上面每一位是一类
  bool own = false;   // 玩家自己
  bool looks = false; // 有 eye、look：玩家和生物
  bool seen = true;   // 没有被方块整个挡住
  Point lo{}, hi{};   // 碰撞箱，画这一帧时的
  Point eye{}, look{}; // 眼睛（生物按身高估）；看向哪边（长度 1）
  Point before{}, at{}; // 上一刻、这一刻的位置（没算到两刻之间的）
};

/**
 * around 周围 radius 格里的实体，近的在前，最多 most 个。registry：entt 注册表；self：玩家自己的编号。part：两刻之间到哪了
 * （0：上一刻的位置，1：这一刻的），游戏也是这样画的。
 */
std::vector<Body> read(const char *registry, std::uint32_t self, const Point &around, float radius, float part, std::size_t most);
/** 从 before 到 after 过了一刻没有：两次都在的里面有谁的 before 或 at 变了（刚开始走的，这一刻只有 at 变）。 */
bool ticked(const std::vector<Body> &before, const std::vector<Body> &after);

/** 从 from 看 box 看得到吗：角和中间至少有一处没被 blocks(x, y, z)（挡住视线的整格方块）挡住。asked：问了几格。 */
bool visible(const Point &from, const Body &box, const std::function<bool(int, int, int)> &blocks, std::size_t *asked = nullptr);

constexpr std::size_t kMost = 120; // 一次最多画这么多个

/** 要多远以内的（0：不要）；through：被方块挡住的也算看得到。 */
void want(float radius, bool through);
/** 玩家自己在哪个维度，客户端看到的（联机时也知道）：0 主世界、1 下界、2 末地；不在世界里、不知道时 -1。 */
int dimension();
/** 客户端线程，每帧一次，相机更新时：player 是玩家自己（Actor）。 */
void frame(const void *player, const Point &camera);
/** 读方块的那个线程，每帧一次：看看哪些被挡住了。 */
void sight(const Point &camera, const std::function<bool(int, int, int)> &blocks);
/** 要不要 sight。 */
bool wantsSight();
/** 最近一帧的；没开、没在世界里时是空的。 */
std::vector<Body> now();

struct Line {
  Point a{}, b{};
};
/** 要画的线，都是白的：看得见的每个实体 12 条棱，玩家和生物再一条看向哪边的；相机在自己里面（第一人称）时不画自己。近的在前。 */
std::vector<Line> lines(const std::vector<Body> &bodies, const Point &camera);

/** 开着、在世界里却一直读不到游戏的组件表，或者读不到方块：给玩家看的话；正常时是空的。inWorld：现在在世界里。 */
std::string problem(bool inWorld);

/** 范围里别的实体（不算自己）：看得见的、被方块整个挡住的各几个。 */
struct Tally {
  std::size_t seen = 0, hidden = 0;
};
Tally tally();

/** 一种组件：类型名的哈希（游戏代码里的常量）、每个几字节。大小 0：只要有没有。 */
struct Component {
  const char *name;
  std::uint32_t hash;
  std::size_t size;
};
/** 用到的组件，前两个没有就什么都读不到；tools/check_game.sh 拿它对游戏代码。 */
std::span<const Component> components();

} // namespace lamium::game::entities
