// Which local world the game has open, from the files it keeps open.
#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <string>

namespace lamium {

struct OpenWorld {
  std::string id;             // its folder's name under minecraftWorlds; empty: none is open (the menu, a server)
  std::string opening;        // differs each time a world is opened, the same one too; empty: cannot tell
  std::filesystem::path dir;  // the folder
};

/** The world among the open files' paths. */
OpenWorld worldAmong(std::span<const std::string> files);

/** The world the game has open now; nullopt when its open files could not be listed this time. */
std::optional<OpenWorld> openWorld();

} // namespace lamium
