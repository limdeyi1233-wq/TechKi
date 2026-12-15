#include "game/Textures.h"

#include "game/Overlay.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <unistd.h>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>
#include <pl/ModMenu.hpp>

#include "assets/BrArchive.h"
#include "assets/Image.h"
#include "assets/Zip.h"

namespace lamium::game {

namespace {

using nlohmann::json;
namespace fs = std::filesystem;

constexpr int kIconSize = 64;
constexpr std::string_view kPacks = "assets/resource_packs/";

/** Where a file can be read from: an entry of an opened zip or a file on disk. */
struct FileRef {
  int zip = -1;      // index into Library::zips, or -1 for a file on disk
  std::string name;  // entry name or file path ("<archive>/<entry>" inside a .brarchive)
  bool blocks = false; // under a .../blocks/ folder (preferred when names clash)
  int archive = -1;  // index into Library::archives: the bytes are there
  std::size_t offset = 0, size = 0;
};

struct Library {
  bool loaded = false;
  std::chrono::steady_clock::time_point loadedAt;
  std::vector<assets::ZipFile> zips;  // game APKs with resource packs, then imported zips
  std::size_t gameZips = 0;           // how many of zips are the game's
  std::vector<std::vector<std::uint8_t>> archives; // .brarchive files from the game APKs, read whole
  std::vector<std::pair<std::size_t, std::string>> packs; // (zip index, "assets/resource_packs/vanilla/"), search order
  json blocks = json::object();   // merged blocks.json
  json terrain = json::object();  // merged texture_data of terrain_texture.json
  // Image files by name without folder and extension ("glass_white"): imported ones, then any in the APKs.
  std::unordered_map<std::string, FileRef> imported, inApk;
  std::unordered_map<std::string, std::string> icons; // block name -> image id ("" = none)
  std::unordered_map<std::string, std::vector<std::uint32_t>> faces; // "name|face|d" -> colours (empty = none)
  std::string status = "材质：未加载";
  std::string apkImages;  // what image files the APK has under textures/blocks, for the debug text
  std::string report; // one line per APK looked at, for the debug file
  int iconsOk = 0, iconsFailed = 0;
  std::string lastFail;
  // .brarchive entries by their place in a pack: images, and the JSON of entities and models.
  struct PackEntry {
    std::string pack, path; // "vanilla", "textures/entity/cow/cow.png"
    FileRef ref;
  };
  std::vector<PackEntry> archived;
};

std::mutex gMutex;
Library gLib;
fs::path gUserDir; // folder for imported textures

/** APK files the process has open or mapped, the split APKs next to them, and the launcher's copies. */
std::vector<fs::path> findApks() {
  std::set<std::string> paths;
  auto consider = [&](std::string p) {
    if (auto sp = p.find(" (deleted)"); sp != std::string::npos) p.resize(sp);
    if (p.find(".apk") == std::string::npos || p.rfind("/", 0) != 0) return;
    for (const char *system : {"/system/", "/system_ext/", "/product/", "/vendor/", "/apex/"})
      if (p.rfind(system, 0) == 0) return; // framework APKs
    paths.insert(p);
  };
  if (FILE *f = std::fopen("/proc/self/maps", "re")) {
    char line[1024];
    while (std::fgets(line, sizeof(line), f)) {
      char *slash = std::strchr(line, '/');
      if (!slash) continue;
      std::string p(slash);
      while (!p.empty() && (p.back() == '\n' || p.back() == '\r')) p.pop_back();
      consider(p);
    }
    std::fclose(f);
  }
  std::error_code ec;
  for (auto it = fs::directory_iterator("/proc/self/fd", ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
    char buf[1024];
    const ssize_t n = readlink(it->path().c_str(), buf, sizeof(buf) - 1);
    if (n > 0) consider(std::string(buf, std::size_t(n)));
  }
  // Every APK in the folders of those found: split_*.apk sit next to an installed base.apk, the
  // launcher keeps its copies in <version>/splits.
  std::set<fs::path> dirs;
  for (const auto &p : paths) {
    if (fs::path(p).filename().string().rfind("base.apk", 0) != 0) continue;
    const fs::path dir = fs::path(p).parent_path();
    dirs.insert(dir);
    dirs.insert(dir / "splits");
  }
  for (const auto &dir : dirs)
    for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
      const auto name = it->path().filename().string();
      if (name.ends_with(".apk") || name.ends_with(".apk.levi")) paths.insert(it->path().string());
    }
  return {paths.begin(), paths.end()};
}

/** Folder inside the zip that holds the resource packs ("assets/resource_packs/"), or "". */
std::string packRoot(const assets::ZipFile &zip) {
  if (!zip.list(kPacks).empty()) return std::string(kPacks);
  for (const auto &name : zip.list("")) {
    const auto at = name.find("resource_packs/vanilla");
    if (at != std::string::npos && name.ends_with("/blocks.json")) return name.substr(0, at + 15);
  }
  return {};
}

void mergeInto(json &dst, const json &src) {
  if (!src.is_object()) return;
  for (auto it = src.begin(); it != src.end(); ++it) dst[it.key()] = it.value();
}

/**
 * blocks.json of a later pack over an earlier one: a block's fields one by one, and the faces of its textures
 * one by one (a version pack that only changes a sound or one face keeps the rest).
 */
void mergeBlocks(json &dst, const json &src) {
  if (!src.is_object()) return;
  for (auto it = src.begin(); it != src.end(); ++it) {
    auto &d = dst[it.key()];
    if (!d.is_object() || !it->is_object()) {
      d = *it;
      continue;
    }
    for (auto f = it->begin(); f != it->end(); ++f) {
      auto &df = d[f.key()];
      if (df.is_object() && f->is_object()) mergeInto(df, *f);
      else df = *f;
    }
  }
}

bool isImage(const std::string &name) {
  auto lower = name;
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
  return lower.ends_with(".png") || lower.ends_with(".tga");
}

std::string stemOf(const std::string &name) { return fs::path(name).stem().string(); }

/** "…/resource_packs/vanilla_1.21.0/textures/x.png" -> {"vanilla_1.21.0", "textures/x.png"}; pack "" outside one. */
std::pair<std::string, std::string> packPath(const std::string &full) {
  const auto at = full.find("resource_packs/");
  if (at == std::string::npos) return {"", full};
  const auto start = at + 15, slash = full.find('/', start);
  if (slash == std::string::npos) return {"", full};
  return {full.substr(start, slash - start), full.substr(slash + 1)};
}

/** Entity definitions and models: the JSON packFiles is asked for. Their archives are kept. */
bool isModelJson(const std::string &path) {
  return path.ends_with(".json") && (path.find("entity/") != std::string::npos || path.rfind("models/", 0) == 0);
}

/** Search order of packs: "vanilla" first, then the version overlays by name (later ones win). */
bool packBefore(const std::string &a, const std::string &b) {
  const bool av = a == "vanilla", bv = b == "vanilla";
  return av != bv ? av : a < b;
}

/** Adds an image to a by-name index; a file under .../blocks/ wins over others of the same name. */
void index(std::unordered_map<std::string, FileRef> &map, FileRef ref) {
  ref.blocks = ref.name.find("/blocks/") != std::string::npos;
  auto [it, added] = map.emplace(stemOf(ref.name), ref);
  if (!added && ref.blocks && !it->second.blocks) it->second = std::move(ref);
}

/** Textures the user put in the import folder: zip/mcpack files and folders of images, any layout. */
void loadImported(Library &lib) {
  if (gUserDir.empty()) return;
  std::error_code ec;
  fs::create_directories(gUserDir, ec);
  std::size_t files = 0, archives = 0;
  for (auto it = fs::recursive_directory_iterator(gUserDir, ec); !ec && it != fs::recursive_directory_iterator();
       it.increment(ec)) {
    if (!it->is_regular_file(ec)) continue;
    const auto path = it->path().string();
    auto ext = it->path().extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
    if (ext == ".zip" || ext == ".mcpack") {
      auto zip = assets::ZipFile::open(it->path());
      if (!zip) {
        lib.report += "imported " + path + ": 打不开\n";
        continue;
      }
      archives++;
      const int z = int(lib.zips.size());
      std::size_t n = 0;
      for (const auto &name : zip->list(""))
        if (isImage(name)) index(lib.imported, {z, name}), n++;
      lib.report += "imported " + path + ": " + std::to_string(n) + " 张图\n";
      lib.zips.push_back(std::move(*zip));
    } else if (isImage(path)) {
      index(lib.imported, {-1, path});
      files++;
    }
  }
  if (files || archives)
    lib.report += "imported folder: " + std::to_string(files) + " 张图片文件，" + std::to_string(archives) + " 个压缩包\n";
}

void load(Library &lib) {
  lib = Library{};
  lib.loaded = true;
  lib.loadedAt = std::chrono::steady_clock::now();
  const auto apks = findApks();
  std::size_t opened = 0;
  std::vector<std::string> roots;
  for (const auto &apk : apks) {
    auto zip = assets::ZipFile::open(apk);
    std::string line = apk.string();
    if (!zip) {
      lib.report += line + ": 打不开\n";
      continue;
    }
    opened++;
    const auto root = packRoot(*zip);
    lib.report += line + ": " + std::to_string(zip->list("").size()) + " 个文件" +
                  (root.empty() ? "，没有资源包" : "，资源包在 " + root) + "\n";
    if (root.empty()) continue;
    lib.zips.push_back(std::move(*zip));
    roots.push_back(root);
  }
  lib.gameZips = lib.zips.size();
  // Every image in the game APKs by name, and a count of what files sit in textures/blocks folders.
  std::map<std::string, std::size_t> kinds;
  for (std::size_t z = 0; z < lib.gameZips; z++)
    for (const auto &name : lib.zips[z].list("")) {
      if (isImage(name)) index(lib.inApk, {int(z), name});
      if (name.find("textures/blocks/") != std::string::npos) {
        auto ext = fs::path(name).extension().string();
        kinds[ext.empty() ? "无后缀" : ext]++;
      }
    }
  // Newer games bundle the images into .brarchive files: index what is inside them.
  std::size_t archived = 0;
  for (std::size_t z = 0; z < lib.gameZips; z++)
    for (const auto &name : lib.zips[z].list("")) {
      if (!name.ends_with(".brarchive")) continue;
      auto data = lib.zips[z].read(name, 512u << 20);
      if (!data) {
        lib.report += "brarchive " + name + ": 读不出来\n";
        continue;
      }
      auto entries = assets::readBrArchive(*data);
      if (!entries) {
        lib.report += "brarchive " + name + ": 格式不认识（" + std::to_string(data->size()) + " 字节）\n";
        continue;
      }
      const int a = int(lib.archives.size());
      std::size_t images = 0, models = 0;
      std::string sample;
      const auto folder = name.substr(0, name.size() - std::string_view(".brarchive").size());
      for (const auto &e : *entries) {
        if (sample.size() < 160) sample += " " + e.name;
        if (e.size == 0) continue;
        // Where the entry sits in its pack: the archive stands for a folder, unless the names carry the path.
        auto [pack, path] = packPath(folder + "/" + e.name);
        for (const char *top : {"textures/", "models/", "entity/"})
          if (e.name.rfind(top, 0) == 0) path = e.name;
        const bool image = isImage(e.name), model = isModelJson(path);
        if (!image && !model) continue;
        FileRef ref{int(z), name + "/" + e.name};
        ref.archive = a;
        ref.offset = e.offset;
        ref.size = e.size;
        if (image) index(lib.inApk, ref), images++;
        else models++;
        lib.archived.push_back({pack, path, ref});
      }
      if (models) lib.report += "brarchive " + name + ": " + std::to_string(models) + " 个实体/模型文件\n";
      archived += images;
      lib.report += "brarchive " + name + ": " + std::to_string(entries->size()) + " 项，" + std::to_string(images) +
                    " 张图：" + sample + "\n";
      if (images || models) lib.archives.push_back(std::move(*data));
    }
  if (archived) kinds["（.brarchive 里的图片）"] = archived;
  for (const auto &[ext, n] : kinds) lib.apkImages += (lib.apkImages.empty() ? "" : "，") + ext + " " + std::to_string(n);
  if (lib.apkImages.empty()) lib.apkImages = "无";
  lib.report += "APK textures/blocks: " + lib.apkImages + "\n";
  // Packs: "vanilla" first, then the others (version overlays such as vanilla_1.21.0) in name order,
  // so later ones win when merging and are searched first for files.
  std::vector<std::pair<std::size_t, std::string>> packs;
  for (std::size_t z = 0; z < lib.gameZips; z++) {
    std::set<std::string> names;
    for (const auto &e : lib.zips[z].list(roots[z])) {
      const auto rest = e.substr(roots[z].size());
      const auto slash = rest.find('/');
      if (slash != std::string::npos) names.insert(rest.substr(0, slash));
    }
    for (const auto &n : names)
      if (n.rfind("vanilla", 0) == 0) packs.emplace_back(z, roots[z] + n + "/");
  }
  std::sort(packs.begin(), packs.end(), [](const auto &a, const auto &b) {
    const bool av = a.second.ends_with("/vanilla/"), bv = b.second.ends_with("/vanilla/");
    return av != bv ? av : a.second < b.second;
  });
  for (const auto &[z, prefix] : packs) {
    if (auto data = lib.zips[z].read(prefix + "blocks.json")) {
      auto j = json::parse(data->begin(), data->end(), nullptr, false, true);
      mergeBlocks(lib.blocks, j);
    }
    if (auto data = lib.zips[z].read(prefix + "textures/terrain_texture.json")) {
      auto j = json::parse(data->begin(), data->end(), nullptr, false, true);
      if (j.is_object() && j.contains("texture_data")) mergeInto(lib.terrain, j["texture_data"]);
    }
  }
  lib.packs.assign(packs.rbegin(), packs.rend());
  loadImported(lib);
  char buf[300];
  if (lib.gameZips == 0)
    std::snprintf(buf, sizeof(buf), "材质：没找到游戏的资源文件（找到 %zu 个 APK，%zu 个能打开）", apks.size(), opened);
  else
    std::snprintf(buf, sizeof(buf), "材质：%zu 个 APK，%zu 个资源包，%zu 个方块；APK 里的方块贴图：%s", lib.gameZips,
                  lib.packs.size(), lib.blocks.size(), lib.apkImages.c_str());
  lib.status = buf;
  if (!lib.imported.empty()) lib.status += "；导入的图片 " + std::to_string(lib.imported.size()) + " 张";
  if (apks.empty()) lib.report += "没有找到任何 APK\n";
}

using Faces = std::span<const char *const>;
constexpr const char *kSideFaces[] = {"side", "north", "south", "east", "west", "up"};
constexpr const char *kUpFaces[] = {"up", "side", "north", "down"};
constexpr const char *kDownFaces[] = {"down", "side", "north", "up"};

/** "piston_arm_collision" -> "pistonArmCollision": blocks.json still keys a few blocks by their old names. */
std::string camelName(const std::string &snake) {
  std::string out;
  bool up = false;
  for (char ch : snake) {
    if (ch == '_') {
      up = true;
      continue;
    }
    out += up && ch >= 'a' && ch <= 'z' ? char(ch - 'a' + 'A') : ch;
    up = false;
  }
  return out;
}

const json *blockEntry(const Library &lib, const std::string &shortName) {
  const json *entry = nullptr;
  for (const auto &k : {shortName, "minecraft:" + shortName})
    if (auto it = lib.blocks.find(k); it != lib.blocks.end() && it->is_object()) entry = &*it;
  if (!entry && shortName.find('_') != std::string::npos) // seaLantern, tripWire, pistonArmCollision, movingBlock…
    if (auto it = lib.blocks.find(camelName(shortName)); it != lib.blocks.end() && it->is_object()) entry = &*it;
  return entry;
}

/** Texture key of a block's face: the first of `faces` it names, else any. */
std::optional<std::string> textureKey(const Library &lib, const std::string &shortName,
                                      Faces faces = kSideFaces) {
  // Piston heads: blocks.json gives them the piston's inside; the face that pushes looks like this
  if (shortName == "piston_arm_collision") return std::string("piston_top_normal");
  if (shortName == "sticky_piston_arm_collision") return std::string("piston_top_sticky");
  const json *entry = blockEntry(lib, shortName);
  if (!entry) return std::nullopt;
  const json *tex = nullptr;
  if (auto it = entry->find("carried_textures"); it != entry->end()) tex = &*it;
  else if (auto it2 = entry->find("textures"); it2 != entry->end()) tex = &*it2;
  if (!tex) return std::nullopt;
  if (tex->is_string()) return tex->get<std::string>();
  if (tex->is_object()) {
    for (const char *face : faces)
      if (auto it = tex->find(face); it != tex->end() && it->is_string()) return it->get<std::string>();
    for (auto it = tex->begin(); it != tex->end(); ++it)
      if (it->is_string()) return it->get<std::string>();
  }
  return std::nullopt;
}

/** File path (without extension) of a terrain texture key: first variant. */
std::optional<std::string> texturePath(const Library &lib, const std::string &key) {
  auto it = lib.terrain.find(key);
  if (it == lib.terrain.end() || !it->is_object()) return std::nullopt;
  auto t = it->find("textures");
  if (t == it->end()) return std::nullopt;
  const json *v = &*t;
  if (v->is_array()) {
    if (v->empty()) return std::nullopt;
    v = &(*v)[0];
  }
  if (v->is_string()) return v->get<std::string>();
  if (v->is_object()) {
    if (auto p = v->find("path"); p != v->end() && p->is_string()) return p->get<std::string>();
  }
  return std::nullopt;
}

enum class Miss { None, NoFile, BadImage };

std::optional<std::vector<std::uint8_t>> readRef(const Library &lib, const FileRef &ref) {
  if (ref.archive >= 0) {
    const auto &a = lib.archives[std::size_t(ref.archive)];
    return std::vector<std::uint8_t>(a.begin() + std::ptrdiff_t(ref.offset),
                                     a.begin() + std::ptrdiff_t(ref.offset + ref.size));
  }
  if (ref.zip >= 0) return lib.zips[std::size_t(ref.zip)].read(ref.name);
  std::ifstream in(ref.name, std::ios::binary);
  if (!in) return std::nullopt;
  std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (data.size() > (16u << 20)) return std::nullopt;
  return data;
}

std::optional<assets::Image> decodeRef(const Library &lib, const FileRef &ref, Miss &miss) {
  if (auto data = readRef(lib, ref)) {
    if (auto img = assets::decodeImage(*data)) return img;
    miss = Miss::BadImage;
  }
  return std::nullopt;
}

/** Image at a pack path ("textures/blocks/glass_white"): imported first, then the game's packs, then by name. */
std::optional<assets::Image> loadTexture(const Library &lib, const std::string &path, Miss &miss) {
  const auto stem = stemOf(path);
  if (auto it = lib.imported.find(stem); it != lib.imported.end())
    if (auto img = decodeRef(lib, it->second, miss)) return img;
  for (const auto &[z, prefix] : lib.packs)
    for (const char *ext : {".png", ".tga"})
      if (auto data = lib.zips[z].read(prefix + path + ext)) {
        if (auto img = assets::decodeImage(*data)) return img;
        miss = Miss::BadImage;
      }
  if (auto it = lib.inApk.find(stem); it != lib.inApk.end())
    if (auto img = decodeRef(lib, it->second, miss)) return img;
  if (miss == Miss::None) miss = Miss::NoFile;
  return std::nullopt;
}

/** Up to three zip entries whose name contains the file name of path, to see where textures really are. */
std::string whereIs(const Library &lib, const std::string &path) {
  const auto stem = "/" + stemOf(path) + ".";
  std::string out;
  int n = 0;
  for (std::size_t z = 0; z < lib.gameZips; z++)
    for (const auto &name : lib.zips[z].list(""))
      if (name.find(stem) != std::string::npos && n++ < 3) out += " " + name;
  return out.empty() ? "（APK 里也没有同名文件）" : "（APK 里有：" + out + "）";
}

/**
 * Texture key of a named side (North … West) or of the front, the side opposite it or one beside it: the side
 * whose texture is a front ("furnace_front_off", "pumpkin_face"; the observer's north is "observer_front"). The
 * world textures first, the inventory ones (carried) lack the dispenser's front_vertical. Nullopt: use the side.
 */
std::optional<std::string> namedFaceKey(const Library &lib, const std::string &shortName, BlockFace face) {
  const json *entry = blockEntry(lib, shortName);
  if (!entry) return std::nullopt;
  constexpr const char *kSides[4] = {"north", "south", "west", "east"}; // opposites: 0-1, 2-3
  auto has = [](const std::string &s, const char *part) { return s.find(part) != std::string::npos; };
  for (const char *set : {"textures", "carried_textures"}) {
    auto it = entry->find(set);
    if (it == entry->end() || !it->is_object()) continue;
    auto key = [&](int side) -> std::optional<std::string> {
      if (auto k = it->find(kSides[side]); k != it->end() && k->is_string()) return k->get<std::string>();
      return std::nullopt;
    };
    switch (face) {
    case BlockFace::North: case BlockFace::South: case BlockFace::West: case BlockFace::East: {
      const int side = face == BlockFace::North ? 0 : face == BlockFace::South ? 1 : face == BlockFace::West ? 2 : 3;
      if (auto k = key(side)) return k;
      break;
    }
    default: {
      int front = -1;
      for (int i = 0; i < 4 && front < 0; i++)
        if (auto k = key(i); k && !has(*k, "vertical")) {
          const auto path = texturePath(lib, *k).value_or("");
          if (has(*k, "front") || has(*k, "face") || has(path, "front") || has(path, "face")) front = i;
        }
      if (front < 0) break;
      if (face == BlockFace::Front) return key(front);
      if (face == BlockFace::Back) {
        if (auto k = key(front ^ 1)) return k;
        break;
      }
      const int beside = front < 2 ? 2 : 0;
      if (auto k = key(beside)) return k;
      if (auto k = key(beside + 1)) return k;
      break;
    }
    }
  }
  return std::nullopt;
}

/**
 * A block blocks.json does not have (or whose texture is missing): the textures named after it, by face
 * ("dispenser_top", "dispenser_front_horizontal", "dispenser_side"…), from terrain_texture.json or by file name.
 */
std::optional<assets::Image> guessedImage(const Library &lib, const std::string &shortName, BlockFace face) {
  std::vector<const char *> ends; // (an initializer_list assigned here would point at a temporary)
  switch (face) {
  case BlockFace::Up: ends = {"_top", "", "_side"}; break;
  case BlockFace::Down: ends = {"_bottom", "_top", "", "_side"}; break;
  case BlockFace::Front: ends = {"_front", "_front_horizontal", "_front_off", "_face", "_side", ""}; break;
  case BlockFace::Back: ends = {"_back", "_side", ""}; break;
  case BlockFace::North: ends = {"_north", "_top", "_side", ""}; break; // the barrel's lid
  case BlockFace::South: ends = {"_south", "_bottom", "_side", ""}; break;
  case BlockFace::East: ends = {"_east", "_front_vertical", "_side", ""}; break; // the dispenser facing up
  case BlockFace::West: ends = {"_west", "_side", ""}; break;
  default: ends = {"_side", "", "_top"}; break;
  }
  for (const char *end : ends) {
    const std::string key = shortName + end;
    Miss miss = Miss::None;
    if (auto path = texturePath(lib, key))
      if (auto img = loadTexture(lib, *path, miss)) return img;
    if (auto img = loadTexture(lib, "textures/blocks/" + key, miss)) return img;
  }
  return std::nullopt;
}

/** The texture of a block face, looked up like the icons are. */
std::optional<assets::Image> faceImage(const Library &lib, const std::string &shortName, BlockFace face) {
  Miss miss = Miss::None;
  const Faces order = face == BlockFace::Up ? Faces(kUpFaces) : face == BlockFace::Down ? Faces(kDownFaces) : Faces(kSideFaces);
  std::optional<std::string> named;
  if (face != BlockFace::Up && face != BlockFace::Down && face != BlockFace::Side)
    named = namedFaceKey(lib, shortName, face);
  if (auto key = named ? named : textureKey(lib, shortName, order))
    if (auto path = texturePath(lib, *key))
      if (auto img = loadTexture(lib, *path, miss)) return img;
  return guessedImage(lib, shortName, face);
}

std::set<std::string> gRegistered; // image ids given to the overlay (it refuses an id twice)

std::string makeIcon(Library &lib, const std::string &blockName) {
  std::string shortName = blockName;
  if (auto c = shortName.find(':'); c != std::string::npos) shortName.erase(0, c + 1);
  const std::string id = "lamium.tex." + shortName;
  auto fail = [&](const std::string &why) {
    lib.iconsFailed++;
    lib.lastFail = shortName + " " + why;
    if (lib.iconsFailed <= 40) lib.report += "icon " + lib.lastFail + "\n";
    return std::string();
  };
  if (gRegistered.count(id)) {
    lib.iconsOk++;
    return id;
  }
  std::optional<assets::Image> img;
  Miss miss = Miss::None;
  std::string tried;
  if (auto key = textureKey(lib, shortName)) {
    if (auto path = texturePath(lib, *key)) {
      tried = *path;
      img = loadTexture(lib, *path, miss);
    } else {
      tried = "贴图名 " + *key + " 不在 terrain_texture.json";
    }
  }
  if (!img) { // newer blocks named after their texture, or "<name>_side"…
    Miss m2 = Miss::None;
    img = loadTexture(lib, "textures/blocks/" + shortName, m2);
    if (miss == Miss::None) miss = m2;
    if (!img) img = guessedImage(lib, shortName, BlockFace::Front);
  }
  if (!img) {
    if (miss == Miss::BadImage) return fail("图片解不开：" + tried);
    if (tried.empty()) return fail("blocks.json 里没有");
    return fail("找不到文件 " + tried + (lib.iconsFailed < 5 ? whereIs(lib, tried) : ""));
  }
  auto icon = assets::iconFrom(*img, kIconSize);
  // Android bitmaps take premultiplied alpha.
  for (std::size_t i = 0; i + 3 < icon.rgba.size(); i += 4) {
    const unsigned a = icon.rgba[i + 3];
    for (int c = 0; c < 3; c++) icon.rgba[i + std::size_t(c)] = std::uint8_t(icon.rgba[i + std::size_t(c)] * a / 255);
  }
  // TechKi's own drawing gets it too; the launcher's overlay only matters when TechKi draws through it.
  game::overlay::registerImage(id, icon.rgba.data(), icon.width, icon.height);
  if (!pl::modmenu::registerImage(id, icon.rgba, icon.width, icon.height) && !game::overlay::frames())
    return fail("登记图片失败");
  gRegistered.insert(id);
  lib.iconsOk++;
  return id;
}

} // namespace

void setTextureImportDir(const std::filesystem::path &dir) {
  std::lock_guard lock(gMutex);
  gUserDir = dir;
  std::error_code ec;
  fs::create_directories(dir, ec);
}

void reloadTextures() {
  std::lock_guard lock(gMutex);
  gLib.loaded = false;
}

std::string blockIcon(const std::string &blockName) {
  std::lock_guard lock(gMutex);
  // Nothing found: look again now and then (the game may not have opened its files yet).
  if (!gLib.loaded || (gLib.gameZips == 0 && gLib.imported.empty() &&
                       std::chrono::steady_clock::now() - gLib.loadedAt > std::chrono::seconds(20)))
    load(gLib);
  if (auto it = gLib.icons.find(blockName); it != gLib.icons.end()) return it->second;
  auto id = makeIcon(gLib, blockName);
  gLib.icons.emplace(blockName, id);
  return id;
}

std::optional<assets::Image> blockFaceImage(const std::string &blockName, BlockFace face) {
  std::lock_guard lock(gMutex);
  if (!gLib.loaded) load(gLib);
  std::string shortName = blockName;
  if (auto c = shortName.find(':'); c != std::string::npos) shortName.erase(0, c + 1);
  auto img = faceImage(gLib, shortName, face);
  if (!img || img->width <= 0 || img->height <= 0) return std::nullopt;
  const int side = std::min(img->width, img->height);
  if (img->height > side) img->rgba.resize(std::size_t(side) * std::size_t(img->width) * 4); // first frame
  img->height = side;
  return img;
}

std::vector<std::uint32_t> blockFaceColors(const std::string &blockName, BlockFace face, int detail) {
  std::lock_guard lock(gMutex);
  if (!gLib.loaded) load(gLib);
  std::string shortName = blockName;
  if (auto c = shortName.find(':'); c != std::string::npos) shortName.erase(0, c + 1);
  const std::string key = shortName + "|" + std::to_string(int(face)) + "|" + std::to_string(detail);
  if (auto it = gLib.faces.find(key); it != gLib.faces.end()) return it->second;
  std::vector<std::uint32_t> colors;
  if (auto img = faceImage(gLib, shortName, face)) colors = assets::texelGrid(*img, detail);
  gLib.faces.emplace(key, colors);
  return colors;
}

std::string texturesStatus() {
  std::lock_guard lock(gMutex);
  if (gLib.iconsOk + gLib.iconsFailed == 0) return gLib.status;
  std::string s = gLib.status + "；图标 " + std::to_string(gLib.iconsOk) + " 个成功";
  if (gLib.iconsFailed) s += "，" + std::to_string(gLib.iconsFailed) + " 个失败（最后：" + gLib.lastFail + "）";
  return s;
}

std::vector<PackFile> packFiles(const std::function<bool(const std::string &path)> &want) {
  std::lock_guard lock(gMutex);
  if (!gLib.loaded) load(gLib);
  std::vector<PackFile> out;
  for (std::size_t z = 0; z < gLib.gameZips; z++)
    for (const auto &name : gLib.zips[z].list("")) {
      auto [pack, path] = packPath(name);
      if (pack.rfind("vanilla", 0) != 0 || !isModelJson(path) || !want(path)) continue;
      if (auto data = gLib.zips[z].read(name, 16u << 20)) out.push_back({pack, path, std::move(*data)});
    }
  for (const auto &e : gLib.archived)
    if ((e.pack.empty() || e.pack.rfind("vanilla", 0) == 0) && !isImage(e.path) && want(e.path))
      if (auto data = readRef(gLib, e.ref)) out.push_back({e.pack, e.path, std::move(*data)});
  std::stable_sort(out.begin(), out.end(), [](const PackFile &a, const PackFile &b) { return packBefore(a.pack, b.pack); });
  return out;
}

std::optional<assets::Image> packImage(const std::string &path) {
  std::lock_guard lock(gMutex);
  if (!gLib.loaded) load(gLib);
  for (const auto &[z, prefix] : gLib.packs) // newest overlay first
    for (const char *ext : {".png", ".tga"})
      if (auto data = gLib.zips[z].read(prefix + path + ext))
        if (auto img = assets::decodeImage(*data)) return img;
  const Library::PackEntry *best = nullptr;
  for (const auto &e : gLib.archived) {
    if (!isImage(e.path)) continue;
    const auto dot = e.path.rfind('.');
    const std::string_view bare(e.path.data(), dot == std::string::npos ? e.path.size() : dot);
    if (bare != path && !(bare.ends_with(path) && bare.size() > path.size() && bare[bare.size() - path.size() - 1] == '/'))
      continue;
    if (!best || packBefore(best->pack, e.pack)) best = &e;
  }
  Miss miss = Miss::None;
  if (best)
    if (auto img = decodeRef(gLib, best->ref, miss)) return img;
  return loadTexture(gLib, path, miss);
}

std::string texturesReport() {
  std::lock_guard lock(gMutex);
  return "textures: " + gLib.status + "\nimport folder: " + gUserDir.string() + "\n" + gLib.report;
}

} // namespace lamium::game
