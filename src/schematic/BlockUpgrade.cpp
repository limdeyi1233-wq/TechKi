#include "schematic/BlockUpgrade.h"

#include <algorithm>
#include <charconv>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "assets/Image.h"

namespace lamium::schematic {

namespace {

constexpr std::string_view kNs = "minecraft:";

using Fields = std::vector<std::string_view>; // a line of the table (tools/gen_block_upgrades.py says what is in it)

struct Step { // what one version changed
  std::int32_t version = 0;
  bool first = true; // the ones after it did not count the version up: a file of this version may be from before them
  std::unordered_map<std::string_view, std::vector<Fields>> blocks;
};

Fields split(std::string_view text, char at) {
  Fields out;
  for (std::size_t from = 0;; ) {
    const auto to = text.find(at, from);
    out.push_back(text.substr(from, to - from));
    if (to == std::string_view::npos) return out;
    from = to + 1;
  }
}

StateValue valueOf(std::string_view text) { // "i5", "sup"
  if (!text.starts_with('i')) return std::string(text.substr(std::min<std::size_t>(1, text.size())));
  std::int32_t n = 0;
  std::from_chars(text.data() + 1, text.data() + text.size(), n);
  return n;
}

StateMap statesOf(std::string_view text) { // "age=i5,half=sup"
  StateMap out;
  if (text.empty()) return out;
  for (const auto part : split(text, ','))
    if (const auto eq = part.find('='); eq != std::string_view::npos)
      out.emplace(std::string(part.substr(0, eq)), valueOf(part.substr(eq + 1)));
  return out;
}

const std::vector<Step> &steps() {
  static const std::vector<Step> kSteps = [] {
    std::vector<Step> out;
    static const auto raw = assets::inflateRaw(
        std::span(detail::kBlockUpgradesDeflated, detail::kBlockUpgradesDeflatedSize), detail::kBlockUpgradesSize);
    if (!raw || raw->size() != detail::kBlockUpgradesSize) return out;
    for (const auto line : split({reinterpret_cast<const char *>(raw->data()), raw->size()}, '\n')) {
      if (line.starts_with("V ")) {
        Step step;
        std::from_chars(line.data() + 2, line.data() + line.size(), step.version);
        step.first = out.empty() || out.back().version != step.version;
        out.push_back(std::move(step));
      } else if (auto fields = split(line, '\t'); fields.size() > 2 && !out.empty()) {
        out.back().blocks[fields[0]].push_back(std::move(fields));
      }
    }
    return out;
  }();
  return kSteps;
}

/** The name with a state in it: fields[at...] are what comes before, the state, what comes after, value=text... */
std::string flattened(const Fields &fields, std::size_t at, const StateMap &states) {
  const auto it = states.find(fields[at + 1]);
  if (it == states.end()) return {};
  const auto *text = std::get_if<std::string>(&it->second);
  std::string value = text ? *text : std::to_string(std::get<std::int32_t>(it->second));
  for (const auto pair : split(fields[at + 3], ','))
    if (const auto eq = pair.find('='); eq != std::string_view::npos && pair.substr(0, eq) == value) {
      value = std::string(pair.substr(eq + 1));
      break;
    }
  return std::string(fields[at]) + value + std::string(fields[at + 2]);
}

/** One version's changes of a block; sure: it is from before them (else it may have them already). */
bool apply(const std::vector<Fields> &changes, BlockSpec &b, bool sure) {
  std::string name;
  bool changed = false;
  for (const auto &f : changes) {
    switch (f[1][0]) {
    case 'm': {
      const auto from = statesOf(f[2]);
      const bool it = std::all_of(from.begin(), from.end(), [&](const auto &state) {
        const auto have = b.states.find(state.first);
        return have != b.states.end() && have->second == state.second;
      });
      if (!it) break;
      const auto whole = f[3].empty() ? flattened(f, 4, b.states) : std::string(f[3]);
      auto states = statesOf(f[8]);
      for (const auto key : split(f[9], ','))
        if (const auto have = b.states.find(key); have != b.states.end()) states.insert_or_assign(have->first, have->second);
      if (!whole.empty()) b.name = std::string(kNs) + whole;
      b.states = std::move(states);
      return true;
    }
    case 'n':
      name = std::string(f[2]);
      break;
    case 'f':
      if (name = flattened(f, 2, b.states); !name.empty()) b.states.erase(b.states.find(f[3]));
      break;
    case 'a':
      if (sure)
        for (auto &[key, value] : statesOf(f[2])) changed |= b.states.emplace(key, value).second;
      break;
    case 'd':
      if (const auto it = b.states.find(f[2]); it != b.states.end()) {
        b.states.erase(it);
        changed = true;
      }
      break;
    case 'r': {
      const auto it = b.states.find(f[2]);
      const bool renamed = f[2] != f[3];
      if (it == b.states.end() || (renamed ? b.states.contains(f[3]) : !sure)) break;
      auto value = it->second;
      for (const auto pair : split(f[4], ','))
        if (const auto to = pair.find('>'); to != std::string_view::npos && valueOf(pair.substr(0, to)) == value) {
          value = valueOf(pair.substr(to + 1));
          break;
        }
      if (!renamed && value == it->second) break;
      b.states.erase(it);
      b.states.emplace(std::string(f[3]), std::move(value));
      changed = true;
      break;
    }
    default:
      break;
    }
  }
  if (name.empty()) return changed;
  b.name = std::string(kNs) + name;
  return true;
}

} // namespace

bool upgradeBedrockBlock(BlockSpec &b) {
  bool changed = false;
  for (const auto &step : steps()) {
    if (b.version > step.version || (b.version == step.version && step.first)) continue;
    if (!b.name.starts_with(kNs)) break;
    const auto it = step.blocks.find(std::string_view(b.name).substr(kNs.size()));
    if (it != step.blocks.end()) changed |= apply(it->second, b, b.version != 0);
  }
  return changed;
}

std::string upgradeBedrockItem(std::string id, std::int64_t damage) {
  static const std::unordered_map<std::string_view, std::string_view> kItems = { // tools/gen_item_upgrades.py says how
#include "schematic/ItemUpgrades.inc"
  };
  if (id.find(':') == std::string::npos) id.insert(0, kNs);
  if (!id.starts_with(kNs)) return id;
  const auto it = kItems.find(std::string_view(id).substr(kNs.size()));
  if (it == kItems.end()) return id;
  const auto names = split(it->second, ',');
  auto now = names.front();
  const auto key = std::to_string(damage) + "=";
  for (std::size_t i = 1; i < names.size(); i++)
    if (names[i].starts_with(key)) now = names[i].substr(key.size());
  return now.empty() ? id : std::string(kNs) + std::string(now);
}

} // namespace lamium::schematic
