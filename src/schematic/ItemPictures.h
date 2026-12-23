// Which picture of the resource packs an item is drawn with: its name in item_texture.json and the place in the list
// there. Most items' pictures are named by the game's code, not by any file (ItemPictures.inc is read from there).
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace lamium::schematic {

struct ItemPicture {
  std::string key; // in item_texture.json
  int index = 0;   // which of its textures
  bool operator==(const ItemPicture &) const = default;
};

/**
 * What to look for in item_texture.json for an item ("minecraft:diamond_sword"), best first; the damage value tells
 * potions, arrows and beds apart. Empty for no item. An item none of whose names is there is drawn as its block.
 */
std::vector<ItemPicture> itemPictures(std::string_view item, int damage = 0);

/** How much wear an item takes before it breaks (tools, armour); 0: it does not wear. */
int itemDurability(std::string_view item);

} // namespace lamium::schematic
