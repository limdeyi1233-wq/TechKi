#include "game/ServerBridge.h"

#include <algorithm>
#include <deque>
#include <array>
#include <optional>
#include <atomic>
#include <chrono>
#include <cinttypes>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <time.h>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include <pl/memory/Hook.hpp>

#include "game/BlockReader.h"
#include "game/BlockTag.h"
#include "game/CameraProbe.h"
#include "game/ComparatorCode.h"
#include "game/EasyPlace.h"
#include "game/GameData.h"
#include "game/GameNames.h"
#include "game/GameModule.h"
#include "game/Hooks.h"
#include "game/InputAssist.h"
#include "game/ItemNbt.h"
#include "game/Memory.h"
#include "game/OwnPlayer.h"
#include "game/SoulFreecam.h"
#include "nbt/Nbt.h"
#include "render/Shapes.h"
#include "schematic/BlockEntities.h"
#include "schematic/Chests.h"
#include "schematic/DataDiff.h"
#include "schematic/EasyPlace.h"
#include "schematic/Entities.h"
#include "schematic/ItemKinds.h"
#include "schematic/JavaBlocks.h"
#include "schematic/Names.h"
#include "schematic/Neighbours.h"
#include "schematic/Verify.h"

namespace lamium::game::server {

namespace {

using Clock = std::chrono::steady_clock;

// The virtual slots that moved between the game versions, and what else depends on the version, come from this
// package's own data (versions/<version>/TechKi.h). Chosen at install, before the hook goes in; the code at each slot is
// still checked there.
ServerSlots gSlots{};

// Virtual slots (Itanium ABI: the two destructors come first). Each one used is checked against its code.
constexpr std::size_t kSlotNormalTick = 25;     // ServerPlayer::normalTick(): hooked
constexpr std::size_t kSlotGetBlock = 2;        // BlockSource::getBlock(BlockPos const&) const
constexpr std::size_t kSlotGetExtraBlock = 5;   // getExtraBlock(BlockPos const&) const: the second layer
constexpr std::size_t kSlotGetDimension = 37;   // getDimension(): two or three in a row read it, this one in every version
constexpr std::size_t kSlotSetNull = 5; // ItemStack::setNull(std::optional<std::string>)
constexpr std::size_t kSlotReinitName = 4; // ItemStack::reinit(std::string_view name, int count, int aux)
// Player: what the recovery compass uses, as Player::addAdditionalSaveData calls them for DeathPositionX/Y/Z and
// DeathDimension (vtable +0x3f0, +0x3f8, +0x400).

// BlockSource: getBlockEntity(BlockPos const&). Container: getItem(int), getContainerSize(), init() (not overridden).
constexpr std::size_t kSlotGetBlockEntity = 4, kSlotContainerItem = 8, kSlotContainerSize = 21, kSlotContainerInit = 2;
constexpr std::size_t kSlotStartDestroy = 2; // GameMode::startDestroyBlock(BlockPos const&, uchar face, bool&)
// GameMode::useItemOn(ItemStack&, BlockPos const&, uchar face, Vec3 const& hit, int hand, Block const* expected,
// bool firstEvent) -> InteractionResult (bit 0: done): what the server runs when the player clicks a block with an
// item. SurvivalMode's slot is a trial-mode check, then a tail call to it; it keeps hand, expected block and first
// event on the stack first thing (str w7, [sp, #0x28]; str x6, [sp, #0x18]; str w5, [sp, #0x14]).
constexpr std::size_t kSlotUseItemOn = 14;
constexpr std::uint32_t kStrW7Sp28 = 0xB9002BE7, kStrX6Sp18 = 0xF9000FE6, kStrW5Sp14 = 0xB90017E5;
// 1.21.130: useItemOn(ItemStack&, BlockPos const&, uchar face, Vec3 const& hit, Block const* expected, bool firstEvent)
// keeps the first event and the expected block (str w6, [sp, #0x34]; str x5, [sp, #0x10]).
constexpr std::uint32_t kStrW6Sp34 = 0xB90037E6, kStrX5Sp10 = 0xF9000BE5;
constexpr std::uint32_t kAndW6W6One = 0x120000C6, kAndW7W7One = 0x120000E7; // and wN, wN, #1
using UseItemOnNoHandFn = std::uint32_t (*)(void *gameMode, void *stack, const void *pos, std::uint8_t face,
                                            const float *hit, const void *expected, bool firstEvent);
// GameMode::continueDestroyBlock(BlockPos const&, uchar face, Vec3 const& playerPos, bool&): not overridden.
constexpr std::size_t kSlotContinueDestroy = 4;
// Actor::setArmor(ArmorSlot, ItemStack const&); Mob::getAllHandEquipment() / getAllEquipment(): the non-empty
// stacks (hands first, then armor) as std::vector<ItemStack const*>.
// Mob::sendArmor(std::bitset<5>): tells everyone (this player's client too) the armor in those slots changed.
using SendArmorFn = void (*)(void *mob, std::uint64_t slots);
// ItemStack(ItemStack const&) and ~ItemStackBase(): found as the calls setArmor makes in pairs (it copies the old and
// the new item for its event, and destroys both copies at the end). Up to 1.26.33 the first one copies the ItemStackBase
// only, setArmor itself the rest: see copyStack.
using StackCopyFn = void (*)(void *dst, const void *src);
using StackDtorFn = void (*)(void *stack);
constexpr std::size_t kStackBaseSize = 0x80; // then ItemStack's own: which net id it has, plain numbers
// Their first instructions, for when the SurvivalMode vtable does not lead to them (another mod replaced the slot).
constexpr std::uint32_t kStartDestroyCode[] = {0xD10183FF, 0xA9017BFD, 0xF90013F9, 0xA9035FF8, 0xA90457F6, 0xA9054FF4,
                                               0x910043FD, 0xD53BD059, 0xAA0003F4, 0xAA0303F5, 0xF9401728, 0x2A0203F6,
                                               0xAA0103F3, 0xF90007E8, 0xF9400400, 0x390013E2};
constexpr std::uint32_t kContinueDestroyCode[] = {0xD10383FF, 0x6D0723E9, 0xA9087BFD, 0xA9096FFC, 0xA90A67FA, 0xA90B5FF8,
                                                  0xA90C57F6, 0xA90D4FF4, 0x910203FD, 0xD53BD048, 0xAA0003F3, 0xAA0403F6,
                                                  0xF9000BE8, 0xAA0303F9, 0x2A0203F7, 0xF9401508};

constexpr int kFlagsPaste = 2; // network only: no neighbour updates, like a structure block
constexpr int kFlagsPrint = 3; // neighbours and network, like a player placing
constexpr int kFlagsTell = kFlagsPaste | 16; // the players are told even of the same block (as the game's chests do it)
constexpr int kInventorySlots = 36, kHotbarSlots = 9;
constexpr std::size_t kPlayerScan = 0x1800, kObjectScan = 0x1000;

// AArch64 encodings.
constexpr std::uint32_t kRet = 0xD65F03C0;
constexpr std::uint32_t kLdr64 = 0xF9400000, kLdr32 = 0xB9400000, kLdrh = 0x79400000, kLdrb = 0x39400000;
constexpr std::uint32_t kMovX6X5 = 0xAA0503E6;       // mov x6, x5
constexpr std::uint32_t kMovW3_1 = 0x52800023;       // mov w3, #1
constexpr std::uint32_t kMovW3_3 = 0x52800063;       // mov w3, #3
constexpr std::uint32_t kLdrX6 = 0xF9400006;         // ldr x6, [xN, #imm] (imm in bits 10-21)
constexpr std::uint32_t kLdrX8X8 = 0xF9400108;       // ldr x8, [x8, #imm]
constexpr std::uint32_t kMovW0Zero = 0x2A1F03E0, kMovW0_0x78 = 0x52800F00; // mov w0, wzr; mov w0, #0x78
constexpr std::uint32_t kLdrbW8X1_18 = 0x39406028;   // ldrb w8, [x1, #0x18]: optional<string> engaged flag
constexpr std::uint32_t kMovX5Zero = 0xAA1F03E5;     // mov x5, xzr: no user data for the new stack
// Block entities: CompoundTag::load(IDataInput&) returns Bedrock::Result<void> in memory and starts with
// mov w2, wzr (depth 0); CompoundTag::getId is mov w0, #10; StringByteInput::numBytesLeft is size - position;
// BlockActor::load(ILevel&, CompoundTag const&, DataLoadHelper&) keeps the tag and the level first.
constexpr std::size_t kSlotTagLoad = 4, kSlotTagId = 6, kSlotInputLeft = 11, kSlotActorLoad = 2;
constexpr std::size_t kResultOk = 0x40; // Bedrock::Result<void>: set when there was no error
constexpr std::uint32_t kMovW2Zero = 0x2A1F03E2, kMovW0_10 = 0x52800140;
constexpr std::uint32_t kInputLeft[4] = {0xF9400C08, 0xF9400409, 0xCB090100, kRet}; // ldr x8,[x0,#0x18]; ldr x9,[x0,#8]; sub
constexpr std::uint32_t kMovX20X2 = 0xAA0203F4, kMovX19X1 = 0xAA0103F3;
// Saving: CompoundTag::write(IDataOutput&) const (slot 3: depth 0, then on to the entries and End);
// StringByteOutput, whose writes all end in writeBytes (slot 10: ldr x0, [x0, #8], the std::string it appends to),
// writeString writing the length with writeShort (slot 7, ldr x8, [x8, #0x38]) and writeShort its two bytes with
// writeBytes (mov w2, #2; ldr x8, [x8, #0x50]); BlockActor::save(CompoundTag&, SaveContext const&) const (slot 3,
// keeps the context: mov x19, x2), with the context structure blocks save with (mode 2: id, position, contents).
constexpr std::size_t kSlotTagWrite = 3, kSlotOutString = 2, kSlotOutShort = 7, kSlotOutBytes = 10, kOutSlots = 11;
constexpr std::size_t kSlotActorSave = 3;
constexpr std::uint8_t kSaveContextStructure = 2;
constexpr std::uint32_t kLdrX0X0_8 = 0xF9400400, kLdrX8X8_38 = 0xF9401D08, kMovW2_2 = 0x52800042,
                        kLdrX8X8_50 = 0xF9402908, kMovX19X2 = 0xAA0203F3;
// Up to 1.26.33 CompoundTag::load / write have the depth level inlined (no mov w2, wzr), and in 1.26.45 and before
// BlockActor::load / save keep their arguments in other registers: those versions list the addresses (BlockDataAt).
// Container::removeItem(int slot, int count) (slot 15): getItem (ldr x8, [x8, #0x40]), then setItem (#0x68).
constexpr std::size_t kSlotRemoveItem = 15;
constexpr std::uint32_t kLdrX8X8_40 = 0xF9402108, kLdrX8X8_68 = 0xF9403508;

struct BlockPos {
  int x, y, z;
};
using TickFn = void (*)(void *);
using DestroySpeedFn = float (*)(const void *item, const void *stack, const void *block);
using CanDestroySpecialFn = bool (*)(const void *item, const void *block);
using MaxDamageFn = std::int16_t (*)(const void *item);
using GetBlockEntityFn = void *(*)(void *source, const void *pos);
using ContainerItemFn = const void *(*)(const void *container, int slot);
using ContainerSizeFn = int (*)(const void *container);
struct StackList { // std::vector<ItemStack const*> returned in memory (x8), freed with the game's delete
  const void **begin = nullptr, **end = nullptr, **cap = nullptr;
  ~StackList() {}
};
using EquipmentFn = StackList (*)(const void *mob);
using SetArmorFn = void (*)(void *actor, int slot, const void *stack);
using GameDeleteFn = void (*)(void *);
using StartDestroyFn = bool (*)(void *gameMode, const void *pos, std::uint8_t face, bool *destroyed);
using UseItemOnFn = std::uint32_t (*)(void *gameMode, void *stack, const void *pos, std::uint8_t face, const float *hit,
                                      std::int32_t hand, const void *expected, bool firstEvent);
using ContinueDestroyFn = bool (*)(void *gameMode, const void *pos, std::uint8_t face, const void *playerPos,
                                   bool *destroyed);
using GetBlockFn = const void *(*)(void *source, const BlockPos *pos);
using SetExtraBlockFn = bool (*)(void *source, const BlockPos *pos, const void *block, int flags);
using SetBlockFn = bool (*)(void *source, const BlockPos *pos, const void *block, int flags, const void *syncMsg,
                            const void *context);
using SendInventoryFn = void (*)(void *player, bool shouldSelectSlot);
using SendSelectedFn = void (*)(void *player);
using SetNullFn = void (*)(void *stack, void *optionalReason);
using ReinitNameFn = void (*)(void *stack, const char *name, std::size_t nameLen, int count, int aux);
struct OptionalBlockPos { // std::optional<BlockPos>: 16 bytes, returned in x0 and x1
  std::int32_t x, y, z;
  bool engaged;
};
struct OptionalDimension { // std::optional<DimensionType>: returned in x0
  std::int32_t id;
  bool engaged;
};
using LastDeathPosFn = OptionalBlockPos (*)(const void *player);
using LastDeathDimFn = OptionalDimension (*)(const void *player);
using HasDiedFn = bool (*)(const void *player);
struct TagResult { // Bedrock::Result<void>, returned in memory (x8): room to spare
  alignas(16) std::uint8_t bytes[256];
};
using TagLoadFn = TagResult (*)(void *tag, void *input);
using TagDtorFn = void (*)(void *tag);
using ActorLoadFn = void (*)(void *actor, void *level, const void *tag, void *helper);
using TagWriteFn = void (*)(const void *tag, void *output);
using ActorSaveFn = bool (*)(const void *actor, void *tag, const void *context);
using RemoveItemFn = void (*)(void *container, int slot, int count);

/** What the game code told us at install; fixed afterwards. */
struct Code {
  std::uintptr_t moduleLo = 0, moduleHi = 0; // where the game library is: every vtable is in there
  std::uintptr_t playerVt = 0, sourceVt = 0, invVt = 0, stackVt = 0; // first function slot of each vtable
  std::uintptr_t botVt = 0; // SimulatedPlayer: the bots of the 假人 module, which tick through ServerPlayer's function
  std::size_t suppliesOff = 0;   // ServerPlayer -> PlayerInventory*
  std::size_t selectedOff = 0;   // PlayerInventory::mSelected
  std::size_t containerOff = 0;  // PlayerInventory::mSelectedContainerId
  std::size_t stackItemOff = 0;  // ItemStack -> WeakPtr<Item> (counter whose first field is the Item*)
  std::size_t stackValidOff = 0; // ItemStack::mValid; mCount is the byte before
  bool stackData = false; // what lies between the two is where kStackUser says
  std::size_t minHeightOff = 0, maxHeightOff = 0; // shorts in BlockSource (0 = unknown)
  std::size_t dimensionOff = 0; // BlockSource -> Dimension* (0 = unknown)
  std::uintptr_t survivalVt = 0; // SurvivalMode: the player's GameMode in survival; other modes use plain GameMode
  bool place = false, extra = false, select = false, sendInventory = false, stacks = false, reinit = false;
  bool death = false; // the last-death getters
  bool items = false;  // the Item functions for tools checked out
  std::uintptr_t containerInit = 0; // Container::init, slot 2 of every container's vtable
  std::uintptr_t startDestroy = 0;  // GameMode::startDestroyBlock (hooked when found)
  bool cooldown = false; // GameMode keeps the break cooldown where expected (mNoDestroyUntil +0x90, delay +0xa0)
  std::uintptr_t continueDestroy = 0; // GameMode::continueDestroyBlock (hooked when its cooldown check is found)
  std::uintptr_t useItemOn = 0;       // GameMode::useItemOn (the printer's minecarts, armour stands)
  bool useItemOnHand = true;          // it takes the hand (1.26); 1.21.130's has no such argument
  bool equipment = false; // the equipment list functions checked out
  bool sendArmor = false;
  std::uintptr_t stackCopy = 0, stackDtor = 0; // 0: put armor on by swapping bytes (the game misses the change)
  // block entities: CompoundTag, StringByteInput, DefaultDataLoadHelper (first function slots); the game's code
  std::uintptr_t tagVt = 0, inputVt = 0, helperVt = 0;
  std::uintptr_t codeLo = 0, codeHi = 0;
  bool blockData = false;
  bool chunks = false; // getChunk(x, z) checked out
  bool save = false;    // CompoundTag::write, StringByteOutput and BlockActor::save checked out
  std::uintptr_t removeItem = 0; // Container::removeItem, checked
};

std::mutex gMutex; // everything in this block
bool gInstallDone = false;
int gInstallTries = 0;
std::string gInstallStatus = "自动放置：等待游戏加载";
Code gCode;
std::atomic<std::uintptr_t> gSourceVt{0};    // BlockSource's vtable, once the two below are known
std::atomic<std::uint32_t> gHeightOffs{0};   // where it keeps its lowest y, and the one above the highest << 16; 0: not known
std::atomic<std::uint32_t> gChunkSlot{0};    // its getChunk(x, z); 0: not known

/** For heightOf() and chunkLoaded() on any thread, what readSource found. */
void tellSource(const Code &c, const ServerSlots &slots) {
  if (c.minHeightOff && c.maxHeightOff && c.minHeightOff <= 0xFFFF && c.maxHeightOff <= 0xFFFF)
    gHeightOffs = std::uint32_t(c.minHeightOff) | std::uint32_t(c.maxHeightOff) << 16;
  if (c.chunks) gChunkSlot = std::uint32_t(slots.getChunkXZ);
  gSourceVt.store(c.sourceVt, std::memory_order_release);
}
void *gOriginal = nullptr; // written by the hook library
// worker -> server
std::shared_ptr<const std::vector<PlaceOp>> gPasteOps;
std::shared_ptr<const std::vector<BlockData>> gPasteData;
std::uint64_t gPasteGen = 0;
bool gPasteStop = false;
bool gPasteUndo = false; // the current gPasteGen is an undo: the server builds its list
UndoInfo gUndoInfo;      // server -> worker
TickStats gTickStats;    // server -> worker
bool gPrinterOn = false;
int gPrinterRate = 8;
std::shared_ptr<const std::vector<PrintOp>> gPrintPlan;
int gPrintDimension = -1; // the one gPrintPlan and gEntityOps are for; -1: any
std::shared_ptr<const std::vector<EntityPrintOp>> gEntityOps;
std::string gEntityKey;
std::vector<std::size_t> gPrintedEntities; // server -> worker
bool gAutoSelect = false;
bool gRestock = false;
std::string gWanted;
bool gReselect = false; // requestSelect: once, even with auto select off or the same item
std::vector<std::string> gStock; // setHotbarStock
std::shared_ptr<const std::unordered_set<std::string>> gStockBuilding;
std::atomic<std::uint64_t> gStocked{0};
// The server's hotbar as runStock last read it, and when each slot was last changed here, its new item in the names (gMutex)
std::array<std::string, 9> gHotbarNames;
Clock::time_point gHotbarNamesAt{};
std::array<Clock::time_point, 9> gSlotChanged{};
std::atomic<std::uint64_t> gTicksNow{0};                  // S.ticks, for the client
std::array<std::atomic<std::uint64_t>, 9> gSlotClicked{}; // hotbarSlotUsed: the tick of the last click; 0: none
std::optional<HotbarLayout> gLayout; // gMutex
std::atomic<void *> gServerPlayer{nullptr};
std::atomic<std::uintptr_t> gOwnSource{0}, gOwnDimension{0}; // that player's BlockSource and what it says of its dimension
struct FixRequest {
  PlaceOp op;
  BlockData data;
  bool turn = true;
};
std::vector<FixRequest> gFixQueue; // easy place: blocks to set to the structure's state once there
std::atomic<std::uint64_t> gBlockDataLoaded{0}, gBlockDataFailed{0};
std::atomic<std::uint64_t> gFixesDone{0};
std::atomic_bool gActive{false};
std::atomic_bool gPaused{false};
bool gPaletteFailed = false;
bool gCreative = false;
// server -> worker
struct PaletteSource {
  std::uintptr_t palette = 0;
  std::size_t count = 0;
  bool operator==(const PaletteSource &) const = default;
};
std::shared_ptr<const std::vector<std::uintptr_t>> gPaletteBlocks; // Block objects, gathered on the server thread
PaletteSource gPaletteSource;
std::shared_ptr<const schematic::PaletteIndex> gPalette;
std::shared_ptr<const std::unordered_set<std::uintptr_t>> gReplaceable;
std::shared_ptr<const std::unordered_set<std::uintptr_t>> gRails; // every state of the rail blocks
std::shared_ptr<const std::unordered_set<std::uintptr_t>> gFitted; // of those that fit themselves to their neighbours
std::shared_ptr<const std::vector<std::uintptr_t>> gBuiltFrom; // the gPaletteBlocks gPalette was made from
// status
Clock::time_point gLastTick{};
std::string gWorld;          // setWorld
std::uint64_t gWorldGen = 1; // counts its changes
Clock::time_point gWorldRead{};
std::string gProblem;  // why something is unavailable in this world
std::string gFoundReport, gInstallReport;
struct PasteStatus {
  bool active = false, finished = false;
  bool undo = false; // putting back what a paste changed
  bool away = false; // the player is in another dimension: waits
  std::size_t total = 0, placed = 0, same = 0, outside = 0, refused = 0;
  std::size_t left = 0, waiting = 0; // still to come; of these, where no chunk was loaded
  std::size_t filled = 0; // block entities loaded (chests' contents…)
  std::size_t covered = 0; // of those there before, the ones with things in them, which the undo puts back
  std::size_t kept = 0;    // shulker boxes left standing: what is in them would be lost
} gPasteStatus;
std::uint64_t gPrinted = 0;
std::shared_ptr<const InventoryCounts> gInventory; // what the player carries, for the materials list
std::unordered_set<std::string> gCarried;  // the items in the 36 slots themselves
std::unordered_set<std::string> gNoSuchItem; // creative: asked for, this game has none
bool gCarriedRead = false;
std::string gPrintMissing, gSelectNote;
std::optional<Restocked> gRestocked;
// Tools: switch to the best one when a block is started; move a nearly broken one out of the hand.
bool gToolSwitch = false, gToolGuard = false;
int gToolGuardLeft = 3;
std::string gToolNote;            // the last switch, for the overlay
std::uint64_t gToolNoteAt = 0;    // counts them
std::atomic<std::uint64_t> gDestroyCalls{0}, gBlocksDug{0};
void *gStartDestroyOriginal = nullptr;
std::atomic<std::thread::id> gServerThread{};
// The block this device's player is breaking, as the client last said. With a finger held the game calls nothing but the
// client's continueDestroyBlock (which begins the next block too); the server takes the breaking from the packets, in code of
// its own. So the client says where, and the server's next tick picks the tool when it is another block than before.
struct Digging {
  BlockPos pos;
  Clock::time_point at;
};
std::optional<Digging> gDigging;
/** pos: a BlockPos. Called on the world's own thread it is the server's side of the breaking, or the bot's. */
void tellDigging(const void *pos) {
  if (!pos || std::this_thread::get_id() == gServerThread.load(std::memory_order_relaxed)) return;
  std::lock_guard lock(gMutex);
  if (gToolSwitch) gDigging = Digging{*static_cast<const BlockPos *>(pos), Clock::now()};
}
void readyHand(void *gameMode, const void *pos);
// Break cooldown: GameMode::mNoDestroyUntil (steady clock, ns) is set to now + the delay (ms) after each block.
constexpr std::size_t kNoDestroyUntilOff = 0x90, kDestroyDelayOff = 0xa0;
std::atomic_bool gNoCooldown{false};
std::atomic<std::int64_t> gDefaultDelay{0};
std::atomic<std::uint64_t> gCooldownCleared{0};
std::atomic<std::uint64_t> gContinueClient{0}, gContinueServer{0}, gWaitsSkipped{0};
void *gContinueOriginal = nullptr;

/** No wait between broken blocks on this GameMode (or the game's own wait back, once switched off). */
std::atomic_bool gDelaySeen{false}; // the game's 250 ms seen at the expected field: the layout checks out
std::atomic<std::uint64_t> gServerModeSeen{0};
std::string gHookNote = "未安装"; // how finding / hooking startDestroyBlock went (under gMutex)

void applyCooldown(void *gameMode) {
  if (!gameMode) return;
  auto *base = static_cast<std::uint8_t *>(gameMode);
  auto *delay = reinterpret_cast<std::int64_t *>(base + kDestroyDelayOff);
  if (!gCode.cooldown && !gDelaySeen.load(std::memory_order_relaxed)) {
    if (*delay != 250) return; // the code check failed and the field does not hold the known value: not touched
    gDelaySeen = true;
  }
  if (gNoCooldown.load(std::memory_order_relaxed)) {
    if (*delay < 0 || *delay >= 10000) return; // not the layout expected: leave it alone
    if (*delay > 0) {
      gDefaultDelay = *delay;
      gCooldownCleared.fetch_add(1, std::memory_order_relaxed);
    }
    *delay = 0;
    auto *until = reinterpret_cast<std::int64_t *>(base + kNoDestroyUntilOff);
    if (*until) {
      gWaitsSkipped.fetch_add(1, std::memory_order_relaxed);
      *until = 0;
    }
  } else if (*delay == 0 && gDefaultDelay.load() > 0) {
    *delay = gDefaultDelay.load(); // switched off again: the game's own wait
  }
}

bool continueDestroyDetour(void *gameMode, const void *pos, std::uint8_t face, const void *playerPos, bool *destroyed) {
  const bool server = std::this_thread::get_id() == gServerThread.load(std::memory_order_relaxed);
  (server ? gContinueServer : gContinueClient).fetch_add(1, std::memory_order_relaxed);
  applyCooldown(gameMode);
  tellDigging(pos);
  readyHand(gameMode, pos);
  return reinterpret_cast<ContinueDestroyFn>(original(gContinueOriginal))(gameMode, pos, face, playerPos, destroyed);
}
// Auto elytra
bool gAutoElytra = false;
int gElytraLeft = 10;
GameDeleteFn gGameDelete = nullptr;
std::string gElytraSeen;         // what the last check saw (for the overlay)
std::uint64_t gElytraChecks = 0; // checks done
// Container preview
bool gPreview = false;
ContainerView gView;
std::shared_ptr<const ErrorScan> gErrorScan;          // worker -> server
std::shared_ptr<const ErrorReport> gErrorReport;      // server -> worker
std::shared_ptr<const DataAsk> gDataAsk;              // worker -> server: the cell looked at
std::shared_ptr<const schematic::DataDiff> gDataSeen; // server -> worker: for gDataSeenFor
const DataAsk *gDataSeenFor = nullptr;
const ErrorScan *gErrorWatchFor = nullptr;            // worker -> server: cells to read every tick
std::vector<ErrorCell> gErrorWatch;
std::shared_ptr<const ErrorLive> gErrorLive;          // server -> worker
// BlockSource::getChunk(int x, int z) -> LevelChunk* (null: not loaded); checked in its code at install
// getChunk(x, z) builds a ChunkPos on the stack and calls getChunk(ChunkPos const&), the next slot:
// stp w1, w2, [sp]; ldr x8, [x8, #(slot + 1) * 8]
constexpr std::uint32_t kStpW1W2Sp = 0x29000BE1;
using GetChunkFn = void *(*)(const void *source, int x, int z);
std::vector<ComparatorReading> gComparatorsWanted; // worker -> server
std::shared_ptr<const std::vector<ComparatorReading>> gComparators; // server -> worker
// ComparatorBlockActor (server thread): its vtable once checked, where it keeps its output signal (from its load())
std::uintptr_t gComparatorVt = 0, gNotComparatorVt = 0;
std::size_t gComparatorSignalOff = 0;
HandInfo gHand;
// look: asked by the worker, answered by the server (gMutex)
struct LookRequest {
  int id = 0;
  double reach = 0;
};
std::optional<LookRequest> gLookRequest;
std::optional<LookResult> gLookResult;
// saving a box (gMutex): the job, how it goes, what it made
std::uint64_t gSaveGen = 0;
bool gSaveClient = false; // that job is for the client's side (seenFrame)
SaveBox gSaveBox;
bool gSaveCancel = false; // the job gSaveGen is: stop the one before
SaveStatus gSaveStatus;
std::deque<SavedPiece> gSaved; // pieces saved, for the worker to write
std::atomic<std::size_t> gBlockTagOff{SIZE_MAX}; // where a Block keeps its tag (found by the worker's reader)
// The game's StringByteOutput vtable, its writeBytes put to ours: the game's code writes, we keep the bytes.
std::array<std::uintptr_t, 2 + kOutSlots> gOutVtable{};
// hopper counters (gMutex): the cells, a reset count; what the server counted
std::vector<std::array<int, 3>> gHoppers;
std::uint64_t gHopperReset = 0;
std::vector<HopperCount> gHopperCounts;
std::string gHeldItem; // read every 10 ticks
// 村庄（gMutex）：开着没有，最近一次读到的
bool gVillageOn = false;
std::shared_ptr<const VillageScan> gVillageScan;
Clock::time_point gHeldAt{};
// Water put into blocks (second layer) by the printer: set and read back, or refused / not taken.
std::atomic<std::uint64_t> gWaterSet{0}, gWaterRefused{0};

// ---- reading code ----------------------------------------------------------------------------------------

std::optional<std::size_t> ldrImm(std::uint32_t w, std::uint32_t base, unsigned scale, unsigned rt, unsigned rn) {
  if ((w & 0xFFC00000u) != base || (w & 31u) != rt || ((w >> 5) & 31u) != rn) return std::nullopt;
  return std::size_t((w >> 10) & 0xFFFu) * scale;
}

std::optional<std::uintptr_t> blTarget(std::uintptr_t pc, std::uint32_t w) {
  if ((w & 0xFC000000u) != 0x94000000u) return std::nullopt;
  std::int64_t imm = w & 0x3FFFFFF;
  if (imm & (1 << 25)) imm -= 1 << 26;
  return std::uintptr_t(std::int64_t(pc) + imm * 4);
}

std::uint32_t word(std::uintptr_t a) { return *reinterpret_cast<const std::uint32_t *>(a); }

bool hasWord(const GameModule &mod, std::uintptr_t fn, std::size_t n, std::uint32_t w) {
  for (std::size_t i = 0; i < n && mod.isCode(fn + i * 4); i++)
    if (word(fn + i * 4) == w) return true;
  return false;
}

bool hasMasked(const GameModule &mod, std::uintptr_t fn, std::size_t n, std::uint32_t mask, std::uint32_t w) {
  for (std::size_t i = 0; i < n && mod.isCode(fn + i * 4); i++)
    if ((word(fn + i * 4) & mask) == w) return true;
  return false;
}

// Through 灵魂出窍's guard: the slots it replaced read as the game's own functions.
std::uintptr_t slotOf(std::uintptr_t vt, std::size_t i) { return soulcam::slotValue(vt + i * 8); }

template <class Fn> Fn virtualFn(const void *object, std::size_t slot) {
  const auto vt = *reinterpret_cast<const std::uintptr_t *>(object);
  return reinterpret_cast<Fn>(*reinterpret_cast<const std::uintptr_t *>(vt + slot * 8));
}

// ---- server thread ---------------------------------------------------------------------------------------

bool heapPtr(std::uintptr_t p) { return untag(p) >= 0x10000 && (p & 7) == 0; }

/** Live-object read on the server thread (the objects belong to the ticking player). */
std::uintptr_t rd(std::uintptr_t a) { return *reinterpret_cast<const std::uintptr_t *>(a); }

bool endsWith(const std::string &s, std::string_view suffix) {
  return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// ItemStackBase from its item on: the item (8 bytes), the stack's own data (CompoundTag *), the block, the aux value (a
// short), the count (a byte), mValid.
constexpr std::size_t kStackUser = 8, kStackNumber = 24, kStackValid = 27;

/** The stack's own data (damage, enchantments, a name, what a box holds): a CompoundTag; 0 when it has none. */
std::uintptr_t userDataOf(std::uintptr_t stack) {
  const auto user = gCode.stackData ? rd(stack + gCode.stackItemOff + kStackUser) : 0;
  return heapPtr(user) ? user : 0;
}

struct InvSlot {
  std::uintptr_t stack = 0;
  std::string item;   // "": nothing in it, or a name that could not be read
  int count = 0;
  bool taken = false; // something is in it
  bool plain = true;  // no data of its own: not filled (a box), renamed or patterned
};

/**
 * What one thread keeps of the world it reads: the world's own (S), and on someone else's server, where there is none here,
 * those that see what the client has of it (gSeen, gHands).
 */
struct Reads {
  explicit Reads(bool theirs = false) : client(theirs) {}
  const bool client; // someone else's server: the client's side of it
  std::uint64_t ticks = 0;
  ReadableMap map;
  std::uint64_t mapNext = 0; // tick from which a newer map may be asked for (mapIfMissed)
  ItemNames itemNames;
  // error list: the scan going on, where it is (columns x-z of the placed footprint, then y), what it found
  std::shared_ptr<const ErrorScan> errorScan;
  std::size_t errorCursor = 0;
  bool errorColumnLoaded = false;
  std::shared_ptr<ErrorReport> errorPass;
  bool errorFirstDone = false;
  std::unordered_map<std::uint64_t, std::uint8_t> errorVerdicts; // (palette, Block) -> CellStatus
  std::unordered_map<std::uintptr_t, bool> errorCovers;          // Block -> a full one: nothing grows under it
  std::unordered_map<std::uintptr_t, bool> errorGrows;           // Block -> schematic::canHaveGrown
  std::uint64_t errorPasses = 0;                                 // done with this scan
  std::vector<bool> errorHasData;                                // by palette entry: schematic::mayHaveData
  std::unordered_map<std::uint64_t, std::shared_ptr<const schematic::DataDiff>> errorData; // cell -> wrong when last read
  // saving a box: the job (gSaveGen), its dimension and lowest corner, the structure being made; chunk column by
  // column, each once it is loaded (the player can fly around while it saves)
  std::uint64_t saveGen = 0;
  void *saveSource = nullptr;
  int saveX = 0, saveY = 0, saveZ = 0;
  std::shared_ptr<schematic::StructureOut> saving;
  std::unordered_map<std::uintptr_t, std::int32_t> saveIndex; // Block -> palette entry
  std::vector<bool> saveAir;                                  // per entry: air
  std::vector<std::array<int, 2>> savePending;                // chunk columns not saved yet
  std::vector<std::array<int, 2>> saveReady;                  // of them, loaded when looked: saved from the back
  std::size_t saveColumnAt = 0;                               // the next cell of saveReady.back()
  std::size_t saveCells = 0;                                  // cells of the columns done
  std::vector<SaveBox> savePieces;                            // a box past one file's size: a file per piece
  std::vector<bool> saveData;                                 // per entry: its block entity is saved too
  bool saveColumnEmpty = true;                                // nothing but air in the column so far
  std::size_t savePiece = 0, saveCellsBefore = 0;             // the piece being saved, cells of the ones before
  std::uint64_t saveNextLook = 0;                             // when to look for loaded columns again
  SaveStatus save;
  // Only where `client`: which opening of a world this is of and since when; the blocks told of (gSeenNames); chunk columns
  // that were not loaded when looked at while saving: when they came (epoch: not yet); those seen with nothing in them.
  std::uint64_t generation = 0;
  Clock::time_point generationAt{};
  std::unordered_set<std::uintptr_t> errorNames;
  std::unordered_map<std::uint64_t, Clock::time_point> saveCame;
  std::unordered_set<std::uint64_t> saveEmpty;
};

struct Server : Reads {
  void *player = nullptr;
  OwnPlayer own; // finds it among all who tick
  // The printer's entities: put down for gEntityKey, tries per entity, next tick one may go.
  std::string entityKey;
  std::unordered_set<std::size_t> entityDone;
  std::unordered_map<std::size_t, int> entityTries;
  std::uint64_t entityTriesReset = 0; // refused ones (something in the way) may be tried again from this tick
  std::uint64_t entityNext = 0;
  Clock::time_point lastTick{};
  std::uint64_t worldGen = 0;     // the opening of a world (gWorldGen) S's pastes, undo list, hoppers… belong to
  Clock::time_point worldAsked{}; // perhaps another world since then: wait for gWorldGen to be read again
  std::uint64_t nextDiscover = 0;
  bool found = false;
  // paths from the player
  std::vector<std::size_t> sourcePath; // fields followed to the BlockSource
  std::size_t levelOff = 0;
  std::size_t gameModeOff = 0; // ServerPlayer -> GameMode*
  std::size_t invFieldOff = 0, vecOff = 0, stride = 0; // PlayerInventory -> Inventory -> std::vector<ItemStack>
  bool inventory = false;
  struct {
    BlockPos pos{};
    const void *block = nullptr;
    std::uint64_t tick = 0;
  } digging; // chooseTool's last block
  std::unordered_set<std::string> noSuchItem; // asked for in creative: this game has none
  // paste
  std::uint64_t pasteGen = 0;
  std::shared_ptr<const std::vector<PlaceOp>> pasteOps;
  std::shared_ptr<const std::vector<BlockData>> pasteData;
  std::vector<PlaceOp> pasteRetry;
  std::vector<PlaceOp> pasteFillLater; // the block is in, its block entity was not yet: tried once more
  std::vector<PlaceOp> pasteNext;      // chests put off till the next tick (besideChanged)
  struct HalfChest {
    int x = 0, z = 0;  // where its other half was
    bool lead = false; // whether this one led
  };
  std::unordered_map<std::uint64_t, HalfChest> pasteHalves; // of double chests one half of which the paste has covered
  std::size_t pasteCursor = 0;
  std::uint64_t pasteNextRetry = 0;
  void *pasteSource = nullptr;       // the dimension's BlockSource it goes into
  std::shared_ptr<const schematic::PaletteIndex> palette; // the blocks of this world, as this tick took them
  std::vector<PlaceOp> pasteRails; // set again at the end: rails placed later turn their neighbours
  int pasteFixPasses = 0;
  // Fences, panes, stairs, redstone dust: set anew at the end, when all their neighbours are in (refit).
  struct Fitted {
    PlaceOp op;
    bool stood = false; // there already, not put in by the paste: the undo has to know
  };
  std::vector<Fitted> pasteFitted;
  std::array<int, 4> pasteBox{}; // of the paste: least and greatest x, least and greatest z
  std::size_t pasteFitCursor = 0;
  std::unordered_set<std::uint64_t> pasteAway; // chunks this round found not loaded: the next one's
  bool pasteAgain = false; // in a later round: what was not loaded before
  std::vector<PlaceOp> pasteFilled; // got something into them: noted in the undo record at the end
  // Chests on their way in (setChest, resetChest): till tick `at`, `now` stands where they go, with what goes into them.
  struct ChestGoing {
    PlaceOp op;
    BlockData data;    // where its other half is, and what goes into it
    bool load = false; // else nothing does
    int flags = 0;
    const void *source = nullptr; // the dimension's BlockSource
    std::uintptr_t now = 0;
    std::uint64_t at = 0;
  };
  std::vector<ChestGoing> chests;
  std::unordered_set<std::uint64_t> chestsChanged; // the cells of those put in, turned or taken out in tick chestsTick
  std::uint64_t chestsTick = 0;
  // undo: per paste, the blocks it changed as they were before, in the order it changed them
  struct Old {
    std::uintptr_t block;
    std::int32_t x, y, z;
    std::uint32_t extra : 1, data : 31; // data: 1 + index of what it held; 0: nothing
  };
  using Filled = std::unordered_multimap<std::uint64_t, std::uint64_t>; // cell -> what a paste has put into it (contentsSum)
  struct UndoRecord {
    void *source = nullptr; // the dimension's BlockSource it was pasted in
    std::vector<Old> old;
    std::vector<BlockData> data;
    std::size_t bytes = 0; // of data and filled
    Filled filled;
    bool partial = false; // more than kUndoMax: only the first ones kept
  };
  std::vector<UndoRecord> undo; // oldest first
  bool undoing = false;         // the paste going on is an undo: nothing recorded
  Filled undoFilled;            // then: UndoRecord::filled of what it undoes
  // tick stats
  std::int64_t statWall = 0, statCpu = 0, lastWall = 0, lastCpu = 0;
  int statTicks = 0;
  double statMax = 0;
  // printer: rails set again, by position, to stop if the game keeps turning one
  std::unordered_map<std::uint64_t, int> railTries;
  // Cell (and layer) -> tick it was last set: a block the game takes away again waits before the next try,
  // so it does not use up every tick's budget and starve the ops after it (the water, poured last).
  // Each time longer: in survival every try is another item lying about.
  struct Tried {
    std::uint64_t next = 0; // the tick it may be set again: 2 s later, then 4 s … about a minute
    int times = 0;
    void again(std::uint64_t now) {
      if (now > next + 1200) times = 0; // it stayed for a minute: whatever was wrong is over
      next = now + (std::uint64_t(40) << std::min(times++, 5));
    }
    [[nodiscard]] bool over(std::uint64_t now) const { return now >= next + (times > 1 ? 1200 : 0); }
  };
  std::unordered_map<std::uint64_t, Tried> placedAt;
  std::uint64_t railTriesReset = 0;
  PasteStatus paste;
  // printer
  double printBudget = 0;
  // auto select
  std::string lastWanted;
  std::array<std::uint64_t, kHotbarSlots> slotUsed{}; // tick each hotbar slot was last in the hand
  // restock: what the hand held last tick
  int handSlot = -1;
  std::string handItem;
  int handCount = 0;
  // tools
  std::uint64_t nextGuard = 0;
  int elytraWaits = 0; // looks in a row at which an elytra's durability could not be read yet
  // block actors' classes (vtables) -> where their Container is (0: none, containerOf)
  std::unordered_map<std::uintptr_t, std::uintptr_t> containerAt;
  // container preview
  std::uintptr_t viewBlock = 0;
  std::string viewName;
  // player info
  std::size_t dimensionOff = 0; // ServerPlayer field holding its Dimension (0 = not found yet)
  // 村庄：Dimension 里放 VillageManager 的字段（0 = 还没找），核对过代码的 VillageManager 虚表
  std::size_t villageOff = 0;
  std::uintptr_t dimension = 0; // the player's Dimension in the last tick
  std::uint64_t villageMapNext = 0; // 从这一刻起才能再为找村庄管理器要一张新的内存表
  int villageFails = 0;             // 连着几次读村庄读不到（内存表旧了）
  std::uint64_t nextInfo = 0;
  // easy place: placed blocks to turn the structure's way, until a tick
  struct Fix {
    PlaceOp op;
    std::uint64_t asked = 0; // tick; watched for two seconds
    std::uintptr_t seen = 0; // the block there when last looked
    std::uint64_t there = 0; // a chest: the tick it was first seen there
    std::uint64_t set = 0;   // the last tick it was changed
    bool doubt = false;      // a chest its player may see joined with another one than it is (seenOtherwise)
    std::uint64_t tell = 0;  // the tick at which the double chests beside it are told of again
    int sets = 0;
    BlockData data; // creative: loaded once the block is there
    bool filled = false;
    int fillTries = 0;
    bool turn = true; // false: only the contents
  };
  std::vector<Fix> fixes;
  const DataAsk *dataAsk = nullptr; // read last (compared only)
  // comparators read last (signal -1: not one), and whether gComparators has them
  std::vector<ComparatorReading> comparators;
  bool comparatorsShown = false;
  // hopper counters
  struct Hopper {
    HopperCount count;
    std::unordered_map<std::string, std::uint64_t> items;
    void *source = nullptr;
  };
  std::vector<Hopper> hoppers;
  std::uint64_t hopperReset = 0;
} S;
Reads gSeen(true);  // the thread that reads the client's blocks (seenFrame)
Clock::time_point gSeenAt{};  // the last seenFrame of someone else's server
std::unordered_map<std::uintptr_t, std::string> gSeenNames; // blockName of the blocks in its error reports
PlayerInfo gPlayerInfo; // under gMutex

/** Under gMutex: the error list's readings are of now. */
bool scanning() { return Clock::now() - std::max(gLastTick, gSeenAt) < std::chrono::seconds(2); }

std::uint64_t chunkKey(int x, int z) { return std::uint64_t(std::uint32_t(x)) << 32 | std::uint32_t(z); }

/** The client's blocks, asked as a PaletteIndex is. */
struct SeenBlocks {
  const SeenWorld &world;
  [[nodiscard]] std::string nameOf(std::uintptr_t block) const {
    const auto *b = world.info(block);
    return b ? b->name : std::string();
  }
  [[nodiscard]] std::optional<schematic::BlockSpec> specOf(std::uintptr_t block) const {
    const auto *b = world.info(block);
    return b ? std::optional(schematic::BlockSpec{b->name, b->states}) : std::nullopt;
  }
};

std::uintptr_t follow(std::uintptr_t base, const std::vector<std::size_t> &path) {
  std::uintptr_t p = base;
  for (auto off : path) {
    if (!heapPtr(p)) return 0;
    p = rd(p + off);
  }
  return heapPtr(p) ? p : 0;
}

std::uintptr_t vptrOf(std::uintptr_t object) {
  auto v = S.map.read<std::uintptr_t>(object);
  return v ? *v : 0;
}

/** A BlockSource of the server world: it refers to the ServerLevel. */
bool serverSource(std::uintptr_t b) {
  if (vptrOf(b) != gCode.sourceVt) return false;
  for (std::size_t o = 8; o < 0x80; o += 8) {
    auto q = S.map.read<std::uintptr_t>(b + o);
    if (q && heapPtr(*q) && typeNameOf(S.map, *q) == "11ServerLevel") return true;
  }
  return false;
}

/** Offset of a server BlockSource field in the object at p, or SIZE_MAX. */
std::size_t sourceIn(std::uintptr_t p, std::size_t len) {
  for (std::size_t o = 0; o + 8 <= len; o += 8) {
    auto q = S.map.read<std::uintptr_t>(p + o);
    if (q && heapPtr(*q) && serverSource(*q)) return o;
  }
  return SIZE_MAX;
}

bool findSource(std::uintptr_t player, std::string &rep) {
  // Actor keeps its dimension (WeakRef, 16 bytes) right before its level pointer: try that field first.
  if (S.levelOff >= 16)
    if (auto p = S.map.read<std::uintptr_t>(player + S.levelOff - 16);
        p && heapPtr(*p) && endsWith(typeNameOf(S.map, *p), "Dimension"))
      if (auto o2 = sourceIn(*p, kObjectScan); o2 != SIZE_MAX) {
        S.sourcePath = {S.levelOff - 16, o2};
        rep += "source: dimension before the level field, +" + std::to_string(o2) + " (" + typeNameOf(S.map, *p) + ")\n";
        return true;
      }
  std::size_t direct = SIZE_MAX;
  // The player's dimension holds the world's main BlockSource (one field away, or two).
  for (int depth = 1; depth <= 2; depth++) {
    for (std::size_t o1 = 0; o1 < kPlayerScan; o1 += 8) {
      auto p = S.map.read<std::uintptr_t>(player + o1);
      if (!p || !heapPtr(*p)) continue;
      if (depth == 1) {
        if (direct == SIZE_MAX && serverSource(*p)) direct = o1;
        if (!endsWith(typeNameOf(S.map, *p), "Dimension")) continue;
        if (auto o2 = sourceIn(*p, kObjectScan); o2 != SIZE_MAX) {
          S.sourcePath = {o1, o2};
          rep += "source: player+0x" + std::to_string(o1) + " (" + typeNameOf(S.map, *p) + ") +" + std::to_string(o2) + "\n";
          return true;
        }
        continue;
      }
      for (std::size_t o2 = 0; o2 < 0x100; o2 += 8) {
        auto d = S.map.read<std::uintptr_t>(*p + o2);
        if (!d || !heapPtr(*d) || !endsWith(typeNameOf(S.map, *d), "Dimension")) continue;
        if (auto o3 = sourceIn(*d, kObjectScan); o3 != SIZE_MAX) {
          S.sourcePath = {o1, o2, o3};
          rep += "source: via two fields\n";
          return true;
        }
      }
    }
  }
  if (direct != SIZE_MAX) {
    S.sourcePath = {direct};
    rep += "source: direct field\n";
    return true;
  }
  return false;
}

/** BlockPalette, or BlockHashPalette when block network ids are hashes (the default now). */
bool isPalette(const std::string &type) { return type == "12BlockPalette" || type == "16BlockHashPalette"; }

/** Block objects in a std::vector<Block const*> at pal+o, or empty. */
std::vector<std::uintptr_t> blocksInVector(std::uintptr_t at) {
  auto b = S.map.read<std::uintptr_t>(at), e = S.map.read<std::uintptr_t>(at + 8), c = S.map.read<std::uintptr_t>(at + 16);
  if (!b || !e || !c || !heapPtr(*b) || *e <= *b || *c < *e || (*e - *b) % 8) return {};
  const std::size_t n = (*e - *b) / 8;
  if (n < 500 || n > 400000) return {};
  auto first = S.map.read<std::uintptr_t>(*b), last = S.map.read<std::uintptr_t>(*e - 8);
  if (!first || !last || typeNameOf(S.map, *first) != "5Block" || typeNameOf(S.map, *last) != "5Block") return {};
  std::vector<std::uintptr_t> out;
  out.reserve(n);
  for (std::size_t i = 0; i < n; i++)
    if (auto v = S.map.read<std::uintptr_t>(*b + i * 8); v && heapPtr(*v)) out.push_back(*v);
  return out;
}

/**
 * Block objects in a libc++ std::unordered_map<id, Block const*> at `at` (hashed network ids): buckets,
 * bucket count, first node, size; each node is next, hash, key, value.
 */
std::vector<std::uintptr_t> blocksInHashMap(std::uintptr_t at) {
  auto first = S.map.read<std::uintptr_t>(at + 16), size = S.map.read<std::uint64_t>(at + 24);
  if (!first || !size || !heapPtr(*first) || *size < 500 || *size > 400000) return {};
  for (std::size_t valueOff : {std::size_t(24), std::size_t(16), std::size_t(32)}) {
    auto v = S.map.read<std::uintptr_t>(*first + valueOff);
    if (!v || !heapPtr(*v) || typeNameOf(S.map, *v) != "5Block") continue;
    std::vector<std::uintptr_t> out;
    out.reserve(*size);
    std::uintptr_t node = *first;
    for (std::size_t i = 0; i < *size && node; i++) {
      auto val = S.map.read<std::uintptr_t>(node + valueOff);
      auto next = S.map.read<std::uintptr_t>(node);
      if (!val || !next) return {};
      if (heapPtr(*val)) out.push_back(*val);
      node = heapPtr(*next) ? *next : 0;
    }
    if (out.size() >= *size / 2 && typeNameOf(S.map, out.back()) == "5Block") return out;
  }
  return {};
}

bool findPalette(std::uintptr_t player, std::string &rep) {
  for (std::size_t o = 0; o < kPlayerScan; o += 8) {
    auto p = S.map.read<std::uintptr_t>(player + o);
    if (!p || !heapPtr(*p) || typeNameOf(S.map, *p) != "11ServerLevel") continue;
    S.levelOff = o;
    // From the subobject the field points at to the start of the level object.
    const auto vt = vptrOf(*p);
    auto top = vt ? S.map.read<std::int64_t>(vt - 16) : std::nullopt;
    const std::uintptr_t level = *p + std::uintptr_t(top ? *top : 0);
    int palettes = 0;
    for (std::size_t lo = 0; lo < 0x8000; lo += 8) {
      auto pal = S.map.read<std::uintptr_t>(level + lo);
      if (!pal || !heapPtr(*pal) || !isPalette(typeNameOf(S.map, *pal))) continue;
      palettes++;
      // The list of every block: a vector (sequential ids) or a hash map (hashed ids), whichever is filled.
      std::vector<std::uintptr_t> best;
      std::size_t bestOff = 0;
      const char *kind = "";
      for (std::size_t vo = 8; vo < 0x300; vo += 8) {
        auto v = blocksInVector(*pal + vo);
        if (v.size() > best.size()) best = std::move(v), bestOff = vo, kind = "vector";
        auto h = blocksInHashMap(*pal + vo);
        if (h.size() > best.size()) best = std::move(h), bestOff = vo, kind = "hash map";
      }
      if (best.empty()) continue;
      std::sort(best.begin(), best.end());
      best.erase(std::unique(best.begin(), best.end()), best.end());
      char buf[200];
      std::snprintf(buf, sizeof(buf), "palette: level+0x%zx blocks %zu (%s at +0x%zx)\n", lo, best.size(), kind, bestOff);
      rep += buf;
      std::lock_guard lock(gMutex);
      const PaletteSource src{*pal, best.size()};
      if (!(src == gPaletteSource)) {
        gPaletteSource = src;
        gPaletteBlocks = std::make_shared<const std::vector<std::uintptr_t>>(std::move(best));
      }
      return true;
    }
    rep += "palette: " + std::to_string(palettes) + " BlockPalette in the level, no block list read\n";
    if (palettes) { // describe the first one, for working out its layout
      for (std::size_t lo = 0; lo < 0x8000; lo += 8) {
        auto pal = S.map.read<std::uintptr_t>(level + lo);
        if (!pal || !heapPtr(*pal) || !isPalette(typeNameOf(S.map, *pal))) continue;
        char buf[64];
        std::snprintf(buf, sizeof(buf), "  at level+0x%zx:", lo);
        rep += buf;
        for (std::size_t vo = 0; vo < 0x100; vo += 8) {
          auto v = S.map.read<std::uintptr_t>(*pal + vo);
          std::snprintf(buf, sizeof(buf), "%s %zx:%" PRIxPTR, vo % 64 ? "" : "\n   ", vo, v ? *v : 0);
          rep += buf;
        }
        rep += "\n";
        break;
      }
    }
    return false;
  }
  rep += "palette: no ServerLevel in the player\n";
  return false;
}

bool findInventory(std::uintptr_t player, std::string &rep) {
  const auto inv = rd(player + gCode.suppliesOff);
  if (!heapPtr(inv) || vptrOf(inv) != gCode.invVt) {
    rep += "inventory: no PlayerInventory at the supplies field\n";
    return false;
  }
  for (std::size_t o = 8; o < 0x300; o += 8) {
    auto q = S.map.read<std::uintptr_t>(inv + o);
    if (!q || !heapPtr(*q) || typeNameOf(S.map, *q) != "9Inventory") continue;
    for (std::size_t v = 8; v < 0x400; v += 8) {
      auto b = S.map.read<std::uintptr_t>(*q + v), e = S.map.read<std::uintptr_t>(*q + v + 8);
      if (!b || !e || !heapPtr(*b) || *e <= *b || vptrOf(*b) != gCode.stackVt) continue;
      std::size_t stride = 0;
      for (std::size_t k = 8; k < 0x400; k += 8)
        if (vptrOf(*b + k) == gCode.stackVt) {
          stride = k;
          break;
        }
      if (!stride || (*e - *b) % stride || (*e - *b) / stride < kInventorySlots || (*e - *b) / stride > 64) continue;
      S.invFieldOff = o;
      S.vecOff = v;
      S.stride = stride;
      char buf[160];
      std::snprintf(buf, sizeof(buf), "inventory: +0x%zx -> +0x%zx, %zu slots of %zu bytes\n", o, v,
                    std::size_t((*e - *b) / stride), stride);
      rep += buf;
      return true;
    }
  }
  rep += "inventory: no item list found\n";
  return false;
}

void discover(void *player) {
  S.map.load();
  S.map.careful(true); // many of the words looked at are no pointers, or old ones
  std::string rep;
  const auto p = reinterpret_cast<std::uintptr_t>(player);
  S.levelOff = 0;
  const bool palette = findPalette(p, rep);
  const bool source = gCode.place && findSource(p, rep);
  S.inventory = gCode.stacks && gCode.suppliesOff && findInventory(p, rep);
  if (S.inventory) {
    std::lock_guard lock(gMutex);
    gLayout = HotbarLayout{gCode.suppliesOff, gCode.selectedOff, gCode.containerOff, S.invFieldOff,
                           S.vecOff,          S.stride,          gCode.invVt,        gCode.stackVt};
  }
  S.gameModeOff = 0;
  for (std::size_t o = 0; o < kPlayerScan && gCode.survivalVt; o += 8) {
    auto g = S.map.read<std::uintptr_t>(p + o);
    if (!g || !heapPtr(*g)) continue;
    const auto type = typeNameOf(S.map, *g);
    if (type == "12SurvivalMode" || type == "8GameMode") {
      S.gameModeOff = o;
      rep += "game mode: player+0x" + std::to_string(o) + " " + type + "\n";
      break;
    }
  }
  S.map.careful(false);
  S.found = source && palette;
  std::string problem;
  if (!gCode.place) problem = "放方块的函数和预期不一致";
  else if (!source) problem = "没找到服务端的 BlockSource";
  else if (!palette) problem = "没找到方块表";
  std::lock_guard lock(gMutex);
  gFoundReport = rep;
  gProblem = problem;
}

void *currentSource() {
  if (S.sourcePath.empty()) return nullptr;
  const auto b = follow(reinterpret_cast<std::uintptr_t>(S.player), S.sourcePath);
  if (!b || rd(b) != gCode.sourceVt) return nullptr;
  return reinterpret_cast<void *>(b);
}

/** Whether an op of the worker's puts one of this world's blocks: worked out before a world change, its address is stale. */
bool blockExists(const PlaceOp &op) { return S.palette && S.palette->contains(op.block); }

const void *getBlock(void *src, const PlaceOp &op) {
  const BlockPos pos{op.x, op.y, op.z};
  return virtualFn<GetBlockFn>(src, op.extra ? kSlotGetExtraBlock : kSlotGetBlock)(src, &pos);
}

bool setBlock(void *src, const PlaceOp &op, int flags) {
  const BlockPos pos{op.x, op.y, op.z};
  if (op.extra) {
    if (!gCode.extra) return false;
    return virtualFn<SetExtraBlockFn>(src, gSlots.setExtraBlock)(src, &pos, reinterpret_cast<const void *>(op.block),
                                                               flags);
  }
  // BlockChangeContext: variant (monostate), command version, tick scheduling on, no neighbour history.
  alignas(16) std::uint8_t context[128] = {};
  context[28] = 1;
  return virtualFn<SetBlockFn>(src, gSlots.setBlock)(src, &pos, reinterpret_cast<const void *>(op.block), flags,
                                                   nullptr, context);
}

bool readStack(std::uintptr_t stack, InvSlot &slot, Reads &t = S);

/** The 36 player slots (hotbar first), or empty when the layout does not check out. */
std::vector<InvSlot> readInventory() {
  std::vector<InvSlot> out;
  if (!S.inventory) return out;
  const auto inv = rd(reinterpret_cast<std::uintptr_t>(S.player) + gCode.suppliesOff);
  if (!heapPtr(inv) || rd(inv) != gCode.invVt) return out;
  const auto q = rd(inv + S.invFieldOff);
  if (!heapPtr(q)) return out;
  const auto b = rd(q + S.vecOff), e = rd(q + S.vecOff + 8);
  if (!heapPtr(b) || e < b + kInventorySlots * S.stride || rd(b) != gCode.stackVt) return out;
  out.resize(kInventorySlots);
  for (int i = 0; i < kInventorySlots; i++) {
    auto &slot = out[std::size_t(i)];
    if (rd(b + std::size_t(i) * S.stride) != gCode.stackVt) return {};
    readStack(b + std::size_t(i) * S.stride, slot);
  }
  return out;
}

/** The item name and count of an ItemStack (empty name: nothing in it); of a bed, a potion… with its number (ItemKinds.h). */
bool readStack(std::uintptr_t stack, InvSlot &slot, Reads &t) {
  slot.stack = stack;
  {
    const auto *bytes = reinterpret_cast<const std::uint8_t *>(slot.stack);
    if (!bytes[gCode.stackValidOff] || !bytes[gCode.stackValidOff - 1]) return false;
    const auto counter = rd(slot.stack + gCode.stackItemOff);
    if (!heapPtr(counter)) return false;
    const auto item = rd(counter);
    if (!heapPtr(item)) return false;
    slot.taken = true;
    slot.item = t.itemNames.get(t.map, item);
    if (slot.item.empty()) requestMap(); // allocated after the map was read
    if (gCode.stackData && schematic::hasKinds(slot.item)) {
      std::int16_t number = 0;
      std::memcpy(&number, bytes + gCode.stackItemOff + kStackNumber, sizeof(number));
      slot.item = schematic::withKind(slot.item, number);
    }
    slot.count = bytes[gCode.stackValidOff - 1];
    if (const auto user = userDataOf(slot.stack)) slot.plain = !rd(user + 24); // how many entries
  }
  return !slot.item.empty();
}

void clearStack(InvSlot &slot) {
  alignas(16) std::uint8_t noReason[64] = {}; // std::optional<std::string>, disengaged
  auto *stack = reinterpret_cast<void *>(slot.stack);
  virtualFn<SetNullFn>(stack, kSlotSetNull)(stack, noReason);
  slot.item.clear();
  slot.count = 0;
  slot.taken = false;
}

void consume(InvSlot &slot, int n) {
  auto *count = reinterpret_cast<std::uint8_t *>(slot.stack) + gCode.stackValidOff - 1;
  if (*count > n) {
    *count = std::uint8_t(*count - n);
    slot.count = *count;
    return;
  }
  clearStack(slot);
}

/** PlayerInventory::mSelected: the client's thread changes it too (setServerSelected). */
std::int32_t loadSelected(std::uintptr_t at) { return __atomic_load_n(reinterpret_cast<const std::int32_t *>(at), __ATOMIC_RELAXED); }
void storeSelected(std::uintptr_t at, int slot) { __atomic_store_n(reinterpret_cast<std::int32_t *>(at), std::int32_t(slot), __ATOMIC_RELAXED); }

int selectedSlot() {
  const auto inv = rd(reinterpret_cast<std::uintptr_t>(S.player) + gCode.suppliesOff);
  if (!heapPtr(inv) || rd(inv) != gCode.invVt) return -1;
  if (*reinterpret_cast<const std::uint8_t *>(inv + gCode.containerOff) != 0) return -1; // not the inventory
  const int s = loadSelected(inv + gCode.selectedOff);
  return s >= 0 && s < kHotbarSlots ? s : -1;
}

/** Creative (or another mode without survival rules): the player's GameMode is not a SurvivalMode. */
bool creative() {
  if (!S.gameModeOff) return false;
  const auto g = rd(reinterpret_cast<std::uintptr_t>(S.player) + S.gameModeOff);
  return heapPtr(g) && rd(g) != gCode.survivalVt;
}

/** Which colours of beds and banners there are to place (schematic::atHand); patterned banners only when nothing else is. */
void tellAtHand(const std::vector<InvSlot> &inv) {
  for (const std::string_view id : {"minecraft:bed", "minecraft:banner"}) {
    std::uint32_t plain = creative() ? 0xFFFF : 0, others = 0;
    for (const auto &slot : inv)
      if (const auto [of, number] = schematic::splitKind(slot.item); of == id && number >= 0)
        (slot.plain ? plain : others) |= 1u << number;
    schematic::setAtHand(id, plain ? plain : others);
  }
}

/** The level the player is in: the whole ServerLevel (ILevel is its first base), or null. */
void *serverLevel() {
  if (!S.levelOff || !S.player) return nullptr;
  const auto p = rd(reinterpret_cast<std::uintptr_t>(S.player) + S.levelOff);
  if (!heapPtr(p)) return nullptr;
  const auto vt = rd(p);
  if (!vt || vt < gCode.codeLo) return nullptr;
  const auto top = *reinterpret_cast<const std::int64_t *>(vt - 16);
  return reinterpret_cast<void *>(p + std::uintptr_t(top));
}

std::uintptr_t containerOf(std::uintptr_t actor);
int slotsAt(void *src, const BlockPos &pos);
std::optional<schematic::BlockExtra> blockEntityAt(void *src, const BlockPos &pos);

/**
 * Loads a block entity of the structure into the one at x, y, z: a CompoundTag read from the bytes (with this
 * position and the double chest's other half), then the block actor's own load, as when the chunk is read from the
 * save. False when there is no block actor there (yet) or the bytes did not read.
 */
bool loadBlockData(void *src, int x, int y, int z, const BlockData &d) {
  if (!gCode.blockData || !d) return false;
  void *level = serverLevel();
  if (!level) return false;
  const BlockPos pos{x, y, z};
  void *actor = virtualFn<GetBlockEntityFn>(src, kSlotGetBlockEntity)(src, &pos);
  const auto a = reinterpret_cast<std::uintptr_t>(actor);
  if (!a || !heapPtr(a)) return false;
  const auto load = slotOf(rd(a), kSlotActorLoad);
  if (load < gCode.codeLo || load >= gCode.codeHi) return false;
  const auto read = [&](nbt::Writer &w) {
    w.intTag("x", x);
    w.intTag("y", y);
    w.intTag("z", z);
    const std::string bytes = w.finish();
    struct Input { // StringByteInput
      std::uintptr_t vt;
      std::size_t position;
      const char *data;
      std::size_t size;
    } input{gCode.inputVt, 0, bytes.data(), bytes.size()};
    alignas(16) std::uintptr_t tag[4] = {gCode.tagVt, 0, 0, 0}; // vtable, std::map {begin, root, size}
    tag[1] = reinterpret_cast<std::uintptr_t>(&tag[2]);           // empty: begin is the end node
    const TagResult r = reinterpret_cast<TagLoadFn>(slotOf(gCode.tagVt, kSlotTagLoad))(tag, &input);
    const bool ok = (r.bytes[kResultOk] & 1) != 0;
    if (ok) {
      std::uintptr_t helper = gCode.helperVt; // DefaultDataLoadHelper: positions and ids as they are
      reinterpret_cast<ActorLoadFn>(load)(actor, level, tag, &helper);
    }
    reinterpret_cast<TagDtorFn>(slotOf(gCode.tagVt, 0))(tag); // complete destructor: frees the entries
    return ok;
  };
  // Before a joined chest reads its list it empties the slots in which it has something, by the numbers of the double chest:
  // those of the half that leads, whichever of the two it is. So this one leads while it reads.
  const bool joined = slotsAt(src, pos) == 2 * int(schematic::kChestSlots);
  bool lead = d.lead;
  if (joined && !d.paired)
    if (const auto now = blockEntityAt(src, pos)) lead = now->pairLead; // nothing said of it: as it is
  nbt::Writer w;
  if (d.nbt) {
    w.raw(*d.nbt);
    const auto has = [&](const char *key) { return d.nbt->find(key) != std::string::npos; };
    for (const char *own : {"LootTable", "CustomName"}) // a container that stands there already keeps its own else
      if (has("Items") && !has(own)) w.stringTag(own, "");
  }
  if (d.facing >= 0) w.byteTag("facing", d.facing);
  if (d.yaw) w.floatTag("Rotation", *d.yaw);
  if (d.paired) {
    w.intTag("pairx", d.pairX);
    w.intTag("pairz", d.pairZ);
  }
  if (d.paired || joined) w.byteTag("pairlead", lead || joined);
  const bool ok = read(w);
  if (ok && joined && !lead) {
    nbt::Writer back;
    back.byteTag("pairlead", 0);
    read(back);
  }
  (ok ? gBlockDataLoaded : gBlockDataFailed).fetch_add(1, std::memory_order_relaxed);
  return ok;
}

/** The game's IDataOutput, writing (through the game's own code) into out. */
struct TagOutput {
  std::uintptr_t vt;
  std::string *out;
};
void outputWriteBytes(void *self, const void *data, std::size_t n) {
  static_cast<TagOutput *>(self)->out->append(static_cast<const char *>(data), n);
}

/** A CompoundTag's entries as the game writes them (little-endian NBT), without the closing End. */
bool tagEntries(const void *tag, std::string &out) {
  out.clear();
  TagOutput o{reinterpret_cast<std::uintptr_t>(&gOutVtable[2]), &out};
  reinterpret_cast<TagWriteFn>(slotOf(gCode.tagVt, kSlotTagWrite))(tag, &o);
  if (out.empty() || out.back() != 0) return false;
  out.pop_back();
  return true;
}

/** The block entity at pos as the game saves it into a structure (id, x, y, z, contents…); false: none. */
bool blockEntityEntries(void *src, const BlockPos &pos, std::string &out) {
  const auto actor = reinterpret_cast<std::uintptr_t>(virtualFn<GetBlockEntityFn>(src, kSlotGetBlockEntity)(src, &pos));
  if (!actor || !heapPtr(actor)) return false;
  const auto save = slotOf(rd(actor), kSlotActorSave);
  if (save < gCode.codeLo || save >= gCode.codeHi) return false;
  alignas(16) std::uintptr_t tag[4] = {gCode.tagVt, 0, 0, 0};
  tag[1] = reinterpret_cast<std::uintptr_t>(&tag[2]);
  alignas(16) std::uint8_t context[16] = {kSaveContextStructure};
  const bool saved = reinterpret_cast<ActorSaveFn>(save)(reinterpret_cast<const void *>(actor), tag, context);
  const bool ok = saved && tagEntries(tag, out) && !out.empty();
  reinterpret_cast<TagDtorFn>(slotOf(gCode.tagVt, 0))(tag);
  return ok;
}

/** The block entity at pos, read as one of a structure is (pairDx, pairDz: in the world); null: none, or not to be read. */
std::optional<schematic::BlockExtra> blockEntityAt(void *src, const BlockPos &pos) {
  std::string entries;
  if (!gCode.save || !blockEntityEntries(src, pos, entries)) return std::nullopt;
  const std::string bytes = std::string("\x0a\0\0", 3) + entries + '\0'; // a compound without a name
  try {
    const auto root = nbt::parse({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()});
    if (const auto *c = root.tag ? root.tag->asCompound() : nullptr) return schematic::readBlockEntity(*c);
  } catch (const nbt::ParseError &) {
  }
  return std::nullopt;
}

/** How many slots the container at pos opens with (a double chest: those of both halves); 0: none there. */
int slotsAt(void *src, const BlockPos &pos) {
  const auto container = containerOf(reinterpret_cast<std::uintptr_t>(virtualFn<GetBlockEntityFn>(src, kSlotGetBlockEntity)(src, &pos)));
  const auto *c = reinterpret_cast<const void *>(container);
  return c ? virtualFn<ContainerSizeFn>(c, kSlotContainerSize)(c) : 0;
}

/**
 * Where the block at pos is right (have: the game's Block there): whether what only its block entity tells is as in the
 * projection too. False: nothing to compare, or not to be read now.
 */
bool readDataDiff(void *src, const schematic::PaletteIndex &pal, const schematic::McStructure &st, const schematic::Placement &p,
                  const schematic::BlockSpec &want, const BlockPos &pos, std::uintptr_t have, schematic::DataDiff &out) {
  out = {};
  const auto local = schematic::toLocal(pos.x - p.origin.x, pos.y - p.origin.y, pos.z - p.origin.z, st.size, p.transform);
  if (!local) return false;
  const auto it = st.blockExtras.find(st.index(local->x, local->y, local->z));
  const auto *file = it == st.blockExtras.end() ? nullptr : &it->second;
  if (!schematic::hasData(want, file)) return false;
  const schematic::Vec3i at{pos.x, pos.y, pos.z};
  const bool chest = schematic::chestKind(want.name) != 0;
  const auto side = chest ? schematic::chestSide(st, p, at) : std::nullopt;
  if (chest && !side) return false;
  const auto blockAt = [&](const BlockPos &c) {
    return pal.specOf(reinterpret_cast<std::uintptr_t>(virtualFn<GetBlockFn>(src, kSlotGetBlock)(src, &c)));
  };
  if (chest) { // as nearly all are: told without saving everything in it
    const int slots = slotsAt(src, pos);
    if (slots == schematic::kChestSlots && !*side) return true;
    if (slots == 2 * schematic::kChestSlots && *side) {
      const auto o = schematic::otherHalf(st, p, at);
      const auto beyond = o ? blockAt({2 * pos.x - o->x, pos.y, 2 * pos.z - o->z}) : std::nullopt;
      if (beyond && schematic::chestOf(*beyond) != schematic::chestOf(want)) return true; // it can be with no other
    }
  }
  const auto world = blockEntityAt(src, pos);
  if (!world) return false;
  if (!chest) {
    const auto spec = pal.specOf(have);
    if (!spec) return false;
    out = schematic::dataDiff(want, file, schematic::withData(*spec, *world), *world);
    return true;
  }
  const int now = schematic::sideOf(world->pairDx, world->pairDz);
  if (now == *side) return true;
  if (*side && !now) {
    // The other half has to stand there, the right way; or this one is only waiting for it. Read from a save, only the
    // half that leads knows of the other until their first tick.
    const auto o = schematic::otherHalf(st, p, at);
    if (!o) return false;
    const BlockPos there{o->x, o->y, o->z};
    const auto beside = blockAt(there);
    if (!beside || schematic::chestOf(*beside) != schematic::chestOf(want)) return false;
    const auto other = blockEntityAt(src, there);
    if (!other) return false;
    if (other->pairDx == pos.x - there.x && other->pairDz == pos.z - there.z) return true;
  }
  out.what = schematic::DataDiff::What::Pair;
  out.want = *side, out.have = now;
  return true;
}

/**
 * Players are told what a block entity holds (a sign's text, a double chest's other half, the item in a frame) only
 * along with their block: this one, which is there already and gets something else into it, once more.
 */
void tellAgain(void *src, const PlaceOp &op) { setBlock(src, op, kFlagsTell); }

/** Of the things in a container, to know them by later: what lies in which slot, how many, how named. 0: it is empty. */
std::uint64_t contentsSum(const schematic::BlockExtra &e) {
  if (e.items.empty() && e.loot.empty()) return 0;
  std::uint64_t h = 14695981039346656037ull;
  const auto add = [&](std::string_view bytes) {
    for (const unsigned char c : bytes) h = (h ^ c) * 1099511628211ull;
    h = (h ^ 0x100) * 1099511628211ull; // where it ends
  };
  for (const auto &s : e.slots) add(std::to_string(s.slot)), add(s.id), add(std::to_string(s.count)), add(s.name);
  for (const auto &[id, count] : e.items) add(id), add(std::to_string(count));
  add(e.loot);
  return h ? h : 1;
}

/** The block entity in op's cell, to be loaded there again; none: there is none, or it is not to be read. */
std::optional<BlockData> heldAt(void *src, const PlaceOp &op, std::uint64_t *contents = nullptr) {
  const auto e = blockEntityAt(src, {op.x, op.y, op.z});
  if (!e) return std::nullopt;
  if (contents) *contents = contentsSum(*e);
  BlockData d;
  d.nbt = e->nbt;
  d.facing = e->facing;
  d.yaw = e->yaw;
  if (e->pairDx || e->pairDz) d.paired = true, d.lead = e->pairLead, d.pairX = op.x + e->pairDx, d.pairZ = op.z + e->pairDz;
  return d ? std::optional(std::move(d)) : std::nullopt;
}

/**
 * Takes the items out of the block entity in op's cell: as its block goes, the game throws them on the ground; the loot
 * nobody has looked at yet as well, which it makes up at that moment.
 */
bool emptyOut(void *src, const PlaceOp &op) {
  static const auto nothing = [] {
    nbt::Writer w;
    w.beginList("Items", nbt::TagType::Compound); // a chest keeps what it has when there is no list
    w.endList();
    return std::make_shared<const std::string>(w.bytes());
  }();
  BlockData d;
  d.nbt = nothing;
  return loadBlockData(src, op.x, op.y, op.z, d);
}

// ---- chests ----------------------------------------------------------------------------------------------
// A chest joins one like it beside it only as it goes in, the first it finds (schematic/Chests.h); a mere turn joins
// nothing. And players, who are told of a tick's changes chunk by chunk, let it join on their side in that order. So
// beside one like it that is not its other half, it goes in turned aside, and is turned back a tick later (runChests).
// Its other half then comes with what the one that leads holds: loaded with where that is, the two join in the next tick.

schematic::Chest chestOfBlock(std::uintptr_t block, const schematic::PaletteIndex &pal) {
  if (!schematic::chestKind(pal.nameOf(block))) return {};
  const auto spec = pal.specOf(block);
  return spec ? schematic::chestOf(*spec) : schematic::Chest{};
}

schematic::Chest chestAt(void *src, int x, int y, int z, const schematic::PaletteIndex &pal) {
  PlaceOp at;
  at.x = x, at.y = y, at.z = z;
  return chestOfBlock(reinterpret_cast<std::uintptr_t>(getBlock(src, at)), pal);
}

/** Notes that the chest in op's cell is changed in this tick. */
void chestChanged(const PlaceOp &op) {
  if (S.chestsTick != S.ticks) S.chestsChanged.clear(), S.chestsTick = S.ticks;
  S.chestsChanged.insert(packPos(op.x, op.y, op.z));
}

/**
 * Of two beside each other in different chunks only one is changed in a tick: the players may hear of the later one
 * first, and it would join the other as that was before.
 */
bool besideChanged(const PlaceOp &op) {
  if (S.chestsTick != S.ticks) return false;
  const auto changed = [&](int dx, int dz) {
    const int x = op.x + dx, z = op.z + dz;
    return (x >> 4 != op.x >> 4 || z >> 4 != op.z >> 4) && S.chestsChanged.count(packPos(x, op.y, z));
  };
  return changed(1, 0) || changed(-1, 0) || changed(0, 1) || changed(0, -1);
}

/** Which side of op its other half belongs on (schematic::sideOf); 0: it is a single one. */
int halfSide(const PlaceOp &op, const BlockData &d) {
  return d.paired ? schematic::sideOf(d.pairX - op.x, d.pairZ - op.z) : 0;
}

/** The chest `spec`, as it is or else turned, so that nothing beside op's cell joins it but the half on side `half`; 0: none. */
std::uintptr_t joinsNone(void *src, const PlaceOp &op, const schematic::BlockSpec &spec, int half,
                         const schematic::PaletteIndex &pal) {
  const auto own = schematic::chestOf(spec);
  for (const int front : {own.front, 2, 3, 4, 5}) {
    auto chest = own;
    chest.front = front;
    const auto row = schematic::chestRow(front);
    const auto other = [&](int k) {
      return !(chest == own && half && schematic::sideOf(row.x * k, row.z * k) == half) &&
             chestAt(src, op.x + row.x * k, op.y, op.z + row.z * k, pal) == chest;
    };
    if (other(1) || other(-1)) continue;
    if (const auto m = pal.find(schematic::chestFacing(spec, front)); m && chestOfBlock(m->handle, pal) == chest) return m->handle;
  }
  return 0;
}

/** Whether the chest in op's cell is joined with another than the half it belongs with. */
bool joinedWrong(void *src, const PlaceOp &op, const BlockData &d, const schematic::PaletteIndex &pal) {
  const auto chest = chestAt(src, op.x, op.y, op.z, pal);
  if (!chest || slotsAt(src, {op.x, op.y, op.z}) != 2 * schematic::kChestSlots) return false;
  if (!d.paired) return true;
  if (chestAt(src, 2 * op.x - d.pairX, op.y, 2 * op.z - d.pairZ, pal) != chest) return false; // it can be with no other
  const auto now = blockEntityAt(src, {op.x, op.y, op.z});
  return now && (now->pairDx || now->pairDz) && schematic::sideOf(now->pairDx, now->pairDz) != halfSide(op, d);
}

/** Loads what goes into op's chest, d, into what stands there till it is turned: nothing gets lost if that is all that comes. */
void loadAside(void *src, const PlaceOp &op, BlockData d) {
  d.paired = false;
  loadBlockData(src, op.x, op.y, op.z, d);
}

/** Where the two halves of op's double chest stand, each still alone: has them join. */
void joinHalves(void *src, const PlaceOp &op, const BlockData &d, const schematic::PaletteIndex &pal) {
  if (!d.paired) return;
  PlaceOp other = op;
  other.x = d.pairX, other.z = d.pairZ;
  const auto alone = [&](const PlaceOp &at) { return slotsAt(src, {at.x, at.y, at.z}) == schematic::kChestSlots; };
  const auto chest = chestAt(src, op.x, op.y, op.z, pal);
  if (!chest || chestAt(src, other.x, other.y, other.z, pal) != chest || !alone(op) || !alone(other)) return;
  const auto &first = d.lead ? op : other, &second = d.lead ? other : op;
  auto held = heldAt(src, first);
  if (!held) return;
  held->paired = held->lead = true;
  held->pairX = second.x, held->pairZ = second.z;
  loadBlockData(src, first.x, first.y, first.z, *held);
}

/**
 * Takes a chest out that is joined with the wrong one, and puts it in again (runChests): op, with d or, if not `load`, with
 * what it holds now. Another kind of chest stands there for a tick: one that is only turned stays joined, on the players'
 * side too; and water in its cell stays.
 */
bool resetChest(void *src, const PlaceOp &op, const BlockData &d, bool load, int flags, const schematic::PaletteIndex &pal) {
  const auto held = heldAt(src, op);
  const bool plain = schematic::chestKind(pal.nameOf(op.block)) == 1;
  const auto kind = pal.find(schematic::BlockSpec{plain ? "minecraft:trapped_chest" : "minecraft:chest", {}});
  const auto spec = kind ? pal.specOf(kind->handle) : std::nullopt;
  PlaceOp now = op;
  now.block = spec ? joinsNone(src, op, *spec, 0, pal) : 0;
  if (!held || !now.block || !emptyOut(src, op)) return false;
  if (!setBlock(src, now, kFlagsPaste)) return loadBlockData(src, op.x, op.y, op.z, *held), false;
  chestChanged(op);
  auto data = d;
  if (!load) data.nbt = held->nbt;
  loadAside(src, op, data);
  S.chests.push_back({op, std::move(data), true, flags, src, now.block, S.ticks + 1});
  return true;
}

enum class ChestSet { No, Done, Later };

/** setBlock for a chest whose other half is known (d), not besideChanged. Later: runChests sees to the rest, and loads d if `load`. */
ChestSet setChest(void *src, const PlaceOp &op, const BlockData &d, bool load, int flags, const schematic::PaletteIndex &pal) {
  PlaceOp now = op;
  if (pal.nameOf(reinterpret_cast<std::uintptr_t>(getBlock(src, op))) == pal.nameOf(op.block)) { // only turned: joins nothing
    if (slotsAt(src, {op.x, op.y, op.z}) == 2 * schematic::kChestSlots && resetChest(src, op, d, load, flags, pal)) return ChestSet::Later;
  } else if (const auto spec = pal.specOf(op.block)) {
    if (const auto aside = joinsNone(src, op, *spec, halfSide(op, d), pal)) now.block = aside; // none: as the game has it
  }
  if (!setBlock(src, now, flags)) return ChestSet::No;
  chestChanged(op);
  if (now.block == op.block) return ChestSet::Done;
  if (load) loadAside(src, op, d);
  S.chests.push_back({op, d, load, flags, src, now.block, S.ticks + 1});
  return ChestSet::Later;
}

/** The chests set aside a tick ago: as they are to stand, with what they hold, joined with their other half. */
void runChests(void *src, const schematic::PaletteIndex &pal) {
  for (auto &c : std::exchange(S.chests, {})) {
    const bool here = c.source == src && (!gCode.chunks || virtualFn<GetChunkFn>(src, gSlots.getChunkXZ)(src, c.op.x >> 4, c.op.z >> 4));
    if (!here || S.ticks < c.at || besideChanged(c.op)) {
      if (here) c.at = std::max(c.at, S.ticks + 1);
      S.chests.push_back(std::move(c));
      continue;
    }
    if (reinterpret_cast<std::uintptr_t>(getBlock(src, c.op)) != c.now) continue; // someone was quicker
    const bool other = pal.nameOf(c.now) != pal.nameOf(c.op.block);
    if (other && c.load) emptyOut(src, c.op); // else its things fall out as it goes
    const auto set = setChest(src, c.op, c.data, c.load, c.flags, pal);
    if (set == ChestSet::No && other && c.load) loadAside(src, c.op, c.data);
    if (set != ChestSet::Done) continue;
    if (c.load) loadBlockData(src, c.op.x, c.op.y, c.op.z, c.data);
    joinHalves(src, c.op, c.data, pal);
  }
}

bool isOneOf(const std::unordered_set<std::uintptr_t> *handles, std::uintptr_t block) {
  return handles && handles->count(block);
}

bool isRailBlock(const std::unordered_set<std::uintptr_t> *rails, const void *block) {
  return isOneOf(rails, reinterpret_cast<std::uintptr_t>(block));
}

/** Sets a rail again when the world has a rail there turned another way. */
bool fixRail(void *src, const PlaceOp &op, const std::unordered_set<std::uintptr_t> *rails, int flags) {
  const auto *now = getBlock(src, op);
  if (now == reinterpret_cast<const void *>(op.block) || !isRailBlock(rails, now)) return false;
  return setBlock(src, op, flags);
}

/**
 * Takes a block off and sets it again, telling no neighbour: since 1.26.51 the game works out the corner of stairs, the
 * sides fences and panes join and redstone dust's sides as it sets them, from the blocks there at that moment.
 */
void refit(void *src, const PlaceOp &op, std::uintptr_t air, const std::unordered_set<std::uintptr_t> *fitted,
           const schematic::PaletteIndex &pal) {
  const auto now = reinterpret_cast<std::uintptr_t>(getBlock(src, op));
  if (!now || !fitted || !fitted->count(now) || pal.nameOf(now) != pal.nameOf(op.block)) return; // changed since
  PlaceOp water = op;
  water.extra = true;
  water.block = gCode.extra ? reinterpret_cast<std::uintptr_t>(getBlock(src, water)) : 0;
  PlaceOp gone = op;
  gone.block = air;
  if (!setBlock(src, gone, kFlagsPaste)) return;
  PlaceOp again = op;
  again.block = now; // as it is, so what the redstone made of it meanwhile stays
  setBlock(src, again, kFlagsPaste);
  if (water.block && water.block != air && reinterpret_cast<std::uintptr_t>(getBlock(src, water)) != water.block)
    setBlock(src, water, kFlagsPaste); // the water in it went with the block
}

constexpr std::size_t kUndoMax = 2000000; // blocks kept for undo, all pastes together (24 bytes each)
constexpr std::size_t kUndoHeld = 64 << 20; // bytes of what they held

/** Room for one more in the newest undo record: older pastes go first. */
bool undoRoom() {
  const auto full = [] {
    std::size_t blocks = 0, bytes = 0;
    for (const auto &r : S.undo) blocks += r.old.size(), bytes += r.bytes;
    return blocks >= kUndoMax || bytes >= kUndoHeld;
  };
  while (S.undo.size() > 1 && full()) S.undo.erase(S.undo.begin());
  return !S.undo.empty() && !full();
}

/** The newest undo record of this dimension (rend: none). */
auto newestUndo(const void *src) {
  return std::find_if(S.undo.rbegin(), S.undo.rend(), [&](const Server::UndoRecord &r) { return r.source == src; });
}

/** The newest `records` of them as ops putting the old blocks back, newest change first; dropped from the records. */
std::shared_ptr<const std::vector<PlaceOp>> takeUndo(void *src, int records, std::shared_ptr<const std::vector<BlockData>> &data) {
  std::vector<PlaceOp> ops;
  std::vector<BlockData> held;
  S.undoFilled.clear();
  for (; records > 0; records--) {
    const auto newest = newestUndo(src);
    if (newest == S.undo.rend()) break;
    auto rec = std::move(*newest);
    S.undo.erase(std::next(newest).base());
    const auto first = std::uint32_t(held.size());
    held.insert(held.end(), std::make_move_iterator(rec.data.begin()), std::make_move_iterator(rec.data.end()));
    S.undoFilled.insert(rec.filled.begin(), rec.filled.end());
    ops.reserve(ops.size() + rec.old.size());
    for (auto it = rec.old.rbegin(); it != rec.old.rend(); ++it) {
      PlaceOp op;
      op.x = it->x;
      op.y = it->y;
      op.z = it->z;
      op.block = it->block;
      op.extra = it->extra;
      op.data = it->data ? first + it->data : 0;
      if (op.extra && !ops.empty() && !ops.back().extra && ops.back().x == op.x && ops.back().y == op.y && ops.back().z == op.z)
        ops.back().wet = true; // what stood there had this in it
      ops.push_back(op);
    }
  }
  data = std::make_shared<const std::vector<BlockData>>(std::move(held));
  return std::make_shared<const std::vector<PlaceOp>>(std::move(ops));
}

/** What is left of an undo that was not through (stopped, or something else is pasted now): to be undone another time. */
bool keepUndo() {
  if (!S.undoing || !S.paste.active || !S.pasteOps) return false;
  auto left = std::move(S.pasteRetry); // in the order they were to come
  left.insert(left.end(), S.pasteNext.begin(), S.pasteNext.end());
  left.insert(left.end(), S.pasteOps->begin() + std::ptrdiff_t(S.pasteCursor), S.pasteOps->end());
  S.pasteRetry.clear();
  if (left.empty()) return false;
  auto &rec = S.undo.emplace_back();
  rec.source = S.pasteSource;
  rec.old.reserve(left.size());
  for (auto it = left.rbegin(); it != left.rend(); ++it) rec.old.push_back({it->block, it->x, it->y, it->z, it->extra, it->data});
  if (S.pasteData) rec.data = *S.pasteData;
  rec.filled = std::move(S.undoFilled);
  rec.bytes = 48 * rec.filled.size();
  for (const auto &d : rec.data) rec.bytes += sizeof(BlockData) + (d.nbt ? d.nbt->size() : 0);
  S.undoFilled.clear();
  return true;
}

void runPaste(void *src, std::shared_ptr<const std::vector<PlaceOp>> ops,
              const std::shared_ptr<const std::vector<BlockData>> &data, std::uint64_t gen, bool stop, bool undo,
              const std::unordered_set<std::uintptr_t> *rails, const std::unordered_set<std::uintptr_t> *fitted,
              const schematic::PaletteIndex *pal) {
  // What the paste has filled holds now: at the undo, what still holds that goes with it, and what does not has got
  // things of the player's into it, which fall out as from any block taken away. True: all is noted.
  const auto noteFilled = [src](Clock::time_point until) {
    for (; !S.pasteFilled.empty() && !S.undo.empty(); S.pasteFilled.pop_back()) {
      if (Clock::now() > until) return false;
      const auto &op = S.pasteFilled.back();
      const auto e = blockEntityAt(src, {op.x, op.y, op.z});
      auto &rec = S.undo.back();
      if (const auto sum = e ? contentsSum(*e) : 0; sum && rec.bytes < kUndoHeld) rec.filled.emplace(packPos(op.x, op.y, op.z), sum), rec.bytes += 48;
    }
    return true;
  };
  const auto turning = [src](std::uint64_t after) { // chests set aside, to be turned back in a tick later than that
    return std::any_of(S.chests.begin(), S.chests.end(), [&](const auto &c) { return c.source == src && c.at > after; });
  };
  if (gen != S.pasteGen) {
    if (undo && !src) return; // the list is built from the records of this dimension: wait for it
    if (src && !stop && turning(S.ticks)) return; // the last one's chests first
    if (src && src == S.pasteSource) noteFilled(Clock::now() + std::chrono::milliseconds(50));
    const bool more = keepUndo() && S.undo.back().source == src; // asked for the next one while one still went on: both
    S.pasteGen = gen;
    S.undoing = undo;
    S.pasteData = undo ? nullptr : data;
    if (undo) ops = takeUndo(src, more ? 2 : 1, S.pasteData);
    else if (ops && !ops->empty()) {
      S.undo.emplace_back().source = src;
      if (S.undo.size() > 20) S.undo.erase(S.undo.begin());
    }
    S.pasteOps = ops;
    S.pasteFillLater.clear();
    S.pasteNext.clear();
    S.pasteHalves.clear();
    S.pasteRails.clear();
    S.pasteFixPasses = 0;
    S.pasteFitted.clear();
    S.pasteFitCursor = 0;
    S.pasteAway.clear();
    S.pasteAgain = false;
    S.pasteFilled.clear();
    S.pasteBox = {INT_MAX, INT_MIN, INT_MAX, INT_MIN};
    if (ops)
      for (const auto &op : *ops) {
        S.pasteBox[0] = std::min(S.pasteBox[0], op.x), S.pasteBox[1] = std::max(S.pasteBox[1], op.x);
        S.pasteBox[2] = std::min(S.pasteBox[2], op.z), S.pasteBox[3] = std::max(S.pasteBox[3], op.z);
      }
    S.pasteSource = src;
    S.pasteRetry.clear();
    S.pasteCursor = 0;
    S.paste = {};
    S.paste.active = ops && !ops->empty();
    S.paste.total = ops ? ops->size() : 0;
    S.paste.undo = undo;
  }
  if (stop && S.paste.active) {
    if (src && src == S.pasteSource) noteFilled(Clock::now() + std::chrono::milliseconds(50));
    keepUndo();
    S.paste.active = false;
  }
  if (!S.paste.active || !S.pasteOps || !src) return;
  S.paste.away = src != S.pasteSource;
  if (S.paste.away) return;
  int minY = -1 << 30, maxY = 1 << 30;
  if (gCode.minHeightOff && gCode.maxHeightOff) {
    minY = *reinterpret_cast<const std::int16_t *>(reinterpret_cast<std::uintptr_t>(src) + gCode.minHeightOff);
    maxY = *reinterpret_cast<const std::int16_t *>(reinterpret_cast<std::uintptr_t>(src) + gCode.maxHeightOff);
  }
  const auto deadline = Clock::now() + std::chrono::milliseconds(5);
  const auto dataOf = [](const PlaceOp &op) -> const BlockData * {
    return op.data && S.pasteData && op.data <= S.pasteData->size() ? &(*S.pasteData)[op.data - 1] : nullptr;
  };
  const auto filled = [](const PlaceOp &op) {
    S.paste.filled++;
    if (!S.undoing) S.pasteFilled.push_back(op);
  };
  auto fill = [&](const PlaceOp &op, bool again) {
    const auto *d = dataOf(op);
    if (!d) return;
    if (loadBlockData(src, op.x, op.y, op.z, *d)) filled(op);
    else if (again) S.pasteFillLater.push_back(op);
  };
  for (const auto &op : std::exchange(S.pasteFillLater, {})) {
    if (getBlock(src, op) == reinterpret_cast<const void *>(op.block)) tellAgain(src, op);
    fill(op, false);
  }
  const auto airBlock = pal ? pal->find(schematic::BlockSpec{"minecraft:air", {}}) : std::nullopt;
  const std::uintptr_t air = airBlock ? airBlock->handle : 0;
  const auto remember = [](const PlaceOp &op, std::uintptr_t old, const std::optional<BlockData> &held = {}) { // for the undo
    if (S.undoing || !old || S.undo.empty()) return;
    auto &rec = S.undo.back();
    if (!undoRoom()) {
      rec.partial = true;
      return;
    }
    if (held) rec.data.push_back(*held), rec.bytes += sizeof(BlockData) + (held->nbt ? held->nbt->size() : 0);
    rec.old.push_back({old, op.x, op.y, op.z, op.extra, held ? std::uint32_t(rec.data.size()) : 0});
  };
  // The second layer of a block's cell: what it holds (the water in a stair), 0 for nothing. LevelChunk::setBlock leaves
  // it, moves water the block goes into there, and lets it out into the first layer where air comes in.
  const auto second = [&](const PlaceOp &op) {
    PlaceOp in = op;
    in.extra = true;
    in.data = 0;
    in.block = op.extra || !gCode.extra || !air ? 0 : reinterpret_cast<std::uintptr_t>(getBlock(src, in));
    if (in.block == air) in.block = 0;
    return in;
  };
  const auto dry = [&](PlaceOp in) {
    in.block = air;
    return setBlock(src, in, kFlagsPaste);
  };
  // A fence, stairs, redstone dust… right outside the paste joins what was put (or taken away) next to it; so does one
  // that went in in an earlier round, across the edge of a chunk that was not loaded then.
  const auto fitOutside = [&](const PlaceOp &op) {
    if (op.extra || !fitted) return;
    const auto beside = [&](int dx, int dz) {
      PlaceOp out;
      out.x = op.x + dx, out.y = op.y, out.z = op.z + dz;
      out.block = reinterpret_cast<std::uintptr_t>(getBlock(src, out));
      if (isOneOf(fitted, out.block)) S.pasteFitted.push_back({out, true});
    };
    const auto edge = [&](int at, int end, int inChunk) { return at == end || (S.pasteAgain && (at & 15) == inChunk); };
    if (edge(op.x, S.pasteBox[0], 0)) beside(-1, 0);
    if (edge(op.x, S.pasteBox[1], 15)) beside(1, 0);
    if (edge(op.z, S.pasteBox[2], 0)) beside(0, -1);
    if (edge(op.z, S.pasteBox[3], 15)) beside(0, 1);
  };
  // Whether op's chunk is loaded (not known: taken as so), and was when this round came to it first: what is to go into a
  // cell must go in in order. Where none is loaded, the game answers that there is air.
  auto here = [src, x = INT_MIN, z = INT_MIN, is = true](const PlaceOp &op) mutable {
    if (gCode.chunks && (op.x >> 4 != x || op.z >> 4 != z)) {
      x = op.x >> 4, z = op.z >> 4;
      const auto chunk = packPos(x, 0, z);
      is = !S.pasteAway.count(chunk) && virtualFn<GetChunkFn>(src, gSlots.getChunkXZ)(src, x, z);
      if (!is) S.pasteAway.insert(chunk);
    }
    return is;
  };
  const auto retry = [&](PlaceOp op) { // the game does not want the block there: a few times more
    if (gCode.chunks && ++op.tries > 3)
      S.paste.refused++;
    else
      S.pasteRetry.push_back(op);
  };
  const auto &list = *S.pasteOps;
  bool slow = false; // a block entity was read or loaded: look at the clock
  const auto next = std::exchange(S.pasteNext, {});
  std::size_t nextDone = 0;
  for (int n = 0, seen = 0; (nextDone < next.size() || S.pasteCursor < list.size()) && n < 4096; n++, seen++) {
    if ((std::exchange(slow, false) || (seen & 63) == 63) && Clock::now() > deadline) break;
    const auto &op = nextDone < next.size() ? next[nextDone++] : list[S.pasteCursor++];
    if (!S.undoing && !blockExists(op)) continue;
    if (op.y < minY || op.y >= maxY) {
      S.paste.outside++;
      continue;
    }
    if (!here(op)) { // once it is loaded
      S.pasteRetry.push_back(op);
      n--; // no work: many of them a tick
      continue;
    }
    const auto *data = dataOf(op);
    const bool chest = data && pal && gCode.save && !op.extra && schematic::chestKind(pal->nameOf(op.block));
    const auto waits = [&](const PlaceOp &o) { return o.x == op.x && o.y == op.y && o.z == op.z; };
    if ((chest && besideChanged(op)) || (op.extra && std::any_of(S.pasteNext.rbegin(), S.pasteNext.rend(), waits))) { // its water with it
      S.pasteNext.push_back(op);
      continue;
    }
    const auto water = second(op);
    const bool dried = water.block && !op.wet && dry(water);
    if (dried) remember(water, water.block);
    const auto before = reinterpret_cast<std::uintptr_t>(getBlock(src, op));
    bool same = before == op.block;
    std::uint64_t contents = 0;
    auto held = !op.extra && before != air && (!same || data) ? heldAt(src, op, &contents) : std::nullopt;
    const auto isIn = [&, at = packPos(op.x, op.y, op.z)](const Server::Filled &list) {
      const auto [from, to] = list.equal_range(at);
      return std::any_of(from, to, [&](const auto &e) { return e.second == contents; });
    };
    if (held && !S.undoing) { // a double chest: its second half is alone by the time it is looked at
      if (const auto it = S.pasteHalves.find(packPos(op.x, op.y, op.z)); it != S.pasteHalves.end())
        held->paired = true, held->lead = it->second.lead, held->pairX = it->second.x, held->pairZ = it->second.z;
      else if (held->paired)
        S.pasteHalves[packPos(held->pairX, op.y, held->pairZ)] = {op.x, op.z, !held->lead};
    }
    slow = held || data;
    const bool others = S.undoing && contents && !isIn(S.undoFilled); // things put into it since: they fall out
    if ((others || (contents && !S.undoing && !undoRoom())) && pal && endsWith(pal->nameOf(before), "shulker_box")) {
      S.paste.kept++; // the game lets nothing fall out of a box it takes away
      continue;
    }
    if (contents && !S.undoing && std::none_of(S.undo.begin(), S.undo.end(), [&](const auto &r) { return isIn(r.filled); }) && undoRoom())
      S.paste.covered++;
    if (others && air && data && pal && pal->nameOf(before) == pal->nameOf(op.block)) { // it would not go, only turn
      PlaceOp gone = op;
      gone.block = air;
      if (setBlock(src, gone, kFlagsPaste)) same = false;
    }
    if (same) {
      (dried ? S.paste.placed : S.paste.same)++;
      if (data) {
        if (held) remember(op, before, held);
        if (chest && joinedWrong(src, op, *data, *pal) && setChest(src, op, *data, true, kFlagsPaste, *pal) == ChestSet::Later) {
          filled(op);
          continue;
        }
        tellAgain(src, op);
        fill(op, true);
        if (chest) joinHalves(src, op, *data, *pal);
      }
      if (!op.extra && isOneOf(fitted, op.block)) S.pasteFitted.push_back({op, true});
      if (S.pasteAgain) fitOutside(op); // those across the chunk's edge saw nothing here, an earlier round
      continue;
    }
    // What the undo puts back need not lie about as well, nor what the paste brought.
    const bool emptied = contents && !others && (S.undoing || undoRoom()) && emptyOut(src, op);
    const int flags = op.update ? kFlagsPrint : kFlagsPaste;
    const auto set = chest ? setChest(src, op, *data, true, flags, *pal) : setBlock(src, op, flags) ? ChestSet::Done : ChestSet::No;
    if (set == ChestSet::No && emptied) loadBlockData(src, op.x, op.y, op.z, *held);
    if (set != ChestSet::No) {
      S.paste.placed++;
      S.pasteFixPasses = 0;
      if (water.block && !dried) remember(water, water.block); // before the block: the undo goes backwards, and dries it too
      remember(op, before, held);
      if (!op.wet)
        if (const auto moved = second(op); moved.block) dry(moved); // the water the block went into
      if (set == ChestSet::Done) fill(op, true);
      else filled(op);
      if (set == ChestSet::Done && chest) joinHalves(src, op, *data, *pal); // one that was only turned joined nothing
      if (isRailBlock(rails, reinterpret_cast<const void *>(op.block))) S.pasteRails.push_back(op);
      if (!op.extra && isOneOf(fitted, op.block)) S.pasteFitted.push_back({op, false});
      fitOutside(op);
    } else if (op.extra) {
      S.paste.same++; // water cannot be set there: not tried again
    } else if (isOneOf(fitted, op.block) && isOneOf(fitted, before) && pal && pal->nameOf(op.block) == pal->nameOf(before)) {
      S.paste.same++; // fitted to the blocks around it, the stair came out as it was
      S.pasteFitted.push_back({op, true});
    } else {
      retry(op);
    }
  }
  S.pasteNext.insert(S.pasteNext.end(), next.begin() + std::ptrdiff_t(nextDone), next.end());
  if (S.pasteCursor >= list.size() && S.pasteNext.empty()) { // a round is through: what it did is still loaded
    if (S.pasteFitCursor < S.pasteFitted.size()) {
      if (!air) return; // the block list is being read
      for (int n = 0; S.pasteFitCursor < S.pasteFitted.size() && ((n & 63) != 63 || Clock::now() <= deadline); n++) {
        const auto &[op, stood] = S.pasteFitted[S.pasteFitCursor++];
        const auto was = reinterpret_cast<std::uintptr_t>(getBlock(src, op));
        const auto water = second(op);
        refit(src, op, air, fitted, *pal);
        if (!stood || reinterpret_cast<std::uintptr_t>(getBlock(src, op)) == was) continue;
        if (water.block) remember(water, water.block);
        remember(op, was);
      }
    } else if (S.pasteFixPasses < 2 && !S.pasteRails.empty()) {
      for (const auto &op : S.pasteRails) fixRail(src, op, rails, kFlagsPaste);
      S.pasteFixPasses++;
    } else if (S.pasteRetry.empty() && S.pasteFillLater.empty()) {
      S.paste.active = turning(0) || !noteFilled(deadline); // the last chests are turned back in the next tick
      S.paste.finished = !S.paste.active;
    } else if (!turning(0) && noteFilled(deadline) && S.ticks >= S.pasteNextRetry && !gPaused.load(std::memory_order_relaxed)) {
      // the rest again every two seconds
      S.pasteOps = std::make_shared<const std::vector<PlaceOp>>(std::move(S.pasteRetry));
      S.pasteRetry.clear();
      S.pasteCursor = 0;
      S.pasteFitted.clear();
      S.pasteFitCursor = 0;
      S.pasteAway.clear();
      S.pasteAgain = true;
      S.pasteNextRetry = S.ticks + 40;
    }
  }
  const auto rest = S.pasteOps ? S.pasteOps->size() - S.pasteCursor : 0;
  S.paste.left = S.pasteRetry.size() + S.pasteNext.size() + rest;
  S.paste.waiting = S.pasteRetry.size() + (S.pasteAgain ? rest : 0);
}

/** Index of a slot holding item (at least n), preferring the hand, then the hotbar; plain: with no data of its own. */
int findItem(const std::vector<InvSlot> &inv, const std::string &item, int n, int selected, bool plain = false) {
  const auto fits = [&](const InvSlot &s) { return s.item == item && s.count >= n && (s.plain || !plain); };
  if (selected >= 0 && fits(inv[std::size_t(selected)])) return selected;
  for (int i = 0; i < kInventorySlots; i++)
    if (fits(inv[std::size_t(i)])) return i;
  return -1;
}

/** Where to take `n` plain ones from: one stack that has them all, else several together. Empty: not carried. */
std::vector<int> findItems(const std::vector<InvSlot> &inv, const std::string &item, int n, int selected) {
  if (const int one = findItem(inv, item, n, selected, true); one >= 0) return {one};
  std::vector<int> from;
  for (int i = 0; i < kInventorySlots && n > 0; i++) {
    const auto &s = inv[std::size_t(i)];
    if (s.item != item || !s.plain || s.count <= 0) continue;
    from.push_back(i);
    n -= s.count;
  }
  if (n > 0) from.clear();
  return from;
}

/** What a bed or banner made of this item holds: its colour (ItemKinds.h); null for other items. */
std::shared_ptr<const std::string> colorData(std::string_view item) {
  const auto [id, number] = schematic::splitKind(item);
  if (number < 0) return nullptr;
  nbt::Writer w;
  if (id == "minecraft:bed") w.byteTag("color", std::int8_t(number));
  else if (id == "minecraft:banner") w.intTag("Base", number);
  else return nullptr;
  return std::make_shared<const std::string>(w.bytes());
}

void runPrinter(void *src, const std::shared_ptr<const std::vector<PrintOp>> &plan, int rate,
                const std::shared_ptr<const std::unordered_set<std::uintptr_t>> &replaceable,
                const std::unordered_set<std::uintptr_t> *rails, std::string &missing, std::uint64_t &printed) {
  S.printBudget = std::min(S.printBudget + rate / 20.0, rate / 20.0 + 2.0);
  if (S.printBudget < 1 || !plan || plan->empty() || !replaceable) return;
  const bool free = creative(); // creative: nothing is taken from the inventory
  std::vector<InvSlot> inv;
  if (!free) {
    if (!S.inventory || !gCode.sendInventory) return;
    inv = readInventory();
    if (inv.empty()) return;
  }
  const int selected = free ? -1 : selectedSlot();
  bool changed = false;
  if (S.ticks >= S.railTriesReset) { // a rail the game turned back may be tried again later
    S.railTries.clear();
    S.railTriesReset = S.ticks + 200;
  }
  for (const auto &op : *plan) {
    if (S.printBudget < 1) break;
    if (!blockExists(op.place)) continue;
    if (op.fix) {
      auto &tries = S.railTries[packPos(op.place.x, op.place.y, op.place.z)];
      if (tries >= 3) continue;
      if (fixRail(src, op.place, rails, kFlagsPrint)) {
        tries++;
        S.printBudget -= 1;
      }
      continue;
    }
    const auto *now = getBlock(src, op.place);
    if (now == reinterpret_cast<const void *>(op.place.block)) continue;
    const auto cell = packPos(op.place.x, op.place.y, op.place.z) * 2 + (op.place.extra ? 1 : 0);
    if (auto it = S.placedAt.find(cell); it != S.placedAt.end() && S.ticks < it->second.next) continue;
    if (op.place.extra) { // water into a block: the block must be there
      PlaceOp main = op.place;
      main.extra = false;
      if (replaceable->count(reinterpret_cast<std::uintptr_t>(getBlock(src, main)))) continue;
    } else if (const auto there = reinterpret_cast<std::uintptr_t>(now); op.from ? there != op.from : !replaceable->count(there)) {
      continue;
    }
    // The block goes in as new: a full shulker box or a renamed chest is not used up for it.
    const auto from = free ? std::vector<int>{} : findItems(inv, op.item, op.count, selected);
    if (!free && from.empty()) {
      if (missing.empty())
        missing = schematic::displayName(op.item, true) +
                  (findItem(inv, op.item, op.count, selected) >= 0 ? "（装着东西的、改过名的不用）" : "");
      continue;
    }
    if (op.leans && !schematic::easy::isHeld(op.leans, {op.place.x, op.place.y, op.place.z}, [&](const schematic::Vec3i &p) {
          PlaceOp at = op.place;
          at.x = p.x, at.y = p.y, at.z = p.z;
          return !replaceable->count(reinterpret_cast<std::uintptr_t>(getBlock(src, at)));
        }))
      continue;
    if (S.placedAt.size() > 4096) std::erase_if(S.placedAt, [](const auto &kv) { return kv.second.over(S.ticks); });
    BlockData data = op.data, companionData = op.companionData;
    const bool chest = data.nbt && !op.place.extra && S.palette && gCode.save && schematic::chestKind(S.palette->nameOf(op.place.block));
    if (chest && besideChanged(op.place)) continue; // in the next tick
    const auto set = chest ? setChest(src, op.place, data, free, kFlagsPrint, *S.palette)
                     : setBlock(src, op.place, kFlagsPrint) ? ChestSet::Done : ChestSet::No;
    const bool placed = set != ChestSet::No;
    if (placed || op.place.extra) S.placedAt[cell].again(S.ticks); // water the game refuses: try again later
    if (op.place.extra) // water into a block: read back whether the game kept it
      (placed && getBlock(src, op.place) == reinterpret_cast<const void *>(op.place.block) ? gWaterSet : gWaterRefused)++;
    if (!placed) continue;
    if (!free && !op.keep) {
      auto &used = inv[std::size_t(from.front())];
      constexpr std::string_view kBucket = "minecraft:bucket", kFull = "_bucket";
      if (gCode.reinit && used.count == 1 && op.item.size() > kFull.size() &&
          op.item.compare(op.item.size() - kFull.size(), kFull.size(), kFull) == 0) {
        // A water / lava bucket is emptied, not used up, as when the player pours it.
        auto *stack = reinterpret_cast<void *>(used.stack);
        virtualFn<ReinitNameFn>(stack, kSlotReinitName)(stack, kBucket.data(), kBucket.size(), 1, 0);
        used.item = std::string(kBucket);
      } else {
        int left = op.count;
        for (const int i : from) {
          auto &stack = inv[std::size_t(i)];
          const int n = std::min(left, stack.count);
          consume(stack, n); // empties `stack` when it held no more
          left -= n;
        }
      }
      changed = true;
    }
    printed++;
    S.printBudget -= 1;
    if (!free) { // survival: the new, empty box is only turned; beds and banners have the colour of the item
      if (!data.onlyTurns()) {
        data = {};
        data.facing = op.data.facing;
      }
      companionData = {};
      if (const auto color = colorData(op.item)) data.nbt = companionData.nbt = color;
    }
    if (data && !op.place.extra && set == ChestSet::Done) loadBlockData(src, op.place.x, op.place.y, op.place.z, data);
    if (op.hasCompanion) {
      const auto *there = getBlock(src, op.companion);
      if (blockExists(op.companion) && replaceable->count(reinterpret_cast<std::uintptr_t>(there)) &&
          setBlock(src, op.companion, kFlagsPrint) && companionData)
        loadBlockData(src, op.companion.x, op.companion.y, op.companion.z, companionData);
    }
  }
  if (changed) virtualFn<SendInventoryFn>(S.player, gSlots.sendInventory)(S.player, false);
}

/**
 * The printer's minecarts (on their rails), armour stands and end crystals (on the block under them): the player's own
 * use of the item on that block (GameMode::useItemOn), at most one every 4 ticks, each tried 3 times at most.
 */
void runEntityPrinter(void *src, const std::shared_ptr<const std::vector<EntityPrintOp>> &ops, const std::string &key,
                      const std::unordered_set<std::uintptr_t> *rails,
                      const std::unordered_set<std::uintptr_t> *replaceable, std::string &missing,
                      std::uint64_t &printed) {
  if (key != S.entityKey) {
    S.entityKey = key;
    S.entityDone.clear();
    S.entityTries.clear();
  }
  if (S.ticks >= S.entityTriesReset) {
    S.entityTries.clear();
    S.entityTriesReset = S.ticks + 400;
  }
  if (!ops || ops->empty() || !gCode.useItemOn || !S.gameModeOff || !S.inventory || !gCode.sendInventory ||
      !replaceable || S.ticks < S.entityNext)
    return;
  const auto g = rd(reinterpret_cast<std::uintptr_t>(S.player) + S.gameModeOff);
  if (!heapPtr(g)) return;
  auto inv = readInventory();
  if (inv.empty()) return;
  const bool free = creative();
  const int selected = selectedSlot();
  for (const auto &op : *ops) {
    if (S.entityDone.count(op.index)) continue;
    auto &tries = S.entityTries[op.index];
    if (tries >= 3) continue;
    PlaceOp at;
    at.x = op.x, at.y = op.y, at.z = op.z;
    const auto here = reinterpret_cast<std::uintptr_t>(getBlock(src, at));
    if (op.onRail) {
      if (!rails || !rails->count(here)) continue; // the rail is not in yet
    } else {
      at.y++;
      if (replaceable->count(here) || !replaceable->count(reinterpret_cast<std::uintptr_t>(getBlock(src, at))))
        continue; // nothing to stand on yet, or the place is taken
    }
    const int slot = findItem(inv, op.item, 1, selected);
    if (slot < 0) {
      if (missing.empty()) missing = schematic::displayName(op.item, true);
      continue;
    }
    auto &used = inv[std::size_t(slot)];
    auto *count = reinterpret_cast<std::uint8_t *>(used.stack) + gCode.stackValidOff - 1;
    const int before = *count;
    const BlockPos pos{op.x, op.y, op.z};
    const float hit[3] = {0.5f, op.onRail ? 0.125f : 1.0f, 0.5f};
    const auto r = gCode.useItemOnHand
                       ? reinterpret_cast<UseItemOnFn>(gCode.useItemOn)(reinterpret_cast<void *>(g),
                                                                        reinterpret_cast<void *>(used.stack), &pos, 1,
                                                                        hit, 0, nullptr, true)
                       : reinterpret_cast<UseItemOnNoHandFn>(gCode.useItemOn)(
                             reinterpret_cast<void *>(g), reinterpret_cast<void *>(used.stack), &pos, 1, hit, nullptr, true);
    tries++;
    S.entityNext = S.ticks + 4;
    if (!(r & 1)) break;
    S.entityDone.insert(op.index);
    {
      std::lock_guard lock(gMutex);
      if (gPrintedEntities.size() < 4096) gPrintedEntities.push_back(op.index);
    }
    printed++;
    if (!free) {
      if (*count >= before) consume(used, 1); // the game did not take it from this stack: take it here
      else if (*count == 0) consume(used, 1); // used up: an empty slot, as the game leaves it
      virtualFn<SendInventoryFn>(S.player, gSlots.sendInventory)(S.player, false);
    }
    break;
  }
}

/** Trades what two slots hold, as bytes: same type, no pointers into themselves. */
bool swapStacks(InvSlot &x, InvSlot &y) {
  std::array<std::uint8_t, 512> tmp{};
  if (S.stride > tmp.size()) return false;
  auto *a = reinterpret_cast<std::uint8_t *>(x.stack);
  auto *b = reinterpret_cast<std::uint8_t *>(y.stack);
  std::memcpy(tmp.data(), a, S.stride);
  std::memcpy(a, b, S.stride);
  std::memcpy(b, tmp.data(), S.stride);
  std::swap(x, y);
  std::swap(x.stack, y.stack); // each slot keeps its place
  return true;
}

/**
 * Creative: one of the item in a slot, as when picking a block; what was there goes to an empty backpack slot when there
 * is one. False when this game has no such item (one of a newer version, or of an add-on that is not on): everything
 * stays as it was, and it is not tried again.
 */
bool makeStack(std::vector<InvSlot> &inv, int target, const std::string &item) {
  if (S.noSuchItem.count(item)) return false;
  auto &slot = inv[std::size_t(target)];
  InvSlot *spare = nullptr;
  for (int i = kHotbarSlots; i < kInventorySlots && !spare; i++)
    if (!inv[std::size_t(i)].taken) spare = &inv[std::size_t(i)];
  const bool moved = slot.taken && spare && swapStacks(slot, *spare);
  auto *stack = reinterpret_cast<void *>(slot.stack);
  const auto [id, number] = schematic::splitKind(item);
  virtualFn<ReinitNameFn>(stack, kSlotReinitName)(stack, id.data(), id.size(), 1, std::max(number, 0));
  InvSlot now;
  readStack(slot.stack, now);
  if (!now.taken) {
    S.noSuchItem.insert(item);
    clearStack(slot);
    if (moved) swapStacks(slot, *spare);
    return false;
  }
  slot = std::move(now);
  slot.item = item;
  return true;
}

/** The client clicked with this hotbar slot a moment ago: the click may not be here yet. */
bool clickUnderWay(int slot) {
  const auto at = gSlotClicked[std::size_t(slot)].load(std::memory_order_relaxed);
  return at && S.ticks < at + 8;
}

/**
 * The hotbar slot a fetched item goes to: an empty one, else the one out of the hand longest (not the hand's), so
 * the hotbar keeps the last nine kinds used and the client switches between them at once. -1: all of them were
 * clicked with just now.
 */
int fetchSlot(const std::vector<InvSlot> &inv, int selected) {
  for (int i = 0; i < kHotbarSlots; i++)
    if (!inv[std::size_t(i)].taken) return i;
  int best = -1;
  for (int i = 0; i < kHotbarSlots; i++)
    if (i != selected && !clickUnderWay(i) &&
        (best < 0 || S.slotUsed[std::size_t(i)] < S.slotUsed[std::size_t(best)]))
      best = i;
  return best;
}

/** A hotbar slot's contents changed here (item: what it holds now): the client's view of it is behind for a while. */
void slotChanged(int slot, const std::string &item) {
  if (slot < 0 || slot >= kHotbarSlots) return;
  std::lock_guard lock(gMutex);
  gSlotChanged[std::size_t(slot)] = Clock::now();
  gHotbarNames[std::size_t(slot)] = item;
}

void selectSlot(int slot, int selected) {
  const auto inv0 = rd(reinterpret_cast<std::uintptr_t>(S.player) + gCode.suppliesOff);
  storeSelected(inv0 + gCode.selectedOff, slot);
  S.slotUsed[std::size_t(slot)] = S.ticks;
  hotbarSlotUsed(slot); // the client is about to click with it
  virtualFn<SendInventoryFn>(S.player, gSlots.sendInventory)(S.player, true);
  if (slot != selected) virtualFn<SendSelectedFn>(S.player, gSlots.sendSelected)(S.player);
}

/** setHotbarStock: the wanted items not in the hotbar yet go into slots the hand is not on (see the header). */
void runStock(const std::vector<std::string> &stock, const std::unordered_set<std::string> &building) {
  auto inv = readInventory();
  const int selected = selectedSlot();
  if (inv.size() < std::size_t(kInventorySlots) || selected < 0 || selected >= kHotbarSlots) return;
  const bool free = creative() && gCode.reinit;
  const auto rank = [&](const std::string &item) { // 0: nearest the crosshair; -1: not wanted
    const auto it = std::find(stock.begin(), stock.end(), item);
    return it == stock.end() ? -1 : int(it - stock.begin());
  };
  bool changed = false;
  for (int k = 0; k < int(stock.size()); k++) {
    const auto &item = stock[std::size_t(k)];
    bool there = false;
    for (int i = 0; i < kHotbarSlots && !there; i++) there = inv[std::size_t(i)].item == item;
    if (there) continue;
    int from = -1; // in the backpack
    for (int i = kHotbarSlots; i < kInventorySlots && from < 0; i++)
      if (inv[std::size_t(i)].item == item) from = i;
    if (from < 0 && (!free || S.noSuchItem.count(item))) continue; // survival and not carried
    int target = -1, farther = -1, fartherRank = k + 2; // wanted too, but clearly less than this one: the last way out
    for (int i = 0; i < kHotbarSlots; i++) {
      if (i == selected) continue;
      const auto &have = inv[std::size_t(i)];
      if (const int r = have.taken ? rank(have.item) : -1; r >= 0) {
        if (r > fartherRank && !clickUnderWay(i)) farther = i, fartherRank = r;
        continue;
      }
      if (have.taken && (!building.count(std::string(schematic::idOf(have.item))) || clickUnderWay(i)))
        continue; // the player's own; in use
      if (target < 0 || (!have.taken && inv[std::size_t(target)].taken) ||
          (have.taken == inv[std::size_t(target)].taken && S.slotUsed[std::size_t(i)] < S.slotUsed[std::size_t(target)]))
        target = i;
    }
    if (target < 0) target = farther;
    if (target < 0) break; // no slot to spare
    if (from >= 0) {
      if (!swapStacks(inv[std::size_t(from)], inv[std::size_t(target)])) return;
    } else if (!makeStack(inv, target, item)) {
      continue;
    }
    S.slotUsed[std::size_t(target)] = S.ticks; // not taken away again at once
    gStocked.fetch_add(1, std::memory_order_relaxed);
    slotChanged(target, item);
    changed = true;
  }
  {
    std::lock_guard lock(gMutex);
    for (int i = 0; i < kHotbarSlots; i++) gHotbarNames[std::size_t(i)] = inv[std::size_t(i)].item;
    gHotbarNamesAt = Clock::now();
  }
  if (changed) virtualFn<SendInventoryFn>(S.player, gSlots.sendInventory)(S.player, true);
}

/** False: no slot to put it in just now, to be tried again in the next tick. */
bool runSelect(const std::string &wanted, std::string &note) {
  if (wanted == S.lastWanted) return true;
  S.lastWanted = wanted;
  if (wanted.empty() || !gCode.select) return true;
  auto inv = readInventory();
  const int selected = selectedSlot();
  if (inv.empty() || selected < 0) return true;
  if (inv[std::size_t(selected)].item == wanted) return true;
  for (int i = 0; i < kHotbarSlots; i++)
    if (inv[std::size_t(i)].item == wanted) {
      const auto inv0 = rd(reinterpret_cast<std::uintptr_t>(S.player) + gCode.suppliesOff);
      storeSelected(inv0 + gCode.selectedOff, i);
      hotbarSlotUsed(i);
      virtualFn<SendSelectedFn>(S.player, gSlots.sendSelected)(S.player);
      note = "切到第 " + std::to_string(i + 1) + " 格";
      return true;
    }
  const int target = fetchSlot(inv, selected); // what was there goes to the backpack
  if (target < 0) return false;
  for (int i = kHotbarSlots; i < kInventorySlots; i++)
    if (inv[std::size_t(i)].item == wanted && gCode.sendInventory) {
      if (!swapStacks(inv[std::size_t(i)], inv[std::size_t(target)])) return true;
      slotChanged(target, wanted);
      selectSlot(target, selected);
      note = "从背包换到第 " + std::to_string(target + 1) + " 格";
      return true;
    }
  if (creative() && gCode.reinit && gCode.sendInventory) {
    if (!makeStack(inv, target, wanted)) {
      note = "这个版本的游戏里没有这个物品";
      return true;
    }
    slotChanged(target, wanted);
    selectSlot(target, selected);
    note = "创造模式：拿到第 " + std::to_string(target + 1) + " 格";
    return true;
  }
  note = "背包里没有";
  return true;
}

/** When the stack in the hand runs out (used up, or a tool broke), moves another stack of it into the hand. */
void runRestock(std::optional<Restocked> &note) {
  const int sel = selectedSlot();
  auto inv = readInventory();
  if (sel < 0 || inv.empty()) {
    S.handSlot = -1;
    return;
  }
  const auto &hand = inv[std::size_t(sel)];
  if (sel == S.handSlot && !hand.taken && !S.handItem.empty() && S.handCount <= 2) {
    int from = -1;
    for (int i = kHotbarSlots; i < kInventorySlots && from < 0; i++) // the backpack first
      if (inv[std::size_t(i)].item == S.handItem) from = i;
    for (int i = 0; i < kHotbarSlots && from < 0; i++)
      if (i != sel && inv[std::size_t(i)].item == S.handItem && !clickUnderWay(i)) from = i;
    if (from >= 0 && swapStacks(inv[std::size_t(from)], inv[std::size_t(sel)])) {
      for (const int i : {from, sel}) slotChanged(i, inv[std::size_t(i)].item);
      virtualFn<SendInventoryFn>(S.player, gSlots.sendInventory)(S.player, true);
      note = Restocked{S.handItem, hand.count, from};
      S.handSlot = sel;
      S.handCount = hand.count;
      return;
    }
  }
  S.handSlot = sel;
  S.handItem = hand.item;
  S.handCount = hand.count;
}

int dimensionFromName(const std::string &n) {
  if (n.find("Nether") != std::string::npos) return 1;
  if (n.find("End") != std::string::npos) return 2;
  if (n.find("Overworld") != std::string::npos) return 0;
  return -1;
}

/** Dimension and last death of the player: about once a second, on the server thread. */
void readPlayerInfo(void *self) {
  PlayerInfo info;
  info.valid = true;
  const auto p = reinterpret_cast<std::uintptr_t>(self);
  if (S.map.empty()) S.map.load();
  auto dimAt = [&](std::size_t o) -> int {
    auto q = S.map.read<std::uintptr_t>(p + o);
    if (!q || !heapPtr(*q)) return -1;
    const auto name = typeNameOf(S.map, *q);
    return endsWith(name, "Dimension") ? dimensionFromName(name) : -1;
  };
  if (S.dimensionOff) info.dimension = dimAt(S.dimensionOff);
  if (info.dimension < 0) {
    S.dimensionOff = 0;
    for (std::size_t o = 8; o < kPlayerScan; o += 8)
      if (int d = dimAt(o); d >= 0) {
        S.dimensionOff = o;
        info.dimension = d;
        break;
      }
  }
  if (gCode.death) {
    const auto vt = vptrOf(p);
    if (vt == gCode.playerVt && reinterpret_cast<HasDiedFn>(slotOf(vt, gSlots.hasDiedBefore))(self)) {
      const auto pos = reinterpret_cast<LastDeathPosFn>(slotOf(vt, gSlots.lastDeathPos))(self);
      const auto dim = reinterpret_cast<LastDeathDimFn>(slotOf(vt, gSlots.lastDeathDim))(self);
      if (pos.engaged && std::abs(pos.x) < 30'000'000 && std::abs(pos.z) < 30'000'000 && pos.y > -1000 &&
          pos.y < 1000) {
        info.died = true;
        info.deathX = pos.x;
        info.deathY = pos.y;
        info.deathZ = pos.z;
        info.deathDimension = dim.engaged && dim.id >= 0 && dim.id <= 2 ? dim.id : -1;
      }
    }
  }
  std::lock_guard lock(gMutex);
  gPlayerInfo = info;
}

// ---- 村庄 ------------------------------------------------------------------------------------------------------
// 读法和检查在 VillageLogic.h（推导见 docs/开发.md「村庄」）。这里找到玩家维度的 VillageManager（按 RTTI 名，+0x18 指回
// Dimension），它 +0x68 是 unordered_map<mce::UUID, shared_ptr<Village>>，节点 +0x20 是 Village*。各版本只有 POIInstance
// 的位置不一样（GameData::villagePoi），每个适配过的版本都对着游戏代码核对过。全部用安全读：偏移不对也不会崩，数据不像就
// 不显示，所以没适配过的版本也试（面板上写明）。

/** 内存表可能旧了（后来分配的对象读不到）：叫工作线程重读，最多 5 秒一次。下一秒再读村庄时就用新的。 */
void renewVillageMap() {
  if (S.ticks < S.villageMapNext) return;
  S.villageMapNext = S.ticks + 100;
  requestMap();
}

/** 开着时每秒一次（服务端线程）：玩家所在维度的所有村庄。 */
void readVillages(void *self) {
  {
    std::lock_guard lock(gMutex);
    if (!gVillageOn) return;
  }
  auto scan = std::make_shared<VillageScan>();
  auto done = [&] {
    std::lock_guard lock(gMutex);
    gVillageScan = scan;
  };
  const auto p = reinterpret_cast<std::uintptr_t>(self);
  const auto dimP = S.dimensionOff ? S.map.read<std::uintptr_t>(p + S.dimensionOff) : std::nullopt;
  if (!dimP || !heapPtr(*dimP)) {
    scan->error = "还没找到玩家所在的维度";
    return done();
  }
  const auto dim = *dimP;
  auto vmAt = [&](std::size_t o) -> std::uintptr_t {
    const auto q = S.map.read<std::uintptr_t>(dim + o);
    if (!q || !heapPtr(*q)) return 0;
    if (typeNameOf(S.map, *q) != "14VillageManager") return 0;
    const auto back = S.map.read<std::uintptr_t>(*q + 0x18);
    return back && *back == dim ? *q : 0;
  };
  std::uintptr_t vm = S.villageOff ? vmAt(S.villageOff) : 0;
  if (!vm) {
    S.villageOff = 0;
    renewVillageMap();
    for (std::size_t o = 8; o < kObjectScan * 2 && !vm; o += 8)
      if ((vm = vmAt(o))) S.villageOff = o;
  }
  if (!vm) {
    scan->error = "这个维度没有村庄管理器（下界、末地没有村庄）";
    return done();
  }
  scan->confirmed = gameData() != nullptr;
  const std::size_t poiOff = gameDataOrNearest().villagePoi;
  village::Reader<ReadableMap> r(S.map);
  std::vector<VillageData> list;
  int bad = 0;
  for (const auto node : r.nodes(vm + 0x68, 4096)) {
    const auto v = r.ptr(node + 0x20);
    if (r.failed()) break;
    if (!heapPtr(v)) {
      bad++;
      continue;
    }
    village::Reader<ReadableMap> one(S.map);
    auto d = village::readVillage(one, v, poiOff);
    if (one.readFail) {
      r.readFail = true;
      break;
    }
    if (one.checkFail) bad++;
    else list.push_back(std::move(d));
  }
  if (r.readFail && ++S.villageFails < 6) { // 内存表旧了：叫工作线程重读，这次不换，留着上次读到的
    requestMap();
    return;
  }
  if (!r.readFail) S.villageFails = 0; // 连着几秒用新的内存表都读不到，才算对不上
  if (r.failed() || (bad > 0 && list.empty())) {
    scan->error = "村庄数据对不上（这个游戏版本没适配），没有读";
  } else {
    scan->villages = std::move(list);
    scan->skipped = bad;
  }
  done();
}

// ---- tools ----------------------------------------------------------------------------------------------------

const void *itemOf(std::uintptr_t stack) {
  const auto counter = rd(stack + gCode.stackItemOff);
  if (!heapPtr(counter)) return nullptr;
  const auto item = rd(counter);
  return heapPtr(item) ? reinterpret_cast<const void *>(item) : nullptr;
}

/** Whether what was just read of a stack's data was not all in the map: memory the game took after it was read. Then a newer one is asked for. */
bool mapIfMissed(Reads &t = S) {
  if (!t.map.missed()) return false;
  if (t.ticks >= t.mapNext) {
    requestMap();
    t.mapNext = t.ticks + 40;
  }
  return true;
}

constexpr int kNoDurability = -1;      // not a tool
constexpr int kDurabilityUnknown = -2; // not to be read yet (mapIfMissed): known soon
/** Durability left of the stack's item, max damage minus its Damage, or one of the two above. */
int durabilityLeft(std::uintptr_t stack, int *maxOut = nullptr, Reads &t = S) {
  const auto *item = itemOf(stack);
  if (!item || !gCode.items) return kNoDurability;
  const int max = virtualFn<MaxDamageFn>(item, gSlots.maxDamage)(item);
  if (maxOut) *maxOut = max;
  if (max <= 0) return kNoDurability;
  int damage = 0;
  if (const auto user = userDataOf(stack)) {
    (void)t.map.missed();
    damage = intTag(t.map, user, "Damage").value_or(0); // none: not used yet
    if (mapIfMissed(t)) return kDurabilityUnknown;
  }
  return std::max(0, max - damage);
}

struct ToolEval {
  float speed = 1;
  bool special = false; // the right tool for the block's drops
  int left = kNoDurability; // durabilityLeft
};

ToolEval evalTool(const InvSlot &slot, const void *block, Reads &t = S) {
  ToolEval e;
  if (slot.item.empty()) return e;
  const auto *item = itemOf(slot.stack);
  if (!item) return e;
  e.speed = virtualFn<DestroySpeedFn>(item, gSlots.destroySpeed)(item, reinterpret_cast<const void *>(slot.stack), block);
  e.special = virtualFn<CanDestroySpecialFn>(item, gSlots.canDestroySpecial)(item, block);
  e.left = durabilityLeft(slot.stack, nullptr, t);
  return e;
}

void selectHotbar(int slot) {
  const auto inv0 = rd(reinterpret_cast<std::uintptr_t>(S.player) + gCode.suppliesOff);
  storeSelected(inv0 + gCode.selectedOff, slot);
  virtualFn<SendSelectedFn>(S.player, gSlots.sendSelected)(S.player);
}

bool protectedTool(int left, bool guard, int guardLeft) { return guard && left >= 0 && left <= guardLeft; }

/** The hotbar slot whose tool is to break the block instead of the one in slot sel; -1: that one stays. */
int bestTool(const std::vector<InvSlot> &inv, int sel, const void *block, bool guard, int guardLeft, Reads &t) {
  ToolEval evals[kHotbarSlots];
  bool anySpecial = false;
  for (int i = 0; i < kHotbarSlots; i++) {
    evals[i] = evalTool(inv[std::size_t(i)], block, t);
    if (!protectedTool(evals[i].left, guard, guardLeft)) anySpecial = anySpecial || evals[i].special;
  }
  int best = -1;
  for (int i = 0; i < kHotbarSlots; i++) {
    const auto &e = evals[i];
    if (protectedTool(e.left, guard, guardLeft) || (anySpecial && !e.special)) continue;
    if (best < 0 || e.speed > evals[best].speed + 1e-3f || (i == sel && e.speed >= evals[best].speed - 1e-3f)) best = i;
  }
  if (best < 0 || best == sel) return -1;
  const auto &h = evals[sel], &b = evals[best];
  // Only for a real tool: plants and the like (a sword is a little faster on them) keep what is in the hand.
  if (b.speed < 2.0f) return -1;
  if (!(b.speed > h.speed * 1.01f || (b.special && !h.special)) && !protectedTool(h.left, guard, guardLeft)) return -1;
  return best;
}

/**
 * The hotbar slot to take instead of sel, whose tool is nearly worn out: the same tool with more left, an empty slot,
 * something that does not wear; -1: none.
 */
int insteadOfWorn(const std::vector<InvSlot> &inv, int sel, int guardLeft, Reads &t) {
  for (int i = 0; i < kHotbarSlots; i++)
    if (i != sel && inv[std::size_t(i)].item == inv[std::size_t(sel)].item && durabilityLeft(inv[std::size_t(i)].stack, nullptr, t) > guardLeft)
      return i;
  for (int i = 0; i < kHotbarSlots; i++)
    if (!inv[std::size_t(i)].taken) return i;
  for (int i = 0; i < kHotbarSlots; i++)
    if (i != sel && durabilityLeft(inv[std::size_t(i)].stack, nullptr, t) == kNoDurability) return i;
  return -1;
}

/** What was done about the tools, for the overlay and as a notice (takeToolNote). */
void tellTool(std::string note) {
  std::lock_guard lock(gMutex);
  gToolNote = std::move(note);
  gToolNoteAt++;
}

/**
 * Server thread, while the player breaks the block at pos: at the start of each block, the hotbar's fastest right tool into the
 * hand. What the player takes in the hand after that stays there till the next one.
 */
void chooseTool(const BlockPos &pos) {
  bool guard;
  int guardLeft;
  {
    std::lock_guard lock(gMutex);
    guard = gToolGuard;
    guardLeft = gToolGuardLeft;
  }
  if (!S.found || !S.inventory || !gCode.items || !gCode.select || creative()) return;
  void *src = currentSource();
  if (!src) return;
  const void *block = virtualFn<GetBlockFn>(src, kSlotGetBlock)(src, &pos);
  auto &d = S.digging;
  const bool same = d.block == block && S.ticks - d.tick < 10 && d.pos.x == pos.x && d.pos.y == pos.y && d.pos.z == pos.z;
  d = {pos, block, S.ticks};
  if (same) return;
  gBlocksDug.fetch_add(1, std::memory_order_relaxed);
  const int sel = selectedSlot();
  auto inv = readInventory();
  if (!block || sel < 0 || inv.empty()) return;
  const int best = bestTool(inv, sel, block, guard, guardLeft, S);
  if (best < 0) return;
  selectHotbar(best);
  tellTool("换成第 " + std::to_string(best + 1) + " 格：" + schematic::displayName(inv[std::size_t(best)].item, true));
}

bool startDestroyDetour(void *gameMode, const void *pos, std::uint8_t face, bool *destroyed) {
  gDestroyCalls.fetch_add(1, std::memory_order_relaxed);
  applyCooldown(gameMode); // every GameMode (this client's too)
  tellDigging(pos);
  readyHand(gameMode, pos);
  return reinterpret_cast<StartDestroyFn>(original(gStartDestroyOriginal))(gameMode, pos, face, destroyed);
}

/** Server thread, each tick: a tool about to break leaves the hand (for a fresh one of it, or an empty slot). */
void runToolGuard(int guardLeft, HandInfo &hand) {
  const int sel = selectedSlot();
  auto inv = readInventory();
  if (sel < 0 || inv.empty()) return;
  const auto &h = inv[std::size_t(sel)];
  int max = 0;
  const int left = h.item.empty() ? kNoDurability : durabilityLeft(h.stack, &max);
  hand = {true, h.item, left, max};
  if (left < 0 || left > guardLeft || S.ticks < S.nextGuard) return;
  S.nextGuard = S.ticks + 10;
  const int to = insteadOfWorn(inv, sel, guardLeft, S);
  std::string note;
  if (to >= 0) {
    selectHotbar(to);
    note = "工具快坏了（剩 " + std::to_string(left) + "），换到第 " + std::to_string(to + 1) + " 格";
  } else if (gCode.sendInventory) {
    for (int i = kHotbarSlots; i < kInventorySlots; i++)
      if (!inv[std::size_t(i)].taken) { // into the backpack: the hand is left empty
        if (!swapStacks(inv[std::size_t(i)], inv[std::size_t(sel)])) break;
        slotChanged(sel, inv[std::size_t(sel)].item);
        virtualFn<SendInventoryFn>(S.player, gSlots.sendInventory)(S.player, true);
        note = "工具快坏了（剩 " + std::to_string(left) + "），放回背包";
        break;
      }
  }
  if (note.empty()) note = "工具快坏了（剩 " + std::to_string(left) + "），但快捷栏和背包都满了";
  tellTool(std::move(note));
}

// ---- the hand on someone else's server ------------------------------------------------------------------------
// What the client has of the player's inventory is only shown there, moving things in it is for the server. But the player
// may take another slot of the hotbar at any time, and pressing that slot's key does (input::pressSlot).

struct Hands : Reads { // the client's thread
  Hands() : Reads(true) {}
  Digging dug{};                      // readyHand's last block
  const void *dugBlock = nullptr;
  Clock::time_point last{}, nextGuard{};
  int slot = -1, count = 0;           // the hand as last seen; -1: not seen
  std::string item;
} gHands;
Clock::time_point gHandsAt{}; // handsTick last saw someone else's server (gMutex)

/** Whether the world is someone else's, and what is switched on. */
struct HandWants {
  bool theirs = false, tools = false, guard = false, restock = false;
  int guardLeft = 0;
};
HandWants handWants() {
  std::lock_guard lock(gMutex);
  HandWants w{gInstallDone && gCode.stacks && Clock::now() - gLastTick >= std::chrono::seconds(2), gToolSwitch, gToolGuard, gRestock,
              gToolGuardLeft};
  if (w.theirs) gHandsAt = Clock::now();
  return w;
}

/** The 36 slots the client's player has (hotbar first) and which of them is in the hand; empty: not to be read. */
std::vector<InvSlot> clientSlots(void *player, int &selected) {
  std::vector<InvSlot> out;
  if (!learnHotbarLayout(player)) return out;
  const auto l = hotbarLayout();
  const auto inv = l ? rd(reinterpret_cast<std::uintptr_t>(player) + l->supplies) : 0;
  if (!heapPtr(inv) || rd(inv) != l->invVt) return out;
  selected = *reinterpret_cast<const std::int32_t *>(inv + l->selected);
  if (*reinterpret_cast<const std::uint8_t *>(inv + l->container) != 0 || selected < 0 || selected >= kHotbarSlots) return out;
  const auto q = rd(inv + l->invField);
  if (!heapPtr(q)) return out;
  const auto b = rd(q + l->vec), e = rd(q + l->vec + 8);
  if (!heapPtr(b) || e < b + kInventorySlots * l->stride) return out;
  for (std::size_t i = 0; i < kInventorySlots; i++)
    if (rd(b + i * l->stride) != l->stackVt) return out;
  out.resize(kInventorySlots);
  for (std::size_t i = 0; i < kInventorySlots; i++) readStack(b + i * l->stride, out[i], gHands);
  return out;
}

/** The map gHands reads names and wear with; false: none yet. */
bool handsMap() {
  gHands.map.takeNewer();
  if (!gHands.map.empty()) return true;
  requestMap();
  return false;
}

/**
 * The client is about to break (or goes on breaking) the block at pos, a BlockPos: on someone else's server the hotbar's best
 * tool for it goes into the hand first, as chooseTool does in the player's own world. Once a block.
 */
void readyHand(void *gameMode, const void *pos) {
  auto *player = input::player(); // null on any other thread
  if (!player || !gameMode || !pos || rd(reinterpret_cast<std::uintptr_t>(gameMode) + 8) != reinterpret_cast<std::uintptr_t>(player)) return;
  const auto w = handWants();
  if (!w.theirs || !w.tools || !gCode.items) return;
  if (gCode.survivalVt && rd(reinterpret_cast<std::uintptr_t>(gameMode)) != gCode.survivalVt) return; // creative
  auto &h = gHands;
  const auto &p = *static_cast<const BlockPos *>(pos);
  const auto *block = easy::clientBlock(player, {p.x, p.y, p.z});
  const auto now = Clock::now();
  const bool same = h.dugBlock == block && now - h.dug.at < std::chrono::milliseconds(500) && h.dug.pos.x == p.x &&
                    h.dug.pos.y == p.y && h.dug.pos.z == p.z;
  h.dug = {p, now};
  h.dugBlock = block;
  if (same || !block || !handsMap()) return;
  gBlocksDug.fetch_add(1, std::memory_order_relaxed);
  int sel = -1;
  const auto inv = clientSlots(player, sel);
  if (inv.empty()) return;
  const int best = bestTool(inv, sel, block, w.guard, w.guardLeft, h);
  if (best < 0) return;
  tellTool(input::pressSlot(best) ? "换成第 " + std::to_string(best + 1) + " 格：" + schematic::displayName(inv[std::size_t(best)].item, true)
                                  : std::string("自动切换工具：这里按不了快捷栏的键"));
}

/** Out of what was in the hand: another slot of the hotbar with it. */
void restockHand(const std::vector<InvSlot> &inv, int sel) {
  auto &h = gHands;
  Restocked r;
  r.item = h.item;
  for (int i = 0; i < kHotbarSlots && r.from < 0; i++)
    if (inv[std::size_t(i)].item == h.item) r.from = i, r.count = inv[std::size_t(i)].count;
  r.how = Restocked::How::Switched;
  if (r.from >= 0) {
    if (r.from == sel || !input::pressSlot(r.from)) return;
  } else { // only the server can bring what is in the backpack
    for (int i = kHotbarSlots; i < kInventorySlots; i++)
      if (inv[std::size_t(i)].item == h.item) r.count += inv[std::size_t(i)].count;
    if (!r.count) return;
    r.how = Restocked::How::InBackpack;
  }
  std::lock_guard lock(gMutex);
  gRestocked = std::move(r);
}

} // namespace

void handsTick(void *player) {
  auto &h = gHands;
  const auto w = player ? handWants() : HandWants{};
  if (!w.theirs || !(w.guard || w.restock)) {
    h.slot = -1; // begun again: what is in the hand may have been changed on a screen
    return;
  }
  const auto now = Clock::now();
  if (now - h.last < std::chrono::milliseconds(45)) return; // once a tick is enough, this comes every frame
  h.last = now;
  h.ticks++;
  int sel = -1;
  std::vector<InvSlot> inv;
  if (handsMap()) inv = clientSlots(player, sel);
  if (inv.empty()) {
    h.slot = -1;
    return;
  }
  const auto &hand = inv[std::size_t(sel)];
  if (w.guard && gCode.items) {
    int max = 0;
    const int left = hand.item.empty() ? kNoDurability : durabilityLeft(hand.stack, &max, h);
    {
      std::lock_guard lock(gMutex);
      gHand = {true, hand.item, left, max};
    }
    if (left >= 0 && left <= w.guardLeft && now >= h.nextGuard) {
      const int to = insteadOfWorn(inv, sel, w.guardLeft, h);
      const bool went = to >= 0 && input::pressSlot(to);
      h.nextGuard = now + (went ? std::chrono::milliseconds(500) : std::chrono::milliseconds(5000));
      tellTool("工具快坏了（剩 " + std::to_string(left) + "）" +
               (went     ? "，换到第 " + std::to_string(to + 1) + " 格"
                : to < 0 ? "，快捷栏里没有别的可换：自己换一下"
                         : "，这里按不了快捷栏的键：自己换一下"));
      h.slot = -1;
      return;
    }
  }
  if (w.restock && sel == h.slot && !hand.taken && !h.item.empty() && h.count <= 2) {
    restockHand(inv, sel);
    h.slot = -1;
    return;
  }
  h.slot = sel;
  h.item = hand.item;
  h.count = hand.count;
}

namespace {

// ---- auto elytra ----------------------------------------------------------------------------------------------

/** Which armor slot an item goes in by its name (0 head, 1 chest, 2 legs, 3 feet), -1 if not armor. */
int armorSlotOf(const std::string &n) {
  if (n == "minecraft:elytra" || endsWith(n, "_chestplate")) return 1;
  if (endsWith(n, "_helmet") || endsWith(n, "_head") || endsWith(n, "_skull") || n == "minecraft:carved_pumpkin")
    return 0;
  if (endsWith(n, "_leggings")) return 2;
  if (endsWith(n, "_boots")) return 3;
  return -1;
}

std::vector<std::uintptr_t> equipment(std::size_t slot) {
  std::vector<std::uintptr_t> out;
  if (!gGameDelete) return out;
  StackList l = virtualFn<EquipmentFn>(S.player, slot)(S.player);
  if (l.begin && l.end >= l.begin && l.end - l.begin <= 16)
    for (auto **p = l.begin; p != l.end; p++) out.push_back(reinterpret_cast<std::uintptr_t>(*p));
  if (l.begin) gGameDelete(static_cast<void *>(l.begin));
  return out;
}

/**
 * The chest armor stack: from a worn piece and the armor slots' order (they lie side by side); 0 if none worn. unsure:
 * something is worn, but it does not tell where the chest is (an add-on's armor): nothing may be put on over it.
 */
std::uintptr_t chestStack(std::string &chestItem, std::string &seen, bool &unsure) {
  const auto hands = equipment(gSlots.handEquipment);
  const auto all = equipment(gSlots.allEquipment);
  seen = "装备 " + std::to_string(all.size()) + " 件（手上 " + std::to_string(hands.size()) + "）";
  std::uintptr_t chest = 0;
  bool unknown = false;
  for (const auto p : all) {
    if (std::find(hands.begin(), hands.end(), p) != hands.end() || rd(p) != gCode.stackVt) continue;
    InvSlot slot;
    if (!readStack(p, slot)) continue;
    const int k = armorSlotOf(slot.item);
    const auto at = p + std::uintptr_t(std::intptr_t(1 - k) * std::intptr_t(S.stride));
    if (k < 0 || rd(at) != gCode.stackVt) {
      unknown = true;
    } else if (chest && chest != at) { // two pieces, and one of them not in its slot
      unsure = true;
      return 0;
    } else {
      chest = at;
    }
  }
  unsure = !chest && unknown;
  if (!chest) return 0;
  InvSlot c;
  readStack(chest, c);
  chestItem = c.item;
  return chest;
}

/** A copy of the stack, S.stride bytes; stackDtor ends it. */
void copyStack(std::uint8_t *to, std::uintptr_t from) {
  reinterpret_cast<StackCopyFn>(gCode.stackCopy)(to, reinterpret_cast<const void *>(from));
  if (rd(reinterpret_cast<std::uintptr_t>(to)) == gCode.stackVt) return;
  std::memcpy(to, &gCode.stackVt, sizeof(gCode.stackVt));
  std::memcpy(to + kStackBaseSize, reinterpret_cast<const std::uint8_t *>(from) + kStackBaseSize, S.stride - kStackBaseSize);
}

/** The inventory stack goes on the chest; what was there takes its place. */
void wearOnChest(std::uintptr_t chest, InvSlot &slot) {
  alignas(16) std::array<std::uint8_t, 512> tmp{};
  if (S.stride > tmp.size() || S.stride < kStackBaseSize) return;
  if (chest && gCode.stackCopy && gCode.stackDtor) {
    // Through the game, so it knows (gliding is checked against what it was told): a copy of the new item goes
    // on with setArmor, after the bytes trade places (the old item lands in the inventory slot, and setArmor
    // then frees the new item's original, now on the chest, as it overwrites it).
    copyStack(tmp.data(), slot.stack);
    alignas(16) std::array<std::uint8_t, 512> swap{};
    auto *a = reinterpret_cast<std::uint8_t *>(slot.stack);
    auto *b = reinterpret_cast<std::uint8_t *>(chest);
    std::memcpy(swap.data(), a, S.stride);
    std::memcpy(a, b, S.stride);
    std::memcpy(b, swap.data(), S.stride);
    virtualFn<SetArmorFn>(S.player, gSlots.setArmor)(S.player, 1, tmp.data());
    reinterpret_cast<StackDtorFn>(gCode.stackDtor)(tmp.data());
  } else if (chest) { // trade places
    auto *a = reinterpret_cast<std::uint8_t *>(slot.stack);
    auto *b = reinterpret_cast<std::uint8_t *>(chest);
    std::memcpy(tmp.data(), a, S.stride);
    std::memcpy(a, b, S.stride);
    std::memcpy(b, tmp.data(), S.stride);
  } else { // nothing worn at all: the game puts a copy on, the inventory one goes
    virtualFn<SetArmorFn>(S.player, gSlots.setArmor)(S.player, 1, reinterpret_cast<const void *>(slot.stack));
    consume(slot, slot.count);
  }
  virtualFn<SendInventoryFn>(S.player, gSlots.sendInventory)(S.player, true); // inventory and armor
  if (gCode.sendArmor && !(gCode.stackCopy && gCode.stackDtor))
    virtualFn<SendArmorFn>(S.player, gSlots.sendArmor)(S.player, 1u << 1); // as setArmor does
}

/** Server thread, every half second: a fresh elytra on when the worn one is worn out (or, at 0, when none is on). */
void runAutoElytra(int threshold) {
  std::string chestItem, seen;
  bool unsure = false;
  const auto chest = chestStack(chestItem, seen, unsure);
  const bool wearing = chestItem == "minecraft:elytra";
  int maxDamage = 0;
  const int left = wearing ? durabilityLeft(chest, &maxDamage) : kNoDurability;
  const int keep = std::max(threshold, 1); // an elytra at 1 durability no longer flies
  const bool need = wearing ? left >= 0 && left <= keep : threshold == 0 && !unsure;
  auto inv = readInventory();
  int best = -1, bestLeft = keep, spare = 0;
  bool unknown = false;
  for (int i = 0; i < kInventorySlots && !inv.empty(); i++)
    if (inv[std::size_t(i)].item == "minecraft:elytra") {
      spare++;
      const int l = durabilityLeft(inv[std::size_t(i)].stack);
      unknown = unknown || l == kDurabilityUnknown;
      if (l > bestLeft) best = i, bestLeft = l;
    }
  S.elytraWaits = need && unknown ? S.elytraWaits + 1 : 0;
  const bool wait = S.elytraWaits > 0 && S.elytraWaits <= 6; // perhaps the one not read yet is the best: 3 s at most
  seen += "，胸甲位置：" + (chest == 0 ? std::string(unsure ? "认不出（身上有不认识的装备，不自动穿）" : "没找到") : chestItem.empty() ? std::string("空")
                                                    : chestItem.substr(chestItem.find(':') + 1));
  if (wearing) seen += left < 0 ? "（耐久还没读到）" : "（剩 " + std::to_string(left) + "/" + std::to_string(maxDamage) + "）";
  seen += "，背包鞘翅 " + std::to_string(spare) + " 件" + (best >= 0 ? "（最好的剩 " + std::to_string(bestLeft) + "）" : "");
  seen += !need ? "，不用换" : wait ? "，有的还没读到，等一下" : best >= 0 ? "，换" : "，要换但没有更好的";
  {
    std::lock_guard lock(gMutex);
    gElytraSeen = seen;
    gElytraChecks++;
  }
  if (!need || wait || best < 0) return;
  wearOnChest(chest, inv[std::size_t(best)]);
  tellTool(wearing ? "鞘翅快坏了（剩 " + std::to_string(left) + "），换上新的（剩 " + std::to_string(bestLeft) + "）"
                   : "穿上鞘翅（剩 " + std::to_string(bestLeft) + "）");
}

// ---- container preview ----------------------------------------------------------------------------------------

/**
 * The Container inside a block actor just had from the game (a base class at some offset), or 0. The block actor may lie in
 * memory mapped since the map was read, so the first of its class is copied by the kernel; in all others it is there too.
 */
std::uintptr_t containerOf(std::uintptr_t actor) {
  if (!heapPtr(actor) || !gCode.containerInit) return 0;
  const auto primary = rd(actor);
  if (const auto it = S.containerAt.find(primary); it != S.containerAt.end()) return it->second ? actor + it->second : 0;
  if (primary < gCode.moduleLo + 16 || primary >= gCode.moduleHi || !S.map.readable(primary - 16, 16)) return 0;
  const auto type = rd(primary - 8);
  std::array<std::uintptr_t, 0x400 / 8> words{};
  std::size_t have = words.size();
  while (have && !copyMemory(words.data(), actor, have * 8)) have -= 16; // where the memory ends right behind it
  std::uintptr_t at = 0;
  for (std::size_t i = 1; i < have && !at; i++) {
    const auto v = words[i];
    if (v < gCode.moduleLo + 16 || v >= gCode.moduleHi || (v & 7) || !S.map.readable(v - 16, 16 + 8 * (kSlotContainerSize + 1))) continue;
    if (rd(v - 8) != type || std::int64_t(rd(v - 16)) != -std::int64_t(i * 8)) continue; // a base of this object
    if (slotOf(v, kSlotContainerInit) == gCode.containerInit) at = i * 8;
  }
  if (at || have == words.size()) S.containerAt.emplace(primary, at);
  return at ? actor + at : 0;
}

/** The first block along the crosshair within reach that is not one to seeThrough (air, grass, water…): not through walls. */
template <class See>
std::optional<std::pair<BlockPos, const void *>> lookedAt(void *src, const CameraState &cam, const See &seeThrough, double reach) {
  if (!cam.valid) return std::nullopt;
  double p[3] = {cam.position[0], cam.position[1], cam.position[2]};
  double d[3] = {cam.forward[0], cam.forward[1], cam.forward[2]};
  const double len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  if (len < 1e-6) return std::nullopt;
  BlockPos last{INT32_MIN, 0, 0};
  for (double t = 0; t <= reach; t += 0.05) {
    const BlockPos c{int(std::floor(p[0] + d[0] / len * t)), int(std::floor(p[1] + d[1] / len * t)),
                     int(std::floor(p[2] + d[2] / len * t))};
    if (c.x == last.x && c.y == last.y && c.z == last.z) continue;
    last = c;
    const void *b = virtualFn<GetBlockFn>(src, kSlotGetBlock)(src, &c);
    if (!b || seeThrough(reinterpret_cast<std::uintptr_t>(b))) continue;
    return std::pair{c, b};
  }
  return std::nullopt;
}

/** Server thread: what the crosshair points at, if it is a block with a container (within reach, not through walls). */
void runPreview(void *src, const std::unordered_set<std::uintptr_t> *see, const schematic::PaletteIndex *pal,
                ContainerView &view) {
  const auto looked = lookedAt(src, latestCamera(), [&](std::uintptr_t b) { return see && see->contains(b); }, 6.0);
  if (!looked) return;
  const auto [hit, hitBlock] = *looked;
  const auto actor = reinterpret_cast<std::uintptr_t>(virtualFn<GetBlockEntityFn>(src, kSlotGetBlockEntity)(src, &hit));
  const auto *container = reinterpret_cast<const void *>(containerOf(actor));
  if (!container) return;
  if (reinterpret_cast<std::uintptr_t>(hitBlock) != S.viewBlock) {
    S.viewBlock = reinterpret_cast<std::uintptr_t>(hitBlock);
    S.viewName = pal ? pal->nameOf(S.viewBlock) : "";
  }
  const int size = std::clamp(virtualFn<ContainerSizeFn>(container, kSlotContainerSize)(container), 0, 64);
  view.valid = true;
  view.block = S.viewName;
  view.x = hit.x, view.y = hit.y, view.z = hit.z;
  view.slots.assign(std::size_t(size), {});
  for (int i = 0; i < size; i++) {
    const auto stack = reinterpret_cast<std::uintptr_t>(virtualFn<ContainerItemFn>(container, kSlotContainerItem)(container, i));
    if (!heapPtr(stack) && !(stack && S.map.readable(stack, 8))) continue;
    if (rd(stack) != gCode.stackVt) continue;
    InvSlot slot;
    if (readStack(stack, slot)) view.slots[std::size_t(i)] = {slot.item, slot.count};
  }
  if (std::all_of(view.slots.begin(), view.slots.end(), [](const auto &s) { return s.first.empty(); }))
    if (const auto e = blockEntityAt(src, hit)) view.loot = !e->loot.empty();
}

int floorDiv16(int v) { return v >= 0 ? v / 16 : -((15 - v) / 16); }

bool dataDiffAt(void *src, const schematic::PaletteIndex &pal, const schematic::McStructure &st, const schematic::Placement &p,
                const schematic::BlockSpec &want, const BlockPos &pos, std::uintptr_t have, schematic::DataDiff &out) {
  return readDataDiff(src, pal, st, p, want, pos, have, out);
}
/** On someone else's server: not compared. */
bool dataDiffAt(void *, const SeenBlocks &, const schematic::McStructure &, const schematic::Placement &, const schematic::BlockSpec &,
                const BlockPos &, std::uintptr_t, schematic::DataDiff &) {
  return false;
}

/** pal: the game's blocks by their addresses (a PaletteIndex; on someone else's server SeenBlocks). loaded(x, z): of a chunk. */
template <class Pal, class Loaded>
void runErrorScan(Reads &t, void *src, const std::shared_ptr<const ErrorScan> &scan, const Pal *pal, const Loaded &loaded) {
  if (scan != t.errorScan) {
    t.errorScan = scan;
    t.errorCursor = 0;
    t.errorPass.reset();
    t.errorFirstDone = false;
    t.errorVerdicts.clear();
    t.errorCovers.clear();
    t.errorGrows.clear();
    t.errorPasses = 0;
    t.errorData.clear();
    t.errorHasData.clear();
    if (scan && scan->expected)
      for (const auto &b : *scan->expected) t.errorHasData.push_back(schematic::mayHaveData(b));
    t.errorNames.clear();
    std::lock_guard lock(gMutex);
    gErrorReport.reset();
    gErrorLive.reset();
    gSeenNames.clear();
  }
  if (!scan || !scan->structure || !scan->expected || !scan->handles || !pal) return;
  const auto &st = *scan->structure;
  const auto &p = scan->placement;
  const auto &expected = *scan->expected;
  const auto &handles = *scan->handles;
  if (t.client && t.errorFirstDone && t.ticks % 3) return; // a frame is shorter than a tick
  const auto fp = schematic::footprint(st.size, p.transform.rot);
  const std::size_t total = std::size_t(std::max(fp.x, 0)) * std::size_t(std::max(fp.y, 0)) * std::size_t(std::max(fp.z, 0));
  // On someone else's server the game's blocks for the palette are not known: all are compared by what they say.
  if (!total || expected.size() != st.palette.size() || (handles.size() != expected.size() && !(t.client && handles.empty()))) return;
  const auto told = [&](std::uintptr_t have) { // for blockName: there is no palette to ask on someone else's server
    if (!t.client || !have || t.errorNames.contains(have)) return;
    auto name = pal->nameOf(have);
    if (name.empty()) return; // not read yet
    t.errorNames.insert(have);
    std::lock_guard lock(gMutex);
    gSeenNames[have] = std::move(name);
  };
  // What the structure wants at palette idx against the game's Block have there (cached by the pair).
  const auto verdict = [&](std::int32_t idx, std::uintptr_t have) {
    if (have && !handles.empty() && have == handles[std::size_t(idx)]) return schematic::CellStatus::Correct;
    const std::uint64_t key = (std::uint64_t(std::uint32_t(idx)) << 44) ^ std::uint64_t(have);
    auto it = t.errorVerdicts.find(key);
    if (it == t.errorVerdicts.end()) {
      auto status = schematic::CellStatus::Unknown;
      if (const auto spec = pal->specOf(have))
        status = schematic::compareBlock(expected[std::size_t(idx)], spec->name, spec->states);
      else if (t.client) // made after the memory map was read: told a little later
        return status;
      it = t.errorVerdicts.emplace(key, std::uint8_t(status)).first;
    }
    return schematic::CellStatus(it->second);
  };
  // Whether a plant the projection has near there grew into this place, empty or under water in the projection.
  const auto grewIn = [&](std::uintptr_t have, const BlockPos &pos) {
    const auto [it, fresh] = t.errorGrows.try_emplace(have, false);
    if (!fresh && !it->second) return false;
    const auto spec = pal->specOf(have);
    if (!spec && t.client) t.errorGrows.erase(it);
    if (!spec || !(it->second = schematic::canHaveGrown(spec->name, expected))) return false;
    return schematic::grewThere(spec->name, [&](int dx, int dy, int dz) -> const schematic::BlockSpec * {
      const int i = schematic::paletteAt(p, st, pos.x + dx, pos.y + dy, pos.z + dz, true);
      return i >= 0 ? &expected[std::size_t(i)] : nullptr;
    });
  };
  // As verdict(), but grass, farmland and paths under a full block turn to dirt: nothing is left to do there.
  const auto judge = [&](std::int32_t idx, std::uintptr_t have, const BlockPos &pos) {
    const auto status = verdict(idx, have);
    if (const auto &want = expected[std::size_t(idx)];
        (status == schematic::CellStatus::Extra || (status == schematic::CellStatus::WrongBlock && schematic::isLiquidSource(want))) &&
        grewIn(have, pos))
      return schematic::CellStatus::Correct;
    if (status != schematic::CellStatus::WrongState) return status;
    const auto spec = pal->specOf(have);
    if (!spec || schematic::stepLeft(expected[std::size_t(idx)].name, spec->name) == schematic::Step::None) return status;
    const BlockPos up{pos.x, pos.y + 1, pos.z};
    const auto above = reinterpret_cast<std::uintptr_t>(virtualFn<GetBlockFn>(src, kSlotGetBlock)(src, &up));
    const auto [it, fresh] = t.errorCovers.try_emplace(above, false);
    if (fresh)
      if (const auto over = pal->specOf(above)) it->second = render::fillOf(*over) == render::Fill::Full;
    return it->second ? schematic::CellStatus::Correct : status;
  };
  // The right block, but without the water the structure has in it. Seagrass is not asked for: where it was left out the
  // water stands in the cell itself.
  const auto dryAt = [&](std::int32_t water, std::uintptr_t have, const BlockPos &pos) {
    if (water < 0 || std::size_t(water) >= expected.size() || !gCode.extra) return false;
    if (verdict(water, have) == schematic::CellStatus::Correct) return false;
    const auto in = reinterpret_cast<std::uintptr_t>(virtualFn<GetBlockFn>(src, kSlotGetExtraBlock)(src, &pos));
    if (!in) return false;
    const auto status = verdict(water, in);
    return status != schematic::CellStatus::Correct && status != schematic::CellStatus::Unknown;
  };
  // The right block, but in another colour, opening to another side…: only its block entity tells. Reading one takes a
  // while (all a box holds goes along), so what was wrong when last read is kept by cell. Null: nothing wrong.
  using Diff = std::shared_ptr<const schematic::DataDiff>;
  const auto cellOf = [](const BlockPos &pos) {
    return (std::uint64_t(std::uint32_t(pos.x) & 0x3FFFFFF) << 38) | (std::uint64_t(std::uint32_t(pos.y) & 0xFFF) << 26) |
           std::uint64_t(std::uint32_t(pos.z) & 0x3FFFFFF);
  };
  const auto readData = [&](std::int32_t idx, std::uintptr_t have, const BlockPos &pos) -> Diff {
    schematic::DataDiff d;
    if (!dataDiffAt(src, *pal, st, p, expected[std::size_t(idx)], pos, have, d) || !d) {
      if (!t.errorData.empty()) t.errorData.erase(cellOf(pos));
      return nullptr;
    }
    return t.errorData[cellOf(pos)] = std::make_shared<const schematic::DataDiff>(std::move(d));
  };
  const auto hasData = [&](std::int32_t idx) { return !t.client && gCode.save && t.errorHasData[std::size_t(idx)]; };
  { // the cells on the list, every tick
    std::vector<ErrorCell> watch;
    {
      std::lock_guard lock(gMutex);
      if (gErrorWatchFor == scan.get()) watch = gErrorWatch;
    }
    if (!watch.empty()) {
      const auto until = Clock::now() + std::chrono::microseconds(500); // for block entities: the rest next time
      for (std::size_t n = 0; n < watch.size(); n++) {
        auto &c = watch[(n + t.ticks) % watch.size()];
        if (c.palette < 0 || std::size_t(c.palette) >= expected.size()) {
          c.status = schematic::CellStatus::Unknown;
          continue;
        }
        const BlockPos pos{c.x, c.y, c.z};
        c.have = reinterpret_cast<std::uintptr_t>(virtualFn<GetBlockFn>(src, kSlotGetBlock)(src, &pos));
        told(c.have);
        c.status = judge(c.palette, c.have, pos);
        c.dry = c.status == schematic::CellStatus::Correct && dryAt(c.water, c.have, pos);
        c.data = nullptr;
        if (c.dry) {
          c.status = schematic::CellStatus::Missing;
        } else if (c.status == schematic::CellStatus::Correct && hasData(c.palette)) {
          if (Clock::now() > until) c.status = schematic::CellStatus::Unknown;
          else if ((c.data = readData(c.palette, c.have, pos))) c.status = schematic::CellStatus::WrongState;
        }
      }
      auto live = std::make_shared<ErrorLive>();
      live->scan = scan.get();
      live->tick = t.ticks;
      live->cells = std::move(watch);
      std::lock_guard lock(gMutex);
      gErrorLive = std::move(live);
    }
  }
  if (!t.errorPass) {
    t.errorPass = std::make_shared<ErrorReport>();
    t.errorPass->scan = scan.get();
    t.errorPass->startTick = t.ticks;
  }
  auto &r = *t.errorPass;
  // The first pass fast; later ones (the list's own cells are read every tick) lighter on the game's tick.
  const auto deadline = Clock::now() + std::chrono::microseconds(t.errorFirstDone ? 1000 : t.client ? 800 : 2500);
  bool slow = false; // the last cell's block entity was read
  for (int n = 0; t.errorCursor < total; n++) {
    if ((slow || (n & 255) == 255) && Clock::now() > deadline) break;
    slow = false;
    const std::size_t i = t.errorCursor++;
    const int y = int(i % std::size_t(fp.y));
    const std::size_t column = i / std::size_t(fp.y);
    const int x = int(column % std::size_t(fp.x)), z = int(column / std::size_t(fp.x));
    const int wx = p.origin.x + x, wy = p.origin.y + y, wz = p.origin.z + z;
    if (y == 0) t.errorColumnLoaded = loaded(floorDiv16(wx), floorDiv16(wz));
    if (!schematic::layerShown(p, y)) continue;
    const auto local = schematic::toLocal(x, y, z, st.size, p.transform);
    if (!local) continue;
    const auto idx = st.at(local->x, local->y, local->z);
    if (idx < 0 || std::size_t(idx) >= expected.size() || expected[std::size_t(idx)].isVoid()) continue;
    if (!t.errorColumnLoaded) {
      r.unloaded++;
      continue;
    }
    r.checked++;
    const BlockPos pos{wx, wy, wz};
    const auto have = reinterpret_cast<std::uintptr_t>(virtualFn<GetBlockFn>(src, kSlotGetBlock)(src, &pos));
    auto status = judge(idx, have, pos);
    const auto water = schematic::waterIn(st, local->x, local->y, local->z);
    const bool dry = status == schematic::CellStatus::Correct && dryAt(water, have, pos);
    if (dry) status = schematic::CellStatus::Missing;
    Diff data;
    if (status == schematic::CellStatus::Correct && hasData(idx)) {
      // All of them in the first pass; then an eighth in each, and every time those that were wrong.
      if (!t.errorPasses || (i + t.errorPasses) % 8 == 0 || t.errorData.count(cellOf(pos))) {
        data = readData(idx, have, pos);
        slow = true;
      }
      if (data) status = schematic::CellStatus::WrongState;
    }
    switch (status) {
    case schematic::CellStatus::Missing: r.missing++; break;
    case schematic::CellStatus::WrongBlock: r.wrongBlock++; break;
    case schematic::CellStatus::WrongState: r.wrongState++; break;
    case schematic::CellStatus::Extra: r.extra++; break;
    default: continue;
    }
    if ((status != schematic::CellStatus::Extra || scan->listExtra) && r.cells.size() < 100000)
      told(have), r.cells.push_back({wx, wy, wz, status, idx, have, water, dry, std::move(data)});
  }
  r.total = total;
  r.scanned = t.errorCursor;
  if (t.errorCursor >= total) { // the pass is done: shown, and the next one starts
    r.done = true;
    t.errorFirstDone = true;
    t.errorPasses++;
    std::shared_ptr<const ErrorReport> done = std::move(t.errorPass);
    t.errorCursor = 0;
    if (t.errorVerdicts.size() > 100000) t.errorVerdicts.clear();
    std::lock_guard lock(gMutex);
    gErrorReport = std::move(done);
  } else if (!t.errorFirstDone && t.ticks % 10 == 0) { // the first pass: shown as it goes
    auto copy = std::make_shared<ErrorReport>(r);
    std::lock_guard lock(gMutex);
    gErrorReport = std::move(copy);
  }
}

/** What is wrong with the block entity of the cell the player looks at (askData). */
void runDataLook(void *src, const schematic::PaletteIndex *pal) {
  std::shared_ptr<const DataAsk> ask;
  {
    std::lock_guard lock(gMutex);
    ask = gDataAsk;
  }
  const bool fresh = ask.get() != S.dataAsk;
  S.dataAsk = ask.get();
  if (!ask || !ask->structure || !pal || !gCode.save || (!fresh && S.ticks % 4)) return;
  const BlockPos pos{ask->x, ask->y, ask->z};
  schematic::DataDiff d;
  const auto have = reinterpret_cast<std::uintptr_t>(virtualFn<GetBlockFn>(src, kSlotGetBlock)(src, &pos));
  if (const auto spec = pal->specOf(have);
      spec && schematic::compareBlock(ask->want, spec->name, spec->states) == schematic::CellStatus::Correct)
    readDataDiff(src, *pal, *ask->structure, ask->placement, ask->want, pos, have, d);
  auto seen = d ? std::make_shared<const schematic::DataDiff>(std::move(d)) : nullptr;
  std::lock_guard lock(gMutex);
  if (gDataAsk != ask) return;
  gDataSeen = std::move(seen);
  gDataSeenFor = ask.get();
}

/** Whether actor is a ComparatorBlockActor, and where it keeps its signal is known (gComparatorSignalOff). */
bool isComparator(std::uintptr_t actor) {
  const auto vt = rd(actor);
  if (!vt) return false;
  if (vt == gComparatorVt) return true;
  if (vt == gNotComparatorVt) return false;
  if (typeNameOf(S.map, actor) != "20ComparatorBlockActor") return false; // another block actor: asked again
  std::array<std::uint32_t, 48> code{};
  const auto load = S.map.read<std::uintptr_t>(vt + kSlotActorLoad * 8);
  for (std::size_t i = 0; load && i < code.size(); i++) code[i] = S.map.read<std::uint32_t>(*load + i * 4).value_or(0);
  const auto off = comparatorSignalOffset(code);
  if (!off) {
    gNotComparatorVt = vt; // another game version: not read
    return false;
  }
  gComparatorSignalOff = *off;
  gComparatorVt = vt;
  return true;
}

void runComparators(void *src) {
  std::vector<ComparatorReading> want;
  {
    std::lock_guard lock(gMutex);
    want = gComparatorsWanted;
  }
  if (want.empty() || gNotComparatorVt) {
    if (S.comparatorsShown) {
      S.comparatorsShown = false;
      std::lock_guard lock(gMutex);
      gComparators.reset();
    }
    return;
  }
  if (want.size() > 512) want.resize(512);
  bool changed = !S.comparatorsShown || want.size() != S.comparators.size();
  for (std::size_t i = 0; i < want.size(); i++) {
    auto &c = want[i];
    const BlockPos pos{c.x, c.y, c.z};
    const auto actor = reinterpret_cast<std::uintptr_t>(virtualFn<GetBlockEntityFn>(src, kSlotGetBlockEntity)(src, &pos));
    c.signal = -1;
    if (heapPtr(actor) && isComparator(actor)) c.signal = std::clamp(*reinterpret_cast<const std::int32_t *>(actor + gComparatorSignalOff), 0, 15);
    if (!changed) {
      const auto &o = S.comparators[i];
      changed = o.x != c.x || o.y != c.y || o.z != c.z || o.signal != c.signal;
    }
  }
  if (!changed) return;
  S.comparators = want;
  S.comparatorsShown = true;
  std::erase_if(want, [](const ComparatorReading &c) { return c.signal < 0; });
  auto list = std::make_shared<const std::vector<ComparatorReading>>(std::move(want));
  std::lock_guard lock(gMutex);
  gComparators = std::move(list);
}

// ---- look, save a box, hopper counters ---------------------------------------------------------------------

/** pal as in runErrorScan; seeThrough: blocks the look goes on behind. */
template <class Pal, class See>
void runLook(void *src, const CameraState &cam, const Pal *pal, const See &seeThrough) {
  std::optional<LookRequest> req;
  {
    std::lock_guard lock(gMutex);
    req = std::exchange(gLookRequest, std::nullopt);
  }
  if (!req) return;
  LookResult r;
  r.id = req->id;
  if (pal)
    if (const auto hit = lookedAt(src, cam, seeThrough, req->reach)) {
      r.hit = true;
      r.x = hit->first.x, r.y = hit->first.y, r.z = hit->first.z;
      r.block = pal->nameOf(reinterpret_cast<std::uintptr_t>(hit->second));
    }
  std::lock_guard lock(gMutex);
  gLookResult = std::move(r);
}

void endSave(Reads &t, std::string error) {
  t.save.active = false;
  t.save.error = std::move(error);
  t.save.done = t.save.error.empty();
  t.saving.reset();
  t.saveIndex.clear();
  t.saveAir.clear();
  t.saveData.clear();
  t.savePending.clear();
  t.savePending.shrink_to_fit();
  t.saveReady.clear();
  t.savePieces.clear();
  std::lock_guard lock(gMutex);
  gSaveStatus = t.save;
}

/** Starts piece k of the job: its box, an empty structure, its chunk columns. */
void beginPiece(Reads &t, std::size_t k) {
  const auto &b = t.savePieces[k];
  t.savePiece = k;
  t.saveX = b.x1, t.saveY = b.y1, t.saveZ = b.z1;
  const schematic::Size size{b.x2 - b.x1 + 1, b.y2 - b.y1 + 1, b.z2 - b.z1 + 1};
  t.saveIndex.clear(); // a palette per file
  t.saveAir.clear();
  t.saveData.clear();
  t.saving = std::make_shared<schematic::StructureOut>();
  t.saving->size = size;
  t.saving->origin[0] = t.saveX, t.saving->origin[1] = t.saveY, t.saving->origin[2] = t.saveZ;
  t.saving->blocks.assign(std::size_t(size.volume()), schematic::StructureOut::kNone);
  t.savePending.clear();
  for (int cx = floorDiv16(t.saveX); cx <= floorDiv16(t.saveX + size.x - 1); cx++)
    for (int cz = floorDiv16(t.saveZ); cz <= floorDiv16(t.saveZ + size.z - 1); cz++) t.savePending.push_back({cx, cz});
  t.saveReady.clear();
  t.saveColumnAt = 0;
  t.saveColumnEmpty = true;
  t.saveCells = 0;
  t.saveNextLook = 0;
  t.save.piece = int(k);
  t.save.pieceBox = b;
  t.save.waitingChunks = 0;
  std::lock_guard lock(gMutex);
  gSaveStatus = t.save;
}

/** The piece is saved: to the worker, and the next one begins (or the job ends). */
void finishPiece(Reads &t) {
  // A column begun again after its chunk went away read some block entities twice: the last one counts.
  auto &be = t.saving->blockEntities;
  std::stable_sort(be.begin(), be.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
  const auto last = std::unique(be.rbegin(), be.rend(), [](const auto &a, const auto &b) { return a.first == b.first; });
  be.erase(be.begin(), last.base());
  t.saveCellsBefore += std::size_t(t.saving->size.volume());
  {
    std::lock_guard lock(gMutex);
    if (gSaveGen == t.saveGen) // not stopped or begun again meanwhile
      gSaved.push_back({int(t.savePiece), int(t.savePieces.size()), std::move(t.saving)});
  }
  t.saving.reset();
  if (t.savePiece + 1 < t.savePieces.size()) return beginPiece(t, t.savePiece + 1);
  t.save.cells = t.save.total;
  endSave(t, "");
}

/** The palette entry for a Block (its own tag, `off` in it, as the game writes it); -1 when it does not read. */
template <class Pal>
std::int32_t saveEntry(Reads &t, std::uintptr_t block, const Pal &pal, std::size_t off) {
  if (auto it = t.saveIndex.find(block); it != t.saveIndex.end()) return it->second;
  if (!block || !heapPtr(block) || off == SIZE_MAX || rd(block + off) != gCode.tagVt) return -1;
  std::string entries;
  if (!tagEntries(reinterpret_cast<const void *>(block + off), entries)) return -1;
  const auto idx = std::int32_t(t.saving->palette.size());
  if (idx >= schematic::StructureOut::kNone) return -2; // more kinds than a cell's two bytes hold
  t.saving->palette.push_back(std::move(entries));
  t.saveAir.push_back(pal.nameOf(block) == "minecraft:air");
  // The client is only told what it needs to show the block (its colour, its text…), and only of such is it asked for.
  const auto spec = t.client ? pal.specOf(block) : std::nullopt;
  t.saveData.push_back(!t.client || (spec && schematic::mayHaveData(*spec)));
  t.saveIndex.emplace(block, idx);
  return idx;
}

constexpr std::int64_t kSavePieceCells = 256 * 256 * 256; // a file at most: two bytes a cell here, 8 in the file
constexpr std::size_t kSaveMaxPieces = 64;

/** As runErrorScan; tagOff: where a Block has its tag (SIZE_MAX: not known yet). */
template <class Pal, class Loaded>
void runSave(Reads &t, void *src, const Pal *pal, std::size_t tagOff, const Loaded &loaded) {
  std::uint64_t gen;
  SaveBox box;
  bool cancel;
  {
    std::lock_guard lock(gMutex);
    gen = gSaveGen;
    box = gSaveBox;
    cancel = gSaveCancel;
  }
  if (gen != t.saveGen) { // a new job
    t.saveGen = gen;
    t.save = {};
    t.save.gen = gen;
    t.save.active = true;
    t.saveIndex.clear();
    t.saveAir.clear();
    t.saveData.clear();
    t.saving.reset();
    if (cancel) return endSave(t, "取消了");
    t.saveSource = src;
    const SaveBox all{std::min(box.x1, box.x2), std::min(box.y1, box.y2), std::min(box.z1, box.z2),
                      std::max(box.x1, box.x2), std::max(box.y1, box.y2), std::max(box.z1, box.z2)};
    const schematic::Size size{all.x2 - all.x1 + 1, all.y2 - all.y1 + 1, all.z2 - all.z1 + 1};
    t.save.total = std::size_t(size.volume());
    if (!gCode.save || !gCode.chunks) return endSave(t, "这个游戏版本的存档函数没对上，保存不了");
    if (!pal || tagOff == SIZE_MAX) return endSave(t, "方块表还没读好，稍等再试");
    if (gCode.minHeightOff && gCode.maxHeightOff) {
      const int minY = *reinterpret_cast<const std::int16_t *>(reinterpret_cast<std::uintptr_t>(src) + gCode.minHeightOff);
      const int maxY = *reinterpret_cast<const std::int16_t *>(reinterpret_cast<std::uintptr_t>(src) + gCode.maxHeightOff);
      if (all.y1 < minY || all.y2 >= maxY)
        return endSave(t, "超出世界高度（这个维度 " + std::to_string(minY) + " 到 " + std::to_string(maxY - 1) + "）");
    }
    // Past what one piece may hold in memory: pieces of the whole height, square-ish, split on the world's chunk
    // lines (each 16x16 column of the box in one piece, as a .sgpk wants), walked in rows.
    t.savePieces.clear();
    std::int64_t px = size.x, pz = size.z;
    if (size.volume() > kSavePieceCells) {
      const std::int64_t area = kSavePieceCells / size.y; // columns a piece may have
      std::int64_t side = std::int64_t(std::sqrt(double(area)));
      if (side >= 16) side -= side % 16;
      px = std::min<std::int64_t>(size.x, std::max<std::int64_t>(1, side));
      pz = std::min<std::int64_t>(size.z, std::max<std::int64_t>(1, area / px));
      if (pz >= 16 && pz < size.z) pz -= pz % 16;
    }
    const auto split = [](int lo, int hi, std::int64_t p) {
      std::vector<std::array<int, 2>> out;
      if (p >= std::int64_t(hi) - lo + 1) {
        out.push_back({lo, hi});
        return out;
      }
      p = std::max<std::int64_t>(16, p - p % 16);
      for (std::int64_t a = std::int64_t(floorDiv16(lo)) * 16; a <= hi; a += p)
        out.push_back({int(std::max<std::int64_t>(a, lo)), int(std::min<std::int64_t>(a + p - 1, hi))});
      return out;
    };
    const auto xs = split(all.x1, all.x2, px), zs = split(all.z1, all.z2, pz);
    if (xs.size() * zs.size() > kSaveMaxPieces)
      return endSave(t, "选区太大：" + std::to_string(size.volume()) + " 格（最多大约 10 亿格；把选区分开存）");
    for (std::size_t ix = 0; ix < xs.size(); ix++)
      for (std::size_t j = 0; j < zs.size(); j++) {
        const std::size_t iz = ix % 2 ? zs.size() - 1 - j : j; // back and forth: the next piece is beside this one
        t.savePieces.push_back({xs[ix][0], all.y1, zs[iz][0], xs[ix][1], all.y2, zs[iz][1]});
      }
    t.save.pieces = int(t.savePieces.size());
    t.saveCellsBefore = 0;
    beginPiece(t, 0);
  }
  if (!t.save.active || !t.saving) return;
  if (src != t.saveSource) return endSave(t, "换了维度，没保存");
  if (!pal) return endSave(t, "方块表没了，没保存");
  auto &out = *t.saving;
  const int sx = out.size.x, sy = out.size.y, sz = out.size.z;
  const auto deadline = Clock::now() + std::chrono::microseconds(t.client ? 1500 : 4000);
  std::string entries;
  // The cells of a chunk column inside the box: x0..x1, z0..z1 (box coordinates), every y.
  struct Span {
    int x0, x1, z0, z1;
    std::size_t cells;
  };
  const auto spanOf = [&](const std::array<int, 2> &c) {
    Span sp{std::max(0, c[0] * 16 - t.saveX), std::min(sx - 1, c[0] * 16 + 15 - t.saveX),
            std::max(0, c[1] * 16 - t.saveZ), std::min(sz - 1, c[1] * 16 + 15 - t.saveZ), 0};
    sp.cells = std::size_t(sp.x1 - sp.x0 + 1) * std::size_t(sy) * std::size_t(sp.z1 - sp.z0 + 1);
    return sp;
  };
  bool looked = false, columnChecked = false;
  for (int n = 0; !t.savePending.empty(); n++) {
    if ((n & 255) == 255 && Clock::now() > deadline) break;
    if (!t.saveReady.empty() && !columnChecked) { // still loaded? (else begun again once it is)
      if (!loaded(t.saveReady.back()[0], t.saveReady.back()[1])) {
        t.saveReady.pop_back();
        t.saveColumnAt = 0;
        t.saveColumnEmpty = true;
        continue;
      }
      columnChecked = true;
    }
    if (t.saveReady.empty()) { // which columns are loaded now: at most once a tick, every second while none
      if (looked || t.ticks < t.saveNextLook) break;
      looked = true;
      std::size_t waiting = 0;
      for (const auto &c : t.savePending) {
        if (loaded(c[0], c[1]))
          t.saveReady.push_back(c);
        else
          waiting++;
      }
      t.save.waitingChunks = waiting;
      if (t.saveReady.empty()) t.saveNextLook = t.ticks + 20;
      continue;
    }
    const auto sp = spanOf(t.saveReady.back());
    const int w = sp.z1 - sp.z0 + 1;
    const std::size_t k = t.saveColumnAt;
    const int bx = sp.x0 + int(k / (std::size_t(sy) * std::size_t(w))), by = int(k / std::size_t(w) % std::size_t(sy)),
              bz = sp.z0 + int(k % std::size_t(w));
    const std::size_t i = (std::size_t(bx) * std::size_t(sy) + std::size_t(by)) * std::size_t(sz) + std::size_t(bz);
    const BlockPos pos{t.saveX + bx, t.saveY + by, t.saveZ + bz};
    const auto block = reinterpret_cast<std::uintptr_t>(virtualFn<GetBlockFn>(src, kSlotGetBlock)(src, &pos));
    const auto idx = saveEntry(t, block, *pal, tagOff);
    if (idx == -2) return endSave(t, "方块种类太多（超过 65535 种），没保存；把选区分成几块");
    if (idx < 0) return endSave(t, "有方块读不出存档数据（" + pal->nameOf(block) + "），没保存");
    out.blocks[i] = std::uint16_t(idx);
    if (!t.saveAir[std::size_t(idx)]) {
      t.saveColumnEmpty = false;
      if (t.saveData[std::size_t(idx)] && blockEntityEntries(src, pos, entries)) out.blockEntities.emplace_back(std::int64_t(i), std::move(entries));
      if (gCode.extra) {
        const auto extra = reinterpret_cast<std::uintptr_t>(virtualFn<GetBlockFn>(src, kSlotGetExtraBlock)(src, &pos));
        if (extra && extra != block) {
          const auto wi = saveEntry(t, extra, *pal, tagOff);
          if (wi >= 0 && !t.saveAir[std::size_t(wi)]) {
            if (out.water.empty()) out.water.assign(out.blocks.size(), schematic::StructureOut::kNone);
            out.water[i] = std::uint16_t(wi);
          }
        }
      }
    }
    if (++t.saveColumnAt >= sp.cells) { // the column is done
      // The client gets a chunk before what is in it: one with nothing at all is looked at again a little later.
      if (std::exchange(t.saveColumnEmpty, true) && t.client)
        if (const auto &c = t.saveReady.back(); t.saveEmpty.insert(chunkKey(c[0], c[1])).second) {
          t.saveCame[chunkKey(c[0], c[1])] = Clock::now();
          t.saveReady.pop_back();
          t.saveColumnAt = 0;
          columnChecked = false;
          continue;
        }
      t.saveCells += sp.cells;
      const auto done = t.saveReady.back();
      t.saveReady.pop_back();
      if (const auto it = std::find(t.savePending.begin(), t.savePending.end(), done); it != t.savePending.end()) {
        *it = t.savePending.back();
        t.savePending.pop_back();
      }
      t.saveColumnAt = 0;
      columnChecked = false;
    }
  }
  t.save.cells = t.saveCellsBefore + t.saveCells + t.saveColumnAt;
  t.save.blockEntities = out.blockEntities.size();
  t.save.palette = out.palette.size();
  if (t.savePending.empty()) return finishPiece(t);
  if (t.ticks % 10 == 0) {
    std::lock_guard lock(gMutex);
    gSaveStatus = t.save;
  }
}

/** Hopper counters: what is in each hopper now is counted and taken out. */
void runHoppers(void *src, const schematic::PaletteIndex *pal) {
  if (gPaused.load(std::memory_order_relaxed)) return;
  std::vector<std::array<int, 3>> want;
  std::uint64_t reset;
  {
    std::lock_guard lock(gMutex);
    want = gHoppers;
    reset = gHopperReset;
  }
  if (want.empty() && S.hoppers.empty()) return;
  const bool zero = reset != S.hopperReset;
  S.hopperReset = reset;
  bool changed = zero || want.size() != S.hoppers.size();
  std::vector<Server::Hopper> next;
  for (const auto &w : want) {
    auto it = std::find_if(S.hoppers.begin(), S.hoppers.end(), [&](const Server::Hopper &h) {
      return h.count.x == w[0] && h.count.y == w[1] && h.count.z == w[2];
    });
    if (it != S.hoppers.end() && !zero) {
      next.push_back(std::move(*it));
      continue;
    }
    Server::Hopper h;
    h.count.x = w[0], h.count.y = w[1], h.count.z = w[2];
    h.source = src;
    changed = true;
    next.push_back(std::move(h));
  }
  S.hoppers = std::move(next);
  for (auto &h : S.hoppers) {
    auto &c = h.count;
    if (h.source != src) continue; // another dimension's: kept as it is
    const bool was = c.found;
    c.found = false;
    const BlockPos pos{c.x, c.y, c.z};
    const auto block = reinterpret_cast<std::uintptr_t>(virtualFn<GetBlockFn>(src, kSlotGetBlock)(src, &pos));
    if (pal && block && pal->nameOf(block) == "minecraft:hopper") {
      const auto actor = reinterpret_cast<std::uintptr_t>(virtualFn<GetBlockEntityFn>(src, kSlotGetBlockEntity)(src, &pos));
      const auto inside = containerOf(actor);
      if (inside && slotOf(rd(inside), kSlotRemoveItem) == gCode.removeItem) {
        c.found = true;
        c.ticks++;
        auto *container = reinterpret_cast<void *>(inside);
        const int size = std::clamp(virtualFn<ContainerSizeFn>(container, kSlotContainerSize)(container), 0, 5);
        for (int i = 0; i < size; i++) {
          const auto stack = reinterpret_cast<std::uintptr_t>(virtualFn<ContainerItemFn>(container, kSlotContainerItem)(container, i));
          if (!stack || !heapPtr(stack) || rd(stack) != gCode.stackVt) continue;
          InvSlot slot;
          if (!readStack(stack, slot) || slot.item.empty() || slot.count <= 0) continue;
          virtualFn<RemoveItemFn>(container, kSlotRemoveItem)(container, i, slot.count);
          h.items[slot.item] += std::uint64_t(slot.count);
          c.total += std::uint64_t(slot.count);
          changed = true;
        }
      }
    }
    changed = changed || was != c.found;
  }
  if (!changed && S.ticks % 20 != 0) return;
  std::vector<HopperCount> list;
  for (auto &h : S.hoppers) {
    h.count.items.assign(h.items.begin(), h.items.end());
    std::sort(h.count.items.begin(), h.count.items.end(),
              [](const auto &a, const auto &b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
    list.push_back(h.count);
  }
  std::lock_guard lock(gMutex);
  gHopperCounts = std::move(list);
}

/** Another world, or the same one opened again: what was kept for the last one goes. */
void forgetWorld() {
  S.undo.clear();
  S.paste = {}; // a paste going on ends with its world
  S.pasteOps = nullptr;
  S.pasteData = nullptr;
  S.pasteRetry.clear();
  S.pasteFillLater.clear();
  S.pasteNext.clear();
  S.pasteHalves.clear();
  S.pasteRails.clear();
  S.pasteFitted.clear();
  S.pasteAway.clear();
  S.pasteFilled.clear();
  S.undoFilled.clear();
  S.chests.clear();
  S.fixes.clear();
  S.hoppers.clear();
  S.placedAt.clear();
  S.railTries.clear();
  S.comparators.clear();
  S.comparatorsShown = false;
  S.noSuchItem.clear(); // this world may have other add-ons
  S.viewBlock = 0;
  S.digging = {};
  S.errorScan = nullptr; // begun again
  if (S.save.active) endSave(S, "换了世界，没保存");
  std::lock_guard lock(gMutex);
  S.pasteGen = gPasteGen; // nor does one asked for in the old world begin in this one
  S.palette = nullptr;
  gHoppers.clear();
  gHopperCounts.clear();
  gFixQueue.clear();
  gReselect = false; // asked for on a server perhaps, where nobody takes it
  gPrintPlan = nullptr;
  gErrorScan = nullptr;
  gErrorReport.reset();
  gSeenNames.clear();
  gDataAsk = nullptr;
  gDataSeen = nullptr;
  gDataSeenFor = nullptr;
  gEntityOps = nullptr;
  gErrorLive.reset();
  gComparators.reset();
  // The game freed its blocks and made them anew: nothing may be placed by the old ones' addresses.
  gPaletteSource = {};
  gPaletteBlocks = nullptr;
  gPalette = nullptr;
  gReplaceable = gRails = gFitted = nullptr;
}

/** Has the players hear once more which of the double chests beside op's cell belong together: the half that leads says it. */
void tellPairsBeside(void *src, const PlaceOp &op) {
  for (const auto &[dx, dz] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) {
    PlaceOp at;
    at.x = op.x + dx, at.y = op.y, at.z = op.z + dz;
    if (slotsAt(src, {at.x, at.y, at.z}) != 2 * schematic::kChestSlots) continue;
    const auto e = blockEntityAt(src, {at.x, at.y, at.z});
    if (!e) continue;
    if (!e->pairLead) at.x += e->pairDx, at.z += e->pairDz;
    at.block = reinterpret_cast<std::uintptr_t>(getBlock(src, at));
    tellAgain(src, at);
  }
}

constexpr std::uint64_t kFixTicks = 40, kSettled = 10;

/**
 * The player who puts a chest down sees it join one beside it at once, by what stands there on their side: when one of
 * those was turned here a moment before, they had not heard of it yet. And other players hear only how things are at the
 * end of a tick, and of two that went in in the same one on both sides of a chunk border maybe the other way round.
 */
bool seenOtherwise(void *src, const Server::Fix &f, const schematic::PaletteIndex &pal) {
  const auto itsHalf = [&](int x, int z) { return f.data.paired && x == f.data.pairX && z == f.data.pairZ; };
  const int kind = schematic::chestKind(pal.nameOf(f.op.block));
  const auto other = [&](int dx, int dz) { // one it does not belong with
    return !itsHalf(f.op.x + dx, f.op.z + dz) && chestAt(src, f.op.x + dx, f.op.y, f.op.z + dz, pal).kind == kind;
  };
  const auto changed = [&](const Server::Fix &g) {
    if (g.op.y != f.op.y || std::abs(g.op.x - f.op.x) + std::abs(g.op.z - f.op.z) != 1) return false;
    if (g.set && g.set <= f.there && f.there - g.set <= kSettled) return true;
    return g.there == f.there && !itsHalf(g.op.x, g.op.z) && (g.op.x >> 4 != f.op.x >> 4 || g.op.z >> 4 != f.op.z >> 4);
  };
  return std::any_of(S.fixes.begin(), S.fixes.end(), changed) && (other(1, 0) || other(-1, 0) || other(0, 1) || other(0, -1));
}

/**
 * Easy place: once the block is there and is the structure's block turned another way (by where the player
 * looked), its turn states (facing, axis, half, repeater delay…) become the structure's; powered/lit and the like
 * stay. Watched for two seconds, so it is also turned when the game places it late or turns it back. In creative the
 * structure's contents go in too; in survival only what turns a head.
 */
void runFixes(void *src, const schematic::PaletteIndex &pal) {
  std::erase_if(S.fixes, [&](Server::Fix &f) {
    if (S.ticks > f.asked + kFixTicks) return true;
    const auto have = reinterpret_cast<std::uintptr_t>(getBlock(src, f.op));
    if (!have || std::any_of(S.chests.begin(), S.chests.end(), [&](const auto &c) {
          return c.op.x == f.op.x && c.op.y == f.op.y && c.op.z == f.op.z; // on its way
        }))
      return false;
    const bool fill = f.data && !f.filled && (creative() || f.data.onlyTurns());
    const bool look = f.turn && have != f.seen && f.sets < 3;
    if (f.turn) f.seen = have;
    const auto done = [&](std::uintptr_t now) {
      f.sets++;
      f.set = S.ticks;
      f.seen = now;
      gFixesDone.fetch_add(1, std::memory_order_relaxed);
    };
    bool same = have == f.op.block; // it is the structure's block, turned right or not
    const bool chest = f.data.nbt && gCode.save && schematic::chestKind(pal.nameOf(have)) && pal.nameOf(have) == pal.nameOf(f.op.block);
    if (f.tell && S.ticks >= f.tell) tellPairsBeside(src, f.op), f.tell = 0;
    if (chest && !f.there) f.there = S.ticks;
    if (chest && S.ticks < f.there + kSettled) f.doubt = f.doubt || seenOtherwise(src, f, pal);
    if (chest && look) { // turned, and with the half it belongs with
      if (!same || joinedWrong(src, f.op, f.data, pal)) {
        // The other players have to hear of it as it went in, before it is turned: new there, it would join one beside it.
        if (f.there == S.ticks || besideChanged(f.op)) {
          f.seen = 0;
          return false;
        }
        const auto set = setChest(src, f.op, f.data, fill, kFlagsPrint, pal);
        if (set == ChestSet::No) return false;
        done(set == ChestSet::Done ? f.op.block : have);
        if (set == ChestSet::Later) {
          f.filled = f.filled || fill;
          return false;
        }
        same = true;
      }
      joinHalves(src, f.op, f.data, pal);
    } else if (chest && same && !fill && f.doubt && S.ticks >= std::max(f.there, f.set) + kSettled) { // put in once more, for all to see
      if (besideChanged(f.op)) return false;
      f.doubt = false;
      if (resetChest(src, f.op, f.data, false, kFlagsPrint, pal)) f.set = S.ticks, f.tell = S.ticks + kSettled / 2;
      return false;
    } else if (!same && (fill || look)) {
      const auto haveSpec = pal.specOf(have), wantSpec = pal.specOf(f.op.block);
      same = haveSpec && wantSpec && haveSpec->name == wantSpec->name;
      const auto turned = look && haveSpec && wantSpec ? schematic::easy::turnedLike(*haveSpec, *wantSpec) : std::nullopt;
      // None: not there yet, another block, or nothing to turn.
      if (const auto m = turned ? pal.find(*turned) : std::nullopt; m && m->handle != have) {
        PlaceOp op = f.op;
        op.block = m->handle;
        // 红石元件：先拿掉（不通知旁边，不掉东西）再放，游戏才按新方向把它接进红石电路
        if (!op.extra && schematic::easy::rewireOnTurn(haveSpec->name)) {
          const auto air = pal.find(schematic::BlockSpec{"minecraft:air", {}});
          if (air && air->handle) {
            PlaceOp gone = op;
            gone.block = air->handle;
            setBlock(src, gone, kFlagsPaste);
          }
        }
        if (setBlock(src, op, kFlagsPrint)) {
          done(m->handle);
          same = true;
        } else {
          PlaceOp back = op;
          back.block = have;
          setBlock(src, back, kFlagsPrint);
        }
      }
    }
    if (fill && same) { // after the turn, which may take the block out
      PlaceOp now = f.op;
      now.block = reinterpret_cast<std::uintptr_t>(getBlock(src, f.op));
      tellAgain(src, now);
      f.filled = loadBlockData(src, f.op.x, f.op.y, f.op.z, f.data) || ++f.fillTries >= 3;
      if (chest) joinHalves(src, f.op, f.data, pal);
    }
    return !f.turn && f.filled; // only the contents: done once they are in
  });
}

/** Ticks per second and CPU time per tick, over about a second (this is called once per level tick). */
void countTick(Clock::time_point now) {
  timespec ts{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
  const std::int64_t cpu = std::int64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec;
  const std::int64_t wall = std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
  // Half a second in which this thread did next to nothing: the game was paused, which is not lag.
  const bool paused = wall - S.lastWall > 500000000 && (cpu - S.lastCpu) * 5 < wall - S.lastWall;
  if (S.lastCpu && !paused && wall - S.statWall < 3000000000LL) {
    S.statMax = std::max(S.statMax, double(cpu - S.lastCpu) / 1e6);
    S.statTicks++;
  } else { // the first tick, or after a pause: start again
    S.statWall = wall;
    S.statCpu = cpu;
    S.statTicks = 0;
    S.statMax = 0;
  }
  S.lastWall = wall;
  S.lastCpu = cpu;
  if (S.statTicks >= 20 || (S.statTicks > 0 && wall - S.statWall >= 1000000000)) {
    TickStats t;
    t.valid = true;
    t.tps = S.statTicks * 1e9 / double(std::max<std::int64_t>(wall - S.statWall, 1));
    t.mspt = double(cpu - S.statCpu) / 1e6 / S.statTicks;
    t.msptMax = S.statMax;
    {
      std::lock_guard lock(gMutex);
      gTickStats = t;
    }
    S.statWall = wall;
    S.statCpu = cpu;
    S.statTicks = 0;
    S.statMax = 0;
  }
}

/** How far a player of this world is from where the one who plays on this device stands (as game::fromOwnEyes). */
float fromOwnPlace(void *self) {
  const auto *game = gameData();
  if (!game) return 0;
  const auto at = rd(reinterpret_cast<std::uintptr_t>(self) + game->easy.pos); // into an array of floats: by 4 bytes
  return untag(at) >= 0x10000 && (at & 3) == 0 ? fromOwnEyes(*reinterpret_cast<const float(*)[3]>(at)) : 0;
}

void serverTick(void *self) {
  const auto now = Clock::now();
  if (gCode.botVt && rd(reinterpret_cast<std::uintptr_t>(self)) == gCode.botVt) return;
  const auto *game = gameData();
  const bool hosts = game && game->hostingFlag && static_cast<const std::uint8_t *>(self)[game->hostingFlag] == 1;
  if (!S.own.tick(self, fromOwnPlace(self), now, hosts)) return; // a friend in this world
  countTick(now);
  if (self != S.player) {
    S.player = self;
    gServerPlayer = self;
    S.worldAsked = now;
    S.found = false;
    S.nextDiscover = S.ticks;
    S.lastWanted.clear();
  } else if (now - S.lastTick > std::chrono::seconds(20)) {
    S.worldAsked = now;
    S.found = false; // perhaps another world: look again
    S.nextDiscover = S.ticks;
  } else if (now - S.lastTick > std::chrono::seconds(2)) {
    S.worldAsked = now; // so may this be, with the player where the last one was; the same one keeps what was found
  }
  S.lastTick = now;
  S.ticks++;
  gTicksNow.store(S.ticks, std::memory_order_relaxed);
  if (!S.found) gOwnSource.store(0, std::memory_order_relaxed);
  S.map.takeNewer(); // read on the worker thread: here it would hold up the tick
  const bool perhapsNew = S.worldAsked == now;
  {
    std::lock_guard lock(gMutex);
    gLastTick = now;
    if (perhapsNew) { // what was seen last may be another world's: its death is none of this one's, nor its villages
      gPlayerInfo = {};
      gVillageScan.reset();
      gView = {};
      gHeldAt = {};
    }
  }
  if (perhapsNew || S.ticks >= S.nextInfo) {
    S.nextInfo = S.ticks + 20;
    readPlayerInfo(self);
    readVillages(self);
  }
  {
    const bool asked = S.worldAsked != Clock::time_point{};
    bool other;
    std::uint64_t world;
    {
      std::lock_guard lock(gMutex);
      if (asked && gWorldRead <= S.worldAsked) return;
      world = gWorldGen;
      other = world != S.worldGen;
      if (asked) other = other || (gWorld.empty() && !S.found);
      else other = other && !gWorld.empty() && gWorld[0] != '?'; // one that is known, and nothing here told of a change
    }
    if (other) {
      forgetWorld();
      S.worldGen = world;
      S.found = false;
      S.nextDiscover = S.ticks;
    }
    S.worldAsked = {};
  }
  if (!S.found) {
    if (!gActive.load(std::memory_order_relaxed) || S.ticks < S.nextDiscover) return;
    discover(self);
    S.nextDiscover = S.ticks + 100;
    if (!S.found) return;
  }
  void *src = currentSource();
  if (!src) { // changed dimension, or the path broke
    S.found = false;
    S.nextDiscover = S.ticks;
    return;
  }
  const auto source = reinterpret_cast<std::uintptr_t>(src);
  const auto dimension = gCode.dimensionOff ? rd(source + gCode.dimensionOff) : 0;
  gOwnDimension.store(dimension, std::memory_order_relaxed);
  gOwnSource.store(source, std::memory_order_relaxed);
  if (dimension != S.dimension) { // through a portal: what is asked for the last one is not for this one
    if (S.dimension) {
      S.fixes.clear();
      readPlayerInfo(self);
    }
    S.dimension = dimension;
  }

  std::shared_ptr<const std::vector<PlaceOp>> pasteOps;
  std::shared_ptr<const std::vector<BlockData>> pasteData;
  std::shared_ptr<const std::vector<PrintOp>> plan;
  std::shared_ptr<const std::vector<EntityPrintOp>> entityOps;
  std::string entityKey;
  std::shared_ptr<const std::unordered_set<std::uintptr_t>> replaceable, rails, fitted;
  std::uint64_t pasteGen;
  bool pasteUndo;
  bool stop, printerOn, autoSelect, reselect, restock, toolGuard, preview, autoElytra;
  bool saveClient;
  int rate, guardLeft, elytraLeft;
  std::shared_ptr<const schematic::PaletteIndex> pal;
  std::string wanted;
  std::vector<std::string> stock;
  std::shared_ptr<const std::unordered_set<std::string>> stockBuilding;
  std::optional<BlockPos> digging;
  {
    std::lock_guard lock(gMutex);
    if (S.ticks % 4 == 0 && !gStock.empty()) {
      stock = gStock;
      stockBuilding = gStockBuilding;
    }
    pasteOps = gPasteOps;
    pasteData = gPasteData;
    pasteGen = gPasteGen;
    pasteUndo = gPasteUndo;
    stop = std::exchange(gPasteStop, false);
    plan = gPrintPlan;
    entityOps = gEntityOps;
    entityKey = gEntityKey;
    printerOn = gPrinterOn && (gPrintDimension < 0 || gPlayerInfo.dimension < 0 || gPrintDimension == gPlayerInfo.dimension);
    rate = gPrinterRate;
    autoSelect = gAutoSelect;
    restock = gRestock;
    wanted = gWanted;
    reselect = std::exchange(gReselect, false);
    replaceable = gReplaceable;
    rails = gRails;
    fitted = gFitted;
    toolGuard = gToolGuard;
    guardLeft = gToolGuardLeft;
    if (gDigging && gToolSwitch && now - gDigging->at < std::chrono::milliseconds(300)) digging = gDigging->pos;
    gDigging.reset();
    preview = gPreview;
    saveClient = gSaveClient;
    autoElytra = gAutoElytra;
    elytraLeft = gElytraLeft;
    pal = S.palette = gPalette;
    for (const auto &[op, data, turn] : gFixQueue) {
      // the same cell again: watch it from now
      std::erase_if(S.fixes, [&](const Server::Fix &f) { return f.op.x == op.x && f.op.y == op.y && f.op.z == op.z; });
      if (S.fixes.size() >= 256) continue;
      auto &f = S.fixes.emplace_back();
      f.op = op, f.data = data, f.turn = turn;
      f.asked = S.ticks;
      if (!data.nbt && pal && schematic::chestKind(pal->nameOf(op.block))) // 替换方块 made it a chest: a single one
        f.data.nbt = std::make_shared<const std::string>();
    }
    gFixQueue.clear();
  }
  if (!S.chests.empty() && pal) runChests(src, *pal);
  if (!S.fixes.empty() && pal) runFixes(src, *pal);
  if ((gNoCooldown.load(std::memory_order_relaxed) || gDefaultDelay.load() > 0) && S.gameModeOff) {
    const auto g = rd(reinterpret_cast<std::uintptr_t>(S.player) + S.gameModeOff);
    if (heapPtr(g) && (rd(g) == gCode.survivalVt || typeNameOf(S.map, g) == "8GameMode")) {
      gServerModeSeen.fetch_add(1, std::memory_order_relaxed);
      applyCooldown(reinterpret_cast<void *>(g));
    }
  }
  const bool elytraReady = S.inventory && gCode.items && gCode.sendInventory && gCode.equipment;
  if (autoElytra && S.ticks % 10 == 5) {
    if (!elytraReady) {
      std::lock_guard lock(gMutex);
      gElytraSeen = std::string("缺：") + (S.inventory ? "" : "背包 ") + (gCode.items ? "" : "物品 ") +
                    (gCode.sendInventory ? "" : "同步 ") + (gCode.equipment ? "" : "装备");
    } else if (creative()) {
      std::lock_guard lock(gMutex);
      gElytraSeen = "创造模式不换";
    } else {
      runAutoElytra(elytraLeft);
    }
  }
  if (digging) chooseTool(*digging);
  HandInfo hand;
  if (toolGuard && S.inventory && gCode.items && gCode.select && !creative()) runToolGuard(guardLeft, hand);
  std::optional<ContainerView> view;
  if (preview && gCode.containerInit && gCode.stacks && S.ticks % 4 == 0) {
    view.emplace();
    runPreview(src, replaceable.get(), pal.get(), *view);
  }
  if (S.ticks % 4 == 2) runComparators(src);
  runDataLook(src, pal.get());
  runLook(src, latestCamera(), replaceable ? pal.get() : nullptr, [&](std::uintptr_t b) { return replaceable->contains(b); });
  const auto chunkThere = [&](int x, int z) { return virtualFn<GetChunkFn>(src, gSlots.getChunkXZ)(src, x, z) != nullptr; };
  if (gCode.chunks && !saveClient) runSave(S, src, pal.get(), gBlockTagOff.load(std::memory_order_relaxed), chunkThere);
  if (gCode.removeItem && gCode.stacks) runHoppers(src, pal.get());
  {
    std::shared_ptr<const ErrorScan> scan;
    {
      std::lock_guard lock(gMutex);
      scan = gErrorScan && !gErrorScan->client ? gErrorScan : nullptr;
      if (scan && scan->placement.dimension >= 0 && gPlayerInfo.dimension >= 0 &&
          scan->placement.dimension != gPlayerInfo.dimension)
        scan = nullptr; // through a portal just now: the worker does not know yet
    }
    runErrorScan(S, src, gCode.chunks ? scan : nullptr, pal.get(), chunkThere);
  }
  std::optional<std::string> held;
  if (S.ticks % 10 == 3 && S.inventory)
    if (const int sel = selectedSlot(); sel >= 0 && sel < kHotbarSlots)
      if (const auto inv = readInventory(); !inv.empty()) held = inv[std::size_t(sel)].item;
  runPaste(src, pasteOps, pasteData, pasteGen, stop, pasteUndo, rails.get(), fitted.get(), pal.get());
  std::string missing, note;
  std::uint64_t printed = 0;
  if (printerOn) runPrinter(src, plan, rate, replaceable, rails.get(), missing, printed);
  if (printerOn) runEntityPrinter(src, entityOps, entityKey, rails.get(), replaceable.get(), missing, printed);
  if (S.inventory)
    if (const int sel = selectedSlot(); sel >= 0 && sel < kHotbarSlots) S.slotUsed[std::size_t(sel)] = S.ticks;
  if (!stock.empty() && stockBuilding && S.inventory && gCode.sendInventory) runStock(stock, *stockBuilding);
  if (reselect) S.lastWanted = "\n"; // not an item: runSelect looks again
  if ((autoSelect || reselect) && S.inventory) {
    if (!runSelect(wanted, note)) {
      S.lastWanted.clear();
      std::lock_guard lock(gMutex);
      if (reselect) gReselect = true;
    }
  } else {
    S.lastWanted.clear();
  }
  std::optional<Restocked> restocked;
  if (restock && S.inventory && gCode.sendInventory && !creative()) runRestock(restocked);
  else S.handSlot = -1;
  std::shared_ptr<InventoryCounts> carried;
  std::optional<std::unordered_set<std::string>> loose;
  if (S.inventory && S.ticks % 5 == 0) { // for the materials list: what is collected already
    const auto inv = readInventory();
    if (S.ticks % 10 == 0) carried = std::make_shared<InventoryCounts>();
    if (!inv.empty()) loose.emplace();
    tellAtHand(inv);
    for (const auto &slot : inv) {
      if (slot.item.empty()) continue;
      loose->insert(slot.item);
      if (!carried) continue;
      (*carried)[slot.item] += slot.count;
      if (const auto user = endsWith(slot.item, "shulker_box") ? userDataOf(slot.stack) : 0) { // with what is inside
        (void)S.map.missed();
        addContainedItems(S.map, user, *carried);
        mapIfMissed();
      }
    }
  }

  UndoInfo undoInfo;
  undoInfo.pastes = std::size_t(std::count_if(S.undo.begin(), S.undo.end(), [&](const auto &r) { return r.source == src; }));
  if (const auto newest = newestUndo(src); newest != S.undo.rend()) undoInfo.blocks = newest->old.size(), undoInfo.partial = newest->partial;
  std::lock_guard lock(gMutex);
  gPasteStatus = S.paste;
  gUndoInfo = undoInfo;
  gPrinted += printed;
  gCreative = creative();
  if (carried) gInventory = std::move(carried);
  if (S.ticks % 5 == 0) gCarriedRead = loose.has_value();
  if (loose) gCarried = std::move(*loose);
  if (gNoSuchItem.size() != S.noSuchItem.size()) gNoSuchItem = S.noSuchItem;
  if (printerOn && (S.ticks % 20 == 0 || !missing.empty())) gPrintMissing = missing;
  if (!note.empty()) gSelectNote = note + "：" + schematic::displayName(wanted, true);
  if (restocked) gRestocked = restocked;
  if (view) gView = std::move(*view);
  if (!preview) gView = {};
  gHand = hand;
  if (held) {
    gHeldItem = std::move(*held);
    gHeldAt = Clock::now();
  }
}

void tickDetour(void *self) {
  gServerThread.store(std::this_thread::get_id(), std::memory_order_relaxed);
  reinterpret_cast<TickFn>(original(gOriginal))(self);
  guarded("世界每一刻", [&] { serverTick(self); });
}

/** The one place in the game's code that starts with these words; 0 if none or several. */
template <std::size_t N> std::uintptr_t findCode(const GameModule &mod, const std::uint32_t (&code)[N]) {
  std::uintptr_t found = 0;
  for (const auto &seg : mod.segments()) {
    if (!seg.exec || seg.size < sizeof(code)) continue;
    const auto *w = reinterpret_cast<const std::uint32_t *>(seg.start);
    const std::size_t n = seg.size / 4 - N;
    for (std::size_t i = 0; i < n; i++)
      if (w[i] == code[0] && std::memcmp(w + i, code, sizeof(code)) == 0) {
        if (found) return 0;
        found = seg.start + i * 4;
      }
  }
  return found;
}

/** What the code behind BlockSource's virtual table (c.sourceVt) tells: where it keeps the world's height, its getChunk. */
void readSource(const GameModule &mod, const ServerSlots &slots, Code &c) {
  if (const auto fn = slotOf(c.sourceVt, slots.getChunkXZ); mod.isCode(fn) && mod.isCode(fn + 0x2c))
    c.chunks = word(fn + 0x20) == kStpW1W2Sp && word(fn + 0x28) == (kLdrX8X8 | std::uint32_t(slots.getChunkXZ + 1) << 10);
  for (auto [slotIndex, out] : {std::pair{slots.minHeight, &c.minHeightOff}, std::pair{slots.maxHeight, &c.maxHeightOff}}) {
    const auto fn = slotOf(c.sourceVt, slotIndex);
    if (!mod.isCode(fn) || word(fn + 4) != kRet) continue;
    if (auto off = ldrImm(word(fn), kLdrh, 2, 0, 0)) *out = *off;
  }
}

std::string hex(std::uintptr_t v) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "0x%" PRIxPTR, v);
  return buf;
}

} // namespace

bool install(std::string &status) {
  std::lock_guard lock(gMutex);
  if (gInstallDone) {
    status = gInstallStatus;
    return true;
  }
  auto mod = GameModule::find();
  if (!mod) {
    status = gInstallStatus;
    return false;
  }
  auto giveUp = [&](std::string why) {
    gInstallDone = true;
    status = gInstallStatus = "自动放置不可用：" + why + "（游戏版本不支持？）";
    return true;
  };
  gSlots = gameDataOrNearest().server;
  Code c;
  c.playerVt = mod->findVtable("ServerPlayer");
  c.botVt = mod->findVtable("SimulatedPlayer");
  c.sourceVt = mod->findVtable("BlockSource");
  c.invVt = mod->findVtable("PlayerInventory");
  c.stackVt = mod->findVtable("ItemStack");
  c.survivalVt = mod->findVtable("SurvivalMode");
  if (!c.playerVt || !c.sourceVt) {
    if (++gInstallTries < 3) {
      status = gInstallStatus = "自动放置：等待游戏加载";
      return false;
    }
    return giveUp(c.playerVt ? "找不到 BlockSource" : "找不到 ServerPlayer");
  }
  const auto base = mod->base();

  // BlockSource: removeBlock calls the setBlock slot (ldr x6, [xN, #slot * 8]) with flags 3. 1.21.130 checks an
  // assertion first, so look further.
  const auto setFn = slotOf(c.sourceVt, gSlots.setBlock), removeFn = slotOf(c.sourceVt, gSlots.removeBlock);
  c.place = mod->isCode(setFn) && mod->isCode(removeFn) && hasWord(*mod, setFn, 12, kMovX6X5) &&
            hasWord(*mod, removeFn, 64, kMovW3_3) &&
            hasMasked(*mod, removeFn, 64, 0xFFFFFC1Fu, kLdrX6 | std::uint32_t(gSlots.setBlock) << 10);
  c.extra = c.place && mod->isCode(slotOf(c.sourceVt, gSlots.setExtraBlock)) &&
            mod->isCode(slotOf(c.sourceVt, kSlotGetExtraBlock));
  readSource(*mod, gSlots, c);
  if (const auto fn = slotOf(c.sourceVt, kSlotGetDimension); mod->isCode(fn) && word(fn + 4) == kRet)
    if (auto off = ldrImm(word(fn), kLdr64, 8, 0, 0)) c.dimensionOff = *off;

  // ServerPlayer slot 226 sends the hand slot: its first calls are getSupplies() and getSelectedSlot().
  const auto selFn = slotOf(c.playerVt, gSlots.sendSelected);
  if (mod->isCode(selFn) && hasWord(*mod, selFn, 32, kMovW3_1)) {
    std::vector<std::uintptr_t> calls;
    for (std::size_t i = 0; i < 24 && calls.size() < 3; i++)
      if (auto t = blTarget(selFn + i * 4, word(selFn + i * 4)); t && mod->isCode(*t)) calls.push_back(*t);
    if (calls.size() >= 2) {
      auto supplies = ldrImm(word(calls[0]), kLdr64, 8, 0, 0);
      if (supplies && word(calls[0] + 4) == kRet) c.suppliesOff = *supplies;
      auto cont = ldrImm(word(calls[1]), kLdrb, 1, 8, 0), sel = ldrImm(word(calls[1] + 4), kLdr32, 4, 9, 0);
      if (cont && sel) {
        c.containerOff = *cont;
        c.selectedOff = *sel;
      }
      // sendInventory(bool) also starts from getSupplies().
      const auto invFn = slotOf(c.playerVt, gSlots.sendInventory);
      if (mod->isCode(invFn) && c.suppliesOff)
        for (std::size_t i = 0; i < 120 && !c.sendInventory; i++)
          if (auto t = blTarget(invFn + i * 4, word(invFn + i * 4)); t && *t == calls[0]) c.sendInventory = true;
    }
  } else if (mod->isCode(selFn)) {
    // 1.21.130: both getters inlined: ldr xS, [x0, #supplies]; then ldr wN, [xS, #selected] and
    // ldrb wM, [xS, #container]; the packet goes out through the player's vtable.
    for (std::size_t i = 0; i < 16 && !c.suppliesOff; i++) {
      const auto w = word(selFn + i * 4);
      if ((w & 0xFFC003E0u) != kLdr64 || (w & 31u) == 0) continue; // ldr xS, [x0, #imm]
      const unsigned rs = w & 31u;
      std::size_t sel = 0, cont = 0;
      for (std::size_t j = i + 1; j < i + 8; j++) {
        const auto v = word(selFn + j * 4);
        if (((v >> 5) & 31u) != rs) continue;
        if ((v & 0xFFC00000u) == kLdr32 && !sel) sel = ((v >> 10) & 0xFFFu) * 4;
        if ((v & 0xFFC00000u) == kLdrb && !cont) cont = (v >> 10) & 0xFFFu;
      }
      if (sel && cont) {
        c.suppliesOff = ((w >> 10) & 0xFFFu) * 8;
        c.selectedOff = sel;
        c.containerOff = cont;
      }
    }
    // sendInventory(bool): the whole inventory (container 0), then the armor (0x78), …
    const auto invFn = slotOf(c.playerVt, gSlots.sendInventory);
    c.sendInventory = c.suppliesOff && mod->isCode(invFn) && hasWord(*mod, invFn, 16, kMovW0Zero) &&
                      hasWord(*mod, invFn, 40, kMovW0_0x78);
  }
  c.select = c.suppliesOff && c.selectedOff && c.containerOff && c.invVt;

  // ItemStack: setNull takes std::optional<std::string>; operator bool reads mValid, then the item pointer.
  if (c.stackVt) {
    const auto nullFn = slotOf(c.stackVt, kSlotSetNull);
    const auto validFn = gSlots.isValid >= 0 ? slotOf(c.stackVt, std::size_t(gSlots.isValid)) : 0;
    if (mod->isCode(nullFn) && hasWord(*mod, nullFn, 12, kLdrbW8X1_18) && (validFn ? mod->isCode(validFn) : gSlots.validOff)) {
      auto valid = validFn ? ldrImm(word(validFn), kLdrb, 1, 8, 0) : std::optional<std::size_t>(gSlots.validOff);
      auto item = validFn ? ldrImm(word(validFn + 8), kLdr64, 8, 8, 0) : std::optional<std::size_t>(gSlots.itemOff);
      if (valid && item && *valid > 16 && *valid < 0x60) {
        c.stackValidOff = *valid;
        c.stackItemOff = *item;
        c.stackData = *valid == *item + kStackValid;
        c.stacks = true;
        const auto reinitFn = slotOf(c.stackVt, kSlotReinitName);
        c.reinit = mod->isCode(reinitFn) && hasWord(*mod, reinitFn, 10, kMovX5Zero);
      }
    }
  }

  c.death = mod->isCode(slotOf(c.playerVt, gSlots.lastDeathPos)) && mod->isCode(slotOf(c.playerVt, gSlots.lastDeathDim)) &&
            mod->isCode(slotOf(c.playerVt, gSlots.hasDiedBefore));

  // Item: getMaxDamage reads a short, canDestroySpecial is false and getDestroySpeed 1.0 for a plain item.
  if (const auto itemVt = mod->findVtable("Item")) {
    const auto maxFn = slotOf(itemVt, gSlots.maxDamage), specialFn = slotOf(itemVt, gSlots.canDestroySpecial),
               speedFn = slotOf(itemVt, gSlots.destroySpeed);
    c.items = mod->isCode(maxFn) && mod->isCode(specialFn) && mod->isCode(speedFn) &&
              (word(maxFn) & 0xFFC003FFu) == kLdrh && word(maxFn + 4) == kRet && word(specialFn) == 0x2A1F03E0u &&
              word(specialFn + 4) == kRet &&
              ((word(speedFn) == 0x52800028u && word(speedFn + 4) == 0x1E220100u) || // mov w8, #1; scvtf s0, w8
               (word(speedFn) == 0x1E2E1000u && word(speedFn + 4) == kRet));        // fmov s0, #1.0; ret
  }
  // Mob::getAllHandEquipment / getAllEquipment: allocate room for 2 / 14 pointers, then ask for the carried item.
  {
    const auto hand = slotOf(c.playerVt, gSlots.handEquipment), all = slotOf(c.playerVt, gSlots.allEquipment);
    // (1.21.130 asks its allocator object: the size goes in w1)
    c.equipment = mod->isCode(hand) && mod->isCode(all) &&
                  (hasWord(*mod, hand, 12, 0x52800200u) || hasWord(*mod, hand, 24, 0x52800201u)) &&
                  (hasWord(*mod, all, 16, 0x52800E00u) || hasWord(*mod, all, 24, 0x52800E01u)) &&
                  mod->isCode(slotOf(c.playerVt, gSlots.setArmor));
    if (void *lib = dlopen("libminecraftpe.so", RTLD_NOLOAD | RTLD_NOW))
      gGameDelete = reinterpret_cast<GameDeleteFn>(dlsym(lib, "_ZdlPv"));
    c.equipment = c.equipment && gGameDelete;
    { // the first two pairs of calls to one function in setArmor: the copy constructor, then the destructor
      const auto fn = slotOf(c.playerVt, gSlots.setArmor);
      struct Call {
        std::uintptr_t at, to;
      };
      std::vector<Call> calls;
      for (std::size_t i = 0; i < 200 && mod->isCode(fn + i * 4) && calls.size() < 24; i++)
        if (auto t = blTarget(fn + i * 4, word(fn + i * 4)); t && mod->isCode(*t))
          // Up to 1.26.33 it takes a shared pointer first: twice the helper that adds to a counter (bti c; adrp x16, …).
          if (word(*t) != 0xD503245Fu || (word(*t + 4) & 0x9F00001Fu) != 0x90000010u) calls.push_back({fn + i * 4, *t});
      std::vector<Call> pairs; // the second call of each
      for (std::size_t i = 0; i + 1 < calls.size() && pairs.size() < 2; i++)
        if (calls[i].to == calls[i + 1].to) pairs.push_back(calls[++i]);
      // The copy is of the stack setArmor was given (mov xN, x2 at its start; mov x1, xN before the call); the destructor
      // begins with ItemStackBase's last member (ldr x0, [x0, #0x78]).
      if (pairs.size() == 2 && pairs[0].to != pairs[1].to) {
        const auto given = word(pairs[0].at - 4);
        if ((given & 0xFFE0FFFFu) == 0xAA0003E1u && hasWord(*mod, fn, 20, 0xAA0203E0u | (given >> 16 & 31)) &&
            hasWord(*mod, pairs[1].to, 12, 0xF9403C00u)) {
          c.stackCopy = pairs[0].to;
          c.stackDtor = pairs[1].to;
        }
      }
    }
    // sendArmorDamage(std::bitset<5>), then this one: both start with tst x1, #0x1f, the slot after them does not
    const auto takesSlots = [&](std::size_t i) {
      const auto fn = slotOf(c.playerVt, i);
      return mod->isCode(fn) && hasWord(*mod, fn, 12, 0xF240103Fu);
    };
    c.sendArmor = takesSlots(gSlots.sendArmor - 1) && takesSlots(gSlots.sendArmor) && !takesSlots(gSlots.sendArmor + 1);
  }
  if (const auto contVt = mod->findVtable("Container"); contVt && mod->isCode(slotOf(contVt, kSlotContainerInit)))
    c.containerInit = slotOf(contVt, kSlotContainerInit);
  // SurvivalMode::startDestroyBlock: a trial-mode check, then a tail call to GameMode::startDestroyBlock, which
  // starts with the player (ldr x0, [x0, #8]).
  std::string hookNote = c.survivalVt ? "找不到跳转" : "找不到 SurvivalMode";
  if (c.survivalVt) {
    const auto fn = slotOf(c.survivalVt, kSlotStartDestroy);
    for (std::size_t i = 0; i < 16 && mod->isCode(fn); i++) {
      const auto w = word(fn + i * 4);
      if ((w & 0xFC000000u) != 0x14000000u) continue;
      const auto target = fn + i * 4 + std::uintptr_t(std::int64_t(std::int32_t(w << 6) >> 6) * 4);
      hookNote = "目标不符 +" + hex(target - mod->base());
      if (mod->isCode(target) && hasMasked(*mod, target, 24, 0xFFFFFFE0u, 0xF9400400u)) { // ldr xN, [x0, #8]
        hookNote = "找到 +" + hex(target - mod->base());
        c.startDestroy = target;
        // ldr x8, [x20, #0xa0] / str x8, [x20, #0x90]: mNoDestroyUntil = now + delay, after an instant break.
        c.cooldown = hasWord(*mod, target, 400, 0xF9405288u) && hasWord(*mod, target, 400, 0xF9004A88u);
      }
      break;
    }
    // continueDestroyBlock checks the wait (ldr x8, [x19, #0x90]) and sets it after a break (str x8, [x19, #0x90]).
    const auto cont = slotOf(c.survivalVt, kSlotContinueDestroy);
    if (c.cooldown && mod->isCode(cont) && hasWord(*mod, cont, 400, 0xF9404A68u) && hasWord(*mod, cont, 400, 0xF9004A68u))
      c.continueDestroy = cont;
  }
  if (!c.startDestroy) { // the vtable did not lead there: by its code
    if (const auto target = findCode(*mod, kStartDestroyCode)) {
      c.startDestroy = target;
      c.cooldown = hasWord(*mod, target, 400, 0xF9405288u) && hasWord(*mod, target, 400, 0xF9004A88u);
      hookNote += "，按代码找到 +" + hex(target - mod->base());
    } else {
      hookNote += "，按代码也没找到";
    }
  }
  if (!c.continueDestroy && c.cooldown)
    if (const auto cont = findCode(*mod, kContinueDestroyCode);
        cont && hasWord(*mod, cont, 400, 0xF9404A68u) && hasWord(*mod, cont, 400, 0xF9004A68u))
      c.continueDestroy = cont;

  if (c.survivalVt) { // SurvivalMode::useItemOn: the tail call to GameMode::useItemOn
    const auto fn = slotOf(c.survivalVt, kSlotUseItemOn);
    for (std::size_t i = 0; i < 16 && mod->isCode(fn); i++) {
      const auto w = word(fn + i * 4);
      if ((w & 0xFC000000u) != 0x14000000u) continue;
      const auto target = fn + i * 4 + std::uintptr_t(std::int64_t(std::int32_t(w << 6) >> 6) * 4);
      // The tail call keeps the last argument (first event) as a bool: and w7 = with the hand, and w6 = without.
      const auto prev = i ? word(fn + (i - 1) * 4) : 0u;
      const bool frame = mod->isCode(target) && (word(target) & 0xFFC07FFFu) == 0xA9807BFDu; // stp x29, x30, [sp, #-n]!
      if (mod->isCode(target) && hasWord(*mod, target, 16, kStrW7Sp28) && hasWord(*mod, target, 16, kStrX6Sp18) &&
          hasWord(*mod, target, 16, kStrW5Sp14)) {
        c.useItemOn = target;
        c.useItemOnHand = true;
      } else if (mod->isCode(target) &&
                 ((hasWord(*mod, target, 16, kStrW6Sp34) && hasWord(*mod, target, 16, kStrX5Sp10)) ||
                  (frame && prev == kAndW6W6One))) {
        c.useItemOn = target; // 1.21.130 to 1.26.33: no hand argument (expected block in x5, first event in w6)
        c.useItemOnHand = false;
      } else if (frame && prev == kAndW7W7One) {
        c.useItemOn = target;
        c.useItemOnHand = true;
      }
      break;
    }
  }

  // Block entities (paste / print the structure's chest contents…): every function checked by its code.
  for (const auto &seg : mod->segments())
    if (seg.exec) {
      if (!c.codeLo || seg.start < c.codeLo) c.codeLo = seg.start;
      c.codeHi = std::max(c.codeHi, seg.start + seg.size);
    }
  {
    c.tagVt = mod->findVtable("CompoundTag");
    c.inputVt = mod->findVtable("StringByteInput");
    c.helperVt = mod->findVtable("DefaultDataLoadHelper");
    const auto actorVt = mod->findVtable("BlockActor");
    auto code = [&](std::uintptr_t vt, std::size_t slot) { return vt && mod->isCode(slotOf(vt, slot)) ? slotOf(vt, slot) : 0; };
    const auto tagLoad = code(c.tagVt, kSlotTagLoad), tagId = code(c.tagVt, kSlotTagId), tagDtor = code(c.tagVt, 0);
    const auto left = code(c.inputVt, kSlotInputLeft), helperDtor = code(c.helperVt, 0);
    const auto actorLoad = code(actorVt, kSlotActorLoad);
    const auto *game = gameData();
    const BlockDataAt known = game ? game->blockData : BlockDataAt{};
    const auto base = mod->base();
    auto is = [&](std::uintptr_t fn, std::uintptr_t BlockDataAt::*va) { return known.*va && fn - base == known.*va; };
    bool ok = tagLoad && tagId && tagDtor && left && helperDtor && actorLoad &&
              (word(tagLoad) == kMovW2Zero || is(tagLoad, &BlockDataAt::tagLoad)) && word(tagId) == kMovW0_10 &&
              word(tagId + 4) == kRet && word(helperDtor) == kRet &&
              ((hasWord(*mod, actorLoad, 8, kMovX20X2) && hasWord(*mod, actorLoad, 8, kMovX19X1)) ||
               is(actorLoad, &BlockDataAt::actorLoad));
    for (std::size_t i = 0; ok && i < 4; i++) ok = word(left + i * 4) == kInputLeft[i];
    c.blockData = ok;
    // saving: the tag's write, the output it writes to, the block actor's save
    const auto outVt = mod->findVtable("StringByteOutput");
    const auto tagWrite = code(c.tagVt, kSlotTagWrite), bytes = code(outVt, kSlotOutBytes),
               str = code(outVt, kSlotOutString), shortFn = code(outVt, kSlotOutShort),
               actorSave = code(actorVt, kSlotActorSave);
    bool save = ok && tagWrite && bytes && str && shortFn && actorSave &&
                ((word(tagWrite) == kMovW2Zero && (word(tagWrite + 4) & 0xFC000000u) == 0x14000000u) ||
                 is(tagWrite, &BlockDataAt::tagWrite)) &&
                word(bytes) == kLdrX0X0_8 && hasWord(*mod, str, 12, kLdrX8X8_38) &&
                hasWord(*mod, shortFn, 10, kMovW2_2) && hasWord(*mod, shortFn, 12, kLdrX8X8_50) &&
                (hasWord(*mod, actorSave, 8, kMovX19X2) || is(actorSave, &BlockDataAt::actorSave));
    for (std::size_t i = 0; save && i < kOutSlots; i++) save = code(outVt, i) != 0;
    if (save) {
      gOutVtable[0] = rd(outVt - 16); // offset to top, type info
      gOutVtable[1] = rd(outVt - 8);
      for (std::size_t i = 0; i < kOutSlots; i++) gOutVtable[2 + i] = slotOf(outVt, i);
      gOutVtable[2 + kSlotOutBytes] = reinterpret_cast<std::uintptr_t>(&outputWriteBytes);
    }
    c.save = save;
  }
  if (const auto contVt = mod->findVtable("Container")) {
    const auto fn = slotOf(contVt, kSlotRemoveItem);
    if (mod->isCode(fn) && hasWord(*mod, fn, 24, kLdrX8X8_40) && hasWord(*mod, fn, 160, kLdrX8X8_68)) c.removeItem = fn;
  }

  const auto tickFn = slotOf(c.playerVt, kSlotNormalTick);
  if (!mod->isCode(tickFn)) return giveUp("normalTick 地址无效");
  c.moduleLo = UINTPTR_MAX;
  for (const auto &s : mod->segments()) {
    c.moduleLo = std::min(c.moduleLo, s.start);
    c.moduleHi = std::max(c.moduleHi, s.start + s.size);
  }
  gCode = c;
  tellSource(c, gSlots);
  if (pl::memory::hook(reinterpret_cast<void *>(tickFn), reinterpret_cast<void *>(&tickDetour), &gOriginal) != 0)
    return giveUp("挂钩失败");
  if (c.startDestroy &&
      pl::memory::hook(reinterpret_cast<void *>(c.startDestroy), reinterpret_cast<void *>(&startDestroyDetour),
                       &gStartDestroyOriginal) != 0)
    gCode.startDestroy = 0, gCode.cooldown = false, hookNote += " 挂钩失败";
  else if (c.startDestroy)
    hookNote += c.cooldown ? " 已挂钩" : " 已挂钩（冷却字段没对上）";
  if (!(c.continueDestroy && gCode.cooldown &&
        pl::memory::hook(reinterpret_cast<void *>(c.continueDestroy), reinterpret_cast<void *>(&continueDestroyDetour),
                         &gContinueOriginal) == 0))
    gCode.continueDestroy = 0;
  if (c.continueDestroy) hookNote += gCode.continueDestroy ? "，继续挖已挂钩" : "，继续挖没挂上";
  gHookNote = hookNote;
  gInstallDone = true;
  char buf[640];
  std::snprintf(buf, sizeof(buf),
                "server: extra=%d sendArmor=%d save=%d removeItem=%d blockData=%d chunks=%d useItemOn=%d equipment=%d copy=%d cooldown=%d items=%d container=%d startDestroy=%d tick=+%s death=%d place=%d select=%d sendInventory=%d stacks=%d reinit=%d survivalVt=%d supplies=0x%zx selected=0x%zx "
                "container=0x%zx stackItem=0x%zx stackValid=0x%zx stackData=%d height=0x%zx/0x%zx dimension=0x%zx\n",
                c.extra, c.sendArmor, c.save, c.removeItem != 0, c.blockData, c.chunks, c.useItemOn != 0, c.equipment, c.stackCopy != 0, gCode.cooldown, c.items, c.containerInit != 0, gCode.startDestroy != 0, hex(tickFn - base).c_str(), c.death, c.place, c.select, c.sendInventory, c.stacks, c.reinit, c.survivalVt != 0, c.suppliesOff,
                c.selectedOff, c.containerOff, c.stackItemOff, c.stackValidOff, c.stackData, c.minHeightOff, c.maxHeightOff, c.dimensionOff);
  gInstallReport = buf;
  gInstallStatus = "自动放置：已挂钩";
  status = gInstallStatus + (c.place ? "" : "（放方块的函数不一致，粘贴/打印不可用）");
  return true;
}

void learnSource(std::uintptr_t source) {
  if (!source || gSourceVt.load(std::memory_order_acquire)) return;
  const auto mod = GameModule::find();
  if (!mod) return;
  const auto &slots = gameDataOrNearest().server;
  Code c;
  c.sourceVt = rd(source);
  readSource(*mod, slots, c);
  tellSource(c, slots);
}

std::optional<std::pair<int, int>> heightOf(std::uintptr_t source) {
  const auto vt = gSourceVt.load(std::memory_order_acquire);
  const auto offs = gHeightOffs.load(std::memory_order_relaxed);
  if (!source || !vt || !offs || rd(source) != vt) return std::nullopt;
  std::int16_t lo = 0, hi = 0;
  std::memcpy(&lo, reinterpret_cast<const void *>(source + (offs & 0xFFFF)), sizeof(lo));
  std::memcpy(&hi, reinterpret_cast<const void *>(source + (offs >> 16)), sizeof(hi));
  if (lo > 0 || lo < -2048 || hi < 64 || hi > 2048 || (lo & 15) || (hi & 15)) return std::nullopt; // worlds are whole subchunks high
  return std::pair<int, int>{lo, hi};
}

bool chunkLoaded(std::uintptr_t source, int x, int z) {
  const auto vt = gSourceVt.load(std::memory_order_acquire);
  const auto slot = gChunkSlot.load(std::memory_order_relaxed);
  if (!source || !vt || !slot || rd(source) != vt) return true;
  const auto *of = reinterpret_cast<const void *>(source);
  return virtualFn<GetChunkFn>(of, slot)(of, x, z) != nullptr;
}

Blocks palette() {
  std::lock_guard lock(gMutex);
  return gPalette;
}

void workerUpdate() {
  std::shared_ptr<const std::vector<std::uintptr_t>> blocks;
  {
    std::lock_guard lock(gMutex);
    if (Clock::now() - gLastTick > std::chrono::seconds(3)) // left: what was carried there is not at hand on a server
      for (const std::string_view id : {"minecraft:bed", "minecraft:banner"}) schematic::setAtHand(id, 0);
    if (!gPaletteBlocks || gPaletteBlocks == gBuiltFrom) return;
    blocks = gPaletteBlocks;
  }
  ReadableMap map;
  map.load();
  map.careful(true); // the world may be left while this reads its blocks
  BlockTagReader tags;
  auto index = std::make_shared<schematic::PaletteIndex>();
  BlockInfo info;
  for (auto block : *blocks)
    if (tags.read(map, block, info)) index->add(std::move(info.name), std::move(info.states), block);
  if (tags.tagOffset() != SIZE_MAX) gBlockTagOff = tags.tagOffset();
  if (index->size()) schematic::learnBlockItems(index->allNames());
  auto rep = index->replaceable();
  auto replaceable = std::make_shared<std::unordered_set<std::uintptr_t>>(rep.begin(), rep.end());
  auto railList = index->handlesWhere(&schematic::isRail);
  auto rails = std::make_shared<std::unordered_set<std::uintptr_t>>(railList.begin(), railList.end());
  const auto fitList = index->handlesWithState(&schematic::isFittedState);
  auto fitted = std::make_shared<std::unordered_set<std::uintptr_t>>(fitList.begin(), fitList.end());
  std::lock_guard lock(gMutex);
  if (gPaletteBlocks != blocks) return; // that world was left meanwhile
  gBuiltFrom = std::move(blocks);
  gPaletteFailed = !index->size();
  gPalette = index->size() ? std::move(index) : nullptr;
  gReplaceable = std::move(replaceable);
  gRails = std::move(rails);
  gFitted = std::move(fitted);
}

void setWorld(const std::string &world, Clock::time_point read) {
  std::lock_guard lock(gMutex);
  if (world != gWorld) {
    gWorld = world;
    gWorldGen++;
  }
  gWorldRead = read;
}

bool startPaste(const Blocks &from, std::vector<PlaceOp> ops, std::vector<BlockData> data) {
  auto list = std::make_shared<const std::vector<PlaceOp>>(std::move(ops));
  auto entities = std::make_shared<const std::vector<BlockData>>(std::move(data));
  std::lock_guard lock(gMutex);
  if (!from || from != gPalette) return false;
  gPasteOps = std::move(list);
  gPasteData = std::move(entities);
  gPasteUndo = false;
  gPasteGen++;
  gPasteStop = false;
  return true;
}

void stopPaste() {
  std::lock_guard lock(gMutex);
  gPasteStop = true;
}

void undoPaste() {
  std::lock_guard lock(gMutex);
  gPasteOps = nullptr;
  gPasteData = nullptr;
  gPasteUndo = true;
  gPasteGen++;
  gPasteStop = false;
}

UndoInfo undoInfo() {
  std::lock_guard lock(gMutex);
  return gUndoInfo;
}

bool undoing() {
  std::lock_guard lock(gMutex);
  return gPasteStatus.active && gPasteStatus.undo;
}

TickStats tickStats() {
  std::lock_guard lock(gMutex);
  auto t = gTickStats;
  t.valid = t.valid && Clock::now() - gLastTick < std::chrono::seconds(2);
  return t;
}

void setPrinter(bool on, int blocksPerSecond) {
  std::lock_guard lock(gMutex);
  gPrinterOn = on;
  gPrinterRate = std::clamp(blocksPerSecond, 1, 60);
  if (!on) gPrintMissing.clear();
}

void setPrinterPlan(const Blocks &from, std::vector<PrintOp> ops, int dimension) {
  auto p = std::make_shared<const std::vector<PrintOp>>(std::move(ops));
  std::lock_guard lock(gMutex);
  if (!from || from != gPalette) p = nullptr; // worked out for the last world, whose blocks are gone
  gPrintPlan = std::move(p);
  gPrintDimension = dimension;
}

void clearPrinterPlan() {
  std::lock_guard lock(gMutex);
  gPrintPlan = nullptr;
}

void setPrinterEntities(std::string key, std::vector<EntityPrintOp> ops) {
  auto p = std::make_shared<const std::vector<EntityPrintOp>>(std::move(ops));
  std::lock_guard lock(gMutex);
  gEntityOps = std::move(p);
  gEntityKey = std::move(key);
}

std::vector<std::size_t> takePrintedEntities() {
  std::lock_guard lock(gMutex);
  return std::exchange(gPrintedEntities, {});
}

void setActive(bool active) { gActive = active; }

void fixPlaced(const PlaceOp &op, BlockData data, bool turn) {
  std::lock_guard lock(gMutex);
  if (gFixQueue.size() < 64) gFixQueue.push_back({op, std::move(data), turn});
}

bool canLoadBlockData() {
  std::lock_guard lock(gMutex);
  return gCode.blockData;
}

BlockData blockDataAt(const schematic::McStructure &st, const schematic::Placement &p, int x, int y, int z, bool alone) {
  const auto local = schematic::toLocal(x - p.origin.x, y - p.origin.y, z - p.origin.z, st.size, p.transform);
  if (!local) return {};
  const auto cell = st.index(local->x, local->y, local->z);
  const auto it = st.blockExtras.find(cell);
  if (it == st.blockExtras.end()) return {};
  const auto &extra = it->second;
  if (alone)
    if (const auto i = st.at(local->x, local->y, local->z);
        i >= 0 && std::size_t(i) < st.palette.size() && st.palette[std::size_t(i)].name.ends_with("piston"))
      return {};
  BlockData d;
  d.nbt = extra.nbt;
  const auto &t = p.transform;
  if (extra.facing >= 0) d.facing = std::int8_t(schematic::turnedFace(extra.facing, t));
  if (extra.yaw) d.yaw = std::remainder(schematic::placedYaw(*extra.yaw, t.mirrorX, t.mirrorZ, t.rot), 360.0f);
  if (extra.pairDx || extra.pairDz) { // the other half, turned with the placement
    d.lead = extra.pairLead;
    const auto a = schematic::toPlaced(local->x, local->y, local->z, st.size, p.transform);
    const auto b = schematic::toPlaced(local->x + extra.pairDx, local->y, local->z + extra.pairDz, st.size,
                                       p.transform);
    d.paired = true;
    d.pairX = x + (b.x - a.x);
    d.pairZ = z + (b.z - a.z);
  }
  return d;
}

std::uint64_t fixesDone() { return gFixesDone.load(std::memory_order_relaxed); }

void setAutoSelect(bool on) {
  std::lock_guard lock(gMutex);
  gAutoSelect = on;
}

void setRestock(bool on) {
  std::lock_guard lock(gMutex);
  gRestock = on;
}

std::optional<Restocked> takeRestocked() {
  std::lock_guard lock(gMutex);
  return std::exchange(gRestocked, std::nullopt);
}

void setWantedItem(const std::string &item) {
  std::lock_guard lock(gMutex);
  if (gWanted != item) gWanted = item;
}

std::optional<HotbarLayout> hotbarLayout() {
  std::lock_guard lock(gMutex);
  return gLayout;
}

bool learnHotbarLayout(void *clientPlayer) {
  {
    std::lock_guard lock(gMutex);
    if (gLayout) return true;
  }
  if (!clientPlayer || !gCode.stacks || !gCode.suppliesOff || !gCode.invVt || !gCode.stackVt) return false;
  static Clock::time_point lastTry{}; // 只在客户端线程
  const auto now = Clock::now();
  if (lastTry != Clock::time_point{} && now - lastTry < std::chrono::seconds(5)) return false;
  lastTry = now;
  ReadableMap map; // 自己的：S.map 是服务器线程的
  map.load();
  const auto vt = [&](std::uintptr_t o) -> std::uintptr_t {
    auto v = map.read<std::uintptr_t>(o);
    return v ? *v : 0;
  };
  const auto inv = map.read<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(clientPlayer) + gCode.suppliesOff);
  if (!inv || !heapPtr(*inv) || vt(*inv) != gCode.invVt) return false;
  for (std::size_t o = 8; o < 0x300; o += 8) {
    auto q = map.read<std::uintptr_t>(*inv + o);
    if (!q || !heapPtr(*q) || typeNameOf(map, *q) != "9Inventory") continue;
    for (std::size_t v = 8; v < 0x400; v += 8) {
      auto b = map.read<std::uintptr_t>(*q + v), e = map.read<std::uintptr_t>(*q + v + 8);
      if (!b || !e || !heapPtr(*b) || *e <= *b || vt(*b) != gCode.stackVt) continue;
      std::size_t stride = 0;
      for (std::size_t k = 8; k < 0x400; k += 8)
        if (vt(*b + k) == gCode.stackVt) {
          stride = k;
          break;
        }
      if (!stride || (*e - *b) % stride || (*e - *b) / stride < kInventorySlots || (*e - *b) / stride > 64) continue;
      std::lock_guard lock(gMutex);
      if (!gLayout)
        gLayout = HotbarLayout{gCode.suppliesOff, gCode.selectedOff, gCode.containerOff, o, v, stride, gCode.invVt,
                               gCode.stackVt};
      return true;
    }
  }
  return false;
}

bool setServerSelected(int slot) {
  const auto layout = hotbarLayout();
  void *player = gServerPlayer.load();
  if (!layout || !player || slot < 0 || slot >= kHotbarSlots || !inLocalWorld()) return false;
  const auto inv = rd(reinterpret_cast<std::uintptr_t>(player) + layout->supplies);
  if (!heapPtr(inv) || rd(inv) != layout->invVt) return false;
  if (*reinterpret_cast<const std::uint8_t *>(inv + layout->container) != 0) return false; // not the inventory
  storeSelected(inv + layout->selected, slot);
  hotbarSlotUsed(slot);
  return true;
}

void setHotbarStock(std::vector<std::string> items, std::shared_ptr<const std::unordered_set<std::string>> building) {
  std::lock_guard lock(gMutex);
  gStock = std::move(items);
  gStockBuilding = std::move(building);
}

std::uint64_t hotbarStocked() { return gStocked.load(std::memory_order_relaxed); }

bool hotbarSlotAgrees(int slot, const std::string &item) {
  if (slot < 0 || slot >= kHotbarSlots) return false;
  std::lock_guard lock(gMutex);
  if (gHotbarNames[std::size_t(slot)] == item) return true;
  // Another item, as just put there or read. Not read while the server went on ticking: nothing to compare with.
  // A server that is behind still counts.
  const auto seen = std::max(gHotbarNamesAt, gSlotChanged[std::size_t(slot)]);
  return gLastTick - seen > std::chrono::milliseconds(500);
}

void hotbarSlotUsed(int slot) {
  if (slot < 0 || slot >= kHotbarSlots) return;
  gSlotClicked[std::size_t(slot)].store(std::max<std::uint64_t>(gTicksNow.load(std::memory_order_relaxed), 1),
                                        std::memory_order_relaxed);
}

void requestSelect(const std::string &item) {
  std::lock_guard lock(gMutex);
  gWanted = item;
  gReselect = true;
}

bool isOwnPlayer(const void *player) { return player && player == gServerPlayer.load(); }

bool inOwnDimension(const void *source) {
  const auto own = gOwnSource.load(std::memory_order_relaxed);
  if (!own || !source) return false;
  // Ticking areas and commands have a BlockSource of their own for the same dimension.
  const auto s = reinterpret_cast<std::uintptr_t>(source);
  return s == own || (gCode.dimensionOff && rd(s + gCode.dimensionOff) == gOwnDimension.load(std::memory_order_relaxed));
}

bool inLocalWorld() {
  std::lock_guard lock(gMutex);
  return gLastTick != Clock::time_point{} && Clock::now() - gLastTick < std::chrono::seconds(2);
}

std::shared_ptr<const InventoryCounts> inventoryCounts() {
  std::lock_guard lock(gMutex);
  return Clock::now() - gLastTick < std::chrono::seconds(3) ? gInventory : nullptr;
}

std::optional<bool> carries(const std::string &item) {
  std::lock_guard lock(gMutex);
  if (!gCarriedRead || Clock::now() - gLastTick > std::chrono::seconds(2)) return std::nullopt;
  return gCreative ? !gNoSuchItem.count(item) : gCarried.count(item) > 0;
}

bool creativeMode() {
  std::lock_guard lock(gMutex);
  return gCreative && Clock::now() - gLastTick < std::chrono::seconds(3); // not on a server joined after a creative world
}

PlayerInfo playerInfo() {
  std::lock_guard lock(gMutex);
  auto info = gPlayerInfo;
  if (Clock::now() - gLastTick > std::chrono::seconds(3)) info.valid = false;
  return info;
}

std::vector<std::string> statusLines() {
  std::lock_guard lock(gMutex);
  std::vector<std::string> out;
  const bool live = gLastTick != Clock::time_point{} && Clock::now() - gLastTick < std::chrono::seconds(2);
  if (!gInstallDone || !gCode.playerVt) {
    out.push_back(gInstallStatus);
    return out;
  }
  if (!live) {
    out.emplace_back("自动放置：只能在单人世界或本机开的世界里用");
    return out;
  }
  if (!gProblem.empty()) {
    out.push_back("自动放置：" + gProblem);
    return out;
  }
  if (!gActive) {
    out.emplace_back("自动放置：未开启");
    return out;
  }
  if (!gPalette) {
    out.emplace_back(gPaletteFailed ? "自动放置：读不出游戏的方块表" : "自动放置：正在读取方块表…");
    return out;
  }
  const auto &p = gPasteStatus;
  if (p.active || p.finished) {
    char buf[320];
    std::snprintf(buf, sizeof(buf), "%s：%s 已放%s %zu，本来就对 %zu%s", p.undo ? "撤销粘贴" : "粘贴",
                  p.active ? "进行中" : "完成", p.undo ? "回" : "", p.placed, p.same,
                  p.away      ? "，你在别的维度：回去就接着放"
                  : p.waiting ? ("，还有 " + std::to_string(p.left) + "（" + std::to_string(p.waiting) + " 个等区块加载：走近一点）").c_str()
                  : p.left    ? ("，还有 " + std::to_string(p.left)).c_str()
                              : "");
    out.emplace_back(buf);
    if (p.filled) out.push_back("  箱子等的内容装好 " + std::to_string(p.filled));
    if (p.covered) out.push_back("  盖掉 " + std::to_string(p.covered) + " 个装着东西的箱子等：退出世界前「撤销上次粘贴」能放回来");
    if (p.kept) out.push_back("  留下 " + std::to_string(p.kept) + " 个装着东西的潜影盒：拿掉的话里面的东西就没了");
    if (p.outside) out.push_back("  超出世界高度跳过 " + std::to_string(p.outside));
    if (p.refused) out.push_back("  游戏不让放、跳过 " + std::to_string(p.refused));
  }
  if (gPrinterOn) {
    std::string line = "打印机：已放 " + std::to_string(gPrinted) + (gCreative ? "（创造模式，不消耗材料）" : "");
    if (gPrintPlan) {
      std::size_t liquids = 0, waits = 0;
      for (const auto &op : *gPrintPlan) liquids += op.place.extra || endsWith(op.item, "_bucket"), waits += op.waits;
      line += "  手边要放 " + std::to_string(gPrintPlan->size());
      if (liquids) line += "（水 " + std::to_string(liquids) + "）";
      if (waits) line += "，" + std::to_string(waits) + " 个还没有东西可靠";
    }
    if (!gPrintMissing.empty()) line += "  缺材料：" + gPrintMissing;
    out.push_back(line);
    if (gWaterSet || gWaterRefused)
      out.push_back("  往方块里灌水：成功 " + std::to_string(gWaterSet.load()) + "，没灌上 " +
                    std::to_string(gWaterRefused.load()) + (gCode.extra ? "" : "（游戏函数不一致，不能灌水）"));
  }
  if (gAutoSelect && !gSelectNote.empty()) out.push_back("自动切换：" + gSelectNote);
  if (out.empty()) out.push_back("自动放置：就绪（方块表 " + std::to_string(gPalette->size()) + " 种）");
  return out;
}

void setTools(bool autoSwitch, bool guard, int guardLeft) {
  std::lock_guard lock(gMutex);
  gToolSwitch = autoSwitch;
  gToolGuard = guard;
  gToolGuardLeft = guardLeft;
}

void setNoBreakCooldown(bool on) { gNoCooldown = on; }

void setAutoElytra(bool on, int durability) {
  std::lock_guard lock(gMutex);
  gAutoElytra = on;
  gElytraLeft = durability;
}

std::string elytraStatus() {
  std::lock_guard lock(gMutex);
  if (!gInstallDone || !gCode.playerVt) return "鞘翅：" + gInstallStatus;
  if (!gCode.equipment || !gCode.items)
    return std::string("鞘翅：读装备的函数和预期不一致，不可用") + (gGameDelete ? "" : "（找不到游戏的 delete）");
  if (gLastTick == Clock::time_point{} || Clock::now() - gLastTick > std::chrono::seconds(2))
    return "鞘翅：只能在单人世界或本机开的世界里用";
  return "鞘翅（≤" + std::to_string(gElytraLeft) + " 换，查 " + std::to_string(gElytraChecks) + " 次）：" +
         (gElytraSeen.empty() ? std::string("还没查") : gElytraSeen);
}

std::vector<std::string> problems(bool tools, bool cooldown, bool elytra) {
  std::vector<std::string> out;
  if (!tools && !cooldown && !elytra) return out;
  std::lock_guard lock(gMutex);
  if (!gInstallDone) return out; // not known yet
  if (!gCode.playerVt) {
    out.push_back(gInstallStatus);
    return out;
  }
  if (tools && gToolSwitch && !gCode.continueDestroy) out.push_back("自动切换工具不能用：没找到挖方块的函数（" + gHookNote + "）");
  if (tools && !gCode.items) out.emplace_back("工具：物品函数和预期不一致，不能用");
  if (cooldown && !gCode.startDestroy && !gCode.continueDestroy) out.push_back("去掉挖掘冷却不能用：没找到挖方块的函数（" + gHookNote + "）");
  if (elytra && (!gCode.equipment || !gCode.items)) out.emplace_back("鞘翅自动切换不能用：读装备的函数和预期不一致");
  return out;
}

std::string cooldownStatus() {
  std::lock_guard lock(gMutex);
  if (!gInstallDone || !gCode.playerVt) return "挖掘冷却：" + gInstallStatus;
  std::string out = "挖掘冷却：" + std::string(gCode.cooldown || gDelaySeen ? "已去掉" : "还没找到冷却数值") +
                    "（原来 " + std::to_string(gDefaultDelay.load()) + " 毫秒，跳过等待 " +
                    std::to_string(gWaitsSkipped.load()) + " 次）";
  if (gWaitsSkipped.load() == 0) // nothing skipped yet: say what was found, for a report
    out += "  挖：开始 " + std::to_string(gDestroyCalls.load()) + " 继续 " + std::to_string(gContinueClient.load()) + "/" +
           std::to_string(gContinueServer.load()) + " 改 " + std::to_string(gServerModeSeen.load()) + "  函数：" + gHookNote;
  return out;
}

void setContainerPreview(bool on) {
  std::lock_guard lock(gMutex);
  gPreview = on;
}

void setErrorScan(std::shared_ptr<const ErrorScan> scan) {
  std::lock_guard lock(gMutex);
  gErrorScan = std::move(scan);
}

std::shared_ptr<const ErrorReport> errorReport() {
  std::lock_guard lock(gMutex);
  return scanning() ? gErrorReport : nullptr;
}

void watchErrors(const ErrorScan *scan, std::vector<ErrorCell> cells) {
  std::lock_guard lock(gMutex);
  gErrorWatchFor = scan;
  gErrorWatch = std::move(cells);
  if (gErrorLive && gErrorLive->scan != scan) gErrorLive.reset();
}

std::shared_ptr<const ErrorLive> errorLive() {
  std::lock_guard lock(gMutex);
  return scanning() ? gErrorLive : nullptr;
}

void askData(std::shared_ptr<const DataAsk> ask) {
  std::lock_guard lock(gMutex);
  if (gDataAsk == ask) return;
  gDataAsk = std::move(ask);
  gDataSeen = nullptr;
  gDataSeenFor = nullptr;
}

std::shared_ptr<const schematic::DataDiff> dataSeen(const DataAsk *ask) {
  std::lock_guard lock(gMutex);
  return ask && gDataSeenFor == ask && Clock::now() - gLastTick < std::chrono::seconds(2) ? gDataSeen : nullptr;
}

std::string blockName(std::uintptr_t block) {
  std::shared_ptr<const schematic::PaletteIndex> pal;
  {
    std::lock_guard lock(gMutex);
    if (const auto it = gSeenNames.find(block); it != gSeenNames.end()) return it->second;
    pal = gPalette;
  }
  return pal ? pal->nameOf(block) : std::string();
}

void requestLook(int id, double reach) {
  std::lock_guard lock(gMutex);
  gLookRequest = LookRequest{id, reach};
  gLookResult.reset();
}

std::optional<LookResult> takeLook() {
  std::lock_guard lock(gMutex);
  return std::exchange(gLookResult, std::nullopt);
}

void stopSave() {
  std::lock_guard lock(gMutex);
  gSaveCancel = true;
  gSaveGen++;
  gSaved.clear();
}

std::uint64_t startSave(const SaveBox &box, bool client) {
  std::lock_guard lock(gMutex);
  gSaveClient = client;
  gSaveBox = box;
  gSaveCancel = false;
  gSaveGen++;
  gSaveStatus = {};
  gSaveStatus.gen = gSaveGen;
  gSaveStatus.active = true;
  gSaved.clear();
  return gSaveGen;
}

SaveStatus saveStatus() {
  std::lock_guard lock(gMutex);
  return gSaveStatus;
}

std::optional<SavedPiece> takeSaved() {
  std::lock_guard lock(gMutex);
  if (gSaved.empty()) return std::nullopt;
  auto piece = std::move(gSaved.front());
  gSaved.pop_front();
  return piece;
}

bool canSave() {
  std::lock_guard lock(gMutex);
  return gInstallDone && gCode.save && gCode.chunks;
}

void seenFrame(const SeenWorld &w) {
  auto &t = gSeen;
  const auto now = Clock::now();
  if (!w.source) return;
  std::shared_ptr<const ErrorScan> scan;
  bool save, look;
  {
    std::lock_guard lock(gMutex);
    if (!gInstallDone || !gCode.chunks || rd(w.source) != gCode.sourceVt) return;
    if (now - gLastTick < std::chrono::seconds(2)) return; // a world of our own: its thread does it
    gSeenAt = now;
    if (gErrorScan && gErrorScan->client) scan = gErrorScan;
    save = gSaveClient && gSaveGen != 0;
    look = gLookRequest.has_value();
  }
  if (t.generation != w.generation) { // another world or dimension: its blocks are others
    t.generation = w.generation;
    t.generationAt = now;
    t.errorScan = nullptr;
    if (t.save.active) endSave(t, "换了世界或维度，没保存完");
  }
  t.ticks++;
  auto *src = reinterpret_cast<void *>(w.source);
  const SeenBlocks blocks{w};
  if (look)
    runLook(src, w.camera, &blocks, [&](std::uintptr_t b) {
      const auto *info = w.info(b);
      return !info || schematic::isReplaceable(info->name, &info->states);
    });
  if (save) {
    if (!t.save.active) t.saveCame.clear(), t.saveEmpty.clear();
    // A chunk comes before the blocks in it: one that was not there when looked at is given some time.
    runSave(t, src, &blocks, w.tagOffset, [&](int x, int z) {
      const auto it = t.saveCame.find(chunkKey(x, z));
      if (!chunkLoaded(w.source, x, z)) {
        t.saveCame[chunkKey(x, z)] = {};
        return false;
      }
      if (it != t.saveCame.end() && it->second == Clock::time_point{}) it->second = now;
      return now - (it != t.saveCame.end() ? it->second : t.generationAt) >= std::chrono::seconds(3);
    });
  }
  runErrorScan(t, src, scan, &blocks, w.loaded);
}

bool toggleHopper(int x, int y, int z, bool &nowOn) {
  std::lock_guard lock(gMutex);
  if (!gInstallDone || !gCode.removeItem) return false;
  const std::array<int, 3> cell{x, y, z};
  if (std::erase(gHoppers, cell)) {
    nowOn = false;
    return true;
  }
  if (gHoppers.size() >= 4) return false;
  gHoppers.push_back(cell);
  nowOn = true;
  return true;
}

void setPaused(bool paused) { gPaused = paused; }

void resetHoppers() {
  std::lock_guard lock(gMutex);
  gHopperReset++;
}

std::vector<HopperCount> hopperCounts() {
  std::lock_guard lock(gMutex);
  return gHopperCounts;
}

void setVillageScan(bool on) {
  std::lock_guard lock(gMutex);
  gVillageOn = on;
  if (!on) gVillageScan.reset();
}

std::shared_ptr<const VillageScan> villageScan() {
  std::lock_guard lock(gMutex);
  return Clock::now() - gLastTick < std::chrono::seconds(3) ? gVillageScan : nullptr;
}

bool canCountHoppers() {
  std::lock_guard lock(gMutex);
  return gInstallDone && gCode.removeItem && gCode.stacks;
}

std::string heldItem() {
  std::lock_guard lock(gMutex);
  return Clock::now() - gHeldAt < std::chrono::seconds(2) ? gHeldItem : std::string();
}

bool handEmpty() {
  std::lock_guard lock(gMutex);
  return gHeldItem.empty() && Clock::now() - gHeldAt < std::chrono::seconds(1);
}

void watchComparators(std::vector<ComparatorReading> cells) {
  std::lock_guard lock(gMutex);
  gComparatorsWanted = std::move(cells);
}

std::shared_ptr<const std::vector<ComparatorReading>> comparatorReadings() {
  std::lock_guard lock(gMutex);
  return Clock::now() - gLastTick < std::chrono::seconds(2) ? gComparators : nullptr;
}

ContainerView containerView() {
  std::lock_guard lock(gMutex);
  const bool live = gLastTick != Clock::time_point{} && Clock::now() - gLastTick < std::chrono::seconds(1);
  return live ? gView : ContainerView{};
}

std::string toolStatus() {
  std::lock_guard lock(gMutex);
  if (!gInstallDone || !gCode.playerVt) return "工具：" + gInstallStatus;
  const bool own = gLastTick != Clock::time_point{} && Clock::now() - gLastTick <= std::chrono::seconds(2);
  if (!own && Clock::now() - gHandsAt > std::chrono::seconds(2)) return "工具：等世界加载好";
  std::string out = own ? "工具：" : "工具（服务器上按快捷栏的键）：";
  out += gCode.items ? "" : "物品函数不一致，不可用 ";
  out += gToolSwitch ? (gCode.continueDestroy ? "自动换工具（挖了 " + std::to_string(gBlocksDug.load()) + " 个方块）"
                                              : "自动换工具：没找到挖方块的函数（" + gHookNote + "）")
                     : "";
  if (gToolGuard) {
    out += "  手上";
    out += gHand.valid ? (gHand.item.empty() ? "空" : schematic::displayName(gHand.item, true)) : "?";
    if (gHand.valid && gHand.left >= 0) out += " 耐久 " + std::to_string(gHand.left) + "/" + std::to_string(gHand.max);
  }
  if (!gToolNote.empty()) out += "  " + gToolNote;
  return out;
}

std::optional<std::string> takeToolNote() {
  static std::uint64_t shown = 0;
  std::lock_guard lock(gMutex);
  if (gToolNote.empty() || gToolNoteAt == shown) return std::nullopt;
  shown = gToolNoteAt;
  return gToolNote;
}

std::string report() {
  std::lock_guard lock(gMutex);
  std::string r = gInstallReport + gFoundReport;
  if (gPalette) r += "palette index: " + std::to_string(gPalette->size()) + " blocks, " +
                     std::to_string(gPalette->names()) + " names\n";
  if (!gProblem.empty()) r += "problem: " + gProblem + "\n";
  return r;
}

} // namespace lamium::game::server
