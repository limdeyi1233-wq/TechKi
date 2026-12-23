#include "ui/ItemGrid.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

#include "ui/Panel.h"

namespace lamium::ui {

namespace {

using render::Cmd;
using render::CmdType;

constexpr int kColumns = 9, kMinRows = 3, kMaxRows = 6;
constexpr float kEdge = 8; // from the screen's edge
constexpr std::uint32_t kBack = 0xF0181320, kFrame = 0xFF5B3F9E, kCell = 0xFF35303F, kGlow = 0xFF4C3580, kWhite = 0xFFFFFFFF,
                        kGrey = 0xFFB0B0B0, kShadow = 0xFF20202A;

Cmd rect(CmdType type, float x, float y, float w, float h, std::uint32_t color, float radius, float size = 0) {
  Cmd c;
  c.type = type;
  c.x = x, c.y = y, c.w = w, c.h = h, c.x3 = radius;
  c.color = color;
  c.size = size;
  return c;
}

Cmd label(float x, float y, std::string text, std::uint32_t color, float size) {
  Cmd c;
  c.type = CmdType::Text;
  c.x = x, c.y = y;
  c.text = std::move(text);
  c.color = color;
  c.size = size;
  return c;
}

/** Green while a tool is new, over yellow to red when it is nearly gone. */
std::uint32_t wearColor(float left) {
  const auto part = [](float v) { return std::uint32_t(std::clamp(v, 0.0f, 1.0f) * 255); };
  return 0xFF000000 | part(2 - 2 * left) << 16 | part(2 * left) << 8;
}

} // namespace

ItemGrid itemGrid(const std::vector<GridItem> &items, const std::string &title, const std::string &numbers, float W, float H,
                  float atX, float atY) {
  int rows = kMinRows;
  for (const auto &item : items) rows = std::clamp(item.slot / kColumns + 1, rows, kMaxRows);
  float cell = std::clamp(std::min(W / 20, H / 11), 44.0f, 120.0f);
  cell = std::min({cell, (W - 2 * kEdge) / (kColumns + 0.3f), (H - 2 * kEdge) / (float(rows) + 0.75f)});
  const float pad = cell * 0.15f, titleSize = cell * 0.3f, head = titleSize * 1.5f;

  ItemGrid g;
  g.w = kColumns * cell + 2 * pad;
  g.h = float(rows) * cell + 2 * pad + head;
  const float gap = cell * 0.75f;
  g.x = std::clamp(atX - g.w / 2, kEdge, std::max(kEdge, W - g.w - kEdge));
  if (atY - gap - g.h >= kEdge) {
    g.y = atY - gap - g.h;
  } else if (atY + gap + g.h <= H - kEdge) {
    g.y = atY + gap;
  } else { // neither above nor below: beside it
    g.y = std::clamp(atY - g.h / 2, kEdge, std::max(kEdge, H - g.h - kEdge));
    const float left = atX - gap - g.w, right = atX + gap;
    g.x = right + g.w <= W - kEdge ? right : std::max(kEdge, left);
  }

  g.cmds.reserve(std::size_t(rows * kColumns) * 5 + 8);
  g.cmds.push_back(rect(CmdType::RectFilled, g.x, g.y, g.w, g.h, kBack, cell * 0.12f));
  g.cmds.push_back(rect(CmdType::Rect, g.x, g.y, g.w, g.h, kFrame, cell * 0.12f, std::max(2.0f, cell * 0.03f)));
  const float base = g.y + pad + titleSize * 0.95f, right = g.x + g.w - pad;
  const float room = right - textWidth(numbers, titleSize) - titleSize - (g.x + pad);
  const auto lines = wrapText(title, titleSize, std::max(room, titleSize * 3), 1);
  g.cmds.push_back(label(g.x + pad, base, lines.empty() ? title : lines.front(), kWhite, titleSize));
  g.cmds.push_back(label(right - textWidth(numbers, titleSize), base, numbers, kGrey, titleSize));

  const float left = g.x + pad, top = g.y + pad + head, inset = std::max(1.0f, cell * 0.03f);
  std::vector<const GridItem *> at(std::size_t(rows * kColumns), nullptr);
  for (const auto &item : items)
    if (item.slot >= 0 && std::size_t(item.slot) < at.size()) at[std::size_t(item.slot)] = &item;
  for (std::size_t i = 0; i < at.size(); i++) {
    const auto *item = at[i];
    const float x = left + float(int(i) % kColumns) * cell, y = top + float(int(i) / kColumns) * cell;
    g.cmds.push_back(rect(CmdType::RectFilled, x + inset, y + inset, cell - 2 * inset, cell - 2 * inset,
                          item && item->glows ? kGlow : kCell, cell * 0.06f));
    if (!item) continue;
    if (!item->icon.empty()) {
      auto c = rect(CmdType::Image, x + cell * 0.1f, y + cell * 0.08f, cell * 0.8f, cell * 0.8f, kWhite, 0);
      c.imageId = item->icon;
      g.cmds.push_back(std::move(c));
    } else {
      const float size = cell * 0.23f;
      float line = y + inset + size * 1.1f;
      for (auto &part : wrapText(item->name, size, cell - 4 * inset, item->count > 1 ? 2 : 3)) {
        g.cmds.push_back(label(x + 2 * inset, line, std::move(part), kWhite, size));
        line += size * 1.1f;
      }
    }
    if (item->left >= 0) {
      const float full = cell * 0.7f, bar = std::max(2.0f, cell * 0.05f), bx = x + cell * 0.15f, by = y + cell * 0.84f;
      g.cmds.push_back(rect(CmdType::RectFilled, bx, by, full, bar * 1.8f, 0xFF000000, 0));
      if (const float rest = full * std::clamp(item->left, 0.0f, 1.0f); rest > 0.5f)
        g.cmds.push_back(rect(CmdType::RectFilled, bx, by, rest, bar, wearColor(item->left), 0));
    }
    if (item->count > 1) {
      const float size = cell * 0.36f, drop = std::max(1.0f, cell * 0.03f);
      const auto n = std::to_string(item->count);
      const float nx = x + cell - 2 * inset - drop - textWidth(n, size), ny = y + cell - 2 * inset - drop - size * 0.08f;
      g.cmds.push_back(label(nx + drop, ny + drop, n, kShadow, size));
      g.cmds.push_back(label(nx, ny, n, kWhite, size));
    }
  }
  return g;
}

} // namespace lamium::ui
