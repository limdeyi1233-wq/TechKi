#include "schematic/JavaBlocks.h"

#include <climits>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "assets/Image.h"
#include "schematic/ItemKinds.h"
#include "schematic/Materials.h"
#include "schematic/Neighbours.h"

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
  if (n == "chain") return "iron_chain"; // 1.21.9: copper chains came, the chain became the iron chain
  if (n == "iron_chain") return "chain";
  return {};
}

/** Java blocks that are always underwater: in Bedrock they need water in the second layer. */
bool alwaysWet(std::string_view n) {
  return n == "kelp" || n == "kelp_plant" || n == "seagrass" || n == "tall_seagrass";
}

using Items = std::unordered_set<std::string>;
std::mutex gLearnedMutex;
std::shared_ptr<const Items> gLearned; // learnBlockItems

void addItemOf(Items &items, std::string block) {
  BlockSpec b;
  b.name = std::move(block);
  if (auto held = heldItemFor(b).first; !held.empty() && !keptItem(held)) items.insert(std::move(held));
}

} // namespace

bool isBlockItem(std::string_view item) {
  static Items items;
  static std::once_flag once;
  std::call_once(once, [] {
    for (const auto &block : table().targets) addItemOf(items, std::string(block.name));
  });
  const std::string name(idOf(item));
  if (items.count(name)) return true;
  std::shared_ptr<const Items> learned;
  {
    std::lock_guard lock(gLearnedMutex);
    learned = gLearned;
  }
  return learned && learned->count(name) > 0;
}

void learnBlockItems(const std::vector<std::string> &blocks) {
  auto items = std::make_shared<Items>();
  for (const auto &block : blocks) addItemOf(*items, block);
  std::lock_guard lock(gLearnedMutex);
  gLearned = std::move(items);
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

namespace {

/**
 * What the table has wrong, and the states newer than it, straight from the Java properties. Games before 1.26.51 do
 * not have the new ones: nothing looks for them there.
 */
void fromJavaProps(BlockSpec &b, std::string_view name, const JavaProps &props) {
  auto prop = [&](std::string_view key) -> std::string_view {
    const auto it = props.find(key);
    return it == props.end() ? std::string_view{} : std::string_view(it->second);
  };
  auto bit = [&](std::string_view key, std::string_view state, std::string_view on = "true") {
    if (const auto v = prop(key); !v.empty()) b.states[std::string(state)] = std::int32_t(v == on);
  };
  // 表里漏斗反了：Java 的 enabled=true（没被红石锁住）是基岩版的 toggle_bit=0
  if (name == "hopper") bit("enabled", "toggle_bit", "false");
  // 表里地上和天花板的拉杆有一半反了：照着样子对的，不是照着开没开
  if (name == "lever") bit("powered", "open_bit");
  constexpr std::string_view kSides[] = {"north", "east", "south", "west"};
  const std::string_view bedrock = stripNs(b.name);
  const bool wire = bedrock == "redstone_wire";
  if (wire || bedrock == "trip_wire" || bedrock == "chorus_plant" || joinsSides(b.name))
    for (const auto side : kSides) {
      const auto v = prop(side);
      if (wire && !v.empty()) b.states["redstone_" + std::string(side)] = std::string(v);
      else if (!wire) bit(side, "minecraft:connection_" + std::string(side));
    }
  if (bedrock == "chorus_plant") bit("up", "minecraft:connection_up"), bit("down", "minecraft:connection_down");
  if (bedrock.ends_with("_stairs"))
    if (const auto shape = prop("shape"); !shape.empty())
      b.states["minecraft:corner"] = std::string(shape == "straight" ? "none" : shape);
  if (name == "repeater") bit("locked", "locked");
  if (name == "scaffolding") bit("bottom", "bottom");
}

} // namespace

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
    int best = INT_MIN; // any state of the block beats none, even with every property missing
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
  fromJavaProps(out.block, name, java.props);
  if (out.block.name == "minecraft:water" || out.block.name == "minecraft:flowing_water") out.waterlogged = false;
  return out;
}

std::optional<Converted> newerJavaBlock(const JavaBlock &java) {
  if (!java.name.starts_with(kNs)) return std::nullopt;
  const auto name = stripNs(java.name);
  if (name.empty()) return std::nullopt;
  if (name.starts_with("potted_")) return javaToBedrock({"minecraft:potted_poppy", {}}); // the plant: pottedPlant
  // What the names of a kind end in, longer ones first, and who has one of it in the table; or a whole name and its like.
  struct Kind {
    std::string_view end, like;
  };
  static constexpr Kind kKinds[] = {{"_wall_hanging_sign", "cherry"}, {"_hanging_sign", "cherry"}, {"_wall_sign", "cherry"},
                                    {"_sign", "cherry"},              {"_pressure_plate", "cherry"}, {"_fence_gate", "cherry"},
                                    {"_trapdoor", "cherry"},          {"_sapling", "cherry"},      {"_leaves", "cherry"},
                                    {"_button", "cherry"},            {"_fence", "cherry"},        {"_shelf", "cherry"},
                                    {"_door", "cherry"},              {"_wood", "cherry"},         {"_log", "cherry"},
                                    {"_stairs", "tuff"},              {"_slab", "tuff"},           {"_wall", "tuff"},
                                    {"icicle", "pointed_dripstone"},  {"ice_crystal", "amethyst_cluster"}};
  for (const auto &k : kKinds) {
    const bool part = k.end.front() == '_';
    if (part ? !name.ends_with(k.end) || name.size() == k.end.size() : name != k.end) continue;
    const auto own = part ? name.substr(0, name.size() - k.end.size()) : name;
    auto out = javaToBedrock({std::string(kNs) + std::string(k.like) + std::string(part ? k.end : ""), java.props});
    if (!out) return std::nullopt;
    if (const auto at = out->block.name.find(k.like); at != std::string::npos) out->block.name.replace(at, k.like.size(), own);
    return out;
  }
  Converted out;
  out.block.name = java.name;
  auto &states = out.block.states;
  for (const auto &[key, value] : java.props) {
    if (key == "waterlogged") out.waterlogged = value == "true";
    else if (key == "axis") states["pillar_axis"] = value;
    else if (key == "facing") states[value == "up" || value == "down" ? "minecraft:block_face" : "minecraft:cardinal_direction"] = value;
    else if (key == "part") states["head_piece_bit"] = std::int32_t(value == "head");
    else if (key == "occupied") states["occupied_bit"] = std::int32_t(value == "true");
    else if (key == "age" && name == "brittle_ice") states["age"] = std::int32_t(std::atoi(value.c_str()));
    else out.exact = false;
  }
  return out;
}

} // namespace lamium::schematic
