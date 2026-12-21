// 生成的：tools 外的逆向脚本按 1.26.66 逐个函数配对、整表对齐出来的 1.26.71 虚表地址点（文件 VA），
// 每个都核对过表头（前两格是没有重定位的 0）和用到的槽位的代码。
constexpr KnownVtable kVtables12671[] = {
    {"12ServerPlayer", 0x13dba9a8},
    {"6Player", 0x13e7b6a0},
    {"11LocalPlayer", 0x13bc81f0},
    {"11BlockSource", 0x13e80988},
    {"15PlayerInventory", 0x13e5c070},
    {"9ItemStack", 0x13e9dc48},
    {"12SurvivalMode", 0x13e45f58},
    {"8GameMode", 0x13e45e28},
    {"4Item", 0x13e9b7c8},
    {"19ShulkerBoxBlockItem", 0x13e913e8},
    {"9Container", 0x13e00f48},
    {"11CompoundTag", 0x13fb2b00},
    {"7ListTag", 0x13fb2da0},
    {"9StringTag", 0x13fb3048},
    {"7ByteTag", 0x13fb2a90},
    {"8ShortTag", 0x13fb2fd8},
    {"6IntTag", 0x13fb2d30},
    {"8Int64Tag", 0x13fb2c50},
    {"8FloatTag", 0x13fb2be0},
    {"9DoubleTag", 0x13fb2b70},
    {"12ByteArrayTag", 0x13fb2a20},
    {"11IntArrayTag", 0x13fb2cc0},
    {"6EndTag", 0x13cec820},
    {"15StringByteInput", 0x139e81b0},
    {"16StringByteOutput", 0x139e8108},
    {"21DefaultDataLoadHelper", 0x13c55ef8},
    {"10BlockActor", 0x13f34ba0},
    {"19LevelRendererPlayer", 0x13c0d4b8},
    {"28BaseLightTextureImageBuilder", 0x13c0c070},
    {"30NetherLightTextureImageBuilder", 0x139c1198},
    {"11ServerLevel", 0x13db9ad8},
    {"18OverworldDimension", 0x139eff28},
    {"15NetherDimension", 0x139efc18},
    {"15TheEndDimension", 0x139f0238},
    {"5Block", 0x13f03f10},
    {"12BlockPalette", 0x13e81250},
    {"16BlockHashPalette", 0x13e80948},
    {"9Inventory", 0x13e60618},
    {"14VillageManager", 0x13deeea8},
    {"9CameraAPI", 0x139e1630},
    {"31ClientInputUpdateSystemInternal", 0x13a95680},
    {"20LoopbackPacketSender", 0x13cc0a88},
    {"15SimulatedPlayer", 0x13db6d08},
    {"14ClientInstance", 0x13aa5838},
    // 灵魂出窍挂的系统适配器（StrictTickingSystemFunctionAdapter<…>），按 tick 函数调用的函数配对
    {"34StrictTickingSystemFunctionAdapterIXadL_ZN32UpdatePlayerFromCameraSystemUtil27_tickUpdat"
     "ePlayerFromCameraERK5ViewTI19StrictEntityContextJKN15MinecraftCamera15CameraComponentE8Opt"
     "ionalIKN13VanillaCamera31UpdatePlayerFromCameraComponentEES6_IKNS3_28RedirectCameraInputCo"
     "mponentEE7IncludeIJNS3_21ActiveCameraComponentEEEEERKS1_IS2_JS5_S9_SE_IJNS3_27DefaultInput"
     "CameraComponentEEEEERK14OptionalGlobalI29CameraClientInstanceComponentEEEJEE",
     0x139e2960},
    {"34StrictTickingSystemFunctionAdapterIXadL_ZN15CameraBobSystem4tickERK5ViewTI19StrictEntity"
     "ContextJ7IncludeIJN13VanillaCamera18CameraBobComponentEEEN15MinecraftCamera15CameraCompone"
     "ntENS7_21CameraAttachComponentEEERK14OptionalGlobalI18CameraAPIComponentERKSD_I25VanillaCa"
     "meraAPIComponentEEEJEE",
     0x139e2070},
    {"34StrictTickingSystemFunctionAdapterIXadL_ZN23CameraSetPositionSystem18cameraSetPosSystemE"
     "RK5ViewTI19StrictEntityContextJKN15MinecraftCamera31CameraAdjustedPositionComponentENS3_15"
     "CameraComponentEEERKS1_IS2_JNS3_21CameraTargetComponentES6_NS3_32TargetCameraOrientationCo"
     "mponentEEEEEJEE",
     0x13f70378},
    {"34StrictTickingSystemFunctionAdapterIXadL_ZN34CameraShakeApplyToCameraSystemUtil29_tickCam"
     "eraShakeApplyToCameraERK5ViewTI19StrictEntityContextJ7IncludeIJN15MinecraftCamera21ActiveC"
     "ameraComponentEEEKNS4_27CameraShakeSupportComponentEEERKS1_IS2_JS3_IJNS4_19GameCameraCompo"
     "nentEEENS4_15CameraComponentEEERK14OptionalGlobalI18CameraAPIComponentEEEJEE",
     0x13f70458},
    {"34StrictTickingSystemFunctionAdapterIXadL_ZN18CameraSplineSystem5_tickERK5ViewTI19StrictEn"
     "tityContextJ7ExcludeIJN15MinecraftCamera29CameraSetUpAnimationComponentEEE7IncludeIJNS4_33"
     "CameraCalculateAnimationComponentENS4_15CameraComponentENS4_25StationaryCameraComponentEEE"
     "NS4_28CameraAnimationDataComponentENS4_31CameraAnimationStorageComponentEEERKS1_IS2_JS6_S7"
     "_IJS8_SA_EES9_SC_EERKS1_IS2_JS7_IJS5_EESC_SD_EERK14EntityModifierIJS5_S8_EERKSP_IJS8_SD_EE"
     "RK14OptionalGlobalINS4_19CameraTimeComponentEEEEJEE",
     0x13f70548},
    {"34StrictTickingSystemFunctionAdapterIXadL_ZN18CameraTargetSystem18cameraTargetSystemERK5Vi"
     "ewTI19StrictEntityContextJ7IncludeIJN15MinecraftCamera25StationaryCameraComponentEEENS4_15"
     "CameraComponentENS4_21CameraTargetComponentENS4_26CameraInstructionComponentENS4_29CameraT"
     "argetSettingsComponentE8OptionalIKNS4_34TargetCameraRotationLimitComponentEEEERK14EntityMo"
     "difierIJS8_NS4_31TargetCameraOutOfRangeComponentEEERK14OptionalGlobalIK18CameraAPIComponen"
     "tEEEJEE",
     0x13f70688},
    {"34StrictTickingSystemFunctionAdapterIXadL_ZN22StationaryCameraSystem22stationaryCameraSyst"
     "emERK5ViewTI19StrictEntityContextJN15MinecraftCamera15CameraComponentENS3_25StationaryCame"
     "raComponentE7ExcludeIJNS3_26CameraInstructionComponentENS3_21CameraTargetComponentEEEEERKS"
     "1_IS2_JS4_S7_S5_S6_IJS8_EEEEEEJEE",
     0x13f70878},
    {"34StrictTickingSystemFunctionAdapterIXadL_ZN21CameraAvoidanceSystem4tickILb1EEEvRK5ViewTI1"
     "9StrictEntityContextJN15MinecraftCamera21CameraOffsetComponentENS4_29CameraLookAtPositionC"
     "omponentENS0_26CameraAvoidanceViewFiltersIXT_EE6CameraEEERKS2_IS3_JS6_S9_7ExcludeIJS5_EEEE"
     "RKS2_IS3_JNS4_15CameraComponentENS0_14AvoidanceCacheENS8_9AvoidanceESD_IJNS4_20CameraOrbit"
     "ComponentEEEEERKS2_IS3_JSI_SL_SJ_SK_EERKNS8_4MainERK14OptionalGlobalINS4_19CameraTimeCompo"
     "nentEERKSW_I18CameraAPIComponentERK14EntityModifierIJSJ_EEEEJEE",
     0x13f712a8},
    {"34StrictTickingSystemFunctionAdapterIXadL_ZN21CameraAvoidanceSystem4tickILb0EEEvRK5ViewTI1"
     "9StrictEntityContextJN15MinecraftCamera21CameraOffsetComponentENS4_29CameraLookAtPositionC"
     "omponentENS0_26CameraAvoidanceViewFiltersIXT_EE6CameraEEERKS2_IS3_JS6_S9_7ExcludeIJS5_EEEE"
     "RKS2_IS3_JNS4_15CameraComponentENS0_14AvoidanceCacheENS8_9AvoidanceESD_IJNS4_20CameraOrbit"
     "ComponentEEEEERKS2_IS3_JSI_SL_SJ_SK_EERKNS8_4MainERK14OptionalGlobalINS4_19CameraTimeCompo"
     "nentEERKSW_I18CameraAPIComponentERK14EntityModifierIJSJ_EEEEJEE",
     0x13f712f8},
    {"34StrictTickingSystemFunctionAdapterIXadL_ZN17CameraBlendSystem5_tickERK5ViewTI19StrictEnt"
     "ityContextJN15MinecraftCamera15CameraComponentENS3_25CameraBlendStateComponentEEERK14Optio"
     "nalGlobalINS3_19CameraTimeComponentEEEEJEE",
     0x13f71368},
    // 可见性（第一人称看见自己身体）：tick 往下三层用到的组件类型哈希和 1.26.66 的一样（旁边是 PortalDistortion）；
    // 飞行系统（port_soul.py 核对相机组件布局用）：按相机系统适配器虚表的顺序和 1.26.66 对齐
    {"34StrictTickingSystemFunctionAdapterIXadL_ZN7details16CandidateAdapterIXadL_ZN28CameraPlay"
     "erVisibilitySystem5_tickERK19StrictEntityContextRKN15MinecraftCamera25CameraBlendStateComp"
     "onentERK5ViewTIS3_J7IncludeIJNS6_32CameraRenderPlayerModelComponentEEEEERK14EntityModifier"
     "IJSC_EEEEE4ImplIN4entt9type_listIJS9_SG_SK_EEENSO_IJS5_S9_SG_SK_EEENSO_IJSG_SK_EEEE10tickS"
     "ystemERKSA_IS3_JS8_EESG_SK_EEJXadL_ZNSS_16singleTickSystemES5_SV_SG_SK_EEEE",
     0x139e58a8},
    {"34StrictTickingSystemFunctionAdapterIXadL_ZN19CameraFlyMoveSystem5_tickERK5ViewTI19StrictE"
     "ntityContextJKN15MinecraftCamera22CameraFlyMoveComponentENS3_15CameraComponentEEERK14Optio"
     "nalGlobalIK18CameraAPIComponentERKSA_IKNS3_19CameraTimeComponentEEEEJEE",
     0x13f6fbd8},
};
