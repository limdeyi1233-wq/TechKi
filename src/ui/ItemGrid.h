// What a box holds, drawn the way the game's own screens show items: in their places, a picture and a number each.
#pragma once

#include <string>
#include <vector>

#include "render/Canvas.h"

namespace lamium::ui {

struct GridItem {
  int slot = 0;
  std::string icon; // the picture's id; empty: none, the name is written instead
  std::string name;
  int count = 0;
  float left = -1; // how much of a tool is left (0..1), below 0: it does not wear out, or is unused
  bool glows = false; // enchanted
};

struct ItemGrid {
  std::vector<render::Cmd> cmds;
  float x = 0, y = 0, w = 0, h = 0; // the whole box, on the screen
};

/**
 * Nine to a row, at least three rows, under a title; beside the point touched (above it where there is room, so that
 * the hand does not hide it) and within a screen of W x H.
 */
ItemGrid itemGrid(const std::vector<GridItem> &items, const std::string &title, const std::string &numbers, float W, float H,
                  float atX, float atY);

} // namespace lamium::ui
