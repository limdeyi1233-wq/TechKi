#pragma once
// 和游戏版本有关的数据。每个适配过的版本一份：versions/<版本>/TechKi.h（地址都是 libminecraftpe.so 里的文件 VA）。
// 安装包按游戏版本分开：每个包只编进自己那一份，改一个版本不会碰到别的版本。

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <string>
#include <string_view>

namespace lamium::game {

/**
 * 单人世界里服务器那边（ServerBridge）用到的、各版本位置不同的虚函数槽；装之前逐个核对代码。
 * ServerPlayer::sendInventory(bool)、发送手上那格的；BlockSource::setBlock（pos, block, flags, syncMsg, changeContext）/
 * setExtraBlock / removeBlock（= setBlock(pos, air, 3, null, ctx)）/ 最低、最高高度 / getChunk(x, z)；上次死亡的位置；
 * Actor::setArmor、Mob::getAllHandEquipment / getAllEquipment / sendArmor；ItemStack::operator bool（读 mValid、mItem）；
 * Item::canDestroySpecial(Block const&) / getMaxDamage() / getDestroySpeed(ItemStackBase const&, Block const&)。
 */
struct ServerSlots {
  std::size_t sendInventory, sendSelected;
  std::size_t setBlock, setExtraBlock, removeBlock, minHeight, maxHeight, getChunkXZ;
  std::size_t lastDeathPos, lastDeathDim, hasDiedBefore;
  std::size_t setArmor, handEquipment, allEquipment, sendArmor;
  int isValid;                   // -1：不是虚函数（内联在各处），按下面两个偏移读
  std::size_t validOff, itemOff; // ItemStack::mValid / mItem
  std::size_t canDestroySpecial, maxDamage, destroySpeed;
};

/**
 * 方块实体数据的读写：CompoundTag::load / write、BlockActor::load / save。0 = 按机器码认。
 * 1.26.33 及更早 CompoundTag 的两个把深度内联了，1.26.45 及更早 BlockActor 的两个参数放在别的寄存器里，机器码认不出，
 * 按地址核对（每个都对着 1.26.66 读过：load 的结果标志在 +0x40；write 写类型、名字、内容、End；BlockActor::load 从 x2
 * 读标签；1.26.45 以前的 save 没有 SaveContext 参数，多传的不会被用到）。
 */
struct BlockDataAt {
  std::uintptr_t tagLoad, tagWrite, actorLoad, actorSave;
};

/** 输入（InputAssist）。 */
struct InputAt {
  std::uintptr_t tick; // InputHandler::tick
  bool moveLeaf;       // PlayerMovement::calculateMoveVector 编译成没有栈帧的样子（1.26.33 及更早）
  // 客户端（IClientInstance）的虚函数槽，从「使用」键的处理函数里读出来的，用之前核对代码：
  // worldInput 按键现在归世界、没开着界面；useDelaySet 对着空中用过后，记「到什么时候前不理下一次」。
  std::size_t worldInput, useDelaySet;
};

/** 轻松放置（EasyPlace）。GameMode 的几个函数从虚表槽取，这里是别的。 */
struct EasyPlaceAt {
  std::size_t levelOff;        // Actor → Level*
  std::uintptr_t isClientSide; // Actor 包装；0 = 调 Level 虚表 clientSlot
  std::size_t clientSlot;
  std::uintptr_t region;  // Actor::getDimensionBlockSourceConst
  std::uintptr_t carried; // Actor 包装（带 hand）；0 = 调 Actor 虚表 carriedSlot（主手）
  std::size_t carriedSlot;
  std::uintptr_t sneakInput; // useItemOn 开头问潜行的小函数；0 = 内联在 useItemOn 里了（直接读移动输入组件）
  std::size_t hitResultSlot; // Level 虚表：getHitResult
  std::size_t pos;           // Actor → 位置（玩家是眼睛高度），下一个是碰撞箱
  bool noHand;               // GameMode 的函数没有 hand 参数（1.26.45 及更早）
};

/**
 * 侦测器（Observers）：ObserverBlock 虚表里的两格，装之前核对代码。changed：旁边的方块变了（neighborChanged，是看着的那格就
 * 排一次亮起）；moved：被活塞推到了（movedByPiston，直接亮起）。
 */
struct ObserverSlots {
  std::size_t changed, moved;
};

/**
 * 灵魂出窍（SoulFreecam）：tools/port_soul.py 从 RTTI 类名、选项名和代码里的常量找出来的。1.26.66 的推导见
 * docs/灵魂出窍.md；其他版本按同样的结构找到，布局（CameraComponent 0x118 字节、位置 +0x38、朝向 +0x28，
 * MoveInputComponent，DirectLook，entt 注册表）脚本都核对过一样。
 */
inline constexpr std::size_t kSoulMaxWriters = 9;
inline constexpr std::size_t kGuardSlotCount = 11; // 出窍时禁止交互：GameMode / SurvivalMode 里改的槽数
struct SoulAt {
  std::uintptr_t upfc;                       // UpdatePlayerFromCamera（相机、组件、玩家）
  std::uintptr_t writers[kSoulMaxWriters];   // 会写相机位置的相机系统 tick，0 = 没有
  std::uintptr_t inputTick;                  // ClientInputUpdateSystemInternal::tick（槽 6）
  std::uintptr_t send;                       // LoopbackPacketSender::send（槽 3）
  std::uintptr_t clientUpdate;               // ClientInstance::update
  std::uintptr_t getMoveInput;               // getMoveInput(ClientInstance&)；0 = 内联了，自己查
  std::size_t clientEntitySlot;              // 内联时：ClientInstance 虚表里取本地玩家实体的槽
  std::uintptr_t hideHud, hideHand;          // OptionRegistry：gfx_hidehud / gfx_hidehand 的读取
  std::uintptr_t visTick, sparsePush;        // CameraPlayerVisibilitySystem::tick，entt 稀疏集合放入
  std::uintptr_t entityEvent;                // LocalPlayer::handleEntityEvent
  std::uintptr_t gameModeVt, survivalVt;     // 虚表地址点
  std::uintptr_t gameModeSlots[kGuardSlotCount], survivalSlots[kGuardSlotCount]; // 槽里原来的函数
};

/** 没有 RTTI 类名的版本用到的虚表：类名带长度前缀，和 RTTI 里一样（"12ServerPlayer"）；地址点 = 第一个函数槽。 */
struct KnownVtable {
  char mangled[40];
  std::uintptr_t va;
};

/**
 * 一个版本的全部数据。里面没有指针，每个版本一样大：各版本的安装包编出来除了这一块逐字节相同，git 只要存一份
 * （tools/pack.py）。
 */
struct GameData {
  char name[12]; // versions/Games.h 里的名字
  ServerSlots server;
  BlockDataAt blockData;
  InputAt input;
  EasyPlaceAt easy;
  SoulAt soul;
  std::size_t hovertextSlot; // Item::appendFormattedHovertext(stack, level, text, showCategory)
  std::size_t hostingFlag;   // Player 里的一个字节：是不是开这个世界的人（在这台设备上玩的那个）
  std::size_t villagePoi;    // 村庄：POIInstance → 位置（三个 int）；认领数、容量、类型跟在后面，间隔各版本一样
  ObserverSlots observer;
  KnownVtable vtables[48]{}; // 有 RTTI 类名的版本是空的；没用到的是 0

  [[nodiscard]] std::span<const KnownVtable> knownVtables() const {
    std::size_t n = 0;
    while (n < std::size(vtables) && vtables[n].va) n++;
    return {vtables, n};
  }
};

/** 这个安装包里有哪些版本：分开的包只有一个。定义在 CMake 给每个包生成的源文件里。 */
std::span<const GameData *const> packagedGames();
/** 这个安装包是给哪个版本的（"1.26.66"）；全部版本在一起的包是空的。 */
std::string_view packageFor();

/** 正在运行的版本在这个包里的那份；包里没有、版本认不出、游戏库还没加载时是 nullptr。 */
const GameData *gameData();
/**
 * 同上，但版本认不出时（build-id 不在 versions/Games.h 里，比如刚出的小更新）给最可能对得上的一份：1.26.66，包里没有
 * 就第一份。只给装之前会核对代码的功能用。
 */
const GameData &gameDataOrNearest();

/** 装错了安装包（正在运行的版本认得，但不在这个包里）：给玩家看的话；没装错是空的。装错时一个游戏钩子都不装。 */
std::string wrongPackage();

} // namespace lamium::game
