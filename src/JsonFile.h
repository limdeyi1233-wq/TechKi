// Reading and writing TechKi's own .json files (settings, waypoints, shapes).
#pragma once

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <optional>
#include <system_error>

#include <nlohmann/json.hpp>

namespace lamium::jsonfile {

/**
 * The file's object. Nothing when there is none or it cannot be read; the latter (edited by hand, say) is kept as
 * <name>.bad, since the next save writes over it.
 */
inline std::optional<nlohmann::json> read(const std::filesystem::path &file) {
  std::ifstream in(file);
  if (!in) return std::nullopt;
  auto j = nlohmann::json::parse(in, nullptr, false);
  if (!j.is_discarded() && j.is_object()) return j;
  in.close();
  std::error_code ec;
  auto bad = file;
  bad += ".bad";
  std::filesystem::copy_file(file, bad, std::filesystem::copy_options::overwrite_existing, ec);
  return std::nullopt;
}

/** Written beside it first, so that a full disk leaves the old file. */
inline bool write(const std::filesystem::path &file, const nlohmann::json &j) {
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  auto tmp = file;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::trunc);
    if (!out) return false;
    // A file name need not be UTF-8 (an archive with GBK names): written with � for the odd bytes, not thrown over.
    out << j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
    if (!out.flush()) return false;
  }
  std::filesystem::rename(tmp, file, ec);
  return !ec;
}

/** o[key], or the fallback when it is missing or another kind of value. */
template <class T> T get(const nlohmann::json &o, const char *key, const T &fallback) {
  if (!o.is_object()) return fallback;
  const auto it = o.find(key);
  if (it == o.end()) return fallback;
  try {
    return it->get<T>();
  } catch (const nlohmann::json::exception &) {
    return fallback;
  }
}

/** A block coordinate: within the world, whatever the file says (edited by hand, say), so sums of them stay numbers. */
inline int coordinate(const nlohmann::json &o, const char *key, int fallback) {
  return std::clamp(get(o, key, fallback), -30'000'000, 30'000'000);
}

} // namespace lamium::jsonfile
