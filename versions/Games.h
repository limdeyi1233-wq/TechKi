#pragma once
// 适配过的游戏版本：libminecraftpe.so 的 build-id → 版本名。TechKi、假人、平躺掉落物都靠它认出「现在是哪个版本」。
// 每个版本自己的地址、槽位在 versions/<版本>/ 里，每个安装包只编进自己那一份（CMakeLists.txt 的 techki_versions_source）。
// 适配新版本：这里加一行，再加一个文件夹（见 docs/开发.md「游戏版本」）。

#include <algorithm>
#include <string>
#include <string_view>

namespace techki {

struct KnownGame {
  std::string_view buildId, name;
};
inline constexpr KnownGame kKnownGames[] = {
    {"a1d9a1bc8bbbef3a96cb9f28fb050ebc2e137433", "1.21.130"}, {"f63cd9d5270c274bb9422f050a3677ccdeb8b8b5", "1.26.21"},
    {"2e318db12824cadb2618754ab7c82fa96fb30659", "1.26.33"},  {"868e275cb295e9a275bb29d2258edc2f7dc48761", "1.26.45"},
    {"56de9eed077631e03a31f4f58eb2f0e00071d335", "1.26.52"},  {"e96ddd68541814923c35460f8b99f27a66c51232", "1.26.66"},
    {"fe42af0577971740c92ff18cd32978ef4287d824", "1.26.71"},
};

/** 这个 build-id（十六进制，大小写都行）是哪个版本；不认得是空的。 */
constexpr std::string_view gameNameOf(std::string_view buildId) {
  const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; };
  for (const auto &g : kKnownGames)
    if (std::equal(buildId.begin(), buildId.end(), g.buildId.begin(), g.buildId.end(),
                   [&](char a, char b) { return lower(a) == b; }))
      return g.name;
  return {};
}

/**
 * 安装包和游戏版本对不上时给玩家看的话，两行（前面由各模组加上自己的名字）。packaged：这个包里的版本；running：
 * 正在运行的版本，不认得是空的。
 */
inline std::string wrongPackageText(std::string_view packaged, std::string_view running) {
  const std::string have(packaged), now(running);
  if (now.empty()) return "现在的游戏版本还没适配，没有启用\n这个安装包只能用在 " + have;
  return "现在的游戏是 " + now + "，这个安装包只能用在 " + have + "，没有启用\n请下载 " + now +
         " 的安装包，导入到启动器的这个版本里";
}

} // namespace techki
