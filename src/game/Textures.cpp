#include "game/Textures.h"

#include "game/Overlay.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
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
#include "render/BlockIcon.h"
#include "render/TextureVariant.h"
#include "schematic/BlockEntities.h"
#include "schematic/ItemKinds.h"
#include "schematic/ItemPictures.h"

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
  json items = json::object();    // merged texture_data of item_texture.json
  // Image files by name without folder and extension ("glass_white"): imported ones, then any in the APKs.
  std::unordered_map<std::string, FileRef> imported, inApk;
  std::unordered_map<std::string, std::string> icons; // block name -> image id ("" = none)
  std::unordered_map<std::string, std::string> itemIcons; // item name + "#" + damage -> the same
  std::unordered_map<std::string, std::vector<std::uint32_t>> faces; // "name|face|d" -> colours (empty = none)
  std::string status = "材质：未加载";
  std::string apkImages;  // what image files the APK has under textures/blocks, for the debug text
  std::string report; // one line per APK looked at, for the debug file
  int iconsOk = 0, iconsFailed = 0, itemsFailed = 0;
  std::string lastFail;
  // .brarchive entries by their place in a pack: images, and the JSON of entities and models.
  struct PackEntry {
    std::string pack, path; // "vanilla", "textures/entity/cow/cow.png"
    FileRef ref;
  };
  std::vector<PackEntry> archived;
  std::vector<PackFile> texts; // Chinese language files out of a .brarchive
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
        if (e.name.ends_with("zh_CN.lang") && e.offset <= data->size() && e.size <= data->size() - e.offset)
          lib.texts.push_back({pack, path, {data->begin() + std::ptrdiff_t(e.offset), data->begin() + std::ptrdiff_t(e.offset + e.size)}});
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
    if (auto data = lib.zips[z].read(prefix + "textures/item_texture.json")) {
      auto j = json::parse(data->begin(), data->end(), nullptr, false, true);
      if (j.is_object() && j.contains("texture_data")) mergeInto(lib.items, j["texture_data"]);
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
  // Blocks that got another name since: blocks.json goes on with the old one, or an old file has it.
  static constexpr std::pair<std::string_view, std::string_view> kRenamed[] = {
      {"grass_block", "grass"}, {"iron_chain", "chain"}, {"lily_pad", "waterlily"}, {"chain", "iron_chain"}, {"grass", "grass_block"}};
  std::string other;
  for (const auto &[now, was] : kRenamed)
    if (shortName == now) other = was;
  for (const auto &k : {other, shortName, "minecraft:" + shortName})
    if (auto it = lib.blocks.find(k); !k.empty() && it != lib.blocks.end() && it->is_object()) entry = &*it;
  if (!entry && shortName.find('_') != std::string::npos) // seaLantern, tripWire, pistonArmCollision, movingBlock…
    if (auto it = lib.blocks.find(camelName(shortName)); it != lib.blocks.end() && it->is_object()) entry = &*it;
  return entry;
}

/**
 * Whether a block is drawn with its inventory textures ("carried_textures") in the world too: they have the colour of
 * grass and leaves in them, which the world's grey ones get from the biome, and a piston's face, where the world's
 * piston shows its inside. Most others are pictures of the item (lanterns, chains, candles, bells…), not for a shape.
 */
bool wearsCarried(std::string_view n) {
  return n.ends_with("leaves") || n == "leaves2" || n == "grass" || n == "grass_block" || n == "short_grass" || n == "tallgrass" ||
         n == "fern" || n == "vine" || n == "waterlily" || n == "lily_pad" || n == "piston" || n == "sticky_piston";
}

/** The colour of blocks whose only world textures are grey: what grows, and dry leaves, in the plains. */
std::optional<std::uint32_t> biomeColor(std::string_view n) {
  if (n == "tall_grass" || n == "large_fern" || n == "bush") return 0x79C05A;
  if (n == "leaf_litter") return 0xA37546;
  return std::nullopt;
}

enum class Look { World, Inventory };

