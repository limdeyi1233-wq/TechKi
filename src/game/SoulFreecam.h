// 灵魂出窍（自由视角），并入自 SoulFreecam 0.8.1：/fc 让视角离开身体自由飞，身体留在原地。
// 只用逆向确认过的接口，地址按版本放在 versions/<版本>/TechKi.h（tools/port_soul.py 找；安装包里没有的版本一个 hook 都不装），
// 推导见 docs/灵魂出窍.md。
#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace lamium::game::soulcam {

struct Options {
  bool enabled = true;      // 拦 /fc；关掉时 /fc 照常发给服务器，在外面的灵魂飞回来
  float speed = 8;          // 格/秒
  float maxDistance = 64;   // 离身体最远多少格
  bool restoreLook = true;  // 回来时恢复出窍前的朝向
  bool flyBack = true;      // 回来时飞回去（否则瞬间回去）
  bool seeBody = true;      // 第一人称也看得见自己的身体
  bool hideHand = true;     // 飞行时隐藏手
  bool hideHud = false;     // 飞行时隐藏整个界面
  bool leaveOnHit = true;   // 身体被打时自动回来
};

/** 装 hook；做完（或确定装不了）返回 true。status 是给日志看的。 */
bool install(std::string &status);
void set(const Options &o);
/** 灵魂在外面（含飞回途中）。 */
bool out();
/** 给左上角面板的一行：在外面时的状态，或最近 3 秒的提示；没有时为空。 */
std::string statusLine();
/** 调试信息：各个 hook 装上没有、计数。 */
std::string debugLine();
/** 刚发现单独的灵魂出窍模组也加载了时返回 true（之后内置的什么都不做）。 */
bool checkOtherMod();
/** vtable 槽里原来的函数：禁止交互改过的槽返回改之前的值，其他照读。 */
std::uintptr_t slotValue(std::uintptr_t slotAddr);
/**
 * 玩家（客户端或服务器那边的都行）的 MoveInputComponent，没有时 nullptr：开头 4 字节是按键位（第 0 位潜行）。
 * 只读游戏自己的组件表（各版本布局一样），和灵魂出窍装没装上无关；在那个玩家所在的线程调。
 */
std::uint8_t *moveInputOfPlayer(const void *player);
/** 玩家自己的眼睛在哪、看向哪边（水平方向 x、z，长度 1）。 */
struct Eyes {
  float pos[3];
  float forward[2];
};
/** 玩家的身体：眼睛的位置，脚底的高度（碰撞箱的底）。不知道时为空。在客户端线程调。 */
struct Body {
  float eyes[3];
  float feet;
};
std::optional<Body> body();
/** 相机不在玩家眼睛那里（第三人称、灵魂在外面）时，玩家自己的眼睛；就在那里、或不知道时为空。在客户端线程调。 */
std::optional<Eyes> eyesApart(const float (&camera)[3]);
/** /fc speed N 改过的速度（取一次就清掉）。 */
std::optional<float> takeSpeedChange();

} // namespace lamium::game::soulcam
