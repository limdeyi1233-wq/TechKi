// Places blocks and changes the held item through the game's own server objects. Works in single-player
// and in worlds hosted on this device, where the server runs in the same process: hooks
// ServerPlayer::normalTick and does its work on the server thread, after the player's tick.
#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "game/BlockTag.h"
#include "game/CameraProbe.h"
#include "game/VillageLogic.h"
#include "schematic/Chests.h"
#include "schematic/EasyPlace.h"
#include "schematic/DataDiff.h"
#include "schematic/McStructure.h"
#include "schematic/PaletteIndex.h"
#include "schematic/Placement.h"
#include "schematic/Verify.h"

namespace lamium::game::server {

/** Worker thread, repeatedly until it returns true (hooked, or given up: see statusLine). */
bool install(std::string &status);

struct PlaceOp {
  int x = 0, y = 0, z = 0;
  std::uintptr_t block = 0; // the game's Block, from palette()
  bool extra = false;       // the second layer: the water of a waterlogged block
  bool update = false;      // paste with neighbour updates (water that the game turns into a bubble column)
  bool wet = false;         // paste: what the second layer there holds has an op of its own; else it is emptied
  std::uint8_t tries = 0;   // paste: how often the game has refused it though its chunk is loaded
  std::uint32_t data = 0;   // paste: 1 + index of its block entity in the list startPaste got; 0 = none
};

/**
 * A block entity from the structure (container contents with names and enchantments, sign text, bed colour…),
 * loaded into the game's own once the block is in: the game reads it as it reads its save files.
 */
struct BlockData {
  std::shared_ptr<const std::string> nbt; // schematic::BlockExtra::nbt
  bool paired = false;                    // a double chest's half
  bool lead = false;                      // whose slots come first
  int pairX = 0, pairZ = 0;               // the other half, in the world
  std::int8_t facing = -1;                // a shulker box: the face it opens to (0 down … 5 east), in the world
  std::optional<float> yaw;               // a head: its Rotation, in the world
  [[nodiscard]] explicit operator bool() const { return nbt || facing >= 0 || yaw; }
  /** Nothing the player would have to own, only the way a head looks: loaded in survival too. */
  [[nodiscard]] bool onlyTurns() const { return yaw.has_value(); }
};

/** The block entity of the structure at world cell x, y, z as placed; empty when it has none. `alone`: the block goes in
 *  without the ones around it, so a piston is not out: there would be no arm in front of it. */
BlockData blockDataAt(const schematic::McStructure &st, const schematic::Placement &p, int x, int y, int z, bool alone);

/** Whether the game's functions for loading block entities checked out (false until the server side installed). */
bool canLoadBlockData();

struct PrintOp {
  PlaceOp place;
  std::string item; // "minecraft:stone": taken from the inventory; with the number of its kind (ItemKinds.h)
  int count = 1;    // a double slab takes two
  bool hasCompanion = false;
  PlaceOp companion; // upper half of a door / tall plant, head of a bed: placed with it, no item taken
  bool fix = false;  // a rail turned the wrong way: set it again, no item taken
  bool keep = false; // the item is needed but not used up (flint and steel for fire)
  BlockData data;    // creative: loaded into the block once it is down
  BlockData companionData{}; // and into the companion: a bed is drawn in the colour of its head
  std::uintptr_t from = 0; // the block there now, a part of this one: it may be replaced (`count` more make it whole)
  schematic::easy::Leans leans{}; // what must be beside it, or it drops off again: it waits for that
  bool waits = false;             // that was not there yet when the plan was made (for the status line)
};

/** The game's blocks by name and states; null until a local world was entered and read (worker thread). */
using Blocks = std::shared_ptr<const schematic::PaletteIndex>;
Blocks palette();

/** Worker thread, every frame: reads the game's block list once the server side has found it. */
void workerUpdate();

/**
 * Worker thread, about once a second: which world is open, looked up from `read` on ("" when none or unknown). It must
 * differ each time a world is opened, the same one too. After the player comes in, or the game was paused, nothing is
 * done until this has been told anew: a paste, its undo list and the hopper counters go on only in the world they were
 * started in, and the game makes its blocks anew whenever it opens one.
 */
void setWorld(const std::string &world, std::chrono::steady_clock::time_point read);

/**
 * A: places every op, a few thousand per tick, retrying ones in chunks that are not loaded yet; one the game refuses
 * where the chunk is loaded is given up after a few tries. An op with data gets that block entity right after its block
 * (also when the block was there already). from: the palette() the ops' blocks are of. False, and nothing is begun, when
 * it is no longer the one of the world being played: another was entered since, and those blocks are gone.
 */
bool startPaste(const Blocks &from, std::vector<PlaceOp> ops, std::vector<BlockData> data = {});
void stopPaste();

/**
 * Puts back what the last paste changed (the blocks there before, newest first; a paste still going stops first).
 * Pressed again: the paste before it. Contents of containers that were there are not brought back.
 */
void undoPaste();

/** Pastes that can be undone (this world, this dimension); of the last one: how much it changed, and whether that was too much to keep whole. */
struct UndoInfo {
  std::size_t pastes = 0, blocks = 0;
  bool partial = false;
};
UndoInfo undoInfo();
/** Whether an undo is going on: stopped, what is left of it can be undone another time. */
bool undoing();

/** The local server's ticks per second and the server thread's busy time per tick (single player). */
struct TickStats {
  bool valid = false;  // a tick in the last two seconds
  double tps = 0;      // over about the last second
  double mspt = 0;     // server thread CPU time per tick, ms
  double msptMax = 0;  // the slowest tick of those
};
TickStats tickStats();

/** B: places planned cells near the player with items from the inventory. */
void setPrinter(bool on, int blocksPerSecond);
/**
 * from: as for startPaste (a plan of blocks that are gone is dropped). dimension: the one the cells are in (-1: any),
 * for setPrinterEntities' too; nothing is placed while the player is in another.
 */
void setPrinterPlan(const Blocks &from, std::vector<PrintOp> ops, int dimension);
void clearPrinterPlan();

/**
 * B, entities: a minecart, armour stand or end crystal the printer puts down as the player would, by using the item on
 * the top of block x, y, z (the rail; the block under a stand).
 */
struct EntityPrintOp {
  int x = 0, y = 0, z = 0;
  bool onRail = false;
  std::string item;      // "minecraft:hopper_minecart"
  std::size_t index = 0; // the entity in the structure: reported by takePrintedEntities once it is down
};
/** Nearest first. key names the structure and placement: when it changes, what was put down is forgotten. */
void setPrinterEntities(std::string key, std::vector<EntityPrintOp> ops);
/** The entities the printer put down since the last call (EntityPrintOp::index). */
std::vector<std::size_t> takePrintedEntities();

/** C: puts this item in the hand (from the hotbar, or swapped in from the inventory) when it changes. */
void setAutoSelect(bool on);
void setWantedItem(const std::string &item);
/** Puts item in the hand once (the printer's hand mode), whether auto select is on or not. */
void requestSelect(const std::string &item);

/**
 * Single player: keeps these items (most wanted first) in the hotbar so the client can switch to them at once: each
 * missing one comes from the backpack (creative: is given) into an empty slot, or one holding something of `building`
 * (the structure's items, by id) that is not wanted now, out of the hand longest, or else wanted clearly less than it. Tools
 * and the hand's slot stay. Empty: off.
 */
void setHotbarStock(std::vector<std::string> items, std::shared_ptr<const std::unordered_set<std::string>> building);
/** How many items setHotbarStock put in the hotbar so far. */
std::uint64_t hotbarStocked();
/**
 * Single player: whether the client may switch straight to hotbar slot `slot` for `item`. False while the server
 * side has just changed that slot (stocked, fetched: the client has not been told yet) or holds something else
 * there, so the click would put down the server's item, not the one the client sees.
 */
bool hotbarSlotAgrees(int slot, const std::string &item);
/**
 * The client just clicked with what is in this hotbar slot, or is about to. Single player: for a few ticks, until the
 * server has had the click, nothing else is put into the slot, or the server would find another item there and refuse
 * it.
 */
void hotbarSlotUsed(int slot);

/** Where a Player keeps its hotbar: found on the server player, and the client player is the same class. */
struct HotbarLayout {
  std::size_t supplies = 0, selected = 0, container = 0, invField = 0, vec = 0, stride = 0;
  std::uintptr_t invVt = 0, stackVt = 0;
};
std::optional<HotbarLayout> hotbarLayout();

/** For the two below where nothing of the server side is on (install not called): looks at the code of this BlockSource. */
void learnSource(std::uintptr_t source);
/**
 * The lowest y of the world a BlockSource (the client's or the server's) reads, and the one above its highest. Null when not
 * known: another class, or this game version's code looks otherwise. On a thread that may read the source.
 */
std::optional<std::pair<int, int>> heightOf(std::uintptr_t source);
/** Whether it has the chunk (x, z: of the chunk) loaded, true when not known. Where it has none, getBlock answers air. */
bool chunkLoaded(std::uintptr_t source, int x, int z);
/**
 * 联机（没有本机的服务器玩家）：从客户端玩家读出快捷栏的布局（同一个类），客户端线程调；已经有了直接 true。
 * 读不出时 5 秒内不再试。
 */
bool learnHotbarLayout(void *clientPlayer);
/**
 * Single player, from the client thread: the server player's selected hotbar slot, set at once so the click the
 * client sends next uses the same slot (the client player's was set by the caller).
 */
bool setServerSelected(int slot);

/** Refills the hand when its stack runs out (survival): from the inventory; on someone else's server by going to another hotbar slot. */
void setRestock(bool on);

struct Restocked {
  std::string item; // "minecraft:stone"
  int count = 0;
  int from = -1;    // slot it came from: 0-8 the hotbar, 9-35 the backpack
  enum class How : std::uint8_t {
    Moved,      // into the hand
    Switched,   // someone else's server: the hand went to that slot
    InBackpack, // there, but only `count` in the backpack are left: the player has to fetch them
  } how = How::Moved;
};
/** The last refill, once; nullopt if none since the last call. */
std::optional<Restocked> takeRestocked();

/** Item name -> how many the player carries (the 36 slots), read every half second; null until read. */
using InventoryCounts = std::unordered_map<std::string, int>;
std::shared_ptr<const InventoryCounts> inventoryCounts();
/**
 * Whether the item can come to the hand: survival, one is in the 36 slots (not inside a box), read four times a second;
 * creative, this game has it at all. nullopt: not read lately (on a server).
 */
std::optional<bool> carries(const std::string &item);

/** Whether the player is in creative mode (as of the last server tick). */
bool creativeMode();

/** The local player as the server sees it (single player / hosted worlds), read about once a second. */
struct PlayerInfo {
  bool valid = false;  // a server tick read it lately
  int dimension = -1;  // 0 overworld, 1 nether, 2 the end, -1 unknown
  bool died = false;   // the player has a last death position
  int deathX = 0, deathY = 0, deathZ = 0;
  int deathDimension = -1;
};
PlayerInfo playerInfo();

/**
 * Easy place (single player / hosted worlds): the player just placed a block at op's position by hand; once it is
 * there and is the same kind of block as op.block turned another way (by where the player looked), it gets
 * op.block's facing, axis, half and the like. Watched for two seconds. In creative mode, data (a chest's contents…)
 * goes into it once it is that block. turn false: only that, the block is not turned.
 */
void fixPlaced(const PlaceOp &op, BlockData data = {}, bool turn = true);
/** Blocks turned by fixPlaced so far. */
std::uint64_t fixesDone();

/** Whether any feature is wanted: the server side only looks for the game objects then. */
void setActive(bool active);

/** Whether the local server ticked in the last two seconds. */
bool inLocalWorld();
/** Whether this player, on the server side of this game, is the one who plays on this device (not a friend or a bot). */
bool isOwnPlayer(const void *player);
/** Whether this BlockSource is one of the dimension that player is in, on the server side, as of the last tick. */
bool inOwnDimension(const void *source);

/** One or two short lines for the overlay. */
std::vector<std::string> statusLines();

/**
 * Tools (survival): when the player starts breaking a block, the hotbar's fastest right tool for it goes into
 * the hand; a tool with `guardLeft` durability or less leaves the hand (for a fresh one of it, an empty slot, or
 * into the backpack) so it does not break.
 */
void setTools(bool autoSwitch, bool guard, int guardLeft);
/**
 * No break cooldown: the wait the game puts after each broken block (GameMode's destroy delay) is set to zero,
 * for this client's GameMode and, in single player, the server's. On other servers the server may still wait.
 */
void setNoBreakCooldown(bool on);
std::string cooldownStatus();
/** Why those of these that are on cannot work in this game: a line each; none when they can. */
std::vector<std::string> problems(bool tools, bool cooldown, bool elytra);
/**
 * Auto elytra (survival; single player / hosted worlds): a worn elytra with `durability` or less left is traded
 * for the inventory's freshest one; at 0, an elytra goes on whenever the chest slot holds something else.
 */
void setAutoElytra(bool on, int durability);
std::string elytraStatus();
/** One line for the overlay: what the tools did last. */
std::string toolStatus();
/** The last tool change, once. */
std::optional<std::string> takeToolNote();

/** Container preview: what the block the crosshair points at holds (chest, furnace, barrel, hopper…). */
struct ContainerView {
  bool valid = false;
  std::string block; // "minecraft:chest"
  int x = 0, y = 0, z = 0;
  std::vector<std::pair<std::string, int>> slots; // per slot: item ("" empty), count
  bool loot = false; // nobody has opened it yet: only then the game fills it
};
void setContainerPreview(bool on);
ContainerView containerView();

/** Comparators' output signal (single player): the cells to read (from the redstone display), what was read. */
struct ComparatorReading {
  int x = 0, y = 0, z = 0;
  int signal = 0;
};
void watchComparators(std::vector<ComparatorReading> cells);
/** A new list only when a signal changed; null when none is read (off, another world, this version not known). */
std::shared_ptr<const std::vector<ComparatorReading>> comparatorReadings();

struct HandInfo {
  bool valid = false;
  std::string item;
  int left = -1, max = 0; // durability left (below 0: none, or not known yet)
};

/**
 * Error list (single player): the whole structure checked against the world on the server, a slice every tick,
 * over and over. Cells in chunks that are not loaded are counted, not checked.
 */
struct ErrorScan {
  std::shared_ptr<const schematic::McStructure> structure;
  schematic::Placement placement;
  std::shared_ptr<const std::vector<schematic::BlockSpec>> expected; // the palette as placed (turned, replaced)
  std::shared_ptr<const std::vector<std::uintptr_t>> handles;        // the game's Block for each (0: not known)
  bool listExtra = false; // list blocks where the structure has air (always counted)
  bool client = false;    // someone else's server: goes through what the client sees (seenFrame); handles may be empty
};
void setErrorScan(std::shared_ptr<const ErrorScan> scan); // null: off

struct ErrorCell {
  int x = 0, y = 0, z = 0;
  schematic::CellStatus status = schematic::CellStatus::Missing;
  std::int32_t palette = -1;  // what the structure wants there
  std::uintptr_t have = 0;    // the game's Block there now
  std::int32_t water = -1;    // the water it wants in that block (-1: none)
  bool dry = false;           // Missing: the block is there, the water in it is not
  std::shared_ptr<const schematic::DataDiff> data = {}; // WrongState: the block is right, what its block entity has is not
};
struct ErrorReport {
  const ErrorScan *scan = nullptr; // what it is for
  bool done = false;               // a whole pass (else the first one, still going)
  std::uint64_t startTick = 0;     // the server tick the pass started
  std::size_t checked = 0, total = 0; // cells of the structure checked in this pass, all of them
  std::size_t scanned = 0;            // cells gone through in this pass (air and unloaded ones too)
  std::size_t missing = 0, wrongBlock = 0, wrongState = 0, extra = 0, unloaded = 0;
  std::vector<ErrorCell> cells; // at most 100000
};
std::shared_ptr<const ErrorReport> errorReport();
/**
 * The cells the list shows, read again every tick: placing the right block takes one out at once, without waiting
 * for the next pass. For scan only (another scan's cells are not read).
 */
void watchErrors(const ErrorScan *scan, std::vector<ErrorCell> cells);
struct ErrorLive {
  const ErrorScan *scan = nullptr;
  std::uint64_t tick = 0;       // the server tick they were read
  std::vector<ErrorCell> cells; // the watched cells now: status Correct when fixed, Unknown when not known
};
std::shared_ptr<const ErrorLive> errorLive();
/**
 * The cell the player looks at (single player): where the block is right, whether what only its block entity tells is
 * too (schematic/DataDiff.h). Read at once and then five times a second, until another one is asked for.
 */
struct DataAsk {
  std::shared_ptr<const schematic::McStructure> structure;
  schematic::Placement placement;
  schematic::BlockSpec want; // as placed (turned, replaced)
  int x = 0, y = 0, z = 0;
};
void askData(std::shared_ptr<const DataAsk> ask); // null: none
/** What is wrong there; null: nothing, or it could not be read (yet). */
std::shared_ptr<const schematic::DataDiff> dataSeen(const DataAsk *ask);
/** The name of the game's Block ("" not known). */
std::string blockName(std::uintptr_t block);

/** The item in the player's hand ("minecraft:stone"; "" empty or not known), read twice a second (single player). */
std::string heldItem();
/** That read found the hand empty, within the last second (false: something is in it, or not known). */
bool handEmpty();

/**
 * What the crosshair points at (single player): the first block that is not air, grass, water or the like, within
 * reach. Asked with an id; the answer comes a tick or two later, once.
 */
struct LookResult {
  int id = 0;
  bool hit = false;
  int x = 0, y = 0, z = 0;
  std::string block; // "minecraft:hopper"
};
void requestLook(int id, double reach);
std::optional<LookResult> takeLook();

/**
 * Save a box of the world as a structure (single player): blocks, the water in them and block entities (container
 * contents, sign text…), the game's own data, a slice every tick. Entities are not saved. Every chunk of the box
 * must be loaded.
 */
struct SaveBox {
  int x1 = 0, y1 = 0, z1 = 0, x2 = 0, y2 = 0, z2 = 0; // corners, both inside
};
/** Returns the job's SaveStatus::gen. */
std::uint64_t startSave(const SaveBox &box, bool client = false);
struct SaveStatus {
  std::uint64_t gen = 0; // one per startSave
  bool active = false, done = false;
  std::string error;     // why it stopped ("" none)
  std::size_t cells = 0, total = 0, blockEntities = 0, palette = 0;
  std::size_t waitingChunks = 0; // chunk columns of the piece not loaded yet: saved once the player comes near
  int piece = 0, pieces = 1;     // a box past one file's size is saved a piece (a file) at a time
  SaveBox pieceBox;              // the piece being saved
};
SaveStatus saveStatus();
/** Stops the save going on (nothing is written). */
void stopSave();
/** A piece (a file) of the box, once it is saved: taken once, in order. */
struct SavedPiece {
  int piece = 0, pieces = 1;
  std::shared_ptr<const schematic::StructureOut> structure;
};
std::optional<SavedPiece> takeSaved();
/** Whether this game version's functions for saving checked out. */
bool canSave();

/**
 * Hopper counters (single player): what goes into these hoppers is counted and taken out, every tick.
 * Toggled by position; at most 4; forgotten with the world.
 */
struct HopperCount {
  int x = 0, y = 0, z = 0;
  bool found = false;      // a hopper there last tick
  std::uint64_t ticks = 0; // ticks counted
  std::uint64_t total = 0;
  std::vector<std::pair<std::string, std::uint64_t>> items; // most first
};
/** False when this game version's functions did not check out, or there are 4 already. */
bool toggleHopper(int x, int y, int z, bool &nowOn);
void resetHoppers();
/** Paused, with the mod switched off: the hoppers keep what comes in, the counters what they have; what is left of a
 *  paste, where nothing was loaded, does not go in as the player comes there. */
void setPaused(bool paused);
std::vector<HopperCount> hopperCounts();
bool canCountHoppers();

/**
 * 村庄（单人或本机开的世界）：玩家所在维度的村庄，开着时服务端线程每秒读一次游戏的村庄管理器。
 * 按 1.26.66 逆向的布局读，不核对游戏版本，检查数据像不像（见 VillageLogic.h），对不上就写在 error 里。
 */
using village::VillageData;
using village::VillageDweller;
using village::VillagePoi;
using village::VillageScan;
void setVillageScan(bool on);
/** 最近一次读到的；没开或还没读到是 null。 */
std::shared_ptr<const VillageScan> villageScan();

/** Text for the debug dump. */
std::string report();

/**
 * On someone else's server there is no world here but what the client has of it. The error list, saving a box and requestLook
 * read that then, each frame on the thread that reads the client's blocks (BlockReader); nothing happens in a world of our own.
 */
struct SeenWorld {
  const CameraState &camera;       // of this frame
  std::uintptr_t source = 0;       // its BlockSource
  std::uint64_t generation = 0;    // another number: another world or dimension
  std::size_t tagOffset = SIZE_MAX; // where a Block has its tag
  std::function<const BlockInfo *(std::uintptr_t block)> info; // null: not to be read
  std::function<bool(int x, int z)> loaded;                    // the chunk is there, and its blocks
};
void seenFrame(const SeenWorld &world);
/** The same for the hand: each input tick on the client's thread; player: input::player(). */
void handsTick(void *player);

} // namespace lamium::game::server