/** Texture key of a block's face: the first of `faces` it names, else any. */
std::optional<std::string> textureKey(const Library &lib, const std::string &shortName,
                                      Faces faces = kSideFaces, Look look = Look::World) {
  // Piston heads: blocks.json gives them the piston's inside; the face that pushes looks like this
  if (shortName == "piston_arm_collision") return std::string("piston_top_normal");
  if (shortName == "sticky_piston_arm_collision") return std::string("piston_top_sticky");
  const json *entry = blockEntry(lib, shortName);
  if (!entry) return std::nullopt;
  const json *tex = nullptr;
  const bool carried = look == Look::Inventory || wearsCarried(shortName);
  for (const char *set : {carried ? "carried_textures" : "textures", carried ? "textures" : "carried_textures"})
    if (auto it = entry->find(set); it != entry->end() && !tex) tex = &*it;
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

/** What terrain_texture.json or item_texture.json have under a key: the file, and the colours it is given. */
struct Listed {
  std::string path; // without extension
  // The colour of what is opaque in it, the rest showing as it is (the grass on a grass block's side); of all of it.
  std::optional<std::uint32_t> overlay, tint;
};

/** "#79c05a" or "#ff79c05a" -> 0x79c05a. */
std::optional<std::uint32_t> colorOf(const json &entry, const char *key) {
  const auto it = entry.find(key);
  if (it == entry.end() || !it->is_string()) return std::nullopt;
  const auto s = it->get<std::string>();
  if ((s.size() != 7 && s.size() != 9) || s[0] != '#') return std::nullopt;
  char *end = nullptr;
  const auto v = std::strtoul(s.c_str() + 1, &end, 16);
  if (*end) return std::nullopt;
  return std::uint32_t(v & 0xFFFFFF);
}

/** The variant asked for, else the first. */
std::optional<Listed> listed(const json &list, const std::string &key, std::size_t variant = 0) {
  auto it = list.find(key);
  if (it == list.end() || !it->is_object()) return std::nullopt;
  auto t = it->find("textures");
  if (t == it->end()) return std::nullopt;
  const json *v = &*t;
  if (v->is_array()) {
    if (v->empty()) return std::nullopt;
    v = &(*v)[variant < v->size() ? variant : 0];
  }
  if (v->is_string()) return Listed{v->get<std::string>(), {}, {}};
  if (v->is_object())
    if (auto p = v->find("path"); p != v->end() && p->is_string())
      return Listed{p->get<std::string>(), colorOf(*v, "overlay_color"), colorOf(*v, "tint_color")};
  return std::nullopt;
}

/** File path (without extension) of a terrain texture key: first variant. */
std::optional<std::string> texturePath(const Library &lib, const std::string &key) {
  if (auto l = listed(lib.terrain, key)) return std::move(l->path);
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

/** The picture of a listed texture in its colours. */
std::optional<assets::Image> loadListed(const Library &lib, const Listed &l, Miss &miss) {
  auto img = loadTexture(lib, l.path, miss);
  if (!img || (!l.overlay && !l.tint)) return img;
  const auto times = [](std::uint8_t *p, std::uint32_t rgb) {
    for (int c = 0; c < 3; c++) p[c] = std::uint8_t(p[c] * ((rgb >> (16 - 8 * c)) & 255) / 255);
  };
  for (std::size_t i = 0; i + 3 < img->rgba.size(); i += 4) {
    auto *p = &img->rgba[i];
    if (l.tint) times(p, *l.tint);
    if (!l.overlay) continue;
    if (p[3]) times(p, *l.overlay);
    p[3] = 255;
  }
  return img;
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
  // The torches on repeaters and comparators, off and on: blocks.json has only the plate under them.
  if (shortName.ends_with("repeater") || shortName.ends_with("comparator")) {
    if (face == BlockFace::Front) return std::string("redstone_torch_off");
    if (face == BlockFace::Back) return std::string("redstone_torch_on");
  }
  // The candle on a cake: the picture of that candle.
  if (shortName.ends_with("candle_cake") && face == BlockFace::Back)
    return textureKey(lib, shortName.substr(0, shortName.size() - 5), kSideFaces);
  // Pictures that belong to a block without being one of its sides.
  struct Extra {
    std::string_view block;
    BlockFace face;
    const char *key;
  };
  static constexpr Extra kExtras[] = {{"cauldron", BlockFace::Front, "cauldron_water"},
                                      {"cauldron", BlockFace::Back, "still_lava"},
                                      {"cauldron", BlockFace::Beside, "powder_snow"},
                                      {"lava_cauldron", BlockFace::Back, "still_lava"},
                                      {"composter", BlockFace::Front, "composter_top"},
                                      {"end_portal_frame", BlockFace::Front, "endframe_eye"},
                                      {"calibrated_sculk_sensor", BlockFace::Front, "calibrated_sculk_sensor_amethyst"},
                                      {"calibrated_sculk_sensor", BlockFace::Back, "sculk_sensor_tendril_inactive"},
                                      {"calibrated_sculk_sensor", BlockFace::Beside, "sculk_sensor_tendril_active"},
                                      {"sculk_sensor", BlockFace::Back, "sculk_sensor_tendril_inactive"},
                                      {"sculk_sensor", BlockFace::Beside, "sculk_sensor_tendril_active"},
                                      {"lever", BlockFace::Back, "cobblestone"},
                                      {"frame", BlockFace::Back, "birch_planks"},
                                      {"glow_frame", BlockFace::Back, "birch_planks"},
                                      {"sculk_shrieker", BlockFace::Back, "sculk_shrieker_inner_top"},
                                      {"sunflower", BlockFace::Back, "sunflower_additional"},
                                      {"melon_stem", BlockFace::Back, "melon_stem"},
                                      {"pumpkin_stem", BlockFace::Back, "pumpkin_stem"},
                                      {"pale_moss_carpet", BlockFace::Front, "pale_moss_carpet_side"},
                                      {"pale_moss_carpet", BlockFace::Back, "pale_moss_carpet_side"}};
  for (const auto &x : kExtras)
    if (shortName == x.block && face == x.face) return std::string(x.key);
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
    if (const auto l = listed(lib.terrain, key))
      if (auto img = loadListed(lib, *l, miss)) return img;
    if (auto img = loadTexture(lib, "textures/blocks/" + key, miss)) return img;
  }
  return std::nullopt;
}

/** The texture of a block face, looked up like the icons are; variant: which of them, where its key has several. */
std::optional<assets::Image> faceImage(const Library &lib, const std::string &shortName, BlockFace face, int variant = 0) {
  Miss miss = Miss::None;
  const Faces order = face == BlockFace::Up ? Faces(kUpFaces) : face == BlockFace::Down ? Faces(kDownFaces) : Faces(kSideFaces);
  std::optional<std::string> named;
  if (face != BlockFace::Up && face != BlockFace::Down && face != BlockFace::Side)
    named = namedFaceKey(lib, shortName, face);
  if (auto key = named ? named : textureKey(lib, shortName, order))
    if (auto l = listed(lib.terrain, *key, std::size_t(std::max(variant, 0)))) {
      if (!l->tint) l->tint = biomeColor(shortName);
      if (auto img = loadListed(lib, *l, miss)) return img;
    }
  return guessedImage(lib, shortName, face);
}

int gFoundLater = 0; // how often the game's files were found only on a later look

/** The packs, read on first use. Nothing found: again now and then (the game may not have opened its files yet). */
void ensureLoaded() {
  const auto any = [] { return gLib.gameZips > 0 || !gLib.imported.empty(); };
  const bool again = gLib.loaded;
  if (again && (any() || std::chrono::steady_clock::now() - gLib.loadedAt < std::chrono::seconds(20))) return;
  load(gLib);
  if (again && any()) gFoundLater++;
}

std::set<std::string> gRegistered; // image ids given to the overlay (it refuses an id twice)

std::string withoutNamespace(const std::string &name) {
  const auto c = name.find(':');
  return c == std::string::npos ? name : name.substr(c + 1);
}

/** Overlay images take premultiplied alpha. */
void premultiply(assets::Image &img) {
  for (std::size_t i = 0; i + 3 < img.rgba.size(); i += 4) {
    const unsigned a = img.rgba[i + 3];
    for (int c = 0; c < 3; c++) img.rgba[i + std::size_t(c)] = std::uint8_t(img.rgba[i + std::size_t(c)] * a / 255);
  }
}

std::string makeIcon(Library &lib, const std::string &blockName) {
  const std::string shortName = withoutNamespace(blockName);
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
  if (auto key = textureKey(lib, shortName, kSideFaces, Look::Inventory)) {
    if (const auto l = listed(lib.terrain, *key)) {
      tried = l->path;
      img = loadListed(lib, *l, miss);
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
  premultiply(icon);
  // TechKi's own drawing gets it too; the launcher's overlay only matters when TechKi draws through it.
  game::overlay::registerImage(id, icon.rgba.data(), icon.width, icon.height);
  if (!pl::modmenu::registerImage(id, icon.rgba, icon.width, icon.height) && !game::overlay::frames())
    return fail("登记图片失败");
  gRegistered.insert(id);
  lib.iconsOk++;
  return id;
}

/** A piece of a picture, in the middle of a square of its own. */
assets::Image cutOut(const assets::Image &img, int x, int y, int w, int h) {
  assets::Image out;
  if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > img.width || y + h > img.height) return out;
  const int side = std::max(w, h), ox = (side - w) / 2, oy = (side - h) / 2;
  out.width = out.height = side;
  out.rgba.assign(std::size_t(side) * std::size_t(side) * 4, 0);
  for (int row = 0; row < h; row++)
    std::memcpy(&out.rgba[(std::size_t(oy + row) * std::size_t(side) + std::size_t(ox)) * 4],
                &img.rgba[(std::size_t(y + row) * std::size_t(img.width) + std::size_t(x)) * 4], std::size_t(w) * 4);
  return out;
}

/** A mob's head as a block: the box of its model, w x h x d, whose texture starts at (u, v) of a picture of that width. */
struct Head {
  std::string_view item;
  const char *path;
  int u, v, w, h, d, width;
};
constexpr Head kHeads[] = {
    {"skeleton_skull", "textures/entity/skeleton/skeleton", 0, 0, 8, 8, 8, 64},
    {"wither_skeleton_skull", "textures/entity/skeleton/wither_skeleton", 0, 0, 8, 8, 8, 64},
    {"zombie_head", "textures/entity/zombie/zombie", 0, 0, 8, 8, 8, 64},
    {"player_head", "textures/entity/steve", 0, 0, 8, 8, 8, 64},
    {"creeper_head", "textures/entity/creeper/creeper", 0, 0, 8, 8, 8, 64},
    {"piglin_head", "textures/entity/piglin/piglin", 0, 0, 10, 8, 8, 64},
    {"dragon_head", "textures/entity/dragon/dragon", 112, 30, 16, 16, 16, 256},
};

assets::Image headPicture(const Head &head, const assets::Image &skin) {
  // Texture places as every mob's box has them: top and bottom above the band of right, front, left and back.
  const float k = 1.0f / float(head.width), sizes = 10.0f / float(std::max({head.w, head.h, head.d})) / 16.0f;
  const float w = float(head.w) * sizes, h = float(head.h) * sizes, d = float(head.d) * sizes;
  const float x0 = 0.5f - w / 2, y0 = 0.5f - h / 2, z0 = 0.5f - d / 2, x1 = x0 + w, y1 = y0 + h, z1 = z0 + d;
  const float across = float(skin.width) * k, down = across / float(skin.height); // texels -> 0..1 of the picture's height
  const auto quad = [&](render::Vec3 o, render::Vec3 u, render::Vec3 v, render::Vec3 n, int tu, int tv, int tw, int th) {
    render::Quad q;
    q.o = o, q.u = u, q.v = v, q.n = n;
    q.t0u = float(tu) * k, q.t1u = float(tu + tw) * k;
    q.t0v = float(tv) * down, q.t1v = float(tv + th) * down;
    return q;
  };
  render::Shape s; // the face to the north, the head's right side to the east
  s.quads.push_back(quad({x1, y1, z1}, {-w, 0, 0}, {0, 0, -d}, {0, 1, 0}, head.u + head.d, head.v, head.w, head.d));
  s.quads.push_back(quad({x1, y1, z0}, {-w, 0, 0}, {0, -h, 0}, {0, 0, -1}, head.u + head.d, head.v + head.d, head.w, head.h));
  s.quads.push_back(quad({x1, y1, z1}, {0, 0, -d}, {0, -h, 0}, {1, 0, 0}, head.u, head.v + head.d, head.d, head.h));
  return render::blockPicture(s, [&](render::TexFace) { return &skin; }, kIconSize);
}

/** Colours a part of a picture, unevenly: a little like cloth, a little like wood. */
void paint(assets::Image &img, int x0, int y0, int x1, int y1, std::uint32_t rgb, int shade) {
  for (int y = y0; y < y1; y++)
    for (int x = x0; x < x1; x++) {
      auto *p = &img.rgba[(std::size_t(y) * std::size_t(img.width) + std::size_t(x)) * 4];
      const int light = shade - ((x * 7 + y * 13) % 5) * 2;
      for (int c = 0; c < 3; c++) p[c] = std::uint8_t(int((rgb >> (16 - 8 * c)) & 255) * light / 100);
      p[3] = 255;
    }
}

assets::Image emptyPicture(int side) {
  return {side, side, std::vector<std::uint8_t>(std::size_t(side) * std::size_t(side) * 4, 0)};
}

constexpr std::uint32_t kWood = 0x8A6A3F;

/** A banner in its colour: the pole behind the cloth. */
assets::Image bannerPicture(int dye) {
  auto out = emptyPicture(32);
  const auto cloth = schematic::dyeRgb(dye);
  paint(out, 15, 1, 17, 31, kWood, 90);
  paint(out, 7, 1, 25, 3, kWood, 100);
  paint(out, 8, 3, 24, 27, cloth, 96);
  paint(out, 8, 25, 24, 27, cloth, 80);
  return out;
}

/** Half a bed with the pillow to the north, for the shape of render::blockShape: blocks.json has only its boards. */
assets::Image bedPicture(const schematic::BlockSpec &bed, BlockFace face) {
  const auto it = bed.states.find("head_piece_bit");
  const auto *bit = it == bed.states.end() ? nullptr : std::get_if<std::int32_t>(&it->second);
  const bool head = bit && *bit;
  const auto cloth = schematic::dyeRgb(bed.color >= 0 ? bed.color : 14); // red when it is not known
  constexpr std::uint32_t kPillow = 0xF0F0EC;
  auto out = emptyPicture(16);
  paint(out, 0, 0, 16, 16, kWood, 100);
  if (face == BlockFace::Up) {
    paint(out, 0, 0, 16, 16, cloth, 100);
    if (head) paint(out, 0, 0, 16, 8, cloth, 80), paint(out, 1, 1, 15, 7, kPillow, 100);
  } else if (face != BlockFace::Down) { // the upper half of what one sees of its side
    paint(out, 0, 7, 16, 10, cloth, 90);
    const int from = face == BlockFace::East ? 9 : 1, to = face == BlockFace::West ? 7 : 15;
    if (head) paint(out, from, 7, to, 9, kPillow, 90);
  }
  return out;
}

/** Leather pieces are grey with an alpha that tells what a dye colours: opaque, and in the colour leather has undyed. */
void asLeather(assets::Image &img) {
  for (std::size_t i = 0; i + 3 < img.rgba.size(); i += 4) {
    auto *p = &img.rgba[i];
    if (!p[3]) continue;
    p[3] = 255;
    const auto [low, high] = std::minmax({p[0], p[1], p[2]});
    if (high - low > 24) continue; // the straps have their colour already
    constexpr int kBrown[3] = {0xA0, 0x65, 0x40};
    for (int c = 0; c < 3; c++) p[c] = std::uint8_t(p[c] * kBrown[c] / 255);
  }
}

/** What an item looks like in the inventory, kIconSize square; nullopt: not found. flat: of a block only its side. */
std::optional<assets::Image> itemImage(const Library &lib, const std::string &shortName, int damage, bool flat = false) {
  Miss miss = Miss::None;
  for (const auto &head : kHeads)
    if (shortName == head.item) {
      if (const auto skin = loadTexture(lib, head.path, miss); skin && skin->width > 0 && skin->height > 0)
        if (auto img = headPicture(head, *skin); img.width > 0) return img;
      return std::nullopt; // blocks.json has soul sand for them
    }
  if (shortName == "banner") return assets::iconFrom(bannerPicture(15 - (damage & 15)), kIconSize);
  if (shortName == "shield") // the model's front
    if (const auto skin = loadTexture(lib, "textures/entity/shield", miss); skin && skin->width >= 64 && skin->height >= 32) {
      const int k = skin->width / 64;
      return assets::iconFrom(cutOut(*skin, k, k, 12 * k, 22 * k), kIconSize);
    }
  for (const auto &p : schematic::itemPictures(shortName, damage))
    if (const auto l = listed(lib.items, p.key, std::size_t(std::max(p.index, 0))))
      if (auto img = loadListed(lib, *l, miss); img && img->width > 0 && img->height > 0) {
        if (shortName.starts_with("leather_")) asLeather(*img);
        return assets::iconFrom(*img, kIconSize);
      }
  // An item the list does not have, but there is a picture named after it (a block's picture is for its sides).
  const bool block = blockEntry(lib, shortName) != nullptr;
  if (!block)
    for (const auto *files : {&lib.imported, &lib.inApk})
      if (const auto it = files->find(shortName); it != files->end() && !it->second.blocks)
        if (const auto img = decodeRef(lib, it->second, miss); img && img->width > 0 && img->height > 0)
          return assets::iconFrom(*img, kIconSize);
  // A block: with a picture of its own (lanterns, chains…), else its shape, or flat what is flat in the inventory too.
  if (block)
    if (const auto key = textureKey(lib, shortName, kSideFaces, Look::Inventory))
      if (const auto l = listed(lib.terrain, *key); l && l->path.rfind("textures/items/", 0) == 0)
        if (const auto img = loadListed(lib, *l, miss); img && img->width > 0 && img->height > 0)
          return assets::iconFrom(*img, kIconSize);
  if (block || guessedImage(lib, shortName, BlockFace::Side)) {
    const auto shown = render::iconBlock(shortName);
    const auto shape = render::iconShape(shown);
    if (!flat && !render::flatIcon(shortName, shape)) {
      std::map<render::TexFace, std::optional<assets::Image>> faces;
      auto img = render::blockPicture(
          shape,
          [&](render::TexFace f) -> const assets::Image * {
            auto it = faces.find(f);
            if (it == faces.end()) {
              it = faces.emplace(f, faceImage(lib, shortName, BlockFace(f), render::textureVariant(shown, f))).first;
              if (auto &face = it->second; face && face->height > face->width && face->width > 0) { // the first frame
                face->height = face->width;
                face->rgba.resize(std::size_t(face->width) * std::size_t(face->width) * 4);
              }
            }
            return it->second ? &*it->second : nullptr;
          },
          kIconSize);
      if (img.width > 0) return img;
    }
    if (const auto key = textureKey(lib, shortName, kSideFaces, Look::Inventory))
      if (auto l = listed(lib.terrain, *key)) {
        if (const auto *entry = blockEntry(lib, shortName); !l->tint && entry && !entry->contains("carried_textures"))
          l->tint = biomeColor(shortName);
        if (const auto img = loadListed(lib, *l, miss); img && img->width > 0 && img->height > 0)
          return assets::iconFrom(*img, kIconSize);
      }
    if (auto img = faceImage(lib, shortName, BlockFace::Side)) return assets::iconFrom(*img, kIconSize);
  }
  return std::nullopt;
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

int texturesFoundLater() {
  std::lock_guard lock(gMutex);
  if (gLib.loaded) ensureLoaded();
  return gFoundLater;
}

std::string blockIcon(const std::string &blockName) {
  std::lock_guard lock(gMutex);
  ensureLoaded();
  if (auto it = gLib.icons.find(blockName); it != gLib.icons.end()) return it->second;
  auto id = makeIcon(gLib, blockName);
  gLib.icons.emplace(blockName, id);
  return id;
}

/** An item's name for itemImage, and the number of its kind (`damage`, or the one the name has); 0 for tools: it is wear. */
static std::pair<std::string, int> pictured(const std::string &itemName, int damage) {
  const auto [itsId, number] = schematic::splitKind(itemName);
  std::string shortName = withoutNamespace(std::string(itsId));
  const int kind = !schematic::hasKinds("minecraft:" + shortName) ? 0 : number >= 0 ? number : damage;
  return {std::move(shortName), kind};
}

std::string itemIcon(const std::string &itemName, int damage) {
  std::lock_guard lock(gMutex);
  ensureLoaded();
  const auto [shortName, kind] = pictured(itemName, damage);
  damage = kind;
  const std::string key = shortName + "#" + std::to_string(damage);
  if (auto it = gLib.itemIcons.find(key); it != gLib.itemIcons.end()) return it->second;
  std::string id = "lamium.item." + key;
  auto img = itemImage(gLib, shortName, damage);
  if (!img || img->width <= 0 || img->height <= 0) {
    if (++gLib.itemsFailed <= 40) gLib.report += "item icon " + key + ": 没找到图\n";
    id.clear();
  } else {
    premultiply(*img);
    game::overlay::registerImage(id, img->rgba.data(), img->width, img->height);
  }
  gLib.itemIcons.emplace(key, id);
  return id;
}

/** The picture of what is in an item frame (BlockSpec::inside), which render::blockShape puts on its Beside. */
static bool showsItem(const schematic::BlockSpec &block, BlockFace face) {
  return face == BlockFace::Beside && !block.inside.empty() && (block.name == "minecraft:frame" || block.name == "minecraft:glow_frame");
}
static assets::Image framedPicture(const std::string &item) {
  const auto [shortName, kind] = pictured(item, 0);
  if (auto img = itemImage(gLib, shortName, kind, true); img && img->width > 0 && img->height > 0) return *std::move(img);
  return {1, 1, {0, 0, 0, 0}}; // none: the frame is drawn as an empty one, not with a patch of the ghosts' colour in it
}

std::optional<assets::Image> blockFaceImage(const schematic::BlockSpec &block, BlockFace face) {
  if (const auto other = render::pictureInside(block, render::TexFace(face)))
    return blockFaceImage(other->first, BlockFace(other->second));
  std::lock_guard lock(gMutex);
  const std::string shortName = withoutNamespace(block.name);
  if (shortName == "bed") return bedPicture(block, face);
  if (showsItem(block, face)) return ensureLoaded(), framedPicture(block.inside);
  ensureLoaded();
  auto img = faceImage(gLib, shortName, face, render::textureVariant(block, render::TexFace(face)));
  if (!img || img->width <= 0 || img->height <= 0) return std::nullopt;
  const int side = std::min(img->width, img->height);
  if (img->height > side) img->rgba.resize(std::size_t(side) * std::size_t(img->width) * 4); // first frame
  img->height = side;
  return img;
}

std::vector<std::uint32_t> blockFaceColors(const schematic::BlockSpec &block, BlockFace face, int detail) {
  if (const auto other = render::pictureInside(block, render::TexFace(face)))
    return blockFaceColors(other->first, BlockFace(other->second), detail);
  std::lock_guard lock(gMutex);
  const std::string shortName = withoutNamespace(block.name);
  if (shortName == "bed") return assets::texelGrid(bedPicture(block, face), detail);
  ensureLoaded();
  const int variant = render::textureVariant(block, render::TexFace(face));
  const bool item = showsItem(block, face);
  std::string key = item ? shortName + "|" + block.inside : shortName;
  for (const int part : {variant, int(face), detail}) key += "|" + std::to_string(part);
  if (auto it = gLib.faces.find(key); it != gLib.faces.end()) return it->second;
  std::vector<std::uint32_t> colors;
  if (item) colors = assets::texelGrid(framedPicture(block.inside), detail);
  else if (auto img = faceImage(gLib, shortName, face, variant)) colors = assets::texelGrid(*img, detail);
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
  ensureLoaded();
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

std::vector<std::string> packTexts(const std::string &path) {
  std::lock_guard lock(gMutex);
  ensureLoaded();
  std::vector<std::string> out;
  for (const auto &[z, prefix] : gLib.packs) // newest overlay first
    if (auto data = gLib.zips[z].read(prefix + path)) out.emplace_back(data->begin(), data->end());
  auto texts = gLib.texts;
  std::stable_sort(texts.begin(), texts.end(), [](const PackFile &a, const PackFile &b) { return packBefore(b.pack, a.pack); });
  for (const auto &t : texts)
    if (t.path.ends_with(fs::path(path).filename().string())) out.emplace_back(t.data.begin(), t.data.end());
  gLib.report += path + ": " + std::to_string(out.size()) + " 个\n";
  return out;
}

std::optional<assets::Image> packImage(const std::string &path) {
  std::lock_guard lock(gMutex);
  ensureLoaded();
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
