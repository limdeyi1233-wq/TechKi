#pragma once
// 找到进程里已加载的库在磁盘上的文件，复制出来。给「导出游戏文件」用：把游戏正在用的 libminecraftpe.so
// 交给开发者适配新版本。不管启动器把它放在哪（自己的私有文件夹也行）、是单独的 .so 还是直接从 APK 里加载
// （那时 /proc/self/maps 里是 APK 和 .so 在里面的位置）：游戏进程自己读得到这个文件。

#include <cstdint>
#include <filesystem>
#include <istream>
#include <optional>
#include <string>
#include <string_view>

namespace lamium::game {

/** /proc/self/maps 的一行："start-end perms offset dev inode path"。 */
struct MapsEntry {
  std::uintptr_t start = 0, end = 0;
  std::uint64_t offset = 0;
  std::string path; // 匿名内存是空的；文件被删了的结尾带 " (deleted)"
};
std::optional<MapsEntry> parseMapsLine(std::string_view line);

/** 流里 offset 处的 64 位 ELF 有多大：节头表的结尾和各段在文件里的结尾取最大。不是 ELF 返回 nullopt。 */
std::optional<std::uint64_t> elfSize(std::istream &in, std::uint64_t offset);

struct LoadedLib {
  std::string path;         // 磁盘上的文件：.so，或者装着它的 APK
  std::string openPath;     // 实际读的（path 打不开时是 /proc/self/map_files/…）
  std::uint64_t offset = 0; // .so 在这个文件里从哪开始（直接从 APK 加载时不是 0）
  std::uint64_t size = 0;   // .so 的大小
  std::string buildId;      // GNU build-id，十六进制（没有是空的）
};

/** 已加载、名字以 name 结尾的库；找不到时 why 写原因。 */
std::optional<LoadedLib> findLoadedLib(std::string_view name, std::string &why);

/** 复制到 to（先写 to.part，写完再改名）。 */
bool copyLoadedLib(const LoadedLib &lib, const std::filesystem::path &to, std::string &why);

/** 已加载、名字以 name 结尾的库的 GNU build-id（十六进制）；没加载或没有是空的。只看内存。 */
std::string loadedBuildId(std::string_view name);

/**
 * 正在运行的游戏是哪个版本（"1.26.66"，按 build-id 认，表在 versions/Games.h）。不认得、或者游戏库还没加载时是空的
 * （没加载的话下次再问会重新看）。每个版本自己的地址和槽位见 game/GameData.h。
 */
std::string_view runningGame();

} // namespace lamium::game
