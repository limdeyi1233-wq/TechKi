#pragma once
// 村庄显示的纯计算（电脑上能测）：村庄中心、铁傀儡生成区、生成条件。
// 基岩版：村庄中心是村庄范围（包住所有 POI 的盒子）的中心；铁傀儡在中心周围 17×13×17 的格子里生成
// （水平 ±8，上下 ±6），要求村庄至少 10 个村民、20 张床（已认领的和这个村庄还没人认领的床都算）。

#include <array>
#include <cmath>
#include <string>

namespace lamium::game::village {

struct CellBox { // 格子，两端都包含
  int x0 = 0, y0 = 0, z0 = 0, x1 = 0, y1 = 0, z1 = 0;
};

/** 村庄范围（游戏里是浮点 AABB：X0 Y0 Z0 X1 Y1 Z1）的中心格子。 */
inline std::array<int, 3> centerOf(const float b[6]) {
  return {int(std::floor((double(b[0]) + b[3]) / 2)), int(std::floor((double(b[1]) + b[4]) / 2)),
          int(std::floor((double(b[2]) + b[5]) / 2))};
}

/** 铁傀儡能生成的格子：中心水平 ±8、上下 ±6。 */
inline CellBox golemZone(const std::array<int, 3> &c) {
  return {c[0] - 8, c[1] - 6, c[2] - 8, c[0] + 8, c[1] + 6, c[2] + 8};
}

constexpr int kGolemVillagers = 10, kGolemBeds = 20;

/** 生成条件的一行说明：够不够，差多少。 */
inline std::string golemConditions(int villagers, int beds) {
  std::string s = "村民 " + std::to_string(villagers) + "/" + std::to_string(kGolemVillagers) + "  床 " +
                  std::to_string(beds) + "/" + std::to_string(kGolemBeds);
  if (villagers >= kGolemVillagers && beds >= kGolemBeds) return s + "  能刷铁傀儡";
  return s + "  还不能刷铁傀儡";
}

/** POI 类型（游戏的 POIType）的中文名。 */
inline const char *poiName(int type) {
  switch (type) {
  case 0: return "床";
  case 1: return "钟";
  case 2: return "工作方块";
  default: return "POI";
  }
}

} // namespace lamium::game::village
