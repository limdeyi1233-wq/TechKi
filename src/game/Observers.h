// 用打印机、轻松放置时侦测器不触发（开关）。侦测器在服务端线程里发现看着的那格变了，就排一次「亮起」；开着时投影范围里的
// 不往下走，边建边动的机器就不会自己启动。只有服务器在这个进程里（单人、本机开的世界）时有用。推导见 docs/开发.md「侦测器」。
#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace lamium::game::observers {

/** 工作线程，服务器那边（ServerBridge）装好以后，反复调到返回 true：装上了，或者确定装不了。status 说是哪样。 */
bool install(std::string &status);

struct Box {
  int x1 = 0, y1 = 0, z1 = 0, x2 = 0, y2 = 0, z2 = 0; // 两个角，都算在里面
};
/** 玩家所在维度里，这个范围内的侦测器不触发；空：都照常。 */
void setQuiet(const std::optional<Box> &box);

/** 装上了。 */
bool ready();
/** 到现在有几次变化没让侦测器理会（每个方块变了会告诉旁边的侦测器，不一定是它看着的那格）。 */
std::uint64_t held();

} // namespace lamium::game::observers
