// A block as the inventory shows it: a small picture of its shape seen from above at an angle. Drawn here, texel by
// texel, so that it needs neither the game's renderer nor the GPU.
#pragma once

#include <functional>
#include <string_view>

#include "assets/Image.h"
#include "render/Shapes.h"
#include "schematic/McStructure.h"

namespace lamium::render {

/** The block in the state the inventory shows it in. */
schematic::BlockSpec iconBlock(std::string_view name);

/** Its shape, turned and joined as there: the front to the lower right, fences with their rails. */
Shape iconShape(const schematic::BlockSpec &block);

/** Whether the game draws the item as the block's flat texture: plants, rails, torches, ladders, panes… */
bool flatIcon(std::string_view name, const Shape &shape);

/** The block's texture for a face; nullptr: it has none, the face is left out. */
using FaceImageFn = std::function<const assets::Image *(TexFace)>;

/** The shape's picture, size x size, straight alpha; empty (0 x 0) when no face of it had a texture. */
assets::Image blockPicture(const Shape &shape, const FaceImageFn &image, int size);

} // namespace lamium::render
