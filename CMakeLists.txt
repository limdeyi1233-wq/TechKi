cmake_minimum_required(VERSION 3.22)
project(techki LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Each game version has its own addresses in versions/<version>/, and its own packages with only that data in them: a
# change for one version cannot touch another's. The code is the same in all of them.
file(GLOB TECHKI_KNOWN_VERSIONS RELATIVE "${CMAKE_CURRENT_LIST_DIR}/versions" CONFIGURE_DEPENDS "versions/*.*.*")
list(SORT TECHKI_KNOWN_VERSIONS COMPARE NATURAL)

# Writes the source that says which versions a package has. mod: TechKi, Bot or ItemFlat (the header in versions/<v>/).
function(techki_versions_source file mod versions)
    if(mod STREQUAL "TechKi")
        set(ns lamium::game)
        set(what "GameData;packagedGames;kGame")
    elseif(mod STREQUAL "Bot")
        set(ns techki::bot)
        set(what "Build;packagedBuilds;kBuild")
    else()
        set(ns techki::itemflat)
        set(what "Build;packagedBuilds;kBuild")
    endif()
    list(GET what 0 type)
    list(GET what 1 getter)
    list(GET what 2 prefix)
    set(includes "")
    set(rows "")
    foreach(v IN LISTS versions)
        string(REPLACE "." "_" id "${v}")
        string(APPEND includes "#include \"versions/${v}/${mod}.h\"\n")
        string(APPEND rows "&${prefix}_${id}, ")
    endforeach()
    set(text "// Written by CMakeLists.txt: the game versions in this package.\n${includes}
namespace ${ns} {
static constexpr const ${type} *kInPackage[] = {${rows}};
std::span<const ${type} *const> ${getter}() { return kInPackage; }
} // namespace ${ns}
")
    file(CONFIGURE OUTPUT "${file}" CONTENT "${text}" @ONLY)
endfunction()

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
    src/schematic/OldJava.cpp
    src/schematic/OldJavaData.cpp
    src/schematic/BlockUpgrade.cpp
    src/schematic/BlockUpgradeData.cpp
    src/schematic/Placement.cpp
    src/schematic/Materials.cpp
    src/schematic/Names.cpp
    src/schematic/ItemKinds.cpp
    src/schematic/ItemPictures.cpp
    src/schematic/Neighbours.cpp
    src/schematic/Chests.cpp
    src/schematic/DataDiff.cpp
    src/schematic/PaletteIndex.cpp
    src/schematic/StateWords.cpp
    src/schematic/Verify.cpp
    src/schematic/EasyPlace.cpp
    src/render/Projection.cpp
    src/render/Preview.cpp
    src/render/Shapes.cpp
    src/render/Mips.cpp
    src/render/BlockIcon.cpp
    src/render/TextureVariant.cpp
    src/render/GhostMesh.cpp
    src/render/GhostSections.cpp
    src/render/Figures.cpp
    src/render/Canvas.cpp
    src/ui/ItemGrid.cpp
    src/ui/Panel.cpp
    src/game/CameraScan.cpp
    src/game/Memory.cpp
    src/game/EntityBoxes.cpp
    src/game/ItemNbt.cpp
    src/game/BlockTag.cpp
    src/game/GameNames.cpp
    src/game/Helpers.cpp
    src/game/LibFile.cpp
    src/game/GameData.cpp
    src/game/GameModule.cpp
    src/game/KnownVtables.cpp
    src/OpenWorld.cpp
    src/bot/BotCommand.cpp
    src/assets/Zip.cpp
    src/assets/BrArchive.cpp
    src/assets/Image.cpp)
target_include_directories(lamium_core PUBLIC src .)
target_link_libraries(lamium_core PUBLIC z) # zlib: the system's (Android has it)
target_include_directories(lamium_core SYSTEM PRIVATE third_party/stb)
set_target_properties(lamium_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(ANDROID)
    target_compile_options(lamium_core PRIVATE -fno-c++-static-destructors)
endif()

if(NOT ANDROID)
    # Host build: unit tests only.
    enable_testing()
    foreach(mod TechKi Bot ItemFlat)
        techki_versions_source("${CMAKE_BINARY_DIR}/gen/All${mod}.cpp" ${mod} "${TECHKI_KNOWN_VERSIONS}")
    endforeach()
    add_executable(lamium_tests tests/Tests.cpp tests/BlockDataTest.cpp tests/ChestsTest.cpp tests/DamagedTest.cpp tests/DataDiffTest.cpp tests/GameObjectsTest.cpp tests/ItemsTest.cpp tests/KindsTest.cpp tests/OldJavaTest.cpp tests/PiecesTest.cpp tests/PlaceRulesTest.cpp tests/EntityBoxesTest.cpp tests/SectionsTest.cpp tests/StatesTest.cpp tests/TurnTest.cpp tests/UpgradeTest.cpp tests/VersionsTest.cpp "${CMAKE_BINARY_DIR}/gen/AllTechKi.cpp"
        "${CMAKE_BINARY_DIR}/gen/AllBot.cpp" "${CMAKE_BINARY_DIR}/gen/AllItemFlat.cpp")
    target_link_libraries(lamium_tests PRIVATE lamium_core)
    add_test(NAME lamium_tests COMMAND lamium_tests "${CMAKE_CURRENT_LIST_DIR}/tests/data")
    # Entity models need nlohmann/json: the copy the Android build fetched, or the system's.
    find_path(LAMIUM_JSON_INCLUDE nlohmann/json.hpp
        HINTS "${CMAKE_CURRENT_LIST_DIR}/build-android/_deps/nlohmann_json-src/single_include")
    if(LAMIUM_JSON_INCLUDE)
        target_sources(lamium_tests PRIVATE src/render/EntityGeo.cpp src/Settings.cpp src/Waypoints.cpp
            src/FigureStore.cpp tests/SettingsTest.cpp)
        target_include_directories(lamium_tests SYSTEM PRIVATE "${LAMIUM_JSON_INCLUDE}")
        target_compile_definitions(lamium_tests PRIVATE LAMIUM_TEST_JSON=1)
    endif()
    # The mods' own checks, run on a real libminecraftpe.so: tools/check_game.sh. Needs the preloader's headers, which
    # the Android build fetched.
    find_path(LAMIUM_PRELOADER_INCLUDE pl/memory/Hook.hpp
        HINTS "${CMAKE_CURRENT_LIST_DIR}/build-android/_deps/preloader_android-src/include")
    if(LAMIUM_PRELOADER_INCLUDE)
        add_executable(techki_realcheck EXCLUDE_FROM_ALL
            tools/realcheck/RealCheck.cpp tools/realcheck/LightCheck.cpp
            src/game/ServerBridge.cpp src/game/EasyPlace.cpp src/game/InputAssist.cpp src/game/NightVision.cpp
            src/game/Observers.cpp src/game/SoulFreecam.cpp src/game/ShulkerTip.cpp src/game/CameraProbe.cpp
            "${CMAKE_BINARY_DIR}/gen/AllTechKi.cpp" "${CMAKE_BINARY_DIR}/gen/AllBot.cpp" "${CMAKE_BINARY_DIR}/gen/AllItemFlat.cpp")
        target_include_directories(techki_realcheck SYSTEM PRIVATE "${LAMIUM_PRELOADER_INCLUDE}")
        target_link_libraries(techki_realcheck PRIVATE lamium_core ${CMAKE_DL_LIBS})
        target_link_options(techki_realcheck PRIVATE -Wl,--wrap=dlopen -Wl,--wrap=dlsym)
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

# The code of a mod is compiled once, then linked for each package with that package's versions.
add_library(techki_code OBJECT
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
    src/game/Observers.cpp
    src/game/SoulFreecam.cpp
    src/game/EasyPlace.cpp
    src/game/Textures.cpp)
target_link_libraries(techki_code PUBLIC lamium_core nlohmann_json::nlohmann_json EGL GLESv3)
# TechKi 假人、TechKi 平躺掉落物：各是单独一个模组（自己的 .levipack）
add_library(techki_bot_code OBJECT bot/BotMod.cpp src/bot/BotCommand.cpp)
add_library(techki_itemflat_code OBJECT itemflat/ItemFlatMod.cpp)
foreach(code techki_code techki_bot_code techki_itemflat_code)
    target_include_directories(${code} PUBLIC . src "${PRELOADER_ANDROID_ROOT}/include")
    target_link_libraries(${code} PUBLIC preloader fmt::fmt ${LOG_LIB})
    target_compile_options(${code} PUBLIC -Wall -Wextra -fvisibility=hidden -fvisibility-inlines-hidden
        -fno-c++-static-destructors) # the game's threads use our globals until the very end (src/Worker.h)
    target_link_options(${code} PUBLIC -Wl,--gc-sections -Wl,-z,max-page-size=16384)
    set_target_properties(${code} PROPERTIES POSITION_INDEPENDENT_CODE ON)
endforeach()

# packages/<version>/libtechki.so, libtechki_bot.so and libtechki_itemflat.so, from the targets techki_<1_26_66>…;
# packages/all/libtechki.so: every version in one, for the LeviMC listing (lip.toml can only name one file).
foreach(pack IN LISTS TECHKI_KNOWN_VERSIONS ITEMS all)
    set(versions "${pack}")
    set(mods "techki TechKi" "techki_bot Bot" "techki_itemflat ItemFlat")
    if(pack STREQUAL "all")
        set(versions "${TECHKI_KNOWN_VERSIONS}")
        set(mods "techki TechKi")
    endif()
    string(REPLACE "." "_" id "${pack}")
    foreach(entry IN LISTS mods)
        separate_arguments(entry)
        list(GET entry 0 name)
        list(GET entry 1 mod)
        techki_versions_source("${CMAKE_BINARY_DIR}/gen/${pack}/${mod}.cpp" ${mod} "${versions}")
        add_library(${name}_${id} SHARED "${CMAKE_BINARY_DIR}/gen/${pack}/${mod}.cpp")
        target_link_libraries(${name}_${id} PRIVATE ${name}_code)
        set_target_properties(${name}_${id} PROPERTIES OUTPUT_NAME ${name}
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/packages/${pack}")
    endforeach()
endforeach()
