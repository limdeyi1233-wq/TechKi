cmake_minimum_required(VERSION 3.22)
project(techki LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Game-independent core: structure files, placement maths, projection.
add_library(lamium_core STATIC
    src/nbt/Nbt.cpp
    src/schematic/McStructure.cpp
    src/schematic/JavaStructure.cpp
    src/schematic/SgpkWriter.cpp
    src/schematic/BlockEntities.cpp
    src/schematic/Entities.cpp
    src/schematic/JavaBlocks.cpp
    src/schematic/JavaBlocksData.cpp
    src/schematic/Placement.cpp
    src/schematic/Materials.cpp
    src/schematic/Names.cpp
    src/schematic/PaletteIndex.cpp
    src/schematic/Verify.cpp
    src/schematic/EasyPlace.cpp
    src/render/Projection.cpp
    src/render/Shapes.cpp
    src/render/Mips.cpp
    src/render/GhostMesh.cpp
    src/render/Figures.cpp
    src/render/Canvas.cpp
    src/ui/Panel.cpp
    src/game/CameraScan.cpp
    src/game/Memory.cpp
    src/game/ItemNbt.cpp
    src/game/BlockTag.cpp
    src/game/Helpers.cpp
    src/game/LibFile.cpp
    src/game/GameModule.cpp
    src/game/KnownVtables.cpp
    src/bot/BotCommand.cpp
    src/assets/Zip.cpp
    src/assets/BrArchive.cpp
    src/assets/Image.cpp)
target_include_directories(lamium_core PUBLIC src)
target_link_libraries(lamium_core PUBLIC z) # zlib: the system's (Android has it)
target_include_directories(lamium_core SYSTEM PRIVATE third_party/stb)
set_target_properties(lamium_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(NOT ANDROID)
    # Host build: unit tests only.
    enable_testing()
    add_executable(lamium_tests tests/Tests.cpp)
    target_link_libraries(lamium_tests PRIVATE lamium_core)
    add_test(NAME lamium_tests COMMAND lamium_tests "${CMAKE_CURRENT_LIST_DIR}/tests/data")
    # Entity models need nlohmann/json: the copy the Android build fetched, or the system's.
    find_path(LAMIUM_JSON_INCLUDE nlohmann/json.hpp
        HINTS "${CMAKE_CURRENT_LIST_DIR}/build-android/_deps/nlohmann_json-src/single_include")
    if(LAMIUM_JSON_INCLUDE)
        target_sources(lamium_tests PRIVATE src/render/EntityGeo.cpp src/Settings.cpp tests/SettingsTest.cpp)
        target_include_directories(lamium_tests SYSTEM PRIVATE "${LAMIUM_JSON_INCLUDE}")
        target_compile_definitions(lamium_tests PRIVATE LAMIUM_TEST_JSON=1)
    endif()
    return()
endif()

include(FetchContent)

# The preloader the launcher ships (LeviLauncher-Android pins this commit).
set(PRELOADER_ANDROID_COMMIT cc08b40a31471d3e2dedb267f5f17b28da2b0604)
if(NOT PRELOADER_ANDROID_ROOT)
    FetchContent_Declare(preloader_android
        GIT_REPOSITORY https://github.com/LiteLDev/preloader-android.git
        GIT_TAG ${PRELOADER_ANDROID_COMMIT})
    FetchContent_GetProperties(preloader_android)
    if(NOT preloader_android_POPULATED)
        FetchContent_Populate(preloader_android)
    endif()
    set(PRELOADER_ANDROID_ROOT "${preloader_android_SOURCE_DIR}")
endif()

# Builds the preloader target, which also fetches fmt, nlohmann_json, etc.
add_subdirectory("${PRELOADER_ANDROID_ROOT}" "${CMAKE_BINARY_DIR}/_preloader")

find_library(LOG_LIB log)

add_library(techki SHARED
    src/LamiumMod.cpp
    src/Settings.cpp
    src/Waypoints.cpp
    src/FigureStore.cpp
    src/game/CameraProbe.cpp
    src/game/BlockReader.cpp
    src/game/ServerBridge.cpp
    src/game/InputAssist.cpp
    src/game/ShulkerTip.cpp
    src/game/GhostGL.cpp
    src/game/Overlay.cpp
    src/game/GameScreen.cpp
    src/game/TextBox.cpp
    src/game/EntityModels.cpp
    src/render/EntityGeo.cpp
    src/game/NightVision.cpp
    src/game/SoulFreecam.cpp
    src/game/EasyPlace.cpp
    src/game/Textures.cpp)
target_include_directories(techki PRIVATE src "${PRELOADER_ANDROID_ROOT}/include")
target_link_libraries(techki PRIVATE lamium_core preloader nlohmann_json::nlohmann_json fmt::fmt ${LOG_LIB} EGL GLESv3)
target_compile_options(techki PRIVATE -Wall -Wextra -fvisibility=hidden -fvisibility-inlines-hidden)
target_link_options(techki PRIVATE -Wl,--gc-sections -Wl,-z,max-page-size=16384)

# TechKi 假人：单独一个模组（自己的 .levipack）
add_library(techki_bot SHARED bot/BotMod.cpp src/bot/BotCommand.cpp)
target_include_directories(techki_bot PRIVATE src "${PRELOADER_ANDROID_ROOT}/include")
target_link_libraries(techki_bot PRIVATE preloader fmt::fmt ${LOG_LIB})
target_compile_options(techki_bot PRIVATE -Wall -Wextra -fvisibility=hidden -fvisibility-inlines-hidden)
target_link_options(techki_bot PRIVATE -Wl,--gc-sections -Wl,-z,max-page-size=16384)

# TechKi 平躺掉落物：单独一个小模组
add_library(techki_itemflat SHARED itemflat/ItemFlatMod.cpp)
target_include_directories(techki_itemflat PRIVATE "${PRELOADER_ANDROID_ROOT}/include")
target_link_libraries(techki_itemflat PRIVATE preloader fmt::fmt ${LOG_LIB})
target_compile_options(techki_itemflat PRIVATE -Wall -Wextra -fvisibility=hidden -fvisibility-inlines-hidden)
target_link_options(techki_itemflat PRIVATE -Wl,--gc-sections -Wl,-z,max-page-size=16384)
