#include "OpenWorld.h"

#include <string_view>
#include <system_error>
#include <vector>

namespace lamium {

OpenWorld worldAmong(std::span<const std::string> files) {
  constexpr std::string_view kWorlds = "/minecraftWorlds/", kManifest = "/db/MANIFEST-";
  OpenWorld found;
  for (const auto &file : files) {
    const auto at = file.find(kWorlds);
    if (at == std::string::npos) continue;
    const auto start = at + kWorlds.size(), end = file.find('/', start);
    if (end == std::string::npos || end == start) continue;
    // LevelDB keeps the manifest of a world open for as long as the world is, and begins a new one, with the next
    // number, each time. Another file: the world list reading a world's name or picture, perhaps.
    const bool open = file.compare(end, kManifest.size(), kManifest) == 0;
    if (!open && !found.id.empty()) continue;
    found.id = file.substr(start, end - start);
    found.dir = file.substr(0, end);
    if (!open) continue;
    found.opening = file.substr(end + 4);
    break;
  }
  return found;
}

std::optional<OpenWorld> openWorld() {
  namespace fs = std::filesystem;
  std::error_code ec;
  std::vector<std::string> files;
  for (auto it = fs::directory_iterator("/proc/self/fd", ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
    std::error_code gone; // closed since it was listed
    auto file = fs::read_symlink(it->path(), gone).string();
    if (!gone && file.starts_with('/')) files.push_back(std::move(file));
  }
  if (ec) return std::nullopt;
  return worldAmong(files);
}

} // namespace lamium
