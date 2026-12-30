// TechKi (formerly BedrockHolo, LitematicBE and Lamium Projection) for LeviLauncher (Android).
//
// Lists and reads structure files (.mcstructure, Java edition .litematic / .schem / .nbt, and .sgpk), keeps the placement settings in the
// Mod Menu, and draws the projection over the game using the camera read from
// LevelRendererPlayer (game/CameraProbe). Checking placed blocks comes later.

#include <dlfcn.h>

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <array>
#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cmath>
#include <ctime>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <pl/Mod.hpp>
#include <pl/ModMenu.hpp>
#include <pl/Input.hpp>
#include <pl/ModMenuConfig.hpp>

#include "MenuLimits.h"
#include "Settings.h"
#include "Waypoints.h"
#include "Worker.h"
#include "FigureStore.h"
#include "game/BlockReader.h"
#include "game/CameraProbe.h"
#include "game/EasyPlace.h"
#include "game/EntityModels.h"
#include "game/ServerBridge.h"
#include "game/VillageLogic.h"
#include "game/LibFile.h"
#include "game/Textures.h"
#include "render/Preview.h"
#include "render/Projection.h"
#include "schematic/Entities.h"
#include "render/Shapes.h"
#include "render/TextureVariant.h"
#include "render/Figures.h"
#include "render/GhostMesh.h"
#include "render/GhostSections.h"
#include "render/Mips.h"
#include "game/GameData.h"
#include "game/EntityBoxes.h"
#include "game/GhostGL.h"
#include "game/Overlay.h"
#include "game/GameScreen.h"
#include "game/Hooks.h"
#include "game/TextBox.h"
#include "render/Canvas.h"
#include "game/Helpers.h"
#include "game/InputAssist.h"
#include "game/Memory.h"
#include "game/ShulkerTip.h"
#include "game/NightVision.h"
#include "game/Observers.h"
#include "game/SoulFreecam.h"
#include "schematic/BlockEntities.h"
#include "schematic/Chests.h"
#include "schematic/DataDiff.h"
#include "schematic/JavaStructure.h"
#include "schematic/McStructure.h"
#include "schematic/SgpkWriter.h"
#include "schematic/ItemKinds.h"
#include "schematic/ItemPictures.h"
#include "schematic/Materials.h"
#include "schematic/Names.h"
#include "schematic/PaletteIndex.h"
#include "schematic/Placement.h"
#include "schematic/StateWords.h"
#include "schematic/Verify.h"
#include "ui/ItemGrid.h"
#include "ui/Panel.h"

namespace {

using namespace lamium;
using pl::modmenu::ConfigType;
// TechKi draws these itself (game/Overlay); they go to the launcher's overlay only when that cannot work.
using DrawCommand = render::Cmd;
using DrawCommandType = render::CmdType;

constexpr const char *kVersion = "0.96.0";
constexpr const char *kModuleId = "techki.projection";
// The on-screen switch has a module of its own: re-registering the main module (to refresh menu values)
// would drop the switch and reset its on/off state.
constexpr const char *kSwitchModule = "techki.projection.switch";
constexpr const char *kSwitchId = "techki.projection.switch.toggle";
constexpr const char *kMatSwitchModule = "techki.projection.matswitch";
constexpr const char *kMatSwitchId = "techki.projection.matswitch.toggle";
constexpr const char *kSweepModule = "techki.projection.sweep";
constexpr const char *kSweepId = "techki.projection.sweep.toggle";
constexpr const char *kBallModule = "techki.ball";
constexpr const char *kBallId = "techki.ball.open";
// The floating ball: a white ball with a grass block on it.
constexpr const char *kBallSvg = R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 100"><circle cx="50" cy="52" r="46" fill="#000" fill-opacity="0.22"/><circle cx="50" cy="50" r="46" fill="#fff" stroke="#d9dee3" stroke-width="2"/><g stroke="#2b2b2b" stroke-width="1.2" stroke-linejoin="round"><polygon points="50,23 75,36.5 50,50 25,36.5" fill="#79c05a"/><polygon points="25,36.5 50,50 50,78 25,64.5" fill="#8f5f3f"/><polygon points="50,50 75,36.5 75,64.5 50,78" fill="#6c4630"/></g><polygon points="25.6,37.4 50,50.6 50,58 25.6,44.8" fill="#5da03e"/><polygon points="50,50.6 74.4,37.4 74.4,44.8 50,58" fill="#4a8530"/><polygon points="25.6,44.8 29,46.6 29,49.5 25.6,47.7" fill="#5da03e"/><polygon points="36,50.4 39.4,52.2 39.4,55.6 36,53.8" fill="#5da03e"/><polygon points="58,53.7 61.4,51.9 61.4,55.3 58,57.1" fill="#4a8530"/><polygon points="68,48.3 71.4,46.5 71.4,49.2 68,51" fill="#4a8530"/><g fill="#a8d98c"><polygon points="44,29 47.5,30.9 44,32.8 40.5,30.9"/><polygon points="58,34 61.5,35.9 58,37.8 54.5,35.9"/><polygon points="36,38 39.5,39.9 36,41.8 32.5,39.9"/><polygon points="52,42 55.5,43.9 52,45.8 48.5,43.9"/></g><g fill="#7a4f33"><polygon points="31,56 34,57.6 34,60.6 31,59"/><polygon points="41,63 44,64.6 44,67.6 41,66"/></g><g fill="#573826"><polygon points="62,63 65,61.4 65,64.4 62,66"/><polygon points="55,69 58,67.4 58,70.4 55,72"/></g></svg>)";
constexpr const char *kNoFiles = "（没有文件）";
// A block just placed hides its ghost this long, or until a read shows it (one that never came back: shown again).
constexpr int kPlacedHideMs = 3000;

constexpr std::uint32_t kWhite = 0xFFFFFFFFu;
constexpr std::uint32_t kGrey = 0xFFB0B0B0u;
constexpr std::uint32_t kCyan = 0xFF4CE0FFu;
constexpr std::uint32_t kRed = 0xFFFF5050u;
constexpr std::uint32_t kYellow = 0xFFFFE066u;
constexpr std::uint32_t kPanelBg = 0x99000000u;
constexpr std::uint32_t kGhost = 0xE04CE0FFu;   // missing / not checked yet
constexpr std::uint32_t kWrong = 0xFFFF4040u;   // wrong block
constexpr std::uint32_t kState = 0xFFFFA020u;   // right block, wrong direction / state
constexpr std::uint32_t kExtra = 0xFFFF50FFu;   // block where the structure wants air
constexpr std::uint32_t kGreen = 0xFF60FF80u;
constexpr float kBlueTint = 0.3f; // how far 染成浅蓝 turns the ghost blocks' colours light blue (GL shader and overlay)
constexpr std::uint32_t kOtherBox = 0xFF9AA8FFu; // the other projections' outlines and names
constexpr std::size_t kMaxCommands = 4000; // the overlay accepts 4096 per module
constexpr std::size_t kMaxPreviewCells = 200'000; // of a structure, that the small model at the top right is made of

/** A file's modification time and size: a change means it was written again. */
struct FileStamp {
  std::filesystem::file_time_type time{};
  std::uintmax_t size = 0;
  bool operator==(const FileStamp &) const = default;
};

std::optional<FileStamp> stampOf(const std::filesystem::path &path) {
  std::error_code ec;
  FileStamp s;
  s.time = std::filesystem::last_write_time(path, ec);
  if (ec) return std::nullopt;
  s.size = std::filesystem::file_size(path, ec);
  if (ec) return std::nullopt;
  return s;
}

struct LoadedFile {
  std::string name;
  std::uint64_t generation = 0; // counts every load, so caches see a reloaded file as new
  std::optional<FileStamp> stamp;
  [[nodiscard]] std::string id() const { return name + "#" + std::to_string(generation); }
  std::shared_ptr<const schematic::McStructure> structure;
  std::int64_t blockCount = 0; // of the structure: counting them takes its time in a large one
  std::string error;
  // Cells with at least one open side, for the preview: x, y, z.
  std::vector<std::array<int, 3>> shell;
  std::vector<std::array<int, 3>> spread; // for the preview when shell does not hold them all: some of them, from everywhere
  // Same, as one bit per structure cell (McStructure::index); empty = treat every block as exposed.
  std::vector<bool> exposed;
  std::vector<bool> layers; // by y: whether it holds a block
};

std::string joinOptions(const std::vector<std::string> &names) {
  std::string out;
  for (const auto &n : names) {
    if (!out.empty()) out += ',';
    std::string clean = n;
    std::replace(clean.begin(), clean.end(), ',', '_');
    out += clean;
  }
  return out;
}

std::optional<int> parseInt(std::string_view v) {
  std::string s(v);
  char *end = nullptr;
  long n = std::strtol(s.c_str(), &end, 10);
  if (end == s.c_str() || *end != '\0') return std::nullopt;
  return int(std::clamp<long>(n, -30'000'000, 30'000'000));
}

bool parseBool(std::string_view v) { return v == "true" || v == "1" || v == "on"; }

std::optional<double> parseFloat(std::string_view v) {
  std::string s(v);
  char *end = nullptr;
  const double d = std::strtod(s.c_str(), &end);
  if (end == s.c_str() || *end != '\0') return std::nullopt;
  return d;
}

class LamiumMod {
public:
  static LamiumMod &instance() {
    static LamiumMod mod;
    return mod;
  }

  LamiumMod() : mSelf(*ll::mod::NativeMod::current()) {}

  [[nodiscard]] ll::mod::NativeMod &getSelf() const { return mSelf; }

  // --- Waypoints -------------------------------------------------------------------------------------------

  [[nodiscard]] std::filesystem::path waypointsFile() const {
    return mHome / "waypoints" / ((mWorldId.empty() ? std::string("_other") : mWorldId) + ".json");
  }

  void saveWaypointsLocked() {
    if (mWorldKnown) saveWaypoints(waypointsFile(), mWp);
  }

  [[nodiscard]] std::filesystem::path figuresFile() const {
    return mHome / "shapes" / ((mWorldId.empty() ? std::string("_other") : mWorldId) + ".json");
  }

  void saveFiguresLocked() {
    if (mWorldKnown) saveFigures(figuresFile(), mFigures);
  }

  /** Menu edits of the selected shape; on the menu's thread. */
  void editFigure(std::string_view key, std::string_view value) {
    std::string note;
    bool menu = false;
    {
      std::lock_guard lock(mMutex);
      if (mFigures.empty()) return;
      mFigSel = std::clamp(mFigSel, 0, int(mFigures.size()) - 1);
      auto &f = mFigures[std::size_t(mFigSel)];
      const auto v = parseInt(value);
      const auto num = [&](int &field, int lo, int hi) {
        if (v) field = std::clamp(*v, lo, hi);
      };
      // The menu may send back what it shows: only a real change rebuilds it.
      if (key == "shSel") {
        const int sel = v ? std::clamp(*v, 0, int(mFigures.size()) - 1) : mFigSel;
        if (sel == mFigSel) return;
        mFigSel = sel;
        menu = true;
      } else if (key == "shName") {
        if (value.empty() || value == f.name) return;
        f.name = std::string(value);
        menu = true;
      } else if (key == "shKind") {
        const auto kind = v ? render::FigureKind(std::clamp(*v, 0, render::kFigureKindCount - 1)) : f.kind;
        menu = kind != f.kind; // its own settings
        f.kind = kind;
      } else if (key == "shRadius") {
        num(f.radius, 1, 128);
      } else if (key == "shHeight") {
        num(f.height, 1, 256);
      } else if (key == "shTop") {
        num(f.topRadius, 0, 128);
      } else if (key == "shHRadius") {
        num(f.heightRadius, 0, 128);
      } else if (key == "shAxis") {
        num(f.axis, 0, 2);
      } else if (key == "shWidth") {
        num(f.width, 1, 256);
      } else if (key == "shDepth") {
        num(f.depth, 1, 256);
      } else if (key == "shSpacing") {
        num(f.spacing, 1, 32);
      } else if (key == "shPlane") {
        num(f.plane, 0, 2);
      } else if (key == "shX") {
        if (v) f.x = *v;
      } else if (key == "shY") {
        if (v) f.y = *v;
      } else if (key == "shZ") {
        if (v) f.z = *v;
      } else if (key == "shStyle") {
        num(f.style, 0, 1);
      } else if (key == "shColor") {
        num(f.color, 0, render::kFigureColorCount - 1);
      } else if (key == "shVisible") {
        f.visible = parseBool(value);
      } else if (key == "shFollow") {
        const bool follow = parseBool(value);
        menu = f.follow && !follow; // its position, where it stopped
        f.follow = follow;
      } else if (key == "shDelete") {
        note = "删除了形状「" + f.name + "」";
        mFigures.erase(mFigures.begin() + mFigSel);
        mFigSel = std::max(0, mFigSel - 1);
        menu = true;
      }
      mFiguresGen++;
      saveFiguresLocked();
    }
    if (menu) mMenuDirty = true;
    if (!note.empty()) notice(note);
  }

  /** Menu edits of the selected waypoint; on the menu's thread. */
  void editWaypoint(std::string_view key, std::string_view value) {
    std::string note;
    {
      std::lock_guard lock(mMutex);
      auto &pts = mWp.points;
      if (key == "clearDeaths") {
        const auto before = pts.size();
        std::erase_if(pts, [](const Waypoint &w) { return w.death; });
        note = "删掉了 " + std::to_string(before - pts.size()) + " 个死亡点";
      } else if (!pts.empty()) {
        mWpSel = std::clamp(mWpSel, 0, int(pts.size()) - 1);
        auto &w = pts[std::size_t(mWpSel)];
        if (key == "wpSel") {
          mWpSel = std::clamp(std::atoi(std::string(value).c_str()), 0, int(pts.size()) - 1);
        } else if (key == "wpName") {
          std::string name(value);
          if (name.empty()) return;
          w.name = name;
        } else if (key == "wpColor") {
          w.color = std::clamp(std::atoi(std::string(value).c_str()), 0, kWaypointColorCount - 1);
        } else if (key == "wpDelete") {
          note = "删除了路标「" + w.name + "」";
          pts.erase(pts.begin() + mWpSel);
          mWpSel = std::max(0, mWpSel - 1);
        }
      }
      saveWaypointsLocked();
    }
    mMenuDirty = true; // names and the selection's fields
    if (!note.empty()) notice(note);
  }

  /**
   * Once a second on the worker: follows the open world (loading its waypoints), records a new death point,
   * removes reached temporary waypoints, and adds or moves one at the player's feet when asked.
   */
  void updateWaypoints() {
    const auto asked = std::chrono::steady_clock::now();
    const auto open = openWorld();
    if (open) {
      mWorldMisses = 0;
      game::server::setWorld(open->opening.empty() ? open->id : open->id + "/" + open->opening, asked);
    } else if (++mWorldMisses >= 5) { // it never works here: each time may be another world, for all we know
      game::server::setWorld("?" + std::to_string(mWorldMisses), asked);
    }
    const std::string worldId = open ? open->id : mWorldId; // could not look this time: as before
    const auto info = game::server::playerInfo();
    const auto cam = game::latestCamera();
    const int seenDimension = mSeenDimension = game::entities::dimension();
    Settings s;
    std::vector<std::string> notes;
    bool menu = false;
    {
      std::lock_guard lock(mMutex);
      s = mSettings;
      const auto was = worldHere();
      if (!mWorldKnown || worldId != mWorldId) {
        mWorldId = worldId;
        mWorldKnown = true;
        mDimension = -1; // of the world before
        mWorldName = worldName(open.value_or(OpenWorld{}));
        mWp = loadWaypoints(waypointsFile());
        mWpSel = 0;
        mFigures = loadFigures(figuresFile());
        mFigSel = 0;
        mFiguresGen++;
        mExtraSel = 0;
        menu = true;
      }
      if (open && !worldId.empty()) mWorldFilesSeen = true;
      // No local world is open, yet one is drawn: a server. Not at once if only the picture says so: the last world's files
      // close a little before that ends.
      const bool server = open && worldId.empty() && cam.valid && !info.valid && !game::server::inLocalWorld() &&
                          (seenDimension >= 0 || !game::screen::outOfWorld());
      if (server) { // only the client knows the dimension there
        if (seenDimension >= 0) mDimension = seenDimension, mServerSeen = 3; // the player is in it
        else if (mServerSeen < 3 && (!mServerSeen || asked - mServerCounted > std::chrono::milliseconds(900)))
          mServerSeen++, mServerCounted = asked;
      } else {
        if (worldId.empty() && (!info.valid || mWorldFilesSeen)) mDimension = -1; // the last tick was in the one just left
        else if (info.valid) mDimension = info.dimension;
        mServerSeen = 0;
      }
      if (worldHere() != was) menu = true; // the button that brings the projection here
      if (mSettings.comeInto(worldHere())) { // what was shown here last time, for what was put down elsewhere since
        const auto &p = mSettings.placement;
        saveSettings(settingsFile(), mSettings);
        notes.push_back("换回了这个世界里的投影：" + p.file + "，" + std::to_string(p.origin.x) + ", " +
                        std::to_string(p.origin.y) + ", " + std::to_string(p.origin.z));
        menu = true;
      }

      if (s.waypoints && s.deathPoints && info.valid && info.died && !worldId.empty()) {
        const std::array<int, 4> key{info.deathX, info.deathY, info.deathZ, info.deathDimension};
        if (!mWp.lastDeath || *mWp.lastDeath != key) {
          Waypoint w;
          const auto now = std::time(nullptr);
          char stamp[32];
          std::strftime(stamp, sizeof(stamp), "%m-%d %H:%M", std::localtime(&now));
          w.name = std::string("死亡点 ") + stamp;
          w.x = info.deathX;
          w.y = info.deathY;
          w.z = info.deathZ;
          w.dimension = info.deathDimension;
          w.color = 5;
          w.death = true;
          w.temporary = s.deathTemporary;
          w.armed = false;
          mWp.points.push_back(w);
          mWp.lastDeath = key;
          mWpSel = int(mWp.points.size()) - 1;
          saveWaypointsLocked();
          notes.push_back("记下了死亡点：" + std::to_string(w.x) + ", " + std::to_string(w.y) + ", " +
                          std::to_string(w.z));
          menu = true;
        }
      }

      if (cam.valid) {
        const auto f = feetBlock(cam);
        const int fx = f.x, fy = f.y + 1, fz = f.z; // the block the feet are in
        bool changed = false;
        for (auto it = mWp.points.begin(); it != mWp.points.end();) {
          if (!it->temporary || (it->dimension >= 0 && mDimension >= 0 && it->dimension != mDimension)) {
            ++it;
            continue;
          }
          const double d = std::hypot(double(it->x - fx), double(it->y - fy), double(it->z - fz));
          if (!it->armed && d > 8) {
            it->armed = true;
            changed = true;
          }
          if (it->armed && d < 3) {
            notes.push_back("到达「" + it->name + "」，已删除");
            it = mWp.points.erase(it);
            changed = menu = true;
            continue;
          }
          ++it;
        }
        if (mAddWaypoint.exchange(false)) {
          Waypoint w;
          w.name = "路标 " + std::to_string(mWp.points.size() + 1);
          w.x = fx;
          w.y = fy;
          w.z = fz;
          w.dimension = mDimension;
          w.color = int(mWp.points.size()) % (kWaypointColorCount - 1); // red is for death points
          mWp.points.push_back(w);
          mWpSel = int(mWp.points.size()) - 1;
          notes.push_back("加了路标「" + w.name + "」：" + std::to_string(fx) + ", " + std::to_string(fy) + ", " +
                          std::to_string(fz) + "（可以在菜单「路标」里改名）");
          changed = menu = true;
        }
        if (mWpMoveHere.exchange(false) && !mWp.points.empty()) {
          auto &w = mWp.points[std::size_t(std::clamp(mWpSel, 0, int(mWp.points.size()) - 1))];
          w.x = fx;
          w.y = fy;
          w.z = fz;
          w.dimension = mDimension;
          notes.push_back("「" + w.name + "」移到了 " + std::to_string(fx) + ", " + std::to_string(fy) + ", " +
                          std::to_string(fz));
          changed = true;
        }
        if (changed) saveWaypointsLocked();
        if (mAddFigure.exchange(false)) {
          render::Figure f;
          f.name = "形状 " + std::to_string(mFigures.size() + 1);
          f.kind = render::FigureKind::Circle;
          f.radius = 8;
          f.x = fx;
          f.y = fy;
          f.z = fz;
          f.dimension = mDimension;
          f.color = int(mFigures.size()) % render::kFigureColorCount;
          mFigures.push_back(f);
          mFigSel = int(mFigures.size()) - 1;
          mFiguresGen++;
          saveFiguresLocked();
          notes.push_back("在脚下加了「" + f.name + "」：半径 8 的圆（在菜单「形状」里改类型和大小）");
          menu = true;
        }
        if (mFigMoveHere.exchange(false) && !mFigures.empty()) {
          auto &f = mFigures[std::size_t(std::clamp(mFigSel, 0, int(mFigures.size()) - 1))];
          f.x = fx;
          f.y = fy;
          f.z = fz;
          f.dimension = mDimension;
          mFiguresGen++;
          saveFiguresLocked();
          notes.push_back("「" + f.name + "」移到了 " + std::to_string(fx) + ", " + std::to_string(fy) + ", " +
                          std::to_string(fz));
          menu = true;
        }
      } else {
        const bool add = mAddWaypoint.exchange(false), move = mWpMoveHere.exchange(false);
        const bool addFigure = mAddFigure.exchange(false), moveFigure = mFigMoveHere.exchange(false);
        if (add || move) notes.push_back("还没拿到相机位置，没法加路标");
        if (addFigure || moveFigure) notes.push_back("还没拿到相机位置，没法放形状");
      }
    }
    if (menu) mMenuDirty = true;
    for (auto &n : notes) notice(std::move(n));
  }

  void drawWaypoints(std::vector<DrawCommand> &out, const Settings &s, const game::CameraState &cam, float W,
                     float H) {
    std::vector<Waypoint> pts;
    int dim;
    {
      std::lock_guard lock(mMutex);
      pts = mWp.points;
      dim = mDimension;
    }
    if (pts.empty()) return;
    render::Camera c;
    c.eye = {cam.position[0], cam.position[1], cam.position[2]};
    c.useForward = true;
    const double flip = s.flipForward ? -1.0 : 1.0;
    c.forward = {cam.forward[0] * flip, cam.forward[1] * flip, cam.forward[2] * flip};
    if (cam.fov > 0 && s.fovSource != 1) {
      c.fovYDeg = cam.fov > 3.2f ? cam.fov : float(cam.fov * 180.0 / 3.14159265358979);
      c.fovHorizontal = false;
    } else {
      c.fovYDeg = s.fovY;
      c.fovHorizontal = s.fovHorizontal;
    }
    c.width = W;
    c.height = H;
    render::Projector proj(c);
    const double fl = std::sqrt(c.forward.x * c.forward.x + c.forward.y * c.forward.y + c.forward.z * c.forward.z);
    const render::Vec3 fwd{c.forward.x / fl, c.forward.y / fl, c.forward.z / fl};

    for (const auto &w : pts) {
      if (w.dimension >= 0 && dim >= 0 && w.dimension != dim) continue;
      const render::Vec3 at{w.x + 0.5, w.y + 1.0, w.z + 0.5};
      const render::Vec3 d{at.x - c.eye.x, at.y - c.eye.y, at.z - c.eye.z};
      const double dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
      const auto color = kWaypointColors[std::clamp(w.color, 0, kWaypointColorCount - 1)];
      char label[160];
      std::snprintf(label, sizeof(label), "%s  %.0fm", w.name.c_str(), dist);
      // Behind the camera: mirror through the view plane, which keeps the side it is on.
      const double depth = d.x * fwd.x + d.y * fwd.y + d.z * fwd.z;
      render::Vec3 q = at;
      if (depth < 0.1) {
        const double k = 0.1 - 2 * depth;
        q = {at.x + fwd.x * k, at.y + fwd.y * k, at.z + fwd.z * k};
      }
      const auto pt = proj.point(q);
      if (!pt) continue;
      float sx = (*pt)[0], sy = (*pt)[1];
      const bool inside = depth >= 0.1 && sx >= 0 && sx <= W && sy >= 0 && sy <= H;
      if (!inside) { // a small arrow at the screen edge, toward the waypoint
        const float cx = W / 2, cy = H / 2, m = 48;
        float dx = sx - cx, dy = sy - cy;
        if (std::abs(dx) < 1e-3f && std::abs(dy) < 1e-3f) dy = 1;
        const float t = std::min((cx - m) / std::max(std::abs(dx), 1e-3f), (cy - m) / std::max(std::abs(dy), 1e-3f));
        sx = cx + dx * t;
        sy = cy + dy * t;
        const float len = std::hypot(dx, dy), ux = dx / len, uy = dy / len;
        const float tipX = sx + ux * 14, tipY = sy + uy * 14;
        line(out, {sx - uy * 9, sy + ux * 9, tipX, tipY}, color, 3);
        line(out, {sx + uy * 9, sy - ux * 9, tipX, tipY}, color, 3);
        const float tw = textWidth(label, 18);
        text(out, std::clamp(sx - tw / 2, 8.0f, W - tw - 8), sy + (uy > 0 ? -34 : 16), label, color, 18);
        continue;
      }
      // A beam from the block up, a marker, and the name with the distance.
      if (auto l = proj.segment({at.x, w.y + 0.0, at.z}, {at.x, w.y + 3.0, at.z})) line(out, *l, color, 2);
      const float r = std::clamp(float(600.0 / std::max(dist, 1.0)), 7.0f, 16.0f);
      if (w.death) {
        line(out, {sx - r, sy - r, sx + r, sy + r}, color, 4);
        line(out, {sx - r, sy + r, sx + r, sy - r}, color, 4);
      } else {
        line(out, {sx, sy - r, sx + r, sy}, color, 3);
        line(out, {sx + r, sy, sx, sy + r}, color, 3);
        line(out, {sx, sy + r, sx - r, sy}, color, 3);
        line(out, {sx - r, sy, sx, sy - r}, color, 3);
      }
      const float tw = textWidth(label, 20);
      text(out, sx - tw / 2, sy - r - 30, label, color, 20);
    }
  }

  bool load() {
    std::error_code ec;
    game::textbox::setJavaVm(mSelf.getJavaVM());
    mHome = findHome();
    std::filesystem::create_directories(schematicsDir(), ec);
    migrateOldFolder();
    if (ec) mSelf.getLogger().warn("Cannot create {}: {}", schematicsDir().string(), ec.message());
    std::lock_guard lock(mMutex);
    mSettings = loadSettings(settingsFile());
    applyFovSource(mSettings);
    if (std::filesystem::exists(glMarkerFile(), ec)) { // the game died while 3D drawing was starting
      std::filesystem::remove(glMarkerFile(), ec);
      if (mSettings.gl3d) {
        mSettings.gl3d = false;
        saveSettings(settingsFile(), mSettings);
        mGlCrashed = true;
        mSelf.getLogger().warn("3D drawing was on when the game stopped last time: switched off");
      }
    }
    if (std::filesystem::exists(uiMarkerFile(), ec)) { // the game died while TechKi's own drawing was starting
      std::filesystem::remove(uiMarkerFile(), ec);
      if (mSettings.ownUi) {
        mSettings.ownUi = false;
        saveSettings(settingsFile(), mSettings);
        mUiCrashed = true;
        mSelf.getLogger().warn("Own drawing was starting when the game stopped last time: the launcher's overlay is used");
      }
    }
    applyUiSettings(mSettings);
    game::setTextureImportDir(texturesDir());
    mSelf.getLogger().info("Loaded settings; schematics folder: {}", schematicsDir().string());
    if (const auto wrong = game::wrongPackage(); !wrong.empty()) {
      mSelf.getLogger().warn("{}", wrong); // 屏幕上也写着（wrongPackageFrame）；一个游戏钩子都不装
    } else if (mSettings.soul) { // 和单独的灵魂出窍模组一样在加载时挂好，游戏还没开始跑这些函数
      std::string status;
      game::soulcam::install(status);
      mSelf.getLogger().info("Soul: {}", status);
    }
    return true;
  }

  bool enable() {
    scanFiles();
    // Nothing goes into the launcher's module list here: the worker draws the menu, the floating ball and the
    // switches itself once the frame swap is hooked, and registers with the launcher only when it cannot.
    {
      std::lock_guard lock(mPanelMutex);
      mPanel.setTitle("TechKi", versionLabel());
    }
    static std::once_flag inputOnce; // the launcher keeps callbacks for good: once, even if enabled again
    std::call_once(inputOnce, [] {
      pl::input::registerTouchCallback([](const pl::input::TouchEvent &e) {
        return game::guarded("触摸", false, [&] { return instance().uiTouch(e); });
      });
      pl::input::registerTextInputCallback([](const pl::input::TextInputEvent &e) {
        return game::guarded("打字", false, [&] { return instance().panelText(e.text); });
      });
      pl::input::registerKeyCallback([](const pl::input::KeyEvent &e) {
        return game::guarded("按键", false, [&] { return instance().panelKey(e); });
      });
    });
    static std::once_flag exitOnce;
    std::call_once(exitOnce, [] { std::atexit([] { instance().mWorker.stopAtExit(); }); });
    mWorker.start([this] { workerLoop(); });
    mSelf.getLogger().info("Enabled");
    return true;
  }

  bool disable() {
    mWorker.stop();
    if (mEntityLoader.joinable()) mEntityLoader.join();
    if (mExportThread.joinable()) mExportThread.join();
    if (mKeyboardOn) { // the worker is done: its fields are this thread's now
      if (mKeyboardOwn)
        game::textbox::hide();
      else
        pl::input::hideKeyboard();
      mKeyboardOn = false;
    }
    pl::modmenu::unregisterButton(kSwitchId);
    pl::modmenu::unregisterModule(kSwitchModule);
    pl::modmenu::unregisterButton(kMatSwitchId);
    pl::modmenu::unregisterModule(kMatSwitchModule);
    pl::modmenu::unregisterButton(kSweepId);
    pl::modmenu::unregisterModule(kSweepModule);
    {
      std::lock_guard lock(mPanelMutex);
      mPanel.setOpen(false);
      mPanelOpen = false;
      closeBoxTip();
    }
    mPanelShown = false;
    pl::modmenu::unregisterButton(kBallId);
    pl::modmenu::unregisterModule(kBallModule);
    game::easy::setSweep(false, false);
    pl::modmenu::unregisterModule(kModuleId);
    mMenuPages = false;
    game::overlay::submit(game::overlay::kLayerHud, {});
    game::overlay::submit(game::overlay::kLayerUi, {});
    setUiMarker(false);
    mUi = Ui::Pending; // enabled again: decided again
    mUiFontsTried = false;
    mSelf.getLogger().info("Disabled");
    return true;
  }

  bool unload() {
    std::lock_guard lock(mMutex);
    saveSettings(settingsFile(), mSettings);
    return true;
  }

private:
  ll::mod::NativeMod &mSelf;
  std::mutex mMutex; // guards everything below
  Settings mSettings;
  std::vector<std::string> mFiles;
  std::shared_ptr<LoadedFile> mLoaded;
  std::uint64_t mLoadGeneration = 0;            // worker thread only
  std::optional<FileStamp> mPendingStamp;       // hot reload: the shown file's new stamp, seen once (worker only)
  std::unordered_set<std::string> mOthersNoted;  // hot reload: files that are not structures, noted once (worker only)
  std::atomic_bool mModuleOn{true};
  std::atomic_bool mRescan{false};
  bool mMenuPages = false; // registered, with its category pages (registerMenu: enable, then the worker only)
  std::atomic_bool mMenuDirty{false};       // re-register the menu (layer changed by a button, new height)
  std::mutex mPanelMutex;                    // guards mPanel: touches and the ball come on the launcher's threads
  ui::Panel mPanel;                          // TechKi's own menu, opened by the floating ball
  std::atomic_bool mPanelOpen{false};        // mirrors mPanel.isOpen(): touches pass by without the lock while shut
  struct TouchDown {
    float x = 0, y = 0; // frame pixels
    std::chrono::steady_clock::time_point at{};
  } mLastDown; // under mPanelMutex: the last finger down, wherever it was
  struct BoxTip {
    bool shown = false;
    bool inScreen = false;              // the game was seen with a screen open since
    float x = 0, y = 0, w = 0, h = 0;   // on the screen, frame pixels
    std::chrono::steady_clock::time_point until{}; // while it was not
    ui::Fingers fingers;
  } mBoxTip; // under mPanelMutex: what the shulker box just tapped holds
  bool mPanelShown = false;                              // worker only
  std::atomic_bool mMenuAllNow{false}, mMenuHintsNow{false}; // what panelContent last read: the menu's view
  bool mKeyboardOn = false, mKeyboardOwn = false;        // worker only: the keyboard shown, by the hidden text box
  unsigned mKeyboardAsks = 0;                            // worker only
  std::string mImeText;                                  // worker only: what the hidden text box holds
  std::chrono::steady_clock::time_point mPanelRefresh{}; // worker only: when to read the settings again
  std::atomic_int mLayerMax{383};           // top layer of the loaded structure, for the slider
  std::atomic_bool mMatModuleOn{true};      // the materials switch's module is on: the switch decides
  std::atomic_bool mMatSwitchOn{false};
  std::atomic_bool mMoveHere{false};
  std::atomic_bool mMoveSaved{false}; // the projection to where its file was saved (the worker has the structure)
  std::atomic_bool mPasteRequest{false}, mPasteStop{false}, mPasteUndo{false};
  std::atomic_int mErrorSel{0}; // the error list's marked entry, among the nearest
  std::shared_ptr<const game::server::ErrorScan> mErrorScan;
  std::string mErrorScanKey;
  std::shared_ptr<const game::server::ErrorReport> mErrorNearFrom;
  int mErrorNearAt[3] = {0, 0, 0};
  std::vector<game::server::ErrorCell> mErrorNear; // the nearest few of the report
  // Cells the server found fixed since the report (pos -> server tick): off the list and the totals until a pass
  // that started later sees them; and the latest reading of the watched cells.
  std::unordered_map<std::uint64_t, std::uint64_t> mErrorFixed;
  std::unordered_map<std::uint64_t, game::server::ErrorCell> mErrorLiveCells;
  std::shared_ptr<const game::server::DataAsk> mDataAsk; // the cell looked at, asked about last
  std::string mDataKey;
  bool mDataWanted = false; // in this frame
  std::uint64_t mErrorFixedGen = 0, mErrorNearGen = ~0ull, mErrorLiveTick = ~0ull, mErrorAdjustGen = ~0ull;
  std::shared_ptr<const game::server::ErrorReport> mErrorFixedFor, mErrorAdjustFor;
  std::size_t mErrorAdjust[4] = {0, 0, 0, 0}; // fixed cells of the report: missing, wrong block, wrong state, extra
  std::vector<game::server::ErrorCell> mErrorWatch; // what the server reads every tick
  std::atomic_int mReplaceAsk{0}; // 1 replace the aimed block with the held one, 2 undo the last, 3 undo all
  // 保存选区 / 漏斗计数器: what the server is asked to look at; a save asked for, the one going on
  static constexpr int kLookCorner1 = 1, kLookCorner2 = 2, kLookHopper = 3;
  std::atomic<long long> mServerWantedUntil{0}; // ms: the server side stays on until then (a look asked for)
  std::atomic_bool mSaveRequest{false};
  std::atomic_bool mSelectProjection{false}; // the selection to the projection's box (the worker has the structure)
  std::atomic_int mSelHere{0};               // corner 1 or 2 to where the player is
  std::set<std::string> mRoundFailures; // worker: what roundFailed said already
  bool mSaving = false; // worker
  bool mSaveTheirs = false; // of someone else's server: by what the client sees
  std::string mSaveWorld;                             // the world it is of
  std::chrono::steady_clock::time_point mSaveSeen{};  // when the game last ran
  std::uint64_t mSaveGen = 0;
  std::string mSaveFileName;
  std::filesystem::path mSaveFolder;                   // several pieces: where they go
  std::size_t mSaveWritten = 0, mSaveBlockEntities = 0, mSavePalette = 0; // files written for this save, …
  std::string mSaveLastName, mSaveLastSize;
  std::unique_ptr<schematic::SgpkWriter> mSgpk; // saving as .sgpk: the pieces go into it as they come
  std::filesystem::path mSgpkPath;
  std::uint64_t mSaveBytes = 0; // .sgpk: the file's size
  std::optional<game::server::SaveBox> mSavePieceBox; // the piece being saved, drawn while there are several
  std::chrono::steady_clock::time_point mSaveNoteAt{};
  std::atomic<std::int64_t> mUndoArmedUntil{0};
  std::atomic<std::int64_t> mPasteArmedUntil{0}; // steady clock ms: a second press before this pastes
  std::atomic_bool mPasteShown{false};           // show the paste progress in the panel
  // Block objects for mExpected (worker thread): 0 = the game has no such block.
  game::server::Blocks mHandlesFrom;
  std::string mHandlesKey;
  std::vector<std::uintptr_t> mHandles;
  std::uintptr_t mWaterHandle = 0; // the game's still water: the second layer of bubble columns
  std::size_t mInexact = 0, mUnknown = 0;
  std::string mInexactNote, mUnknownNote; // an example of each: "unpowered_repeater 的 direction"
  std::string mEntitySummary, mEntitySummaryFor; // the panel's entity line, and the LoadedFile::id() it is for
  // 3D entities: the models being read (own thread), and the mesh drawn.
  std::thread mEntityLoader;
  std::atomic_bool mEntityLoading{false};
  std::vector<std::string> mEntityIds; // Bedrock ids of the structure's entities
  std::string mEntityIdsFor;
  std::chrono::steady_clock::time_point mEntityNextLoad{};
  std::shared_ptr<const game::ghostgl::Mesh> mEntityScene;
  std::uint64_t mEntityKey = 0;
  std::chrono::steady_clock::time_point mNextPlan{};
  std::chrono::steady_clock::time_point mNextStock{};
  bool mStocking = false;
  std::string mStockKey; // mExpectedKey the building items are for
  std::shared_ptr<const std::unordered_set<std::string>> mStockBuilding;
  std::vector<std::string> mHandItems; // what the printer that taps like a hand puts down next, at most 8 kinds
  bool mPlanned = false;
  // 轻松放置：交给钩子的投影是按什么做的；worker thread only.
  std::string mEasyKey;
  bool mEasyPlanned = false;
  // 准星对着时轻松放置会放的格子（调色板序号）；每帧算。
  std::optional<std::pair<schematic::Vec3i, int>> mEasyPreview;
  std::atomic_bool mDump{false};
  std::atomic_bool mExporting{false}; // 「导出游戏文件」在复制
  std::thread mExportThread;
  std::atomic_bool mSwitchModuleOn{true}; // the switch's module is on: the switch decides visibility
  std::atomic_bool mSweepModuleOn{true};  // the 扫放 switch is on screen
  std::atomic_bool mBallModuleOn{true};   // the floating ball is on screen
  // Who draws the menu, the ball, the switches and the HUD: TechKi itself (game/Overlay, nothing in the launcher's
  // module list) or, when that cannot work, the launcher's overlay with TechKi's modules in its list.
  enum class Ui { Pending, Own, Launcher };
  std::atomic<Ui> mUi{Ui::Pending};
  bool mUiCrashed = false;                  // load(): the last start died while the own drawing began
  ui::Floaters mFloaters;                   // the ball and the switches (own drawing); mPanelMutex
  std::atomic<float> mTouchScale{1.0f};     // touch pixels to frame pixels
  std::atomic<float> mHudScale{1.0f};       // the HUD's units (the launcher overlay's) to frame pixels
  // Worker only: starting the own drawing.
  std::chrono::steady_clock::time_point mUiTry{}, mUiSince{};
  int mUiWatch = 0; // 0 nothing drawn yet, 1 first frames (marker on), 2 fine
  std::uint64_t mUiWatchFrom = 0;
  bool mUiFontsTried = false;
  std::atomic_bool mSweepOn{false};       // ... and lit
  bool mSweepWas = false;                 // worker: last state, for the notice
  bool mSweepCells = false;               // cells handed to Easy Place
  std::chrono::steady_clock::time_point mNextSweep{};
  std::atomic_bool mSwitchOn{false};       // the on-screen switch is lit (starts off, as the launcher shows it)
  std::atomic_int mSwitchChanged{-1};      // last change for the notice: 0 / 1
  // Bill of materials for the current file and layer settings; worker thread only.
  std::string mMatKey;
  std::vector<schematic::MaterialLine> mMaterials;
  std::int64_t mMatTotal = 0;
  // Checking the world against the structure; worker thread only.
  struct Check {
    int x, y, z;          // world position
    std::int32_t palette; // structure palette index
    bool exposed;         // outer cell of the structure
    schematic::CellStatus status;
    bool worldSolid;      // the world has a real block here (not air, liquid or grass)
    std::int32_t water = -1; // palette index of the water in the block (waterlogged), else -1
    bool needWater = false;  // the block is right but its water is not there yet
    schematic::easy::Sight sight{}; // how much of the cell the world's block takes, for someone looking past it
    // Missing, but some of it is there (one slab of a double slab): the world's block
    const game::BlockInfo *part = nullptr;
    // There, but standing otherwise than in the projection (turned, a door opened): the world's block, and a door's other half
    const game::BlockInfo *real = nullptr, *realHalf = nullptr;
  };
  /** render::standsOtherwise with the world's block. other: its other half, for doors. */
  static bool standsOtherwise(const schematic::BlockSpec &want, const game::BlockInfo &have, const game::BlockInfo *other = nullptr) {
    return render::hasStances(want.name) &&
           render::standsOtherwise(render::asSeen(have.name, have.states, other ? &other->states : nullptr), want);
  }
  /** Sets c.real for a block that is there. have: the world's; other: its other half, for doors; stands: without one, whether it standsOtherwise. */
  static void noteReal(Check &c, const schematic::BlockSpec &want, const game::BlockInfo &have, const game::BlockInfo *other,
                       bool stands) {
    c.real = c.realHalf = nullptr;
    if (c.status != schematic::CellStatus::WrongState &&
        (c.status != schematic::CellStatus::Correct || !(other ? standsOtherwise(want, have, other) : stands)))
      return;
    c.real = &have, c.realHalf = other;
  }
  static render::Shape realShape(const Check &c) {
    return render::seenShape(render::asSeen(c.real->name, c.real->states, c.realHalf ? &c.realHalf->states : nullptr));
  }
  /** How a block that is there looks, for the pieces of the mesh: the same number as long as it stands the same. */
  static std::uint64_t realLook(const Check &c) {
    return (reinterpret_cast<std::uintptr_t>(c.real) * 31 ^ reinterpret_cast<std::uintptr_t>(c.realHalf)) | 1ull << 62;
  }
  /** Whether such a block hides what is behind it though it is no whole cube: not flowers, torches or water. */
  static bool hidesInPart(const schematic::BlockSpec &b) {
    return render::fillOf(b) == render::Fill::Part && schematic::liquidFamily(b.name).empty() && b.name != "minecraft:barrier" &&
           b.name != "minecraft:bubble_column"; // these two are not seen
  }
  std::string mQueryKey, mExpectedKey;
  std::vector<schematic::BlockSpec> mExpected; // palette with the placement's states
  // The structure's palette with the blocks replaced (Settings::replaced), not turned; for mPaletteFor
  std::vector<schematic::BlockSpec> mPalette;
  const schematic::McStructure *mPaletteFor = nullptr;
  bool mReplaced = false; // some palette entry is replaced
  std::vector<Check> mChecks;                  // cells near the camera
  std::vector<Check> mCells;                   // the same, not classified yet (rebuilt when the camera moves a block)
  game::CellList mPlaces;                      // where each is, in mCells and mChecks
  // 完整结构 and the structure (its shown layers) no bigger than this: all of it read, not only near the camera
  static constexpr std::int64_t kReadAllCells = 60'000;
  bool mReadAll = false;
  // Farther from the camera than this (from another world, say) nothing of the structure is read or drawn but its box
  static constexpr double kSeenWithin = 2000;
  bool mInSight = true;
  // Otherwise the structure's outer blocks, placed (drawn past the cells near the camera): the nearest, at most this many
  static constexpr std::size_t kMaxFarCells = 60'000;
  std::vector<render::MeshCell> mFarCells, mFarNext; // shown; being read
  enum class Far : std::uint8_t { Missing, Built, Other };
  std::vector<Far> mFarStates;                 // of each shown
  std::uint64_t mFarShown = 0, mFarList = 0;   // the reader's numbers for the two lists; 0: nothing is being read
  std::string mFarKey;
  bool mFarCut = false;                        // there are more: chosen again as the camera moves
  schematic::Vec3i mFarAt;                     // where it was then, in steps of 16 blocks
  game::FarBlocks mFarRead;                    // the last one read to the end
  std::uint64_t mFarGen = 0, mSceneFar = 0;    // counts the changes of what is shown; as of when the 3D mesh was looked at
  std::array<std::pair<std::string, render::PreviewModel>, 3> mPreviewModels; // of what, for how much room (see drawPreview)
  // Where the boxes on the screen were in the last frame, so that those of the next keep clear of each other.
  float mLeftBottom = 0;      // the end of those at the left edge
  float mRightFrom = 0;       // where those at the right edge begin (0: none there)
  float mBelowErrors = 0;     // how much of the right edge comes below the error list
  bool mRightCrowded = false; // more there than fits: the preview is smaller
  std::vector<DrawCommand> mWorldMarks; // what the boxes of this frame point at in the world
  std::string mCellsKey, mCompareKey;
  bool mClassified = false;
  std::uint64_t mChecksGen = 0; // counts the times mChecks was redone
  std::uint64_t mSceneChecks = ~0ull; // mChecksGen the 3D ghost mesh was last looked at with
  struct GhostCell {
    int x, y, z;
    std::int64_t d2; // from the camera, squared: a structure shown whole may be anywhere in the world
    int priority;    // 0 drawn first
    std::uint32_t color;
    int palette;
  };
  std::vector<GhostCell> mCand; // cells to outline or draw as ghosts, in drawing order, before the view's culling
  std::uint64_t mCandChecks = ~0ull;
  int mCandAt[3] = {0, 0, 0};
  std::uint64_t mSceneTextures = ~0ull;
  std::shared_ptr<const game::BlockSnapshot> mUsedSnap, mUsedWater, mUsedNear;
  bool mUsedShowExtra = false, mUsedAlert = false;
  std::uint64_t mUsedPlaced = 0; // the just-placed cells the last classification hid
  struct Compared {
    schematic::CellStatus status;
    bool solid;  // Check::worldSolid
    schematic::easy::Sight sight; // Check::sight
    bool part;   // Check::part
    bool grows;  // not wrong if a plant of the projection grew there: grewIn()
    bool stands; // standsOtherwise()
  };
  std::unordered_map<std::uint64_t, Compared> mCompared;
  std::unordered_map<const game::BlockInfo *, bool> mCovers; // covers(), kept as long
  std::vector<std::optional<render::Shape>> mShapes; // ghost block shapes by palette index, placed
  std::string mShapesKey;                            // mExpectedKey they were made for
  render::GhostSections mGhosts;                     // 3D: the missing blocks as the GL renderer draws them
  bool mGhostsShown = false;                         // it has them, or there are none
  std::shared_ptr<const game::ghostgl::HelperMesh> mHelpers; // chunk borders and redstone numbers, drawn by GL
  struct HelperKey {
    std::shared_ptr<const void> power, surface, signals; // kept: a new reading may not come to the address of these
    bool hideZero = false;
    bool operator==(const HelperKey &) const = default;
  } mHelperKey;
  std::shared_ptr<const game::ghostgl::Atlas> mAtlas;
  std::string mAtlasKey;
  std::atomic_int mTextureGen{0};                    // goes up when the textures are read again
  int mTexturesRead = 0;                             // (worker) how often that was asked for
  int mNamesRead = -1;                               // (worker) the mTextureGen the game's own names were read at
  std::filesystem::path mHome; // schematics, textures and settings (set in load)
  // Waypoints, under mMutex: the open world's list, the selected one, the player's dimension.
  std::string mWorldId;
  bool mWorldKnown = false;
  bool mWorldFilesSeen = false; // a world's files were found open once: when none are, no world of this device is open
  int mWorldMisses = 0; // times in a row it could not be looked up
  std::string mWorldName;
  WorldWaypoints mWp;
  int mWpSel = 0;
  int mExtraSel = 0; // 多个投影: the one picked in the menu (under mMutex)
  int mDimension = -1;
  int mServerSeen = 0;        // seconds a world was drawn while none of this device's was open, at most 3
  std::chrono::steady_clock::time_point mServerCounted; // when it last went up
  static constexpr std::int64_t kBoxTallyMs = 12000;
  std::atomic<std::int64_t> mBoxTallyUntil{0}; // steadyMs() until which the counts of the entity boxes are told; 0: not
  std::int64_t mBoxTallyNext = 0;              // the worker's
  static std::int64_t steadyMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }
  int mSeenDimension = -1;    // entities::dimension() when the open world was last looked at (worker thread)
  std::string mElsewhereWhy;  // whyElsewhere() in this round (worker thread)
  bool mSelectionHere = true; // selectionHere() in this round (worker thread)
  std::string mElsewhereTold; // the last projection that was said to be elsewhere, and where that was said
  bool mObserversQuiet = false; // 放置时侦测器不触发: on for the projection now (worker thread)
  std::atomic_bool mElsewhere{false}; // the projection was put down in another world or dimension than the player is in
  std::atomic_bool mAddWaypoint{false};
  std::atomic_bool mWpMoveHere{false};
  // Shapes, under mMutex: the open world's, the selected one, a count bumped with each change.
  std::vector<render::Figure> mFigures;
  int mFigSel = 0;
  std::uint64_t mFiguresGen = 1;
  std::atomic_bool mAutoAttack{false}; // auto attack: for this session only
  std::atomic_bool mHoldAttack{false}, mAutoUse{false}; // for this session only
  std::atomic_bool mAddFigure{false};
  std::atomic_bool mFigMoveHere{false};
  // The shapes' mesh (worker thread): what it was built from.
  std::shared_ptr<const game::ghostgl::ShapeMesh> mFigureMesh;
  std::uint64_t mFigureMeshGen = 0;
  int mFigureMeshDim = -2;
  std::string mFigureSkipped;
  bool mFiguresWanted = false;
  std::string mMigrateNote; // what the search for the old mod folders found (set in load)
  std::atomic_bool mOldModPresent{false};            // an old version (BedrockHolo, LitematicBE or Lamium Projection) is still installed
  std::atomic_bool mGlCrashed{false};                // 3D drawing was switched off after a crash
  std::unordered_map<std::string, std::vector<std::string>> mChoiceLabels; // menu choices: key -> labels; mMutex
  std::array<int, 6> mCounts{};                // by CellStatus
  std::unordered_map<std::string, std::int64_t> mMissingNear; // item name -> missing or wrong nearby
  std::unordered_set<std::uint64_t> mNeedWater;
  // 报错模式: each cell's status in the last read pass, and the mistakes seen since; worker thread only.
  struct Alert {
    int x, y, z;
    std::string text;
    std::chrono::steady_clock::time_point at;
  };
  std::unordered_map<std::uint64_t, schematic::CellStatus> mLastStatus;
  std::shared_ptr<const game::BlockSnapshot> mAlertSnap; // the pass mLastStatus is from
  std::string mAlertKey;                                 // the projection and place mLastStatus is about
  std::vector<Alert> mAlerts;               // packPos of the blocks still without their water
  std::unordered_map<std::string, std::string> mIcons;        // item or block -> image id ("" = none)
  std::chrono::steady_clock::time_point mIconMissesAt{};      // when the "" entries were made
  int mIconBudget = 0;                                        // new textures loaded per frame
  bool mAutoDumped = false; // worker thread only
  std::string mLastDump;                                      // guarded by mMutex
  std::string mNotice; // short message shown on screen, guarded by mMutex
  std::chrono::steady_clock::time_point mNoticeUntil{};
  Worker mWorker;

  /**
   * The mod was called Lamium Projection, then LitematicBE, then BedrockHolo, and LeviLauncher keeps each mod in
   * its own folder. Returns 3 for a BedrockHolo folder, 2 for a LitematicBE one, 1 for a Lamium Projection one, 0 for
   * anything else.
   */
  static int oldModRank(const std::filesystem::path &dir) {
    std::error_code ec;
    std::ifstream in(dir / "manifest.json");
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (std::filesystem::exists(dir / "libbedrockholo.so", ec) || text.find("\"BedrockHolo\"") != std::string::npos)
      return 3;
    if (std::filesystem::exists(dir / "liblitematicbe.so", ec) || text.find("\"LitematicBE\"") != std::string::npos)
      return 2;
    if (std::filesystem::exists(dir / "liblamium_projection.so", ec) ||
        text.find("\"Lamium Projection\"") != std::string::npos)
      return 1;
    return 0;
  }

  /** How many structure files are under dir (stops counting at limit). */
  static int countSchematics(const std::filesystem::path &dir, int limit = 100000) {
    std::error_code ec;
    int n = 0;
    for (auto it = std::filesystem::recursive_directory_iterator(dir, ec); !ec && it != decltype(it){} && n < limit;
         it.increment(ec))
      if (it->is_regular_file(ec) && schematic::looksLikeStructure(it->path())) n++;
    return n;
  }

  /**
   * Where the schematics, textures and settings live: <launcher media folder>/TechKi, outside the mod's own
   * folder, which LeviLauncher replaces whole when the mod is imported again. Falls back to the mod's data folder.
   * The first start after the rename moves the old BedrockHolo folder there whole (or keeps using it if it cannot).
   */
  std::filesystem::path findHome() const {
    namespace fs = std::filesystem;
    std::error_code ec;
    for (auto p = mSelf.getModDir(); !p.empty() && p != p.parent_path(); p = p.parent_path())
      if (p.parent_path().filename() == "media") { // .../Android/media/org.levimc.launcher
        auto home = p / "TechKi";
        if (const auto old = p / "BedrockHolo"; !fs::exists(home, ec) && fs::is_directory(old, ec)) {
          fs::rename(old, home, ec);
          if (ec) home = old;
        }
        if (fs::create_directories(home / "schematics", ec); fs::is_directory(home / "schematics", ec)) return home;
        break;
      }
    // A launcher that keeps its mods inside the app (not under Android/media): the media folder by package name,
    // where a file manager can put files.
    std::string package;
    if (std::ifstream cmd("/proc/self/cmdline", std::ios::binary); cmd) std::getline(cmd, package, '\0');
    if (const auto colon = package.find(':'); colon != std::string::npos) package.resize(colon);
    if (!package.empty() && package.find('/') == std::string::npos)
      for (const char *storage : {"/storage/emulated/0", "/sdcard"}) {
        const auto media = fs::path(storage) / "Android" / "media" / package;
        if (!fs::is_directory(media, ec)) continue;
        const auto home = media / "TechKi";
        if (fs::create_directories(home / "schematics", ec); fs::is_directory(home / "schematics", ec)) return home;
      }
    return mSelf.getDataDir();
  }

  /**
   * Copies schematics, textures and settings into the home folder from where earlier versions kept them: this mod's
   * own folder, then an old version's folder (LitematicBE before Lamium Projection), first among this game
   * version's mods, then the other versions'. Each kind is copied only while the home folder has none, so this
   * keeps trying at every start; it only copies and never deletes.
   */
  void migrateOldFolder() {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto root = mSelf.getModDir();
    if (root.empty()) return;
    std::vector<fs::path> found;
    const auto look = [&](const fs::path &mods) {
      for (const auto &entry : fs::directory_iterator(mods, ec))
        if (entry.path() != root && oldModRank(entry.path()) > 0) found.push_back(entry.path());
    };
    look(root.parent_path());
    for (const auto &version : fs::directory_iterator(root.parent_path().parent_path().parent_path(), ec))
      if (version.path() != root.parent_path().parent_path()) look(version.path() / "mods");
    std::stable_sort(found.begin(), found.end(), [&](const fs::path &a, const fs::path &b) {
      const bool sa = a.parent_path() == root.parent_path(), sb = b.parent_path() == root.parent_path();
      return sa != sb ? sa : oldModRank(a) > oldModRank(b); // this game version first, the newest name first
    });
    for (const auto &old : found)
      if (old.parent_path() == root.parent_path()) mOldModPresent = true;
    if (mHome != mSelf.getDataDir()) found.insert(found.begin(), root); // this mod's folder, before 0.15.1

    std::string note;
    const bool empty = countSchematics(schematicsDir(), 1) == 0;
    for (const auto &old : found) {
      const int have = countSchematics(old / "data" / "schematics");
      if (have == 0) continue;
      if (empty) {
        fs::copy(old / "data" / "schematics", schematicsDir(), fs::copy_options::recursive | fs::copy_options::skip_existing, ec);
        mSelf.getLogger().info("Copied {} schematics from {}", have, old.string());
        note = "从 " + old.string() + " 复制了 " + std::to_string(have) + " 个结构文件";
      }
      break;
    }
    for (const auto &old : found)
      if (fs::is_directory(old / "data" / "textures", ec) && !fs::is_directory(texturesDir(), ec)) {
        fs::copy(old / "data" / "textures", texturesDir(), fs::copy_options::recursive | fs::copy_options::skip_existing, ec);
        break;
      }
    for (const auto &old : found)
      if (fs::exists(old / "config" / "projection.json", ec) && !fs::exists(settingsFile(), ec)) {
        fs::create_directories(settingsFile().parent_path(), ec);
        fs::copy_file(old / "config" / "projection.json", settingsFile(), ec);
        break;
      }
    mSelf.getLogger().info("Old files: {}", !note.empty() ? note : empty ? "none, and no structure files yet" : "none");
    mMigrateNote = note;
  }

  [[nodiscard]] std::filesystem::path schematicsDir() const { return mHome / "schematics"; }
  [[nodiscard]] std::filesystem::path texturesDir() const { return mHome / "textures"; }
  [[nodiscard]] std::filesystem::path settingsFile() const { return mHome / "config" / "projection.json"; }
  /** Present while 3D drawing is being set up and for its first frames: found at start = it crashed the game. */
  [[nodiscard]] std::filesystem::path glMarkerFile() const { return mHome / "config" / "gl3d-starting"; }
  [[nodiscard]] std::filesystem::path uiMarkerFile() const { return mHome / "config" / "ui-starting"; }

  /** On while TechKi's own drawing goes through its first frames: found at the next start, the launcher's overlay
   *  is used instead (the game died while it started). */
  void setUiMarker(bool on) {
    std::error_code ec;
    if (on) {
      std::filesystem::create_directories(mHome / "config", ec);
      std::ofstream(uiMarkerFile()) << "own drawing starting\n";
    } else {
      std::filesystem::remove(uiMarkerFile(), ec);
    }
  }

  void setGlMarker(bool on) {
    std::error_code ec;
    if (on) {
      std::ofstream(glMarkerFile()) << "3D drawing starting\n";
    } else {
      std::filesystem::remove(glMarkerFile(), ec);
    }
  }

  /** Where the list's "下载/…" entries are: the phone's Download folder (QQ and WeChat save in it too). */
  static constexpr std::string_view kDownloadPrefix = "下载/";
  static std::filesystem::path downloadDir() { return "/storage/emulated/0/Download"; }

  /** The file behind a name of the list. */
  [[nodiscard]] std::filesystem::path pathOf(const std::string &file) const {
    if (file.starts_with(kDownloadPrefix)) return downloadDir() / file.substr(kDownloadPrefix.size());
    return schematicsDir() / file;
  }

  /**
   * The structure files under the schematics folder, relative and sorted, then those in the Download folder
   * (when the launcher may read it; known extensions only, and one folder down) as "下载/…".
   */
  std::vector<std::string> listFiles(std::vector<std::string> *others = nullptr) const {
    namespace fs = std::filesystem;
    std::vector<std::string> files;
    std::error_code ec;
    const auto root = schematicsDir();
    for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec)) {
      if (!it->is_regular_file(ec)) continue;
      auto name = it->path().lexically_relative(root).generic_string(); // no file system calls: this runs every 2 seconds
      if (schematic::looksLikeStructure(it->path())) files.push_back(std::move(name));
      else if (others && !it->path().filename().string().starts_with(".")) others->push_back(std::move(name));
    }
    std::sort(files.begin(), files.end());
    std::vector<std::string> downloads;
    ec.clear();
    int seen = 0;
    for (auto it = fs::recursive_directory_iterator(downloadDir(), fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator() && seen < 4000; it.increment(ec), seen++) {
      if (it.depth() >= 1) it.disable_recursion_pending(); // Download/x and Download/QQ/x
      if (it->path().filename().string().starts_with(".")) {
        if (it->is_directory(ec)) it.disable_recursion_pending();
        continue;
      }
      if (it->is_regular_file(ec) && schematic::isStructureFile(it->path()))
        downloads.push_back(std::string(kDownloadPrefix) + it->path().lexically_relative(downloadDir()).generic_string());
    }
    std::sort(downloads.begin(), downloads.end());
    files.insert(files.end(), downloads.begin(), downloads.end());
    return files;
  }

  /**
   * Structure files left next to the schematics folder (in TechKi or the launcher's folder): moved into it, as
   * the folder the panel names is easy to miss.
   */
  void adoptStrays() {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::vector<fs::path> places{mHome};
    if (mHome.parent_path().parent_path().filename() == "media") places.push_back(mHome.parent_path());
    std::vector<std::string> moved;
    for (const auto &dir : places)
      for (const auto &entry : fs::directory_iterator(dir, ec)) {
        std::error_code e2;
        if (!entry.is_regular_file(e2) || !schematic::isStructureFile(entry.path())) continue;
        const auto to = schematicsDir() / entry.path().filename();
        if (fs::exists(to, e2)) continue;
        fs::rename(entry.path(), to, e2);
        if (!e2) moved.push_back(entry.path().filename().string());
      }
    if (!moved.empty())
      notice("「" + moved.front() + "」" + (moved.size() > 1 ? "等 " + std::to_string(moved.size()) + " 个文件" : "") +
             "放在了 schematics 外面，已移进 " + schematicsDir().string());
  }

  /** Files in the folder that are not structures (a zip, a picture…), said once each. */
  void noteOthers(const std::vector<std::string> &others) {
    std::vector<std::string> fresh;
    for (const auto &o : others)
      if (mOthersNoted.insert(o).second) fresh.push_back(o);
    if (fresh.empty()) return;
    const bool zip = std::any_of(fresh.begin(), fresh.end(), [](const std::string &f) {
      auto lower = f;
      std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
      return lower.ends_with(".zip") || lower.ends_with(".rar") || lower.ends_with(".7z");
    });
    notice("「" + fresh.front() + "」" + (fresh.size() > 1 ? "等 " + std::to_string(fresh.size()) + " 个文件" : "") +
           "不是结构文件，没加进列表" + (zip ? "（压缩包要先解压）" : "（要 .mcstructure / .litematic / .schem / .nbt / .sgpk）"));
  }

  void scanFiles() {
    adoptStrays();
    auto files = listFiles();
    std::lock_guard lock(mMutex);
    mFiles = std::move(files);
    if (mSettings.placement.file.empty() && !mFiles.empty()) mSettings.placement.file = mFiles.front();
  }

  /**
   * Hot reload, every 2 seconds on the worker: a changed file list rebuilds the menu, and the shown file is
   * loaded again once its time and size changed and then held still for one check (so a copy in progress is not
   * read half-written).
   */
  void hotReload() {
    adoptStrays();
    std::vector<std::string> others;
    auto files = listFiles(&others);
    noteOthers(others);
    std::vector<std::string> added;
    bool listChanged = false;
    {
      std::lock_guard lock(mMutex);
      if (files != mFiles) {
        const std::unordered_set<std::string> had(mFiles.begin(), mFiles.end()); // the two folders one after the other: not sorted
        for (const auto &f : files)
          if (!had.count(f)) added.push_back(f);
        mFiles = std::move(files);
        if (mSettings.placement.file.empty() && !mFiles.empty()) mSettings.placement.file = mFiles.front();
        listChanged = true;
      }
    }
    if (listChanged) {
      mMenuDirty = true;
      if (!added.empty())
        notice("发现新结构文件：" + added.front() +
               (added.size() > 1 ? " 等 " + std::to_string(added.size()) + " 个" : "") + "（已加进菜单的列表）");
    }

    for (auto it = mExtraFiles.begin(); it != mExtraFiles.end();) // the other projections' files: read again
      it = stampOf(pathOf(it->first)) != it->second->stamp ? mExtraFiles.erase(it) : std::next(it);
    std::shared_ptr<LoadedFile> lf;
    {
      std::lock_guard lock(mMutex);
      lf = mLoaded;
    }
    if (!lf || lf->name.empty()) return;
    const auto now = stampOf(pathOf(lf->name));
    if (!now || now == lf->stamp) {
      mPendingStamp.reset();
      return;
    }
    if (mPendingStamp != now) { // changed since the last check: maybe still being written
      mPendingStamp = now;
      return;
    }
    mPendingStamp.reset();
    {
      std::lock_guard lock(mMutex);
      if (mLoaded == lf) mLoaded.reset(); // the draw loop loads it again
    }
    mSelf.getLogger().info("{} changed on disk: reloading", lf->name);
    notice("「" + lf->name + "」有改动，已重新加载");
  }


  // One table for both menus: the launcher's category pages (schema v2) and the plain list of older launchers,
  // which shows the same entries grouped in the same order; TechKi's own panel (the floating ball) shows it too.
  struct MenuItem {
    const char *category, *section;
    std::string key, title;
    ConfigType type;
    std::string value, min, max; // a choice's options go in min, comma separated (as the plain list takes them)
    std::string hint;            // under the title on the category pages, after it in the plain list
  };
  struct MenuTab {
    const char *id;
    std::string title, description;
  };

  /** Settings that do nothing on someone else's server: the world itself runs there, out of reach. */
  static bool onlyInOwnWorld(std::string_view key) {
    static const std::unordered_set<std::string_view> keys = {
        "replaceAimed", "replaceUndo", "replaceClear", "hopperCounter", "hopperAim", "hopperReset", "quietObservers", "easyFix",
        "noInteract", "noInteractEasy", "autoSelect", "paste", "pasteStop", "pasteUndo", "pasteAir", "deathPoints",
        "entityBoxThrough", "villages", "villageLinks", "villageGolem", "autoElytra", "autoElytraDurability", "containerPreview",
        "hudTps"};
    return keys.count(key) > 0;
  }

  /** On someone else's server. mMutex held. */
  bool onServer() const { return mWorldId.empty() && mServerSeen >= 3; }
  /** The same with mMutex free: what the client sees there stands in for the world (ServerBridge's seenFrame). */
  bool seesServer() {
    std::lock_guard lock(mMutex);
    return onServer();
  }

  /** The menu's entries, page by page, with what they are set to now. */
  std::vector<MenuItem> menuItems(std::string &worldTitle) {
    using Item = MenuItem;
    Settings s;
    std::vector<std::string> files;
    std::vector<std::size_t> extras;
    int extraSel = 0, dimension = -1;
    bool elsewhere = false, selHere = true, server = false;
    {
      std::lock_guard lock(mMutex);
      s = mSettings;
      server = onServer();
      selHere = selectionHere();
      files = mFiles;
      extras = extrasListed();
      extraSel = mExtraSel;
      dimension = mDimension;
      elsewhere = !whyElsewhere().empty() && !nowhere();
    }
    const auto &p = s.placement;
    int fileIndex = 0;
    for (std::size_t i = 0; i < files.size(); i++)
      if (files[i] == p.file) fileIndex = int(i);
    const std::string fileOptions = files.empty() ? kNoFiles : joinOptions(files);
    auto b = [](bool v) { return std::string(v ? "true" : "false"); };

    const std::string layerMax = std::to_string(mLayerMax.load());
    std::string wpOptions = "（还没有路标）", wpName;
    int wpSel = 0, wpColor = 0;
    {
      std::lock_guard lock(mMutex);
      std::vector<std::string> names;
      for (const auto &w : mWp.points)
        names.push_back(w.name + (w.dimension >= 0 && w.dimension != mDimension && mDimension >= 0
                                      ? std::string("（") + dimensionName(w.dimension) + "）"
                                      : ""));
      if (!names.empty()) {
        wpOptions = joinOptions(names);
        wpSel = std::clamp(mWpSel, 0, int(names.size()) - 1);
        wpName = mWp.points[std::size_t(wpSel)].name;
        wpColor = mWp.points[std::size_t(wpSel)].color;
      }
      worldTitle = mWorldKnown ? mWorldName : "还没进世界";
    }
    std::optional<render::Figure> fig;
    std::string figOptions;
    int figSel = 0;
    {
      std::lock_guard lock(mMutex);
      std::vector<std::string> names;
      for (const auto &f : mFigures)
        names.push_back(f.name + (f.dimension >= 0 && f.dimension != mDimension && mDimension >= 0
                                      ? std::string("（") + dimensionName(f.dimension) + "）"
                                      : ""));
      if (!names.empty()) {
        figOptions = joinOptions(names);
        figSel = std::clamp(mFigSel, 0, int(names.size()) - 1);
        fig = mFigures[std::size_t(figSel)];
      }
    }
    const long long selCells = (std::abs(s.selX1 - s.selX2) + 1LL) * (std::abs(s.selY1 - s.selY2) + 1LL) *
                               (std::abs(s.selZ1 - s.selZ2) + 1LL);
    const std::string selSize = std::to_string(std::abs(s.selX1 - s.selX2) + 1) + "×" +
                                std::to_string(std::abs(s.selY1 - s.selY2) + 1) + "×" +
                                std::to_string(std::abs(s.selZ1 - s.selZ2) + 1) + "，共 " + std::to_string(selCells) + " 格";
    std::vector<Item> items = {
        // Structure and where it goes.
        {"place", "结构文件", "file", "结构文件", ConfigType::Radio, std::to_string(fileIndex), fileOptions, "", ""},
        {"place", "结构文件", "rescan", "重新扫描文件夹", ConfigType::Button, "", "", "",
         "结构文件放在 " + schematicsDir().string() +
             "（可以建子文件夹；压缩包先解压）。手机「Download」文件夹里的也会列出来（前面带「下载/」，启动器能读到时）"},
        {"place", "结构文件", "hotReload", "热加载", ConfigType::Toggle, b(s.hotReload), "", "",
         "打开：放进新的结构文件会自动出现在列表里，正在用的文件被改过或换掉会自动重新读取（每 2 秒查一次）"},
        {"place", "位置", "moveHere", "把投影移到我脚下", ConfigType::Button, "", "", "",
         "你站的那一格是投影的西北角，建筑从这里往东、往南铺开。每个世界记着自己的投影：到别的世界换文件、挪位置，这个世界里的不变，回来还在原处"},
        {"place", "位置", "moveSaved", "移到存的时候的位置", ConfigType::Button, "", "", "",
         "回到这个结构文件存下来时在世界里的地方（不转、不镜像）；TechKi 存的 .sgpk、TechKi 或结构方块存的 .mcstructure "
         "记着位置。分块存的几个 .mcstructure 各自按一下，就拼在原处"},
        {"place", "位置", "x", "位置 X", ConfigType::Text, std::to_string(p.origin.x), "", "", ""},
        {"place", "位置", "y", "位置 Y", ConfigType::Text, std::to_string(p.origin.y), "", "", ""},
        {"place", "位置", "z", "位置 Z", ConfigType::Text, std::to_string(p.origin.z), "", "", ""},
        {"place", "方向", "rot", "旋转", ConfigType::Radio, std::to_string(p.transform.rot), "0°,90°,180°,270°", "", ""},
        {"place", "方向", "mirrorX", "左右镜像 (X)", ConfigType::Toggle, b(p.transform.mirrorX), "", "", ""},
        {"place", "方向", "mirrorZ", "前后镜像 (Z)", ConfigType::Toggle, b(p.transform.mirrorZ), "", "", ""},
        {"place", "锁定", "locked", "锁定投影位置", ConfigType::Toggle, b(s.locked), "", "",
         "确认好位置后打开，防止误改位置/旋转/镜像/文件"},
        // Layers.
        {"place", "分层", "layerMode", "分层显示", ConfigType::Radio, std::to_string(int(p.layerMode)),
         "全部,只显示一层,这一层及以下", "", ""},
        {"place", "分层", "layerUp", "上一层 ▲", ConfigType::Button, "", "", "", ""},
        {"place", "分层", "layerDown", "下一层 ▼", ConfigType::Button, "", "", "", ""},
        {"place", "分层", "layer", "层", ConfigType::SliderInt, std::to_string(std::min(p.layer, mLayerMax.load())), "0",
         layerMax, "从下往上，0 开始"},
        // How it looks.
        {"view", "缺的方块", "ghostStyle", "缺的方块显示成", ConfigType::Radio, std::to_string(s.ghostStyle),
         "线框,带材质的半透明方块", "", ""},
        {"view", "缺的方块", "ghostDetail", "材质细节", ConfigType::Radio,
         std::to_string(s.ghostDetail <= 0 ? 0 : s.ghostDetail >= 16 ? 4 : s.ghostDetail >= 4 ? 3 : s.ghostDetail),
         "自动（近处 16×16，远处变粗）,1×1（纯色）,2×2,4×4,16×16（原版像素，只画最近几个）", "",
         "越细越慢；3D 绘制打开时不用调"},
        {"view", "缺的方块", "ghostAlpha", "材质方块不透明度", ConfigType::SliderFloat, std::to_string(s.ghostAlpha), "0.1",
         "1", ""},
        {"view", "缺的方块", "ghostBlue", "材质方块染成浅蓝", ConfigType::Toggle, b(s.ghostBlue), "", "",
         "像 Java 版投影那样：带一点浅蓝、浅蓝描边，玻璃这类透明的地方填一层浅蓝，和放好的真方块一眼分得清；关掉是原色带黑边"},
        {"view", "缺的方块", "showExtra", "标出多余的方块", ConfigType::Toggle, b(s.showExtra), "", "",
         "结构里是空气、世界里有方块的位置（紫框，报错模式打开时画）"},
        {"view", "3D 绘制", "gl3d", "3D 绘制材质方块", ConfigType::Toggle, b(s.gl3d), "", "",
         "清楚、不限数量；不正常就关掉"},
        {"view", "3D 绘制", "gl3dSmooth", "平滑（抗锯齿）", ConfigType::Toggle, b(s.gl3dSmooth), "", "",
         "方块边缘不起锯齿，远处的材质不闪；卡的话关掉"},
        {"view", "3D 绘制", "gl3dLag", "3D 画面延迟（帧）", ConfigType::SliderInt, std::to_string(s.gl3dLag), "0", "4",
         "转视角时方块超前就调大，落后就调小"},
        {"view", "范围和线条", "showAll", "显示范围", ConfigType::Radio, s.showAll ? "1" : "0", "附近（下面的格数）,完整结构",
         "", "完整结构：整个投影都画出来、都检查（超过 6 万格的大结构：附近照常检查，远处只画外层还没放的）"},
        {"view", "范围和线条", "radius", "附近范围（格）", ConfigType::SliderInt, std::to_string(s.radius), "4", "48", ""},
        {"view", "范围和线条", "lineWidth", "线宽", ConfigType::SliderFloat, std::to_string(s.lineWidth), "1", "6", ""},
        {"view", "屏幕上的信息", "showPanel", "左上角信息面板", ConfigType::Toggle, b(s.showPanel), "", "", ""},
        {"view", "屏幕上的信息", "preview", "右上角结构预览", ConfigType::Toggle, b(s.preview), "", "", ""},
        {"view", "屏幕上的信息", "materials", "材料清单", ConfigType::Toggle, b(s.materials), "", "", "跟着分层设置；容器里的东西也算"},
        {"view", "屏幕上的信息", "signText", "告示牌文字", ConfigType::Toggle, b(s.signText), "", "", "结构文件里告示牌写的字，显示在投影上"},
        {"view", "屏幕上的信息", "entities", "实体", ConfigType::Toggle, b(s.entities), "", "",
         "结构文件里存的生物、矿车、盔甲架、掉落物等：在投影上画出来、标名字。矿车、盔甲架、末地水晶轻松放置和打印机会放，生物不会"},
        {"view", "屏幕上的信息", "showTarget", "准星指向的方块和材质", ConfigType::Toggle, b(s.showTarget), "", "", ""},
        // Building.
        {"build", "报错模式", "errorAlert", "报错模式", ConfigType::Toggle, b(s.errorAlert), "", "",
         "打开：放错的方块标红框、方向/状态不对的标橙框、多余的标紫框，你刚放错时在屏幕中间提醒并闪烁框出，轻松放置拦下时也提示；关闭：都不显示"},
        {"build", "错误列表", "errorList", "错误列表", ConfigType::Toggle, b(s.errorList), "", "",
         "把整个投影（不只是身边的）和世界一格一格对一遍，一直重复：屏幕右边列出缺的、放错的、状态不对的总数和离你最近的几个"
         "（名字、坐标、多远、在哪个方向），第一个用标记指出来（像路标，转身也有箭头）。只查已加载的区块。别人的服务器上也能用，只是箱子里的东西、旗帜颜色这类附加数据不核对"},
        {"build", "错误列表", "errorNext", "指向下一个", ConfigType::Button, "", "", "", "标记换到列表里的下一个（按距离排）"},
        {"build", "错误列表", "errorListExtra", "也列出多余的方块", ConfigType::Toggle, b(s.errorListExtra), "", "",
         "结构里是空气、世界里有方块的格子也列出来（总数总会算）"},
        {"build", "替换方块", "replaceAimed", "把准星对着的这种换成手上的", ConfigType::Button, "", "", "",
         "准星对着投影里的一个方块、手上拿着要换成的方块，按一下：投影里所有这种方块（同名的，台阶楼梯的方向等照旧）都换成手上的，"
         "显示、材料清单、轻松放置、打印机、一键粘贴都照新的来。每个结构文件分开记、会保存。读手上的东西要单人或本机开的世界"},
        {"build", "替换方块", "replaceUndo", "撤销上一次替换", ConfigType::Button, "", "", "", ""},
        {"build", "替换方块", "replaceClear", "撤销所有替换", ConfigType::Button, "", "", "", replaceSummary(s)},
        // Saving a box of the world.
        {"tools", "选区", "selCorner1", "角 1 设为准星对着的方块", ConfigType::Button, "", "", "", "64 格以内"},
        {"tools", "选区", "selCorner2", "角 2 设为准星对着的方块", ConfigType::Button, "", "", "", ""},
        {"tools", "选区", "selHere1", "角 1 设为我站的位置", ConfigType::Button, "", "", "",
         "你脚所在的那一格，多远都行：飞到选区的一个角按一下，再飞到对角按「角 2」"},
        {"tools", "选区", "selHere2", "角 2 设为我站的位置", ConfigType::Button, "", "", "", ""},
        {"tools", "选区", "selProjection", "设成投影的范围", ConfigType::Button, "", "", "",
         "框住当前投影占的整块地方：照着投影搭好或改过以后，一下就能存成新的结构文件"},
        {"tools", "选区", "selX1", "角 1 X", ConfigType::Text, std::to_string(s.selX1), "", "", ""},
        {"tools", "选区", "selY1", "角 1 Y", ConfigType::Text, std::to_string(s.selY1), "", "", ""},
        {"tools", "选区", "selZ1", "角 1 Z", ConfigType::Text, std::to_string(s.selZ1), "", "", ""},
        {"tools", "选区", "selX2", "角 2 X", ConfigType::Text, std::to_string(s.selX2), "", "", ""},
        {"tools", "选区", "selY2", "角 2 Y", ConfigType::Text, std::to_string(s.selY2), "", "", ""},
        {"tools", "选区", "selZ2", "角 2 Z", ConfigType::Text, std::to_string(s.selZ2), "", "", ""},
        {"tools", "选区", "selShow", "显示选区", ConfigType::Toggle, b(s.selShow), "", "",
         "黄框画出选区，角 1 绿、角 2 红。现在：" + selSize +
             (selHere ? "" : "。两个角是在别的世界或维度里设的，这里不画、不保存：关掉再打开，就按同样的坐标拿到这里")},
        {"tools", "保存", "saveName", "文件名", ConfigType::Text, s.saveName, "", "", "同名文件已有时自动加编号，不会覆盖"},
        {"tools", "保存", "saveFormat", "存成", ConfigType::Radio, std::to_string(s.saveFormat),
         ".sgpk（一个文件）,.mcstructure（结构方块也能读）", "",
         ".sgpk 是 StructGenPack 格式：整个选区一个文件，多大都不分开，比 .mcstructure 小得多；投影直接读"
         "（投影最多读 6400 万格）。.mcstructure 是游戏自己的格式，结构方块也能加载，超过 256×256×256 分成几个文件"
         "放进同名文件夹"},
        {"tools", "保存", "saveSel", "保存选区为结构文件", ConfigType::Button, "", "", "",
         "存进结构文件夹，可以直接选来投影、粘贴。存方块、方块里的水、箱子里的东西和告示牌的字（游戏自己的存档数据），"
         "不存生物等实体。别人的服务器上也能存，但箱子里的东西它不告诉你，存不了。没加载的区块先跳过，飞过去加载了就接着存；存的时候再按一次就停止。"
         "大选区一块一块存（青色框是正在存的那块，飞过去），最多大约 10 亿格。现在：" + selSize},
        // Hopper counters.
        {"tools", "漏斗计数器", "hopperCounter", "显示计数器", ConfigType::Toggle, b(s.hopperCounter), "", "",
         "屏幕右边列出每个计数器：数了多少、每小时多少（按游戏刻算）、多久了、都有什么"},
        {"tools", "漏斗计数器", "hopperAim", "准星对着的漏斗设为计数器（再按取消）", ConfigType::Button, "", "", "",
         "进入这个漏斗的物品每刻都被数完删掉（像 Java 版 Carpet 的计数器），漏斗别朝着别的容器。最多 4 个；"
         "单人或本机开的世界，退出世界就清掉"},
        {"tools", "漏斗计数器", "hopperReset", "全部清零", ConfigType::Button, "", "", "", ""},
        {"easy", "轻松放置", "easyPlace", "轻松放置", ConfigType::Toggle, b(s.easyPlace), "", "",
         "点投影里还没放的格子，就把手上的方块放进那一格（方向尽量按投影）；单人和服务器都能用"},
        {"easy", "轻松放置", "quietObservers", "放置时侦测器不触发", ConfigType::Toggle, b(s.quietObservers), "", "",
         "轻松放置或打印机开着时，投影里的（和紧挨着投影的）侦测器不发信号，机器不会建到一半自己动起来；"
         "两个都关掉、或者投影隐藏了，侦测器就照常。只在单人或本机开的世界有用，别人的服务器上拦不住"},
        {"easy", "放对", "easyProtect", "拦下放错的", ConfigType::Toggle, b(s.easyProtect), "", "",
         "手上的方块和投影不一样、或会放到投影里该空着的地方时不放（报错模式打开时提示「由轻松放置模式阻止的操作」）。"
         "服务器上放下后改不了方向：楼梯、箱子这类站得不对会放错方向的也先不放，提示面朝哪边再放"},
        {"easy", "瞄准", "easyAuto", "看着就放（不用点）", ConfigType::Toggle, b(s.easyAuto), "", "",
         "准星（屏幕中间）对着投影里缺的格子，就自动把那一格放好，不用点屏幕：边走边看着要铺的地方就一路放下去"
         "（像 Java 版投影按住右键）。只放投影里缺的，方向按投影，手上不是要的自动换；速度看「按住连放速度」。"
         "关掉就要自己点（「投影」页的「扫放」也能临时打开）"},
        {"easy", "瞄准", "easyLook", "看着哪里就放哪里", ConfigType::Toggle, b(s.easyLook), "", "",
         "打开：放进屏幕中间（视线）对着的投影里缺的格子，就是白框框着的那格，手指点在哪里都一样；"
         "关掉：照手指点的位置找"},
        {"easy", "放对", "easyAttachLast", "火把、按钮这些后放", ConfigType::Toggle, b(s.easyAttachLast), "", "",
         "红石火把、火把、按钮、拉杆、梯子、绊线钩、墙上的告示牌这些贴在方块上的：它要贴着的那个方块（投影里的）还没放时"
         "先不放，等那个实心方块放好了再贴上去，方向一次放对；关掉就先随便贴一面放上（单人放下后再改方向）"},
        {"easy", "瞄准", "easyNear", "点歪了也能放", ConfigType::Toggle, b(s.easyNear), "", "",
         "手机点不准：准星没正对着投影里缺的格子时，离准星一格以内最近的缺的格子也放（点的是投影里的、或点向空中时）；"
         "按住扫过去时，扫过的旁边的格子也一路放"},
        {"easy", "瞄准", "easyAir", "对着空气也能放", ConfigType::Toggle, b(s.easyAir), "", "",
         "目标格旁边一个方块都没有时直接放在空中；服务器的反作弊可能会拦"},
        {"easy", "换物品和速度", "easyPick", "自动换物品", ConfigType::Toggle, b(s.easyPick), "", "",
         "像 Java 版投影：准星对着投影里缺的格子时，手上不是它要的（或空手）就自动把要的拿到手上并放进去，"
         "按住放置键扫过去一路放；手上拿着剑、吃的、工具这类投影里用不到的不换（只在单人或本机开的世界）"},
        {"easy", "换物品和速度", "easyRate", "按住连放速度（每秒）", ConfigType::SliderInt, std::to_string(s.easyRate),
         "5", "40", "按住放置键时，准星扫过的投影格子每秒最多放几个（最多到帧率）；别的地方还是游戏自己的速度（每秒约 5 个）；拉到 5 就是原样"},
        {"easy", "放对", "easyFix", "单人时改对方向", ConfigType::Toggle, b(s.easyFix), "", "",
         "楼梯、熔炉这类按人的朝向放的方块，放下后改成投影的方向；投影里开着的门、活板门、栅栏门放下后也打开（只在单人或本机开的世界）"},
        {"easy", "放对", "noInteractEasy", "站立时不和熔炉等方块互动", ConfigType::Toggle, b(s.noInteract), "", "",
         "和「玩家」页「放置」里的是同一个开关。开着时（单人）：拿着方块点熔炉、箱子、漏斗这类方块不打开界面，"
         "直接放在点的那一面外面，轻松放置也会点着它们放（漏斗口朝着漏斗一次放对）；关掉就照常打开"},
        {"easy", "半自动", "autoSelect", "自动拿方块", ConfigType::Toggle, b(s.autoSelect), "", "",
         "准星对着要放的格子时，自动把对应方块拿到手上"},
        {"printer", "打印机", "printer", "打印机", ConfigType::Toggle, b(s.printer), "", "",
         "自动放好身边缺的方块（用背包里的材料，方向按投影）。生存模式不会用掉装着东西的潜影盒、改过名的方块。联机服务器上要打开「像手放一样」"},
        {"printer", "打印机", "printerSpeed", "打印机速度（每秒方块）", ConfigType::SliderInt, std::to_string(s.printerSpeed),
         "1", "60", "手放时每按一下使用键可以放好几个（和 Java 版打印机一样）"},
        {"printer", "打印机", "printerHand", "像手放一样", ConfigType::Toggle, b(s.printerHand), "", "",
         "开：每次像自己点一下那样放（挥手、有放置声音），需要的方块自动拿到手上，方向不对的放下后改；水、床还是直接放。"
         "联机服务器也能用：只用快捷栏里的方块，水、床不放；放下后改不了方向，先放你现在站得对的，剩下的写着该面朝哪边；"
         "服务器没收下的同一格点四次后先放别的，过一会儿再试；太快可能被反作弊拦，调低速度。"
         "关：直接把方块放进世界（没有声音，更快，只能单人或本机开的世界）"},
        {"printer", "打印机", "reach", "打印机距离（格）", ConfigType::SliderFloat, std::to_string(s.reach), "2", "6",
         "从眼睛算"},
        {"printer", "一键粘贴", "paste", "一键粘贴整个投影", ConfigType::Button, "", "", "",
         "直接改世界，按两次确认，先备份存档。箱子、漏斗、熔炉等连里面的东西（改过名的、附魔的也一样）一起粘贴"},
        {"printer", "一键粘贴", "pasteStop", "停止粘贴", ConfigType::Button, "", "", "", ""},
        {"printer", "一键粘贴", "pasteUndo", "撤销上次粘贴", ConfigType::Button, "", "", "",
         "把上次粘贴改掉的方块放回原样，盖掉的箱子等连里面原来的东西一起（按两次确认）；再按一次撤销再前一次的，"
         "最多记 20 次、共 200 万个方块，只记得这次进世界后、同一维度里的。粘贴出来的箱子你又往里放了东西的，东西掉在地上；潜影盒留在原地"},
        {"printer", "一键粘贴", "pasteAir", "粘贴时清掉多余方块", ConfigType::Toggle, b(s.pasteAir), "", "",
         "结构里是空气的位置"},
        // Settings, lining up with the game, and debugging.
        {"align", "通用", "chineseNames", "方块名称用中文", ConfigType::Toggle, b(s.chineseNames), "", "",
         "材料清单、准星方块、补货提示等处的方块和物品名称"},
        {"align", "对齐", "alignTest", "对齐测试：框出脚下的方块", ConfigType::Toggle, b(s.alignTest), "", "", ""},
        {"align", "对齐", "fovSource", "FOV 来源", ConfigType::Radio, std::to_string(s.fovSource),
         "自动,手动（下面的滑块）,候选1,候选2,候选3,候选4,候选5,候选6", "", "看左上角“投影候选”"},
        {"align", "对齐", "fov", "手动 FOV（纵向，度）", ConfigType::SliderInt, std::to_string(int(std::lround(s.fovY))),
         "30", "170", ""},
        {"align", "对齐", "fovHorizontal", "FOV 按水平计算", ConfigType::Toggle, b(s.fovHorizontal), "", "",
         "对不齐时试试"},
        {"align", "对齐", "flipForward", "前后翻转", ConfigType::Toggle, b(s.flipForward), "", "", "对不齐时试试"},
        // Waypoints.
        {"wp", "路标", "waypoints", "显示路标", ConfigType::Toggle, b(s.waypoints), "", "", "在世界里显示路标的名字和距离"},
        {"wp", "路标", "addWaypoint", "在我脚下加一个路标", ConfigType::Button, "", "", "", ""},
        {"wp", "死亡点", "deathPoints", "记录死亡点", ConfigType::Toggle, b(s.deathPoints), "", "",
         "死后在死亡位置自动加一个红色叉号的「死亡点」（单人或本机开的世界）"},
        {"wp", "死亡点", "deathTemporary", "走到死亡点后自动删掉", ConfigType::Toggle, b(s.deathTemporary), "", "",
         "关掉：死亡点一直留着，需要手动删"},
        {"wp", "死亡点", "clearDeaths", "删掉所有死亡点", ConfigType::Button, "", "", "", ""},
        {"wp", "编辑路标", "wpSel", "选中的路标", ConfigType::Radio, std::to_string(wpSel), wpOptions, "", ""},
        {"wp", "编辑路标", "wpName", "名字", ConfigType::Text, wpName, "", "", "改完按确定"},
        {"wp", "编辑路标", "wpColor", "颜色", ConfigType::Radio, std::to_string(wpColor), kWaypointColorNames, "", ""},
        {"wp", "编辑路标", "wpMoveHere", "把它移到我脚下", ConfigType::Button, "", "", "", ""},
        {"wp", "编辑路标", "wpDelete", "删除这个路标", ConfigType::Button, "", "", "", ""},
        // Info HUD.
        {"hud", "信息 HUD", "infoHud", "显示信息 HUD", ConfigType::Toggle, b(s.infoHud), "", "",
         "坐标、区块、朝向、准星方块、亮度这些，联机也能用"},
        {"hud", "信息 HUD", "hudCorner", "位置", ConfigType::Radio, std::to_string(s.hudCorner),
         "左上（信息面板下面）,右上,左边中间", "", ""},
        {"hud", "信息 HUD", "hudSize", "文字大小", ConfigType::SliderInt, std::to_string(s.hudSize), "12", "36", ""},
        {"hud", "显示哪些", "hudCoords", "坐标", ConfigType::Toggle, b(s.hudCoords), "", "", "脚的位置和所在方块；知道维度时也写上"},
        {"hud", "显示哪些", "hudScaled", "下界/主世界换算", ConfigType::Toggle, b(s.hudScaled), "", "", "÷8 或 ×8 后的坐标"},
        {"hud", "显示哪些", "hudChunk", "区块", ConfigType::Toggle, b(s.hudChunk), "", "", "区块坐标、区块内位置、子区块"},
        {"hud", "显示哪些", "hudFacing", "朝向", ConfigType::Toggle, b(s.hudFacing), "", "", "东南西北和角度"},
        {"hud", "显示哪些", "hudSpeed", "速度", ConfigType::Toggle, b(s.hudSpeed), "", "", "格/秒"},
        {"hud", "显示哪些", "hudTarget", "准星对着的方块", ConfigType::Toggle, b(s.hudTarget), "", "", "名字、坐标、距离"},
        {"hud", "显示哪些", "hudLight", "脚下亮度", ConfigType::Toggle, b(s.hudLight), "", "", "方块光和天空光"},
        {"hud", "显示哪些", "hudFps", "帧率", ConfigType::Toggle, b(s.hudFps), "", "", ""},
        {"hud", "显示哪些", "hudTps", "TPS / MSPT", ConfigType::Toggle, b(s.hudTps), "", "",
         "服务器每秒跑几刻（满的是 20）和每刻花多少毫秒（超过 50 就会卡、TPS 往下掉），括号里是这一秒里最慢的一刻。"
         "只在单人或本机开的世界；暂停时不显示"},
        {"hud", "显示哪些", "hudClock", "现实时间", ConfigType::Toggle, b(s.hudClock), "", "", ""},
        // Player helpers.
        {"assist", "夜视", "nightVision", "夜视", ConfigType::Toggle, b(s.nightVision), "", "",
         "像夜视药水一样只把世界照亮，按钮和界面不变；不给药水效果，联机也能用"},
        {"assist", "夜视", "nightStrength", "夜视强度", ConfigType::SliderInt, std::to_string(s.nightStrength), "0",
         "100", ""},
        {"assist", "区块", "chunkBorders", "显示区块边界", ConfigType::Toggle, b(s.chunkBorders), "", "",
         "和「红区亮显」材质包一样，画在 48 格内的地面上：区块边上每个方块描一圈反色细边，16×16×16 区段的棱角带一点蓝色。需要「3D 绘制材质方块」开着（它也用来画这个）"},
        {"assist", "实体", "entityBoxes", "实体碰撞箱", ConfigType::Toggle, b(s.entityBoxes), "", "",
         "给看得见的玩家、生物、掉落物和别的实体（矿车、船、箭、经验球……）画出碰撞箱，都是白线，"
         "玩家和生物多一条，是看向哪边。最多画最近的 120 个；第一人称时不画自己。联机也能用"},
        {"assist", "实体", "entityBoxRange", "范围（格）", ConfigType::SliderInt, std::to_string(s.entityBoxRange), "8",
         "64", ""},
        {"assist", "实体", "entityBoxThrough", "隔着方块也显示", ConfigType::Toggle, b(s.entityBoxThrough), "", "",
         "关着时被方块整个挡住的不画。打开后都画，方便看刷怪塔、水道里面；只在单人或本机开的世界有用"},
        {"assist", "村庄", "villages", "显示村庄", ConfigType::Toggle, b(s.villages), "", "",
         "画出附近村庄的范围（绿框）和中心，右边列出村民、床、铁傀儡、猫的数量。读的是游戏自己的村庄数据，"
         "只在单人或本机开的世界，每秒更新一次。数据对不上时只提示、不显示"},
        {"assist", "村庄", "villageLinks", "村民绑定连线", ConfigType::Toggle, b(s.villageLinks), "", "",
         "每个村民连到他认领的床（红）、钟（黄）、工作方块（青）；没人认领的床、钟、工作方块画灰框。"
         "村民的位置是村庄记下的位置，村民走动时隔一会儿才更新"},
        {"assist", "村庄", "villageGolem", "刷铁机生成区", ConfigType::Toggle, b(s.villageGolem), "", "",
         "黄框是铁傀儡能生成的范围：村庄中心水平各 8 格、上下各 6 格（17×13×17）。"
         "要至少 10 个村民、20 张床（床也不能比村民少），四分之三的村民最近一天上过班，每 10 个村民刷一个。右边写着够不够、差什么"},
        {"assist", "红石", "redstonePower", "显示红石能量", ConfigType::Toggle, b(s.redstonePower), "", "",
         "和「红区亮显」材质包一样：附近每根红石线上画一个白色小数字，就是它的能量等级（0–15），下面两条线中间是二进制（四格，左边是最高位）。数字朝北方向正着读。"
         "中继器上画它的档位（1–4）；比较器上画它输出的信号（只在单人或本机开的世界读得到），相减模式时数字左边多一个减号。"
         "准星对着中继器、比较器时信息栏也写出档位、模式和输出。联机也能用；需要「3D 绘制材质方块」开着（它也用来画这个）"},
        {"assist", "红石", "redstoneHideZero", "不显示 0", ConfigType::Toggle, b(s.redstoneHideZero), "", "",
         "只标出有能量的红石线"},
        {"assist", "红石", "redstoneRadius", "范围（格）", ConfigType::SliderInt, std::to_string(s.redstoneRadius), "4",
         "24", ""},
        {"player", "移动", "autoSprint", "自动疾跑", ConfigType::Toggle, b(s.autoSprint), "", "",
         "一直按住疾跑键：往前走就是疾跑。游戏照常判断能不能跑（要往前走、饱食度够）。联机也能用"},
        {"player", "移动", "edgeGuard", "防掉边", ConfigType::Toggle, b(s.edgeGuard), "", "",
         "走到方块边上会停住，不用潜行也不减速；往里走、沿着边走都照常。跳起来可以离开边。水、岩浆、细雪不算站得住的地方。第三人称视角也行"},
        {"player", "移动", "edgeMargin", "提前量（1/100 格）", ConfigType::SliderInt, std::to_string(s.edgeMargin), "5",
         "60", "停在离边多远的地方（身体至少还有这么多压在方块上）；联机掉下去时调大一点"},
        {"player", "自动点击", "autoAttack", "自动攻击", ConfigType::Toggle, b(mAutoAttack.load()), "", "",
         "按间隔自动点攻击（准星对着的生物或方块）。只在这次游戏里有效，重启后是关的。服务器可能把太快的点击当作作弊"},
        {"player", "自动点击", "attackTicks", "间隔（游戏刻，20 刻 = 1 秒）", ConfigType::SliderInt,
         std::to_string(s.attackTicks), "1", "40", ""},
        {"player", "自动点击", "holdAttack", "持续攻击（一直按住左键）", ConfigType::Toggle, b(mHoldAttack.load()), "", "",
         "像一直按着攻击键：对着方块就一直挖（挖很久的方块不用一直按着屏幕），对着生物就一直打。打开菜单或界面时会松开。只在这次游戏里有效"},
        {"player", "自动点击", "autoUse", "自动使用（右键连点）", ConfigType::Toggle, b(mAutoUse.load()), "", "",
         "按间隔自动点使用键：对着方块就放方块 / 点按钮 / 开拉杆，手里是食物、桶、骨粉、刷怪蛋等就照常使用。打开菜单或界面时暂停。只在这次游戏里有效"},
        {"player", "自动点击", "useTicks", "使用间隔（游戏刻，20 刻 = 1 秒）", ConfigType::SliderInt, std::to_string(s.useTicks),
         "1", "40", ""},
        {"player", "挖掘", "toolSwitch", "自动切换工具", ConfigType::Toggle, b(s.toolSwitch), "", "",
         "开始挖方块时，从快捷栏里挑挖得最快、而且能掉落东西的工具拿到手上（比如挖钻石矿不会挑金镐）。生存模式，别人的服务器上也能用"},
        {"player", "挖掘", "noBreakCooldown", "去掉挖掘冷却", ConfigType::Toggle, b(s.noBreakCooldown), "", "",
         "挖掉一个方块后不用再等一下才能挖下一个，按住一路挖过去更快（配合「持续攻击」）。单人或本机开的世界完全有效；别人的服务器上可能仍然会等"},
        {"player", "挖掘", "toolGuard", "濒损工具自动切换", ConfigType::Toggle, b(s.toolGuard), "", "",
         "手上的工具耐久快用完时自动换掉，免得把它用坏：先换同样的新工具，其次空格子，再其次不掉耐久的东西；快捷栏都满了就放回背包（在别人的服务器上不能动背包，只在快捷栏里换）"},
        {"player", "挖掘", "toolGuardLeft", "剩多少耐久时换掉", ConfigType::SliderInt, std::to_string(s.toolGuardLeft), "1",
         "50", ""},
        {"player", "物品", "restock", "自动补货", ConfigType::Toggle, b(s.restock), "", "",
         "手里这一组用完（或工具坏了）时，从背包拿同样的一组到手上。在别人的服务器上只能换到快捷栏里另一格同样的：多放几组在快捷栏里。生存模式"},
        {"player", "物品", "autoElytra", "鞘翅自动切换", ConfigType::Toggle, b(s.autoElytra), "", "",
         "穿着的鞘翅耐久快用完时，自动换上背包里耐久最多的另一件鞘翅（旧的放回原来新鞘翅的格子）。单人或本机开的世界、生存模式。开关会记住，进入世界时就是上次的状态"},
        {"player", "物品", "autoElytraDurability", "剩多少耐久时换新", ConfigType::SliderInt,
         std::to_string(s.autoElytraDurability), "0", "1000",
         "鞘翅总耐久 432。设成 0：只要胸甲位置不是鞘翅（比如穿着胸甲或空着），就换上背包里的鞘翅"},
        {"player", "放置", "noInteract", "站立时不和熔炉等方块互动", ConfigType::Toggle, b(s.noInteract), "", "",
         "手上拿着方块、没潜行时点熔炉、箱子、漏斗、工作台、中继器这类方块，不打开界面，像潜行那样把方块放在点的"
         "那一面外面，人不用蹲（只在单人或本机开的世界）；门、拉杆、按钮、花盆这类照旧互动，空手或拿着别的东西也照旧"},
        {"player", "放置", "placeRestrict", "放置限制", ConfigType::Radio, std::to_string(s.placeRestrict),
         "关,同一平面,直线,同一列,同一面", "",
         "按住放置键连着放时只放在：同一平面（和第一下点的那一面平行的那一层，比如铺地板、砌墙）、直线（第一、二个方块定方向）、"
         "同一列（沿第一下点的那一面往外一条线）、同一面（只点和第一下同一个朝向的面）。松开再按就重新算。"
         "联机也能用；开着轻松放置时改道放的也照这个限制"},
        {"assist", "查看容器", "containerPreview", "容器预览", ConfigType::Toggle, b(s.containerPreview), "", "",
         "准星对着箱子、木桶、熔炉、漏斗、潜影盒等容器时，在屏幕上直接显示里面装的东西（熔炉分别显示要烧的、燃料和烧好的）。不穿墙，要在够得着的距离内。单人或本机开的世界"},
        {"assist", "查看容器", "shulkerTip", "潜影盒显示全部内容", ConfigType::Toggle, b(s.shulkerTip), "", "",
         "在背包、箱子等界面里点潜影盒时，显示里面所有东西和总数，不再只有前 5 种。联机也能用"},
        {"assist", "查看容器", "shulkerGrid", "潜影盒内容显示成", ConfigType::Radio, s.shulkerGrid ? "0" : "1", "图标格子,文字列表", "",
         "图标格子：像收纳袋那样，按盒子里的位置画出每一格的图标和数量，再点一下就收起（用鼠标、手柄时还是文字）；"
         "文字列表：在物品说明里按种类列出来，同种合并、多的在前"},
        {"soul", "灵魂出窍", "soul", "灵魂出窍（/fc）", ConfigType::Toggle, b(s.soul), "", "",
         "在聊天里输 /fc：视角离开身体自由飞，身体留在原地；再输 /fc 飞回身体。摇杆移动、跳上升、潜行下降、滑屏转视角，往前推时按疾跑 ×2。/fc speed 数字 改速度。出窍时身体不会挖、放、打。版本不对时不启用。关掉时 /fc 照常发给服务器"},
        {"soul", "灵魂出窍", "soulSpeed", "飞行速度（格/秒）", ConfigType::SliderFloat, std::to_string(s.soulSpeed), "1",
         "100", ""},
        {"soul", "灵魂出窍", "soulMaxDistance", "最远距离（格）", ConfigType::SliderInt, std::to_string(s.soulMaxDistance),
         "8", "256", "离身体超过这么远就拉回来"},
        {"soul", "回到身体", "soulFlyBack", "飞回去", ConfigType::Toggle, b(s.soulFlyBack), "", "",
         "关掉就瞬间回到身体"},
        {"soul", "回到身体", "soulRestoreLook", "恢复出窍前的朝向", ConfigType::Toggle, b(s.soulRestoreLook), "", "", ""},
        {"soul", "回到身体", "soulLeaveOnHit", "身体被打时自动回来", ConfigType::Toggle, b(s.soulLeaveOnHit), "", "",
         "身体死了、换了维度时总是会自动回来"},
        {"soul", "飞行时", "soulSeeBody", "第一人称也能看到自己的身体", ConfigType::Toggle, b(s.soulSeeBody), "", "", ""},
        {"soul", "飞行时", "soulHideHand", "隐藏手", ConfigType::Toggle, b(s.soulHideHand), "", "", ""},
        {"soul", "飞行时", "soulHideHud", "隐藏整个界面", ConfigType::Toggle, b(s.soulHideHud), "", "",
         "手机上可能连聊天按钮也藏起来，要回来时得先关掉这个"},
        {"align", "调试", "debugText", "显示调试信息", ConfigType::Toggle, b(s.debugText), "", "",
         "左上角面板多显示相机、钩子、方块读取等排查问题用的信息；平时关着"},
        {"align", "调试", "dump", "导出调试数据", ConfigType::Button, "", "", "", "发给开发者"},
        {"align", "调试", "exportGameLib", "导出游戏文件", ConfigType::Button, "", "", "",
         "把游戏正在用的 libminecraftpe.so（三百多 MB）复制到 TechKi 文件夹的 game 里。换了游戏版本、要开发者适配时传给他"},
        {"align", "调试", "dumpToggle", "按钮没反应时：拨一下这个开关也会导出", ConfigType::Toggle, "false", "", "", ""},
    };

    // Shapes.
    items.push_back({"shape", "形状", "shapes", "显示形状", ConfigType::Toggle, b(s.shapes), "", "",
                     "圆、球、穹顶这些参考形状，半透明加方块网格，隔着地形也能看到；需要「3D 绘制材质方块」开着"});
    items.push_back({"shape", "形状", "shAdd", "在我脚下新建一个形状", ConfigType::Button, "", "", "", ""});
    if (fig) {
      const auto &f = *fig;
      const auto uses = [&](const char *field) { return render::figureUses(f.kind, field); };
      const auto n = [](int v) { return std::to_string(v); };
      items.push_back({"shape", "编辑形状", "shSel", "选中的形状", ConfigType::Radio, n(figSel), figOptions, "", ""});
      items.push_back({"shape", "编辑形状", "shName", "名字", ConfigType::Text, f.name, "", "", "改完按确定"});
      items.push_back({"shape", "编辑形状", "shKind", "类型", ConfigType::Radio, n(int(f.kind)),
                       render::kFigureKindNames, "", ""});
      if (uses("radius"))
        items.push_back({"shape", "大小", "shRadius", "半径（格）", ConfigType::SliderInt, n(f.radius), "1", "128",
                         f.kind == render::FigureKind::Box || f.kind == render::FigureKind::Pyramid
                             ? "从中心方块到边的格数"
                             : "从中心方块的中心量"});
      if (uses("height"))
        items.push_back({"shape", "大小", "shHeight", "高度（层）", ConfigType::SliderInt, n(f.height), "1", "256",
                         "从中心方块那层往上数"});
      if (uses("topRadius"))
        items.push_back({"shape", "大小", "shTop", "顶面半径", ConfigType::SliderInt, n(f.topRadius), "0", "128", ""});
      if (uses("heightRadius"))
        items.push_back({"shape", "大小", "shHRadius", "竖直半径", ConfigType::SliderInt, n(f.heightRadius), "0",
                         "128", "0 就是和半径一样"});
      if (uses("axis"))
        items.push_back({"shape", "大小", "shAxis", "朝向", ConfigType::Radio, n(f.axis), "竖直,东西躺,南北躺", "",
                         ""});
      if (uses("plane")) {
        items.push_back({"shape", "大小", "shPlane", "平面方向", ConfigType::Radio, n(f.plane),
                         "水平,竖直（东西走向）,竖直（南北走向）", "", ""});
        items.push_back({"shape", "大小", "shWidth", "长（格）", ConfigType::SliderInt, n(f.width), "1", "256", ""});
        items.push_back({"shape", "大小", "shDepth", "宽（格）", ConfigType::SliderInt, n(f.depth), "1", "256", ""});
        items.push_back({"shape", "大小", "shSpacing", "网格间距", ConfigType::SliderInt, n(f.spacing), "1", "32",
                         "1 是整块铺满，大于 1 画成带边框的格子"});
      }
      const bool plane = f.kind == render::FigureKind::Plane;
      items.push_back({"shape", "位置", "shMoveHere", "把它移到我脚下", ConfigType::Button, "", "", "", ""});
      items.push_back({"shape", "位置", "shX", plane ? "角 X" : "中心 X", ConfigType::Text, n(f.x), "", "", ""});
      items.push_back({"shape", "位置", "shY", plane ? "角 Y" : "中心 Y", ConfigType::Text, n(f.y), "", "", ""});
      items.push_back({"shape", "位置", "shZ", plane ? "角 Z" : "中心 Z", ConfigType::Text, n(f.z), "", "", ""});
      items.push_back({"shape", "位置", "shFollow", "跟着我走", ConfigType::Toggle, b(f.follow), "", "",
                       "中心一直在脚下的方块；关掉后留在当时的位置"});
      items.push_back({"shape", "样子", "shStyle", "样式", ConfigType::Radio, n(f.style), "半透明面和网格,只有网格线",
                       "", ""});
      items.push_back({"shape", "样子", "shColor", "颜色", ConfigType::Radio, n(f.color), render::kFigureColorNames, "",
                       ""});
      items.push_back({"shape", "样子", "shVisible", "显示这个形状", ConfigType::Toggle, b(f.visible), "", "", ""});
      items.push_back({"shape", "样子", "shDelete", "删除这个形状", ConfigType::Button, "", "", "", ""});
    }

    if (elsewhere)
      items.insert(std::find_if(items.begin(), items.end(), [](const Item &i) { return i.key == "moveHere"; }) + 1,
                   {"place", "位置", "placeHere", "把投影拿到这里（坐标不变）", ConfigType::Button, "", "", "",
                    "投影不在这个世界或维度里，所以现在不显示；按一下就放在这里的同一个坐标"});
    { // 多个投影
      items.push_back({"place", "其他投影", "extrasShown", "显示其他投影", ConfigType::Toggle, b(s.extrasShown), "", "",
                       "列表里的投影和当前投影一起显示。它们只画缺的方块（3D 绘制时带材质，不然画线框），放对了的不画，"
                       "外框淡紫色、上面写着文件名；轻松放置、打印机、粘贴、错误列表、材料清单只对当前投影"});
      items.push_back({"place", "其他投影", "extraAdd", "把当前投影留一份在这里", ConfigType::Button, "", "", "",
                       "当前投影（文件、位置、方向）加进列表，一直显示在原地；然后在上面换文件或挪位置，"
                       "就是另一个投影。每个世界最多 8 个"});
      if (!extras.empty()) {
        std::vector<std::string> names;
        for (const auto i : extras) {
          const auto &e = s.extras[i];
          names.push_back(e.file + " @ " + std::to_string(e.origin.x) + "," + std::to_string(e.origin.y) + "," +
                          std::to_string(e.origin.z) +
                          (sameDimension(e.dimension, dimension) ? std::string()
                                                                 : std::string("（") + dimensionName(e.dimension) + "）") +
                          (e.visible ? "" : "（隐藏）"));
        }
        const int sel = std::clamp(extraSel, 0, int(extras.size()) - 1);
        const auto &e = s.extras[extras[std::size_t(sel)]];
        items.push_back({"place", "投影列表", "extraSel", "选一个", ConfigType::Radio, std::to_string(sel), joinOptions(names),
                         "", ""});
        items.push_back({"place", "投影列表", "extraVisible", "显示这一个", ConfigType::Toggle, b(e.visible), "", "", ""});
        items.push_back({"place", "投影列表", "extraSwap", "和当前投影互换", ConfigType::Button, "", "", "",
                         "选中的变成当前投影（就能对它轻松放置、打印、粘贴），原来的当前投影放进列表里它的位置"});
        items.push_back({"place", "投影列表", "extraDelete", "从列表里删掉", ConfigType::Button, "", "", "", ""});
      }
    }

    if (server) // or a switch that is on and does nothing looks broken
      for (auto &i : items)
        if (onlyInOwnWorld(i.key)) i.title += "（服务器上用不了）";

    { // the tabs' order, each tab's sections together (older launchers list the items in this order)
      static constexpr std::string_view kTabs[] = {"place", "view", "easy",   "printer", "build", "tools", "shape",
                                                   "wp",    "hud",  "assist", "player",  "soul",  "align"};
      const auto tab = [](std::string_view c) {
        for (std::size_t i = 0; i < std::size(kTabs); i++)
          if (c == kTabs[i]) return i;
        return std::size(kTabs);
      };
      std::unordered_map<std::string, std::size_t> firstSeen; // "tab|section" -> first item
      for (std::size_t i = 0; i < items.size(); i++)
        firstSeen.try_emplace(std::string(items[i].category) + "|" + items[i].section, i);
      std::stable_sort(items.begin(), items.end(), [&](const Item &a, const Item &b) {
        const auto ta = tab(a.category), tb = tab(b.category);
        if (ta != tb) return ta < tb;
        return firstSeen[std::string(a.category) + "|" + a.section] < firstSeen[std::string(b.category) + "|" + b.section];
      });
    }
    return items;
  }

  static std::vector<MenuTab> menuTabs(const std::string &worldTitle) {
    return {
        {"place", "投影", "选结构文件，摆好位置和方向；分层；同时显示好几个投影"},
        {"view", "投影显示", "缺的方块怎么画，屏幕上显示什么"},
        {"easy", "轻松放置", "点投影里缺的格子就放进对的方块：拦下放错的、改方向、点歪了也能放、自动换物品"},
        {"printer", "打印机与粘贴", "自动放好身边缺的方块（联机用「像手放一样」）、一键粘贴整个投影（单人或本机开的世界）"},
        {"build", "报错与替换", "放错了提醒、列出所有错的地方；把投影里的一种方块换成另一种"},
        {"tools", "技术工具", "把世界里框出的一块存成结构文件；漏斗计数器（单人或本机开的世界）"},
        {"shape", "形状", "圆、圆柱、球、方块、圆锥、圆台、金字塔、椭球、穹顶、平面。当前世界：" + worldTitle + "，按世界分开保存"},
        {"wp", "路标", "当前世界：" + worldTitle + "。路标按世界分开保存"},
        {"hud", "信息 HUD", "坐标、朝向、速度、准星方块、亮度、帧率等，联机也能用"},
        {"assist", "视觉", "夜视、区块边界、红石能量、村庄、容器和潜影盒内容"},
        {"player", "玩家", "移动、自动点击、挖掘、物品、放置：替你按键、换工具、补货、换鞘翅、站着往熔炉上放方块"},
        {"soul", "灵魂出窍", "/fc 让视角离开身体自由飞（自由视角），身体留在原地"},
        {"align", "设置与调试", "方块名称语言、投影和画面对不齐时的调整、调试信息"},
    };
  }

  // On the category pages (and in the panel) a detail shows only while the setting it belongs to is on, so a page
  // lists what is in use (the plain list of older launchers shows everything).
  struct ShownWhen {
    std::string_view key, on; // key shows while setting on is on (Truthy), or equals / differs from value
    pl::modmenu::ConfigConditionOpV2 op;
    std::string_view value;
  };
  static const ShownWhen *shownWhen(std::string_view key) {
    using Op = pl::modmenu::ConfigConditionOpV2;
    static constexpr ShownWhen kShownWhen[] = {
        {"layerUp", "layerMode", Op::NotEquals, "0"},     {"layerDown", "layerMode", Op::NotEquals, "0"},
        {"layer", "layerMode", Op::NotEquals, "0"},       {"ghostDetail", "ghostStyle", Op::Equals, "1"},
        {"ghostAlpha", "ghostStyle", Op::Equals, "1"},    {"ghostBlue", "ghostStyle", Op::Equals, "1"},
        {"gl3dLag", "gl3d", Op::Truthy, ""},              {"gl3dSmooth", "gl3d", Op::Truthy, ""},
        {"easyProtect", "easyPlace", Op::Truthy, ""},
        {"easyFix", "easyPlace", Op::Truthy, ""},         {"noInteractEasy", "easyPlace", Op::Truthy, ""},
        {"easyNear", "easyPlace", Op::Truthy, ""},        {"easyLook", "easyPlace", Op::Truthy, ""},
        {"easyAuto", "easyPlace", Op::Truthy, ""},        {"easyAttachLast", "easyPlace", Op::Truthy, ""},
        {"easyAir", "easyPlace", Op::Truthy, ""},
        {"easyPick", "easyPlace", Op::Truthy, ""},        {"easyRate", "easyPlace", Op::Truthy, ""},
        {"printerSpeed", "printer", Op::Truthy, ""},      {"printerHand", "printer", Op::Truthy, ""},
        {"reach", "printer", Op::Truthy, ""},             {"errorNext", "errorList", Op::Truthy, ""},
        {"errorListExtra", "errorList", Op::Truthy, ""},  {"deathTemporary", "deathPoints", Op::Truthy, ""},
        {"hudCorner", "infoHud", Op::Truthy, ""},         {"hudSize", "infoHud", Op::Truthy, ""},
        {"hudCoords", "infoHud", Op::Truthy, ""},         {"hudScaled", "infoHud", Op::Truthy, ""},
        {"hudChunk", "infoHud", Op::Truthy, ""},          {"hudFacing", "infoHud", Op::Truthy, ""},
        {"hudSpeed", "infoHud", Op::Truthy, ""},          {"hudTarget", "infoHud", Op::Truthy, ""},
        {"hudLight", "infoHud", Op::Truthy, ""},          {"hudFps", "infoHud", Op::Truthy, ""},
        {"hudTps", "infoHud", Op::Truthy, ""},            {"hudClock", "infoHud", Op::Truthy, ""},
        {"nightStrength", "nightVision", Op::Truthy, ""}, {"redstoneHideZero", "redstonePower", Op::Truthy, ""},
        {"redstoneRadius", "redstonePower", Op::Truthy, ""}, {"entityBoxRange", "entityBoxes", Op::Truthy, ""},
        {"entityBoxThrough", "entityBoxes", Op::Truthy, ""}, {"edgeMargin", "edgeGuard", Op::Truthy, ""},
        {"attackTicks", "autoAttack", Op::Truthy, ""},    {"useTicks", "autoUse", Op::Truthy, ""},
        {"shulkerGrid", "shulkerTip", Op::Truthy, ""},
        {"toolGuardLeft", "toolGuard", Op::Truthy, ""},   {"autoElytraDurability", "autoElytra", Op::Truthy, ""},
        {"soulSpeed", "soul", Op::Truthy, ""},            {"soulMaxDistance", "soul", Op::Truthy, ""},
        {"soulFlyBack", "soul", Op::Truthy, ""},          {"soulRestoreLook", "soul", Op::Truthy, ""},
        {"soulLeaveOnHit", "soul", Op::Truthy, ""},       {"soulSeeBody", "soul", Op::Truthy, ""},
        {"soulHideHand", "soul", Op::Truthy, ""},         {"soulHideHud", "soul", Op::Truthy, ""},
        {"fov", "fovSource", Op::Equals, "1"},
    };
    for (const auto &w : kShownWhen)
      if (w.key == key) return &w;
    return nullptr;
  }

  bool registerMenu() {
    using Item = MenuItem;
    std::string worldTitle;
    std::vector<Item> items = menuItems(worldTitle);
    pl::modmenu::ModuleBuilder menu(kModuleId, "TechKi");
    menu.modId(mSelf.getId())
        .description(menulimits::fit("把结构投影到世界里，照着搭建。支持基岩版 .mcstructure，以及 Java 版的 .litematic、.schem、.nbt（自动换成基岩版方块）和 StructGenPack 的 .sgpk。结构文件放在：" +
                                         schematicsDir().string() + "；材质包（.zip/.mcpack 或 png 图片）放在：" +
                                         texturesDir().string(),
                                     menulimits::kMaxDescription))
        .defaultEnabled(true)
        .onToggle([](std::string_view, bool on) { instance().mModuleOn = on; })
        .onConfigChanged([](std::string_view id, std::string_view key, std::string_view value) {
          if (id == kModuleId) instance().onConfig(key, value);
        });
    using pl::modmenu::ConfigControlTypeV2;
    pl::modmenu::ConfigSchemaBuilder schema;
    for (const auto &t : menuTabs(worldTitle)) schema.category(t.id, t.title, t.description);
    schema.defaultCategory("place");
    // Within what the launcher takes (MenuLimits.h): past any limit it refuses the whole module. The plain list
    // gets the first 128 entries (older launchers show only it); the category pages get them all.
    namespace ml = menulimits;
    if (items.size() > ml::kMaxNodes / 2) items.resize(ml::kMaxNodes / 2); // room for a section header each
    const auto condition = [](const ShownWhen &w) {
      pl::modmenu::ConfigConditionV2 c;
      c.key = std::string(w.on);
      c.op = w.op;
      c.value = std::string(w.value);
      return c;
    };
    std::size_t optionsLeft = ml::kMaxOptions, plainCount = 0;
    std::unordered_map<std::string, std::vector<std::string>> choices;
    std::string sectionId;
    for (std::size_t i = 0; i < items.size(); i++) {
      const auto &it = items[i];
      // A header that folds starts each section of a page; hidden with its entries when they all are.
      const auto sameSection = [&](const Item &o) {
        return std::string_view(o.category) == it.category && std::string_view(o.section) == it.section;
      };
      if (i == 0 || !sameSection(items[i - 1])) {
        pl::modmenu::ConfigNodeV2 head;
        head.id = sectionId = std::string("sec:") + it.category + ":" + it.section;
        head.category = it.category;
        head.title = it.section;
        head.type = ConfigControlTypeV2::Section;
        head.collapsible = true;
        const ShownWhen *common = shownWhen(it.key);
        for (std::size_t j = i + 1; common && j < items.size() && sameSection(items[j]); j++)
          if (const auto *w = shownWhen(items[j].key); !w || w->on != common->on || w->op != common->op ||
                                                         w->value != common->value)
            common = nullptr;
        if (common) head.visibleWhen.push_back(condition(*common));
        schema.node(std::move(head));
      }
      const bool choice = it.type == ConfigType::Radio;
      const bool slider = it.type == ConfigType::SliderInt || it.type == ConfigType::SliderFloat;
      std::vector<std::string> labels;
      if (choice) {
        std::string_view rest = it.min;
        while (!rest.empty()) {
          const auto comma = rest.find(',');
          labels.push_back(ml::fit(std::string(rest.substr(0, comma)), ml::kMaxString));
          rest = comma == std::string_view::npos ? std::string_view() : rest.substr(comma + 1);
        }
        if (labels.size() > optionsLeft) labels.resize(optionsLeft);
        optionsLeft -= labels.size();
      }
      const std::string title = ml::fit(it.title, ml::kMaxString), hint = ml::fit(it.hint, ml::kMaxDescription),
                        value = ml::fit(it.value, ml::kMaxString);
      if (plainCount < ml::kMaxPlainConfigs) {
        plainCount++;
        menu.config(it.key, ml::fit(hint.empty() ? title : title + "（" + hint + "）", ml::kMaxString), it.type, value,
                    choice   ? ml::join(labels, ml::optionsThatFit(labels, ml::kMaxString))
                    : slider ? it.min
                             : "",
                    slider ? it.max : "");
      }
      pl::modmenu::ConfigNodeV2 node;
      node.id = it.key;
      node.key = it.key;
      node.category = it.category;
      node.section = sectionId;
      node.title = title;
      node.description = hint;
      if (const auto *w = shownWhen(it.key)) node.visibleWhen.push_back(condition(*w));
      node.type = it.type == ConfigType::Toggle        ? ConfigControlTypeV2::Toggle
                  : it.type == ConfigType::SliderInt   ? ConfigControlTypeV2::SliderInt
                  : it.type == ConfigType::SliderFloat ? ConfigControlTypeV2::SliderFloat
                  : it.type == ConfigType::Text        ? ConfigControlTypeV2::Text
                  : it.type == ConfigType::Button      ? ConfigControlTypeV2::Button
                                                       : ConfigControlTypeV2::Choice;
      if (it.type != ConfigType::Button) {
        node.defaultValue = value;
        node.currentValue = value;
        node.hasCurrentValue = true;
      }
      if (slider) {
        node.minValue = it.min;
        node.maxValue = it.max;
      }
      if (choice) {
        for (std::size_t i = 0; i < labels.size(); i++) {
          pl::modmenu::ConfigOptionV2 option;
          option.value = std::to_string(i);
          option.label = labels[i];
          node.options.push_back(std::move(option));
        }
        node.choiceStyle = labels.size() > 4 ? pl::modmenu::ConfigChoiceStyleV2::Dropdown
                                             : pl::modmenu::ConfigChoiceStyleV2::Segmented;
        choices[it.key] = std::move(labels);
      }
      schema.node(std::move(node));
    }
    {
      std::lock_guard lock(mMutex);
      mChoiceLabels = std::move(choices);
    }
    // Looked up at run time: a launcher without category pages still loads the mod, with the plain list.
    using SetSchemaFn = bool (*)(std::string_view, std::string_view);
    static const auto setSchema = reinterpret_cast<SetSchemaFn>(dlsym(
        RTLD_DEFAULT, "_ZN2pl7modmenu19setConfigSchemaJsonENSt6__ndk117basic_string_viewIcNS1_11char_traitsIcEEEES5_"));
    const std::string schemaJson = schema.toJson();
    // Already in the menu with category pages: change them in place. The launcher sees the new revision within a
    // second and redraws the open page where it is; registering again would close it, lose the tab and the scroll
    // position, turn the module back on and start the revision over (an open page then misses the change).
    if (mMenuPages && setSchema && setSchema(kModuleId, schemaJson)) return true;
    pl::modmenu::unregisterModule(kModuleId);
    mMenuPages = false;
    if (!menu.registerModule()) {
      mSelf.getLogger().error("The launcher refused the menu: {} entries", items.size());
      return false;
    }
    mSelf.getLogger().info("Menu: {} entries, {} in the plain list", items.size(), plainCount);
    mMenuPages = setSchema && setSchema(kModuleId, schemaJson);
    if (!mMenuPages) mSelf.getLogger().warn("Category menu not taken; the plain list stays");
    return true;
  }

  /** Whether a menu value differs from the placement now (the menu may send back what it shows). mMutex held. */
  bool changesPlacement(std::string_view key, std::string_view value) const {
    const auto &p = mSettings.placement;
    const auto v = parseInt(value);
    if (key == "x") return v && *v != p.origin.x;
    if (key == "y") return v && *v != p.origin.y;
    if (key == "z") return v && *v != p.origin.z;
    if (key == "rot") return v && (*v & 3) != p.transform.rot;
    if (key == "mirrorX") return parseBool(value) != p.transform.mirrorX;
    if (key == "mirrorZ") return parseBool(value) != p.transform.mirrorZ;
    if (key == "file") return v && *v >= 0 && std::size_t(*v) < mFiles.size() && mFiles[std::size_t(*v)] != p.file;
    if (key == "layerMode") return v && *v != int(p.layerMode);
    if (key == "layer") return v && *v != p.layer;
    return true; // moveHere
  }

  void onConfig(std::string_view key, std::string_view value) {
    mSelf.getLogger().info("Config {} = {}", key, value);
    // A choice comes back as its number; should a menu send the label instead, turn it into the number.
    std::string choiceIndex;
    if (!parseInt(value)) {
      std::lock_guard lock(mMutex);
      if (auto it = mChoiceLabels.find(std::string(key)); it != mChoiceLabels.end())
        for (std::size_t i = 0; i < it->second.size(); i++)
          if (it->second[i] == value) choiceIndex = std::to_string(i);
    }
    if (!choiceIndex.empty()) value = choiceIndex;
    if (value == "true" && onlyInOwnWorld(key)) {
      std::unique_lock lock(mMutex);
      const bool server = onServer();
      lock.unlock();
      if (server) notice("这个功能在别人的服务器上用不了，回到单人世界或自己开的世界才有用");
    }
    if (key == "rescan") {
      mRescan = true; // re-registering from inside the callback is unsafe; the worker does it
      return;
    }
    if (key == "addWaypoint") {
      mAddWaypoint = true; // the worker knows where the player stands
      return;
    }
    if (key == "wpMoveHere") {
      mWpMoveHere = true;
      return;
    }
    if (key == "shAdd") {
      mAddFigure = true;
      return;
    }
    if (key == "shMoveHere") {
      mFigMoveHere = true;
      return;
    }
    if (key.size() > 2 && key.starts_with("sh") && key[2] >= 'A' && key[2] <= 'Z') { // the selected shape
      editFigure(key, value);
      return;
    }
    if (key == "wpSel" || key == "wpName" || key == "wpColor" || key == "wpDelete" || key == "clearDeaths") {
      editWaypoint(key, value);
      return;
    }
    if (key == "moveHere" || key == "moveSaved" || key == "placeHere" || key == "file" || key == "x" || key == "y" ||
        key == "z" || key == "rot" || key == "mirrorX" || key == "mirrorZ" || key == "extraSwap") {
      std::lock_guard lock(mMutex);
      if (mSettings.locked && changesPlacement(key, value)) {
        mNotice = "投影已锁定：先关掉菜单里的「锁定投影位置」再改";
        mNoticeUntil = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        mMenuDirty = true; // put the menu back to the locked values
        return;
      }
    }
    if (key == "moveHere") {
      mMoveHere = true;
      return;
    }
    if (key == "moveSaved") {
      mMoveSaved = true;
      return;
    }
    if (key == "paste") {
      const auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count();
      if (nowMs < mPasteArmedUntil.exchange(0)) {
        mPasteRequest = true;
        notice("正在准备粘贴…");
      } else {
        mPasteArmedUntil = nowMs + 6000;
        notice("再按一次「一键粘贴」确认：会直接改动世界（只在单人/本机世界有效），建议先备份存档");
      }
      return;
    }
    if (key == "pasteStop") {
      mPasteStop = true;
      notice(game::server::undoing() ? "已停止撤销：剩下的再按「撤销上次粘贴」接着撤" : "已停止粘贴");
      return;
    }
    if (key == "errorNext") {
      mErrorSel++;
      return;
    }
    if (key == "replaceAimed" || key == "replaceUndo" || key == "replaceClear") {
      mReplaceAsk = key == "replaceAimed" ? 1 : key == "replaceUndo" ? 2 : 3;
      return;
    }
    if (key == "pasteUndo") {
      const auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count();
      const auto info = game::server::undoInfo();
      if (!info.pastes) {
        notice("没有可以撤销的粘贴（只记得这次进世界后、同一维度里的）");
      } else if (nowMs < mUndoArmedUntil.exchange(0)) {
        mPasteUndo = true;
        mPasteShown = true;
        notice("正在撤销上次粘贴：放回 " + std::to_string(info.blocks) + " 个方块" +
               (info.partial ? "（那次太大，只记下了前面这些）" : ""));
      } else {
        mUndoArmedUntil = nowMs + 6000;
        notice("再按一次「撤销上次粘贴」确认：放回 " + std::to_string(info.blocks) + " 个方块（还能撤销 " +
               std::to_string(info.pastes) + " 次）");
      }
      return;
    }
    if (key == "selCorner1" || key == "selCorner2" || key == "hopperAim") {
      if (!game::server::inLocalWorld() && (key == "hopperAim" || !seesServer())) {
        notice(key == "hopperAim" ? "只在单人或本机开的世界能用" : "进了世界才能用");
        return;
      }
      const int id = key == "selCorner1" ? kLookCorner1 : key == "selCorner2" ? kLookCorner2 : kLookHopper;
      mServerWantedUntil = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now().time_since_epoch())
                               .count() +
                           5000;
      game::server::requestLook(id, id == kLookHopper ? 6.0 : 64.0);
      return;
    }
    if (key == "saveSel") {
      mSaveRequest = true;
      return;
    }
    if (key == "selProjection") {
      mSelectProjection = true;
      return;
    }
    if (key == "selHere1" || key == "selHere2") {
      mSelHere = key == "selHere1" ? 1 : 2;
      return;
    }
    if (key == "hopperReset") {
      game::server::resetHoppers();
      notice("漏斗计数器已清零");
      return;
    }
    if (key == "exportGameLib") {
      exportGameLib();
      return;
    }
    if (key == "dump" || key == "dumpToggle") {
      mDump = true;
      notice("正在导出调试数据…");
      return;
    }
    std::lock_guard lock(mMutex);
    auto &p = mSettings.placement;
    const auto change = [&](auto &what, const auto &to) { // of the projection: it is put down here then
      if (what == to) return;
      changeHere(true, static_cast<const void *>(&what) == &p.file);
      what = to;
    };
    if ((key == "rot" || key == "mirrorX" || key == "mirrorZ" || key == "layerMode" || key == "layer" || key == "layerUp" ||
         key == "layerDown") &&
        changesPlacement(key, value))
      changeHere(false);
    if (key == "placeHere") {
      changeHere(true);
      mNotice = "投影拿到这里了：" + std::to_string(p.origin.x) + ", " + std::to_string(p.origin.y) + ", " +
                std::to_string(p.origin.z);
      mNoticeUntil = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      mMenuDirty = true;
    } else if (key == "file") {
      if (auto i = parseInt(value); i && *i >= 0 && std::size_t(*i) < mFiles.size()) change(p.file, mFiles[std::size_t(*i)]);
    } else if (key == "x") {
      if (auto v = parseInt(value)) change(p.origin.x, *v);
    } else if (key == "y") {
      if (auto v = parseInt(value)) change(p.origin.y, *v);
    } else if (key == "z") {
      if (auto v = parseInt(value)) change(p.origin.z, *v);
    } else if (key == "rot") {
      if (auto v = parseInt(value)) p.transform.rot = *v & 3;
    } else if (key == "showTarget") {
      mSettings.showTarget = parseBool(value);
    } else if (key == "ghostStyle") {
      if (auto v = parseInt(value)) mSettings.ghostStyle = std::clamp(*v, 0, 1);
    } else if (key == "ghostDetail") {
      if (auto v = parseInt(value)) mSettings.ghostDetail = *v <= 0 ? 0 : *v >= 4 ? 16 : *v == 3 ? 4 : *v;
    } else if (key == "ghostAlpha") {
      mSettings.ghostAlpha = std::clamp(float(std::atof(std::string(value).c_str())), 0.1f, 1.0f);
    } else if (key == "ghostBlue") {
      mSettings.ghostBlue = parseBool(value);
    } else if (key == "gl3dLag") {
      if (auto v = parseInt(value)) mSettings.gl3dLag = std::clamp(*v, 0, 4);
    } else if (key == "gl3dSmooth") {
      mSettings.gl3dSmooth = parseBool(value);
    } else if (key == "gl3d") {
      mSettings.gl3d = parseBool(value);
      if (mSettings.gl3d) mGlCrashed = false;
    } else if (key == "locked") {
      mSettings.locked = parseBool(value);
      mNotice = mSettings.locked ? "投影位置已锁定" : "投影位置已解锁";
      mNoticeUntil = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    } else if (key == "autoSelect") {
      mSettings.autoSelect = parseBool(value);
    } else if (key == "easyPlace") {
      mSettings.easyPlace = parseBool(value);
    } else if (key == "easyProtect") {
      mSettings.easyProtect = parseBool(value);
    } else if (key == "easyFix") {
      mSettings.easyFix = parseBool(value);
    } else if (key == "easyPick") {
      mSettings.easyPick = parseBool(value);
    } else if (key == "placeRestrict") {
      if (auto v = parseInt(value)) mSettings.placeRestrict = std::clamp(*v, 0, 4);
    } else if (key == "easyNear") {
      mSettings.easyNear = parseBool(value);
    } else if (key == "easyLook") {
      mSettings.easyLook = parseBool(value);
    } else if (key == "easyAuto") {
      mSettings.easyAuto = parseBool(value);
    } else if (key == "easyAttachLast") {
      mSettings.easyAttachLast = parseBool(value);
    } else if (key == "quietObservers") {
      mSettings.quietObservers = parseBool(value);
    } else if (key == "noInteract" || key == "noInteractEasy") {
      mSettings.noInteract = parseBool(value);
    } else if (key == "easyAir") {
      mSettings.easyAir = parseBool(value);
    } else if (key == "easyRate") {
      if (auto v = parseInt(value)) mSettings.easyRate = std::clamp(*v, 5, 40);
    } else if (key == "printer") {
      mSettings.printer = parseBool(value);
    } else if (key == "printerHand") {
      mSettings.printerHand = parseBool(value);
    } else if (key == "printerSpeed") {
      if (auto v = parseInt(value)) mSettings.printerSpeed = std::clamp(*v, 1, 60);
    } else if (key == "reach") {
      mSettings.reach = std::clamp(float(std::atof(std::string(value).c_str())), 2.0f, 8.0f);
    } else if (key == "pasteAir") {
      mSettings.pasteAir = parseBool(value);
    } else if (key == "chineseNames") {
      mSettings.chineseNames = parseBool(value);
    } else if (key == "waypoints") {
      mSettings.waypoints = parseBool(value);
    } else if (key == "deathPoints") {
      mSettings.deathPoints = parseBool(value);
    } else if (key == "deathTemporary") {
      mSettings.deathTemporary = parseBool(value);
      for (auto &w : mWp.points)
        if (w.death) w.temporary = mSettings.deathTemporary;
      saveWaypointsLocked();
    } else if (key == "nightVision") {
      mSettings.nightVision = parseBool(value);
    } else if (key == "nightStrength") {
      if (auto v = parseInt(value)) mSettings.nightStrength = std::clamp(*v, 0, 100);
    } else if (key == "infoHud") {
      mSettings.infoHud = parseBool(value);
    } else if (key == "hudCorner") {
      if (auto v = parseInt(value)) mSettings.hudCorner = std::clamp(*v, 0, 2);
    } else if (key == "hudSize") {
      if (auto v = parseInt(value)) mSettings.hudSize = std::clamp(*v, 12, 36);
    } else if (key == "hudCoords") {
      mSettings.hudCoords = parseBool(value);
    } else if (key == "hudScaled") {
      mSettings.hudScaled = parseBool(value);
    } else if (key == "hudChunk") {
      mSettings.hudChunk = parseBool(value);
    } else if (key == "hudFacing") {
      mSettings.hudFacing = parseBool(value);
    } else if (key == "hudSpeed") {
      mSettings.hudSpeed = parseBool(value);
    } else if (key == "hudTarget") {
      mSettings.hudTarget = parseBool(value);
    } else if (key == "hudLight") {
      mSettings.hudLight = parseBool(value);
    } else if (key == "hudFps") {
      mSettings.hudFps = parseBool(value);
    } else if (key == "hudTps") {
      mSettings.hudTps = parseBool(value);
    } else if (key == "hudClock") {
      mSettings.hudClock = parseBool(value);
    } else if (key == "entityBoxes") {
      mSettings.entityBoxes = parseBool(value);
      mBoxTallyUntil = mSettings.entityBoxes ? steadyMs() + kBoxTallyMs : 0;
    } else if (key == "entityBoxRange") {
      if (auto v = parseInt(value)) mSettings.entityBoxRange = std::clamp(*v, 8, 64);
    } else if (key == "entityBoxThrough") {
      mSettings.entityBoxThrough = parseBool(value);
    } else if (key == "villages") {
      mSettings.villages = parseBool(value);
    } else if (key == "villageLinks") {
      mSettings.villageLinks = parseBool(value);
    } else if (key == "villageGolem") {
      mSettings.villageGolem = parseBool(value);
    } else if (key == "chunkBorders") {
      mSettings.chunkBorders = parseBool(value);
    } else if (key == "redstonePower") {
      mSettings.redstonePower = parseBool(value);
    } else if (key == "redstoneHideZero") {
      mSettings.redstoneHideZero = parseBool(value);
    } else if (key == "shapes") {
      mSettings.shapes = parseBool(value);
    } else if (key == "autoSprint") {
      mSettings.autoSprint = parseBool(value);
    } else if (key == "edgeGuard") {
      mSettings.edgeGuard = parseBool(value);
    } else if (key == "edgeMargin") {
      if (auto v = parseInt(value)) mSettings.edgeMargin = std::clamp(*v, 5, 60);
    } else if (key == "autoAttack") {
      mAutoAttack = parseBool(value);
    } else if (key == "holdAttack") {
      mHoldAttack = parseBool(value);
    } else if (key == "autoUse") {
      mAutoUse = parseBool(value);
    } else if (key == "useTicks") {
      if (auto v = parseInt(value)) mSettings.useTicks = std::clamp(*v, 1, 40);
    } else if (key == "toolSwitch") {
      mSettings.toolSwitch = parseBool(value);
    } else if (key == "noBreakCooldown") {
      mSettings.noBreakCooldown = parseBool(value);
    } else if (key == "toolGuard") {
      mSettings.toolGuard = parseBool(value);
    } else if (key == "toolGuardLeft") {
      if (auto v = parseInt(value)) mSettings.toolGuardLeft = std::clamp(*v, 1, 50);
    } else if (key == "autoElytra") {
      mSettings.autoElytra = parseBool(value);
    } else if (key == "autoElytraDurability") {
      if (auto v = parseInt(value)) mSettings.autoElytraDurability = std::clamp(*v, 0, 1000);
    } else if (key == "containerPreview") {
      mSettings.containerPreview = parseBool(value);
    } else if (key == "shulkerTip") {
      mSettings.shulkerTip = parseBool(value);
    } else if (key == "shulkerGrid") {
      if (auto v = parseInt(value)) mSettings.shulkerGrid = *v == 0;
    } else if (key == "attackTicks") {
      if (auto v = parseInt(value)) mSettings.attackTicks = std::clamp(*v, 1, 40);
    } else if (key == "redstoneRadius") {
      if (auto v = parseInt(value)) mSettings.redstoneRadius = std::clamp(*v, 4, 24);
    } else if (key == "restock") {
      mSettings.restock = parseBool(value);
      mNotice = mSettings.restock ? "自动补货已开启（生存模式；别人的服务器上只换快捷栏里的）" : "自动补货已关闭";
      mNoticeUntil = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    } else if (key == "hotReload") {
      mSettings.hotReload = parseBool(value);
      mNotice = mSettings.hotReload ? "热加载已开启：结构文件有变动会自动刷新" : "热加载已关闭：改了文件请点「重新扫描文件夹」";
      mNoticeUntil = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    } else if (key == "errorList") {
      mSettings.errorList = parseBool(value);
    } else if (key == "errorListExtra") {
      mSettings.errorListExtra = parseBool(value);
    } else if (key == "selX1" || key == "selY1" || key == "selZ1" || key == "selX2" || key == "selY2" || key == "selZ2") {
      const auto v = parseInt(value);
      if (!v) return;
      int *f = key == "selX1" ? &mSettings.selX1 : key == "selY1" ? &mSettings.selY1 : key == "selZ1" ? &mSettings.selZ1
             : key == "selX2" ? &mSettings.selX2 : key == "selY2" ? &mSettings.selY2 : &mSettings.selZ2;
      *f = std::clamp(*v, -30000000, 30000000);
      takeSelection();
      mMenuDirty = true; // the size in the descriptions
    } else if (key == "extrasShown") {
      mSettings.extrasShown = parseBool(value);
    } else if (key == "extraAdd" || key == "extraSel" || key == "extraVisible" || key == "extraSwap" ||
               key == "extraDelete") {
      auto &list = mSettings.extras;
      auto listed = extrasListed(); // mExtraSel counts these
      auto say = [&](std::string t) {
        mNotice = std::move(t);
        mNoticeUntil = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      };
      mMenuDirty = true;
      if (key == "extraAdd") {
        if (p.file.empty()) return say("还没有当前投影");
        if (!inThisWorld(p.world) && !worldHere().empty()) return say(whyElsewhere() + "：先把它拿到这里来");
        if (listed.size() >= Settings::kMaxExtras) return say("其他投影最多 8 个：先删掉一个");
        schematic::Placement e = p;
        e.visible = true;
        e.layerMode = schematic::LayerMode::All;
        e.layer = 0;
        list.push_back(std::move(e));
        mExtraSel = int(listed.size());
        mSettings.extrasShown = true;
        say("已留一份在原地（其他投影 " + std::to_string(listed.size() + 1) +
            " 个）：现在换文件或挪位置就是另一个投影");
      } else if (listed.empty()) {
        return;
      } else {
        const int sel = std::clamp(mExtraSel, 0, int(listed.size()) - 1);
        const auto at = listed[std::size_t(sel)];
        auto &e = list[at];
        if (key == "extraSel") {
          if (auto v = parseInt(value)) mExtraSel = std::clamp(*v, 0, int(listed.size()) - 1);
        } else if (key == "extraVisible") {
          e.visible = parseBool(value);
        } else if (key == "extraSwap") {
          const bool stays = !inThisWorld(p.world) && !worldHere().empty(); // another world's: it is left there
          if (stays) mSettings.putDown(worldHere(), mWorldName, mDimension);
          schematic::Placement now = p;
          p.file = e.file;
          p.world = e.world;
          p.origin = e.origin;
          p.dimension = e.dimension;
          p.transform = e.transform;
          p.layerMode = schematic::LayerMode::All;
          p.layer = 0;
          if (stays) {
            say("当前投影换成了 " + p.file);
            list.erase(list.begin() + std::ptrdiff_t(at));
          } else {
            e.file = now.file;
            e.world = now.world;
            e.origin = now.origin;
            e.dimension = now.dimension;
            e.transform = now.transform;
            e.visible = true;
            say("当前投影换成了 " + p.file + "，原来的 " + now.file + " 放进了列表");
          }
        } else {
          say("已删掉 " + e.file);
          list.erase(list.begin() + std::ptrdiff_t(at));
          mExtraSel = std::clamp(sel, 0, std::max(0, int(listed.size()) - 2));
        }
      }
    } else if (key == "selShow") {
      mSettings.selShow = parseBool(value);
      if (mSettings.selShow && !selectionHere()) takeSelection(), mMenuDirty = true;
    } else if (key == "saveName") {
      std::size_t n = std::min<std::size_t>(value.size(), 120);
      while (n > 0 && n < value.size() && (static_cast<unsigned char>(value[n]) & 0xC0) == 0x80) n--; // no half character
      mSettings.saveName = std::string(value.substr(0, n));
    } else if (key == "saveFormat") {
      if (auto v = parseInt(value)) mSettings.saveFormat = std::clamp(*v, 0, 1);
    } else if (key == "hopperCounter") {
      mSettings.hopperCounter = parseBool(value);
    } else if (key == "errorAlert") {
      mSettings.errorAlert = parseBool(value);
      mNotice = mSettings.errorAlert ? "报错模式已开启：放错的方块标出来并提醒" : "报错模式已关闭：不标放错的方块，不提醒";
      mNoticeUntil = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    } else if (key == "showExtra") {
      mSettings.showExtra = parseBool(value);
    } else if (key == "showPanel") {
      mSettings.showPanel = parseBool(value);
    } else if (key == "mirrorX") {
      p.transform.mirrorX = parseBool(value);
    } else if (key == "mirrorZ") {
      p.transform.mirrorZ = parseBool(value);
    } else if (key == "layerMode") {
      if (auto v = parseInt(value)) p.layerMode = static_cast<schematic::LayerMode>(std::clamp(*v, 0, 2));
    } else if (key == "layerUp" || key == "layerDown") {
      // Building goes bottom up: from "all", start showing this layer and below.
      if (p.layerMode == schematic::LayerMode::All) p.layerMode = schematic::LayerMode::Below;
      p.layer = std::clamp(p.layer + (key == "layerUp" ? 1 : -1), 0, mLayerMax.load());
      mMenuDirty = true; // the slider shows the new value once the menu is rebuilt
      mNotice = "第 " + std::to_string(p.layer) + " 层"; // mMutex is held: no notice()
      mNoticeUntil = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    } else if (key == "layer") {
      if (auto v = parseInt(value)) p.layer = std::clamp(*v, 0, mLayerMax.load());
    } else if (key == "materials") {
      mSettings.materials = parseBool(value);
    } else if (key == "signText") {
      mSettings.signText = parseBool(value);
    } else if (key == "entities") {
      mSettings.entities = parseBool(value);
    } else if (key == "preview") {
      mSettings.preview = parseBool(value);
    } else if (key == "radius") {
      if (auto v = parseInt(value)) mSettings.radius = std::clamp(*v, 2, 64);
    } else if (key == "showAll") {
      if (auto v = parseInt(value)) mSettings.showAll = *v == 1;
    } else if (key == "alignTest") {
      mSettings.alignTest = parseBool(value);
    } else if (key == "fovHorizontal") {
      mSettings.fovHorizontal = parseBool(value);
    } else if (key == "flipForward") {
      mSettings.flipForward = parseBool(value);
    } else if (key == "soul") {
      mSettings.soul = parseBool(value);
    } else if (key == "soulSpeed") {
      mSettings.soulSpeed = std::clamp(float(std::atof(std::string(value).c_str())), 1.0f, 100.0f);
    } else if (key == "soulMaxDistance") {
      if (auto v = parseInt(value)) mSettings.soulMaxDistance = std::clamp(*v, 8, 256);
    } else if (key == "soulFlyBack") {
      mSettings.soulFlyBack = parseBool(value);
    } else if (key == "soulRestoreLook") {
      mSettings.soulRestoreLook = parseBool(value);
    } else if (key == "soulLeaveOnHit") {
      mSettings.soulLeaveOnHit = parseBool(value);
    } else if (key == "soulSeeBody") {
      mSettings.soulSeeBody = parseBool(value);
    } else if (key == "soulHideHand") {
      mSettings.soulHideHand = parseBool(value);
    } else if (key == "soulHideHud") {
      mSettings.soulHideHud = parseBool(value);
    } else if (key == "debugText") {
      mSettings.debugText = parseBool(value);
    } else if (key == "fovSource") {
      if (auto v = parseInt(value)) mSettings.fovSource = std::clamp(*v, 0, 7);
      applyFovSource(mSettings);
    } else if (key == "fov") {
      if (auto v = parseInt(value)) mSettings.fovY = float(std::clamp(*v, 30, 170));
    } else if (key == "lineWidth") {
      mSettings.lineWidth = std::clamp(float(std::atof(std::string(value).c_str())), 1.0f, 8.0f);
    } else {
      return;
    }
    saveSettings(settingsFile(), mSettings);
  }

  std::shared_ptr<LoadedFile> ensureLoaded(const std::string &file) {
    {
      std::lock_guard lock(mMutex);
      if (mLoaded && mLoaded->name == file) return mLoaded;
    }
    auto lf = loadFile(file);
    std::lock_guard lock(mMutex);
    mLoaded = lf;
    return lf;
  }

  /** Another projection's file: the shown one's when it is the same, else loaded once (worker thread). */
  std::shared_ptr<LoadedFile> extraFile(const std::string &file) {
    {
      std::lock_guard lock(mMutex);
      if (mLoaded && mLoaded->name == file) return mLoaded;
    }
    if (auto it = mExtraFiles.find(file); it != mExtraFiles.end()) return it->second;
    if (mExtraFiles.size() >= 16) mExtraFiles.clear();
    auto lf = loadFile(file);
    mExtraFiles[file] = lf;
    return lf;
  }

  std::shared_ptr<LoadedFile> loadFile(const std::string &file) {
    auto lf = std::make_shared<LoadedFile>();
    lf->name = file;
    lf->generation = ++mLoadGeneration;
    if (!file.empty()) lf->stamp = stampOf(pathOf(file));
    if (file.empty()) {
      lf->error = "还没有结构文件";
    } else {
      try {
        auto t0 = std::chrono::steady_clock::now();
        auto s = std::make_shared<schematic::McStructure>(schematic::loadStructure(pathOf(file)));
        computeShell(*s, *lf);
        lf->blockCount = s->blockCount();
        lf->structure = std::move(s);
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        mSelf.getLogger().info("Loaded {} in {} ms", file, ms);
      } catch (const std::bad_alloc &) {
        lf->error = "内存不够，读不了这么大的结构";
        mSelf.getLogger().warn("Cannot load {}: out of memory", file);
      } catch (const std::exception &e) {
        lf->error = e.what();
        mSelf.getLogger().warn("Cannot load {}: {}", file, e.what());
      }
    }
    return lf;
  }

  static void computeShell(const schematic::McStructure &s, LoadedFile &lf) {
    auto &out = lf.shell;
    const bool mask = s.size.volume() <= 32'000'000;
    if (mask) lf.exposed.assign(std::size_t(s.size.volume()), false);
    lf.layers.assign(std::size_t(std::max(s.size.y, 0)), false);
    std::size_t n = 0, every = 1;
    render::eachExposed(s, [&](int x, int y, int z) {
      if (mask) lf.exposed[s.index(x, y, z)] = true;
      lf.layers[std::size_t(y)] = true;
      if (out.size() < kMaxPreviewCells) out.push_back({x, y, z});
      if (n++ % every) return;
      lf.spread.push_back({x, y, z});
      if (lf.spread.size() < kMaxPreviewCells) return;
      for (std::size_t i = 0; i * 2 < lf.spread.size(); i++) lf.spread[i] = lf.spread[i * 2]; // from here on half as many
      lf.spread.resize(lf.spread.size() / 2);
      every *= 2;
    });
    if (n <= out.size()) lf.spread = {};
  }

  static void applyFovSource(const Settings &s) {
    game::setProjectionChoice(s.fovSource >= 2 ? s.fovSource - 2 : -1);
  }

  /** The on-screen "投影" switch: lit = projection shown. Turning its module off hides the switch. */
  void registerSwitch() {
    const bool module = pl::modmenu::ModuleBuilder(kSwitchModule, "TechKi · 屏幕开关")
                            .modId(mSelf.getId())
                            .description("屏幕上的「投影」开关：亮着显示投影，暗着隐藏。关掉这一项就不显示开关，投影一直显示。")
                            .defaultEnabled(true)
                            .onToggle([](std::string_view, bool on) {
                              instance().mSwitchModuleOn = on;
                              if (!on) instance().mSwitchOn = false;
                            })
                            .registerModule();
    const bool button = module && pl::modmenu::ButtonBuilder(kSwitchId, "TechKi 开关")
                                      .moduleId(kSwitchModule)
                                      .modId(mSelf.getId())
                                      .label("投影")
                                      .behavior(pl::modmenu::ButtonBehavior::Toggle)
                                      .stylePreset(pl::modmenu::ButtonStylePreset::Accent)
                                      .onEvent([](std::string_view, pl::modmenu::ButtonEvent e, float value) {
                                        if (e != pl::modmenu::ButtonEvent::StateChanged) return;
                                        const bool on = value > 0.5f;
                                        instance().mSwitchOn = on;
                                        instance().mSwitchChanged = on ? 1 : 0;
                                      })
                                      .registerButton();
    if (!button) {
      mSelf.getLogger().warn("Failed to register the on-screen switch");
      mSwitchModuleOn = false; // no switch: always show
    }
  }

  /** The on-screen "材料" switch: lit = materials list shown. Turning its module off leaves the menu setting alone. */
  void registerMaterialsSwitch() {
    const bool module = pl::modmenu::ModuleBuilder(kMatSwitchModule, "TechKi · 材料清单开关")
                            .modId(mSelf.getId())
                            .description("屏幕上的「材料」开关：亮着显示材料清单，暗着隐藏。关掉这一项就不显示开关，由菜单里的设置决定。")
                            .defaultEnabled(true)
                            .onToggle([](std::string_view, bool on) {
                              instance().mMatModuleOn = on;
                              if (!on) instance().mMatSwitchOn = false;
                            })
                            .registerModule();
    const bool button = module && pl::modmenu::ButtonBuilder(kMatSwitchId, "TechKi 材料清单开关")
                                      .moduleId(kMatSwitchModule)
                                      .modId(mSelf.getId())
                                      .label("材料")
                                      .behavior(pl::modmenu::ButtonBehavior::Toggle)
                                      .stylePreset(pl::modmenu::ButtonStylePreset::Accent)
                                      .onEvent([](std::string_view, pl::modmenu::ButtonEvent e, float value) {
                                        if (e == pl::modmenu::ButtonEvent::StateChanged)
                                          instance().mMatSwitchOn = value > 0.5f;
                                      })
                                      .registerButton();
    if (!button) {
      mSelf.getLogger().warn("Failed to register the materials switch");
      mMatModuleOn = false;
    }
  }

  /** The on-screen "扫放" switch: lit = Easy Place taps for the player wherever the crosshair sweeps the projection. */
  void registerSweepSwitch() {
    const bool module = pl::modmenu::ModuleBuilder(kSweepModule, "TechKi · 扫放开关")
                            .modId(mSelf.getId())
                            .description("屏幕上的「扫放」开关（轻松放置用）：亮着时准星扫到投影里缺的格子就自动放，"
                                         "不用一下一下点。只放投影里的。关掉这一项就不显示开关。")
                            .defaultEnabled(true)
                            .onToggle([](std::string_view, bool on) {
                              instance().mSweepModuleOn = on;
                              if (!on) instance().mSweepOn = false;
                            })
                            .registerModule();
    const bool button = module && pl::modmenu::ButtonBuilder(kSweepId, "TechKi 扫放开关")
                                      .moduleId(kSweepModule)
                                      .modId(mSelf.getId())
                                      .label("扫放")
                                      .behavior(pl::modmenu::ButtonBehavior::Toggle)
                                      .stylePreset(pl::modmenu::ButtonStylePreset::Accent)
                                      .onEvent([](std::string_view, pl::modmenu::ButtonEvent e, float value) {
                                        if (e == pl::modmenu::ButtonEvent::StateChanged)
                                          instance().mSweepOn = value > 0.5f;
                                      })
                                      .registerButton();
    if (!button) {
      mSelf.getLogger().warn("Failed to register the sweep switch");
      mSweepModuleOn = false;
    }
  }

  /** The menu's entries as the panel takes them. */
  std::pair<std::vector<ui::Tab>, std::vector<ui::Item>> panelContent() {
    std::string worldTitle;
    const auto items = menuItems(worldTitle);
    // 菜单分七页：投影、分层、放置、显示、玩家、工具、设置
    std::vector<ui::Tab> tabs = {{"place", "投影", ""},  {"layer", "分层", ""}, {"easy", "放置", ""},
                                 {"view", "显示", ""},   {"player", "玩家", ""}, {"tools", "工具", ""},
                                 {"align", "设置", ""}};
    const auto pageOf = [](std::string_view c) -> std::string {
      if (c == "build") return "place";
      if (c == "printer") return "easy";
      if (c == "hud" || c == "assist") return "view";
      if (c == "soul") return "player";
      if (c == "shape" || c == "wp") return "tools";
      if (c == "modules") return "align";
      return std::string(c);
    };
    // 不常用的：「设置」页打开「显示全部设置」才列出来
    static const std::unordered_set<std::string_view> kAdvanced = {
        "hotReload", "moveSaved", "x", "y", "z", "ghostDetail", "ghostAlpha", "ghostBlue", "gl3dSmooth", "gl3dLag",
        "lineWidth", "signText", "entities", "errorListExtra", "selHere1", "selHere2", "selX1", "selY1", "selZ1",
        "selX2", "selY2", "selZ2", "hopperReset", "easyLook", "easyNear", "easyAir", "easyAttachLast", "easyFix",
        "noInteractEasy", "easyRate", "printerSpeed", "reach", "pasteAir", "alignTest", "fovSource", "fov",
        "fovHorizontal", "flipForward", "dump", "dumpToggle", "exportGameLib", "hudSize", "hudScaled", "hudChunk", "hudLight",
        "hudClock", "nightStrength", "redstoneHideZero", "redstoneRadius", "entityBoxRange", "edgeMargin", "attackTicks", "useTicks",
        "toolGuardLeft", "autoElytraDurability", "soulMaxDistance", "soulRestoreLook", "soulSeeBody", "soulHideHand",
        "deathTemporary", "shSpacing", "placeRestrict", "ui:panelScale", "ui:ballScale", "ui:hideInMenus",
        "ui:own", "mod:switch", "mod:ball", "mod:sweep", "mod:mat"};
    std::vector<ui::Item> out;
    out.reserve(items.size());
    for (const auto &it : items) {
      ui::Item u;
      u.tab = std::string_view(it.category) == "place" && std::string_view(it.section) == "分层" ? std::string("layer") : pageOf(it.category);
      u.advanced = kAdvanced.count(it.key) > 0;
      u.section = it.section;
      u.key = it.key;
      u.title = it.title;
      u.hint = it.hint;
      u.value = it.value;
      switch (it.type) {
      case ConfigType::Toggle: u.kind = ui::Kind::Toggle; break;
      case ConfigType::SliderInt: u.kind = ui::Kind::SliderInt; break;
      case ConfigType::SliderFloat: u.kind = ui::Kind::SliderFloat; break;
      case ConfigType::Text: u.kind = ui::Kind::Text; break;
      case ConfigType::Radio: u.kind = ui::Kind::Choice; break;
      default: u.kind = ui::Kind::Button; break;
      }
      if (u.kind == ui::Kind::Choice) {
        std::string_view rest = it.min;
        while (!rest.empty()) {
          const auto comma = rest.find(',');
          u.options.emplace_back(rest.substr(0, comma));
          rest = comma == std::string_view::npos ? std::string_view() : rest.substr(comma + 1);
        }
      } else if (u.kind == ui::Kind::SliderInt || u.kind == ui::Kind::SliderFloat) {
        u.min = it.min;
        u.max = it.max;
      }
      if (const auto *w = shownWhen(it.key)) {
        using Op = pl::modmenu::ConfigConditionOpV2;
        u.shownWhen.push_back({std::string(w->on),
                               w->op == Op::Equals      ? ui::Op::Equals
                               : w->op == Op::NotEquals ? ui::Op::NotEquals
                                                        : ui::Op::Truthy,
                               std::string(w->value)});
      }
      out.push_back(std::move(u));
    }
    bool ownUi, materials, buttons, hideInMenus, menuAll, menuHints;
    float panelScale, ballScale;
    {
      std::lock_guard lock(mMutex);
      menuAll = mSettings.menuAll;
      menuHints = mSettings.menuHints;
      ownUi = mSettings.ownUi;
      hideInMenus = mSettings.hideInMenus;
      materials = mSettings.materials;
      buttons = mSettings.screenButtons;
      panelScale = mSettings.panelScale;
      ballScale = mSettings.ballScale;
    }
    const auto entry = [&](const char *key, const char *section, const char *title, ui::Kind kind, std::string value,
                           const char *hint) {
      ui::Item u;
      u.tab = "align";
      u.section = section;
      u.key = key;
      u.title = title;
      u.kind = kind;
      u.value = std::move(value);
      u.hint = hint;
      u.advanced = kAdvanced.count(u.key) > 0;
      out.push_back(std::move(u));
    };
    const auto module = [&](const char *key, const char *section, const char *title, bool on, const char *hint) {
      entry(key, section, title, ui::Kind::Toggle, on ? "true" : "false", hint);
    };
    const auto slider = [&](const char *key, const char *section, const char *title, float v, const char *min,
                            const char *max, const char *hint) {
      entry(key, section, title, ui::Kind::SliderFloat, ui::formatNumber(v, 0.05, false), hint);
      out.back().min = min;
      out.back().max = max;
    };
    const char *ownHint = "开着：TechKi 自己画菜单、悬浮球、屏幕开关和屏幕上的信息，启动器的模组列表里没有 TechKi。"
                          "关掉后重启游戏，改用启动器的悬浮窗和模组菜单（自己画出了问题时用）";
    mMenuAllNow = menuAll;
    mMenuHintsNow = menuHints;
    // 「设置」页最上面：菜单怎么显示
    module("ui:all", "菜单", "显示全部设置", menuAll,
           "关着时只列常用的；打开后不常用的（速度、范围、对齐、调试这些细项）也列出来");
    module("ui:hints", "菜单", "显示每项的说明", menuHints, "关着时只显示刚点过的那一项的说明");
    std::rotate(out.begin(), out.end() - 2, out.end()); // 排在这一页别的分组前面
    if (mUi == Ui::Own) {
      module("mod:main", "TechKi", "TechKi 总开关", mModuleOn,
             "投影和全部功能的总开关：关掉后投影、屏幕上的信息和各种辅助都停下（悬浮球和这个菜单还能用）");
      slider("ui:panelScale", "大小", "菜单大小", panelScale, "0.5", "1.5", "这个菜单的大小（1 是按屏幕自动选的）");
      slider("ui:ballScale", "大小", "悬浮球大小", ballScale, "0.5", "2", "悬浮球和屏幕开关按钮的大小");
      module("ui:hideInMenus", "显示", "打开游戏界面时隐藏", hideInMenus,
             "打开箱子、背包、暂停菜单等游戏界面时，TechKi 屏幕上的信息、投影方块、悬浮球和按钮都先藏起来，关掉界面再出来");
      module("ui:buttons", "屏幕按钮", "屏幕上也显示开关按钮", buttons,
             "「投影」「扫放」「材料」三个按钮也放在屏幕上（平时在「投影」页最上面开关）；按住可以拖动");
      entry("ui:reset", "屏幕按钮", "悬浮球和按钮回到原位", ui::Kind::Button, "",
            "悬浮球和按钮按住拖动就能换位置；拖丢了点这里");
      module("ui:own", "绘制", "TechKi 自己绘制界面", ownUi, ownHint);
      // The switches that were buttons on the screen: at the top of the first page.
      std::vector<ui::Item> quick;
      const auto add = [&](const char *key, const char *title, bool on, const char *hint) {
        ui::Item u;
        u.tab = "place";
        u.section = "常用开关";
        u.key = key;
        u.title = title;
        u.kind = ui::Kind::Toggle;
        u.value = on ? "true" : "false";
        u.hint = hint;
        quick.push_back(std::move(u));
      };
      add("sw:proj", "显示投影", mSwitchOn, "关掉就把投影藏起来，位置和设置都留着");
      add("sw:sweep", "扫放", mSweepOn,
          "轻松放置用（先在「放置」页打开）：准星扫到投影里缺的格子就自动放，不用一下一下点");
      add("materials", "材料清单", materials, "屏幕上列出还缺哪些材料（和「显示」页的同一项）");
      out.insert(out.begin(), std::make_move_iterator(quick.begin()), std::make_move_iterator(quick.end()));
    } else {
      // TechKi's modules in the launcher's list, switched on and off here too.
      module("mod:main", "TechKi", "TechKi", mModuleOn,
             "投影和全部功能的总开关：关掉后投影、屏幕上的信息和各种辅助都停下（这个菜单还能用）。它的设置就是前面各页");
      module("mod:switch", "TechKi", "TechKi · 屏幕开关", mSwitchModuleOn,
             "屏幕上的「投影」开关：亮着显示投影，暗着隐藏。关掉这一项就不显示开关，投影一直显示");
      module("mod:ball", "TechKi", "TechKi · 悬浮球", mBallModuleOn,
             "就是打开这个菜单的悬浮球。关掉后悬浮球不见了，要在启动器的模组菜单里重新打开");
      module("mod:sweep", "TechKi", "TechKi · 扫放开关", mSweepModuleOn,
             "屏幕上的「扫放」开关（轻松放置用）：亮着时准星扫到投影里缺的格子就自动放，不用一下一下点。只放投影里的。"
             "关掉这一项就不显示开关");
      module("mod:mat", "TechKi", "TechKi · 材料清单开关", mMatModuleOn,
             "屏幕上的「材料」开关：亮着显示材料清单，暗着隐藏。关掉这一项就不显示开关，由菜单里的设置决定");
      module("ui:own", "绘制", "TechKi 自己绘制界面", ownUi, ownHint);
    }
    return {std::move(tabs), std::move(out)};
  }

  bool uiTouch(const pl::input::TouchEvent &e) {
    const Ui mode = mUi.load(std::memory_order_relaxed);
    if (mode == Ui::Pending) return false;
    if (mode == Ui::Launcher) {
      if (!mPanelOpen.load(std::memory_order_relaxed)) return false; // shut: every touch is the game's
      std::lock_guard lock(mPanelMutex);
      const bool taken = mPanel.touch(e.action, e.pointerId, e.x, e.y);
      mPanelOpen = mPanel.isOpen();
      return taken;
    }
    // Own drawing: the ball and the switches are on top, then the open menu; the game gets the rest.
    const float k = mTouchScale.load(std::memory_order_relaxed), x = e.x * k, y = e.y * k;
    std::lock_guard lock(mPanelMutex);
    const bool onTip = touchBoxTip(e.action & 0xff, e.pointerId, x, y);
    if (mFloaters.touch(e.action, e.pointerId, x, y)) return true;
    const bool taken = mPanel.touch(e.action, e.pointerId, x, y);
    mPanelOpen = mPanel.isOpen();
    return taken || onTip;
  }

  /** mPanelMutex held. The next finger down puts the grid away; one on the grid is not the game's. */
  bool touchBoxTip(int action, int pointerId, float x, float y) {
    bool on = false;
    if (action == ui::Panel::kDown || action == ui::Panel::kPointerDown) {
      mLastDown = {x, y, std::chrono::steady_clock::now()};
      const auto &b = mBoxTip;
      on = b.shown && x >= b.x && y >= b.y && x < b.x + b.w && y < b.y + b.h;
      closeBoxTip();
    }
    return mBoxTip.fingers.take(action, pointerId, on);
  }

  /** mPanelMutex held. */
  void closeBoxTip() {
    if (!mBoxTip.shown) return;
    mBoxTip.shown = false;
    game::overlay::submit(game::overlay::kLayerTip, {});
  }

  /** Worker: what the shulker box just tapped holds, beside the finger, until the next touch or the screen is closed. */
  void updateBoxTip(const Settings &s) {
    using namespace std::chrono;
    const float W = float(game::overlay::width()), H = float(game::overlay::height());
    const bool grid = s.shulkerGrid && mUi == Ui::Own && W > 0 && H > 0;
    game::shulkertip::set(s.shulkerTip, s.chineseNames, grid);
    const auto tapped = game::shulkertip::takeTapped();
    std::vector<ui::GridItem> items;
    std::string title = "潜影盒", numbers;
    if (tapped && grid) {
      std::set<std::string_view> kinds;
      int total = 0;
      for (const auto &i : tapped->items) {
        ui::GridItem item{i.slot, game::itemIcon(i.name, i.damage), {}, i.count, -1, i.enchanted};
        if (item.icon.empty()) item.name = schematic::displayName(i.name, s.chineseNames);
        if (const int full = schematic::itemDurability(i.name); full > 0 && i.wear > 0)
          item.left = 1 - float(i.wear) / float(full);
        items.push_back(std::move(item));
        kinds.insert(i.name);
        total += i.count;
      }
      if (auto own = withoutFormatting(tapped->title); !own.empty()) title = std::move(own);
      numbers = std::to_string(kinds.size()) + " 种 " + std::to_string(total) + " 个";
    }
    const auto now = steady_clock::now();
    const bool inScreen = game::screen::menuInWorld();
    std::lock_guard lock(mPanelMutex);
    if (!items.empty() && tapped->at >= mLastDown.at) { // else the player has touched something else since
      const bool here = tapped->at - mLastDown.at < seconds(3);
      auto g = ui::itemGrid(items, title, numbers, W, H, here ? mLastDown.x : W / 2, here ? mLastDown.y : H / 2);
      mBoxTip.shown = true;
      mBoxTip.inScreen = false;
      mBoxTip.x = g.x, mBoxTip.y = g.y, mBoxTip.w = g.w, mBoxTip.h = g.h;
      mBoxTip.until = now + seconds(8);
      game::overlay::submit(game::overlay::kLayerTip, std::move(g.cmds));
    }
    if (inScreen) mBoxTip.inScreen = true;
    if (!grid || !s.shulkerTip || (!inScreen && (mBoxTip.inScreen || now > mBoxTip.until))) closeBoxTip();
  }

  /** The panel's and the ball's draw commands. */
  static std::vector<DrawCommand> toCommands(std::vector<ui::Draw> draws) {
    std::vector<DrawCommand> cmds;
    cmds.reserve(draws.size());
    for (auto &d : draws) {
      DrawCommand c;
      c.type = d.type == ui::Shape::Text       ? DrawCommandType::Text
               : d.type == ui::Shape::Line     ? DrawCommandType::Line
               : d.type == ui::Shape::Triangle ? DrawCommandType::TriangleFilled
                                               : DrawCommandType::RectFilled;
      c.x = d.x;
      c.y = d.y;
      c.w = d.w;
      c.h = d.h;
      c.x3 = d.x3;
      c.y3 = d.y3;
      c.color = d.color;
      c.size = d.size;
      c.text = std::move(d.text);
      cmds.push_back(std::move(c));
    }
    return cmds;
  }

  /** The same commands for the launcher's overlay (when TechKi cannot draw itself). */
  static std::vector<pl::modmenu::DrawCommand> toLauncher(std::vector<DrawCommand> cmds) {
    std::vector<pl::modmenu::DrawCommand> out;
    out.reserve(cmds.size());
    for (auto &c : cmds) {
      pl::modmenu::DrawCommand d;
      d.type = static_cast<pl::modmenu::DrawCommandType>(static_cast<int>(c.type)); // the same order
      d.x = c.x;
      d.y = c.y;
      d.w = c.w;
      d.h = c.h;
      d.x3 = c.x3;
      d.y3 = c.y3;
      d.color = c.color;
      d.size = c.size;
      d.text = std::move(c.text);
      d.imageId = std::move(c.imageId);
      out.push_back(std::move(d));
    }
    return out;
  }

  /** The HUD's screen in the launcher overlay's units (the own drawing scales them up to the frame's pixels). */
  [[nodiscard]] std::pair<float, float> hudSize() const {
    if (mUi == Ui::Own && game::overlay::width() > 0) {
      const float k = mHudScale.load();
      return {float(game::overlay::width()) / k, float(game::overlay::height()) / k};
    }
    const auto surface = pl::modmenu::getHudSurfaceSize();
    return {surface.width > 0 ? surface.width : 1920.0f, surface.height > 0 ? surface.height : 1080.0f};
  }

  void submitHud(std::vector<DrawCommand> cmds) {
    const Ui mode = mUi.load();
    if (mode == Ui::Launcher) {
      pl::modmenu::submitDrawCommands(kModuleId, toLauncher(std::move(cmds)));
      return;
    }
    if (mode != Ui::Own) return;
    if (const float k = mHudScale.load(); k != 1.0f)
      for (auto &c : cmds) {
        c.x *= k;
        c.y *= k;
        c.w *= k;
        c.h *= k;
        c.x3 *= k;
        c.y3 *= k;
        c.size *= k;
      }
    game::overlay::submit(game::overlay::kLayerHud, std::move(cmds));
  }

  /** load(): the own drawing's switches as saved. 投影 and 扫放 are switched in the menu (and on the screen buttons,
   *  if shown); 材料 is the menu's 材料清单 setting itself. Saved by 0.79.0 with the 投影 switch hidden: the
   *  projection was always shown. */
  void applyUiSettings(const Settings &s) {
    game::screen::setHideInMenus(s.hideInMenus);
    mModuleOn = s.moduleOn;
    mSwitchModuleOn = true;
    mSweepModuleOn = true;
    mMatModuleOn = false;
    mSwitchOn = s.switchOn || !s.showSwitch;
    mSweepOn = s.sweepOn && s.showSweep;
    mMatSwitchOn = s.matOn;
  }

  /** mMutex held: the switches into the settings, to be saved. */
  void storeUiSettings(Settings &s) const {
    s.moduleOn = mModuleOn;
    s.showSwitch = mSwitchModuleOn;
    s.showSweep = mSweepModuleOn;
    s.showMat = mMatModuleOn;
    s.switchOn = mSwitchOn;
    s.sweepOn = mSweepOn;
    s.matOn = mMatSwitchOn;
  }

  static std::pair<float *, float *> floaterPlace(Settings &s, std::string_view id) {
    if (id == "ball") return {&s.ballX, &s.ballY};
    if (id == "switch") return {&s.switchX, &s.switchY};
    if (id == "sweep") return {&s.sweepX, &s.sweepY};
    if (id == "mat") return {&s.matX, &s.matY};
    return {nullptr, nullptr};
  }

  /** Worker: TechKi draws its menu, ball, switches and HUD itself once the frame swap is hooked; the launcher's
   *  overlay and module list are used only when that cannot work. */
  void updateUiMode(std::chrono::steady_clock::time_point start) {
    using namespace std::chrono;
    const auto now = steady_clock::now();
    if (mUi == Ui::Pending) {
      bool own;
      {
        std::lock_guard lock(mMutex);
        own = mSettings.ownUi;
      }
      if (!own) {
        useLauncherUi(mUiCrashed ? "上次 TechKi 自己绘制界面时游戏退出了（可在 TechKi 菜单「设置」页打开「显示全部设置」后改回）" : "");
        return;
      }
      if (!mUiFontsTried) {
        mUiFontsTried = true;
        std::string status;
        const bool ok = game::overlay::loadFonts(status);
        mSelf.getLogger().info("{}", status);
        if (!ok) {
          useLauncherUi(status);
          return;
        }
      }
      if (now < mUiTry) return;
      mUiTry = now + seconds(1);
      std::string status;
      if (game::ghostgl::install(status)) {
        if (!game::ghostgl::swapHooked()) {
          useLauncherUi("游戏的画面不经过 eglSwapBuffers");
          return;
        }
        ui::setCharMeasure(&game::overlay::charWidth);
        setUiMarker(true);
        mUiWatch = 0;
        mUiSince = now;
        mUi = Ui::Own;
        mSelf.getLogger().info("Own drawing: TechKi draws its menu, ball, switches and HUD");
      } else if (now - start > seconds(20)) {
        useLauncherUi(status);
      }
      return;
    }
    if (mUi != Ui::Own) return;
    const auto frames = game::overlay::frames();
    if (game::overlay::failed()) {
      useLauncherUi(game::overlay::status());
      return;
    }
    if (frames == 0 && now - mUiSince > seconds(30)) {
      useLauncherUi("游戏的画面没有经过 TechKi");
      return;
    }
    if (mUiWatch == 0 && frames > 0) {
      mUiWatch = 1;
      mUiWatchFrom = frames;
    } else if (mUiWatch == 1 && frames >= mUiWatchFrom + 300) {
      setUiMarker(false);
      mUiWatch = 2;
    }
    // The launcher's overlay units to frame pixels: the HUD keeps the size it had there. Touches come in the view's
    // pixels: the same as the frame's, unless the game draws a smaller frame than the screen.
    const float gw = float(game::overlay::width()), gh = float(game::overlay::height());
    const auto hud = pl::modmenu::getHudSurfaceSize();
    float k = 1;
    if (gw > 0 && gh > 0 && hud.width > 0 && hud.height > 0 &&
        std::abs(hud.width / hud.height - gw / gh) < 0.03f * gw / gh)
      k = std::clamp(gw / hud.width, 0.25f, 4.0f);
    mHudScale = k;
    mTouchScale = k < 0.9f ? k : 1.0f;
  }

  /** Worker: the own drawing could not start (or was switched off): the launcher's overlay and module list. */
  void useLauncherUi(const std::string &why) {
    if (mUi == Ui::Launcher) return;
    mUi = Ui::Launcher;
    mIcons.clear(); // the items' are only in the own drawing
    setUiMarker(false);
    ui::setCharMeasure(nullptr);
    game::overlay::submit(game::overlay::kLayerHud, {});
    game::overlay::submit(game::overlay::kLayerUi, {});
    {
      std::lock_guard lock(mPanelMutex);
      mPanel.setOpen(false);
      mPanelOpen = false;
      closeBoxTip();
    }
    // The launcher's modules say what is on from here on.
    mModuleOn = mSwitchModuleOn = mSweepModuleOn = mMatModuleOn = true;
    mSwitchOn = mSweepOn = mMatSwitchOn = false;
    if (!registerMenu()) mSelf.getLogger().error("Failed to register the Mod Menu module");
    registerSwitch();
    registerMaterialsSwitch();
    registerSweepSwitch();
    registerBall();
    if (!why.empty()) {
      mSelf.getLogger().warn("Own drawing not used: {}", why);
      notice("TechKi 这次用启动器的悬浮窗和模组菜单：" + why);
    }
  }

  /** Worker, own drawing: taps and drags on the ball and the switches, changes in the menu, then what to draw. */
  void updateOwnUi() {
    using namespace std::chrono;
    std::vector<ui::Change> changes;
    std::vector<std::string> taps;
    std::vector<ui::Floater> moved;
    bool launcher = false;
    {
      std::lock_guard lock(mPanelMutex);
      imeToPanel();
      changes = mPanel.takeChanges();
      launcher = mPanel.takeLauncherMenu();
      taps = mFloaters.takeTaps();
      moved = mFloaters.takeMoved();
    }
    bool save = false;
    for (const auto &id : taps) {
      if (id == "ball") {
        std::lock_guard lock(mPanelMutex);
        mPanel.toggle();
        mPanelOpen = mPanel.isOpen();
        continue;
      }
      if (id == "switch") {
        mSwitchOn = !mSwitchOn;
        mSwitchChanged = mSwitchOn ? 1 : 0;
      } else if (id == "sweep") {
        mSweepOn = !mSweepOn;
        notice(mSweepOn ? "扫放：开" : "扫放：关");
      } else if (id == "mat") { // the menu's 材料清单 setting
        bool on;
        {
          std::lock_guard lock(mMutex);
          on = !mSettings.materials;
        }
        onConfig("materials", on ? "true" : "false");
        continue;
      }
      save = true;
    }
    if (!moved.empty()) {
      std::lock_guard lock(mMutex);
      for (const auto &f : moved)
        if (auto [x, y] = floaterPlace(mSettings, f.id); x) {
          *x = f.fx;
          *y = f.fy;
        }
      save = true;
    }
    for (const auto &c : changes) {
      const bool on = c.value == "true";
      if (c.key == "mod:main") {
        mModuleOn = on;
      } else if (c.key == "sw:proj") {
        mSwitchOn = on;
        mSwitchChanged = on ? 1 : 0;
      } else if (c.key == "sw:sweep") {
        mSweepOn = on;
      } else if (c.key == "ui:buttons" || c.key == "ui:panelScale" || c.key == "ui:ballScale" ||
                 c.key == "ui:hideInMenus") {
        std::lock_guard lock(mMutex);
        if (c.key == "ui:hideInMenus") {
          mSettings.hideInMenus = on;
          game::screen::setHideInMenus(on);
        } else if (c.key == "ui:buttons") {
          mSettings.screenButtons = on;
        } else if (const auto v = parseFloat(c.value); v && std::isfinite(*v)) {
          (c.key == "ui:panelScale" ? mSettings.panelScale : mSettings.ballScale) =
              std::clamp(float(*v), 0.5f, c.key == "ui:panelScale" ? 1.5f : 2.0f);
        }
      } else if (c.key == "ui:all" || c.key == "ui:hints") {
        std::lock_guard lock(mMutex);
        (c.key == "ui:all" ? mSettings.menuAll : mSettings.menuHints) = on;
      } else if (c.key == "mod:switch") {
        mSwitchModuleOn = on;
        if (!on) mSwitchOn = false;
      } else if (c.key == "mod:sweep") {
        mSweepModuleOn = on;
        if (!on) mSweepOn = false;
      } else if (c.key == "mod:mat") {
        mMatModuleOn = on;
        if (!on) mMatSwitchOn = false;
      } else if (c.key == "ui:reset") {
        Settings d;
        std::lock_guard lock(mMutex);
        for (const char *id : {"ball", "switch", "sweep", "mat"}) {
          auto [x, y] = floaterPlace(mSettings, id);
          auto [dx, dy] = floaterPlace(d, id);
          *x = *dx;
          *y = *dy;
        }
      } else if (c.key == "ui:own") {
        setOwnUi(on);
      } else {
        onConfig(c.key, c.value);
        continue;
      }
      save = true;
    }
    if (save) {
      std::lock_guard lock(mMutex);
      storeUiSettings(mSettings);
      saveSettings(settingsFile(), mSettings);
    }
    if (launcher) pl::modmenu::requestOpenMenu();

    const float W = float(game::overlay::width()), H = float(game::overlay::height());
    if (W <= 0 || H <= 0) return; // no frame yet
    bool open;
    {
      std::lock_guard lock(mPanelMutex);
      open = mPanel.isOpen();
    }
    mPanelOpen = open;
    const auto now = steady_clock::now();
    if (open && (!mPanelShown || !changes.empty() || now >= mPanelRefresh)) { // values changed elsewhere show up too
      auto [tabs, items] = panelContent();
      std::lock_guard lock(mPanelMutex);
      mPanel.setView(mMenuAllNow, mMenuHintsNow);
      mPanel.setContent(std::move(tabs), std::move(items));
      mPanelRefresh = now + milliseconds(600);
    }
    mPanelShown = open;
    // The menu open: no floating buttons (it has its own ✕); else the ball on top of the screen buttons, if shown.
    std::vector<ui::Floater> list;
    float panelScale, ballScale;
    {
      std::lock_guard lock(mMutex);
      const auto &st = mSettings;
      panelScale = st.panelScale;
      ballScale = st.ballScale;
      if (!open && !game::screen::hideButtons()) { // a chest, the inventory… open: back once it is closed
        if (st.screenButtons) {
          list.push_back({"switch", "投影", false, mSwitchOn, st.switchX, st.switchY});
          list.push_back({"sweep", "扫放", false, mSweepOn, st.sweepX, st.sweepY});
          list.push_back({"mat", "材料", false, st.materials, st.matX, st.matY});
        }
        list.push_back({"ball", "", true, false, st.ballX, st.ballY});
      }
    }
    std::vector<ui::Draw> draws;
    {
      std::lock_guard lock(mPanelMutex);
      mPanel.setScale(panelScale);
      mFloaters.setScale(ballScale);
      mFloaters.set(std::move(list));
      if (open) draws = mPanel.frame(W, H, duration<double>(now.time_since_epoch()).count());
      auto top = mFloaters.frame(W, H);
      draws.insert(draws.end(), std::make_move_iterator(top.begin()), std::make_move_iterator(top.end()));
    }
    game::overlay::submit(game::overlay::kLayerUi, toCommands(std::move(draws)));
    panelKeyboard();
  }

  /** What the input method typed into the panel, and its enter key (mPanelMutex held). */
  void imeToPanel() {
    if (auto text = game::textbox::takeText(); text && mPanel.editing()) {
      mPanel.setEditText(*text);
      mImeText = mPanel.editText();
    }
    if (game::textbox::takeDone() && mPanel.editing()) mPanel.finishEdit();
  }

  /** The keyboard while a value is typed: the input method picked in the system's settings on a hidden text box, or
   *  the launcher's keyboard when that cannot be done. Opened again when the value box is tapped again. Worker. */
  void panelKeyboard() {
    bool editing = false;
    unsigned asks = 0;
    std::string text;
    {
      std::lock_guard lock(mPanelMutex);
      editing = mPanel.isOpen() && mPanel.editing();
      asks = mPanel.keyboardAsks();
      text = mPanel.editText();
    }
    if (editing && (!mKeyboardOn || asks != mKeyboardAsks)) {
      mKeyboardAsks = asks;
      mKeyboardOn = true;
      mImeText = text;
      mKeyboardOwn = game::textbox::show(text);
      if (!mKeyboardOwn) pl::input::showKeyboard();
    } else if (!editing && mKeyboardOn) {
      mKeyboardOn = false;
      if (mKeyboardOwn)
        game::textbox::hide();
      else
        pl::input::hideKeyboard();
    } else if (editing && mKeyboardOwn && text != mImeText) { // TechKi's delete or clear button
      mImeText = text;
      game::textbox::set(text);
    }
  }

  /** 「TechKi 自己绘制界面」: takes effect at the next start. */
  void setOwnUi(bool on) {
    {
      std::lock_guard lock(mMutex);
      if (mSettings.ownUi == on) return;
      mSettings.ownUi = on;
      saveSettings(settingsFile(), mSettings);
    }
    const bool now = mUi == Ui::Own;
    notice(on == now ? "界面：和现在一样" : on ? "重启游戏后 TechKi 自己绘制界面（启动器的模组列表里不再有 TechKi）"
                                                : "重启游戏后改用启动器的悬浮窗和模组菜单");
  }

  bool panelText(const std::string &text) {
    if (!mPanelOpen.load(std::memory_order_relaxed)) return false;
    std::lock_guard lock(mPanelMutex);
    return mPanel.textInput(text);
  }

  bool panelKey(const pl::input::KeyEvent &e) {
    if (!mPanelOpen.load(std::memory_order_relaxed)) return false;
    std::lock_guard lock(mPanelMutex);
    return mPanel.key(e.keyCode, e.unicodeChar, e.isKeyDown);
  }

  /** Worker: what was changed in the panel goes through the same handler as the launcher's menu; then the panel is
   *  drawn (over everything else TechKi draws: the ball's module comes later). */
  void updatePanel() {
    using namespace std::chrono;
    std::vector<ui::Change> changes;
    bool open = false, launcher = false;
    {
      std::lock_guard lock(mPanelMutex);
      imeToPanel();
      changes = mPanel.takeChanges();
      launcher = mPanel.takeLauncherMenu();
      open = mPanel.isOpen();
    }
    for (const auto &c : changes) {
      static constexpr std::pair<std::string_view, const char *> kModules[] = {
          {"mod:main", kModuleId},      {"mod:switch", kSwitchModule}, {"mod:ball", kBallModule},
          {"mod:sweep", kSweepModule}, {"mod:mat", kMatSwitchModule}};
      const auto m = std::find_if(std::begin(kModules), std::end(kModules), [&](const auto &e) { return e.first == c.key; });
      if (c.key == "ui:own") {
        setOwnUi(c.value == "true");
        continue;
      }
      if (m == std::end(kModules)) {
        onConfig(c.key, c.value);
        continue;
      }
      const bool on = c.value == "true";
      pl::modmenu::setModuleEnabled(m->second, on); // as from the launcher's list: its own switch-off runs too
      if (m->second == std::string_view(kBallModule) && !on) { // the panel is drawn under the ball's module
        std::lock_guard lock(mPanelMutex);
        mPanel.setOpen(false);
        open = false;
      }
    }
    mPanelOpen = open;
    if (!changes.empty()) mMenuDirty = true; // the launcher's menu shows the new values too
    if (launcher) pl::modmenu::requestOpenMenu();
    if (!open) {
      if (mPanelShown) pl::modmenu::submitDrawCommands(kBallModule, {});
      mPanelShown = false;
      panelKeyboard();
      return;
    }
    const auto now = steady_clock::now();
    if (!mPanelShown || !changes.empty() || now >= mPanelRefresh) { // values changed elsewhere show up too
      auto [tabs, items] = panelContent();
      std::lock_guard lock(mPanelMutex);
      mPanel.setView(mMenuAllNow, mMenuHintsNow);
      mPanel.setContent(std::move(tabs), std::move(items));
      mPanelRefresh = now + milliseconds(600);
    }
    const auto [W, H] = hudSize();
    std::vector<ui::Draw> draws;
    {
      std::lock_guard lock(mPanelMutex);
      draws = mPanel.frame(W, H, duration<double>(now.time_since_epoch()).count());
    }
    auto cmds = toLauncher(toCommands(std::move(draws)));
    if (cmds.size() > 4000) cmds.resize(4000); // the launcher refuses more than 4096
    pl::modmenu::submitDrawCommands(kBallModule, cmds);
    mPanelShown = true;
    panelKeyboard();
  }

  /** The floating ball: tapped, opens TechKi's own menu (again: shuts it). Moved like the other buttons (the
   *  launcher's button layout). */
  void registerBall() {
    {
      std::lock_guard lock(mPanelMutex);
      mPanel.setTitle("TechKi", versionLabel());
    }
    const bool module = pl::modmenu::ModuleBuilder(kBallModule, "TechKi · 悬浮球")
                            .modId(mSelf.getId())
                            .onToggle([](std::string_view, bool on) { instance().mBallModuleOn = on; })
                            .description("屏幕上的圆形悬浮球（草方块图标）：点一下打开 TechKi 菜单（全部设置和功能都在里面，"
                                         "分页、勾选框、下拉列表、加减按钮），再点一下关上。和其他按钮一样可以拖到别的位置；"
                                         "关掉这一项就不显示。")
                            .defaultEnabled(true)
                            .registerModule();
    const bool button =
        module && pl::modmenu::ButtonBuilder(kBallId, "TechKi 悬浮球")
                      .moduleId(kBallModule)
                      .modId(mSelf.getId())
                      .label("菜单")
                      .behavior(pl::modmenu::ButtonBehavior::Click)
                      .styleColors(0x01FFFFFFu, 0x01FFFFFFu, 0x01FFFFFFu) // almost clear: the round picture is the ball
                      .sizeScale(0.8f, 1.0f)
                      .svgIcon(kBallSvg)
                      .onEvent([](std::string_view, pl::modmenu::ButtonEvent e, float) {
                        if (e != pl::modmenu::ButtonEvent::Click && e != pl::modmenu::ButtonEvent::Up) return;
                        // One tap may come as both: open once.
                        static std::atomic<std::int64_t> last{0};
                        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                                             std::chrono::steady_clock::now().time_since_epoch())
                                             .count();
                        if (now - last.exchange(now) < 400) return;
                        auto &self = instance();
                        std::lock_guard lock(self.mPanelMutex);
                        self.mPanel.toggle();
                        self.mPanelOpen = self.mPanel.isOpen();
                      })
                      .registerButton();
    if (!button) mSelf.getLogger().warn("Failed to register the floating ball");
  }

  [[nodiscard]] bool projectionsOn() const { return !mSwitchModuleOn || mSwitchOn; }
  [[nodiscard]] bool projectionShown() const { return projectionsOn() && !mElsewhere; }

  /** 放置时侦测器不触发: the projection's box and the cells next to it, where an observer may look into it. */
  std::optional<game::observers::Box> quietBox(const Settings &s, const LoadedFile &lf) const {
    if (!s.quietObservers || !(s.easyPlace || s.printer) || !lf.structure || !projectionShown()) return std::nullopt;
    const auto fp = schematic::footprint(lf.structure->size, s.placement.transform.rot);
    const auto &o = s.placement.origin;
    return game::observers::Box{o.x - 1, o.y - 1, o.z - 1, o.x + fp.x, o.y + fp.y, o.z + fp.z};
  }

  /** Whether what was put down in one dimension (-1: not known) belongs in the one the player is in. */
  static bool sameDimension(int of, int now) { return of < 0 || now < 0 || of == now; }

  static constexpr const char *kBringHere =
      "：这里不显示。要拿过来，按「投影」页的「把投影移到我脚下」或「把投影拿到这里（坐标不变）」";

  /** The world the player is in, as Placement::world: empty on the title screen, and when it cannot be told. mMutex held. */
  std::string worldHere() const {
    return !mWorldId.empty() ? mWorldId : mServerSeen >= 3 ? std::string(schematic::Placement::kServer) : std::string();
  }

  /** The title screen, or a world that is not known yet to be a server: nothing is put down there. mMutex held. */
  bool nowhere() const { return worldHere().empty() && (mDimension < 0 || mServerSeen > 0); }

  /** Whether what was put down in this world (Placement::world) is where the player is. mMutex held. */
  bool inThisWorld(const std::string &world) const {
    if (world.empty() || !mWorldKnown) return true; // not known
    return world == schematic::Placement::kServer ? mWorldId.empty() : world == mWorldId;
  }

  /** Whether the selection (保存选区) is in this world and dimension. mMutex held. */
  bool selectionHere() const {
    return inThisWorld(mSettings.selWorld) && sameDimension(mSettings.selDimension, mDimension);
  }

  /** The selection is of this world and dimension from now on. mMutex held. */
  void takeSelection() {
    if (nowhere()) return;
    mSettings.selWorld = worldHere();
    mSettings.selDimension = mDimension;
  }

  /** A corner of the selection set here, both of them when the box was in another world. mMutex held. */
  void setCorner(int corner, int x, int y, int z) {
    auto &m = mSettings;
    const bool both = !selectionHere();
    if (corner == 1 || both) m.selX1 = x, m.selY1 = y, m.selZ1 = z;
    if (corner == 2 || both) m.selX2 = x, m.selY2 = y, m.selZ2 = z;
    takeSelection();
    m.selShow = true;
    saveSettings(settingsFile(), m);
  }

  /** Why the projection is not shown here: "投影在下界，你在别的维度". Empty when it is. mMutex held. */
  std::string whyElsewhere() const {
    const auto &p = mSettings.placement;
    if (!inThisWorld(p.world)) {
      if (p.world == schematic::Placement::kServer) return "投影是在服务器上放的，不在这个世界";
      const auto it = mSettings.worlds.find(p.world);
      return "投影在世界「" + (it != mSettings.worlds.end() && !it->second.name.empty() ? it->second.name : p.world) + "」里，" +
             (mWorldId.empty() ? "不在这里" : "不在这个世界");
    }
    if (!sameDimension(p.dimension, mDimension)) {
      const std::string name = dimensionName(p.dimension); // none: one that a server made
      return "投影在" + (name.empty() ? "另一个维度" : name + "，你在别的维度");
    }
    return {};
  }

  /** 其他投影: which of Settings::extras are this world's (on the title screen: the shown projection's). mMutex held. */
  std::vector<std::size_t> extrasListed() const {
    const auto here = worldHere();
    const auto &of = here.empty() ? mSettings.placement.world : here;
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < mSettings.extras.size(); i++)
      if (const auto &w = mSettings.extras[i].world; w.empty() || of.empty() || w == of) out.push_back(i);
    return out;
  }

  /**
   * Before the projection is changed. Moved or another file (`place`): it is put down here now. Turned, another layer: it
   * is brought here only if it is another world's, whose own stays as it was. mMutex held.
   */
  void changeHere(bool place, bool otherFile = false) {
    const auto here = worldHere();
    if (nowhere() && !otherFile) return; // it stays where it is
    if (place || (!here.empty() && !inThisWorld(mSettings.placement.world))) mSettings.putDown(here, mWorldName, mDimension);
  }

  /** "0.87.1 · 1.26.66": this version, and the game version this package is for. */
  static std::string versionLabel() {
    const auto game = game::packageFor();
    return kVersion + (game.empty() ? std::string() : " · " + std::string(game));
  }

  void notice(std::string text, int seconds = 20) {
    std::lock_guard lock(mMutex);
    mNotice = std::move(text);
    mNoticeUntil = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  }

  /** Block the player stands on: one below the feet. */
  static schematic::Vec3i feetBlock(const game::CameraState &c) {
    return {int(std::floor(c.eyes[0])), int(std::floor(c.feet + 0.01f)) - 1, int(std::floor(c.eyes[2]))};
  }

  void moveToPlayer() {
    const auto cam = game::latestCamera();
    if (!cam.valid) {
      notice("还没拿到相机位置，无法移动");
      return;
    }
    auto f = feetBlock(cam);
    {
      std::lock_guard lock(mMutex);
      changeHere(true);
      mSettings.placement.origin = {f.x, f.y + 1, f.z}; // bottom layer at the feet
      saveSettings(settingsFile(), mSettings);
    }
    mRescan = true; // refresh the X/Y/Z fields in the menu
    notice("投影已移到 " + std::to_string(f.x) + ", " + std::to_string(f.y + 1) + ", " + std::to_string(f.z));
  }

  /** Where the debug files go. The mod folder always works; Download is easier to find but may be refused by Android. */
  std::array<std::filesystem::path, 2> dumpDirs() const { return {mHome / "debug", "/storage/emulated/0/Download/TechKi"}; }

  void dump() {
    auto stamp = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const std::string name = "camera-" + std::to_string(stamp) + ".txt";
    std::string written, lastError;
    for (const auto &dir : dumpDirs()) {
      const auto file = dir / name;
      std::string error;
      if (game::dumpCameraProbe(file, error)) {
        mSelf.getLogger().info("Wrote {}", file.string());
        if (written.empty()) written = file.string();
      } else {
        mSelf.getLogger().warn("Dump to {} failed: {}", file.string(), error);
        lastError = error;
      }
    }
    notice(written.empty() ? "导出失败：" + lastError : "已导出：" + written);
    if (!written.empty()) {
      std::lock_guard lock(mMutex);
      mLastDump = written;
    }
  }

  /**
   * 「导出游戏文件」：把游戏正在用的 libminecraftpe.so 复制到 TechKi/game/（后台线程，三百多 MB）。
   * 文件名带启动器里这个版本文件夹的名字和 build-id 前 8 位。
   */
  void exportGameLib() {
    if (mExporting.exchange(true)) return notice("正在导出游戏文件，等它复制完…");
    if (mExportThread.joinable()) mExportThread.join(); // 上一次的已经结束了
    notice("正在导出游戏文件（三百多 MB，要十几秒）…");
    mExportThread = std::thread([this] {
      std::string msg;
      try {
        msg = copyGameLib();
      } catch (const std::exception &e) { // 没空间、没权限、没内存：说一声，游戏照常
        msg = std::string("导出失败：") + e.what();
      }
      notice(msg);
      mExporting = false;
    });
  }

  /** exportGameLib 的那条线程：复制，返回给玩家看的话。 */
  std::string copyGameLib() {
    std::string why, tag;
    const auto lib = game::findLoadedLib("libminecraftpe.so", why);
    if (!lib) return "导出失败：" + why;
    if (const auto mods = mSelf.getModDir().parent_path(); mods.filename() == "mods")
      for (const char c : mods.parent_path().filename().string())
        tag += std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_' ? c : '_';
    if (!lib->buildId.empty()) tag += (tag.empty() ? "" : "-") + lib->buildId.substr(0, 8);
    const auto to = mHome / "game" / ("libminecraftpe" + (tag.empty() ? std::string() : "-" + tag) + ".so");
    mSelf.getLogger().info("Game library {} (offset {}, {} bytes, build-id {}) -> {}", lib->path, lib->offset, lib->size,
                           lib->buildId, to.string());
    if (!game::copyLoadedLib(*lib, to, why)) return "导出失败：" + why;
    return "已导出：" + to.string() + "（" + std::to_string((lib->size + (1u << 19)) >> 20) + " MB）";
  }

  /** Writes the debug file by itself when the camera is not found (once). */
  void autoDump() {
    if (mAutoDumped) return;
    const auto info = game::cameraProbeInfo();
    if (!info.inWorld || info.cameraFound || info.scans < 3) return;
    mAutoDumped = true;
    dump();
  }

  /** The debug files (200 KB each; until 0.94.1 every start of the game wrote one): the newest few stay. Worker thread. */
  static void pruneDumps(const std::filesystem::path &dir) {
    namespace fs = std::filesystem;
    constexpr std::size_t kKeep = 3;
    std::error_code ec;
    std::vector<fs::path> files;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
      if (isDumpName(it->path().filename().string())) files.push_back(it->path());
    if (files.size() <= kKeep) return;
    std::sort(files.begin(), files.end()); // the number is the time
    for (std::size_t i = 0; i + kKeep < files.size(); i++) fs::remove(files[i], ec);
  }

  /** "camera-1798267187.txt", as dump() names them. */
  static bool isDumpName(std::string_view name) {
    constexpr std::string_view front = "camera-", back = ".txt";
    if (name.size() != front.size() + 10 + back.size() || !name.starts_with(front) || !name.ends_with(back)) return false;
    name.remove_prefix(front.size()), name.remove_suffix(back.size());
    return name.find_first_not_of("0123456789") == std::string_view::npos;
  }

  void workerLoop() {
    using namespace std::chrono;
    const auto start = steady_clock::now();
    auto nextInstall = steady_clock::now();
    auto nextServerInstall = steady_clock::now();
    auto nextGlInstall = steady_clock::now();
    auto nextNightInstall = steady_clock::now();
    auto nextInputInstall = steady_clock::now();
    bool inputDone = false, shulkerDone = false, soulDone = false, easyDone = false, observersDone = false;
    steady_clock::time_point soulOtherCheck{};
    auto nextShulkerInstall = steady_clock::now() + seconds(5);
    std::string inputNoted;
    auto nextHotReload = steady_clock::now() + seconds(2);
    auto nextWaypoints = steady_clock::now();
    bool hooked = false, serverDone = false, glDone = false, nightDone = false;
    int glWatch = 0; // 0 nothing drawn yet, 1 first frames (marker on), 2 fine
    std::uint64_t glWatchFrom = 0;
    std::string wrong; // this package is for another game version: says so on the screen, and hooks nothing of the game
    bool pruned = false;
    const auto round = [&] {
      if (!pruned) {
        pruned = true;
        for (const auto &dir : dumpDirs()) pruneDumps(dir);
      }
      if (wrong.empty()) wrong = game::wrongPackage();
      if (wrong.empty() && !hooked && steady_clock::now() >= nextInstall) { // the other hooks wait for this one
        std::string status;
        hooked = game::installCameraProbe(status);
        mSelf.getLogger().info("Camera probe: {}", status);
        nextInstall = steady_clock::now() + seconds(2);
      }
      if (hooked && !serverDone && steady_clock::now() >= nextServerInstall) {
        std::string status;
        serverDone = game::server::install(status);
        mSelf.getLogger().info("Server bridge: {}", status);
        nextServerInstall = steady_clock::now() + seconds(3);
      }
      game::refreshMap(); // the memory map the server's and the renderer's thread asked for
      if (serverDone) game::server::workerUpdate();
      // 单独的灵魂出窍模组比我们晚加载时，加载时查不到它：过一会儿再查一次
      if (soulDone && soulOtherCheck != steady_clock::time_point{} && steady_clock::now() >= soulOtherCheck) {
        soulOtherCheck = {};
        if (game::soulcam::checkOtherMod())
          notice("灵魂出窍：单独的「灵魂出窍」或旧的 BedrockHolo 还装着，请在 LeviLauncher 里删掉它；这次先不用内置的");
      }
      // 灵魂出窍：一般在加载时已经挂好（这里只取一次结果）；加载时关着、后来才打开的在这里挂
      if (wrong.empty() && !soulDone) {
        bool want;
        {
          std::lock_guard lock(mMutex);
          want = mSettings.soul;
        }
        if (want) {
          std::string status;
          soulDone = game::soulcam::install(status);
          mSelf.getLogger().info("Soul: {}", status);
          if (status.find("没有启用") != std::string::npos || status.find("删掉") != std::string::npos) notice(status);
          soulOtherCheck = steady_clock::now() + seconds(10);
        }
      }
      if (hooked && !nightDone && steady_clock::now() >= nextNightInstall) {
        bool want;
        {
          std::lock_guard lock(mMutex);
          want = mSettings.nightVision;
        }
        if (want) { // hooked only when used, like the 3D drawing
          std::string status;
          nightDone = game::nightvision::install(status);
          mSelf.getLogger().info("Night vision: {}", status);
          if (nightDone && status.find("已接上") == std::string::npos) notice(status);
        }
        nextNightInstall = steady_clock::now() + seconds(2);
      }
      if (hooked && !inputDone && steady_clock::now() >= nextInputInstall) {
        bool want;
        {
          std::lock_guard lock(mMutex);
          want = mSettings.autoSprint || mSettings.edgeGuard || (mSettings.printer && mSettings.printerHand) ||
                 (mSettings.easyPlace && mSettings.easyPick); // the printer and Easy Place tap use through it
        }
        want = want || mAutoAttack || mHoldAttack || mAutoUse;
        if (want) { // hooked only when used
          std::string status;
          inputDone = game::input::install(status);
          mSelf.getLogger().info("Input: {}", status);
        }
        nextInputInstall = steady_clock::now() + seconds(2);
      }
      if (hooked && !easyDone) {
        bool want, alerts; // alerts: only for what the player clicked, so they need the hook as well
        {
          std::lock_guard lock(mMutex);
          want = mSettings.easyPlace || (mSettings.printer && mSettings.printerHand) || mSettings.noInteract ||
                 mSettings.placeRestrict != 0;
          alerts = mSettings.errorAlert;
        }
        if (want || alerts) { // hooked only when used
          std::string status;
          easyDone = game::easy::install(status);
          mSelf.getLogger().info("Easy place: {}", status);
          if (want && status.find("用不了") != std::string::npos) notice(status);
        }
      }
      if (easyDone) game::easy::workerUpdate();
      if (serverDone && !observersDone) {
        bool want;
        {
          std::lock_guard lock(mMutex);
          want = mSettings.quietObservers;
        }
        if (want) { // hooked only when used
          std::string status;
          observersDone = game::observers::install(status);
          mSelf.getLogger().info("Observers: {}", status);
          if (status.find("用不了") != std::string::npos) notice(status);
        }
      }
      if (hooked && !shulkerDone && steady_clock::now() >= nextShulkerInstall) {
        bool want;
        {
          std::lock_guard lock(mMutex);
          want = mSettings.shulkerTip;
        }
        if (want) {
          std::string status;
          shulkerDone = game::shulkertip::install(status);
          mSelf.getLogger().info("Shulker tip: {}", status);
          if (shulkerDone && status.find("已挂钩") == std::string::npos) notice(status);
        }
        nextShulkerInstall = steady_clock::now() + seconds(3);
      }
      if (inputDone) { // say once why it cannot work, if it cannot
        const auto st = game::input::status();
        if (st != inputNoted && (st.find("不") != std::string::npos || st.find("没") != std::string::npos ||
                                 st.find("失败") != std::string::npos)) {
          inputNoted = st;
          notice(st);
        }
      }
      if (hooked && !glDone && steady_clock::now() >= nextGlInstall) {
        bool want;
        {
          std::lock_guard lock(mMutex);
          want = mSettings.gl3d && (mSettings.ghostStyle == 1 || mSettings.redstonePower || mSettings.chunkBorders ||
                                    (mSettings.shapes && !mFigures.empty()));
        }
        if (want) { // hooked only when used: switching it off before the first use leaves the game untouched
          std::string status;
          setGlMarker(true);
          glDone = game::ghostgl::install(status);
          setGlMarker(false);
          mSelf.getLogger().info("3D: {}", status);
        }
        nextGlInstall = steady_clock::now() + seconds(3);
      }
      // The first frames drawn are watched: the marker stays until 600 went through.
      if (glDone && glWatch != 2) {
        const auto frames = game::ghostgl::frames();
        if (glWatch == 0 && frames > 0) {
          setGlMarker(true);
          glWatch = 1;
          glWatchFrom = frames;
        } else if (glWatch == 1 && frames >= glWatchFrom + 600) {
          setGlMarker(false);
          glWatch = 2;
        }
      }
      if (mPasteStop.exchange(false)) game::server::stopPaste();
      if (mPasteUndo.exchange(false)) game::server::undoPaste();
      if (mMoveHere.exchange(false)) moveToPlayer();
      if (const int c = mSelHere.exchange(0)) cornerToPlayer(c);
      if (mDump.exchange(false)) dump();
      if (int c = mSwitchChanged.exchange(-1); c >= 0) notice(c ? "投影：显示" : "投影：隐藏");
      if (hooked) autoDump();
      if (steady_clock::now() >= nextWaypoints || mAddWaypoint || mWpMoveHere || mAddFigure || mFigMoveHere ||
          game::entities::dimension() != mSeenDimension) { // through a portal: not another second in the old one
        nextWaypoints = steady_clock::now() + seconds(1);
        updateWaypoints();
      }
      if (steady_clock::now() >= nextHotReload) {
        nextHotReload = steady_clock::now() + seconds(2);
        bool hot;
        {
          std::lock_guard lock(mMutex);
          hot = mSettings.hotReload;
        }
        if (hot) hotReload();
      }
      if (mRescan.exchange(false)) {
        scanFiles();
        mExtraFiles.clear();
        game::reloadTextures();
        mTexturesRead++;
        mMenuDirty = true;
      }
      if (const int gen = mTexturesRead + game::texturesFoundLater(); gen != mTextureGen) {
        mTextureGen = gen;
        mIcons.clear(); // made again from the new pictures
      }
      if (schematic::nameMissed() && mNamesRead != mTextureGen) { // a block newer than the names in here: the game has its own
        mNamesRead = mTextureGen;
        for (const auto &text : game::packTexts("texts/zh_CN.lang")) schematic::addNames(text);
      }
      updateUiMode(start);
      if (mMenuDirty.exchange(false) && mUi == Ui::Launcher) registerMenu();
      if (mUi == Ui::Launcher)
        updatePanel();
      else if (mUi == Ui::Own)
        updateOwnUi();
      if (!wrong.empty()) {
        submitHud(mModuleOn ? wrongPackageFrame(wrong) : std::vector<DrawCommand>{});
      } else if (mModuleOn) {
        Settings s;
        std::string here;
        bool inWorld = false;
        {
          std::lock_guard lock(mMutex);
          takeWorldHeight();
          s = mSettings;
          here = worldHere();
          inWorld = !nowhere();
          auto why = whyElsewhere();
          // A server's loading screen on the way through a portal: as before it, until the dimension is known again.
          if (why.empty() && !inWorld && mSettings.placement.dimension >= 0) why = mElsewhereWhy;
          if (why != mElsewhereWhy) {
            mElsewhereWhy = std::move(why);
            mMenuDirty = true; // the button that brings it here
          }
          mElsewhere = !mElsewhereWhy.empty();
          if (const bool selected = selectionHere(); selected != mSelectionHere) {
            mSelectionHere = selected;
            mMenuDirty = true;
          }
        }
        auto lf = ensureLoaded(s.placement.file);
        if (mElsewhere && inWorld && lf->structure && projectionsOn()) { // said once, not on every way through a portal
          const auto &o = s.placement.origin;
          auto which = here + "|" + s.placement.file + "|" + std::to_string(o.x) + "," + std::to_string(o.y) + "," +
                       std::to_string(o.z);
          if (which != mElsewhereTold) {
            mElsewhereTold = std::move(which);
            notice(mElsewhereWhy + kBringHere);
          }
        }
        if (lf->structure) { // the layer slider ends at the structure's top layer; so does the layer kept from a taller one
          const int top = schematic::footprint(lf->structure->size, s.placement.transform.rot).y - 1;
          if (top >= 0 && mLayerMax.exchange(top) != top) mMenuDirty = true;
          s.placement.layer = std::clamp(s.placement.layer, 0, std::max(top, 0));
        }
        if (lf->structure && s.entities && s.gl3d && !lf->structure->entities.empty()) requestEntityModels(*lf);
        const auto quiet = quietBox(s, *lf);
        mObserversQuiet = quiet.has_value();
        game::observers::setQuiet(quiet);
        game::server::setPrinter(s.printer, s.printerSpeed);
        game::server::setAutoSelect(s.autoSelect);
        game::server::setRestock(s.restock);
        game::easy::set(
            {s.easyPlace, s.easyProtect, s.easyFix, s.easyAir, s.easyRate, s.easyPick, s.easyNear, s.placeRestrict, s.easyLook,
             s.easyAttachLast});
        game::easy::setHandPrinter(handPrinting(s), s.printerSpeed);
        game::easy::setNoInteract(s.noInteract);
        if (const bool sweep = mSweepModuleOn && mSweepOn; sweep != mSweepWas) {
          mSweepWas = sweep;
          if (sweep)
            notice(!s.easyPlace                  ? "扫放：要先打开轻松放置（菜单「放置」页）"
                   : !game::easy::handReady()    ? "扫放：自动按键没挂上，用不了"
                   : !projectionsOn()            ? "扫放：开了，不过投影现在隐藏着"
                   : !projectionShown()          ? "扫放：开了，不过" + mElsewhereWhy
                                                 : "扫放：开了。准星扫到投影里缺的格子就放，再点一下关掉");
        }
        game::easy::setSweep(sweeping(s), s.flipForward);
        if (auto n = game::easy::takeNote(); n && s.errorAlert) { // 报错模式关着：拦下也不提示
          const std::string where = "（" + std::to_string(n->cell.x) + ", " + std::to_string(n->cell.y) + ", " +
                                    std::to_string(n->cell.z) + "）";
          std::string t = "由轻松放置模式阻止的操作：" + where;
          const auto wanted = [&]() -> const schematic::BlockSpec * { // what the projection has in that place
            const int i = lf->structure ? expectedAt(s, *lf->structure, n->cell.x, n->cell.y, n->cell.z) : -1;
            return i >= 0 && std::size_t(i) < mExpected.size() ? &mExpected[std::size_t(i)] : nullptr;
          };
          switch (n->why) {
          case schematic::easy::Why::WrongItem:
            t += "这一格要" + schematic::displayName(n->item, s.chineseNames);
            if (s.easyPick && !game::server::carries(n->item).value_or(true))
              t += game::server::creativeMode() ? "，这个版本的游戏里没有它" : "，背包里没有";
            break;
          case schematic::easy::Why::NoSupport: t += "这一格旁边没有能贴着放的方块"; break;
          case schematic::easy::Why::NoFloor: t += "这一格下面要先有方块（铁轨、红石线这类放不到空中，沙子会掉下去）"; break;
          case schematic::easy::Why::NoCeiling: t += "这一格上面要先有方块（它是吊着的）"; break;
          case schematic::easy::Why::Follows: t += "这一格是活塞头、门的上半这类，自己会出来，不用放"; break;
          case schematic::easy::Why::WaitSupport:
            t += "现在放方向会错（服务器上改不了方向），先放它要贴着的旁边那格";
            break;
          case schematic::easy::Why::WrongHalf: t += "现在放会和旁边的箱子连错成大箱子，先放" + n->item + "那一格"; break;
          case schematic::easy::Why::FaceBed: {
            std::string dir;
            if (const auto *want = wanted())
              switch (schematic::easy::bedFacing(*want)) {
              case 2: dir = "北"; break;
              case 3: dir = "南"; break;
              case 4: dir = "西"; break;
              case 5: dir = "东"; break;
              default: break;
              }
            t += "床头朝人面朝的方向放，面朝" + (dir.empty() ? std::string("床头那边") : dir) + "再点（不然床头会进别的格子）";
            break;
          }
          case schematic::easy::Why::Stand:
            t += "现在这样放方向会错，" + n->item + "再放";
            break;
          case schematic::easy::Why::WantsAir: t += "投影里这一格是空的"; break;
          case schematic::easy::Why::WantsLiquid:
            t += "投影里这一格是" + std::string(n->item.find("lava") != std::string::npos ? "岩浆" : "水");
            break;
          case schematic::easy::Why::Turned: t = "轻松放置：" + where + "旁边没有合适的面，方向可能和投影不一样"; break;
          case schematic::easy::Why::Sneak: t += "要贴着点了会打开的方块（箱子、漏斗……）放，蹲下再放"; break;
          case schematic::easy::Why::TooFar: t += "离得太远，走近一点再放"; break;
          case schematic::easy::Why::Dry: t += n->item + "要先有静止的水"; break;
          case schematic::easy::Why::Soaks: t += "水会灌进点的这一块里（投影里它不带水），点石头、泥土这类装不下水的方块倒"; break;
          case schematic::easy::Why::NoFace: t += "现在放方向会错，它的" + n->item + "先要有方块"; break;
          case schematic::easy::Why::InBody: t = "轻松放置：" + where + "你站在这一格里，走开一点就能放"; break;
          case schematic::easy::Why::Refused: {
            const auto *want = wanted();
            const bool dark = want && (want->name == "minecraft:brown_mushroom" || want->name == "minecraft:red_mushroom");
            t = "轻松放置：" + where + (dark ? "游戏不让放（有生物挡着、够不着，或者太亮：1.26.52 及更早的版本里蘑菇只能放在暗处、菌丝或灰化土上）"
                                             : "游戏不让放（有生物挡着，或者够不着）");
            break;
          }
          case schematic::easy::Why::Full: t += "这一格已经放够了，再点就多了"; break;
          default: break;
          }
          if (n->openable) t += "。要打开点着的那块，空手点它"; // held a block: 站立时不和熔炉等方块互动
          std::lock_guard lock(mMutex);
          mNotice = std::move(t);
          mNoticeUntil = steady_clock::now() + milliseconds(2500);
        }
        game::nightvision::set(s.nightVision, float(s.nightStrength) / 100.0f);
        game::input::setSprint(s.autoSprint && !game::soulcam::out()); // the soul would always fly twice as fast
        game::input::setEdgeGuard(s.edgeGuard, float(s.edgeMargin) / 100.0f);
        game::setEdgeScan(s.edgeGuard, float(s.edgeMargin) / 100.0f);
        const bool menu = mPanelOpen.load(std::memory_order_relaxed); // the game does not know of ours: no clicks behind it
        game::input::setAttack(mAutoAttack && !menu, s.attackTicks);
        game::input::setHoldAttack(mHoldAttack && !menu);
        game::input::setUse(mAutoUse && !menu, s.useTicks);
        game::server::setTools(s.toolSwitch, s.toolGuard, s.toolGuardLeft);
        game::server::setContainerPreview(s.containerPreview);
        game::server::setVillageScan(s.villages);
        game::server::setPaused(false);
        game::server::setNoBreakCooldown(s.noBreakCooldown);
        game::server::setAutoElytra(s.autoElytra, s.autoElytraDurability);
        if (const auto v = game::soulcam::takeSpeedChange()) { // /fc speed N: kept, and shown in the menu
          s.soulSpeed = *v;
          std::lock_guard lock(mMutex);
          mSettings.soulSpeed = *v;
          saveSettings(settingsFile(), mSettings);
          mMenuDirty = true;
        }
        game::soulcam::set({s.soul, s.soulSpeed, float(s.soulMaxDistance), s.soulRestoreLook, s.soulFlyBack,
                            s.soulSeeBody, s.soulHideHand, s.soulHideHud, s.soulLeaveOnHit});
        updateBoxTip(s);
        if (auto note = game::server::takeToolNote()) notice(*note);
        if (auto r = game::server::takeRestocked())
          notice(r->how == game::server::Restocked::How::InBackpack
                     ? "快捷栏里的" + schematic::displayName(r->item, s.chineseNames) + "用完了，背包里还有 " + std::to_string(r->count) +
                           " 个（在服务器上要自己拿出来）"
                     : "自动补货：" + schematic::displayName(r->item, s.chineseNames) + " ×" + std::to_string(r->count) +
                           (r->how == game::server::Restocked::How::Switched ? "（换到第 " + std::to_string(r->from + 1) + " 格）"
                            : r->from >= 9                                   ? "（从背包）"
                                                                             : "（从第 " + std::to_string(r->from + 1) + " 格）"));
        const auto nowMs = duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
        game::server::setActive(s.printer || s.autoSelect || (s.easyPlace && (s.easyFix || s.easyPick)) || mObserversQuiet ||
                                s.materials || s.restock ||
                                s.toolSwitch || s.toolGuard ||
                                s.noBreakCooldown || s.autoElytra ||
                                s.containerPreview || mPasteShown || s.redstonePower || s.errorList ||
                                s.hopperCounter || mSaving || mDataAsk || nowMs < mServerWantedUntil.load() ||
                                nowMs < mPasteArmedUntil.load());
        if (auto look = game::server::takeLook()) onLook(s, *look);
        if (mSelectProjection.exchange(false)) selectProjection(s, *lf);
        if (mMoveSaved.exchange(false)) moveToSaved(*lf);
        if (mSaveRequest.exchange(false)) startSaveSelection(s);
        if (mSaving) pollSave();
        if (const int ask = mReplaceAsk.exchange(0)) replaceBlocks(s, *lf, ask);
        updateErrorScan(s, *lf);
        if (mPasteRequest.exchange(false)) startPaste(s, *lf);
        syncPlacedEntities(s, *lf);
        const double t = duration<double>(steady_clock::now() - start).count();
        submitHud(buildFrame(s, *lf, t));
        if (!std::exchange(mDataWanted, false)) forgetDataAsk();
      } else {
        if (mUi == Ui::Own) game::overlay::submit(game::overlay::kLayerHud, {});
        if (mGhostsShown) {
          game::ghostgl::setScene(nullptr, {});
          mGhosts.clear();
          mGhostsShown = false;
        }
        if (mExtraScenesSet || !mExtraViews.empty()) {
          game::ghostgl::setExtraScenes({}, {});
          mExtraScenesSet = false;
          mExtraViews.clear();
        }
        if (mEntityScene) {
          game::ghostgl::setEntities(nullptr, {});
          mEntityScene.reset();
          mEntityKey = 0;
        }
        stopActing();
        mPasteRequest = mSaveRequest = mSelectProjection = mMoveSaved = false; // asked for while it is off: not done later
        mReplaceAsk = 0;
        game::setPowerScan(false, 0, 0);
        game::setSurfaceScan(false, 0);
        game::entities::want(0, false);
        if (mHelpers) {
          game::ghostgl::setHelpers(nullptr, {});
          mHelpers.reset();
        }
        mHelperKey = {}; // on again: looks at everything anew
        if (mFigureMesh) {
          game::ghostgl::setShapes(nullptr, {});
          mFigureMesh.reset();
          mFigureMeshGen = 0;
        }
        game::setHudReads(false);
        if (mSaving) pollSave(); // like a paste, a save going on is finished
      }
    };
    while (mWorker.running()) {
      try {
        if (const auto what = game::takeHookError(); !what.empty()) roundFailed(what);
        round();
      } catch (const std::exception &e) { // a folder gone while it is read, no memory left: the game goes on
        roundFailed(e.what());
      }
      std::this_thread::sleep_for(milliseconds(33));
    }
    stopActing();
    submitHud({});
    game::ghostgl::setScene(nullptr, {});
    game::ghostgl::setHelpers(nullptr, {});
    game::ghostgl::setShapes(nullptr, {});
    game::ghostgl::setEntities(nullptr, {});
    game::ghostgl::setExtraScenes({}, {});
  }

  /** One round of the worker was cut short: logged and said on the screen, once for each cause. */
  void roundFailed(const std::string &what) noexcept {
    try {
      if (mRoundFailures.size() >= 50 || !mRoundFailures.insert(what).second) return;
      mSelf.getLogger().error("Worker: {}", what);
      notice("TechKi 有一步没做成：" + what);
    } catch (const std::exception &) { // no memory even for that: the worker goes on
    }
  }

  /** TechKi switched off: all that does something in the game stops (a paste going on is finished). */
  void stopActing() {
    Settings off;
    off.printer = off.autoSelect = off.easyPlace = off.errorList = false;
    const LoadedFile none;
    planAutoPlace(off, none, {}); // each drops what it planned last
    planEasy(off, none);
    planStock(off, none, {});
    planSweep(off, none, {});
    updateErrorScan(off, none);
    game::easy::set({});
    game::easy::setHandPrinter(false, 1);
    game::easy::setNoInteract(false);
    game::easy::setSweep(false, false);
    mSweepWas = false; // on again: says so again
    forgetDataAsk();
    game::observers::setQuiet({});
    mObserversQuiet = false;
    game::server::setPrinter(false, 1);
    game::server::setAutoSelect(false);
    game::server::setRestock(false);
    game::server::setTools(false, false, 3);
    game::server::setContainerPreview(false);
    game::server::setNoBreakCooldown(false);
    game::server::setAutoElytra(false, 10);
    game::server::setVillageScan(false);
    game::server::watchComparators({});
    game::server::setPaused(true);
    game::nightvision::set(false, 0);
    game::input::setSprint(false);
    game::input::setEdgeGuard(false, 0);
    game::setEdgeScan(false, 0);
    game::input::setAttack(false, 10);
    game::input::setHoldAttack(false);
    game::input::setUse(false, 4);
    game::soulcam::set({.enabled = false});
    game::shulkertip::set(false, true, false);
    std::lock_guard lock(mPanelMutex);
    closeBoxTip();
  }

  static void text(std::vector<DrawCommand> &out, float x, float y, std::string s, std::uint32_t color,
                   float size = 26.0f) {
    DrawCommand c;
    c.type = DrawCommandType::Text;
    c.x = x;
    c.y = y;
    c.text = std::move(s);
    c.color = color;
    c.size = size;
    out.push_back(std::move(c));
  }

  static void line(std::vector<DrawCommand> &out, const render::Line2 &l, std::uint32_t color, float width) {
    DrawCommand c;
    c.type = DrawCommandType::Line;
    c.x = l.x0;
    c.y = l.y0;
    c.w = l.x1 - l.x0; // the overlay takes the end point as an offset
    c.h = l.y1 - l.y0;
    c.color = color;
    c.size = width;
    out.push_back(std::move(c));
  }

  /** This package is for another game version: which one to get instead, and the last notice (the menu, with 导出游戏文件,
   *  still works). */
  std::vector<DrawCommand> wrongPackageFrame(const std::string &why) {
    std::vector<std::pair<std::string, std::uint32_t>> lines{{"TechKi " + versionLabel(), kCyan}};
    for (std::size_t from = 0; from <= why.size();) {
      const auto to = std::min(why.find('\n', from), why.size());
      lines.push_back({why.substr(from, to - from), kYellow});
      from = to + 1;
    }
    {
      std::lock_guard lock(mMutex);
      if (!mNotice.empty() && std::chrono::steady_clock::now() < mNoticeUntil) lines.push_back({mNotice, kWhite});
    }
    constexpr float kSize = 26, kStep = 34;
    std::vector<DrawCommand> out;
    DrawCommand bg;
    bg.type = DrawCommandType::RectFilled;
    bg.x = 12;
    bg.y = 56;
    for (const auto &[line, color] : lines) bg.w = std::max(bg.w, textWidth(line, kSize) + 24);
    bg.w = std::min(bg.w, hudSize().first - 24);
    bg.h = float(lines.size()) * kStep + 18;
    bg.color = kPanelBg;
    bg.x3 = 10;
    out.push_back(bg);
    float y = 90;
    for (auto &[line, color] : lines) {
      text(out, 24, y, std::move(line), color, kSize);
      y += kStep;
    }
    return out;
  }

  std::vector<DrawCommand> buildFrame(const Settings &s, const LoadedFile &lf, double t) {
    std::vector<DrawCommand> out;
    const auto [W, H] = hudSize();

    // Status panel, top-left.
    const float edge = leftEdge(s, W, H), x = edge + 12;
    float y = 90;
    DrawCommand bg;
    bg.type = DrawCommandType::RectFilled;
    bg.x = edge;
    bg.y = 56;
    bg.w = bg.h = 0; // set once the text is laid out
    bg.color = kPanelBg;
    bg.x3 = 10;
    out.push_back(bg);
    if (const auto running = game::runningGame(); !running.empty())
      text(out, x, y, std::string("TechKi ") + kVersion + "  游戏 " + std::string(running), kCyan, 28);
    else
      text(out, x, y, "TechKi " + versionLabel() + "  游戏是没适配过的版本，部分功能不能用", kCyan, 28);
    y += 32;
    if (lf.structure) {
      const auto &st = *lf.structure;
      const auto fp = schematic::footprint(st.size, s.placement.transform.rot);
      text(out, x, y,
           lf.name + "  " + std::to_string(fp.x) + "×" + std::to_string(fp.y) + "×" + std::to_string(fp.z) + "  " +
               std::to_string(lf.blockCount) + " 个方块",
           kWhite, 24);
      if (!st.javaFormat.empty()) {
        std::string line = "Java 版文件（" + st.javaFormat + "），已换成基岩版方块";
        if (!st.javaUnknown.empty()) {
          line += "；" + std::to_string(st.javaUnknown.size()) + " 种基岩版没有，已跳过：";
          for (std::size_t i = 0; i < st.javaUnknown.size() && i < 3; i++)
            line += (i ? "、" : "") + schematic::displayName(st.javaUnknown[i]);
          if (st.javaUnknown.size() > 3) line += " 等";
        }
        if (st.javaInexact > 0) line += "；" + std::to_string(st.javaInexact) + " 种方向/状态没完全对上，取了最接近的";
        y += 24;
        text(out, x, y, line, st.javaUnknown.empty() && st.javaInexact == 0 ? kGrey : kYellow, 18);
      }
      if (!st.entities.empty()) {
        y += 24;
        text(out, x, y, entitySummary(lf) + (!s.entities ? "（显示已关：显示 → 实体）"
                                                : s.gl3d ? "：投影上画出模型"
                                                         : "：投影上画框（打开「3D 绘制材质方块」能画出模型）"), kGrey, 18);
      }
    } else {
      text(out, x, y, lf.error.empty() ? "读取中…" : "结构：" + lf.error, kRed, 24);
      if (lf.name.empty()) {
        y += 26;
        text(out, x, y, "把 .mcstructure / .litematic / .schem / .nbt / .sgpk 放到：" + schematicsDir().string(), kGrey, 18);
        if (!mMigrateNote.empty()) {
          y += 22;
          text(out, x, y, mMigrateNote, kYellow, 18);
        }
      }
    }
    const auto &o = s.placement.origin;
    const auto cam = game::latestCamera();
    const double away = lf.structure && cam.valid && !mElsewhere ? schematic::distanceTo(s.placement, lf.structure->size, cam.position[0],
                                                                          cam.position[1], cam.position[2])
                                                  : 0;
    if (!lf.name.empty()) { // without a structure file there is nothing to place
      y += 30;
      text(out, x, y,
           "位置 " + std::to_string(o.x) + ", " + std::to_string(o.y) + ", " + std::to_string(o.z) + "  旋转 " +
               std::to_string(s.placement.transform.rot * 90) + "°" + (s.locked ? "  【已锁定】" : "") +
               (away >= 100 ? "  离你 " + std::to_string(std::llround(away)) + " 格" : ""),
           kGrey, 22);
    }
    // Where it is before the player puts it anywhere. (Who did put it there and stands at it needs no telling.)
    const bool unplaced = o.x == 0 && o.y == 0 && o.z == 0 && away > 32;
    if (lf.structure && projectionShown() && (unplaced || away > kSeenWithin)) {
      y += 26;
      text(out, x, y,
           unplaced ? "还没摆位置：站到要搭的地方，按菜单「投影」页的「把投影移到我脚下」"
                    : "投影离你太远，看不到：走过去，或者按「投影」页的「把投影移到我脚下」",
           kYellow, 20);
    }
    std::string hiddenWhy;
    if (lf.structure && !projectionShown()) {
      y += 26;
      if (projectionsOn()) hiddenWhy = mElsewhereWhy + kBringHere;
      else if (mUi != Ui::Own || s.screenButtons) hiddenWhy = "投影已隐藏：点屏幕上的「投影」开关显示";
      else hiddenWhy = "投影已隐藏：打开菜单「投影」页的「显示投影」";
      text(out, x, y, hiddenWhy, kYellow, 20);
    }
    if (!mExtraViews.empty()) {
      y += 26;
      text(out, x, y, "另外显示 " + std::to_string(mExtraViews.size()) + " 个投影（菜单「投影」页最下面）", kOtherBox, 20);
    }
    y += 28;
    if (s.debugText || !cam.valid) text(out, x, y, game::cameraProbeStatus(), cam.valid ? kGrey : kYellow, 20);
    else y -= 28; // nothing on this line
    verify(s, lf, cam);
    planAutoPlace(s, lf, cam);
    planEasy(s, lf);
    planStock(s, lf, cam);
    planSweep(s, lf, cam);
    updateGhostScene(s, lf, cam, W, H);
    updateExtras(s, cam, W, H);
    updateEntityScene(s, lf, cam, W, H);
    if (s.easyPlace) {
      const auto st = game::easy::status();
      for (std::size_t from = 0; from <= st.size();) {
        const auto to = std::min(st.find('\n', from), st.size());
        y += 22;
        text(out, x, y, st.substr(from, to - from), kGreen, 18);
        from = to + 1;
      }
    }
    if (handPrinting(s)) {
      y += 22;
      text(out, x, y, game::easy::handStatus(), kGreen, 18);
    }
    if (mObserversQuiet && game::observers::ready() && game::server::inLocalWorld()) { // or the machine would seem broken
      y += 22;
      text(out, x, y,
           std::string("侦测器：投影里的现在不触发，关掉") +
               (s.easyPlace && s.printer ? "轻松放置和打印机" : s.easyPlace ? "轻松放置" : "打印机") + "就恢复" +
               (s.debugText ? "（没理会 " + std::to_string(game::observers::held()) + " 次变化）" : std::string()),
           kGreen, 18);
    }
    if (s.noInteract)
      if (const auto line = game::easy::noInteractStatus(); !line.empty()) {
        y += 22;
        text(out, x, y, line, kGreen, 18);
      }
    if (const auto soulLine = game::soulcam::statusLine(); !soulLine.empty()) {
      y += 26;
      text(out, x, y, soulLine, kCyan, 22);
    }
    for (const auto &l : game::server::problems(s.toolSwitch || s.toolGuard, s.noBreakCooldown, s.autoElytra)) {
      y += 22;
      text(out, x, y, l, kYellow, 18);
    }
    if (s.printer || s.autoSelect || mPasteShown || s.debugText)
      for (const auto &l : game::server::statusLines()) {
        y += 22;
        text(out, x, y, l, kGreen, 18);
      }
    if (s.debugText) {
      if (s.toolSwitch || s.toolGuard) {
        y += 22;
        text(out, x, y, game::server::toolStatus(), kGreen, 18);
      }
      if (s.noBreakCooldown) {
        y += 22;
        text(out, x, y, game::server::cooldownStatus(), kGreen, 18);
      }
      if (s.autoElytra) {
        y += 22;
        text(out, x, y, game::server::elytraStatus(), kGreen, 18);
      }
      if (s.soul) {
        y += 22;
        text(out, x, y, game::soulcam::debugLine(), kGreen, 18);
      }
      if (s.shulkerTip) {
        y += 22;
        text(out, x, y,
             "潜影盒内容：已改写 " + std::to_string(game::shulkertip::written()) + " 次，图标格子 " +
                 std::to_string(game::shulkertip::grids()) + " 次",
             kGreen, 18);
      }
      if (s.autoSprint || s.edgeGuard || mAutoAttack || mHoldAttack || mAutoUse) {
        y += 22;
        const int edge = game::edgeState();
        text(out, x, y,
             game::input::status() +
                 (s.edgeGuard ? (edge == 1 ? "  在边上" : edge == 0 ? "  不在边上" : "  不在地面") +
                                    std::string("  拦下 ") + std::to_string(game::input::edgeGuarded()) + " 次"
                              : ""),
             kGreen, 18);
      }
    } else if (s.autoSprint || s.edgeGuard || mAutoAttack || mHoldAttack || mAutoUse) {
      if (const auto line = game::input::problem(); !line.empty()) {
        y += 22;
        text(out, x, y, line, kYellow, 18);
      }
    }
    if (s.printer || s.autoSelect || mPasteShown || s.debugText) {
      // Waterlogged blocks near the camera: how many still dry (debugging: how many, whether their water layer was read).
      std::size_t wet = 0, dry = 0;
      for (const auto &c : mChecks) {
        wet += c.water >= 0;
        dry += c.needWater;
      }
      if (dry || (s.debugText && lf.structure && !lf.structure->waterLayer.empty())) {
        y += 22;
        std::string line = "含水方块：附近还有 " + std::to_string(dry) + " 格没水";
        if (s.debugText) {
          const auto layer = game::extraSnapshot();
          line += "，共 " + std::to_string(wet) + " 格（第二层已读 " + std::to_string(layer ? layer->known() : 0) + " 格）";
        }
        text(out, x, y, line, dry ? kYellow : kGreen, 18);
      }
    }
    if (mInexact && (s.printer || mPasteShown || s.easyPlace)) {
      y += 22;
      text(out, x, y,
           std::to_string(mInexact) + " 种方块的状态名和游戏对不上（如 " + mInexactNote + "），按最接近的放", kYellow,
           18);
    }
    if (mUnknown && (s.printer || mPasteShown || s.easyPlace)) {
      y += 22;
      text(out, x, y, std::to_string(mUnknown) + " 种方块这个版本的游戏里没有（如 " + mUnknownNote + "），不会放",
           kYellow, 18);
    }
    if (cam.valid && lf.structure && !mElsewhere) {
      y += 24;
      using schematic::CellStatus;
      auto n = [&](CellStatus st) { return std::to_string(mCounts[std::size_t(st)]); };
      const int checked = mCounts[1] + mCounts[2] + mCounts[3] + mCounts[4] + mCounts[5];
      const auto outside = outsideWorld(s.placement, lf);
      for (const auto &line : outside) {
        text(out, x, y, line, kWrong, 18);
        y += 26;
      }
      const int unseen = std::min(mCounts[0], int(game::cellsAway())); // in chunks that are not loaded
      if (checked == 0 && unseen) {
        text(out, x, y, "投影那里的区块没加载，走近才核对", kYellow, 18);
      } else if (checked == 0) {
        const bool far = mCells.empty() && game::blockSnapshot(); // it reads, there is only nothing of it near
        if (far && outside.empty() && away <= kSeenWithin && projectionsOn()) // farther away it says so above
          text(out, x, y, "附近 " + std::to_string(s.radius) + " 格内没有要核对的方块，走近投影才核对", kYellow, 18);
        else if (far) y -= 26;
        if (!far || s.debugText) {
          if (far) y += 22;
          text(out, x, y, game::blockReaderStatus(), far ? kGrey : kYellow, far ? 16 : 18);
        }
      } else {
        const auto total = mCounts[0] + mCounts[1] + mCounts[2] + mCounts[3] + mCounts[4]; // blocks, read or not
        const auto range = "附近 " + std::to_string(s.radius) + " 格";
        text(out, x, y,
             "显示范围：" + (mReadAll ? std::string("完整结构") : s.showAll ? range + "（远处只画外层）" : range), kWhite, 22);
        y += 28;
        text(out, x, y,
             "建造进度：" + n(CellStatus::Correct) + " / " + std::to_string(total) +
                 (unseen ? "（" + std::to_string(unseen) + " 格太远，还没看到）" : std::string()),
             kWhite, 22);
        y += 28;
        text(out, x, y, "朝向错误：" + n(CellStatus::WrongState), kState, 22);
        y += 28;
        text(out, x, y, "放置错误：" + n(CellStatus::WrongBlock), kWrong, 22);
        if (s.showExtra) {
          y += 28;
          text(out, x, y, "多余方块：" + n(CellStatus::Extra), kExtra, 22);
        }
        if (s.debugText) {
          y += 22;
          text(out, x, y, game::blockReaderStatus(), kGrey, 16);
          y += 20;
          text(out, x, y, game::texturesStatus(), kGrey, 16);
          if (lf.structure && !lf.structure->entities.empty() && s.entities && s.gl3d) {
            y += 20;
            text(out, x, y, game::entityModelsStatus(), kGrey, 16);
          }
        }
      }
    }
    if (s.debugText && cam.valid) {
      y += 24;
      char buf[200];
      std::snprintf(buf, sizeof(buf), "相机 %.2f, %.2f, %.2f  朝向 %.2f, %.2f, %.2f", cam.position[0], cam.position[1],
                    cam.position[2], cam.forward[0], cam.forward[1], cam.forward[2]);
      text(out, x, y, buf, kGrey, 18);
    }
    if (mOldModPresent) {
      y += 22;
      text(out, x, y, "旧版（BedrockHolo / LitematicBE / Lamium 投影）还装着，两个一起运行会冲突：先确认结构文件已经复制过来，再在 LeviLauncher 里删掉它", kYellow,
           18);
    }
    if (mGlCrashed && !s.gl3d) {
      y += 22;
      text(out, x, y, "上次开着「3D 绘制材质方块」时游戏崩溃了，已自动关掉（想再试可以在菜单里打开）", kYellow, 18);
    }
    if (const auto why = game::entities::problem(cam.valid); !why.empty()) {
      y += 22;
      text(out, x, y, why, kYellow, 18);
    }
    if (s.nightVision && s.debugText) {
      y += 22;
      text(out, x, y, game::nightvision::status(), kGrey, 18);
    }
    if (s.gl3d && (s.ghostStyle == 1 || s.redstonePower || s.chunkBorders) &&
        (s.debugText || game::ghostgl::stuck())) {
      y += 22;
      text(out, x, y, game::ghostgl::status() + "  面 " + std::to_string(mGhosts.faces()),
           game::ghostgl::stuck() ? kYellow : kGrey, 18);
    }
    if (s.debugText && mUi == Ui::Own) {
      y += 22;
      char scales[80];
      std::snprintf(scales, sizeof(scales), "  缩放 %.2f 触摸 %.2f", double(mHudScale.load()), double(mTouchScale.load()));
      text(out, x, y,
           game::overlay::status() + scales + "  " + game::screen::status() + "  " + game::textbox::status(),
           kGrey, 18);
    }
    if (cam.valid && s.debugText) {
      if (auto line = game::cameraProjectionCandidates(); !line.empty()) {
        y += 22;
        text(out, x, y, line + (s.fovSource == 1 ? "  （现在用手动 FOV " + std::to_string(int(s.fovY)) + "°）" : ""),
             kGrey, 18);
      }
    }
    if (s.debugText && !cam.valid) {
      for (const auto &d : game::cameraProbeDiagnostics()) {
        y += 22;
        text(out, x, y, d, kGrey, 16);
      }
    }
    std::string activeNotice;
    {
      std::lock_guard lock(mMutex);
      if (!mNotice.empty() && std::chrono::steady_clock::now() < mNoticeUntil) {
        activeNotice = mNotice;
        if (mNotice != hiddenWhy) { // else it is there already
          y += 26;
          text(out, x, y, mNotice, kYellow, 20);
        }
      }
      if (!mLastDump.empty() && (s.debugText || !cam.valid)) {
        y += 24;
        text(out, x, y, "调试文件：" + mLastDump, kGrey, 16);
      }
    }
    const bool preview = s.preview && lf.structure;
    const float fullPreview = preview ? std::min(std::min(W, H) * 0.42f, W < 1400 ? W * 0.24f : W) : 0;
    const float previewSize = fullPreview * (mRightCrowded ? 0.6f : 1.0f);
    const float freeTo = std::min({preview ? W - previewSize - 34 : W - 12, mRightFrom > 0 ? mRightFrom - 10 : W, W - 12});
    const float targetTo = preview ? W - previewSize - 24 : s.infoHud && s.hudCorner == 1 && mRightFrom > 0 ? mRightFrom : W;
    const float textTo = s.showTarget && lf.structure && !mElsewhere ? std::min(freeTo, targetTo - kTargetWidth - 20) : freeTo;
    mRightFrom = 0; // set again by the boxes drawn there now
    y += wrapLines(out, std::max(textTo - 12 - x, 360.0f));
    float widest = 0; // only as wide as its text: the rest of the screen stays free
    for (const auto &c : out)
      if (c.type == DrawCommandType::Text) widest = std::max(widest, c.x + textWidth(c.text, c.size));
    out.front().w = std::min(widest + 12, W - 12) - out.front().x;
    out.front().h = y + 18 - out.front().y;
    float bottom = out.front().y + out.front().h, panelRight = out.front().x + out.front().w;
    if (!s.showPanel) { // keep only a short notice
      out.clear();
      bottom = 56;
      panelRight = 0;
      if (!activeNotice.empty()) {
        text(out, x, 90, activeNotice, kYellow, 22);
        bottom = 100;
      }
    }
    game::setHudReads(s.infoHud);
    float rightBottom = preview ? 56 + previewSize + 2 : 46; // of what is drawn at the right edge, top down
    float matEdge = edge, matTop = 0;
    if (s.infoHud) {
      const auto lines = infoHudLines(s, cam);
      const float size = float(s.hudSize);
      if (s.hudCorner == 1) {
        rightBottom = drawLinesBox(out, lines, W - 12, rightBottom + 10, size, true, W);
      } else {
        const auto box = out.size();
        const float top = std::max(bottom + 10, s.hudCorner == 2 ? H * 0.35f : 0.0f);
        bottom = drawLinesBox(out, lines, edge, top, size, false, W);
        if (bottom + 10 + 107 > H && box < out.size()) matEdge = out[box].x + out[box].w + 10, matTop = top; // no room below it
      }
    }
    mIconBudget = 6;
    if (s.materials && (!mMatModuleOn || mMatSwitchOn) && lf.structure)
      bottom = std::max(bottom, drawMaterials(out, s, lf, matEdge, matTop > 0 ? matTop : bottom + 10, freeTo, H));
    mLeftBottom = bottom;
    for (const auto &c : out) // what of the left side is as high up as the target box
      if (c.type == DrawCommandType::RectFilled && c.x < W / 2 && c.y < kTargetTop + 112 && c.y + c.h > kTargetTop)
        panelRight = std::max(panelRight, c.x + c.w);
    mEasyPreview.reset();
    if (s.easyPlace && cam.valid && lf.structure && projectionShown()) mEasyPreview = easyPreview(s, *lf.structure, cam);
    float targetBottom = 0;
    if (s.showTarget && cam.valid && lf.structure && !mElsewhere)
      targetBottom = drawTarget(out, s, lf, cam, W, panelRight,
                                preview          ? W - previewSize - 24
                                : mRightFrom > 0 ? mRightFrom
                                                 : W);
    rightBottom = std::max(rightBottom, H * 0.36f - 10);
    if (s.errorList && lf.structure) rightBottom = drawErrorList(out, s, cam, rightBottom + 10, W, H);
    const float belowErrors = rightBottom;
    if (s.hopperCounter) rightBottom = drawHoppers(out, s, cam, rightBottom + 10, W, H);
    if (s.villages) rightBottom = drawVillagePanel(out, s, cam, rightBottom + 10, W, H);
    mBelowErrors = rightBottom - belowErrors;
    mRightCrowded = preview && rightBottom + fullPreview - previewSize > H - 8;
    if (s.containerPreview) drawContainer(out, s, W, H);
    if (s.errorAlert) drawAlerts(out, W, H, targetBottom);

    // What is drawn in the world lies under the boxes, or their text could not be read.
    const auto boxes = std::ptrdiff_t(out.size());
    std::move(mWorldMarks.begin(), mWorldMarks.end(), std::back_inserter(out));
    mWorldMarks.clear();
    if (cam.valid) drawWorld(out, s, lf, cam, W, H);
    if (cam.valid && lf.structure && projectionShown() && s.entities) drawEntities(out, s, *lf.structure, cam, W, H);
    if (cam.valid && lf.structure && projectionShown() && s.signText) drawSigns(out, s, lf, cam, W, H);
    game::setPowerScan(s.redstonePower && mModuleOn, s.redstoneRadius, std::max(6, s.redstoneRadius / 2));
    game::setSurfaceScan(s.chunkBorders && mModuleOn, 48);
    game::entities::want(s.entityBoxes && mModuleOn ? float(s.entityBoxRange) : 0.0f,
                         s.entityBoxThrough && game::server::inLocalWorld());
    if (cam.valid && s.entityBoxes) tellBoxes(s);
    game::ghostgl::setBoxes(boxesByGl(s) ? s.lineWidth : 0.0f, glView(s, 1.0f, W, H));
    updateHelperScene(s, cam, W, H);
    updateFigureScene(s, cam, W, H);
    if (s.redstonePower || s.chunkBorders || mFiguresWanted) drawHelperNotes(out, s, W, H);
    if (cam.valid && s.waypoints) drawWaypoints(out, s, cam, W, H);
    std::rotate(out.begin(), out.begin() + boxes, out.end());
    if (preview) drawPreview(out, s, lf, t, W, previewSize);
    return out;
  }

  // ---- info HUD (worker thread) ----
  struct Sample {
    double x, y, z, t;
  };
  std::vector<Sample> mSpeedWindow;
  std::uint64_t mFpsFrames = 0;
  std::chrono::steady_clock::time_point mFpsAt{};
  int mFps = -1;

  using HudLine = std::pair<std::string, std::uint32_t>;

  /** A repeater's delay, a comparator's mode and (single player) output signal, for the info HUD. */
  static std::string redstoneNote(const game::BlockInfo &b, int x, int y, int z) {
    const auto state = [&](const char *name) {
      const auto it = b.states.find(name);
      const auto *v = it == b.states.end() ? nullptr : std::get_if<std::int32_t>(&it->second);
      return v ? *v : 0;
    };
    if (b.name == "minecraft:powered_repeater" || b.name == "minecraft:unpowered_repeater")
      return "（" + std::to_string(std::clamp(state("repeater_delay"), 0, 3) + 1) + " 档，延迟 0." +
             std::to_string(std::clamp(state("repeater_delay"), 0, 3) + 1) + " 秒）";
    if (b.name == "minecraft:powered_comparator" || b.name == "minecraft:unpowered_comparator") {
      std::string out = state("output_subtract_bit") ? "（相减模式" : "（比较模式";
      if (const auto list = game::server::comparatorReadings())
        for (const auto &r : *list)
          if (r.x == x && r.y == y && r.z == z) out += "，输出 " + std::to_string(r.signal);
      return out + "）";
    }
    return "";
  }

  std::vector<HudLine> infoHudLines(const Settings &s, const game::CameraState &cam) {
    std::vector<HudLine> lines;
    char buf[256];
    const auto now = std::chrono::steady_clock::now();
    // Frame rate: the game's frames counted by the camera hook.
    const auto frames = game::cameraProbeInfo().frames;
    if (mFpsAt == std::chrono::steady_clock::time_point{}) {
      mFpsAt = now;
      mFpsFrames = frames;
    } else if (const double dt = std::chrono::duration<double>(now - mFpsAt).count(); dt >= 1.0) {
      mFps = int(std::lround(double(frames - mFpsFrames) / dt));
      mFpsAt = now;
      mFpsFrames = frames;
    }
    if (!cam.valid) {
      lines.emplace_back("信息：还没拿到相机位置", kYellow);
      return lines;
    }
    const double x = cam.eyes[0], y = cam.feet, z = cam.eyes[2];
    const int bx = int(std::floor(x)), by = int(std::floor(y + 0.01)), bz = int(std::floor(z));
    int dim;
    {
      std::lock_guard lock(mMutex);
      dim = mDimension;
    }
    if (s.hudCoords) {
      std::snprintf(buf, sizeof(buf), "坐标 %.1f, %.1f, %.1f   方块 %d, %d, %d%s%s", x, y, z, bx, by, bz,
                    dim >= 0 ? "   " : "", dim >= 0 ? dimensionName(dim) : "");
      lines.emplace_back(buf, kWhite);
    }
    if (s.hudScaled) {
      if (dim == 0) std::snprintf(buf, sizeof(buf), "下界对应 %d, %d", int(std::floor(x / 8)), int(std::floor(z / 8)));
      else if (dim == 1) std::snprintf(buf, sizeof(buf), "主世界对应 %d, %d", bx * 8, bz * 8);
      else
        std::snprintf(buf, sizeof(buf), "÷8 → %d, %d    ×8 → %d, %d", int(std::floor(x / 8)), int(std::floor(z / 8)),
                      bx * 8, bz * 8);
      if (dim != 2) lines.emplace_back(buf, kGrey);
    }
    if (s.hudChunk) {
      const int cx = int(std::floor(x / 16)), cz = int(std::floor(z / 16));
      std::snprintf(buf, sizeof(buf), "区块 %d, %d（区块内 %d, %d）  子区块 %d", cx, cz, bx - cx * 16, bz - cz * 16,
                    int(std::floor(double(by) / 16)));
      lines.emplace_back(buf, kWhite);
    }
    if (s.hudFacing) {
      const double fx = cam.forward[0] * (s.flipForward ? -1 : 1), fy = cam.forward[1] * (s.flipForward ? -1 : 1),
                   fz = cam.forward[2] * (s.flipForward ? -1 : 1);
      const char *dir = std::abs(fx) > std::abs(fz) ? (fx > 0 ? "东（+X）" : "西（-X）") : (fz > 0 ? "南（+Z）" : "北（-Z）");
      const double yaw = std::atan2(-fx, fz) * 180.0 / 3.14159265358979;
      const double pitch = -std::asin(std::clamp(fy, -1.0, 1.0)) * 180.0 / 3.14159265358979;
      std::snprintf(buf, sizeof(buf), "朝向 %s   水平 %.1f°   俯仰 %.1f°", dir, yaw, pitch);
      lines.emplace_back(buf, kWhite);
    }
    if (s.hudSpeed) {
      const double t = std::chrono::duration<double>(now.time_since_epoch()).count();
      if (!mSpeedWindow.empty()) {
        const auto &last = mSpeedWindow.back();
        const double gap = t - last.t, jump = std::hypot(x - last.x, y - last.y, z - last.z);
        if (gap > 2 || jump > 50) mSpeedWindow.clear(); // a pause or a teleport
      }
      mSpeedWindow.push_back({x, y, z, t});
      while (mSpeedWindow.size() > 2 && mSpeedWindow.back().t - mSpeedWindow.front().t > 1) mSpeedWindow.erase(mSpeedWindow.begin());
      const auto &a = mSpeedWindow.front(), &b = mSpeedWindow.back();
      const double span = b.t - a.t;
      if (span >= 0.3) {
        const double h = std::hypot(b.x - a.x, b.z - a.z) / span, v = (b.y - a.y) / span;
        std::snprintf(buf, sizeof(buf), "速度 %.1f 格/秒（水平 %.1f，垂直 %+.1f）", std::hypot(h, v), h, v);
        lines.emplace_back(buf, kWhite);
      }
    }
    const auto reads = game::hudReads();
    if (s.hudTarget && reads.valid) {
      if (reads.target) {
        const double d = std::hypot(reads.tx + 0.5 - cam.position[0], reads.ty + 0.5 - cam.position[1],
                                    reads.tz + 0.5 - cam.position[2]);
        std::snprintf(buf, sizeof(buf), "准星 %s%s  %d, %d, %d（%.1f 格）",
                      schematic::displayName(reads.target->name, s.chineseNames).c_str(),
                      redstoneNote(*reads.target, reads.tx, reads.ty, reads.tz).c_str(), reads.tx, reads.ty, reads.tz, d);
        lines.emplace_back(buf, kCyan);
      } else {
        lines.emplace_back("准星 —（12 格内没有方块）", kGrey);
      }
    }
    if (s.hudLight && reads.valid) {
      if (reads.lightOk) {
        std::snprintf(buf, sizeof(buf), "脚下亮度  方块光 %d   天空光 %d%s", reads.blockLight, reads.skyLight,
                      reads.blockLight == 0 ? "   （会刷怪）" : "");
        lines.emplace_back(buf, reads.blockLight == 0 ? kYellow : kWhite);
      } else if (const auto why = game::lightProblem(); !why.empty()) {
        lines.emplace_back("脚下亮度：" + why, kGrey);
      }
    }
    if (s.hudFps && mFps >= 0) lines.emplace_back("帧率 " + std::to_string(mFps), kWhite);
    if (s.hudTps)
      if (const auto t = game::server::tickStats(); t.valid) {
        std::snprintf(buf, sizeof(buf), "TPS %.1f   MSPT %.1f（最慢 %.0f）", std::min(t.tps, 20.0), t.mspt, t.msptMax);
        lines.emplace_back(buf, t.mspt > 50 || t.tps < 15 ? kRed : t.mspt > 40 || t.tps < 19 ? kYellow : kWhite);
      }
    if (s.hudClock) {
      const std::time_t tt = std::time(nullptr);
      std::tm tm{};
      localtime_r(&tt, &tm);
      std::strftime(buf, sizeof(buf), "现实时间 %H:%M", &tm);
      lines.emplace_back(buf, kWhite);
    }
    return lines;
  }

  /** What a furnace's or brewing stand's slot is for; "第 3 格" in other containers. */
  static std::string slotLabel(const std::string &block, int slot) {
    static constexpr std::array kFurnace = {"要烧的", "燃料", "烧好的"};
    static constexpr std::array kBrewing = {"材料", "药水 1", "药水 2", "药水 3", "燃料"};
    const auto i = std::size_t(slot);
    if ((block.find("furnace") != std::string::npos || block.find("smoker") != std::string::npos) && i < kFurnace.size())
      return kFurnace[i];
    if (block.find("brewing_stand") != std::string::npos && i < kBrewing.size()) return kBrewing[i];
    return "第 " + std::to_string(slot + 1) + " 格";
  }

  /** Container preview: the block under the crosshair and what it holds, right of the crosshair. */
  void drawContainer(std::vector<DrawCommand> &out, const Settings &s, float W, float H) {
    const auto view = game::server::containerView();
    if (!view.valid) return;
    std::vector<HudLine> lines;
    const auto name = [&](const std::string &id) { return schematic::displayName(id, s.chineseNames); };
    int used = 0;
    for (const auto &[id, n] : view.slots) used += !id.empty();
    lines.push_back({(view.block.empty() ? std::string("容器") : name(view.block)) + "  " +
                         std::to_string(used) + "/" + std::to_string(view.slots.size()) + " 格",
                     kYellow});
    if (view.slots.size() <= 5) { // furnace, brewing stand, hopper: slot by slot
      for (std::size_t i = 0; i < view.slots.size(); i++) {
        const auto &[id, n] = view.slots[i];
        lines.push_back({slotLabel(view.block, int(i)) + "：" + (id.empty() ? "空" : name(id) + " ×" + std::to_string(n)),
                         id.empty() ? kGrey : kWhite});
      }
    } else {
      std::map<std::string, int> merged;
      for (const auto &[id, n] : view.slots)
        if (!id.empty()) merged[id] += n;
      std::vector<std::pair<std::string, int>> v(merged.begin(), merged.end());
      std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
      const std::size_t shown = std::min<std::size_t>(v.size(), 14);
      for (std::size_t i = 0; i < shown; i++) lines.push_back({name(v[i].first) + " ×" + std::to_string(v[i].second), kWhite});
      if (v.size() > shown) lines.push_back({"还有 " + std::to_string(v.size() - shown) + " 种…", kGrey});
      if (v.empty()) lines.push_back({view.loot ? "还没人打开过：打开时才有战利品" : "空的", kGrey});
    }
    const float size = 20;
    const auto [w, h] = linesBoxSize(lines, size, W);
    const float y = std::max(8.0f, std::min(H * 0.5f - 20, H - 8 - h));
    const auto [x, top] = freePlace(out, w, h, W, H,
                                    {{W * 0.5f + 40, y}, {W * 0.5f - 40 - w, y}, {W * 0.5f - w / 2, H * 0.5f + 40}});
    drawLinesBox(out, lines, x, top, size, false, W);
  }

  /** The first of these places where a box of this size lies on none of the boxes in out, else the first. */
  static std::pair<float, float> freePlace(const std::vector<DrawCommand> &out, float w, float h, float W, float H,
                                           std::initializer_list<std::pair<float, float>> places) {
    for (const auto &[x, y] : places) {
      if (x < 8 || y < 8 || x + w > W - 8 || y + h > H - 8) continue;
      if (std::none_of(out.begin(), out.end(), [&, x = x, y = y](const DrawCommand &c) {
            return c.type == DrawCommandType::RectFilled && c.x < x + w && x < c.x + c.w && c.y < y + h && y < c.y + c.h;
          }))
        return {x, y};
    }
    return *places.begin();
  }

  /** Lines of text wider than width go on in the next line and what is below moves down; returns how far. */
  static float wrapLines(std::vector<DrawCommand> &out, float width) {
    std::vector<DrawCommand> lines;
    lines.reserve(out.size() + 8);
    float down = 0;
    for (auto &c : out) {
      c.y += c.type == DrawCommandType::Text ? down : 0;
      if (c.type != DrawCommandType::Text || textWidth(c.text, c.size) <= width) {
        lines.push_back(std::move(c));
        continue;
      }
      const float step = c.size + 4;
      auto parts = ui::wrapText(c.text, c.size, width, 6);
      for (std::size_t i = 0; i < parts.size(); i++) {
        auto part = c;
        part.text = std::move(parts[i]);
        part.y = c.y + step * float(i);
        lines.push_back(std::move(part));
      }
      if (parts.size() > 1) down += step * float(parts.size() - 1);
    }
    out = std::move(lines);
    return down;
  }

  /** Where the boxes at the left edge begin: right of the floating ball when it would lie on them. */
  float leftEdge(const Settings &s, float W, float H) {
    constexpr float kEdge = 12;
    if (mUi != Ui::Own || !(W > 0)) return kEdge;
    const float k = mHudScale;
    float d;
    {
      std::lock_guard lock(mPanelMutex);
      d = mFloaters.ballSize(W * k, H * k) / k;
    }
    const float right = std::max(s.ballX * W, d / 2) + d / 2, top = s.ballY * H - d / 2;
    return right < W * 0.15f && top + d > 56 && top < std::max(mLeftBottom, 200.0f) ? right + 8 : kEdge;
  }

  static constexpr float kBoxPad = 10;

  static std::pair<float, float> linesBoxSize(const std::vector<HudLine> &lines, float size, float W) {
    float w = 0;
    for (const auto &[t, c] : lines) w = std::max(w, textWidth(t, size));
    return {std::min(w + kBoxPad * 2, W - 24), (size + 6) * float(lines.size()) + kBoxPad * 2 - 6};
  }

  /** Lines in a dark box; x is its left edge, or its right edge when alignRight. Returns its bottom. */
  float drawLinesBox(std::vector<DrawCommand> &out, const std::vector<HudLine> &lines, float x, float y, float size,
                     bool alignRight, float W) {
    if (lines.empty()) return y;
    const float pad = kBoxPad, lineH = size + 6;
    const auto [w, h] = linesBoxSize(lines, size, W);
    const float left = alignRight ? x - w : x;
    if (alignRight) mRightFrom = mRightFrom > 0 ? std::min(mRightFrom, left) : left;
    DrawCommand bg;
    bg.type = DrawCommandType::RectFilled;
    bg.x = left;
    bg.y = y;
    bg.w = w;
    bg.h = h;
    bg.color = kPanelBg;
    bg.x3 = 8;
    out.push_back(bg);
    float ty = y + pad + size * 0.85f;
    for (const auto &[t, c] : lines) {
      text(out, left + pad, ty, t, c, size);
      ty += lineH;
    }
    return y + h;
  }

  /** 实体碰撞箱是不是显卡那边画。 */
  static bool boxesByGl(const Settings &s) { return s.gl3d && game::ghostgl::swapHooked(); }
  /** The view the GL renderer uses, lined up like the overlay's. */
  static game::ghostgl::View glView(const Settings &s, float alpha, float W, float H) {
    game::ghostgl::View view;
    view.flipForward = s.flipForward;
    view.gameFov = s.fovSource != 1;
    view.fovY = s.fovY;
    view.fovHorizontal = s.fovHorizontal;
    view.alpha = alpha;
    view.lagFrames = s.gl3dLag;
    view.smooth = s.gl3dSmooth;
    view.overlayW = W;
    view.overlayH = H;
    return view;
  }

  /** The chunk borders and redstone numbers, drawn by GL; rebuilt with each reading. */
  void updateHelperScene(const Settings &s, const game::CameraState &cam, float W, float H) {
    const bool want = mModuleOn && cam.valid && s.gl3d && (s.redstonePower || s.chunkBorders);
    if (!want) {
      if (mHelperKey.power) game::server::watchComparators({});
      if (mHelpers) {
        game::ghostgl::setHelpers(nullptr, {});
        mHelpers.reset();
      }
      mHelperKey = {};
      return;
    }
    const auto power = s.redstonePower ? game::powerSnapshot() : nullptr;
    const auto surface = s.chunkBorders ? game::surfaceSnapshot() : nullptr;
    const auto signals = s.redstonePower ? game::server::comparatorReadings() : nullptr;
    HelperKey key;
    key.power = power;
    key.surface = surface;
    key.signals = signals;
    key.hideZero = s.redstoneHideZero;
    if (key.power != mHelperKey.power) { // the comparators near the player, for the server to read their signal
      std::vector<game::server::ComparatorReading> cells;
      if (power)
        for (const auto &c : power->cells)
          if (c.kind == game::PowerKind::Comparator) cells.push_back({c.x, c.y, c.z, 0});
      game::server::watchComparators(std::move(cells));
    }
    if (!(key == mHelperKey)) {
      mHelperKey = key;
      game::helpers::Options o;
      o.signals = signals.get();
      o.redstone = s.redstonePower;
      o.chunks = s.chunkBorders;
      o.hideZero = s.redstoneHideZero;
      o.eye[0] = cam.position[0], o.eye[1] = cam.position[1], o.eye[2] = cam.position[2];
      mHelpers = game::helpers::build(power.get(), surface.get(), o);
    }
    game::ghostgl::setHelpers(mHelpers, glView(s, 1.0f, W, H));
  }

  /** The player's shapes, drawn by GL; rebuilt when they change. Moves the ones that follow the player. */
  void updateFigureScene(const Settings &s, const game::CameraState &cam, float W, float H) {
    std::vector<render::Figure> figs;
    std::uint64_t gen = 0;
    int dim = -1;
    if (mModuleOn && cam.valid && s.shapes) {
      const auto feet = feetBlock(cam);
      std::lock_guard lock(mMutex);
      for (auto &f : mFigures)
        if (f.follow && (f.x != feet.x || f.y != feet.y + 1 || f.z != feet.z)) {
          f.x = feet.x, f.y = feet.y + 1, f.z = feet.z;
          f.dimension = mDimension;
          mFiguresGen++;
        }
      gen = mFiguresGen;
      dim = mDimension;
      for (const auto &f : mFigures)
        if (f.visible && (f.dimension < 0 || dim < 0 || f.dimension == dim)) figs.push_back(f);
    }
    mFiguresWanted = !figs.empty();
    if (figs.empty() || !s.gl3d) {
      if (mFigureMesh) {
        game::ghostgl::setShapes(nullptr, {});
        mFigureMesh.reset();
      }
      mFigureMeshGen = 0;
      return;
    }
    if (gen != mFigureMeshGen || dim != mFigureMeshDim) {
      mFigureMeshGen = gen;
      mFigureMeshDim = dim;
      std::vector<std::string> skipped;
      const double eye[3] = {cam.position[0], cam.position[1], cam.position[2]};
      mFigureMesh = game::helpers::buildFigures(figs, eye, &skipped);
      std::string note;
      for (const auto &k : skipped) note += (note.empty() ? "" : "；") + k;
      if (note != mFigureSkipped) {
        mFigureSkipped = note;
        if (!note.empty()) notice("形状画不出来：" + note);
      }
    }
    game::ghostgl::setShapes(mFigureMesh, glView(s, 1.0f, W, H));
  }

  /** Why the redstone numbers are not shown, if they cannot be. */
  void drawHelperNotes(std::vector<DrawCommand> &out, const Settings &s, float W, float H) {
    std::string why;
    if (!s.gl3d)
      why = "区块边界、红石能量和形状要用 3D 绘制，先在「显示 → 3D 绘制」里打开「3D 绘制材质方块」";
    else if (!game::ghostgl::installed())
      why = "区块边界 / 红石能量 / 形状：正在接上 3D 绘制…";
    if (why.empty()) return;
    text(out, W / 2 - textWidth(why, 20) / 2, H - 200, why, kYellow, 20);
  }

  /** The overlay's camera: the game's eye, look direction and field of view (or the settings' when unknown). */
  static render::Camera overlayCamera(const Settings &s, const game::CameraState &cam, float W, float H) {
    render::Camera c;
    c.eye = {cam.position[0], cam.position[1], cam.position[2]};
    c.useForward = true;
    const double flip = s.flipForward ? -1.0 : 1.0;
    c.forward = {cam.forward[0] * flip, cam.forward[1] * flip, cam.forward[2] * flip};
    if (cam.fov > 0 && s.fovSource != 1) { // from the game's projection matrix: vertical
      c.fovYDeg = cam.fov > 3.2f ? cam.fov : float(cam.fov * 180.0 / 3.14159265358979);
      c.fovHorizontal = false;
    } else {
      c.fovYDeg = s.fovY;
      c.fovHorizontal = s.fovHorizontal;
    }
    c.width = W;
    c.height = H;
    return c;
  }

  /** "实体 5 个（悦灵 ×2、漏斗矿车 ×3）", worked out once per loaded structure. */
  const std::string &entitySummary(const LoadedFile &lf) {
    if (mEntitySummaryFor == lf.id()) return mEntitySummary;
    const auto &st = *lf.structure;
    std::map<std::string, int> count;
    for (const auto &e : st.entities) {
      auto e2 = e;
      e2.customName.clear(), e2.carries.clear();
      count[schematic::entityName(e2)]++;
    }
    std::vector<std::pair<std::string, int>> byCount(count.begin(), count.end());
    std::stable_sort(byCount.begin(), byCount.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
    mEntitySummary = "实体 " + std::to_string(st.entities.size()) + " 个（";
    for (std::size_t i = 0; i < byCount.size() && i < 4; i++)
      mEntitySummary += (i ? "、" : "") + byCount[i].first + " ×" + std::to_string(byCount[i].second);
    mEntitySummary += byCount.size() > 4 ? " 等）" : "）";
    mEntitySummaryFor = lf.id();
    return mEntitySummary;
  }

  /** The structure's entities near the camera (within 48 blocks): a box each, the nearest 16 with their names. */
  void drawEntities(std::vector<DrawCommand> &out, const Settings &s, const schematic::McStructure &st,
                    const game::CameraState &cam, float W, float H) {
    if (st.entities.empty()) return;
    const render::Camera c = overlayCamera(s, cam, W, H);
    const render::Projector proj(c);
    const auto &p = s.placement;
    struct Seen {
      double d2;
      render::Vec3 lo, hi;
      const schematic::EntityInfo *e;
    };
    std::vector<Seen> seen;
    const auto placed = placedEntitySet(s);
    for (const auto &e : st.entities) {
      if (placed.count(std::size_t(&e - st.entities.data()))) continue; // 轻松放置刚放下的
      if (!schematic::layerShown(p, std::clamp(int(std::floor(e.y)), 0, st.size.y - 1))) continue;
      const auto w = schematic::toPlacedPoint(e.x, e.y, e.z, st.size, p.transform);
      const auto [width, height] = schematic::entitySize(e.id);
      const render::Vec3 feet{p.origin.x + w[0], p.origin.y + w[1], p.origin.z + w[2]};
      const double dx = feet.x - c.eye.x, dy = feet.y + height / 2 - c.eye.y, dz = feet.z - c.eye.z;
      const double d2 = dx * dx + dy * dy + dz * dz;
      if (d2 > 48.0 * 48.0) continue;
      seen.push_back({d2, {feet.x - width / 2, feet.y, feet.z - width / 2},
                      {feet.x + width / 2, feet.y + height, feet.z + width / 2}, &e});
    }
    std::sort(seen.begin(), seen.end(), [](const Seen &a, const Seen &b) { return a.d2 < b.d2; }); // near first
    if (seen.size() > 96) seen.resize(96);
    constexpr std::uint32_t kEntity = 0xFFFFB347u;
    const bool models = mEntityScene && game::ghostgl::active(); // drawn in 3D: no box
    for (const auto &v : seen)
      if (!models || !game::entityModel(schematic::bedrockEntityId(v.e->id)))
        for (const auto &edge : render::boxEdges(v.lo, v.hi))
        if (auto l = proj.segment(edge[0], edge[1])) line(out, *l, kEntity, std::max(1.0f, s.lineWidth - 0.5f));
    int named = 0;
    for (const auto &v : seen) {
      if (named >= 16) break;
      const render::Vec3 top{(v.lo.x + v.hi.x) / 2, v.hi.y + 0.25, (v.lo.z + v.hi.z) / 2};
      if (proj.depth(top) < 0.3) continue;
      const auto pt = proj.point(top);
      if (!pt) continue;
      const std::string name = schematic::entityName(*v.e);
      const float size = std::clamp(float(24.0 * 4.0 / std::max(4.0, std::sqrt(v.d2))), 13.0f, 24.0f);
      const float w = textWidth(name, size) + size, h = size * 1.5f;
      const float x = (*pt)[0] - w / 2, y = (*pt)[1] - h;
      if (x > W || y > H || x + w < 0 || y + h < 0) continue;
      DrawCommand bg;
      bg.type = DrawCommandType::RectFilled;
      bg.x = x;
      bg.y = y;
      bg.w = w;
      bg.h = h;
      bg.color = 0xA0201810u;
      bg.x3 = 6;
      out.push_back(bg);
      text(out, x + size / 2, y + size * 1.1f, name, kEntity, size);
      named++;
    }
  }

  /** Entities Easy Place or the printer put down for this structure and placement: no longer drawn. */
  static std::set<std::size_t> placedEntitySet(const Settings &s) {
    const auto v = game::easy::placedEntities();
    std::set<std::size_t> out(v.begin(), v.end());
    for (int i : s.placedEntities) out.insert(std::size_t(i));
    return out;
  }

  /** Which structure and placement Settings::placedEntities is for: the world, the file, its entity count, where and how
   *  (the word is from the versions before 0.91, whose lists are still read). */
  static std::string placedEntitiesKey(const Settings &s, const LoadedFile &lf) {
    const auto &p = s.placement;
    return (p.world.empty() ? std::string() : p.world + "|") + p.file + "|" +
           std::to_string(lf.structure ? lf.structure->entities.size() : 0) + "|" +
           (p.dimension <= 0 ? "overworld" : std::to_string(p.dimension)) + "|" +
           std::to_string(p.origin.x) + "," + std::to_string(p.origin.y) + "," + std::to_string(p.origin.z) + "|" +
           std::to_string(p.transform.rot) + (p.transform.mirrorX ? "x" : "") + (p.transform.mirrorZ ? "z" : "");
  }

  /**
   * Keeps what Easy Place and the printer put down in the settings (the game's entities cannot be read back, so this is
   * how one is not put down twice, also after leaving the world), and tells Easy Place about it.
   */
  void syncPlacedEntities(Settings &s, const LoadedFile &lf) {
    auto fresh = game::easy::takePlacedEntities();
    const auto printed = game::server::takePrintedEntities();
    fresh.insert(fresh.end(), printed.begin(), printed.end());
    const auto key = placedEntitiesKey(s, lf);
    if (key != s.placedEntitiesFor || !fresh.empty()) {
      std::lock_guard lock(mMutex);
      if (mSettings.trackEntities(key, fresh)) saveSettings(settingsFile(), mSettings);
      s.placedEntitiesFor = mSettings.placedEntitiesFor;
      s.placedEntities = mSettings.placedEntities;
    }
    if (!s.placedEntities.empty()) game::easy::addPlacedEntities(s.placedEntities);
  }

  /** Reads the models of the structure's entities on a thread of their own (the first time takes a second or so). */
  void requestEntityModels(const LoadedFile &lf) {
    if (mEntityIdsFor != lf.id()) {
      std::set<std::string> ids;
      for (const auto &e : lf.structure->entities) ids.insert(schematic::bedrockEntityId(e.id));
      mEntityIds.assign(ids.begin(), ids.end());
      mEntityIdsFor = lf.id();
      mEntityNextLoad = {};
    }
    const auto now = std::chrono::steady_clock::now();
    if (mEntityLoading || now < mEntityNextLoad || !game::entityModelsPending(mEntityIds)) return;
    mEntityNextLoad = now + std::chrono::seconds(5);
    if (mEntityLoader.joinable()) mEntityLoader.join();
    mEntityLoading = true;
    mEntityLoader = std::thread([this, ids = mEntityIds] {
      try {
        game::loadEntityModels(ids);
      } catch (const std::exception &e) { // tried again in a few seconds
        mSelf.getLogger().error("Entity models: {}", e.what());
      }
      mEntityLoading = false;
    });
  }

  /**
   * 3D: the structure's entities near the camera (nearest 64 within 48 blocks) as the game's models in their rest
   * pose, one mesh with their textures in one atlas. Those without a model keep the overlay's box.
   */
  void updateEntityScene(const Settings &s, const LoadedFile &lf, const game::CameraState &cam, float W, float H) {
    const bool want = s.entities && s.gl3d && cam.valid && lf.structure && !lf.structure->entities.empty() &&
                      projectionShown();
    if (!want) {
      if (mEntityScene) {
        game::ghostgl::setEntities(nullptr, {});
        mEntityScene.reset();
        mEntityKey = 0;
      }
      return;
    }
    const auto &st = *lf.structure;
    const auto &p = s.placement;
    const auto &t = p.transform;
    struct Pick {
      double d2;
      std::size_t i;
      std::shared_ptr<const game::EntityModel> model;
    };
    std::vector<Pick> picks;
    const auto placed = placedEntitySet(s);
    for (std::size_t i = 0; i < st.entities.size(); i++) {
      const auto &e = st.entities[i];
      if (placed.count(i)) continue; // 轻松放置刚放下的
      if (!schematic::layerShown(p, std::clamp(int(std::floor(e.y)), 0, st.size.y - 1))) continue;
      const auto w = schematic::toPlacedPoint(e.x, e.y, e.z, st.size, t);
      const double dx = p.origin.x + w[0] - cam.position[0], dy = p.origin.y + w[1] - cam.position[1],
                   dz = p.origin.z + w[2] - cam.position[2];
      const double d2 = dx * dx + dy * dy + dz * dz;
      if (d2 <= 48.0 * 48.0) picks.push_back({d2, i, nullptr});
    }
    std::sort(picks.begin(), picks.end(), [](const Pick &a, const Pick &b) { return a.d2 < b.d2; });
    if (picks.size() > 64) picks.resize(64);
    for (auto &pk : picks) pk.model = game::entityModel(schematic::bedrockEntityId(st.entities[pk.i].id));
    std::erase_if(picks, [](const Pick &pk) { return !pk.model; });
    std::sort(picks.begin(), picks.end(), [](const Pick &a, const Pick &b) { return a.i < b.i; }); // moving about: the same mesh
    std::uint64_t key = std::hash<std::string>{}(lf.id()) ^ (std::uint64_t(game::entityModelsGen()) << 40);
    auto mix = [&key](std::uint64_t v) { key = (key ^ v) * 0x100000001B3ull; };
    mix(std::uint64_t(std::uint32_t(p.origin.x)) << 32 | std::uint32_t(p.origin.z));
    mix(std::uint64_t(std::uint32_t(p.origin.y)) | std::uint64_t(t.rot) << 32 | std::uint64_t(t.mirrorX) << 36 |
        std::uint64_t(t.mirrorZ) << 37);
    for (const auto &pk : picks) mix(pk.i + 1);
    auto view = glView(s, s.ghostAlpha, W, H);
    view.outlines = false;
    if (key == mEntityKey && mEntityScene) {
      game::ghostgl::setEntities(mEntityScene, view);
      return;
    }
    mEntityKey = key;
    if (picks.empty()) {
      game::ghostgl::setEntities(nullptr, {});
      mEntityScene.reset();
      return;
    }
    // The atlas: each model's texture once, in rows; a square image (tile = its side).
    std::vector<const game::EntityModel *> models;
    for (const auto &pk : picks)
      if (std::find(models.begin(), models.end(), pk.model.get()) == models.end()) models.push_back(pk.model.get());
    std::sort(models.begin(), models.end(), [](const auto *a, const auto *b) { return a->texture.height > b->texture.height; });
    int rowWidth = 256;
    for (const auto *m : models) rowWidth = std::max(rowWidth, m->texture.width);
    std::unordered_map<const game::EntityModel *, std::array<int, 2>> at;
    int x = 0, y = 0, rowH = 0;
    for (const auto *m : models) {
      if (x + m->texture.width > rowWidth) x = 0, y += rowH, rowH = 0;
      at[m] = {x, y};
      x += m->texture.width;
      rowH = std::max(rowH, m->texture.height);
    }
    const int side = std::max(rowWidth, y + rowH);
    auto atlas = std::make_shared<game::ghostgl::Atlas>();
    atlas->width = atlas->height = atlas->tile = side;
    atlas->rgba.assign(std::size_t(side) * std::size_t(side) * 4, 0);
    for (const auto *m : models) {
      const auto [ox, oy] = at[m];
      for (int row = 0; row < m->texture.height; row++)
        std::memcpy(&atlas->rgba[(std::size_t(oy + row) * std::size_t(side) + std::size_t(ox)) * 4],
                    &m->texture.rgba[std::size_t(row) * std::size_t(m->texture.width) * 4],
                    std::size_t(m->texture.width) * 4);
    }
    auto mesh = std::make_shared<game::ghostgl::Mesh>();
    mesh->origin[0] = p.origin.x, mesh->origin[1] = p.origin.y, mesh->origin[2] = p.origin.z;
    mesh->atlas = atlas;
    const float inv = 1.0f / float(side);
    for (const auto &pk : picks) {
      const auto &e = st.entities[pk.i];
      const auto &m = *pk.model;
      const auto feet = schematic::toPlacedPoint(e.x, e.y, e.z, st.size, t);
      const double yaw = schematic::placedYaw(e.yaw, t.mirrorX, t.mirrorZ, t.rot) * 3.14159265358979 / 180.0;
      const double c = std::cos(yaw), sn = std::sin(yaw), sc = m.scale;
      // The model faces -z; an entity with yaw 0 faces +z (south), 90 faces -x (west).
      auto place = [&](const render::Vec3 &q) -> render::Vec3 {
        return {-c * q.x + sn * q.z, q.y, -sn * q.x - c * q.z};
      };
      const auto [ox, oy] = at[&m];
      for (const auto &q : m.quads) {
        const auto n = place(q.n);
        const float shade = n.y > 0.5 ? 1.0f : n.y < -0.5 ? 0.5f : std::abs(n.z) > std::abs(n.x) ? 0.8f : 0.65f;
        const auto base = std::uint32_t(mesh->vertices.size());
        for (int k = 0; k < 4; k++) {
          const auto &qp = q.p[std::size_t(k)];
          const auto w = place({qp.x * sc, qp.y * sc, qp.z * sc});
          game::ghostgl::Vertex v{};
          v.pos[0] = float(feet[0] + w.x), v.pos[1] = float(feet[1] + w.y), v.pos[2] = float(feet[2] + w.z);
          v.local[0] = (float(ox) + q.uv[std::size_t(k)][0] * float(m.texture.width)) * inv;
          v.local[1] = (float(oy) + q.uv[std::size_t(k)][1] * float(m.texture.height)) * inv;
          v.shade = shade;
          v.edge[0] = v.edge[1] = 0.5f;
          v.size[0] = v.size[1] = 1.0f;
          mesh->vertices.push_back(v);
        }
        for (std::uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u}) mesh->indices.push_back(base + k);
      }
    }
    mEntityScene = mesh;
    game::ghostgl::setEntities(mesh, view);
  }

  /** The structure's sign text over the signs near the camera (nearest 12 within 16 blocks). */
  void drawSigns(std::vector<DrawCommand> &out, const Settings &s, const LoadedFile &lf, const game::CameraState &cam,
                 float W, float H) {
    const auto &st = *lf.structure;
    if (mSignsFor != lf.id()) { // of all the blocks with data only these are gone through every frame
      mSignsFor = lf.id();
      mSignCells.clear();
      for (const auto &[cell, extra] : st.blockExtras)
        if (!extra.text.empty()) mSignCells.push_back(cell);
    }
    if (mSignCells.empty()) return;
    const render::Camera c = overlayCamera(s, cam, W, H);
    const render::Projector proj(c);
    const auto &p = s.placement;
    struct Sign {
      double d2;
      render::Vec3 at;
      const std::string *text;
    };
    std::vector<Sign> signs;
    for (const auto cell : mSignCells) {
      const auto &extra = st.blockExtras.at(cell);
      const auto pos = st.position(cell);
      if (!schematic::layerShown(p, pos[1])) continue;
      const auto w = schematic::toPlaced(pos[0], pos[1], pos[2], st.size, p.transform);
      const render::Vec3 at{p.origin.x + w.x + 0.5, p.origin.y + w.y + 0.6, p.origin.z + w.z + 0.5};
      const double dx = at.x - c.eye.x, dy = at.y - c.eye.y, dz = at.z - c.eye.z;
      const double d2 = dx * dx + dy * dy + dz * dz;
      if (d2 > 16.0 * 16.0 || proj.depth(at) < 0.3) continue;
      signs.push_back({d2, at, &extra.text});
    }
    std::sort(signs.begin(), signs.end(), [](const Sign &a, const Sign &b) { return a.d2 > b.d2; }); // far first
    if (signs.size() > 12) signs.erase(signs.begin(), signs.end() - 12);
    for (const auto &sg : signs) {
      const auto pt = proj.point(sg.at);
      if (!pt) continue;
      std::vector<std::string> lines;
      for (std::size_t b = 0;;) {
        const auto e = sg.text->find('\n', b);
        lines.push_back(withoutFormatting(sg.text->substr(b, e == std::string::npos ? std::string::npos : e - b)));
        if (e == std::string::npos || lines.size() >= 9) break;
        b = e + 1;
      }
      const float size = std::clamp(float(26.0 * 4.0 / std::max(4.0, std::sqrt(sg.d2))), 13.0f, 26.0f);
      const float lineH = size * 1.25f;
      float w = 0;
      for (const auto &l : lines) w = std::max(w, textWidth(l, size));
      w += size;
      const float h = lineH * float(lines.size()) + size * 0.5f;
      const float x = (*pt)[0] - w / 2, y = (*pt)[1] - h / 2;
      if (x > W || y > H || x + w < 0 || y + h < 0) continue;
      DrawCommand bg;
      bg.type = DrawCommandType::RectFilled;
      bg.x = x;
      bg.y = y;
      bg.w = w;
      bg.h = h;
      bg.color = 0xB0201810u;
      bg.x3 = 6;
      out.push_back(bg);
      for (std::size_t i = 0; i < lines.size(); i++) {
        const auto &l = lines[i];
        text(out, (*pt)[0] - textWidth(l, size) / 2, y + size * 0.25f + lineH * float(i) + size,
             l, l == "--" ? kGrey : kWhite, size);
      }
    }
  }

  void drawWorld(std::vector<DrawCommand> &out, const Settings &s, const LoadedFile &lf, const game::CameraState &cam,
                 float W, float H) {
    const render::Camera c = overlayCamera(s, cam, W, H);
    render::Projector proj(c);
    const float lw = s.lineWidth;

    auto box = [&](const render::Vec3 &a, const render::Vec3 &b, std::uint32_t color, float width) {
      for (const auto &e : render::boxEdges(a, b))
        if (auto l = proj.segment(e[0], e[1])) line(out, *l, color, width);
    };

    // 报错模式: the cells that just went wrong blink.
    if (s.errorAlert) {
      const auto now = std::chrono::steady_clock::now();
      const bool on = std::fmod(std::chrono::duration<double>(now.time_since_epoch()).count() * 3.0, 1.0) < 0.6;
      for (const auto &a : mAlerts)
        if (on && now - a.at < std::chrono::seconds(5))
          box({a.x - 0.02, a.y - 0.02, a.z - 0.02}, {a.x + 1.02, a.y + 1.02, a.z + 1.02}, kRed, lw + 2);
    }
    if (s.alignTest) {
      auto f = feetBlock(cam);
      box({double(f.x), double(f.y), double(f.z)}, {f.x + 1.0, f.y + 1.0, f.z + 1.0}, kYellow, lw + 1);
    }
    if (s.selShow && mSelectionHere) { // 保存选区: the box, corner 1 green, corner 2 red
      box({std::min(s.selX1, s.selX2) - 0.02, std::min(s.selY1, s.selY2) - 0.02, std::min(s.selZ1, s.selZ2) - 0.02},
          {std::max(s.selX1, s.selX2) + 1.02, std::max(s.selY1, s.selY2) + 1.02, std::max(s.selZ1, s.selZ2) + 1.02},
          kYellow, lw + 1);
      box({s.selX1 + 0.1, s.selY1 + 0.1, s.selZ1 + 0.1}, {s.selX1 + 0.9, s.selY1 + 0.9, s.selZ1 + 0.9}, kGreen, lw + 1);
      box({s.selX2 + 0.15, s.selY2 + 0.15, s.selZ2 + 0.15}, {s.selX2 + 0.85, s.selY2 + 0.85, s.selZ2 + 0.85}, kRed, lw + 1);
    }
    if (mSavePieceBox) { // saving in pieces: the one being saved now, to fly to
      const auto &b = *mSavePieceBox;
      box({b.x1 + 0.05, b.y1 + 0.05, b.z1 + 0.05}, {b.x2 + 0.95, b.y2 + 0.95, b.z2 + 0.95}, kCyan, lw + 2);
    }
    // 轻松放置：准星对着时会放的格子（白框），刚放下 / 拦下的格子（绿 / 红框）。
    if (mEasyPreview) {
      const auto &c = mEasyPreview->first;
      box({c.x - 0.03, c.y - 0.03, c.z - 0.03}, {c.x + 1.03, c.y + 1.03, c.z + 1.03}, kWhite, lw + 2);
    }
    if (s.easyPlace)
      if (const auto m = game::easy::lastMark(); m && (m->placed || s.errorAlert)) { // 拦下的红框：报错模式
        const auto &c = m->cell;
        box({c.x - 0.06, c.y - 0.06, c.z - 0.06}, {c.x + 1.06, c.y + 1.06, c.z + 1.06}, m->placed ? kGreen : kRed,
            lw + 3);
      }

    if (s.villages) drawVillagesWorld(out, s, cam, proj, lw, W, H);
    if (s.entityBoxes && !boxesByGl(s)) drawEntityBoxes(out, cam, proj, lw);

    const auto &p = s.placement;
    if (!lf.structure || !projectionShown()) {
      drawExtras(out, s, proj, cam, lw);
      return;
    }
    const auto &st = *lf.structure;
    const auto fp = schematic::footprint(st.size, p.transform.rot);
    const auto &o = p.origin;
    box({double(o.x), double(o.y), double(o.z)}, {double(o.x + fp.x), double(o.y + fp.y), double(o.z + fp.z)}, kCyan,
        lw);
    if (p.layerMode != schematic::LayerMode::All && p.layer < fp.y) {
      const double ly = o.y + p.layer;
      box({double(o.x), ly, double(o.z)}, {double(o.x + fp.x), ly + 1, double(o.z + fp.z)}, kYellow, lw);
    }

    // Cells to outline, near the camera and in front of it. Correct blocks are not drawn; missing ones are
    // drawn on the outside of the structure and wherever the block below is already there (the next layer
    // to build); wrong blocks, wrong states and extra blocks always.
    using Cell = GhostCell;
    using schematic::CellStatus;
    const int cx = int(std::floor(cam.position[0])), cy = int(std::floor(cam.position[1])),
              cz = int(std::floor(cam.position[2]));
    // Which cells to draw and in what order only change with the reads and the camera's block.
    if (mCandChecks != mChecksGen || mCandAt[0] != cx || mCandAt[1] != cy || mCandAt[2] != cz) {
      mCandChecks = mChecksGen;
      mCandAt[0] = cx, mCandAt[1] = cy, mCandAt[2] = cz;
      mCand.clear();
      auto solidAt = [&](int x, int y, int z) {
        const auto *c = checkAt(x, y, z);
        return c && c->worldSolid;
      };
      // A world block with real blocks on all six sides cannot be seen: not outlined (outlines show through).
      auto buried = [&](const Check &c) {
        return c.worldSolid && solidAt(c.x + 1, c.y, c.z) && solidAt(c.x - 1, c.y, c.z) &&
               solidAt(c.x, c.y + 1, c.z) && solidAt(c.x, c.y - 1, c.z) && solidAt(c.x, c.y, c.z + 1) &&
               solidAt(c.x, c.y, c.z - 1);
      };
      auto pending = [&](int x, int y, int z) {
        const auto *c = checkAt(x, y, z);
        return !c || c->status == CellStatus::Missing || c->status == CellStatus::Unknown;
      };
      for (const auto &c : mChecks) {
        const auto &want = mExpected[std::size_t(c.palette)];
        // 活塞头：活塞推出来时才有，不画成缺的
        if (schematic::comesByItself(want.name) && (c.status == CellStatus::Missing || c.status == CellStatus::Unknown))
          continue;
        std::uint32_t color = kGhost;
        int priority = 1;
        // 放错 / 方向不对 / 多余的框只在报错模式里画
        if (!s.errorAlert &&
            (c.status == CellStatus::WrongBlock || c.status == CellStatus::WrongState || c.status == CellStatus::Extra))
          continue;
        switch (c.status) {
        case CellStatus::Correct: continue;
        case CellStatus::WrongBlock:
          if (buried(c)) continue;
          color = kWrong, priority = 0;
          break;
        case CellStatus::WrongState:
          if (buried(c)) continue;
          color = kState, priority = 0;
          break;
        case CellStatus::Extra:
          if (buried(c)) continue;
          color = kExtra, priority = 0;
          break;
        case CellStatus::Missing:
          if (!c.exposed && pending(c.x, c.y - 1, c.z)) continue; // inside: the layer above what is built
          break;
        case CellStatus::Unknown:
          if (want.isAir()) continue;
          if (!c.exposed) continue;
          break;
        }
        const std::int64_t dx = c.x - cx, dy = c.y - cy, dz = c.z - cz;
        mCand.push_back({c.x, c.y, c.z, dx * dx + dy * dy + dz * dz, priority, color, c.palette});
      }
      std::sort(mCand.begin(), mCand.end(), [](const Cell &a, const Cell &b) {
        return a.priority != b.priority ? a.priority < b.priority : a.d2 < b.d2;
      });
    }
    std::vector<Cell> cells; // in front of the camera
    cells.reserve(mCand.size());
    for (const auto &c : mCand)
      if (proj.depth({c.x + 0.5, c.y + 0.5, c.z + 0.5}) >= -1.0) cells.push_back(c);

    // Shared edges are drawn once. Key: min corner relative to the origin + axis.
    std::unordered_set<std::uint64_t> seen;
    auto edgeKey = [&](int x, int y, int z, int axis) {
      return (std::uint64_t(std::uint32_t(x - o.x) & 0x1FFFFF) << 43) |
             (std::uint64_t(std::uint32_t(y - o.y) & 0x1FFFFF) << 22) |
             (std::uint64_t(std::uint32_t(z - o.z) & 0xFFFFF) << 2) | std::uint64_t(axis);
    };
    const std::size_t limit = kMaxCommands - std::min(kMaxCommands, std::size_t(400)); // leave room for preview/text
    const bool textured = s.ghostStyle == 1;
    if (textured) {
      std::size_t outlined = 0; // wrong / extra blocks keep their outlines: leave room for them
      for (const auto &cell : cells) outlined += cell.priority == 0;
      const std::size_t reserve = std::min<std::size_t>(outlined * 8, 1200);
      if (!(s.gl3d && game::ghostgl::active())) // 3D draws them in the game's frame
        drawGhostBlocks(out, s, st, proj, c.eye, cells, limit > reserve ? limit - reserve : 0);
    }
    std::size_t boxes = 0;
    for (const auto &cell : cells) {
      if (textured && cell.priority != 0) continue; // drawn as blocks
      if (out.size() >= limit || boxes >= std::size_t(s.maxBoxes)) break;
      boxes++;
      const int X = cell.x, Y = cell.y, Z = cell.z;
      // 12 edges as (start corner, axis): axis 0 = x, 1 = y, 2 = z.
      const int edges[12][4] = {{X, Y, Z, 0},         {X, Y + 1, Z, 0},     {X, Y, Z + 1, 0},     {X, Y + 1, Z + 1, 0},
                                {X, Y, Z, 1},         {X + 1, Y, Z, 1},     {X, Y, Z + 1, 1},     {X + 1, Y, Z + 1, 1},
                                {X, Y, Z, 2},         {X + 1, Y, Z, 2},     {X, Y + 1, Z, 2},     {X + 1, Y + 1, Z, 2}};
      for (const auto &e : edges) {
        if (!seen.insert(edgeKey(e[0], e[1], e[2], e[3])).second) continue;
        render::Vec3 a{double(e[0]), double(e[1]), double(e[2])};
        render::Vec3 b = a;
        (e[3] == 0 ? b.x : e[3] == 1 ? b.y : b.z) += 1;
        if (auto l = proj.segment(a, b)) line(out, *l, cell.color, cell.priority == 0 ? lw : std::max(1.0f, lw - 1));
      }
    }
    drawExtras(out, s, proj, cam, lw);
  }

  /** A palette block's shape in the world: from the structure's own states, turned with the placement. */
  const render::Shape &placedShape(const Settings &s, const schematic::McStructure &st, int palette) {
    if (mShapesKey != mExpectedKey || mShapes.size() != st.palette.size()) {
      mShapesKey = mExpectedKey;
      mShapes.assign(st.palette.size(), std::nullopt);
    }
    auto &slot = mShapes[std::size_t(palette)];
    if (!slot) {
      const auto &t = s.placement.transform;
      auto shape = render::blockShape(paletteOf(st)[std::size_t(palette)]);
      render::transformShape(shape, t.mirrorX, t.mirrorZ, t.rot);
      slot = std::move(shape);
    }
    return *slot;
  }

  /** Fences, panes, redstone dust: the shape with arms toward the structure's blocks around (x, y, z). False for others. */
  bool joinedShape(const Settings &s, const schematic::McStructure &st, int x, int y, int z, int palette,
                   render::Shape &out, const std::function<bool(int, int, int)> &gone = {}) {
    return joinedShapeFor(s.placement, st, paletteOf(st), x, y, z, palette, out, gone);
  }

  /**
   * joinedShape for any placement, with its palette (names as in the structure, not turned). gone: cells of the world whose
   * block is not there yet, for a block that is: it has no arm that way so far.
   */
  static bool joinedShapeFor(const schematic::Placement &p, const schematic::McStructure &st,
                             const std::vector<schematic::BlockSpec> &palette, int x, int y, int z, int index,
                             render::Shape &out, const std::function<bool(int, int, int)> &gone = {}) {
    const auto &spec = palette[std::size_t(index)];
    const auto fam = render::connectFamily(spec.name);
    const bool dust = render::reachesFromNeighbours(spec);
    const int grows = render::growsTo(spec); // kelp, hanging vines: a tip only at the end of the column
    const bool chest = render::isPairedChest(spec.name);
    if (fam == render::Family::None && !dust && !grows && !chest) return false;
    const auto &t = p.transform;
    const auto around = [&](int dx, int dy, int dz) -> const schematic::BlockSpec * {
      int wx = t.mirrorX ? -dx : dx, wz = t.mirrorZ ? -dz : dz;
      for (int i = 0; i < (t.rot & 3); i++) wx = -std::exchange(wz, wx);
      const int j = expectedAtP(p, st, x + wx, y + dy, z + wz);
      if (j < 0 || std::size_t(j) >= palette.size() || (gone && gone(x + wx, y + dy, z + wz))) return nullptr;
      return &palette[std::size_t(j)];
    };
    if (chest) { // a double one's half
      const auto at = schematic::toLocal(x - p.origin.x, y - p.origin.y, z - p.origin.z, st.size, t);
      const auto extra = at ? st.blockExtras.find(st.index(at->x, at->y, at->z)) : st.blockExtras.end();
      if (extra == st.blockExtras.end()) return false;
      const int dx = extra->second.pairDx, dz = extra->second.pairDz;
      const auto *other = dx || dz ? around(dx, 0, dz) : nullptr; // the same block, facing the same way
      if (!other || other->name != spec.name || other->states != spec.states) return false;
      out = render::chestHalf(spec, dx, dz);
    } else if (dust) out = render::dustShape(render::dustReaches(around));
    else if (grows) out = render::grownShape(spec, around(0, grows, 0));
    else
      out = render::blockShape(spec, [&](int dx, int dz) {
        const auto *next = around(dx, 0, dz);
        return next && render::joins(fam, *next, dx, dz);
      });
    render::transformShape(out, t.mirrorX, t.mirrorZ, t.rot);
    return true;
  }

  /**
   * Texture atlas of the faces the palette's blocks show (up, down, side, front…): tileOf[palette * kTexFaces +
   * face]. Faces with the same picture share a tile.
   */
  static std::shared_ptr<const game::ghostgl::Atlas> buildAtlas(const std::vector<schematic::BlockSpec> &palette,
                                                                const std::function<const render::Shape &(int)> &shapeOf) {
    static_assert(int(game::BlockFace::Beside) + 1 == render::kTexFaces && int(render::TexFace::Beside) + 1 == render::kTexFaces);
    auto atlas = std::make_shared<game::ghostgl::Atlas>();
    constexpr int kTile = 16;
    constexpr std::size_t kBytes = std::size_t(kTile) * kTile * 4;
    std::vector<std::string> tiles; // kBytes each
    std::unordered_map<std::string, int> byPixels;
    atlas->tileOf.assign(palette.size() * render::kTexFaces, -1);
    for (std::size_t p = 0; p < palette.size(); p++) {
      bool used[render::kTexFaces] = {true, true, true}; // up, down, side: fences, panes and the 2D fallback
      for (const auto &q : shapeOf(int(p)).quads) used[int(q.tex)] = true;
      for (int f = 0; f < render::kTexFaces; f++) {
        if (!used[f]) continue;
        const auto tint = render::textureTint(palette[p], render::TexFace(f));
        const auto img = game::blockFaceImage(palette[p], game::BlockFace(f));
        std::string tile(kBytes, '\0');
        for (int y = 0; y < kTile; y++)
          for (int x = 0; x < kTile; x++) {
            auto *d = reinterpret_cast<std::uint8_t *>(&tile[(std::size_t(y) * kTile + std::size_t(x)) * 4]);
            if (img) {
              const int side = std::min(img->width, img->height);
              const auto *px = &img->rgba[(std::size_t(y * side / kTile) * std::size_t(img->width) +
                                           std::size_t(x * side / kTile)) * 4];
              std::memcpy(d, px, 4);
              if (tint)
                for (int k = 0; k < 3; k++) d[k] = std::uint8_t(d[k] * ((*tint >> (16 - 8 * k)) & 255) / 255);
            } else { // no texture: the ghost colour
              d[0] = (kGhost >> 16) & 255, d[1] = (kGhost >> 8) & 255, d[2] = kGhost & 255, d[3] = 255;
            }
            if (const int dye = render::textureDye(palette[p]); dye >= 0) {
              const auto c = dyeShade(dye, img ? d[0] : -1, d[1], d[2]);
              d[0] = (c >> 16) & 255, d[1] = (c >> 8) & 255, d[2] = c & 255;
              if (!img) d[3] = 255;
            }
          }
        auto [it, added] = byPixels.emplace(tile, int(tiles.size()));
        if (added) tiles.push_back(std::move(tile));
        atlas->tileOf[p * render::kTexFaces + std::size_t(f)] = it->second;
      }
    }
    const int count = std::max(1, int(tiles.size()));
    const int cols = std::max(1, int(std::ceil(std::sqrt(double(count)))));
    const int rows = (count + cols - 1) / cols;
    atlas->tile = kTile;
    atlas->width = cols * kTile;
    atlas->height = rows * kTile;
    atlas->rgba.assign(std::size_t(atlas->width) * std::size_t(atlas->height) * 4, 0);
    for (std::size_t i = 0; i < tiles.size(); i++) {
      const int ox = int(i % std::size_t(cols)) * kTile, oy = int(i / std::size_t(cols)) * kTile;
      for (int y = 0; y < kTile; y++)
        std::memcpy(&atlas->rgba[(std::size_t(oy + y) * std::size_t(atlas->width) + std::size_t(ox)) * 4],
                    &tiles[i][std::size_t(y) * kTile * 4], std::size_t(kTile) * 4);
    }
    atlas->mips = render::atlasMips(atlas->rgba, atlas->width, atlas->height, kTile);
    return atlas;
  }

  using MeshCell = render::MeshCell;
  using MeshWorld = render::MeshWorld;

  // ---- 多个投影: the other projections (worker thread) ----

  struct ExtraView {
    std::string key; // file, place and turn
    schematic::Placement placement;
    std::shared_ptr<LoadedFile> lf;
    std::vector<schematic::BlockSpec> palette;  // the file's, with the blocks replaced in it
    std::vector<schematic::BlockSpec> expected; // the same turned with the placement
    std::vector<std::optional<render::Shape>> shapes;
    std::shared_ptr<const game::ghostgl::Atlas> atlas;
    int atlasTextures = -1;
    std::string cellsKey, queryKey;
    std::vector<schematic::Vec3i> queries;
    std::vector<Check> cells; // within the radius
    bool classified = false;
    std::shared_ptr<const game::BlockSnapshot> usedSnap, usedNear;
    std::unordered_map<std::uint64_t, std::pair<schematic::CellStatus, bool>> compared; // (palette, block read) -> status, standsOtherwise()
    std::vector<MeshCell> missing;                           // drawn
    std::vector<schematic::Vec3i> built;                     // whole cubes already there (they hide the ghosts behind)
    std::vector<MeshCell> partly;                            // doors, stairs…: other blocks that do
    std::unordered_set<std::uint64_t> gone;                  // cells without their block, or with another one
    std::unordered_map<std::uint64_t, const Check *> real;   // those standing otherwise than here (into cells)
    std::uint64_t missingKey = 0;
    std::shared_ptr<const game::ghostgl::Mesh> mesh;
    std::uint64_t meshKey = 0;
  };
  std::vector<ExtraView> mExtraViews;
  std::map<std::string, std::shared_ptr<LoadedFile>> mExtraFiles;
  std::unordered_set<std::string> mExtraNoted; // files of theirs that could not be read: said once each
  std::string mSignsFor;                // the file mSignCells is of
  std::vector<std::size_t> mSignCells;  // its cells with text
  std::vector<schematic::Vec3i> mMainQueries, mMainWater, mExtraQueries; // what the block reader reads
  std::string mExtraQueryKey;
  bool mExtraScenesSet = false;

  /** The block reader's list: the shown projection's cells, then the others'. */
  void pushQueries() {
    std::vector<schematic::Vec3i> all = mMainQueries;
    all.insert(all.end(), mExtraQueries.begin(), mExtraQueries.end());
    game::setBlockQueries(std::move(all), mMainWater);
  }

  const render::Shape &extraShape(ExtraView &v, int i) {
    const auto &st = *v.lf->structure;
    if (v.shapes.size() != st.palette.size()) v.shapes.assign(st.palette.size(), std::nullopt);
    auto &slot = v.shapes[std::size_t(i)];
    if (!slot) {
      const auto &t = v.placement.transform;
      auto shape = render::blockShape(v.palette[std::size_t(i)]);
      render::transformShape(shape, t.mirrorX, t.mirrorZ, t.rot);
      slot = std::move(shape);
    }
    return *slot;
  }

  static std::string extraKey(const schematic::Placement &e) {
    return e.file + "|" + std::to_string(e.origin.x) + "," + std::to_string(e.origin.y) + "," + std::to_string(e.origin.z) +
           "|" + std::to_string(e.transform.rot) + std::to_string(e.transform.mirrorX) + std::to_string(e.transform.mirrorZ);
  }

  /**
   * The other projections: the cells near the camera read along with the shown one's, the missing ones drawn (3D
   * meshes here; the overlay's outlines in drawExtras).
   */
  void updateExtras(const Settings &s, const game::CameraState &cam, float W, float H) {
    std::vector<ExtraView> next;
    const auto pal = game::server::palette();
    std::vector<const schematic::Placement *> shown;
    std::unordered_set<std::string> files; // of this world's: kept loaded while they are hidden, too
    {
      std::lock_guard lock(mMutex);
      for (const auto &e : s.extras) {
        if (!inThisWorld(e.world)) continue;
        files.insert(e.file);
        if (e.visible && !e.file.empty() && shown.size() < Settings::kMaxExtras && sameDimension(e.dimension, mDimension))
          shown.push_back(&e);
      }
    }
    if (s.extrasShown && projectionsOn() && cam.valid)
      for (const auto *shownOne : shown) {
        const auto &e = *shownOne;
        const auto &list = s.replacedIn(e.file);
        const auto key = extraKey(e) + layerKey(e) + replaceKey(list, pal.get());
        auto it = std::find_if(mExtraViews.begin(), mExtraViews.end(), [&](const ExtraView &v) { return v.key == key; });
        ExtraView v;
        if (it != mExtraViews.end()) v = std::move(*it);
        const auto lf = extraFile(e.file);
        if (v.key != key || v.lf != lf) { // new, or its file was read again
          v = ExtraView{};
          v.key = key;
          v.placement = e;
          v.lf = lf;
        }
        if (!lf->structure) {
          if (mExtraNoted.insert(lf->id()).second) notice("其他投影「" + e.file + "」画不出来：" + lf->error);
          continue;
        }
        if (v.expected.empty()) {
          const auto &t = e.transform;
          v.palette = replacedPalette(list, lf->structure->palette, pal.get());
          v.expected = v.palette;
          for (auto &b : v.expected) b = schematic::transformBlock(std::move(b), t);
        }
        next.push_back(std::move(v));
      }
    mExtraViews = std::move(next);
    std::erase_if(mExtraFiles, [&](const auto &f) { return !files.contains(f.first); }); // its memory is given back

    // The cells to read and check, again when the camera moves a few blocks.
    const int R = s.radius, q = std::max(2, R / 4), RQ = R + q;
    auto div = [q](int v) { return v >= 0 ? v / q : (v - q + 1) / q; };
    const int cx = int(std::floor(cam.position[0])), cy = int(std::floor(cam.position[1])),
              cz = int(std::floor(cam.position[2]));
    const std::string qkey = std::to_string(R) + "|" + std::to_string(div(cx)) + "," + std::to_string(div(cy)) + "," +
                             std::to_string(div(cz));
    const std::string ckey = qkey + "|" + std::to_string(cx) + "," + std::to_string(cy) + "," + std::to_string(cz);
    std::string allKey;
    for (auto &v : mExtraViews) {
      allKey += v.lf->id() + v.key + "@" + qkey + ";";
      if (v.cellsKey == ckey) continue;
      v.cellsKey = ckey;
      v.classified = false;
      v.cells.clear();
      const auto &st = *v.lf->structure;
      const auto &p = v.placement;
      const auto fp = schematic::footprint(st.size, p.transform.rot);
      const auto &o = p.origin;
      const bool requery = v.queryKey != qkey;
      const auto [firstShown, lastShown] = schematic::shownLayers(p, fp.y);
      std::vector<schematic::Vec3i> queries;
      for (int y = std::max(o.y, cy - RQ); y <= std::min(o.y + fp.y - 1, cy + RQ); y++) {
        if (!schematic::layerShown(p, y - o.y)) continue;
        for (int z = std::max(o.z, cz - RQ); z <= std::min(o.z + fp.z - 1, cz + RQ); z++)
          for (int x = std::max(o.x, cx - RQ); x <= std::min(o.x + fp.x - 1, cx + RQ); x++) {
            const auto local = schematic::toLocal(x - o.x, y - o.y, z - o.z, st.size, p.transform);
            if (!local) continue;
            const auto idx = st.at(local->x, local->y, local->z);
            if (idx < 0 || std::size_t(idx) >= v.expected.size()) continue;
            const auto &want = v.expected[std::size_t(idx)];
            if (want.isAir() || want.isVoid() || schematic::comesByItself(want.name)) continue; // only missing ones drawn
            const int dx = x - cx, dy = y - cy, dz = z - cz, d2 = dx * dx + dy * dy + dz * dz;
            if (requery && d2 <= RQ * RQ) queries.push_back({x, y, z});
            if (d2 > R * R) continue;
            const bool exposed = local->y == firstShown || local->y == lastShown || v.lf->exposed.empty() ||
                                 v.lf->exposed[st.index(local->x, local->y, local->z)];
            v.cells.push_back({x, y, z, idx, exposed, schematic::CellStatus::Unknown, false, -1, false});
          }
      }
      if (requery) {
        v.queryKey = qkey;
        v.queries = std::move(queries);
      }
    }
    if (allKey != mExtraQueryKey) {
      mExtraQueryKey = allKey;
      mExtraQueries.clear();
      for (const auto &v : mExtraViews) mExtraQueries.insert(mExtraQueries.end(), v.queries.begin(), v.queries.end());
      schematic::keepNearest(mExtraQueries, 30000, {cx, cy, cz});
      pushQueries();
    }

    // What is missing, with the latest reads.
    const auto snap = game::blockSnapshot(), nearSnap = game::nearSnapshot();
    using schematic::CellStatus;
    for (auto &v : mExtraViews) {
      if (v.classified && v.usedSnap == snap && v.usedNear == nearSnap) continue;
      v.classified = true;
      v.usedSnap = snap, v.usedNear = nearSnap;
      std::unordered_set<std::uint64_t> there;
      v.gone.clear();
      for (auto &c : v.cells) {
        const auto *info = game::seenIn({nearSnap.get(), snap.get()}, game::packPos(c.x, c.y, c.z));
        if (!info) {
          c.status = CellStatus::Unknown;
          c.real = c.realHalf = nullptr;
        } else {
          const std::uint64_t k = (std::uint64_t(std::uint32_t(c.palette)) << 44) ^ reinterpret_cast<std::uintptr_t>(info);
          auto it = v.compared.find(k);
          if (it == v.compared.end()) {
            if (v.compared.size() > 50000) v.compared.clear();
            const auto &want = v.expected[std::size_t(c.palette)];
            it = v.compared
                     .emplace(k, std::pair(schematic::compareBlock(want, info->name, info->states), standsOtherwise(want, *info)))
                     .first;
          }
          c.status = it->second.first;
          const game::BlockInfo *other = nullptr;
          if (const int half = schematic::easy::otherHalf(info->name, &info->states))
            other = game::seenIn({nearSnap.get(), snap.get()}, game::packPos(c.x, c.y + half, c.z));
          noteReal(c, v.expected[std::size_t(c.palette)], *info, other && other->name == info->name ? other : nullptr,
                   it->second.second);
        }
        if (c.status != CellStatus::Missing && c.status != CellStatus::Unknown) there.insert(game::packPos(c.x, c.y, c.z));
        if (c.status == CellStatus::Missing || c.status == CellStatus::WrongBlock) v.gone.insert(game::packPos(c.x, c.y, c.z));
      }
      v.missing.clear();
      v.built.clear();
      v.partly.clear(), v.real.clear();
      std::uint64_t key = 0xcbf29ce484222325ull;
      for (const auto &c : v.cells) {
        if (c.status == CellStatus::Correct || c.status == CellStatus::WrongState) {
          if (const auto &shape = extraShape(v, c.palette); shape.full && !shape.clear) {
            v.built.push_back({c.x, c.y, c.z});
            key = (key ^ (game::packPos(c.x, c.y, c.z) * 37 + 5)) * 0x100000001B3ull;
          } else if (c.exposed && hidesInPart(v.expected[std::size_t(c.palette)])) {
            v.partly.push_back({c.x, c.y, c.z, c.palette});
            if (c.real) v.real[game::packPos(c.x, c.y, c.z)] = &c;
            key = (key ^ (game::packPos(c.x, c.y, c.z) * 41 + (c.real ? realLook(c) : std::uint64_t(c.palette)))) * 0x100000001B3ull;
          }
          continue;
        }
        if (c.status == CellStatus::Missing) {
          if (!c.exposed && !there.count(game::packPos(c.x, c.y - 1, c.z))) continue; // inside: the layer above what is built
        } else if (c.status != CellStatus::Unknown || !c.exposed) {
          continue;
        }
        v.missing.push_back({c.x, c.y, c.z, c.palette});
        key = (key ^ (game::packPos(c.x, c.y, c.z) * 31 + std::uint64_t(c.palette))) * 0x100000001B3ull;
      }
      v.missingKey = key;
    }

    // 3D: one mesh each.
    std::vector<std::shared_ptr<const game::ghostgl::Mesh>> meshes;
    if (s.gl3d && s.ghostStyle == 1) {
      const int textures = mTextureGen.load();
      for (auto &v : mExtraViews) {
        if (v.missing.empty() || meshes.size() >= game::ghostgl::kMaxExtraMeshes) continue;
        const auto &st = *v.lf->structure;
        auto shapeOf = [&](int i) -> const render::Shape & { return extraShape(v, i); };
        if (!v.atlas || v.atlasTextures != textures) {
          v.atlas = buildAtlas(v.palette, shapeOf);
          v.atlasTextures = textures;
          v.mesh.reset();
        }
        if (!v.mesh || v.meshKey != v.missingKey) {
          v.meshKey = v.missingKey;
          MeshWorld world;
          world.built = v.built;
          world.shapes = v.partly;
          std::unordered_map<std::uint64_t, int> shapes;
          for (const auto &c : v.partly) shapes[game::packPos(c.x, c.y, c.z)] = c.palette;
          world.shapeAt = [&](int x, int y, int z) {
            const auto it = shapes.find(game::packPos(x, y, z));
            return it == shapes.end() ? -1 : it->second;
          };
          std::vector<signed char> solidPalette(st.palette.size(), -1);
          world.fullAt = [&](int x, int y, int z) {
            const int i = expectedAtP(v.placement, st, x, y, z);
            if (i < 0) return false;
            auto &known = solidPalette[std::size_t(i)];
            if (known < 0) known = extraShape(v, i).full && !extraShape(v, i).clear;
            return known == 1;
          };
          v.mesh = render::ghostMesh(
              v.placement.origin, v.missing, v.atlas, shapeOf,
              [&](const MeshCell &c, render::Shape &out) {
                if (const auto it = v.real.find(game::packPos(c.x, c.y, c.z)); it != v.real.end()) {
                  out = realShape(*it->second);
                  return true;
                }
                if (!shapes.count(game::packPos(c.x, c.y, c.z)))
                  return joinedShapeFor(v.placement, st, v.palette, c.x, c.y, c.z, c.palette, out);
                return joinedShapeFor(v.placement, st, v.palette, c.x, c.y, c.z, c.palette, out,
                                      [&](int x, int y, int z) { return v.gone.count(game::packPos(x, y, z)) > 0; });
              },
              &world);
        }
        meshes.push_back(v.mesh);
      }
    }
    if (!meshes.empty() || mExtraScenesSet) {
      mExtraScenesSet = !meshes.empty();
      auto view = glView(s, s.ghostAlpha, W, H);
      view.tint = s.ghostBlue ? kBlueTint : 0.0f;
      game::ghostgl::setExtraScenes(std::move(meshes), view);
    }
  }

  /** The other projections on the overlay: their outlines and names; their missing blocks when 3D does not draw them. */
  void drawExtras(std::vector<DrawCommand> &out, const Settings &s, const render::Projector &proj,
                  const game::CameraState &cam, float lw) {
    if (mExtraViews.empty()) return;
    auto box = [&](const render::Vec3 &a, const render::Vec3 &b, std::uint32_t color, float width) {
      for (const auto &e : render::boxEdges(a, b))
        if (auto l = proj.segment(e[0], e[1])) line(out, *l, color, width);
    };
    const bool glDraws = s.gl3d && s.ghostStyle == 1 && game::ghostgl::active();
    struct Near {
      int x, y, z;
      std::int64_t d2;
    };
    std::vector<Near> cells;
    const int cx = int(std::floor(cam.position[0])), cy = int(std::floor(cam.position[1])),
              cz = int(std::floor(cam.position[2]));
    for (const auto &v : mExtraViews) {
      const auto &st = *v.lf->structure;
      const auto fp = schematic::footprint(st.size, v.placement.transform.rot);
      const auto &o = v.placement.origin;
      box({double(o.x), double(o.y), double(o.z)}, {double(o.x + fp.x), double(o.y + fp.y), double(o.z + fp.z)},
          kOtherBox, lw);
      if (auto pt = proj.point({o.x + fp.x / 2.0, o.y + fp.y + 0.6, o.z + fp.z / 2.0})) {
        auto name = v.placement.file;
        if (const auto slash = name.find_last_of('/'); slash != std::string::npos) name = name.substr(slash + 1);
        text(out, (*pt)[0] - textWidth(name, 18) / 2, (*pt)[1], name, kOtherBox, 18);
      }
      if (!glDraws)
        for (const auto &c : v.missing) {
          const std::int64_t dx = c.x - cx, dy = c.y - cy, dz = c.z - cz;
          if (proj.depth({c.x + 0.5, c.y + 0.5, c.z + 0.5}) >= -1.0) cells.push_back({c.x, c.y, c.z, dx * dx + dy * dy + dz * dz});
        }
    }
    if (cells.empty()) return;
    const std::size_t room = std::min<std::size_t>(std::size_t(std::max(s.maxBoxes / 2, 50)), 250);
    if (cells.size() > room) {
      std::nth_element(cells.begin(), cells.begin() + std::ptrdiff_t(room), cells.end(),
                       [](const Near &a, const Near &b) { return a.d2 < b.d2; });
      cells.resize(room);
    }
    for (const auto &c : cells) {
      if (out.size() + 12 >= kMaxCommands) break;
      box({double(c.x), double(c.y), double(c.z)}, {c.x + 1.0, c.y + 1.0, c.z + 1.0}, kGhost, std::max(1.0f, lw - 1));
    }
  }

  /** What was found at a cell near the camera; null: not one of the projection's. */
  const Check *checkAt(int x, int y, int z) const {
    const auto i = mPlaces.find(game::packPos(x, y, z));
    return i < mChecks.size() ? &mChecks[i] : nullptr;
  }

  /** An expected block against the one in the world (mCompareKey is mExpectedKey); the same pairs come up again and again. */
  Compared compared(int palette, const game::BlockInfo &have) {
    const auto k = std::uint64_t(reinterpret_cast<std::uintptr_t>(&have)) << 16 ^ std::uint64_t(palette);
    if (palette < 0xFFFF)
      if (auto it = mCompared.find(k); it != mCompared.end()) return it->second;
    const auto &want = mExpected[std::size_t(palette)];
    const Compared r{schematic::compareBlock(want, have.name, have.states),
                     !schematic::isReplaceable(have.name, &have.states),
                     schematic::easy::sightOf(have.name, &have.states),
                     schematic::piecesLeft(want, have.name, have.states) > 0, mayHaveGrown(want, have), standsOtherwise(want, have)};
    if (palette < 0xFFFF && mCompared.size() < 200000) mCompared.emplace(k, r);
    return r;
  }

  /**
   * 完整结构 of a structure too big to check all of: which of its outer blocks to show past the cells near the camera,
   * and which of these are there already. Others chosen take their place once they are read. While it is not `shown`,
   * nothing is read, but what was read is kept.
   */
  void updateFarShell(const Settings &s, const LoadedFile &lf, const game::CameraState &cam, bool wanted, bool shown) {
    if (!shown || !wanted) {
      if (mFarList) game::setFarQueries({});
      mFarList = 0;
      if (!wanted && !mFarKey.empty()) {
        mFarKey.clear();
        mFarCells = {}, mFarNext = {}, mFarStates = {}, mFarRead = {};
        mFarGen++;
      }
      return;
    }
    const auto &st = *lf.structure;
    const auto &p = s.placement;
    const std::string key = mExpectedKey + "|" + std::to_string(p.origin.x) + "," + std::to_string(p.origin.y) + "," +
                            std::to_string(p.origin.z) + "|" + layerKey(p);
    const auto step = [](double at) { return int(std::floor(at / 16)); };
    const schematic::Vec3i at{step(cam.position[0]), step(cam.position[1]), step(cam.position[2])};
    if (key != mFarKey) mFarKey = key, mFarRead = {}, mFarList = 0;
    const auto showUnread = [this] { // nothing is known of them yet
      mFarCells = mFarNext;
      mFarStates.assign(mFarCells.size(), Far::Missing);
      mFarShown = mFarList;
      mFarGen++;
    };
    // The nearest again when the camera has moved, but not before the last list was read.
    if (!mFarList || (mFarCut && !(at == mFarAt) && (mFarRead.list == mFarList || !mFarRead.blocks))) {
      mFarAt = at;
      auto cells = outerCells(s, lf, {int(std::floor(cam.position[0])), int(std::floor(cam.position[1])),
                                      int(std::floor(cam.position[2]))}, mFarCut);
      mFarNext.clear();
      for (const auto &c : cells)
        if (const auto in = schematic::toLocal(c.x - p.origin.x, c.y - p.origin.y, c.z - p.origin.z, st.size, p.transform))
          mFarNext.push_back({c.x, c.y, c.z, int(st.at(in->x, in->y, in->z))});
      mFarList = game::setFarQueries(std::move(cells));
      if (!mFarRead.blocks) showUnread();
    }
    auto read = game::farBlocks();
    if (!read.list && mFarRead.blocks) { // it begins anew: another world
      mFarRead = {};
      showUnread();
    }
    if (!read.blocks || read.list != mFarList || read == mFarRead) return;
    mFarRead = std::move(read);
    std::vector<Far> states;
    states.reserve(mFarNext.size());
    for (const auto &c : mFarNext) {
      const auto *info = mFarRead.blocks->at(c.x, c.y, c.z);
      const auto is = info ? compared(c.palette, *info).status : schematic::CellStatus::Missing; // null: its chunk is not loaded
      states.push_back(is == schematic::CellStatus::Missing                                               ? Far::Missing
                       : is == schematic::CellStatus::Correct || is == schematic::CellStatus::WrongState ? Far::Built
                                                                                                          : Far::Other);
    }
    if (mFarShown == mFarList && states == mFarStates) return;
    if (mFarShown != mFarList) mFarCells = mFarNext, mFarShown = mFarList;
    mFarStates = std::move(states);
    mFarGen++;
  }

  /** The placed structure's blocks one can see, of the shown layers: the kMaxFarCells nearest to `eye`; `cut`: there are more. */
  std::vector<schematic::Vec3i> outerCells(const Settings &s, const LoadedFile &lf, schematic::Vec3i eye, bool &cut) const {
    const auto &st = *lf.structure;
    const auto &p = s.placement;
    std::vector<schematic::Vec3i> cells;
    cut = false;
    const auto fewer = [&] {
      cut |= cells.size() > kMaxFarCells;
      schematic::keepNearest(cells, kMaxFarCells, eye);
    };
    const auto add = [&](int x, int y, int z) {
      const auto idx = st.at(x, y, z);
      if (idx < 0 || std::size_t(idx) >= mExpected.size()) return;
      const auto &b = mExpected[std::size_t(idx)];
      if (b.isAir() || b.isVoid() || schematic::comesByItself(b.name)) return;
      const auto pc = schematic::toPlaced(x, y, z, st.size, p.transform);
      cells.push_back({p.origin.x + pc.x, p.origin.y + pc.y, p.origin.z + pc.z});
      if (cells.size() >= 4 * kMaxFarCells) fewer();
    };
    // Where the shown layers end inside the structure one looks onto the whole layer, not only its outer blocks.
    const auto [first, last] = schematic::shownLayers(p, st.size.y);
    const auto whole = [&, first = first, last = last](int y) { return (y == last && last < st.size.y - 1) || (y == first && first > 0); };
    const bool listed = lf.spread.empty() || lf.exposed.empty(); // all of them are in lf.shell, or there is nothing better
    for (int y = first; y <= last; y++)
      if (whole(y) || !listed)
        for (int x = 0; x < st.size.x; x++)
          for (int z = 0; z < st.size.z; z++)
            if (whole(y) || lf.exposed[st.index(x, y, z)]) add(x, y, z);
    if (listed)
      for (const auto &c : lf.shell)
        if (schematic::layerShown(p, c[1]) && !whole(c[1])) add(c[0], c[1], c[2]);
    fewer();
    // Chunk by chunk: the reader asks once for each whether it is loaded.
    std::sort(cells.begin(), cells.end(), [](const schematic::Vec3i &a, const schematic::Vec3i &b) {
      return std::pair(a.x >> 4, a.z >> 4) < std::pair(b.x >> 4, b.z >> 4);
    });
    return cells;
  }

  /**
   * 3D: the missing blocks near the camera (完整结构: all of them) as one mesh for the GL renderer, rebuilt when the
   * cells change; the renderer reads the camera every frame.
   */
  void updateGhostScene(const Settings &s, const LoadedFile &lf, const game::CameraState &cam, float W, float H) {
    const bool any = s.gl3d && s.ghostStyle == 1 && lf.structure && !mExpected.empty();
    const bool want = any && cam.valid && projectionShown();
    updateFarShell(s, lf, cam, any && s.showAll && !mReadAll && mInSight, want);
    if (!want) {
      if (mGhostsShown) {
        game::ghostgl::setScene(nullptr, {});
        mGhosts.clear();
        mGhostsShown = false;
      }
      return;
    }
    auto view = glView(s, s.ghostAlpha, W, H);
    view.tint = s.ghostBlue ? kBlueTint : 0.0f;
    // The cells were not classified again (nothing read changed): the same scene.
    const auto textures = std::uint64_t(mTextureGen.load());
    if (mGhostsShown && mSceneChecks == mChecksGen && mSceneFar == mFarGen && mSceneTextures == textures) {
      game::ghostgl::setScene(mGhosts.scene(), view);
      return;
    }
    mGhostsShown = true;
    mSceneChecks = mChecksGen;
    mSceneFar = mFarGen;
    mSceneTextures = textures;
    const auto &st = *lf.structure;
    const auto &p = s.placement;
    using schematic::CellStatus;
    const auto open = [](const Check &c) { return c.status == CellStatus::Missing || c.status == CellStatus::Unknown; };
    using render::GhostSections;
    std::vector<GhostSections::Block> blocks;
    const auto ghost = [](int palette) { return std::uint64_t(palette) + GhostSections::kGhost; };
    const auto unfinishedBeside = [&](const Check &c) {
      for (const auto &d : {std::array{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}})
        if (const auto *n = checkAt(c.x + d[0], c.y + d[1], c.z + d[2]);
            n && n->status != CellStatus::Correct && n->status != CellStatus::WrongState)
          return true;
      return false;
    };
    // Whole cubes one cannot see through: shadows in the corners next to them, and the built ones hide the ghosts.
    std::vector<signed char> solidPalette(st.palette.size(), -1);
    auto solid = [&](int i) {
      auto &known = solidPalette[std::size_t(i)];
      if (known < 0)
        known = std::size_t(i) < mExpected.size() && placedShape(s, st, i).full && !placedShape(s, st, i).clear;
      return known == 1;
    };
    std::vector<signed char> partPalette(st.palette.size(), -1); // doors, stairs, slabs…: hide what is behind them as well
    auto hides = [&](int i) {
      auto &known = partPalette[std::size_t(i)];
      if (known < 0) known = std::size_t(i) < mExpected.size() && !solid(i) && hidesInPart(mExpected[std::size_t(i)]);
      return known == 1;
    };
    for (const auto &c : mChecks) {
      if (c.palette < 0 || std::size_t(c.palette) >= st.palette.size()) continue;
      const auto &want = mExpected[std::size_t(c.palette)];
      if (want.isAir() || want.isVoid() || schematic::comesByItself(want.name)) continue;
      const MeshCell cell{c.x, c.y, c.z, c.palette};
      if (c.status == CellStatus::Correct || c.status == CellStatus::WrongState) {
        // Past the cells near the camera only outer blocks are known: walking must not make these others.
        if (solid(c.palette))
          blocks.push_back({cell, c.exposed || mReadAll || unfinishedBeside(c) ? GhostSections::kBuilt : GhostSections::kBuiltInside});
        else if (hides(c.palette) && (c.exposed || unfinishedBeside(c)))
          blocks.push_back({cell, c.real ? realLook(c) : ghost(c.palette), true});
        continue;
      }
      if (!open(c)) continue;
      if (!c.exposed) { // inside: the layer above what is built
        const auto *under = checkAt(c.x, c.y - 1, c.z);
        if (c.status == CellStatus::Unknown || !under || open(*under)) continue;
      }
      blocks.push_back({cell, c.part ? reinterpret_cast<std::uintptr_t>(c.part) : ghost(c.palette)});
    }
    // Past the cells checked, the outer blocks of a structure too big for that.
    for (std::size_t i = 0; i < mFarCells.size(); i++) {
      const auto &c = mFarCells[i];
      if (mFarStates[i] == Far::Other || checkAt(c.x, c.y, c.z)) continue;
      if (mFarStates[i] == Far::Missing) blocks.push_back({c, ghost(c.palette)});
      else if (solid(c.palette)) blocks.push_back({c, GhostSections::kBuilt});
      else if (hides(c.palette)) blocks.push_back({c, ghost(c.palette), true});
    }
    if (mAtlasKey != mExpectedKey + "#" + std::to_string(mTextureGen) || !mAtlas) {
      mAtlasKey = mExpectedKey + "#" + std::to_string(mTextureGen);
      mAtlas = buildAtlas(paletteOf(st), [&](int i) -> const render::Shape & { return placedShape(s, st, i); });
    }
    std::uint64_t about = std::hash<std::string>{}(mAtlasKey);
    for (const int v : {p.origin.x, p.origin.y, p.origin.z, int(p.layerMode), p.layer, p.bottom, p.top})
      about = (about ^ std::uint32_t(v)) * 0x100000001B3ull;
    const auto &scene = mGhosts.update(
        about, p.origin, blocks, mAtlas, [&](int i) -> const render::Shape & { return placedShape(s, st, i); },
        [&](const MeshCell &c, render::Shape &out) {
          const auto *check = checkAt(c.x, c.y, c.z);
          if (check && check->real) {
            out = realShape(*check);
            return true;
          } else if (check && (check->status == CellStatus::Correct || check->status == CellStatus::WrongState)) {
            return joinedShape(s, st, c.x, c.y, c.z, c.palette, out, [&](int x, int y, int z) {
              const auto *n = checkAt(x, y, z);
              return n && (n->status == CellStatus::Missing || n->status == CellStatus::WrongBlock);
            });
          } else if (check && check->part) {
            const auto &have = *check->part;
            if (const auto rest = schematic::restOf(mExpected[std::size_t(c.palette)], have.name, have.states)) {
              out = render::blockShape(*rest); // its states are as placed already
              return true;
            }
          }
          return joinedShape(s, st, c.x, c.y, c.z, c.palette, out);
        },
        [&](int x, int y, int z) {
          const int i = expectedAt(s, st, x, y, z);
          return i >= 0 && solid(i);
        });
    game::ghostgl::setScene(scene, view);
  }

  /**
   * Missing blocks as see-through blocks coloured from their textures: each face toward the camera, split into
   * detail x detail pieces of two triangles. Nearest cells first until `budget` commands, painted far to near.
   */
  template <class CellT>
  void drawGhostBlocks(std::vector<DrawCommand> &out, const Settings &s, const schematic::McStructure &st,
                       const render::Projector &proj, const render::Vec3 &eye, const std::vector<CellT> &cells,
                       std::size_t budget) {
    const bool autoDetail = s.ghostDetail <= 0; // near blocks fine, far ones coarse
    const int fixedDetail = std::clamp(s.ghostDetail, 1, 16);
    const float alpha = std::clamp(s.ghostAlpha, 0.1f, 1.0f);
    auto shapeOf = [&](int palette) -> const render::Shape & { return placedShape(s, st, palette); };
    auto validPalette = [&](int palette) { return palette >= 0 && std::size_t(palette) < st.palette.size(); };
    std::unordered_map<std::uint64_t, int> ghosts; // ghost cells -> palette (their faces hide the ones next to them)
    for (const auto &c : cells)
      if (c.priority != 0 && validPalette(c.palette)) ghosts[game::packPos(c.x, c.y, c.z)] = c.palette;
    std::unordered_map<int, std::vector<std::uint32_t>> colorCache; // (palette * faces + face) * 32 + detail
    auto colorsFor = [&](int palette, game::BlockFace kind, int d) -> const std::vector<std::uint32_t> & {
      const int key = (palette * render::kTexFaces + int(kind)) * 32 + d;
      auto it = colorCache.find(key);
      if (it == colorCache.end()) {
        auto colors = palette >= 0 && std::size_t(palette) < mExpected.size()
                          ? game::blockFaceColors(mExpected[std::size_t(palette)], kind, d)
                          : std::vector<std::uint32_t>{};
        const int dye = palette >= 0 && std::size_t(palette) < mExpected.size() ? render::textureDye(mExpected[std::size_t(palette)]) : -1;
        if (colors.size() != std::size_t(d * d)) { // no texture: the ghost colour, or the bed's / banner's
          colors.assign(std::size_t(d * d), dye >= 0 ? 0xE0000000u | dyeShade(dye, -1, 0, 0) : kGhost);
        } else if (dye >= 0) {
          for (auto &c : colors) c = (c & 0xFF000000u) | dyeShade(dye, int(c >> 16) & 255, int(c >> 8) & 255, int(c & 255));
        } else if (palette >= 0 && std::size_t(palette) < mExpected.size()) {
          if (const auto tint = render::textureTint(mExpected[std::size_t(palette)], render::TexFace(kind)))
            for (auto &c : colors) {
              std::uint32_t out = c & 0xFF000000u;
              for (int shift = 0; shift <= 16; shift += 8)
                out |= (((c >> shift) & 255) * ((*tint >> shift) & 255) / 255) << shift;
              c = out;
            }
        }
        if (s.ghostBlue) // light blue, as the 3D renderer draws them
          for (auto &c : colors) c = (c & 0xFF000000u) | blueTint(c);
        it = colorCache.emplace(key, std::move(colors)).first;
      }
      return it->second;
    };
    render::Shape joined; // fences and panes: arms toward the cells around
    std::vector<std::pair<double, const render::Quad *>> order;
    const auto facingEye = [&eye](const render::Quad &q, double mx, double my, double mz) {
      return (eye.x - mx) * q.n.x + (eye.y - my) * q.n.y + (eye.z - mz) * q.n.z;
    };
    auto emit = [&](const CellT &cell, int d, std::vector<DrawCommand> &tris) {
      tris.clear();
      if (!validPalette(cell.palette)) return;
      const render::Shape *shape = &shapeOf(cell.palette);
      if (joinedShape(s, st, cell.x, cell.y, cell.z, cell.palette, joined)) shape = &joined;
      order.clear();
      for (const auto &q : shape->quads) {
        if (q.onSide) { // pressed against a face of the ghost block next to it: hidden
          const int nx = int(std::lround(q.n.x)), ny = int(std::lround(q.n.y)), nz = int(std::lround(q.n.z));
          if (auto it = ghosts.find(game::packPos(cell.x + nx, cell.y + ny, cell.z + nz));
              it != ghosts.end() && render::hiddenBy(q, shapeOf(it->second)))
            continue;
        }
        const double mx = cell.x + q.o.x + 0.5 * (q.u.x + q.v.x), my = cell.y + q.o.y + 0.5 * (q.u.y + q.v.y),
                     mz = cell.z + q.o.z + 0.5 * (q.u.z + q.v.z);
        if (!q.twoSided && facingEye(q, mx, my, mz) <= 0) continue;
        order.emplace_back((eye.x - mx) * (eye.x - mx) + (eye.y - my) * (eye.y - my) + (eye.z - mz) * (eye.z - mz), &q);
      }
      // Far to near inside the block too (stairs, fences).
      std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
      for (const auto &[dist, qp] : order) {
        const auto &q = *qp;
        const auto &colors = colorsFor(cell.palette, game::BlockFace(int(q.tex)), d);
        // As many pieces as texture pixels at this detail the quad shows (a carpet's edge: one row).
        const int nu = std::max(1, int(std::lround(d * std::abs(q.t1u - q.t0u))));
        const int nv = std::max(1, int(std::lround(d * std::abs(q.t1v - q.t0v))));
        const bool behind = q.alike && facingEye(q, cell.x + q.o.x, cell.y + q.o.y, cell.z + q.o.z) < 0;
        auto texel = [&](int i, int j) {
          const double along = (i + 0.5) / nu;
          float tu = float(q.t0u + (behind ? 1 - along : along) * (q.t1u - q.t0u)), tv = float(q.t0v + (j + 0.5) / nv * (q.t1v - q.t0v));
          render::turnTexture(tu, tv, q.texRot);
          const int tx = std::clamp(int(tu * d), 0, d - 1), ty = std::clamp(int(tv * d), 0, d - 1);
          return colors[std::size_t(ty * d + tx)];
        };
        auto at = [&](double a, double b) {
          return render::Vec3{cell.x + q.o.x + q.u.x * a + q.v.x * b, cell.y + q.o.y + q.u.y * a + q.v.y * b,
                              cell.z + q.o.z + q.u.z * a + q.v.z * b};
        };
        for (int j = 0; j < nv; j++)
          for (int i = 0, run = 1; i < nu; i += run) {
            const std::uint32_t tx = texel(i, j);
            // Pixels of the same colour next to each other in a row become one strip.
            for (run = 1; i + run < nu && texel(i + run, j) == tx; run++) {
            }
            const std::uint32_t a = tx >> 24;
            if (a < 8) continue; // see-through part of the texture (glass, rails)
            const double u0 = double(i) / nu, u1 = double(i + run) / nu, v0 = double(j) / nv, v1 = double(j + 1) / nv;
            const auto poly = proj.polygon({at(u0, v0), at(u1, v0), at(u1, v1), at(u0, v1)});
            if (poly.size() < 3) continue;
            auto channel = [&](int shift) { return std::uint32_t(float((tx >> shift) & 255) * q.shade); };
            const std::uint32_t outA = std::uint32_t(255.0f * alpha * (0.35f + 0.65f * float(a) / 255.0f));
            const std::uint32_t color = outA << 24 | channel(16) << 16 | channel(8) << 8 | channel(0);
            for (std::size_t k = 1; k + 1 < poly.size(); k++) {
              DrawCommand tri;
              tri.type = DrawCommandType::TriangleFilled;
              tri.x = poly[0][0];
              tri.y = poly[0][1];
              tri.w = poly[k][0];
              tri.h = poly[k][1];
              tri.x3 = poly[k + 1][0];
              tri.y3 = poly[k + 1][1];
              tri.color = color;
              tris.push_back(std::move(tri));
            }
          }
      }
    };
    std::vector<const CellT *> ghostCells;
    for (const auto &c : cells)
      if (c.priority != 0 && ghostCells.size() < std::size_t(s.maxBoxes)) ghostCells.push_back(&c);
    constexpr std::size_t kCheapest = 6; // a block at 1x1: three faces of two triangles
    std::vector<std::vector<DrawCommand>> perCell;
    std::size_t used = out.size();
    std::vector<DrawCommand> tris;
    for (std::size_t n = 0; n < ghostCells.size(); n++) {
      const auto &cell = *ghostCells[n];
      if (!autoDetail) {
        emit(cell, fixedDetail, tris);
        if (used + tris.size() > budget) break;
      } else {
        // Room is kept for every farther block at 1x1, so the whole range is drawn; this one gets the finest
        // level its distance allows that still fits.
        const std::size_t keep = (ghostCells.size() - n - 1) * kCheapest;
        for (auto level = render::detailLevel(double(cell.d2)); level < std::size(render::kDetailLevels); level++) {
          emit(cell, render::kDetailLevels[level], tris);
          if (used + tris.size() + keep <= budget) break;
        }
        if (used + tris.size() > budget) break;
      }
      if (tris.empty()) continue;
      used += tris.size();
      perCell.push_back(tris);
    }
    // Far to near, so nearer blocks paint over farther ones.
    for (auto it = perCell.rbegin(); it != perCell.rend(); ++it)
      for (auto &t : *it) out.push_back(std::move(t));
  }

  /** The error list's scan for the server: the structure as placed, made again when any of it changes. */
  void updateErrorScan(const Settings &s, const LoadedFile &lf) {
    const bool own = game::server::inLocalWorld();
    if (!s.errorList || !lf.structure || mElsewhere || (!own && !seesServer())) {
      if (mErrorScan) {
        mErrorScan.reset();
        mErrorScanKey.clear();
        game::server::setErrorScan(nullptr);
        forgetErrorCells();
      }
      return;
    }
    ensureExpected(s, lf);
    if (own) {
      ensureHandles();
      if (mHandles.size() != mExpected.size()) return; // the game's block list is not read yet
    }
    const auto &p = s.placement;
    char buf[200];
    std::snprintf(buf, sizeof(buf), "|%d,%d,%d|%s|%d|%llu", p.origin.x, p.origin.y, p.origin.z, layerKey(p).c_str(),
                  int(s.errorListExtra), static_cast<unsigned long long>(!own ? ~0ull : mHandlesFrom ? mHandlesFrom->serial() : 0));
    int dim;
    {
      std::lock_guard lock(mMutex);
      dim = mDimension;
    }
    const std::string key = mExpectedKey + buf + "|" + std::to_string(dim); // another dimension: checked again
    if (key == mErrorScanKey) return;
    mErrorScanKey = key;
    auto scan = std::make_shared<game::server::ErrorScan>();
    scan->structure = lf.structure;
    scan->placement = p;
    scan->expected = std::make_shared<const std::vector<schematic::BlockSpec>>(mExpected);
    scan->handles = std::make_shared<const std::vector<std::uintptr_t>>(own ? mHandles : std::vector<std::uintptr_t>());
    scan->client = !own;
    scan->listExtra = s.errorListExtra;
    mErrorScan = scan;
    mErrorSel = 0;
    forgetErrorCells();
    game::server::setErrorScan(std::move(scan));
  }

  void forgetErrorCells() {
    mErrorFixed.clear();
    mErrorLiveCells.clear();
    mErrorFixedGen++;
    mErrorWatch.clear();
    mErrorFixedFor = mErrorAdjustFor = mErrorNearFrom = nullptr;
    game::server::watchErrors(nullptr, {});
  }

  static std::uint64_t cellKey(int x, int y, int z) {
    return (std::uint64_t(std::uint32_t(x) & 0x3FFFFFF) << 38) | (std::uint64_t(std::uint32_t(y) & 0xFFF) << 26) |
           std::uint64_t(std::uint32_t(z) & 0x3FFFFFF);
  }

  /** The latest readings of the listed cells, and a report's start: what is fixed, and since when. */
  void takeErrorLive(const std::shared_ptr<const game::server::ErrorReport> &r) {
    if (mErrorFixedFor != r) { // a pass that started after a fix has seen it
      mErrorFixedFor = r;
      if (std::erase_if(mErrorFixed, [&](const auto &kv) { return kv.second <= r->startTick; })) mErrorFixedGen++;
    }
    const auto live = game::server::errorLive();
    if (!live || live->scan != mErrorScan.get() || live->tick == mErrorLiveTick) return;
    mErrorLiveTick = live->tick;
    mErrorLiveCells.clear();
    for (const auto &c : live->cells) {
      const auto k = cellKey(c.x, c.y, c.z);
      if (c.status == schematic::CellStatus::Correct) {
        if (mErrorFixed.emplace(k, live->tick).second) mErrorFixedGen++;
      } else if (c.status != schematic::CellStatus::Unknown) {
        mErrorLiveCells[k] = c;
      }
    }
  }

  /** The error list: totals, the nearest problems, and a marker on the chosen one. */
  float drawErrorList(std::vector<DrawCommand> &out, const Settings &s, const game::CameraState &cam, float top, float W,
                      float H) {
    const float size = 19;
    std::vector<HudLine> lines;
    const auto report = game::server::errorReport();
    if (!game::server::inLocalWorld() && !seesServer()) {
      lines.emplace_back("错误列表：等世界加载好…", kGrey);
    } else if (mElsewhere) {
      lines.emplace_back("错误列表：" + mElsewhereWhy, kGrey);
    } else if (!mErrorScan || !report || report->scan != mErrorScan.get()) {
      lines.emplace_back("错误列表：正在检查…", kGrey);
    } else {
      const auto &r = *report;
      takeErrorLive(report);
      if (mErrorAdjustFor != report || mErrorAdjustGen != mErrorFixedGen) { // the totals without the fixed cells
        mErrorAdjustFor = report;
        mErrorAdjustGen = mErrorFixedGen;
        std::fill(std::begin(mErrorAdjust), std::end(mErrorAdjust), 0);
        if (!mErrorFixed.empty())
          for (const auto &c : r.cells)
            if (mErrorFixed.count(cellKey(c.x, c.y, c.z))) {
              const int i = c.status == schematic::CellStatus::Missing      ? 0
                            : c.status == schematic::CellStatus::WrongBlock ? 1
                            : c.status == schematic::CellStatus::WrongState ? 2
                                                                            : 3;
              mErrorAdjust[i]++;
            }
      }
      const auto less = [](std::size_t a, std::size_t b) { return a > b ? a - b : 0; };
      const std::size_t missing = less(r.missing, mErrorAdjust[0]), wrongBlock = less(r.wrongBlock, mErrorAdjust[1]),
                        wrongState = less(r.wrongState, mErrorAdjust[2]), extra = less(r.extra, mErrorAdjust[3]);
      char buf[200];
      const std::size_t bad = missing + wrongBlock + wrongState;
      if (!r.done)
        std::snprintf(buf, sizeof(buf), "错误列表（检查中 %zu%%）", r.total ? r.scanned * 100 / r.total : 0);
      else
        std::snprintf(buf, sizeof(buf), "错误列表：%s",
                      bad || extra              ? ""
                      : !r.checked && r.unloaded ? "还没有查到"
                      : !r.checked               ? "没有要核对的方块"
                      : r.unloaded               ? "查过的都正确 ✓"
                                                 : "全部正确 ✓");
      lines.emplace_back(buf, bad || (r.done && !r.checked) ? kYellow : kGreen);
      if (bad || extra) {
        std::snprintf(buf, sizeof(buf), "缺 %zu   放错 %zu   状态不对 %zu   多余 %zu", missing, wrongBlock, wrongState,
                      extra);
        lines.emplace_back(buf, kWhite);
      }
      if (r.unloaded) lines.emplace_back("区块没加载、没查：" + std::to_string(r.unloaded) + " 格（走近点）", kGrey);
      const int at[3] = {int(std::floor(cam.position[0])), int(std::floor(cam.position[1])), int(std::floor(cam.position[2]))};
      // The nearest not fixed, again when the report, the fixed cells or the player's block change. The server reads
      // them (and a few more, the next in line) every tick.
      if (mErrorNearFrom != report || mErrorNearGen != mErrorFixedGen || !std::equal(at, at + 3, mErrorNearAt)) {
        mErrorNearFrom = report;
        mErrorNearGen = mErrorFixedGen;
        std::copy(at, at + 3, mErrorNearAt);
        auto d2 = [&](const game::server::ErrorCell &c) {
          const double dx = c.x + 0.5 - cam.position[0], dy = c.y + 0.5 - cam.position[1], dz = c.z + 0.5 - cam.position[2];
          return dx * dx + dy * dy + dz * dz;
        };
        constexpr std::size_t kWatched = 16;
        std::vector<game::server::ErrorCell> near;
        for (const auto &c : r.cells) {
          if (near.size() == kWatched && d2(c) >= d2(near.back())) continue;
          if (!mErrorFixed.empty() && mErrorFixed.count(cellKey(c.x, c.y, c.z))) continue;
          if (near.size() < kWatched)
            near.push_back(c);
          else
            near.back() = c;
          std::sort(near.begin(), near.end(), [&](const auto &a, const auto &b) { return d2(a) < d2(b); });
        }
        const bool same = near.size() == mErrorWatch.size() &&
                          std::equal(near.begin(), near.end(), mErrorWatch.begin(), [](const auto &a, const auto &b) {
                            return a.x == b.x && a.y == b.y && a.z == b.z;
                          });
        if (!same) {
          mErrorWatch = near;
          game::server::watchErrors(mErrorScan.get(), near);
        }
        if (near.size() > 8) near.resize(8);
        mErrorNear = std::move(near);
      }
      for (auto &c : mErrorNear) // as the server read it last
        if (const auto it = mErrorLiveCells.find(cellKey(c.x, c.y, c.z)); it != mErrorLiveCells.end()) {
          c.status = it->second.status;
          c.have = it->second.have;
          c.dry = it->second.dry;
          c.data = it->second.data;
        }
      const int sel = mErrorNear.empty() ? 0 : int(unsigned(mErrorSel.load()) % mErrorNear.size());
      const int room = int((H - 8 - mBelowErrors - top - 14) / (size + 6)) - int(lines.size());
      const std::size_t rows = std::min(mErrorNear.size(), std::size_t(std::clamp(room, 3, 8)));
      for (std::size_t k = 0; k < rows; k++) {
        const std::size_t i = sel < int(rows) ? k : k + std::size_t(sel) + 1 - rows; // the chosen one is among them
        const auto &c = mErrorNear[i];
        const bool known = c.palette >= 0 && std::size_t(c.palette) < mExpected.size();
        const std::string what = c.data && known                                 ? schematic::dataWord(mExpected[std::size_t(c.palette)], *c.data)
                                 : c.dry                                         ? "没灌水"
                                 : c.status == schematic::CellStatus::Missing    ? "缺"
                                 : c.status == schematic::CellStatus::WrongBlock ? "放错"
                                 : c.status == schematic::CellStatus::WrongState ? stepWord(c)
                                                                                 : "多余";
        std::string name;
        if (c.status == schematic::CellStatus::Extra || c.status == schematic::CellStatus::WrongBlock)
          name = schematic::displayName(game::server::blockName(c.have), s.chineseNames);
        if (c.data && known)
          name = schematic::dataChange(mExpected[std::size_t(c.palette)], *c.data, s.chineseNames);
        else if (c.status != schematic::CellStatus::Extra && known)
          name = (name.empty() ? "" : name + " → ") + schematic::displayName(mExpected[std::size_t(c.palette)].name, s.chineseNames);
        const double dx = c.x + 0.5 - cam.position[0], dz = c.z + 0.5 - cam.position[2];
        const double dist = std::sqrt(dx * dx + dz * dz + std::pow(c.y + 0.5 - cam.position[1], 2));
        std::snprintf(buf, sizeof(buf), "  %d, %d, %d  %.0f 格 %s", c.x, c.y, c.z, dist, directionWord(dx, dz).c_str());
        lines.emplace_back((int(i) == sel ? "▶ " : "   ") + what + " " + name + buf, c.status == schematic::CellStatus::Missing      ? kWhite
                                : c.status == schematic::CellStatus::WrongState ? kYellow
                                                                                : kRed);
      }
      if (!mErrorNear.empty() && cam.valid) {
        const auto &c = mErrorNear[std::size_t(sel)];
        drawCellMarker(mWorldMarks, s, cam, W, H, c.x, c.y, c.z, kRed);
      }
    }
    return drawLinesBox(out, lines, W - 12, top, size, true, W);
  }

  /** "东北" for the horizontal way dx, dz points (east +x, south +z). */
  static std::string directionWord(double dx, double dz) {
    if (std::abs(dx) < 0.5 && std::abs(dz) < 0.5) return "这里";
    static const char *kWords[8] = {"东", "东南", "南", "西南", "西", "西北", "北", "东北"};
    const double a = std::atan2(dz, dx); // 0 east, + toward south
    const int i = int(std::lround(a / (3.14159265358979 / 4))) & 7;
    return kWords[i];
  }

  /**
   * A box around the cell with a beam up, or an arrow at the screen edge toward it when it is not in view.
   * Returns where the box's top is on screen, when it is drawn (off screen: an arrow if offScreenArrow, else nothing).
   */
  std::optional<std::array<float, 2>> drawCellMarker(std::vector<DrawCommand> &out, const Settings &s,
                                                     const game::CameraState &cam, float W, float H, int x, int y,
                                                     int z, std::uint32_t color, bool offScreenArrow = true) {
    render::Camera c;
    c.eye = {cam.position[0], cam.position[1], cam.position[2]};
    c.useForward = true;
    const double flip = s.flipForward ? -1.0 : 1.0;
    c.forward = {cam.forward[0] * flip, cam.forward[1] * flip, cam.forward[2] * flip};
    if (cam.fov > 0 && s.fovSource != 1) {
      c.fovYDeg = cam.fov > 3.2f ? cam.fov : float(cam.fov * 180.0 / 3.14159265358979);
      c.fovHorizontal = false;
    } else {
      c.fovYDeg = s.fovY;
      c.fovHorizontal = s.fovHorizontal;
    }
    c.width = W;
    c.height = H;
    render::Projector proj(c);
    const double fl = std::sqrt(c.forward.x * c.forward.x + c.forward.y * c.forward.y + c.forward.z * c.forward.z);
    const render::Vec3 fwd{c.forward.x / fl, c.forward.y / fl, c.forward.z / fl};
    const render::Vec3 at{x + 0.5, y + 0.5, z + 0.5};
    const render::Vec3 d{at.x - c.eye.x, at.y - c.eye.y, at.z - c.eye.z};
    const double depth = d.x * fwd.x + d.y * fwd.y + d.z * fwd.z;
    render::Vec3 q = at;
    if (depth < 0.1) {
      const double k = 0.1 - 2 * depth;
      q = {at.x + fwd.x * k, at.y + fwd.y * k, at.z + fwd.z * k};
    }
    const auto pt = proj.point(q);
    if (!pt) return std::nullopt;
    const float sx = (*pt)[0], sy = (*pt)[1];
    if (depth < 0.1 || sx < 0 || sx > W || sy < 0 || sy > H) {
      if (!offScreenArrow) return std::nullopt;
      const float cx = W / 2, cy = H / 2, m = 48;
      float dx = sx - cx, dy = sy - cy;
      if (std::abs(dx) < 1e-3f && std::abs(dy) < 1e-3f) dy = 1;
      const float t = std::min((cx - m) / std::max(std::abs(dx), 1e-3f), (cy - m) / std::max(std::abs(dy), 1e-3f));
      const float ex = cx + dx * t, ey = cy + dy * t;
      const float len = std::hypot(dx, dy), ux = dx / len, uy = dy / len;
      const float tipX = ex + ux * 16, tipY = ey + uy * 16;
      line(out, {ex - uy * 10, ey + ux * 10, tipX, tipY}, color, 4);
      line(out, {ex + uy * 10, ey - ux * 10, tipX, tipY}, color, 4);
      return std::nullopt;
    }
    const double e = 0.02;
    const double x0 = x - e, y0 = y - e, z0 = z - e, x1 = x + 1 + e, y1 = y + 1 + e, z1 = z + 1 + e;
    const render::Vec3 corners[8] = {{x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1},
                                     {x0, y1, z0}, {x1, y1, z0}, {x1, y1, z1}, {x0, y1, z1}};
    static constexpr int kEdges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6},
                                          {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto &ed : kEdges)
      if (auto l = proj.segment(corners[ed[0]], corners[ed[1]])) line(out, *l, color, 3);
    if (auto l = proj.segment({at.x, y + 1.0, at.z}, {at.x, y + 4.0, at.z})) line(out, *l, color, 2);
    if (const auto top = proj.point({at.x, y + 1.0, at.z})) return std::array<float, 2>{(*top)[0], (*top)[1]};
    return std::nullopt;
  }

  // ---- 保存选区, 漏斗计数器 (worker thread) ----

  /** What the server saw where the crosshair points: a corner of the box, or a hopper to count. */
  void onLook(const Settings &s, const game::server::LookResult &r) {
    const std::string where = std::to_string(r.x) + ", " + std::to_string(r.y) + ", " + std::to_string(r.z);
    const std::string name = r.block.empty() ? std::string("方块") : schematic::displayName(r.block, s.chineseNames);
    if (r.id == kLookCorner1 || r.id == kLookCorner2) {
      if (!r.hit) {
        notice("准星没对着方块（64 格以内）");
        return;
      }
      {
        std::lock_guard lock(mMutex);
        setCorner(r.id == kLookCorner1 ? 1 : 2, r.x, r.y, r.z);
      }
      mMenuDirty = true;
      notice(std::string("选区角 ") + (r.id == kLookCorner1 ? "1" : "2") + "：" + where + "（" + name + "）");
    } else if (r.id == kLookHopper) {
      if (!r.hit || r.block != "minecraft:hopper") {
        notice(r.hit ? "准星对着的是" + name + "，不是漏斗" : "准星没对着方块（6 格以内）");
        return;
      }
      bool on = false;
      if (!game::server::toggleHopper(r.x, r.y, r.z, on)) {
        notice(game::server::canCountHoppers() ? "最多 4 个计数器：先取消一个" : "这个游戏版本用不了漏斗计数器");
        return;
      }
      if (on) {
        std::lock_guard lock(mMutex);
        if (!mSettings.hopperCounter) {
          mSettings.hopperCounter = true;
          saveSettings(settingsFile(), mSettings);
          mMenuDirty = true;
        }
      }
      notice(on ? "漏斗 " + where + " 开始计数：进去的物品会被数完删掉" : "漏斗 " + where + " 不再计数");
    }
  }

  /** A file name from what the player typed, without its ending: no folders, no characters file systems refuse. */
  static std::string safeFileName(std::string name) {
    for (const std::string_view end : {".mcstructure", ".sgpk"})
      if (name.size() > end.size() && name.ends_with(end)) name.resize(name.size() - end.size());
    if (constexpr std::size_t kLongest = 180; name.size() > kLongest) { // file systems take 255 bytes, the rest is added
      std::size_t to = kLongest;
      while (to > 0 && (static_cast<unsigned char>(name[to]) & 0xC0) == 0x80) to--; // not into a character
      name.resize(to);
    }
    std::string out;
    for (const char ch : name) {
      const auto c = static_cast<unsigned char>(ch);
      if (c < 0x20 || std::strchr("/\\:*?\"<>|", ch)) out += '_';
      else out += ch;
    }
    while (!out.empty() && (out.front() == ' ' || out.front() == '.')) out.erase(out.begin());
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    return out.empty() ? std::string("选区") : out;
  }

  void moveToSaved(const LoadedFile &lf) {
    if (!lf.structure) {
      notice("还没有投影：先在「投影」页选一个结构文件");
      return;
    }
    const auto &o = lf.structure->worldOrigin;
    if (!o) {
      notice("这个文件没记存的时候的位置（TechKi 存的 .sgpk 和 .mcstructure 才有）");
      return;
    }
    {
      std::lock_guard lock(mMutex);
      changeHere(true);
      auto &p = mSettings.placement;
      p.origin = {(*o)[0], (*o)[1], (*o)[2]};
      p.transform = {};
      saveSettings(settingsFile(), mSettings);
    }
    mMenuDirty = true; // the X/Y/Z fields in the menu
    notice("投影移到了存的时候的位置：" + std::to_string((*o)[0]) + ", " + std::to_string((*o)[1]) + ", " +
           std::to_string((*o)[2]));
  }

  void cornerToPlayer(int corner) {
    const auto cam = game::latestCamera();
    if (!cam.valid) {
      notice("还没拿到你的位置");
      return;
    }
    const auto f = feetBlock(cam);
    {
      std::lock_guard lock(mMutex);
      setCorner(corner, f.x, f.y + 1, f.z); // the feet's block
    }
    mMenuDirty = true;
    notice("角 " + std::to_string(corner) + " 设为 " + std::to_string(f.x) + ", " + std::to_string(f.y + 1) + ", " +
           std::to_string(f.z));
  }

  void selectProjection(Settings &s, const LoadedFile &lf) {
    if (!lf.structure) {
      notice("还没有投影：先在「投影」页选一个结构文件");
      return;
    }
    const auto fp = schematic::footprint(lf.structure->size, s.placement.transform.rot);
    const auto &o = s.placement.origin;
    s.selX1 = o.x, s.selY1 = o.y, s.selZ1 = o.z;
    s.selX2 = o.x + fp.x - 1, s.selY2 = o.y + fp.y - 1, s.selZ2 = o.z + fp.z - 1;
    s.selShow = true;
    {
      std::lock_guard lock(mMutex);
      mSettings.selX1 = s.selX1, mSettings.selY1 = s.selY1, mSettings.selZ1 = s.selZ1;
      mSettings.selX2 = s.selX2, mSettings.selY2 = s.selY2, mSettings.selZ2 = s.selZ2;
      mSettings.selWorld = s.placement.world, mSettings.selDimension = s.placement.dimension;
      mSettings.selShow = true;
      mSelectionHere = selectionHere();
      saveSettings(settingsFile(), mSettings);
    }
    mMenuDirty = true;
    notice("选区设成了投影的范围：" + std::to_string(fp.x) + "×" + std::to_string(fp.y) + "×" + std::to_string(fp.z));
  }

  void startSaveSelection(const Settings &s) {
    if (mSaving) { // pressed again: stop
      game::server::stopSave();
      endSaving();
      mServerWantedUntil = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now().time_since_epoch())
                               .count() +
                           2000; // the server lets go of what it read
      notice("保存选区：停了，没保存");
      return;
    }
    mSaveTheirs = !game::server::inLocalWorld();
    if (mSaveTheirs && !seesServer()) {
      notice("保存选区：进了世界才能用");
      return;
    }
    if (!game::server::canSave()) {
      notice("保存选区：这个游戏版本的存档函数没对上，用不了");
      return;
    }
    if (!mSelectionHere) {
      notice("保存选区：两个角是在别的世界或维度里设的，先在这里重新设（坐标不变的话，把「显示选区」关掉再打开）");
      return;
    }
    mSaveFileName = safeFileName(s.saveName);
    mSaveWritten = 0;
    mSaveBlockEntities = 0;
    mSaveBytes = 0;
    mSgpk.reset();
    if (s.saveFormat == 0) { // one .sgpk: a new name, the box it holds, a scratch file for its packs (hidden)
      namespace fs = std::filesystem;
      std::error_code ec;
      const fs::path dir = schematicsDir();
      fs::create_directories(dir, ec);
      for (int i = 1; i <= 999; i++) {
        mSgpkPath = dir / ((i == 1 ? mSaveFileName : mSaveFileName + "-" + std::to_string(i)) + ".sgpk");
        if (!fs::exists(mSgpkPath, ec)) break;
      }
      const int x1 = std::min(s.selX1, s.selX2), y1 = std::min(s.selY1, s.selY2), z1 = std::min(s.selZ1, s.selZ2);
      const schematic::Size size{std::max(s.selX1, s.selX2) - x1 + 1, std::max(s.selY1, s.selY2) - y1 + 1,
                                 std::max(s.selZ1, s.selZ2) - z1 + 1};
      mSgpk = std::make_unique<schematic::SgpkWriter>(dir / ("." + mSgpkPath.filename().string() + ".packs"),
                                                      mSaveFileName, std::array{x1, y1, z1}, size);
      if (!mSgpk->error().empty()) {
        notice("保存选区失败：" + mSgpk->error());
        mSgpk.reset();
        return;
      }
      mSaveLastSize = std::to_string(size.x) + "×" + std::to_string(size.y) + "×" + std::to_string(size.z);
    }
    mSaveGen = game::server::startSave({s.selX1, s.selY1, s.selZ1, s.selX2, s.selY2, s.selZ2}, mSaveTheirs);
    mSaving = true;
    mSaveWorld = mWorldId;
    mSaveSeen = std::chrono::steady_clock::now();
    mSaveNoteAt = mSaveSeen + std::chrono::seconds(1);
    notice("开始保存选区…");
  }

  /** The save is over (done, stopped or failed): what it kept goes. */
  void endSaving() {
    mSaving = false;
    mSavePieceBox.reset();
    mSgpk.reset(); // and its scratch file
  }

  void pollSave() {
    const auto st = game::server::saveStatus();
    const auto now = std::chrono::steady_clock::now();
    if (st.gen == mSaveGen) mSavePieceBox = st.active && st.pieces > 1 ? std::optional(st.pieceBox) : std::nullopt;
    while (auto piece = game::server::takeSaved()) // pieces are written as they come: one in memory at a time
      if (!writeSavedPiece(*piece)) {
        game::server::stopSave();
        endSaving();
        return;
      }
    if (st.gen == mSaveGen && st.active) {
      // The game paused or in the background is no reason to stop: the world is still open.
      if (mSaveTheirs ? seesServer() : game::server::inLocalWorld()) mSaveSeen = now;
      if (mWorldId != mSaveWorld || (mSaveWorld.empty() && now - mSaveSeen > std::chrono::seconds(30))) {
        game::server::stopSave();
        endSaving();
        notice("保存选区：离开了世界，没保存完");
      } else if (now >= mSaveNoteAt) {
        mSaveNoteAt = now + std::chrono::seconds(1);
        std::string note = "正在保存选区 " + std::to_string(st.total ? st.cells * 100 / st.total : 0) + "%";
        if (st.pieces > 1)
          note += "（第 " + std::to_string(st.piece + 1) + " / " + std::to_string(st.pieces) + " 块，青色框）";
        else
          note += "（" + std::to_string(st.cells) + " / " + std::to_string(st.total) + " 格）";
        if (st.waitingChunks)
          note += "，还有 " + std::to_string(st.waitingChunks) + " 个区块没加载：飞过去就接着存";
        notice(note + "。再按一次「保存」停止");
      }
      return;
    }
    endSaving();
    if (st.gen != mSaveGen) return;
    if (!st.error.empty()) {
      notice("保存选区失败：" + st.error + (mSaveWritten ? "（已经写好的 " + std::to_string(mSaveWritten) + " 个文件留着）" : ""));
      if (mSaveWritten) {
        scanFiles();
        mMenuDirty = true;
      }
      return;
    }
    scanFiles();
    mMenuDirty = true;
    const std::string without = mSaveTheirs ? "。服务器不告诉箱子里有什么，里面的东西没存" : "";
    if (mSaveWritten > 1)
      notice("已保存到文件夹「" + mSaveFolder.filename().string() + "」：" + std::to_string(mSaveWritten) +
             " 个文件，共 " + std::to_string(st.total) + " 格、" + std::to_string(mSaveBlockEntities) +
             " 个方块实体。每个文件记着自己的位置：选它，按「投影」页的「移到存的时候的位置」，几块就拼在原处" + without);
    else if (mSaveWritten == 1 && mSaveBytes) { // .sgpk
      char mb[32];
      std::snprintf(mb, sizeof mb, "%.1f MB", double(mSaveBytes) / 1048576.0);
      notice("已保存 " + mSaveLastName + "：" + mSaveLastSize + "，文件 " + mb + "，" + std::to_string(mSavePalette) +
             " 种方块，" + std::to_string(mSaveBlockEntities) + " 个方块实体。" +
             (st.total > std::size_t(schematic::McStructure::kMaxVolume)
                  ? "超过 6400 万格，投影读不了这么大（StructGenPack 的工具能用）"
                  : "在菜单「投影」页里选它，「移到存的时候的位置」放回原处") + without);
    } else if (mSaveWritten == 1)
      notice("已保存 " + mSaveLastName + "：" + mSaveLastSize + "，" + std::to_string(mSavePalette) + " 种方块，" +
             std::to_string(mSaveBlockEntities) + " 个方块实体。在菜单「投影」页里选它" + without);
  }

  /** Writes a saved piece: alone into the structure folder, or one of several into a folder of the save's name. */
  bool writeSavedPiece(const game::server::SavedPiece &piece) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto &made = *piece.structure;
    if (mSgpk) { // into the .sgpk; written out with the last piece
      if (!mSgpk->add(made)) {
        notice("保存选区失败：" + mSgpk->error());
        return false;
      }
      mSaveBlockEntities += made.blockEntities.size();
      if (piece.piece + 1 < piece.pieces) return true;
      const fs::path tmp = mSgpkPath.parent_path() / ("." + mSgpkPath.filename().string() + ".tmp");
      const bool ok = mSgpk->finish(tmp);
      if (ok) fs::rename(tmp, mSgpkPath, ec);
      if (!ok || ec) {
        std::error_code e2;
        fs::remove(tmp, e2);
        notice("保存选区失败：" + (ok ? "写不了文件 " + mSgpkPath.string() : mSgpk->error()));
        return false;
      }
      mSaveWritten = 1;
      mSaveBytes = mSgpk->fileSize();
      mSavePalette = mSgpk->paletteSize();
      mSaveLastName = mSgpkPath.filename().string();
      mSgpk.reset();
      return true;
    }
    fs::path dir = schematicsDir(), path;
    if (piece.pieces > 1) {
      if (mSaveWritten == 0) { // the folder: a new one
        for (int i = 1; i <= 999; i++) {
          mSaveFolder = dir / (i == 1 ? mSaveFileName : mSaveFileName + "-" + std::to_string(i));
          if (!fs::exists(mSaveFolder, ec)) break;
        }
      }
      dir = mSaveFolder;
      path = dir / (mSaveFileName + "_" + std::to_string(piece.piece + 1) + ".mcstructure");
    } else {
      for (int i = 1; i <= 999; i++) {
        path = dir / ((i == 1 ? mSaveFileName : mSaveFileName + "-" + std::to_string(i)) + ".mcstructure");
        if (!fs::exists(path, ec)) break;
      }
    }
    fs::create_directories(dir, ec);
    fs::path tmp = path;
    tmp += ".tmp";
    bool ok;
    {
      std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
      ok = f && schematic::writeMcStructure(made, f);
      f.close();
      ok = ok && !f.fail();
    }
    if (ok) fs::rename(tmp, path, ec);
    if (!ok || ec) {
      fs::remove(tmp, ec);
      notice("保存选区失败：写不了文件 " + path.string() + "（存储满了？）");
      return false;
    }
    mSaveWritten++;
    mSaveBlockEntities += made.blockEntities.size();
    mSavePalette = made.palette.size();
    mSaveLastName = path.filename().string();
    const auto &sz = made.size;
    mSaveLastSize = std::to_string(sz.x) + "×" + std::to_string(sz.y) + "×" + std::to_string(sz.z);
    return true;
  }

  /** The hopper counters, at the right side from top. */
  float drawHoppers(std::vector<DrawCommand> &out, const Settings &s, const game::CameraState &cam, float top, float W,
                    float H) {
    std::vector<HudLine> lines;
    const bool local = game::server::inLocalWorld();
    const auto list = local ? game::server::hopperCounts() : std::vector<game::server::HopperCount>{};
    if (!local) lines.emplace_back("漏斗计数器：只在单人或本机开的世界", kGrey);
    else if (!game::server::canCountHoppers()) lines.emplace_back("漏斗计数器：这个游戏版本用不了", kGrey);
    else if (list.empty()) lines.emplace_back("漏斗计数器：准星对着漏斗，按菜单里的「设为计数器」", kGrey);
    char buf[240];
    auto rate = [](std::uint64_t n, std::uint64_t ticks) {
      char b[32];
      if (ticks < 20) return std::string("—");
      std::snprintf(b, sizeof(b), "%.0f", double(n) * 72000.0 / double(ticks));
      return std::string(b);
    };
    for (std::size_t i = 0; i < list.size(); i++) {
      const auto &h = list[i];
      const std::uint64_t sec = h.ticks / 20;
      std::snprintf(buf, sizeof(buf), "漏斗 %zu  %d, %d, %d   %" PRIu64 ":%02d:%02d   共 %" PRIu64 "   每小时 %s", i + 1,
                    h.x, h.y, h.z, sec / 3600, int(sec / 60 % 60), int(sec % 60), h.total, rate(h.total, h.ticks).c_str());
      lines.emplace_back(buf, h.found ? kYellow : kGrey);
      if (!h.found) lines.emplace_back("   这里没有漏斗，或者区块没加载（不在这个维度？）", kGrey);
      for (std::size_t k = 0; k < h.items.size() && k < 4; k++) {
        const auto &[item, n] = h.items[k];
        std::snprintf(buf, sizeof(buf), "   %s ×%" PRIu64 "（每小时 %s）",
                      schematic::displayName(item, s.chineseNames).c_str(), n, rate(n, h.ticks).c_str());
        lines.emplace_back(buf, kWhite);
      }
      if (h.items.size() > 4) lines.emplace_back("   还有 " + std::to_string(h.items.size() - 4) + " 种", kGrey);
      // In the world: a box around the hopper with its number, when it is on screen.
      if (h.found && cam.valid)
        if (const auto at = drawCellMarker(mWorldMarks, s, cam, W, H, h.x, h.y, h.z, kYellow, false)) {
          const std::string label = "漏斗 " + std::to_string(i + 1);
          text(mWorldMarks, (*at)[0] - textWidth(label, 18) / 2, (*at)[1] - 22, label, kYellow, 18);
        }
    }
    return drawLinesBox(out, lines, W - 12, top, 19, true, W);
  }

  /** 村庄按离镜头的距离排（近的在前），最多 n 个。 */
  static std::vector<const game::server::VillageData *> nearVillages(const game::server::VillageScan &scan,
                                                                     const game::CameraState &cam, std::size_t n) {
    std::vector<std::pair<double, const game::server::VillageData *>> v;
    for (const auto &d : scan.villages) {
      const auto c = game::village::centerOf(d.bounds);
      const double dx = c[0] + 0.5 - cam.position[0], dz = c[2] + 0.5 - cam.position[2];
      v.emplace_back(dx * dx + dz * dz, &d);
    }
    std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    std::vector<const game::server::VillageData *> out;
    for (std::size_t i = 0; i < v.size() && i < n; i++) out.push_back(v[i].second);
    return out;
  }

  /** 村庄：右边的文字（最近的 3 个）。 */
  float drawVillagePanel(std::vector<DrawCommand> &out, const Settings &s, const game::CameraState &cam, float top,
                         float W, float H) {
    std::vector<HudLine> lines;
    const auto scan = game::server::villageScan();
    if (!game::server::inLocalWorld()) lines.emplace_back("村庄：只在单人或本机开的世界", kGrey);
    else if (!scan) lines.emplace_back("村庄：读取中…", kGrey);
    else if (!scan->error.empty()) lines.emplace_back("村庄：" + scan->error, kGrey);
    else if (scan->villages.empty()) lines.emplace_back("村庄：这个维度没有村庄（已加载的区块里）", kGrey);
    if (scan && scan->error.empty() && cam.valid) {
      const float each = (s.villageGolem ? 5 : 3) * 25.0f; // as many as there is room for, three at most
      const auto list = nearVillages(*scan, cam, std::size_t(std::clamp(int((H - 8 - top - 14 - 25) / each), 1, 3)));
      char buf[200];
      std::snprintf(buf, sizeof(buf), "村庄 %zu 个%s%s", scan->villages.size(),
                    list.size() < scan->villages.size() ? ("（列出最近 " + std::to_string(list.size()) + " 个）").c_str() : "",
                    scan->confirmed ? "" : "（这个游戏版本没适配过，可能不准）");
      if (!list.empty()) lines.emplace_back(buf, kGreen);
      if (scan->skipped > 0) lines.emplace_back("另有 " + std::to_string(scan->skipped) + " 个村庄数据不对，没显示", kGrey);
      for (std::size_t i = 0; i < list.size(); i++) {
        const auto &d = *list[i];
        const auto c = game::village::centerOf(d.bounds);
        int unclaimed[3]{}, total[3]{};
        for (const auto &p : d.pois)
          if (p.type >= 0 && p.type < 3) {
            total[p.type]++;
            if (!p.claimed) unclaimed[p.type]++;
          }
        std::snprintf(buf, sizeof(buf), "%zu. 中心 %d, %d, %d", i + 1, c[0], c[1], c[2]);
        lines.emplace_back(buf, kWhite);
        std::snprintf(buf, sizeof(buf), "   村民 %zu  铁傀儡 %d  猫 %d%s", d.villagers.size(), d.golems, d.cats,
                      d.raiders ? ("  袭击者 " + std::to_string(d.raiders)).c_str() : "");
        lines.emplace_back(buf, kWhite);
        std::snprintf(buf, sizeof(buf), "   床 %d（空 %d）  钟 %d  工作方块 %d（空 %d）", total[0], unclaimed[0], total[1],
                      total[2], unclaimed[2]);
        lines.emplace_back(buf, kWhite);
        if (s.villageGolem) {
          const auto needs = game::village::golemNeeds(d);
          lines.emplace_back("   " + needs.counts, needs.ok ? kGreen : kYellow);
          lines.emplace_back("   " + needs.verdict, needs.ok ? kGreen : kYellow);
        }
      }
    }
    return drawLinesBox(out, lines, W - 12, top, 19, true, W);
  }

  /** For a while after the boxes are switched on: how many there are to see, or why none is drawn. */
  void tellBoxes(const Settings &s) {
    const auto now = steadyMs(), until = mBoxTallyUntil.load();
    if (!until) return;
    if (now > until) {
      mBoxTallyUntil = 0;
      return;
    }
    if (until - now > kBoxTallyMs - 1500 || now < mBoxTallyNext) return; // nothing is read yet
    mBoxTallyNext = now + 1000;
    auto why = game::entities::problem(true);
    if (why.empty()) {
      const auto t = game::entities::tally();
      why = "实体碰撞箱：" + std::to_string(s.entityBoxRange) + " 格以内" +
            (!t.seen && !t.hidden ? "没有别的玩家、生物、掉落物"
                                  : "画了 " + std::to_string(t.seen) + " 个" +
                                        (t.hidden ? "，还有 " + std::to_string(t.hidden) + " 个被方块整个挡住、没画" : ""));
    }
    notice(why, 4);
  }

  /** 实体碰撞箱：3D 绘制用不了时画在界面上（平时每帧用显卡画，跟得上视角：ghostgl::setBoxes）。 */
  void drawEntityBoxes(std::vector<DrawCommand> &out, const game::CameraState &cam, const render::Projector &proj, float lw) {
    for (const auto &l : game::entities::lines(game::entities::now(), {cam.position[0], cam.position[1], cam.position[2]})) {
      if (out.size() + 400 > kMaxCommands) break; // 近的先画；给面板留地方
      if (const auto on = proj.segment({l.a[0], l.a[1], l.a[2]}, {l.b[0], l.b[1], l.b[2]})) line(out, *on, kWhite, lw);
    }
  }

  /** 村庄：世界里的范围、中心、铁傀儡生成区、村民到 POI 的连线。 */
  void drawVillagesWorld(std::vector<DrawCommand> &out, const Settings &s, const game::CameraState &cam,
                         const render::Projector &proj, float lw, float W, float H) {
    const auto scan = game::server::villageScan();
    if (!scan || !scan->error.empty()) return;
    constexpr std::uint32_t kPoiColor[3] = {kRed, kYellow, kCyan};
    constexpr std::uint32_t kVillage = 0xFF60FF80u, kUnclaimed = 0xC0B0B0B0u;
    auto box = [&](const render::Vec3 &a, const render::Vec3 &b, std::uint32_t color, float width) {
      for (const auto &e : render::boxEdges(a, b))
        if (auto l = proj.segment(e[0], e[1])) line(out, *l, color, width);
    };
    for (const auto *dp : nearVillages(*scan, cam, 6)) {
      const auto &d = *dp;
      box({d.bounds[0], d.bounds[1], d.bounds[2]}, {d.bounds[3], d.bounds[4], d.bounds[5]}, kVillage, lw);
      const auto c = game::village::centerOf(d.bounds);
      box({c[0] + 0.3, c[1] + 0.3, c[2] + 0.3}, {c[0] + 0.7, c[1] + 0.7, c[2] + 0.7}, kVillage, lw + 2);
      if (auto pt = proj.point({c[0] + 0.5, c[1] + 1.2, c[2] + 0.5}))
        if ((*pt)[0] > 0 && (*pt)[0] < W && (*pt)[1] > 0 && (*pt)[1] < H)
          text(out, (*pt)[0] - textWidth("村庄中心", 18) / 2, (*pt)[1], "村庄中心", kVillage, 18);
      if (s.villageGolem) {
        const auto z = game::village::golemZone(c);
        box({double(z.x0), double(z.y0), double(z.z0)}, {z.x1 + 1.0, z.y1 + 1.0, z.z1 + 1.0}, kYellow, lw + 1);
        if (auto pt = proj.point({c[0] + 0.5, z.y1 + 1.3, c[2] + 0.5}))
          if ((*pt)[0] > 0 && (*pt)[0] < W && (*pt)[1] > 0 && (*pt)[1] < H)
            text(out, (*pt)[0] - textWidth("铁傀儡生成区", 18) / 2, (*pt)[1], "铁傀儡生成区", kYellow, 18);
      }
      if (!s.villageLinks) continue;
      for (const auto &p : d.pois) {
        const double e = p.claimed ? 0.04 : 0.12;
        box({p.x + e, p.y + e, p.z + e}, {p.x + 1 - e, p.y + 1 - e, p.z + 1 - e},
            p.claimed && p.type >= 0 && p.type < 3 ? kPoiColor[p.type] : kUnclaimed, p.claimed ? lw + 1 : lw);
      }
      for (const auto &v : d.villagers) {
        if (!v.hasPos) continue;
        const render::Vec3 from{v.x + 0.5, v.y + 1.0, v.z + 0.5};
        bool any = false;
        for (int t = 0; t < 3; t++) {
          const int i = v.poi[std::size_t(t)];
          if (i < 0 || std::size_t(i) >= d.pois.size()) continue;
          const auto &p = d.pois[std::size_t(i)];
          any = true;
          if (auto l = proj.segment(from, {p.x + 0.5, p.y + 0.5, p.z + 0.5})) line(out, *l, kPoiColor[t], lw);
        }
        // 村民自己：小框（白的；什么都没认领是灰的）
        box({v.x + 0.35, v.y + 0.0, v.z + 0.35}, {v.x + 0.65, v.y + 1.8, v.z + 0.65}, any ? kWhite : kGrey, lw);
      }
    }
  }

  /** The palette index of the projection's block the crosshair points at (in 48 blocks), -1 none. */
  int aimedPalette(const Settings &s, const LoadedFile &lf, const game::CameraState &cam) {
    if (!lf.structure || !cam.valid) return -1;
    const auto &st = *lf.structure;
    const auto &p = s.placement;
    const auto fp = schematic::footprint(st.size, p.transform.rot);
    const auto &o = p.origin;
    const auto snap = game::blockSnapshot(), nearSnap = game::nearSnapshot();
    const double flip = s.flipForward ? -1.0 : 1.0;
    const auto cells = render::rayCells({cam.position[0], cam.position[1], cam.position[2]},
                                        {cam.forward[0] * flip, cam.forward[1] * flip, cam.forward[2] * flip}, 48.0);
    for (std::size_t i = 1; i < cells.size(); i++) {
      const auto &c = cells[i];
      const auto *info = game::seenIn({nearSnap.get(), snap.get()}, game::packPos(c.x, c.y, c.z));
      const bool inside = c.x >= o.x && c.y >= o.y && c.z >= o.z && c.x < o.x + fp.x && c.y < o.y + fp.y &&
                          c.z < o.z + fp.z && schematic::layerShown(p, c.y - o.y);
      if (inside)
        if (auto local = schematic::toLocal(c.x - o.x, c.y - o.y, c.z - o.z, st.size, p.transform)) {
          const auto idx = st.at(local->x, local->y, local->z);
          if (idx >= 0 && std::size_t(idx) < st.palette.size() && !st.palette[std::size_t(idx)].isAir() &&
              !st.palette[std::size_t(idx)].isVoid())
            return int(idx);
        }
      if (info && !schematic::isReplaceable(info->name, &info->states)) return -1; // a block of the world in the way
    }
    return -1;
  }

  /** The replace buttons: 1 the aimed block's kind with the held block, 2 undo the last one, 3 undo all. */
  void replaceBlocks(const Settings &s, const LoadedFile &lf, int ask) {
    std::string from, to;
    if (ask == 1) {
      const int idx = aimedPalette(s, lf, game::latestCamera());
      if (idx < 0) return notice("替换：准星要对着投影里的一个方块");
      const auto pal = game::server::palette();
      if (!pal || !game::server::inLocalWorld())
        return notice("替换：要在单人或本机开的世界里（读手上拿的方块），方块表读好后再试");
      const auto held = game::server::heldItem();
      from = lf.structure->palette[std::size_t(idx)].name;
      to = schematic::blockForItem(held, from, pal->allNames());
      if (to.empty())
        return notice(held.empty() ? "替换：手上要拿着要换成的方块"
                                   : "替换：手上的 " + schematic::displayName(held, s.chineseNames) + " 不是方块");
    }
    std::string text;
    {
      std::lock_guard lock(mMutex);
      auto &list = mSettings.replaced[lf.name]; // each file has its own
      if (ask != 1 && list.empty()) {
        text = "没有替换";
      } else if (ask == 2) {
        const auto [a, b] = list.back();
        list.pop_back();
        text = "撤销替换：" + schematic::displayName(b, s.chineseNames) + " 换回 " + schematic::displayName(a, s.chineseNames);
      } else if (ask == 3) {
        list.clear();
        text = "已撤销所有替换";
      } else {
        std::erase_if(list, [&](const auto &r) { return r.first == from; });
        if (to != from) list.emplace_back(from, to);
      }
      if (list.empty()) mSettings.replaced.erase(lf.name);
      saveSettings(settingsFile(), mSettings);
      mMenuDirty = true;
    }
    if (ask == 1) {
      std::size_t cells = 0;
      const auto &st = *lf.structure;
      std::vector<bool> same(st.palette.size());
      for (std::size_t i = 0; i < st.palette.size(); i++) same[i] = st.palette[i].name == from;
      for (int x = 0; x < st.size.x; x++)
        for (int y = 0; y < st.size.y; y++)
          for (int z = 0; z < st.size.z; z++)
            if (const auto i = st.at(x, y, z); i >= 0 && std::size_t(i) < same.size() && same[std::size_t(i)]) cells++;
      text = to == from ? "已换回 " + schematic::displayName(from, s.chineseNames)
                        : "已把投影里 " + std::to_string(cells) + " 个 " + schematic::displayName(from, s.chineseNames) +
                              " 换成 " + schematic::displayName(to, s.chineseNames) + "（「撤销上一次替换」可以换回）";
    }
    notice(text);
  }

  /** The structure's palette as shown and built: with the replaced blocks (once ensureExpected ran for it). */
  const std::vector<schematic::BlockSpec> &paletteOf(const schematic::McStructure &st) const {
    return mPaletteFor == &st && mPalette.size() == st.palette.size() ? mPalette : st.palette;
  }

  /** The replacements in a structure file ("" none), for the keys; with whether the game's block list is there. */
  static std::string replaceKey(const Settings::Replaced &list, const schematic::PaletteIndex *pal) {
    if (list.empty()) return {};
    std::string k = "|";
    for (const auto &[from, to] : list) k += from + ">" + to + ";";
    return k + (pal ? "+" : "-");
  }

  static std::string replaceSummary(const Settings &s) {
    const auto &list = s.replacedIn(s.placement.file);
    if (list.empty()) return "现在没有替换";
    std::string out = "现在：";
    for (const auto &[from, to] : list) {
      if (out.size() > 400) {
        out += "……";
        break;
      }
      out += schematic::displayName(from, s.chineseNames) + " → " + schematic::displayName(to, s.chineseNames) + "；";
    }
    return out;
  }

  /**
   * The palette with the replacements: the new block with the old one's states where it has them (the game's
   * closest state once its block list is read, so a plank turned into a log gets an axis). `any`: one was replaced.
   */
  static std::vector<schematic::BlockSpec> replacedPalette(const Settings::Replaced &list,
                                                           const std::vector<schematic::BlockSpec> &palette,
                                                           const schematic::PaletteIndex *pal, bool *any = nullptr) {
    auto out = palette;
    if (any) *any = false;
    for (auto &b : out) {
      const auto it = std::find_if(list.begin(), list.end(), [&](const auto &r) { return r.first == b.name; });
      if (it == list.end() || it->second == b.name) continue;
      if (any) *any = true;
      schematic::BlockSpec next = b;
      next.name = it->second;
      next.color = -1;
      next.inside.clear(), next.spin = 0;
      const auto turn = next.name.ends_with("shulker_box") == b.name.ends_with("shulker_box") ? b.turn : std::int8_t(-1);
      if (pal)
        if (const auto m = pal->find(next))
          if (auto spec = pal->specOf(m->handle)) {
            spec->color = -1;
            next = std::move(*spec);
          }
      next.turn = turn; // a box in another colour opens to the same side
      b = std::move(next);
    }
    return out;
  }

  /** Expected palette with the placement's turned / mirrored states. */
  void ensureExpected(const Settings &s, const LoadedFile &lf) {
    const auto &t = s.placement.transform;
    const auto pal = game::server::palette();
    const auto &list = s.replacedIn(lf.name);
    const std::string key = lf.id() + "|" + std::to_string(t.rot) + std::to_string(t.mirrorX) + std::to_string(t.mirrorZ) +
                            replaceKey(list, pal.get());
    if (key == mExpectedKey && mPaletteFor == lf.structure.get()) return;
    mExpectedKey = key;
    mPalette = replacedPalette(list, lf.structure->palette, pal.get(), &mReplaced);
    mPaletteFor = lf.structure.get();
    mExpected = mPalette;
    for (auto &b : mExpected) b = schematic::transformBlock(std::move(b), t);
    for (const std::string_view id : {"minecraft:bed", "minecraft:banner"}) { // the colours it asks for
      std::uint32_t wanted = 0;
      for (const auto &b : mExpected) {
        const auto item = schematic::shownAs(b);
        if (const auto [of, number] = schematic::splitKind(item); of == id && number >= 0) wanted |= 1u << number;
      }
      schematic::setWanted(id, wanted);
    }
  }

  /**
   * Chooses the cells to read near the camera (when the camera moves a few blocks or the placement changes),
   * then classifies them with the latest reads. Runs on the frame: nothing is redone while the reads, the cells
   * and the settings are the same (mChecksGen counts the times it was).
   */
  void verify(const Settings &s, const LoadedFile &lf, const game::CameraState &cam) {
    if (!lf.structure || !cam.valid || mElsewhere) {
      if (!mMainQueries.empty()) { // the other projections keep theirs
        mMainQueries.clear();
        mMainWater.clear();
        mQueryKey.clear();
        pushQueries();
      }
      if (!mCellsKey.empty() || !mChecks.empty()) {
        mCellsKey.clear();
        mCells.clear();
        mChecks.clear();
        mCounts.fill(0);
        mMissingNear.clear();
        mNeedWater.clear();
        mChecksGen++;
      }
      return;
    }
    const auto &st = *lf.structure;
    const auto &p = s.placement;
    ensureExpected(s, lf);
    const auto fp = schematic::footprint(st.size, p.transform.rot);
    const auto &o = p.origin;
    int R = s.radius;
    int cx = int(std::floor(cam.position[0])), cy = int(std::floor(cam.position[1])),
        cz = int(std::floor(cam.position[2]));
    // 完整结构: small enough for the reader, every cell is checked: a sphere around the middle holding all of it, the
    // same wherever the camera is.
    std::int64_t shownCells = 0;
    if (s.showAll)
      for (int y = 0; y < fp.y; y++)
        if (schematic::layerShown(p, y)) shownCells += std::int64_t(fp.x) * fp.z;
    mInSight = schematic::distanceTo(p, st.size, cam.position[0], cam.position[1], cam.position[2]) <= kSeenWithin;
    mReadAll = s.showAll && mInSight && shownCells <= kReadAllCells;
    if (mReadAll) {
      cx = o.x + fp.x / 2, cy = o.y + fp.y / 2, cz = o.z + fp.z / 2;
      R = int(std::ceil(std::sqrt(double(fp.x) * fp.x + double(fp.y) * fp.y + double(fp.z) * fp.z) / 2)) + 2;
    }
    // Re-query when the camera has moved a quarter of the radius.
    const int q = std::max(2, R / 4);
    auto div = [q](int v) { return v >= 0 ? v / q : (v - q + 1) / q; };
    const std::string key = lf.id() + "|" + mExpectedKey + "|" + std::to_string(o.x) + "," + std::to_string(o.y) +
                            "," + std::to_string(o.z) + "|" + std::to_string(R) + "|" + layerKey(p) + "|" +
                            std::to_string(div(cx)) + "," + std::to_string(div(cy)) + "," + std::to_string(div(cz));
    const std::string cellsKey =
        key + "|" + std::to_string(cx) + "," + std::to_string(cy) + "," + std::to_string(cz);
    if (cellsKey != mCellsKey) {
      mCellsKey = cellsKey;
      mCells.clear();
      mClassified = false;
      const int RQ = R + q; // read a margin so moving inside the step stays covered
      const auto [firstShown, lastShown] = schematic::shownLayers(p, fp.y);
      std::vector<schematic::Vec3i> queries, airQueries, waterQueries;
      for (int y = std::max(o.y, cy - RQ); y <= std::min(o.y + fp.y - 1, cy + RQ); y++) {
        if (!schematic::layerShown(p, y - o.y)) continue;
        for (int z = std::max(o.z, cz - RQ); z <= std::min(o.z + fp.z - 1, cz + RQ); z++)
          for (int x = std::max(o.x, cx - RQ); x <= std::min(o.x + fp.x - 1, cx + RQ); x++) {
            auto local = schematic::toLocal(x - o.x, y - o.y, z - o.z, st.size, p.transform);
            if (!local) continue;
            const auto idx = st.at(local->x, local->y, local->z);
            if (idx < 0 || std::size_t(idx) >= st.palette.size() || st.palette[std::size_t(idx)].isVoid()) continue;
            const int dx = x - cx, dy = y - cy, dz = z - cz;
            const bool inRange = dx * dx + dy * dy + dz * dz <= R * R;
            const auto water = schematic::waterIn(st, local->x, local->y, local->z);
            if (key != mQueryKey && dx * dx + dy * dy + dz * dz <= RQ * RQ) {
              (st.palette[std::size_t(idx)].isAir() ? airQueries : queries).push_back({x, y, z});
              if (water >= 0) waterQueries.push_back({x, y, z});
            }
            if (!inRange) continue;
            const bool exposed = local->y == firstShown || local->y == lastShown || // nothing of the structure is shown past them
                                 lf.exposed.empty() || lf.exposed[st.index(local->x, local->y, local->z)];
            mCells.push_back({x, y, z, idx, exposed, schematic::CellStatus::Unknown, false, water, false});
          }
      }
      std::vector<schematic::Vec3i> places;
      places.reserve(mCells.size());
      for (const auto &c : mCells) places.push_back({c.x, c.y, c.z});
      mPlaces = game::CellList(std::move(places));
      if (key != mQueryKey) {
        mQueryKey = key;
        // Past what a pass reads in about a second: the nearest, the blocks before the cells to be left empty.
        constexpr std::size_t kMostCells = 60000, kMostWater = 20000;
        static_assert(kMostCells >= kReadAllCells);
        schematic::keepNearest(queries, kMostCells, {cx, cy, cz});
        schematic::keepNearest(airQueries, kMostCells - queries.size(), {cx, cy, cz});
        schematic::keepNearest(waterQueries, kMostWater, {cx, cy, cz});
        queries.insert(queries.end(), airQueries.begin(), airQueries.end());
        mMainQueries = std::move(queries);
        mMainWater = std::move(waterQueries);
        pushQueries();
      }
    }
    const auto snap = game::blockSnapshot();
    const auto waterSnap = game::extraSnapshot();
    const auto nearSnap = game::nearSnapshot();
    // Cells a block was just put in: no ghost there from that frame on, before the reads see the block.
    std::unordered_set<std::uint64_t> placed;
    std::uint64_t placedKey = 0;
    for (const auto &c : game::easy::recentlyPlaced(kPlacedHideMs)) {
      const auto pos = game::packPos(c.x, c.y, c.z);
      if (placed.insert(pos).second) placedKey = (placedKey ^ pos) * 0x100000001B3ull + 1;
    }
    if (mClassified && snap == mUsedSnap && waterSnap == mUsedWater && nearSnap == mUsedNear &&
        s.showExtra == mUsedShowExtra && s.errorAlert == mUsedAlert && placedKey == mUsedPlaced)
      return;
    mClassified = true;
    mUsedSnap = snap, mUsedWater = waterSnap, mUsedNear = nearSnap;
    mUsedShowExtra = s.showExtra, mUsedAlert = s.errorAlert, mUsedPlaced = placedKey;
    mChecksGen++;
    mChecks = mCells;
    mCounts.fill(0);
    mMissingNear.clear();
    mNeedWater.clear();
    if (mCompareKey != mExpectedKey) { // the palette changed: what its indices mean too
      mCompareKey = mExpectedKey;
      mCompared.clear();
      mCovers.clear();
    }
    const auto compare = [this](int palette, const game::BlockInfo &have) { return compared(palette, have); };
    // Grass, farmland and paths under a full block turn to dirt: nothing is left to do there.
    const auto covered = [&](int x, int y, int z) {
      const auto *above = game::seenIn({nearSnap.get(), snap.get()}, game::packPos(x, y + 1, z));
      return above && covers(above);
    };
    const auto settled = [&](const Check &c, const Compared &seen, const game::BlockInfo &have) { // done by the game itself
      if (seen.status == schematic::CellStatus::WrongState &&
          schematic::stepLeft(mExpected[std::size_t(c.palette)].name, have.name) != schematic::Step::None && covered(c.x, c.y, c.z))
        return schematic::CellStatus::Correct;
      return seen.grows && grewIn(s.placement, st, c.x, c.y, c.z, have.name) ? schematic::CellStatus::Correct : seen.status;
    };
    // 报错模式: compare each cell with the previous read pass once per pass.
    const auto alertKey = mExpectedKey + "|" + std::to_string(o.x) + "," + std::to_string(o.y) + "," + std::to_string(o.z) + "|" +
                          s.placement.world + "|" + std::to_string(s.placement.dimension);
    if (!s.errorAlert || alertKey != mAlertKey || mLastStatus.size() > 800'000) { // moved, turned: nothing was put wrong by that
      mLastStatus.clear();
      mAlertSnap.reset();
      mAlertKey = alertKey;
    }
    if (!s.errorAlert) mAlerts.clear();
    const bool alertPass = s.errorAlert && snap && snap != mAlertSnap;
    if (alertPass) mAlertSnap = snap;
    std::vector<std::int64_t> missing(mExpected.size(), 0); // by palette: blocks (and water) still to place
    auto lack = [&](const std::string &item, std::int64_t n) {
      if (n) mMissingNear[item] = schematic::keptItem(item) ? 1 : mMissingNear[item] + n;
    };
    for (auto &c : mChecks) {
      const auto &want = mExpected[std::size_t(c.palette)];
      const auto pos = game::packPos(c.x, c.y, c.z);
      const auto *passHave = snap ? snap->at(pos) : nullptr;
      const auto *have = nearSnap ? nearSnap->at(pos) : nullptr;
      if (!have) have = passHave;
      if (have) {
        const auto seen = compare(c.palette, *have);
        c.status = settled(c, seen, *have);
        c.worldSolid = seen.solid;
        c.sight = seen.sight;
        const game::BlockInfo *other = nullptr;
        if (const int half = schematic::easy::otherHalf(have->name, &have->states)) { // a door: where it is takes both halves
          other = game::seenIn({nearSnap.get(), snap.get()}, game::packPos(c.x, c.y + half, c.z));
          if (other && other->name != have->name) other = nullptr;
          if (other) c.sight = schematic::easy::sightOf(have->name, &have->states, &other->states);
        }
        noteReal(c, want, *have, other, seen.stands);
        if (seen.part && c.status == schematic::CellStatus::Missing) c.part = have;
        if (alertPass && passHave) {
          const auto passStatus = passHave == have ? c.status : settled(c, compare(c.palette, *passHave), *passHave);
          auto [last, fresh] = mLastStatus.try_emplace(pos, passStatus);
          if (!fresh) {
            const auto before = std::exchange(last->second, passStatus);
            Check seen = c;
            seen.status = passStatus;
            alertIfWrong(s, seen, want, *passHave, before);
          }
        }
      }
      if (c.status == schematic::CellStatus::Extra && !s.showExtra) c.status = schematic::CellStatus::Correct;
      if ((c.status == schematic::CellStatus::Missing || c.status == schematic::CellStatus::Unknown) &&
          !want.isAir() && placed.count(pos)) { // just placed: taken as done until a read says otherwise
        c.status = schematic::CellStatus::Correct;
        c.worldSolid = true;
        c.sight = schematic::easy::sightOf(want.name, &want.states, &want.states); // a door's halves both have it all here
        c.part = nullptr;
      }
      if (c.water >= 0 && c.status == schematic::CellStatus::Correct && waterSnap)
        if (const auto *second = waterSnap->at(pos)) {
          // Seagrass is not asked for: without it the water stands in the cell itself.
          if (compare(c.water, *second).status != schematic::CellStatus::Correct &&
              !(have && compare(c.water, *have).status == schematic::CellStatus::Correct)) {
            c.needWater = true;
            mNeedWater.insert(pos);
            mCounts[std::size_t(schematic::CellStatus::Missing)]++;
            missing[std::size_t(c.water)]++;
            continue;
          }
        }
      if (want.isAir()) { // air cells only count when something is in the way
        if (c.status == schematic::CellStatus::Extra) mCounts[std::size_t(c.status)]++;
        continue;
      }
      mCounts[std::size_t(c.status)]++;
      if (c.part) {
        const auto [item, n] = itemsLeft(c);
        lack(item, n);
      } else if (c.status == schematic::CellStatus::Missing || c.status == schematic::CellStatus::WrongBlock) {
        missing[std::size_t(c.palette)]++;
      }
    }
    const bool creative = game::server::creativeMode();
    for (std::size_t i = 0; i < missing.size(); i++)
      if (missing[i])
        for (const auto &[item, n] : schematic::itemsFor(mExpected[i], creative)) lack(item, n * missing[i]);
  }

  /** What to put into a cell that is missing next, and how many of it still go in ("" nothing: a door's upper half…). */
  [[nodiscard]] std::pair<std::string, int> itemsLeft(const Check &c) const {
    const auto &want = mExpected[std::size_t(c.palette)];
    const bool creative = game::server::creativeMode();
    return c.part ? schematic::nextItemFor(want, c.part->name, c.part->states, creative)
                  : schematic::heldItemFor(want, creative);
  }

  /** 报错模式: a cell that just went wrong (it was empty, or air that should stay air, in the last pass). */
  void alertIfWrong(const Settings &s, const Check &c, const schematic::BlockSpec &want, const game::BlockInfo &have,
                    schematic::CellStatus before) {
    using schematic::CellStatus;
    std::string what;
    if (schematic::stepLeft(want.name, have.name) != schematic::Step::None) return; // the dirt put there first, for one
    if (before == CellStatus::Missing && c.status == CellStatus::WrongBlock)
      what = "放错了：应放 " + shortName(want.name) + "，这里是 " + shortName(have.name);
    else if (before == CellStatus::Missing && c.status == CellStatus::WrongState && !schematic::isRail(want.name))
      what = "方向/状态不对：" + shortName(want.name);
    else if (before == CellStatus::Correct && c.status == CellStatus::Extra && want.isAir())
      what = "这里应是空气，放了 " + shortName(have.name);
    if (what.empty() || !game::easy::clickedLately({c.x, c.y, c.z})) return; // pushed by a piston, fallen, put by others
    what += "（" + std::to_string(c.x) + ", " + std::to_string(c.y) + ", " + std::to_string(c.z) + "  第 " +
            std::to_string(c.y - s.placement.origin.y) + " 层）";
    mAlerts.push_back({c.x, c.y, c.z, std::move(what), std::chrono::steady_clock::now()});
    if (mAlerts.size() > 16) mAlerts.erase(mAlerts.begin());
  }

  /**
   * 0xRRGGBB of a bed's or banner's dye colour over a texture pixel's light and shade (r < 0: no texture, the
   * plain colour).
   */
  static std::uint32_t dyeShade(int dye, int r, int g, int b) {
    const auto rgb = schematic::dyeRgb(dye);
    const double k = r < 0 ? 1.0 : 0.55 + 0.45 * (0.299 * r + 0.587 * g + 0.114 * b) / 255.0;
    auto ch = [&](int shift) { return std::uint32_t(std::clamp(int(((rgb >> shift) & 255) * k + 0.5), 0, 255)) << shift; };
    return ch(16) | ch(8) | ch(0);
  }

  /** 0xRRGGBB of a texture pixel (0x..RRGGBB) turned light blue, as the 3D renderer's shader does it. */
  static std::uint32_t blueTint(std::uint32_t c) {
    const double r = ((c >> 16) & 255) / 255.0, g = ((c >> 8) & 255) / 255.0, b = (c & 255) / 255.0;
    const double k = 0.45 + 0.6 * (0.3 * r + 0.59 * g + 0.11 * b), t = kBlueTint;
    auto ch = [&](double v, double blue, int shift) {
      return std::uint32_t(std::clamp(int((v + (blue * k - v) * t) * 255 + 0.5), 0, 255)) << shift;
    };
    return ch(r, 0.55, 16) | ch(g, 0.85, 8) | ch(b, 1.0, 0);
  }

  /** Text without the game's formatting codes (§ and the letter after it: colours, bold…). */
  static std::string withoutFormatting(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size(); i++) {
      if (in.compare(i, 2, "\xC2\xA7") == 0) { // §
        i += 2;                              // and the code after it (one byte: a letter or digit)
        continue;
      }
      out += in[i];
    }
    return out;
  }

  /** Rough width of a line of text: CJK about a square, the rest about half. */
  /** Width of HUD text: the real font's while TechKi draws itself, else roughly as the launcher's overlay. */
  static float textWidth(std::string_view text, float size) { return ui::textWidth(text, size); }

  /** 报错模式: the latest mistakes in the middle of the screen, for five seconds. */
  void drawAlerts(std::vector<DrawCommand> &out, float W, float H, float below) {
    const auto now = std::chrono::steady_clock::now();
    std::erase_if(mAlerts, [&](const Alert &a) { return now - a.at > std::chrono::seconds(5); });
    if (mAlerts.empty()) return;
    const auto &last = mAlerts.back();
    const float size = 26;
    std::string more = mAlerts.size() > 1 ? "还有 " + std::to_string(mAlerts.size() - 1) + " 处放错" : "";
    const float w = std::max(textWidth(last.text, size), textWidth(more, 20)) + 40;
    const float x = std::max(12.0f, (W - w) / 2), y = std::min(std::max(H * 0.30f, below + 8), H * 0.5f - 96);
    DrawCommand bg;
    bg.type = DrawCommandType::RectFilled;
    bg.x = x;
    bg.y = y;
    bg.w = w;
    bg.h = more.empty() ? 50 : 76;
    bg.color = 0xCC400000u;
    bg.x3 = 10;
    out.push_back(bg);
    text(out, x + 20, y + 34, last.text, kWhite, size);
    if (!more.empty()) text(out, x + 20, y + 62, more, kYellow, 20);
  }

  /** The game's Block for each entry of mExpected, once the game's block list has been read. */
  void ensureHandles() {
    auto pal = game::server::palette();
    if (!pal) {
      mHandles.clear();
      mHandlesFrom.reset();
      return;
    }
    if (pal == mHandlesFrom && mHandlesKey == mExpectedKey && mHandles.size() == mExpected.size()) return;
    mHandlesFrom = pal;
    mHandlesKey = mExpectedKey;
    mHandles.assign(mExpected.size(), 0);
    mInexact = mUnknown = 0;
    mInexactNote.clear();
    mUnknownNote.clear();
    const auto water = pal->find(schematic::BlockSpec{"minecraft:water", {{"liquid_depth", 0}}});
    mWaterHandle = water ? water->handle : 0;
    std::set<std::string> inexact, unknown; // by name: one palette entry per state otherwise
    for (std::size_t i = 0; i < mExpected.size(); i++) {
      const auto &want = mExpected[i];
      if (want.isVoid()) continue;
      auto m = pal->find(schematic::atRest(want));
      if (!m) {
        if (unknown.insert(want.name).second && mUnknownNote.empty()) mUnknownNote = shortName(want.name);
        continue;
      }
      mHandles[i] = m->handle;
      if (m->exact || !inexact.insert(want.name).second || !mInexactNote.empty()) continue;
      std::string keys;
      if (const auto got = pal->specOf(m->handle))
        for (const auto &[key, value] : want.states)
          if (auto it = got->states.find(key); (it == got->states.end() || it->second != value) &&
                                               schematic::isPlacedState(want, key))
            keys += (keys.empty() ? "" : "、") + key;
      mInexactNote = shortName(want.name) + (keys.empty() ? "" : " 的 " + keys);
    }
    mInexact = inexact.size();
    mUnknown = unknown.size();
  }

  /** What of the layers is shown, for the keys of what was made from them. */
  static std::string layerKey(const schematic::Placement &p) {
    return std::to_string(int(p.layerMode)) + ":" + std::to_string(p.layer) + ":" + std::to_string(p.bottom) + ":" + std::to_string(p.top);
  }

  /** The world's height, for all placements: what sticks out of it is not shown. Under the lock. */
  void takeWorldHeight() {
    const auto height = game::worldHeight();
    const auto set = [&](schematic::Placement &p) {
      p.bottom = height ? height->first : std::numeric_limits<int>::min();
      p.top = height ? height->second : std::numeric_limits<int>::max();
    };
    set(mSettings.placement);
    for (auto &e : mSettings.extras) set(e);
  }

  /** Says how many layers with blocks lie above or below the world, where nothing can be placed. */
  static std::vector<std::string> outsideWorld(const schematic::Placement &p, const LoadedFile &lf) {
    int above = 0, below = 0;
    for (std::size_t y = 0; y < lf.layers.size(); y++) {
      if (!lf.layers[y]) continue;
      const auto at = std::int64_t(p.origin.y) + std::int64_t(y);
      above += at >= p.top, below += at < p.bottom;
    }
    std::vector<std::string> out;
    if (above)
      out.push_back("上面 " + std::to_string(above) + " 层超出世界高度（最高 " + std::to_string(p.top - 1) + "），放不了：把投影往下移");
    if (below)
      out.push_back("下面 " + std::to_string(below) + " 层超出世界高度（最低 " + std::to_string(p.bottom) + "），放不了：把投影往上移");
    return out;
  }

  /** Structure palette index expected at a world position, or -1 (outside, empty cell, a hidden layer unless anyLayer). */
  static int expectedAt(const Settings &s, const schematic::McStructure &st, int x, int y, int z) {
    return expectedAtP(s.placement, st, x, y, z);
  }

  static int expectedAtP(const schematic::Placement &p, const schematic::McStructure &st, int x, int y, int z,
                         bool anyLayer = false) {
    return schematic::paletteAt(p, st, x, y, z, anyLayer);
  }

  /** Whether the shown part of the projection has water at p, also in a block. */
  static bool waterAskedAt(const Settings &s, const schematic::McStructure &st, const schematic::Vec3i &p) {
    const auto &o = s.placement.origin;
    const int i = expectedAt(s, st, p.x, p.y, p.z);
    if (i < 0) return false;
    if (schematic::liquidFamily(st.palette[std::size_t(i)].name) == "water") return true;
    const auto local = schematic::toLocal(p.x - o.x, p.y - o.y, p.z - o.z, st.size, s.placement.transform);
    return local && schematic::waterIn(st, local->x, local->y, local->z) >= 0;
  }

  static bool isBubbleColumn(const schematic::BlockSpec &b) { return b.name == "minecraft:bubble_column"; }

  static bool stateIs(const schematic::BlockSpec &b, const char *key, std::int32_t v) {
    auto it = b.states.find(key);
    return it != b.states.end() && std::holds_alternative<std::int32_t>(it->second) &&
           std::get<std::int32_t>(it->second) == v;
  }

  /** A: every shown cell of the structure, bottom layer first, handed to the server thread. */
  void startPaste(const Settings &s, const LoadedFile &lf) {
    if (!lf.structure) {
      notice("没有加载结构，无法粘贴");
      return;
    }
    if (!game::server::inLocalWorld()) {
      notice("一键粘贴只能在单人世界或本机开的世界里用");
      return;
    }
    if (mElsewhere) {
      notice(mElsewhereWhy + "：过去了再粘贴，或者先按「把投影移到我脚下」");
      return;
    }
    ensureExpected(s, lf);
    ensureHandles();
    if (mHandles.empty()) {
      notice("还在读取游戏的方块表，过几秒再试");
      return;
    }
    const auto &st = *lf.structure;
    const auto &p = s.placement;
    const auto fp = schematic::footprint(st.size, p.transform.rot);
    std::vector<game::server::PlaceOp> ops, waterOps;
    std::vector<game::server::BlockData> data; // chests' contents, sign text…: loaded right after their block
    const bool withData = game::server::canLoadBlockData() && !st.blockExtras.empty();
    std::size_t unknown = 0;
    static constexpr std::size_t kMost = 8'000'000; // 256 MB of them
    bool cut = false;
    const auto shownAt = [&](int y) { return y >= 0 && y < fp.y && schematic::layerShown(p, y); };
    const auto inWorld = [&](int y) { return std::int64_t(p.origin.y) + y >= p.bottom && std::int64_t(p.origin.y) + y < p.top; };
    for (int y = 0; y < fp.y && !cut; y++) {
      const bool shown = shownAt(y);
      if (!shown && !(inWorld(y) && (shownAt(y - 1) || shownAt(y + 1)))) continue;
      for (int z = 0; z < fp.z && !cut; z++)
        for (int x = 0; x < fp.x; x++) {
          auto local = schematic::toLocal(x, y, z, st.size, p.transform);
          if (!local) continue;
          const auto idx = st.at(local->x, local->y, local->z);
          if (idx < 0 || std::size_t(idx) >= mExpected.size()) continue;
          if (cut = ops.size() >= kMost; cut) break;
          const auto &want = mExpected[std::size_t(idx)];
          if (!shown) { // next to the shown layers: only what is part of a block in them, a door's upper half, a piston's arm
            bool part = false;
            if (shownAt(y - 1) && stateIs(want, "upper_block_bit", 1)) {
              const auto below = st.at(local->x, local->y - 1, local->z);
              part = below >= 0 && std::size_t(below) < mExpected.size() && mExpected[std::size_t(below)].name == want.name;
            }
            for (const int dy : {-1, 1})
              part = part || (shownAt(y + dy) && schematic::pistonArm(st, local->x, local->y + dy, local->z) == *local);
            if (!part) continue;
          }
          if (stateIs(want, "upper_block_bit", 0) && !inWorld(y + 1)) continue; // no room for its upper half
          if (want.isVoid() || (want.isAir() && !s.pasteAir)) continue;
          const auto h = mHandles[std::size_t(idx)];
          if (!h) {
            unknown++;
            continue;
          }
          if (isBubbleColumn(want)) { // still water, with updates, once the soul sand / magma is in: the game makes the column
            if (mWaterHandle) waterOps.push_back({p.origin.x + x, p.origin.y + y, p.origin.z + z, mWaterHandle, false, true});
            continue;
          }
          ops.push_back({p.origin.x + x, p.origin.y + y, p.origin.z + z, h});
          if (withData && !want.isAir()) {
            const auto arm = schematic::pistonArm(st, local->x, local->y, local->z); // for a piston that is out: goes in, too
            const bool alone = !arm || !inWorld(y + arm->y - local->y);
            if (auto d = game::server::blockDataAt(st, p, p.origin.x + x, p.origin.y + y, p.origin.z + z, alone)) {
              data.push_back(std::move(d));
              ops.back().data = std::uint32_t(data.size());
            }
          }
          // The second layer as the file has it: water in a stair, the flower under the snow.
          if (const auto e = st.extraAt(local->x, local->y, local->z);
              e >= 0 && std::size_t(e) < mExpected.size() && !want.isAir() && schematic::liquidFamily(want.name).empty() &&
              !mExpected[std::size_t(e)].isVoid() && !mExpected[std::size_t(e)].isAir()) {
            ops.back().wet = true;
            if (mHandles[std::size_t(e)])
              waterOps.push_back({p.origin.x + x, p.origin.y + y, p.origin.z + z, mHandles[std::size_t(e)], true});
          }
        }
    }
    const auto outside = outsideWorld(p, lf);
    if (ops.empty() && waterOps.empty()) { // not started: the last paste can still be undone
      notice(unknown            ? "没有能粘贴的：投影里的方块这个游戏里都没有（" + std::to_string(unknown) + " 个，附加包的方块？）"
             : outside.empty() ? std::string("没有能粘贴的：显示的这几层是空的")
                               : "没有能粘贴的：" + outside.front());
      return;
    }
    const auto n = ops.size();
    ops.insert(ops.end(), waterOps.begin(), waterOps.end()); // the water once the blocks that hold it are in
    const auto filled = data.size();
    if (!game::server::startPaste(mHandlesFrom, std::move(ops), std::move(data))) { // another world since
      notice("还在读取游戏的方块表，过几秒再试");
      return;
    }
    mPasteShown = true;
    notice("开始粘贴 " + std::to_string(n) + " 个方块" +
           (unknown ? "（" + std::to_string(unknown) + " 个游戏里没有对应方块，跳过）" : std::string()) +
           (p.layerMode != schematic::LayerMode::All ? "，只粘贴分层显示的部分" : "") +
           (filled ? "，连同 " + std::to_string(filled) + " 个方块实体（箱子里的东西、告示牌的字等）" : std::string()) +
           (cut ? "。一次最多 800 万个：上面剩下的没有粘贴" : "") + (outside.empty() ? "" : "。" + outside.front()));
  }

  /**
   * B and C, on the worker thread: the printer's list of missing cells within reach (lowest first) and
   * the item for the missing cell under the crosshair.
   */
  void planAutoPlace(const Settings &s, const LoadedFile &lf, const game::CameraState &cam) {
    const auto now = std::chrono::steady_clock::now();
    if (!(s.printer || s.autoSelect) || !lf.structure || !cam.valid || !projectionShown()) {
      if (mPlanned) {
        game::server::clearPrinterPlan();
        game::server::setPrinterEntities("", {});
        game::easy::setHandOps({});
        game::server::setWantedItem("");
        mPlanned = false;
      }
      return;
    }
    if (now < mNextPlan) return;
    mNextPlan = now + std::chrono::milliseconds(100);
    mPlanned = true;
    ensureHandles();
    const bool hand = handPrinting(s);
    // 联机没有本机的方块表：只有「像手放一样」能用（点出去的就是手放，不用游戏的方块对象）
    const bool handles = mHandles.size() == mExpected.size();
    if (!handles && !hand) return;
    const auto handleOf = [&](int i) -> std::uintptr_t { return handles && i >= 0 ? mHandles[std::size_t(i)] : 0; };
    const auto &st = *lf.structure;
    const double ex = cam.eyes[0], ey = cam.eyes[1], ez = cam.eyes[2];
    const auto snap = game::blockSnapshot();

    if (s.autoSelect && !(s.printer && hand)) { // the hand printer picks the items itself
      std::string wanted;
      const double flip = s.flipForward ? -1.0 : 1.0;
      const auto cells = render::rayCells({cam.position[0], cam.position[1], cam.position[2]},
                                          {cam.forward[0] * flip, cam.forward[1] * flip, cam.forward[2] * flip},
                                          s.reach + 1.5 + std::hypot(ex - cam.position[0], ey - cam.position[1], ez - cam.position[2]));
      for (std::size_t i = 1; i < cells.size(); i++) {
        const auto &c = cells[i];
        const int idx = expectedAt(s, st, c.x, c.y, c.z);
        if (idx < 0) continue; // outside: not read, assume open
        const auto *info = snap ? snap->at(c.x, c.y, c.z) : nullptr;
        if (mNeedWater.count(game::packPos(c.x, c.y, c.z))) { // a block that should hold water
          wanted = "minecraft:water_bucket";
          break;
        }
        const auto &want = mExpected[std::size_t(idx)];
        static const std::string kAir = "minecraft:air";
        const auto there = info ? schematic::easy::WorldBlock(&info->name, &info->states) : schematic::easy::WorldBlock(&kAir);
        if (schematic::isLiquidSource(want)) {
          if (info && schematic::compareBlock(want, info->name, info->states) == schematic::CellStatus::Correct)
            continue; // the water is there already: look on through it
          if (schematic::isReplaceable(*there, there.states)) wanted = schematic::heldItemFor(want).first;
          break;
        }
        // Grass, snow and the like do not matter, whatever the structure has there; one slab of a double one wants more.
        wanted = schematic::easy::needAt(want, there, {}, game::server::creativeMode()).item;
        if (!wanted.empty() || !schematic::isReplaceable(*there, there.states)) break;
      }
      game::server::setWantedItem(wanted);
    }

    if (s.printer) {
      struct Cand {
        game::server::PrintOp op;
        int y;
        double d2;
        bool liquid; // poured last, once the blocks that hold it are in
        int palette = -1;
        bool hand = false; // tapped in by the hand printer (not set directly)
        int later = 0;     // not now: 1 the player has to turn for it, 2 its item is not carried, 3 nothing holds it yet
      };
      std::vector<Cand> cands;
      const double r2 = double(s.reach) * s.reach;
      const auto handGaveUp = hand ? game::easy::handGaveUp() : std::set<std::array<int, 3>>{};
      // Where nothing can be turned afterwards (a server), what comes out right the way the player stands goes first.
      schematic::easy::Stance stance;
      const bool turnsLater = s.easyFix && handles && game::server::inLocalWorld();
      if (const float fx = cam.forward[0], fz = cam.forward[2]; hand && s.easyProtect && !turnsLater && fx * fx + fz * fz > 1e-4f) {
        const float box[6] = {float(ex) - 0.3f, float(cam.feet), float(ez) - 0.3f, float(ex) + 0.3f, float(cam.feet) + 1.8f, float(ez) + 0.3f};
        std::copy(box, box + 6, stance.box);
        stance.yaw = std::atan2(-fx, fz) * 57.29578f + (s.flipForward ? 180.0f : 0.0f);
        stance.known = true;
      }
      const bool floats = game::server::creativeMode(); // what drops off again costs nothing
      // What the projection has beside a block for it to stand on or hang from, as far as it can be put there.
      const auto askedAt = [&](const schematic::Vec3i &p) -> const schematic::BlockSpec * {
        const int i = expectedAt(s, st, p.x, p.y, p.z);
        return i < 0 || !handleOf(i) || schematic::isWild(mExpected[std::size_t(i)].name) ? nullptr : &mExpected[std::size_t(i)];
      };
      const auto thereAt = [&](const game::BlockSnapshot *in, const schematic::Vec3i &p) {
        return in ? in->at(p.x, p.y, p.z) : nullptr;
      };
      const auto isWater = [](const game::BlockInfo *b) { return b && schematic::liquidFamily(b->name) == "water"; };
      const auto waterSnap = game::extraSnapshot();
      std::unordered_map<int, schematic::easy::Look> looks; // by palette index
      std::unordered_map<std::string, bool> carried;
      const auto isCarried = [&](const std::string &item) {
        const auto [it, fresh] = carried.try_emplace(item, true);
        if (fresh) it->second = game::server::carries(item).value_or(true);
        return it->second;
      };
      for (const auto &c : mChecks) {
        const auto &want = mExpected[std::size_t(c.palette)];
        // A rail the game turned toward its neighbours when it or a later rail went in: set it again.
        bool fix = false;
        if (c.status == schematic::CellStatus::WrongState && schematic::isRail(want.name) && snap)
          if (const auto *is = snap->at(c.x, c.y, c.z)) {
            const auto have = is->states.find("rail_direction");
            const auto need = want.states.find("rail_direction");
            fix = need != want.states.end() && (have == is->states.end() || have->second != need->second);
          }
        if (c.needWater && handleOf(c.water)) { // pour the water into the block
          const double dx = c.x + 0.5 - ex, dy = c.y + 0.5 - ey, dz = c.z + 0.5 - ez;
          const double d2 = dx * dx + dy * dy + dz * dz;
          if (d2 > r2) continue;
          game::server::PrintOp op;
          const auto *now = thereAt(snap.get(), {c.x, c.y, c.z}); // nothing there, as where seagrass was left out: a cell of water
          op.place = {c.x, c.y, c.z, handleOf(c.water), !now || !schematic::isReplaceable(now->name, &now->states)};
          op.item = schematic::heldItemFor(mExpected[std::size_t(c.water)]).first;
          cands.push_back({std::move(op), c.y, d2, true});
          continue;
        }
        if (!fix && c.status != schematic::CellStatus::Missing && c.status != schematic::CellStatus::Unknown) continue;
        if (want.isAir() || want.isVoid() || (handles && !handleOf(c.palette))) continue;
        const double dx = c.x + 0.5 - ex, dy = c.y + 0.5 - ey, dz = c.z + 0.5 - ez;
        const double d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > r2) continue;
        // Not inside the player (1.8 tall, 0.6 wide).
        const double feet = cam.feet;
        if (c.x + 1 > ex - 0.3 && c.x < ex + 0.3 && c.z + 1 > ez - 0.3 && c.z < ez + 0.3 && c.y + 1 > feet &&
            c.y < feet + 1.8)
          continue;
        auto [item, n] = itemsLeft(c);
        if (item.empty()) continue; // upper halves come with their lower half
        item = schematic::atHand(std::move(item), {}); // no bed of its colour carried: another one
        Cand cand{{{c.x, c.y, c.z, handleOf(c.palette)}, item, n, false, {}, fix, false, {}}, c.y, d2,
                  schematic::isLiquidSource(want)};
        cand.op.keep = schematic::keptItem(item);
        if (c.part && mHandlesFrom) // the slab there may be taken for the double one
          if (const auto is = mHandlesFrom->find({c.part->name, c.part->states}); is && is->exact) cand.op.from = is->handle;
        if (isBubbleColumn(want)) { // the game refuses the column itself: pour still water, it makes the column
          if (!mWaterHandle) continue;
          cand.op.place.block = mWaterHandle;
        }
        // Tapped in by hand, one item after the other. Beds (turning one moves its head), liquids and rails turned back
        // are still set directly.
        cand.palette = c.palette;
        cand.hand = hand && !handGaveUp.count({c.x, c.y, c.z}) && !fix && !cand.liquid && !isBubbleColumn(want) &&
                    !want.states.count("head_piece_bit") && item.find("bucket") == std::string::npos;
        // The other half of doors, tall plants and beds goes in with it, also into a layer that is not shown.
        auto pair = [&](int x, int y, int z, const char *bit) {
          const int j = expectedAtP(s.placement, st, x, y, z, true);
          if (j < 0 || !handleOf(j)) return false;
          const auto &other = mExpected[std::size_t(j)];
          if (other.name != want.name || !stateIs(other, bit, 1)) return false;
          cand.op.hasCompanion = true;
          cand.op.companion = {x, y, z, handleOf(j)};
          return true;
        };
        if (stateIs(want, "upper_block_bit", 0) && c.y + 1 >= s.placement.top) continue; // no room for its upper half
        if (stateIs(want, "upper_block_bit", 0)) pair(c.x, c.y + 1, c.z, "upper_block_bit");
        if (stateIs(want, "head_piece_bit", 0))
          pair(c.x + 1, c.y, c.z, "head_piece_bit") || pair(c.x - 1, c.y, c.z, "head_piece_bit") ||
              pair(c.x, c.y, c.z + 1, "head_piece_bit") || pair(c.x, c.y, c.z - 1, "head_piece_bit");
        if (!handles && !cand.hand) continue; // 联机：直接放的（水、床……）做不了
        // Kelp, corals, lily pads, sugar cane drop or die without the water the projection has for them: that goes first.
        if (const auto wet = schematic::easy::waterCells(want.name); !wet.empty() && !fix) {
          bool asked = false, there = false, unread = false;
          for (const auto &d : wet) {
            const schematic::Vec3i p{c.x + d.x, c.y + d.y, c.z + d.z};
            const auto *now = thereAt(snap.get(), p);
            asked = asked || waterAskedAt(s, st, p);
            there = there || isWater(now) || isWater(thereAt(waterSnap.get(), p));
            unread = unread || !now;
          }
          if (wet[0].y < 0) // more sugar cane under it: that has the water
            if (const auto *under = askedAt({c.x, c.y - 1, c.z}); under && under->name == want.name) there = true;
          if (!there && (asked || (!floats && !unread))) {
            if (c.water >= 0 && handleOf(c.water)) { // its own cell: poured there, it stays in the block put into it
              game::server::PrintOp op;
              op.place = {c.x, c.y, c.z, handleOf(c.water)};
              op.item = schematic::heldItemFor(mExpected[std::size_t(c.water)]).first;
              cands.push_back({std::move(op), c.y, d2, true});
            }
            continue;
          }
        }
        if (!cand.hand && !fix) cand.op.leans = schematic::easy::leansOn(want, {c.x, c.y, c.z}, askedAt, floats);
        if (!isCarried(cand.op.item)) {
          cand.later = 2;
        } else if (cand.op.leans && !schematic::easy::isHeld(cand.op.leans, {c.x, c.y, c.z}, [&](const schematic::Vec3i &p) {
                     const auto *b = thereAt(snap.get(), p);
                     return !b || !schematic::isReplaceable(b->name, &b->states);
                   })) {
          cand.later = 3; // it goes in as soon as the server finds what holds it there
          cand.op.waits = true;
        } else if (stance.known && cand.hand) {
          const auto [it, fresh] = looks.try_emplace(c.palette);
          if (fresh) it->second = schematic::easy::lookFor(want);
          cand.later = !schematic::easy::looksRight(it->second, stance, {c.x, c.y, c.z});
        }
        // By hand: a chest that would join the wrong one beside it lets that one's own half go first.
        if (const auto chest = cand.hand ? schematic::chestOf(want) : schematic::Chest{}) {
          const auto dir = schematic::chestRow(chest.front);
          std::array<schematic::ChestSpot, 2 * schematic::kChestSees + 1> spots;
          for (int i = 0; i <= 2 * schematic::kChestSees; i++) {
            const int k = i - schematic::kChestSees;
            const schematic::Vec3i at{c.x + dir.x * k, c.y, c.z + dir.z * k};
            const auto *there = thereAt(snap.get(), at);
            auto &spot = spots[std::size_t(i)];
            spot.stands = there && schematic::chestOf(there->name, there->states) == chest;
            const int j = expectedAt(s, st, at.x, at.y, at.z);
            if (j < 0 || schematic::chestOf(mExpected[std::size_t(j)]) != chest) continue;
            if (const auto h = schematic::otherHalf(st, s.placement, at)) spot.half = (h->x - at.x) * dir.x + (h->z - at.z) * dir.z;
            spot.asked = !spot.stands && (!there || schematic::isReplaceable(there->name, &there->states));
          }
          // One half goes in only where the other can follow: left alone it would hold up the rest of the row.
          if (const int h = spots[schematic::kChestSees].half; h && spots[std::size_t(schematic::kChestSees + h)].asked) {
            const double hx = dx + dir.x * h, hz = dz + dir.z * h;
            if (hx * hx + dy * dy + hz * hz > r2) continue;
          }
          if (!cand.later && schematic::chestWaits([&](int k) {
                const auto i = std::size_t(k + schematic::kChestSees);
                return i < spots.size() ? spots[i] : schematic::ChestSpot{};
              }))
            cand.later = 3;
        }
        cands.push_back(std::move(cand));
      }
      std::sort(cands.begin(), cands.end(), [](const Cand &a, const Cand &b) {
        if (a.op.fix != b.op.fix) return b.op.fix; // turn rails back once the blocks around them are in
        if (a.liquid != b.liquid) return b.liquid;
        if (a.later != b.later) return a.later < b.later; // those that cannot go in now do not crowd out the others
        return a.y != b.y ? a.y < b.y : a.d2 < b.d2;
      });
      // At most 64 blocks and 32 liquids: the water is not crowded out by blocks still missing elsewhere.
      std::size_t blocks = 0, liquids = 0;
      std::erase_if(cands, [&](const Cand &c) { return c.liquid ? ++liquids > 32 : ++blocks > 64; });
      mHandItems.clear();
      for (const auto &c : cands)
        if (c.hand && !c.later && mHandItems.size() < 8 &&
            std::find(mHandItems.begin(), mHandItems.end(), c.op.item) == mHandItems.end())
          mHandItems.push_back(c.op.item);
      std::vector<game::server::PrintOp> plan;
      std::vector<game::easy::HandOp> handOps;
      plan.reserve(cands.size());
      const bool withData = !st.blockExtras.empty() && game::server::canLoadBlockData();
      for (auto &c : cands) {
        if (!c.hand) {
          if (withData && !c.liquid && !c.op.fix) { // creative: the chest goes down with its contents
            c.op.data = game::server::blockDataAt(st, s.placement, c.op.place.x, c.op.place.y, c.op.place.z, true);
            if (const auto &other = c.op.companion; c.op.hasCompanion)
              c.op.companionData = game::server::blockDataAt(st, s.placement, other.x, other.y, other.z, true);
          }
          plan.push_back(std::move(c.op));
          continue;
        }
        game::easy::HandOp op;
        op.cell = {c.op.place.x, c.op.place.y, c.op.place.z};
        op.palette = c.palette;
        op.item = std::move(c.op.item);
        handOps.push_back(std::move(op));
      }
      game::server::setPrinterPlan(mHandlesFrom, std::move(plan), s.placement.dimension);
      auto entities = planPrinterEntities(s, st, snap.get(), ex, ey, ez);
      if (hand) {
        for (auto &e : entities) {
          game::easy::HandOp op;
          op.cell = {e.x, e.y, e.z};
          op.item = std::move(e.item);
          op.entity = e.index;
          op.onRail = e.onRail;
          handOps.push_back(std::move(op));
        }
        entities.clear();
      }
      game::server::setPrinterEntities(s.placedEntitiesFor, std::move(entities));
      game::easy::setHandOps(std::move(handOps));
    } else {
      game::server::clearPrinterPlan();
      game::server::setPrinterEntities("", {});
      game::easy::setHandOps({});
    }
  }

  /** The printer's minecarts, armour stands and end crystals within reach that were not put down yet, nearest first. */
  std::vector<game::server::EntityPrintOp> planPrinterEntities(const Settings &s, const schematic::McStructure &st,
                                                               const game::BlockSnapshot *snap, double ex, double ey,
                                                               double ez) {
    const auto &pl = s.placement;
    const std::set<int> done(s.placedEntities.begin(), s.placedEntities.end());
    const double r2 = double(s.reach) * s.reach;
    std::vector<std::pair<double, game::server::EntityPrintOp>> found;
    for (std::size_t i = 0; i < st.entities.size(); i++) {
      if (done.count(int(i))) continue;
      const auto &e = st.entities[i];
      const auto place = schematic::entityPlacement(e.id);
      if (!place) continue;
      if (!schematic::layerShown(pl, std::clamp(schematic::entityCell(e)[1], 0, st.size.y - 1))) continue;
      const auto on = schematic::entitySupport(st, e, place->onRail);
      const auto w = schematic::toPlaced(on[0], on[1], on[2], st.size, pl.transform);
      game::server::EntityPrintOp op;
      op.x = pl.origin.x + w.x;
      op.y = pl.origin.y + w.y;
      op.z = pl.origin.z + w.z;
      op.onRail = place->onRail;
      op.item = place->item;
      op.index = i;
      const double dx = op.x + 0.5 - ex, dy = op.y + 1.0 - ey, dz = op.z + 0.5 - ez;
      const double d2 = dx * dx + dy * dy + dz * dz;
      if (d2 > r2) continue;
      // Using an item on a chest, door or lever opens or flips it first: a stand on one is left to the player.
      if (!op.onRail) {
        const auto i = on[1] >= 0 ? st.at(on[0], on[1], on[2]) : -1; // it may come after this look at the world
        if (i >= 0 && std::size_t(i) < mExpected.size() && schematic::easy::isInteractive(mExpected[std::size_t(i)].name))
          continue;
        if (snap)
          if (const auto *is = snap->at(op.x, op.y, op.z); is && schematic::easy::isInteractive(is->name)) continue;
      }
      found.emplace_back(d2, std::move(op));
    }
    std::sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    if (found.size() > 32) found.resize(32);
    std::vector<game::server::EntityPrintOp> ops;
    ops.reserve(found.size());
    for (auto &f : found) ops.push_back(std::move(f.second));
    return ops;
  }

  /**
   * 轻松放置：准星对着时会放进哪一格（和钩子同样的找法：看得穿投影里已经有的水，停在真方块上，矮的、小的从旁边过去
   * 不停）。投影外面的格子没读，当作空的。
   */
  std::optional<std::pair<schematic::Vec3i, int>> easyPreview(const Settings &s, const schematic::McStructure &st,
                                                             const game::CameraState &cam) {
    if (mExpected.size() != st.palette.size()) return std::nullopt;
    const double flip = s.flipForward ? -1.0 : 1.0;
    const double reach = game::easy::lookReach();
    const auto cells = render::rayCells({cam.position[0], cam.position[1], cam.position[2]},
                                        {cam.forward[0] * flip, cam.forward[1] * flip, cam.forward[2] * flip}, reach, 64);
    std::vector<schematic::Vec3i> ray;
    for (std::size_t i = 1; i < cells.size(); i++) ray.push_back({cells[i].x, cells[i].y, cells[i].z});
    const auto snap = game::blockSnapshot();
    const auto nearSnap = game::nearSnapshot(); // newer: a block just placed is there at once
    static const std::string kAir = "minecraft:air";
    schematic::Vec3i at;
    schematic::easy::Query q;
    q.ray = std::move(ray);
    for (int k = 0; k < 3; k++) q.from[k] = cam.position[k], q.dir[k] = float(cam.forward[k] * flip);
    q.creative = game::server::creativeMode();
    q.held = game::server::heldItem();
    const int idx = schematic::easy::findTarget(
        q, mExpected, [&](int x, int y, int z) { return expectedAt(s, st, x, y, z); },
        [&](int x, int y, int z) -> schematic::easy::WorldBlock {
          const int i = expectedAt(s, st, x, y, z);
          if (i < 0 || mExpected[std::size_t(i)].isVoid()) return &kAir; // 没读：当作空的
          if (const auto *is = game::seenIn({nearSnap.get(), snap.get()}, game::packPos(x, y, z))) return {&is->name, &is->states};
          return {};
        },
        at);
    if (idx < 0) return std::nullopt;
    return std::make_pair(at, idx);
  }

  /** The printer taps like the player (Easy Place's hooks are in). */
  static bool handPrinting(const Settings &s) { return s.printer && s.printerHand && game::easy::handReady(); }

  /** Placing without a tap: 「看着就放」 or the on-screen 扫放 switch (not while TechKi's menu or a game screen is open). */
  [[nodiscard]] bool sweeping(const Settings &s) const {
    return ((mSweepModuleOn && mSweepOn) || s.easyAuto) && s.easyPlace && projectionShown() &&
           !mPanelOpen.load(std::memory_order_relaxed) && !game::screen::hideButtons();
  }

  /**
   * 扫放：附近（准星够得着的，创造 12 格、生存 6.7 格）检查出来缺的、现在放得下的格子交给轻松放置，约每 0.15 秒：
   * 活塞头这类不用放的、没有物品能放的、要站在方块上而下面（结构里那格）还空着的不算。还有世界里有方块的格子，射线停在那里。
   */
  void planSweep(const Settings &s, const LoadedFile &lf, const game::CameraState &cam) {
    if (!sweeping(s) || !lf.structure || !cam.valid) {
      if (mSweepCells) game::easy::setSweepCells({}, {});
      mSweepCells = false;
      return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now < mNextSweep) return;
    mNextSweep = now + std::chrono::milliseconds(150);
    const double reach = game::easy::lookReach() + 1.5, r2 = reach * reach; // 和白框一样远
    auto nearCam = [&](const Check &c) {
      const double vx = c.x + 0.5 - cam.position[0], vy = c.y + 0.5 - cam.position[1], vz = c.z + 0.5 - cam.position[2];
      return vx * vx + vy * vy + vz * vz <= r2;
    };
    std::unordered_set<std::uint64_t> checked, solid;
    std::vector<schematic::Vec3i> missing;
    std::vector<std::pair<schematic::Vec3i, schematic::easy::Sight>> solidCells;
    for (const auto &c : mChecks) {
      checked.insert(game::packPos(c.x, c.y, c.z));
      if (c.worldSolid) {
        solid.insert(game::packPos(c.x, c.y, c.z));
        if (nearCam(c)) solidCells.push_back({{c.x, c.y, c.z}, c.sight});
      }
    }
    for (const auto &c : mChecks) {
      if (c.status != schematic::CellStatus::Missing || c.palette < 0 || std::size_t(c.palette) >= mExpected.size())
        continue;
      const auto &want = mExpected[std::size_t(c.palette)];
      if (want.isAir() || want.isVoid() || schematic::comesByItself(want.name) || !nearCam(c)) continue;
      if (itemsLeft(c).first.empty() || !schematic::liquidFamily(want.name).empty()) continue; // 门的上半这类跟着下半来；水用桶倒
      if (schematic::easy::needsFloor(want) && checked.count(game::packPos(c.x, c.y - 1, c.z)) &&
          !solid.count(game::packPos(c.x, c.y - 1, c.z)))
        continue; // 下面那格还没放
      missing.push_back({c.x, c.y, c.z});
    }
    game::easy::setSweepCells(missing, solidCells);
    mSweepCells = true;
  }

  void planStock(const Settings &s, const LoadedFile &lf, const game::CameraState &cam) {
    const bool on = ((s.easyPlace && s.easyPick) || handPrinting(s)) && lf.structure && cam.valid && projectionShown();
    if (!on) {
      if (mStocking) game::server::setHotbarStock({}, nullptr);
      mStocking = false;
      return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now < mNextStock) return;
    mNextStock = now + std::chrono::milliseconds(250);
    if (mExpected.empty()) return;
    const bool printing = handPrinting(s) && !mHandItems.empty();
    if (!mStockBuilding || mStockKey != mExpectedKey) {
      auto building = std::make_shared<std::unordered_set<std::string>>();
      for (const auto &spec : mExpected)
        for (const bool creative : {true, false})
          for (const auto &[item, n] : schematic::itemsFor(spec, creative)) building->emplace(schematic::idOf(item));
      mStockBuilding = std::move(building);
      mStockKey = mExpectedKey;
    }
    if (printing) { // what the printer that taps like a hand puts down next
      game::server::setHotbarStock(mHandItems, mStockBuilding);
      mStocking = true;
      return;
    }
    const double flip = s.flipForward ? -1.0 : 1.0;
    const double fx = cam.forward[0] * flip, fy = cam.forward[1] * flip, fz = cam.forward[2] * flip;
    const double ex = cam.position[0], ey = cam.position[1], ez = cam.position[2];
    const double reach2 = double(s.reach + 3) * (s.reach + 3);
    std::unordered_map<std::string, double> best; // item -> best score (smaller: nearer the crosshair)
    for (const auto &c : mChecks) {
      if (c.status != schematic::CellStatus::Missing || c.palette < 0 || std::size_t(c.palette) >= mExpected.size())
        continue;
      const auto &want = mExpected[std::size_t(c.palette)];
      if (want.isAir() || want.isVoid()) continue;
      const double vx = c.x + 0.5 - ex, vy = c.y + 0.5 - ey, vz = c.z + 0.5 - ez;
      const double d2 = vx * vx + vy * vy + vz * vz;
      if (d2 > reach2) continue;
      auto item = schematic::atHand(itemsLeft(c).first, {});
      if (item.empty()) continue;
      const double t = vx * fx + vy * fy + vz * fz;
      const double score = t <= 0 ? d2 + 100 : d2 - t * t + 0.05 * t * t; // off the line of sight, then distance
      auto [it, added] = best.try_emplace(std::move(item), score);
      if (!added) it->second = std::min(it->second, score);
    }
    std::vector<std::pair<double, std::string>> order;
    order.reserve(best.size());
    for (auto &[item, score] : best) order.emplace_back(score, item);
    std::sort(order.begin(), order.end());
    std::vector<std::string> items;
    for (std::size_t i = 0; i < order.size() && i < 8; i++) items.push_back(std::move(order[i].second));
    game::server::setHotbarStock(std::move(items), mStockBuilding);
    mStocking = true;
  }

  /** 轻松放置：把当前投影交给钩子（投影、摆放、分层或游戏方块表变了才换）。 */
  void planEasy(const Settings &s, const LoadedFile &lf) {
    const bool hand = handPrinting(s);
    if (!(s.easyPlace || hand) || !lf.structure || !projectionShown()) {
      if (mEasyPlanned) {
        game::easy::setPlan(nullptr);
        mEasyPlanned = false;
      }
      return;
    }
    ensureExpected(s, lf);
    if (s.easyFix || hand) ensureHandles();
    const auto &p = s.placement;
    const bool handles = (s.easyFix || hand) && mHandles.size() == mExpected.size();
    char buf[200];
    std::snprintf(buf, sizeof(buf), "|%d,%d,%d|%s|%llu|%d", p.origin.x, p.origin.y, p.origin.z, layerKey(p).c_str(),
                  static_cast<unsigned long long>(handles && mHandlesFrom ? mHandlesFrom->serial() : 0), int(handles));
    const std::string key = mExpectedKey + buf;
    if (mEasyPlanned && key == mEasyKey) return;
    auto plan = std::make_shared<game::easy::Plan>();
    plan->structure = lf.structure;
    plan->placement = p;
    plan->expected = mExpected;
    if (handles) {
      plan->handles = mHandles;
      // 改方向只用朝向对得上的：投影里的状态名和游戏的不一样（旧文件）时那一种是猜的，不拿它去改
      if (auto pal = game::server::palette())
        for (std::size_t i = 0; i < plan->handles.size(); i++) {
          if (!plan->handles[i]) continue;
          const auto got = pal->specOf(plan->handles[i]);
          bool ok = got.has_value();
          for (const auto &[key, value] : mExpected[i].states) {
            if (!ok) break;
            if (!schematic::easy::isTurnState(key)) continue;
            const auto it = got->states.find(key);
            ok = it != got->states.end() && it->second == value;
          }
          if (!ok) plan->handles[i] = 0;
        }
    }
    game::easy::setPlan(std::move(plan));
    mEasyKey = key;
    mEasyPlanned = true;
  }

  /**
   * Overlay image of an item or a block as the inventory shows it, or the side of the block it is for; loads a few new
   * ones per frame so the first frames stay smooth.
   */
  std::string iconFor(const std::string &name, const std::string &block = {}) {
    const auto now = std::chrono::steady_clock::now();
    if (now - mIconMissesAt > std::chrono::seconds(30)) { // forget misses: the textures may have loaded since
      std::erase_if(mIcons, [](const auto &kv) { return kv.second.empty(); });
      mIconMissesAt = now;
    }
    if (auto it = mIcons.find(name); it != mIcons.end()) return it->second;
    if (mIconBudget <= 0) return {};
    mIconBudget--;
    std::string id;
    if (mUi == Ui::Own) { // the launcher's drawing only knows the blocks' sides
      id = game::itemIcon(name);
      if (id.empty() && !block.empty()) id = game::itemIcon(block);
    }
    if (id.empty()) id = game::blockIcon(block.empty() ? name : block);
    return mIcons[name] = id;
  }

  static void image(std::vector<DrawCommand> &out, float x, float y, float size, const std::string &id) {
    DrawCommand c;
    c.type = DrawCommandType::Image;
    c.x = x;
    c.y = y;
    c.w = size;
    c.h = size;
    c.color = kWhite;
    c.imageId = id;
    out.push_back(std::move(c));
  }

  static std::string stateText(const schematic::StateValue &v) {
    if (auto i = std::get_if<std::int32_t>(&v)) return std::to_string(*i);
    return std::get<std::string>(v);
  }

  /** Whether nothing grows under this block of the world: a full one that lets no light through. */
  bool covers(const game::BlockInfo *b) {
    const auto [it, fresh] = mCovers.try_emplace(b, false);
    if (fresh) {
      const schematic::BlockSpec spec{b->name, b->states};
      it->second = render::fillOf(spec) == render::Fill::Full;
    }
    return it->second;
  }

  /** Whether the block may be a plant that grew into a place the projection has empty or under water: grewIn() tells. */
  [[nodiscard]] bool mayHaveGrown(const schematic::BlockSpec &want, const game::BlockInfo &have) const {
    return (want.isAir() || schematic::isLiquidSource(want)) && schematic::canHaveGrown(have.name, mExpected);
  }

  /** Whether a plant the projection has near this place of the world grew there by itself. */
  [[nodiscard]] bool grewIn(const schematic::Placement &p, const schematic::McStructure &st, int x, int y, int z,
                            std::string_view actual) const {
    return schematic::grewThere(actual, [&](int dx, int dy, int dz) -> const schematic::BlockSpec * {
      const int i = schematic::paletteAt(p, st, x + dx, y + dy, z + dz, true);
      return i >= 0 && std::size_t(i) < mExpected.size() ? &mExpected[std::size_t(i)] : nullptr;
    });
  }

  /** The error list's word for a cell with the right block in it that is not quite as it should be. */
  const char *stepWord(const game::server::ErrorCell &c) const {
    if (c.palette < 0 || std::size_t(c.palette) >= mExpected.size()) return "方向不对";
    switch (schematic::stepLeft(mExpected[std::size_t(c.palette)].name, game::server::blockName(c.have))) {
    case schematic::Step::Hoe: return "没锄";
    case schematic::Step::Shovel: return "没铲";
    case schematic::Step::Grass: return "没长草";
    case schematic::Step::Oxidise: return "没氧化";
    case schematic::Step::None: break;
    }
    return "方向不对";
  }

  /** 「应该朝北、3 档，现在朝南、1 档」: what of the block's direction and states is not as the projection has it. */
  std::string stateDifference(const schematic::BlockSpec &want, const game::BlockInfo &have) const {
    schematic::BlockSpec now;
    now.name = have.name, now.states = have.states;
    std::string should, is;
    const auto add = [](std::string &to, const std::string &words) {
      to += !to.empty() ? "、" : static_cast<unsigned char>(words.front()) < 0x80 ? " " : "";
      to += words;
    };
    for (const auto &k : schematic::wrongStates(want, have.states)) {
      const auto a = schematic::stateWords(want, k), b = schematic::stateWords(now, k);
      const bool worded = a && b && !a->empty() && !b->empty() && *a != *b;
      add(should, worded ? *a : k + "=" + stateText(want.states.at(k)));
      add(is, worded ? *b : k + "=" + stateText(have.states.at(k)));
    }
    switch (schematic::stepLeft(want.name, have.name)) {
    case schematic::Step::Hoe: return "已经是" + shortName(have.name) + "：用锄头锄一下";
    case schematic::Step::Shovel: return "已经是" + shortName(have.name) + "：用铲子点一下";
    case schematic::Step::Grass: return "现在是" + shortName(have.name) + "：等旁边的草长过来，或者换成" + shortName(want.name);
    case schematic::Step::Oxidise: return "现在是" + shortName(have.name) + "：还会自己氧化，等着就行";
    case schematic::Step::None: break;
    }
    if (should.empty()) // the two daylight detectors
      return "模式不对：应该是" + shortName(want.name) + "，现在是" + shortName(have.name) + "，点一下就换";
    return "方向/状态不对：应该" + should + "，现在" + is;
  }

  /** At most maxBytes, cut on a UTF-8 character boundary. */
  static std::string clip(std::string s, std::size_t maxBytes) {
    if (s.size() <= maxBytes) return s;
    std::size_t n = maxBytes - 3;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) n--;
    return s.substr(0, n) + "…";
  }

  std::string shortName(const std::string &n) const { return schematic::displayName(n, mSettings.chineseNames); }

  /** What only a block's data tells: where a shulker box opens to, where a head looks, a note's pitch, a pot's plant, the
   *  one thing in a frame, a jukebox, a lectern… */
  static std::string onlyInData(const schematic::BlockSpec &want, const schematic::McStructure *st, std::size_t cell, bool chinese) {
    if (want.turn >= 0) return (want.name.ends_with("shulker_box") ? "开口" : "脸") + schematic::turnWords(want);
    if (!st) return {};
    const auto it = st->blockExtras.find(cell);
    if (it == st->blockExtras.end()) return {};
    const auto &extra = it->second;
    if (extra.note >= 0) return "音高 " + std::to_string(extra.note) + "（新放的要点 " + std::to_string(extra.note) + " 下）";
    const auto first = [&] { return schematic::displayName(extra.items.front().first, chinese); };
    if (want.name == "minecraft:flower_pot" && !extra.items.empty()) return "种着" + first();
    if (want.name == "minecraft:frame" || want.name == "minecraft:glow_frame") {
      if (extra.framed.empty()) return {};
      const auto side = want.states.find("facing_direction");
      const auto *face = side == want.states.end() ? nullptr : std::get_if<std::int32_t>(&side->second);
      // Each tap turns it an eighth; how one on the floor lies depends on where the player stood.
      const bool wall = face && *face >= 2;
      return "框里是" + schematic::displayName(extra.framed, chinese) +
             (wall && extra.spin ? "（放上后再点 " + std::to_string(extra.spin) + " 下）" : "");
    }
    if (extra.slots.empty() && !extra.items.empty()) return "里面是" + first();
    return {};
  }

  /** The structure cell under the crosshair: what goes there, its texture, and what the world has. */
  static constexpr float kTargetTop = 124;   // below the game's top buttons
  static constexpr float kTargetWidth = 340; // at least

  /**
   * What is wrong with the block looked at though it is the right one: its colour, the way it opens… (schematic/DataDiff.h).
   * Asked of the server (single player), which answers a tick or two later; null: nothing, or not known.
   */
  std::shared_ptr<const schematic::DataDiff> dataWrongAt(const LoadedFile &lf, const schematic::Placement &p,
                                                         const schematic::BlockSpec &want, const render::Cell &at, std::size_t cell) {
    const auto &st = *lf.structure;
    const auto extra = st.blockExtras.find(cell);
    if (!schematic::hasData(want, extra == st.blockExtras.end() ? nullptr : &extra->second) || !game::server::inLocalWorld())
      return nullptr;
    const std::string key = mExpectedKey + "|" + std::to_string(at.x) + "," + std::to_string(at.y) + "," + std::to_string(at.z) + "|" +
                            std::to_string(p.origin.x) + "," + std::to_string(p.origin.y) + "," + std::to_string(p.origin.z);
    if (!mDataAsk || mDataKey != key || mDataAsk->structure != lf.structure) {
      auto ask = std::make_shared<game::server::DataAsk>();
      ask->structure = lf.structure;
      ask->placement = p;
      ask->want = want;
      ask->x = at.x, ask->y = at.y, ask->z = at.z;
      mDataAsk = std::move(ask);
      mDataKey = key;
    }
    mDataWanted = true;
    game::server::askData(mDataAsk);
    return game::server::dataSeen(mDataAsk.get());
  }

  /** No such cell is looked at any more. */
  void forgetDataAsk() {
    if (!mDataAsk) return;
    mDataAsk.reset();
    game::server::askData(nullptr);
  }

  /** The block looked at: what belongs there and what is there. In the middle, or wherever the status panel (up to left)
   *  and the preview (from right on) leave room for it. Returns where it ends. */
  float drawTarget(std::vector<DrawCommand> &out, const Settings &s, const LoadedFile &lf,
                   const game::CameraState &cam, float W, float left, float right) {
    const auto &st = *lf.structure;
    const auto &p = s.placement;
    const auto fp = schematic::footprint(st.size, p.transform.rot);
    const auto &o = p.origin;
    const auto snap = game::blockSnapshot(), nearSnap = game::nearSnapshot();
    const auto readAt = [&](int x, int y, int z) {
      return game::seenIn({nearSnap.get(), snap.get(), mFarRead.blocks.get()}, game::packPos(x, y, z));
    };
    const double flip = s.flipForward ? -1.0 : 1.0;
    const auto cells = render::rayCells({cam.position[0], cam.position[1], cam.position[2]},
                                        {cam.forward[0] * flip, cam.forward[1] * flip, cam.forward[2] * flip}, 48.0);
    const schematic::BlockSpec *want = nullptr;
    const game::BlockInfo *have = nullptr;
    render::Cell at{};
    int layer = 0;
    std::optional<std::size_t> cell; // the structure's own cell there
    for (std::size_t i = 1; i < cells.size(); i++) { // skip the cell the eye is in
      const auto &c = cells[i];
      if (c.x < o.x || c.y < o.y || c.z < o.z || c.x >= o.x + fp.x || c.y >= o.y + fp.y || c.z >= o.z + fp.z) continue;
      if (!schematic::layerShown(p, c.y - o.y)) continue;
      auto local = schematic::toLocal(c.x - o.x, c.y - o.y, c.z - o.z, st.size, p.transform);
      if (!local) continue;
      const auto idx = st.at(local->x, local->y, local->z);
      const game::BlockInfo *info = nullptr;
      if (const auto *read = readAt(c.x, c.y, c.z)) info = read;
      bool expects = idx >= 0 && std::size_t(idx) < mExpected.size() && !mExpected[std::size_t(idx)].isAir() &&
                     !mExpected[std::size_t(idx)].isVoid();
      const bool worldSolid = info && !schematic::isReplaceable(info->name, &info->states);
      if (expects && !worldSolid) { // grass that may be there or not, water already there: look on through it
        const auto &here = mExpected[std::size_t(idx)];
        expects = info ? schematic::compareBlock(here, info->name, info->states) != schematic::CellStatus::Correct
                       : !schematic::isWild(here.name) || schematic::isLiquidSource(here);
      }
      // Vines, fire… that are to go: looked at like any other block that is one too many.
      const bool extra = info && !worldSolid && idx >= 0 && std::size_t(idx) < mExpected.size() &&
                         schematic::compareBlock(mExpected[std::size_t(idx)], info->name, info->states) ==
                             schematic::CellStatus::Extra;
      if (!expects && !worldSolid && !extra) continue;
      want = idx >= 0 && std::size_t(idx) < mExpected.size() ? &mExpected[std::size_t(idx)] : nullptr;
      have = info;
      at = c;
      layer = c.y - o.y;
      cell = st.index(local->x, local->y, local->z);
      break;
    }
    if (mEasyPreview) { // 轻松放置开着：说的是它要放的那一格
      const auto &c = mEasyPreview->first;
      want = &mExpected[std::size_t(mEasyPreview->second)];
      have = nullptr;
      if (const auto *read = readAt(c.x, c.y, c.z)) have = read;
      at = {c.x, c.y, c.z};
      layer = c.y - o.y;
      cell.reset();
      if (auto local = schematic::toLocal(c.x - o.x, c.y - o.y, c.z - o.z, st.size, p.transform))
        cell = st.index(local->x, local->y, local->z);
    }
    if (!want && !have) return 0;

    const float most = std::min(W * 0.46f, 640.0f), y0 = kTargetTop;
    const float panelW = std::clamp(right - left - 20, std::min(kTargetWidth, most), most);
    const float x0 = std::max(12.0f, std::min(std::max((W - panelW) / 2, left + 10), right - panelW - 10));
    const auto box = out.size();
    DrawCommand bg;
    bg.type = DrawCommandType::RectFilled;
    bg.x = x0;
    bg.y = y0;
    bg.w = panelW;
    bg.h = 112;
    bg.color = kPanelBg;
    bg.x3 = 10;
    out.push_back(bg);

    const bool wantBlock = want && !want->isAir() && !want->isVoid();
    if (wantBlock)
      if (auto id = iconFor(schematic::shownAs(*want), want->name); !id.empty()) image(out, x0 + 12, y0 + 12, 64, id);
    using schematic::CellStatus;
    auto status = !have  ? CellStatus::Missing
                  : want ? schematic::compareBlock(*want, have->name, have->states)
                         : CellStatus::Extra;
    if (status == CellStatus::WrongState && schematic::stepLeft(want->name, have->name) != schematic::Step::None)
      if (const auto *above = readAt(at.x, at.y + 1, at.z); above && covers(above)) status = CellStatus::Correct;
    const bool grown = want && have && mayHaveGrown(*want, *have) && grewIn(p, st, at.x, at.y, at.z, have->name);
    if (grown) status = CellStatus::Correct;
    std::shared_ptr<const schematic::DataDiff> data;
    if (status == CellStatus::Correct && !grown && wantBlock && cell) data = dataWrongAt(lf, p, *want, at, *cell);
    // The world block's texture on the right when it is something else.
    std::string other;
    if (status == CellStatus::WrongBlock || status == CellStatus::Extra) other = iconFor(have->name);
    const float tx = x0 + 88, textW = panelW - 88 - 12 - (other.empty() ? 0 : 56);
    float y = y0 + 30;
    const auto lines = [&](const std::string &t, std::uint32_t color, float size, float step, std::size_t atMost) {
      const auto parts = ui::wrapText(t, size, textW, atMost);
      for (std::size_t i = 0; i < parts.size(); i++) {
        if (i) y += step;
        text(out, tx, y, parts[i], color, size);
      }
    };
    lines((mEasyPreview ? "轻松放置会放：" : "应放：") + (wantBlock ? shortName(schematic::shownAs(*want)) : std::string("空气")),
          mEasyPreview ? kGreen : kWhite, 22, 26, 2);
    std::vector<std::string> states; // lines of them, none broken in two when it fits in one
    const auto add = [&](const std::string &state) {
      if (!states.empty() && textWidth(states.back() + "  " + state, 15) <= textW) states.back() += "  " + state;
      else states.push_back(state);
    };
    if (wantBlock) {
      if (const auto more = onlyInData(*want, cell ? &st : nullptr, cell.value_or(0), s.chineseNames); !more.empty()) add(more);
      for (const auto &[k, v] : want->states)
        if (schematic::isPlacedState(*want, k)) {
          const auto words = schematic::stateWords(*want, k);
          if (!words) add(k + "=" + stateText(v));
          else if (!words->empty()) add(*words);
        }
    }
    if (states.empty()) states.emplace_back("（没有方向/状态）");
    y += 22;
    if (states.size() > 4) {
      states.resize(4);
      states.back() += "…";
    }
    for (std::size_t i = 0; i < states.size(); i++) {
      if (i) y += 18;
      lines(states[i], kGrey, 15, 18, 2);
    }

    std::string line;
    std::uint32_t color = kGrey;
    if (!have) {
      line = "世界：还没读到";
    } else {
      switch (status) {
      case CellStatus::Correct:
        line = data    ? schematic::dataLine(*want, *data, s.chineseNames)
               : grown ? "✓ " + shortName(have->name) + "是自己长出来的，不算多余"
                       : "✓ 已放对";
        color = data ? kState : kGreen;
        break;
      case CellStatus::Missing:
        if (const int n = schematic::piecesLeft(*want, have->name, have->states))
          line = "还差 " + std::to_string(n) + " 个 " +
                 shortName(schematic::nextItemFor(*want, have->name, have->states).first) + "（已经放了一部分）";
        else line = "还没放";
        color = kCyan;
        break;
      case CellStatus::WrongBlock: line = "✗ 放错了：现在是 " + shortName(have->name), color = kWrong; break;
      case CellStatus::Extra: line = "多余：现在是 " + shortName(have->name) + "，应是空的", color = kExtra; break;
      case CellStatus::WrongState: {
        line = stateDifference(*want, *have);
        color = kState;
        break;
      }
      default: break;
      }
    }
    if (!other.empty()) {
      image(out, x0 + panelW - 56, y0 + 12, 44, other);
      text(out, x0 + panelW - 52, y0 + 74, "现在", kGrey, 14);
    }
    y += 26;
    lines(line, color, 18, 22, 3);
    y += 22;
    text(out, tx, y,
         "坐标 " + std::to_string(at.x) + ", " + std::to_string(at.y) + ", " + std::to_string(at.z) + "   第 " +
             std::to_string(layer) + " 层",
         kGrey, 14);
    const float bottom = y + 12;
    out[box].h = bottom - y0;
    if (cell)
      if (const auto held = schematic::openedAt(st, *cell); !held.slots.empty())
        drawStructureContents(out, s, held, wantBlock ? want->name : std::string(), at, x0, bottom + 8, W, data != nullptr);
    return bottom;
  }

  /**
   * What the structure's container at a cell holds, slot by slot (furnaces, hoppers…) or by item, with the names
   * items were given (a double chest: both halves, as one sees it open); whether the world's container there holds the
   * same, when the container preview read it. saidWrong: the panel above says what is wrong with the block itself.
   */
  void drawStructureContents(std::vector<DrawCommand> &out, const Settings &s, const schematic::Opened &extra,
                             const std::string &block, const render::Cell &at, float x, float y, float W, bool saidWrong) {
    const auto name = [&](const schematic::ItemSlot &sl) {
      return schematic::displayName(sl.id, s.chineseNames) + " ×" + std::to_string(sl.count) +
             (sl.name.empty() ? std::string() : "「" + clip(sl.name, 24) + "」");
    };
    std::vector<HudLine> lines;
    lines.push_back({std::string(extra.both ? "结构里这个大箱子装着（" : "结构里装着（") + std::to_string(extra.slots.size()) +
                         " 格有东西）",
                     kYellow});
    if (extra.slots.size() <= 5) {
      for (const auto &sl : extra.slots) lines.push_back({slotLabel(block, sl.slot) + "：" + name(sl), kWhite});
    } else {
      std::map<std::pair<std::string, std::string>, int> merged; // (item, given name) -> count
      for (const auto &sl : extra.slots) merged[{sl.id, sl.name}] += sl.count;
      std::vector<schematic::ItemSlot> v;
      for (const auto &[k, n] : merged) v.push_back({0, k.first, n, k.second});
      std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.count > b.count; });
      const std::size_t shown = std::min<std::size_t>(v.size(), 10);
      for (std::size_t i = 0; i < shown; i++) lines.push_back({name(v[i]), kWhite});
      if (v.size() > shown) lines.push_back({"还有 " + std::to_string(v.size() - shown) + " 种…", kGrey});
    }
    if (const auto view = game::server::containerView(); view.valid && view.x == at.x && view.y == at.y && view.z == at.z) {
      const bool both = view.slots.size() == 2 * schematic::kChestSlots; // the world's is a double chest
      if (schematic::chestKind(block) && both != extra.both) {
        if (!saidWrong) lines.push_back({both ? "✗ 世界里它和旁边的箱子连成了大箱子，结构里是单个的" : "✗ 世界里它还没和另一半连成大箱子", kWrong});
      }
      else if (schematic::sameContents(view.slots, extra)) lines.push_back({"✓ 世界里这个容器和结构里一样", kGreen});
      else lines.push_back({"✗ 世界里这个容器装的和结构里不一样", kWrong});
    }
    drawLinesBox(out, lines, x, y, 17, false, W);
  }

  /** Returns where it ends. */
  float drawMaterials(std::vector<DrawCommand> &out, const Settings &s, const LoadedFile &lf, float edge, float top,
                      float right, float H) {
    const auto &st = *lf.structure;
    const auto [y0, y1] = schematic::shownLayers(s.placement, st.size.y);
    ensureExpected(s, lf);
    const bool creative = game::server::creativeMode();
    const std::string key = lf.id() + "|" + std::to_string(y0) + "|" + std::to_string(y1) + (creative ? "|c|" : "|") + mExpectedKey;
    if (key != mMatKey) {
      mMatKey = key;
      mMaterials = schematic::countMaterials(st, y0, y1, mReplaced ? &mPalette : nullptr, creative);
      mMatTotal = 0;
      for (const auto &m : mMaterials) mMatTotal += m.count;
    }
    const float lineH = 21, x = edge + 12;
    const int rows = std::clamp(int((H * 0.62f - top) / lineH), 3, 14);
    std::string title = "材料清单";
    if (y0 == y1) title += "（第 " + std::to_string(y0) + " 层）";
    else if (y0 <= y1 && (y0 != 0 || y1 != st.size.y - 1)) title += "（第 " + std::to_string(y0) + "–" + std::to_string(y1) + " 层）";
    title += "  共 " + std::to_string(mMatTotal) + " 个，" + std::to_string(mMaterials.size()) + " 种";
    // What the player carries (survival): enough of an item turns its line green.
    const auto carried = creative ? nullptr : game::server::inventoryCounts();
    auto haveOf = [&](const schematic::MaterialLine &m) -> std::int64_t {
      if (!carried) return 0;
      if (schematic::anyKind(m.name)) { // the file does not tell its colour: any will do
        std::int64_t n = 0;
        for (const auto &[item, count] : *carried) n += schematic::idOf(item) == m.name ? count : 0;
        return n;
      }
      const auto it = carried->find(m.name);
      return it == carried->end() ? 0 : it->second;
    };
    if (carried) {
      std::size_t done = 0;
      for (const auto &m : mMaterials) done += haveOf(m) >= m.count;
      title += "，已收集 " + std::to_string(done) + " 种";
      if (const std::string colours = "（绿：已收集 红：未收集）"; x + textWidth(title + colours, 20) + 12 <= right) title += colours;
    }
    // Survival: what is still to collect first, so a long list hides what is done.
    std::vector<std::size_t> order(mMaterials.size());
    for (std::size_t i = 0; i < order.size(); i++) order[i] = i;
    if (carried)
      std::stable_partition(order.begin(), order.end(),
                            [&](std::size_t i) { return haveOf(mMaterials[i]) < mMaterials[i].count; });
    struct Line {
      const schematic::MaterialLine *m;
      std::string text;
      std::uint32_t color;
    };
    std::vector<Line> list; // two columns of them at most
    float colW[2] = {};
    for (std::size_t i = 0; i < order.size() && i < std::size_t(rows) * 2; i++) {
      const auto &m = mMaterials[order[i]];
      const int stack = schematic::stackSize(m.name);
      std::string line = shortName(m.name) + "  " + schematic::stacksText(m.count, stack);
      const auto have = haveOf(m);
      const bool collected = carried && have >= m.count;
      if (collected) line += "  已收集";
      else if (have > 0) line += "  还差 " + schematic::stacksText(m.count - have, stack);
      if (auto it = mMissingNear.find(m.name); it != mMissingNear.end()) line += "  附近缺 " + std::to_string(it->second);
      // Survival: green collected, red not yet; creative (nothing to collect): yellow where blocks are missing nearby.
      const auto color = carried ? (collected ? kGreen : kRed) : mMissingNear.count(m.name) ? kYellow : kWhite;
      auto &w = colW[i / std::size_t(rows)];
      w = std::max(w, 22 + textWidth(line, 17));
      list.push_back({&m, std::move(line), color});
    }
    if (list.size() > std::size_t(rows) && x + colW[0] + 20 + colW[1] + 12 > right) list.resize(std::size_t(rows)); // no room for two
    const bool two = list.size() > std::size_t(rows);
    const int usedRows = int(std::min(list.size(), std::size_t(rows)));
    const std::size_t more = mMaterials.size() - list.size();
    const auto rest = "……还有 " + std::to_string(more) + " 种" + (carried ? "（已收集的排在后面）" : "") + "（用分层只看一层）";

    DrawCommand bg;
    bg.type = DrawCommandType::RectFilled;
    bg.x = edge;
    bg.y = top;
    bg.w = std::max({textWidth(title, 20), colW[0] + (two ? 20 + colW[1] : 0), more ? textWidth(rest, 16) : 0.0f}) + 24;
    bg.h = 36 + lineH * float(usedRows + (more ? 1 : 0)) + 8;
    bg.color = kPanelBg;
    bg.x3 = 10;
    out.push_back(bg);
    text(out, x, top + 26, title, kCyan, 20);
    for (std::size_t i = 0; i < list.size(); i++) {
      const auto &l = list[i];
      const float lx = i < std::size_t(rows) ? x : x + colW[0] + 20, ly = top + 36 + lineH * float(int(i) % rows + 1) - 4;
      if (auto id = iconFor(l.m->name, l.m->block); !id.empty()) image(out, lx, ly - 15, 18, id);
      text(out, lx + 22, ly, l.text, l.color, 17);
    }
    if (more) text(out, x, top + 36 + lineH * float(usedRows + 1) - 4, rest, kGrey, 16);
    return bg.y + bg.h;
  }

  void drawPreview(std::vector<DrawCommand> &out, const Settings &s, const LoadedFile &lf, double t, float W,
                   float size) {
    const auto &st = *lf.structure;
    const float px = W - size - 24, py = 56;
    DrawCommand bg;
    bg.type = DrawCommandType::RectFilled;
    bg.x = px;
    bg.y = py;
    bg.w = size;
    bg.h = size;
    bg.color = kPanelBg;
    bg.x3 = 10;
    out.push_back(bg);

    const auto fp = schematic::footprint(st.size, s.placement.transform.rot);
    const double radius = 0.5 * std::sqrt(double(fp.x) * fp.x + double(fp.y) * fp.y + double(fp.z) * fp.z);
    const render::Vec3 center{fp.x / 2.0, fp.y / 2.0, fp.z / 2.0};
    const double yaw = std::fmod(t * 25.0, 360.0);
    const double pitch = 30.0;
    const double fov = 40.0;
    const double dist = radius / std::sin(fov * 3.14159265358979 / 360.0) * 1.05;
    const double yr = yaw * 3.14159265358979 / 180.0, pr = pitch * 3.14159265358979 / 180.0;
    // Eye behind the look direction.
    render::Camera cam;
    cam.eye = {center.x + std::sin(yr) * std::cos(pr) * dist, center.y + std::sin(pr) * dist,
               center.z - std::cos(yr) * std::cos(pr) * dist};
    cam.yawDeg = float(yaw);
    cam.pitchDeg = float(pitch);
    cam.fovYDeg = float(fov);
    cam.width = size;
    cam.height = size;
    render::Projector proj(cam);

    auto emit = [&](const render::Vec3 &a, const render::Vec3 &b, std::uint32_t color, float width) {
      if (auto l = proj.segment(a, b)) {
        render::Line2 m{l->x0 + px, l->y0 + py, l->x1 + px, l->y1 + py};
        line(out, m, color, width);
      }
    };
    for (const auto &e : render::boxEdges({0, 0, 0}, {double(fp.x), double(fp.y), double(fp.z)}))
      emit(e[0], e[1], kCyan, 2.0f);

    text(out, px + 12, py + size - 14, "预览（自动旋转）", kGrey, 18);

    // As many lines as there is room for: the ghost blocks drawn with lines leave little.
    static constexpr std::array<std::size_t, 3> kMost{2500, 900, 250};
    const std::size_t budget = out.size() + 40 < kMaxCommands ? kMaxCommands - out.size() - 40 : 0;
    const auto fits = std::find_if(kMost.begin(), kMost.end(), [&](std::size_t n) { return n <= budget; });
    if (fits == kMost.end()) return;
    const std::size_t most = *fits;
    auto &[madeFor, model] = mPreviewModels[std::size_t(fits - kMost.begin())];
    auto p = s.placement;
    p.bottom = std::numeric_limits<int>::min(), p.top = std::numeric_limits<int>::max(); // what is in the file, wherever it is put
    const std::string key = lf.id() + "|" + std::to_string(p.transform.rot) + (p.transform.mirrorX ? "x" : "") +
                            (p.transform.mirrorZ ? "z" : "") + "|" + std::to_string(int(p.layerMode)) + ":" +
                            std::to_string(p.layer);
    if (key != madeFor) {
      madeFor = key;
      std::vector<std::array<int, 3>> cells;
      const auto add = [&](int x, int y, int z) {
        const auto w = schematic::toPlaced(x, y, z, st.size, p.transform);
        cells.push_back({w.x, w.y, w.z});
      };
      for (const auto &c : lf.spread.empty() ? lf.shell : lf.spread)
        if (schematic::layerShown(p, c[1])) add(c[0], c[1], c[2]);
      if (p.layerMode != schematic::LayerMode::All && p.layer >= 0 && p.layer < st.size.y) { // cut open there
        const int every = std::max(1, int(std::ceil(std::sqrt(double(st.size.x) * st.size.z / double(kMaxPreviewCells)))));
        for (int x = 0; x < st.size.x; x += every)
          for (int z = 0; z < st.size.z; z += every)
            if (st.expectsBlock(x, p.layer, z)) add(x, p.layer, z);
      }
      model = render::previewModel(cells, {fp.x, fp.y, fp.z}, [&](int x, int y, int z) {
        const auto c = schematic::toLocal(x, y, z, st.size, p.transform);
        return c && schematic::layerShown(p, c->y) && st.expectsBlock(c->x, c->y, c->z);
      }, most);
    }
    for (const auto &e : model.edges)
      if (e.seenFrom(cam.eye)) emit(e.a, e.b, 0xCCFFFFFFu, 1.0f);
  }
};

} // namespace

PL_REGISTER_MOD(LamiumMod, LamiumMod::instance())
