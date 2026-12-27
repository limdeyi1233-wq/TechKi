// Mod settings and placements, kept in <mod>/config/projection.json.
#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "schematic/Placement.h"

namespace lamium {

struct Settings {
  schematic::Placement placement; // the projection everything works on
  /** The worlds something was put down in, by Placement::world: the name shown for it, and its projection while the shown
   *  one (placement) is another world's. */
  struct World {
    std::string name;
    std::optional<schematic::Placement> placement;
  };
  std::map<std::string, World> worlds;
  /** The projection is about to be moved, or changed to another file, by a player in this world and dimension (empty, -1:
   *  not known): it is of here from now on. If it was in another world, it stays there as it is. */
  void putDown(const std::string &world, const std::string &name, int dimension);
  /** The player came into a world. If its own projection was put away for another world's, they change places: true. */
  bool comeInto(const std::string &world);
  // 多个投影: more projections shown with it (file, place, turn, shown); at most kMaxExtras in a world
  static constexpr std::size_t kMaxExtras = 8;
  std::vector<schematic::Placement> extras;
  bool extrasShown = true;
  // Entities of the structure (by index) put down by Easy Place or the printer, for placedEntitiesFor (the file and
  // placement): not put down again, not drawn.
  std::string placedEntitiesFor;
  std::vector<int> placedEntities;
  std::vector<std::pair<std::string, std::vector<int>>> placedElsewhere; // of placements before, the latest last
  /** The projection is `key` now. `fresh` were put down since the last call, when it still was placedEntitiesFor. True
   *  when a list changed. */
  bool trackEntities(const std::string &key, const std::vector<std::size_t> &fresh);
  // Blocks shown and built as another (by name), for each structure file: in the order made.
  using Replaced = std::vector<std::pair<std::string, std::string>>;
  std::map<std::string, Replaced> replaced;
  const Replaced &replacedIn(const std::string &file) const {
    static const Replaced none;
    const auto it = replaced.find(file);
    return it != replaced.end() ? it->second : none;
  }
  bool preview = true;            // rotating preview panel
  int maxBoxes = 1000;            // block outlines near the camera; the overlay also caps lines at 4096
  int radius = 16;
  bool showAll = true; // 显示范围：完整结构 (read and draw the whole structure; past the read limit the radius)
  float fovY = 70.0f;
  int fovSource = 0; // 0 = automatic (game matrix), 1 = fovY above, 2.. = projection candidate 1..
  float lineWidth = 2.0f;
  // Alignment while the camera reading is being worked out.
  bool fovHorizontal = false;
  bool flipForward = false;
  bool alignTest = false; // box around the block under the player's feet
  bool debugText = false; // the panel's diagnostic lines (camera offsets, hooks, reads…)
  bool showPanel = true;    // status panel, top-left
  bool materials = true;    // bill of materials under the status panel
  bool signText = true;     // the structure's sign text over the projection's signs
  bool entities = true;     // the structure's entities (mobs, minecarts…) as named boxes on the projection
  bool showTarget = true;   // panel about the cell under the crosshair
  int ghostStyle = 1;        // missing blocks: 0 outlines, 1 see-through textured blocks
  int ghostDetail = 0;       // texture pieces per face side (1, 2, 4 or 16); 0 = by distance
  float ghostAlpha = 0.55f;  // opacity of the textured blocks
  bool ghostBlue = true;     // textured blocks tinted light blue, no outlines (as Java's projection mods)
  int gl3dLag = 0;           // 3D: draw with the camera of this many frames back
  bool gl3d = true;          // draw the textured blocks with OpenGL in the game's frame (falls back to the overlay)
  bool gl3dSmooth = true;    // 3D: multisampled edges and mipmapped textures
  bool locked = false;      // position, turn, mirrors and file are fixed until unlocked
  bool chineseNames = true; // block names in Chinese (else game ids)
  bool errorAlert = false;  // 报错模式: say so on screen when a block goes in wrong
  bool errorList = false;   // 错误列表: the whole structure checked on the server, the nearest problems listed
  bool errorListExtra = false; // list blocks where the structure has air too
  bool hotReload = true;    // pick up new structure files, and reload the shown one when it changes on disk
  // Waypoints.
  bool waypoints = true;      // draw them in the world
  bool deathPoints = true;    // add one where the player dies (single player / hosted worlds)
  bool deathTemporary = true; // a death point goes away once reached
  // Info HUD.
  bool infoHud = false;
  int hudCorner = 0;        // 0 top left (under the status panel), 1 top right, 2 left middle
  int hudSize = 20;         // text size
  bool hudCoords = true, hudScaled = true, hudChunk = true, hudFacing = true, hudSpeed = false, hudTarget = true,
       hudLight = true, hudFps = true, hudClock = false, hudTps = false;
  // Player helpers.
  bool nightVision = false;   // the world lit as with the night vision effect (the UI unchanged)
  int nightStrength = 100;    // 0..100
  bool villages = false;       // 村庄：范围、中心（单人或本机开的世界）
  bool villageLinks = true;    // 村民到认领的床、钟、工作方块的连线
  bool villageGolem = true;    // 铁傀儡生成区和条件
  bool entityBoxes = false;    // 实体碰撞箱
  int entityBoxRange = 32;     // 多远以内的
  bool entityBoxThrough = false; // 隔着方块也显示（单人或本机开的世界）
  bool chunkBorders = false;   // the chunk edges painted on the terrain within 48 blocks, like the shader pack
  bool redstonePower = false;  // the power of the redstone parts around the player, as numbers on them
  int redstoneRadius = 12;     // blocks around the player
  bool redstoneHideZero = false; // leave out the parts without power
  bool shapes = true;          // draw the player's shapes (menu 「形状」)
  bool autoSprint = false;     // keep sprint held (the game still decides: moving forward, food)
  bool edgeGuard = false;      // sneak at block edges so the player does not walk off
  int edgeMargin = 15;         // how far the body stays over the block, in 1/100 block
  int useTicks = 4;            // auto use: a right click every this many ticks (the switch itself is never saved)
  int attackTicks = 10;        // auto attack: a click every this many ticks (the switch itself is never saved)
  bool toolSwitch = false;     // best tool from the hotbar into the hand when a block is started (single player)
  bool noBreakCooldown = false; // no wait between broken blocks
  bool toolGuard = false;      // a nearly broken tool leaves the hand (single player)
  int toolGuardLeft = 3;       // ... at this much durability left
  bool autoElytra = false;     // a fresh elytra on when the worn one is about to break
  int autoElytraDurability = 10; // ... at this much left (0: put one on whenever the chest isn't an elytra)
  bool containerPreview = false; // what the chest / furnace under the crosshair holds (single player)
  bool shulkerTip = true;      // shulker box tooltips tell everything inside
  bool shulkerGrid = true;     // ... of a tapped one as pictures in their places; off: always a list of names
  bool restock = false;       // refill the hand from the inventory when its stack runs out (single player)
  // 灵魂出窍（/fc）
  bool soul = true;            // take /fc (off: /fc goes to the server as usual)
  float soulSpeed = 8;         // blocks per second (also /fc speed N)
  int soulMaxDistance = 64;    // how far from the body
  bool soulRestoreLook = true; // look where you looked before, once back
  bool soulFlyBack = true;     // fly back to the body (off: jump back at once)
  bool soulSeeBody = true;     // see the body in first person while out
  bool soulHideHand = true;    // no hand while out
  bool soulHideHud = false;    // no HUD at all while out
  bool soulLeaveOnHit = true;  // back to the body when it is hit
  bool showExtra = false;   // mark blocks where the structure wants air (often just terrain)
  // Automatic placing (single-player / worlds hosted on this device).
  bool autoSelect = false;  // C: hold the item for the missing block under the crosshair
  bool printer = false;     // B: place missing blocks within reach with items from the inventory
  int printerSpeed = 20;    // blocks per second
  bool printerHand = true;  // the printer taps like the player (arm, sound, one at a time); off: blocks set directly
  float reach = 4.5f;       // printer reach from the eye, blocks
  bool pasteAir = false;    // A: also clear cells the structure keeps empty
  // Easy place (single player and servers): a tap on a missing projection cell puts its block there.
  bool easyPlace = false;
  bool easyProtect = true;  // stop placements that do not match the projection
  bool easyFix = true;      // single player: turn placed blocks the projection's way
  bool easyAir = true;      // place in mid-air when nothing is next to the cell
  bool quietObservers = false; // while easy place or the printer is on, observers in the projection give no signal
  bool noInteract = true;   // standing: a block in hand goes against furnaces, chests… instead of opening them
  bool easyPick = true;     // put the item the cell under the crosshair needs in the hand, then place it
  int placeRestrict = 0;     // 放置限制：0 关、1 同一平面、2 直线、3 同一列、4 同一面
  // 保存选区: two corners (both inside the box), drawn as a box; the file name it is saved as
  int selX1 = 0, selY1 = 0, selZ1 = 0, selX2 = 0, selY2 = 0, selZ2 = 0;
  std::string selWorld;  // the world they are in, as Placement::world; "": not known
  int selDimension = -1; // -1: not known
  bool selShow = false; // turned on when a corner is set
  std::string saveName = "选区";
  int saveFormat = 0; // 0 .sgpk (one file, any size), 1 .mcstructure (a folder of files past 256x256x256)
  bool hopperCounter = false; // 漏斗计数器: the panel
  bool easyAuto = true;       // Easy Place: a missing cell under the crosshair is placed without a tap
  bool easyAttachLast = true; // Easy Place: torches, buttons… wait until the block they hang on is placed
  bool easyLook = true;     // Easy Place: the cell is looked for along the view (the screen's middle), not the tap
  bool easyNear = true;     // Easy Place: a missing cell next to the crosshair ray counts too (touch aims loosely)
  int easyRate = 20;        // blocks per second while the place button is held (5 = the game's own pace)
  // TechKi's own screen drawing (menu, floating ball, switches, HUD) instead of the launcher's overlay and module list.
  bool ownUi = true;
  bool moduleOn = true;                                 // 总开关
  bool showSwitch = true, showSweep = true, showMat = true; // the on-screen 投影 / 扫放 / 材料 switches
  bool switchOn = true, sweepOn = false, matOn = false;     // ... lit
  bool screenButtons = false;            // the 投影 / 扫放 / 材料 buttons on the screen too (else only in the menu)
  float panelScale = 1, ballScale = 1;   // the menu's and the floating ball's size (1: as picked for the screen)
  bool menuAll = false;   // the menu lists the rarely used settings too
  bool menuHints = false; // every setting's notes shown (else only the one just touched)
  bool hideInMenus = true;               // a chest, the inventory, the pause menu… open: TechKi's panels hide meanwhile
  // Where the floating buttons are: their centres as fractions of the screen.
  float ballX = 0.05f, ballY = 0.3f, switchX = 0.94f, switchY = 0.34f, sweepX = 0.94f, sweepY = 0.44f,
        matX = 0.94f, matY = 0.54f;
};

Settings loadSettings(const std::filesystem::path &file);
bool saveSettings(const std::filesystem::path &file, const Settings &s);

} // namespace lamium
