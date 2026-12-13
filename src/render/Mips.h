// Mipmaps for a texture atlas of square tiles, each tile shrunk on its own: no colour of one tile runs into the next
// far away, and cut-out textures (leaves, glass panes, plants) keep as much of their shape as at full size.
#pragma once
#include <cstdint>
#include <vector>

namespace lamium::render {

/**
 * The smaller levels of an RGBA atlas of tile x tile pixel tiles (width and height whole tiles, tile a power of two):
 * level k + 1 has tiles of tile >> (k + 1) pixels, down to one pixel; none when the atlas is not like that. Colours
 * are averaged by their opacity; each tile's opacity is scaled so as many of its pixels reach 0.5 (the alpha test) as
 * at full size (at least one when it shows any).
 */
std::vector<std::vector<std::uint8_t>> atlasMips(const std::vector<std::uint8_t> &rgba, int width, int height,
                                                 int tile);

} // namespace lamium::render
