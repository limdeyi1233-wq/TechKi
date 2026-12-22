#include "game/GameData.h"

#include "game/LibFile.h"
#include "versions/Games.h"

namespace lamium::game {

std::string_view packageFor() {
  const auto games = packagedGames();
  return games.size() == 1 ? games.front()->name : std::string_view();
}

const GameData *gameData() {
  const auto running = runningGame();
  if (running.empty()) return nullptr;
  for (const auto *g : packagedGames())
    if (g->name == running) return g;
  return nullptr;
}

const GameData &gameDataOrNearest() {
  if (const auto *g = gameData()) return *g;
  const auto games = packagedGames();
  for (const auto *g : games)
    if (std::string_view(g->name) == "1.26.66") return *g;
  return *games.front();
}

std::string wrongPackage() {
  const auto running = runningGame();
  if (running.empty() || gameData()) return {};
  std::string have;
  for (const auto *g : packagedGames()) have += (have.empty() ? "" : "、") + std::string(g->name);
  return techki::wrongPackageText(have, running);
}

} // namespace lamium::game
