#include "schematic/JavaBlocks.h"

#include <array>
#include <mutex>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "assets/Image.h"

namespace lamium::schematic {

namespace {

constexpr std::string_view kNs = "minecraft:";

std::string_view stripNs(std::string_view n) { return n.starts_with(kNs) ? n.substr(kNs.size()) : n; }

struct Entry {
  std::vector<std::pair<std::string, std::string>> props; // sorted
  std::uint32_t target = 0;
};

struct Table {
  std::vector<BlockSpec> targets;
  std::unordered_map<std::string, std::uint32_t> exact;          // "oak_stairs[facing=north,half=top,...]"
  std::unordered_map<std::string, std::vector<Entry>> byName;    // "oak_stairs" -> its states
  std::unordered_map<std::string, std::unordered_set<std::string>> bedrockKeys; // "chest" -> its state names
  bool ok = false;
};

BlockSpec parseTarget(std::string_view line) {
  BlockSpec b;
  const auto bar = line.find('|');
  b.name = std::string(kNs) + std::string(line.substr(0, bar));
  if (bar == std::string_view::npos) return b;
  auto rest = line.substr(bar + 1);
  while (!rest.empty()) {
    const auto comma = rest.find(',');
    const auto part = rest.substr(0, comma);
    if (const auto eq = part.find('='); eq != std::string_view::npos && eq + 1 < part.size()) {
      const auto key = std::string(part.substr(0, eq));
      const auto value = part.substr(eq + 2);
      if (part[eq + 1] == 's') b.states.emplace(key, std::string(value));
      else b.states.emplace(key, std::int32_t(std::stol(std::string(value))));
    }
    if (comma == std::string_view::npos) break;
    rest = rest.substr(comma + 1);
  }
  return b;
}

const Table &table() {
  static Table t;
  static std::once_flag once;
  std::call_once(once, [] {
    const auto raw = assets::inflateRaw(
        std::span(detail::kJavaBlocksDeflated, detail::kJavaBlocksDeflatedSize), detail::kJavaBlocksSize);
    if (!raw || raw->size() != detail::kJavaBlocksSize) return;
    const std::string_view text(reinterpret_cast<const char *>(raw->data()), raw->size());
    std::size_t pos = 0;
    while (pos < text.size()) {
      auto end = text.find('\n', pos);
      if (end == std::string_view::npos) end = text.size();
      const auto line = text.substr(pos, end - pos);
      pos = end + 1;
      if (line.starts_with("B ")) {
        t.targets.push_back(parseTarget(line.substr(2)));
        continue;
      }
      const auto tab = line.find('\t');
      if (tab == std::string_view::npos) continue;
      const auto key = line.substr(0, tab);
      const auto target = std::uint32_t(std::stoul(std::string(line.substr(tab + 1))));
      t.exact.emplace(std::string(key), target);
      const auto java = parseJavaState(key);
      Entry e;
      e.props.assign(java.props.begin(), java.props.end());
      e.target = target;
      t.byName[std::string(stripNs(java.name))].push_back(std::move(e));
    }
    for (const auto &b : t.targets) {
      auto &keys = t.bedrockKeys[std::string(stripNs(b.name))];
      for (const auto &[k, v] : b.states) keys.insert(k);
    }
    t.ok = !t.targets.empty();
  });
  return t;
}

std::string keyOf(std::string_view name, const JavaProps &props, bool water) {
  std::string k(name);
  k += '[';
  bool first = true;
  for (const auto &[p, v] : props) {
    if (p == "waterlogged" && !water) continue;
    if (!first) k += ',';
    first = false;
    k += p;
    k += '=';
    k += v;
  }
  k += ']';
  return k;
}

/** Older and newer Java names of the same block. */
std::string_view renamed(std::string_view n) {
  if (n == "grass") return "short_grass";
  if (n == "grass_path") return "dirt_path";
  if (n == "dirt_path") return "grass_path";
  if (n == "short_grass") return "grass";
  return {};
}

/** Java blocks that are always underwater: in Bedrock they need water in the second layer. */
bool alwaysWet(std::string_view n) {
  return n == "kelp" || n == "kelp_plant" || n == "seagrass" || n == "tall_seagrass";
}

/** Old Bedrock blocks that took their kind from a state, now one name each ("{}": the value). */
struct Flatten {
  std::string_view from, key, pattern;
  std::vector<std::pair<std::string_view, std::string_view>> values; // value -> what goes in "{}"
};

const std::array<Flatten, 34> &flattenRules() {
  static const std::vector<std::pair<std::string_view, std::string_view>> kColor = {{"silver", "light_gray"}};
  static const std::vector<std::pair<std::string_view, std::string_view>> kSlab = {
      {"wood", "petrified_oak"}, {"prismarine_rough", "prismarine"}, {"prismarine_dark", "dark_prismarine"},
      {"stone", "normal_stone"}};
  static const std::array<Flatten, 34> kRules = {{
      {"wool", "color", "{}_wool", kColor},
      {"carpet", "color", "{}_carpet", kColor},
      {"concrete", "color", "{}_concrete", kColor},
      {"concrete_powder", "color", "{}_concrete_powder", kColor},
      {"stained_glass", "color", "{}_stained_glass", kColor},
      {"stained_glass_pane", "color", "{}_stained_glass_pane", kColor},
      {"shulker_box", "color", "{}_shulker_box", kColor},
      {"stained_hardened_clay", "color", "{}_terracotta", kColor},
      {"planks", "wood_type", "{}_planks", {}},
      {"fence", "wood_type", "{}_fence", {}},
      {"wooden_slab", "wood_type", "{}_slab", {}},
      {"double_wooden_slab", "wood_type", "{}_double_slab", {}},
      {"log", "old_log_type", "{}_log", {}},
      {"log2", "new_log_type", "{}_log", {}},
      {"leaves", "old_leaf_type", "{}_leaves", {}},
      {"leaves2", "new_leaf_type", "{}_leaves", {}},
      {"sapling", "sapling_type", "{}_sapling", {}},
      {"wood", "wood_type", "{}_wood", {}},
      {"stone", "stone_type", "{}",
       {{"granite_smooth", "polished_granite"}, {"diorite_smooth", "polished_diorite"},
        {"andesite_smooth", "polished_andesite"}}},
      {"dirt", "dirt_type", "{}", {{"normal", "dirt"}, {"coarse", "coarse_dirt"}}},
      {"sand", "sand_type", "{}", {{"normal", "sand"}, {"red", "red_sand"}}},
      {"sandstone", "sand_stone_type", "{}",
       {{"default", "sandstone"}, {"heiroglyphs", "chiseled_sandstone"}, {"cut", "cut_sandstone"},
        {"smooth", "smooth_sandstone"}}},
      {"red_sandstone", "sand_stone_type", "{}",
       {{"default", "red_sandstone"}, {"heiroglyphs", "chiseled_red_sandstone"}, {"cut", "cut_red_sandstone"},
        {"smooth", "smooth_red_sandstone"}}},
      {"stonebrick", "stone_brick_type", "{}",
       {{"default", "stone_bricks"}, {"mossy", "mossy_stone_bricks"}, {"cracked", "cracked_stone_bricks"},
        {"chiseled", "chiseled_stone_bricks"}}},
      {"quartz_block", "chisel_type", "{}",
       {{"default", "quartz_block"}, {"chiseled", "chiseled_quartz_block"}, {"lines", "quartz_pillar"},
        {"smooth", "smooth_quartz"}}},
      {"purpur_block", "chisel_type", "{}", {{"default", "purpur_block"}, {"lines", "purpur_pillar"}}},
      {"prismarine", "prismarine_block_type", "{}",
       {{"default", "prismarine"}, {"dark", "dark_prismarine"}, {"bricks", "prismarine_bricks"}}},
      {"cobblestone_wall", "wall_block_type", "{}_wall", {}},
      {"stone_slab", "stone_slab_type", "{}_slab", kSlab},
      {"stone_slab2", "stone_slab_type_2", "{}_slab", kSlab},
      {"stone_slab3", "stone_slab_type_3", "{}_slab", kSlab},
      {"stone_slab4", "stone_slab_type_4", "{}_slab", kSlab},
      {"anvil", "damage", "{}",
       {{"undamaged", "anvil"}, {"slightly_damaged", "chipped_anvil"}, {"very_damaged", "damaged_anvil"}}},
      {"red_flower", "flower_type", "{}",
       {{"orchid", "blue_orchid"}, {"houstonia", "azure_bluet"}, {"tulip_red", "red_tulip"},
        {"tulip_orange", "orange_tulip"}, {"tulip_white", "white_tulip"}, {"tulip_pink", "pink_tulip"},
        {"oxeye", "oxeye_daisy"}}},
  }};
  return kRules;
}

/** The double slabs of the old stone slabs: the same as the slabs, "double_" in front of their name. */
std::string_view doubleSlabOf(std::string_view n) {
  if (n == "double_stone_slab") return "stone_slab";
  if (n == "double_stone_slab2") return "stone_slab2";
  if (n == "double_stone_slab3") return "stone_slab3";
  if (n == "double_stone_slab4") return "stone_slab4";
  return {};
}

} // namespace

bool upgradeBedrockBlock(BlockSpec &b) {
  const auto &t = table();
  if (!t.ok || !b.name.starts_with(kNs)) return false;
  bool changed = false;
  auto keysOf = [&](std::string_view name) -> const std::unordered_set<std::string> * {
    const auto it = t.bedrockKeys.find(std::string(name));
    return it == t.bedrockKeys.end() ? nullptr : &it->second;
  };
  // One name per kind: when the table does not know the name, or the name no longer has the kind's state.
  std::string name(stripNs(b.name));
  const auto single = doubleSlabOf(name);
  for (const auto &rule : flattenRules()) {
    if (rule.from != (single.empty() ? std::string_view(name) : single)) continue;
    const auto st = b.states.find(rule.key);
    const auto *value = st == b.states.end() ? nullptr : std::get_if<std::string>(&st->second);
    const auto *now = keysOf(name);
    if (!value || (now && now->contains(std::string(rule.key)))) break;
    std::string part = *value;
    for (const auto &[from, to] : rule.values)
      if (part == from) part = std::string(to);
    std::string candidate(rule.pattern);
    candidate.replace(candidate.find("{}"), 2, part);
    if (!single.empty()) candidate.replace(candidate.size() - 5, 5, "_double_slab"); // "_slab"
    bool stripped = false;
    if (auto sb = b.states.find("stripped_bit"); rule.from == "wood" && sb != b.states.end()) {
      const auto *bit = std::get_if<std::int32_t>(&sb->second);
      stripped = bit && *bit;
      if (stripped) candidate = "stripped_" + candidate;
    }
    if (!keysOf(candidate)) break;
    b.states.erase(st);
    if (rule.from == "wood") b.states.erase("stripped_bit");
    name = candidate;
    b.name = std::string(kNs) + candidate;
    changed = true;
    break;
  }
  // Renamed states.
  const auto *keys = keysOf(name);
  if (!keys) return changed;
  static constexpr std::array<std::string_view, 4> kCardinal = {"south", "west", "north", "east"};
  static constexpr std::array<std::string_view, 6> kFacing = {"down", "up", "north", "south", "west", "east"};
  auto rename = [&](std::string_view from, std::string_view to, StateValue value) {
    if (keys->contains(std::string(from)) || !keys->contains(std::string(to)) || b.states.contains(to)) return;
    b.states.erase(b.states.find(from));
    b.states.emplace(std::string(to), std::move(value));
    changed = true;
  };
  auto intOf = [&](std::string_view key) -> std::optional<std::int32_t> {
    const auto it = b.states.find(key);
    if (it == b.states.end()) return std::nullopt;
    if (const auto *v = std::get_if<std::int32_t>(&it->second)) return *v;
    return std::nullopt;
  };
  if (const auto d = intOf("direction"))
    rename("direction", "minecraft:cardinal_direction", std::string(kCardinal[std::size_t(*d & 3)]));
  if (const auto f = intOf("facing_direction"); f && *f >= 0 && *f < 6) {
    rename("facing_direction", "minecraft:facing_direction", std::string(kFacing[std::size_t(*f)]));
    if (b.states.contains("facing_direction"))
      rename("facing_direction", "minecraft:block_face", std::string(kFacing[std::size_t(*f)]));
    if (b.states.contains("facing_direction"))
      rename("facing_direction", "minecraft:cardinal_direction", std::string(kFacing[std::size_t(*f < 2 ? 2 : *f)]));
  }
  if (const auto top = intOf("top_slot_bit"))
    rename("top_slot_bit", "minecraft:vertical_half", std::string(*top ? "top" : "bottom"));
  return changed;
}

JavaBlock parseJavaState(std::string_view text) {
  JavaBlock b;
  const auto open = text.find('[');
  b.name = std::string(text.substr(0, open));
  if (b.name.find(':') == std::string::npos) b.name = std::string(kNs) + b.name;
  if (open == std::string_view::npos) return b;
  auto rest = text.substr(open + 1);
  if (const auto close = rest.rfind(']'); close != std::string_view::npos) rest = rest.substr(0, close);
  while (!rest.empty()) {
    const auto comma = rest.find(',');
    const auto part = rest.substr(0, comma);
    if (const auto eq = part.find('='); eq != std::string_view::npos)
      b.props.emplace(std::string(part.substr(0, eq)), std::string(part.substr(eq + 1)));
    if (comma == std::string_view::npos) break;
    rest = rest.substr(comma + 1);
  }
  return b;
}

std::optional<Converted> javaToBedrock(const JavaBlock &java) {
  const auto &t = table();
  if (!t.ok) return std::nullopt;
  auto name = stripNs(java.name);
  if (!t.byName.contains(std::string(name))) {
    const auto other = renamed(name);
    if (other.empty() || !t.byName.contains(std::string(other))) return std::nullopt;
    name = other;
  }
  Converted out;
  const auto wl = java.props.find("waterlogged");
  out.waterlogged = (wl != java.props.end() && wl->second == "true") || alwaysWet(name);

  std::optional<std::uint32_t> target;
  for (bool water : {true, false})
    if (auto it = t.exact.find(keyOf(name, java.props, water)); it != t.exact.end()) {
      target = it->second;
      break;
    }
  if (!target) { // closest state: most matching properties, then fewest extra ones
    int best = -1;
    for (const auto &e : t.byName.at(std::string(name))) {
      int score = 0;
      for (const auto &[p, v] : e.props)
        if (auto it = java.props.find(p); it != java.props.end()) score += it->second == v ? 4 : 0;
        else score -= 1;
      if (score > best) {
        best = score;
        target = e.target;
      }
    }
    out.exact = false;
  }
  if (!target || *target >= t.targets.size()) return std::nullopt;
  out.block = t.targets[*target];
  // 表里漏斗反了：Java 的 enabled=true（没被红石锁住）是基岩版的 toggle_bit=0
  if (name == "hopper")
    if (auto it = java.props.find("enabled"); it != java.props.end())
      out.block.states["toggle_bit"] = std::int32_t(it->second == "false" ? 1 : 0);
  if (out.block.name == "minecraft:water" || out.block.name == "minecraft:flowing_water") out.waterlogged = false;
  return out;
}

} // namespace lamium::schematic
