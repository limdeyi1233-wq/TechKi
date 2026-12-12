#pragma once
// What the launcher's Mod Menu takes (preloader-android, src/pl/runtime/ModMenuBridge.cpp). Past any of these it
// refuses the whole module, the mod's enable fails, and the mod is missing from the menu.

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace menulimits {

inline constexpr std::size_t kMaxPlainConfigs = 128; // the plain list (category pages need not repeat in it)
inline constexpr std::size_t kMaxString = 2048;      // a key, title, value or option
inline constexpr std::size_t kMaxDescription = 1024; // the module's description, a node's description
inline constexpr std::size_t kMaxOptions = 2048;     // the options of all choices of the category pages together
inline constexpr std::size_t kMaxNodes = 512;        // entries of the category pages

/** s cut to at most max bytes at a UTF-8 character boundary, ending with "…" when it was cut. */
inline std::string fit(std::string s, std::size_t max) {
  if (s.size() <= max) return s;
  static constexpr std::string_view kEllipsis = "…";
  std::size_t cut = max >= kEllipsis.size() ? max - kEllipsis.size() : 0;
  while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) cut--;
  s.resize(cut);
  if (cut + kEllipsis.size() <= max) s += kEllipsis;
  return s;
}

/** How many of the options, from the first, fit in one comma separated string of at most max bytes. */
inline std::size_t optionsThatFit(const std::vector<std::string> &options, std::size_t max) {
  std::size_t n = 0, bytes = 0;
  for (const auto &o : options) {
    const std::size_t add = o.size() + (n ? 1 : 0);
    if (bytes + add > max) break;
    bytes += add;
    n++;
  }
  return n;
}

/** The options joined with commas. */
inline std::string join(const std::vector<std::string> &options, std::size_t count) {
  std::string out;
  for (std::size_t i = 0; i < count && i < options.size(); i++) {
    if (i) out += ',';
    out += options[i];
  }
  return out;
}

} // namespace menulimits
