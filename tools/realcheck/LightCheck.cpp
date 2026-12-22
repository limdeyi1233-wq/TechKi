// 亮度（信息 HUD）的函数要到第一次用时才找，在 BlockReader.cpp 里面：整个编进来，拿一个假的 BlockSource 找一次。
#include "../../src/game/BlockReader.cpp"

#include "game/GameModule.h"

namespace lamium::game {

/** 找得到返回空，找不到返回原因。 */
std::string findLightReader() {
  const auto mod = GameModule::find();
  static std::uintptr_t fake[2];
  fake[0] = mod ? mod->findVtable("BlockSource") : 0;
  if (!fake[0]) return "找不到 BlockSource";
  gSource = reinterpret_cast<std::uintptr_t>(fake);
  std::uintptr_t lo = ~std::uintptr_t(0), hi = 0;
  for (const auto &s : mod->segments()) {
    lo = std::min(lo, s.start);
    hi = std::max(hi, s.start + s.size);
  }
  std::string why;
  const auto fn = findRawBrightness(lo, hi, why);
  gSource = 0;
  return fn ? std::string() : why;
}

} // namespace lamium::game
