// Which picture, and in which colour, a block's face wears in the state it is in.
#pragma once

#include <cstdint>
#include <optional>
#include <utility>

#include "render/Shapes.h"
#include "schematic/McStructure.h"

namespace lamium::render {

/**
 * The place in the list terrain_texture.json has under the face's key, where it has several pictures: a crop's growth,
 * lit, powered, hanging down, the wood of the old doors…; 0, the first, when the state does not tell.
 */
int textureVariant(const schematic::BlockSpec &b, TexFace face);

/** The colour the game gives a grey texture (0xRRGGBB): redstone dust, water (a cauldron's too), melons' and pumpkins' stems. */
std::optional<std::uint32_t> textureTint(const schematic::BlockSpec &b, TexFace face = TexFace::Side);

/**
 * A face that wears another block's picture: the plant in a flower pot (BlockSpec::inside) has its own four sides under
 * the same names, its side, up and down under those no pot has. Which block, and which of its faces; nullopt for others.
 * What is in an item frame is an item, not a block: see blockFaceImage.
 */
std::optional<std::pair<schematic::BlockSpec, TexFace>> pictureInside(const schematic::BlockSpec &b, TexFace face);

/** The dye a block's texture is coloured with (0..15), -1: none. A bed's pictures are made in its colour already. */
int textureDye(const schematic::BlockSpec &b);

} // namespace lamium::render
