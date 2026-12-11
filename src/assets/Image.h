// PNG / TGA decoding (stb_image) and raw deflate.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace lamium::assets {

struct Image {
  int width = 0, height = 0;
  std::vector<std::uint8_t> rgba; // width * height * 4
};

/** Decodes a PNG or TGA file into RGBA; nullopt on failure. */
std::optional<Image> decodeImage(std::span<const std::uint8_t> data);

/** Inflates raw deflate data (zip method 8); refuses more than maxSize bytes in or out. */
std::optional<std::vector<std::uint8_t>> inflateRaw(std::span<const std::uint8_t> data, std::uint64_t expectedSize,
                                                    std::uint64_t maxSize = 64u << 20);

/** Inflates raw deflate data of unknown size; nullopt when corrupt or above maxSize bytes out. */
std::optional<std::vector<std::uint8_t>> inflateRawAny(std::span<const std::uint8_t> data,
                                                       std::uint64_t maxSize = 64u << 20);

/** The top square of a texture (animated textures are vertical strips), scaled up without smoothing. */
Image iconFrom(const Image &texture, int size);

/**
 * The top square of a texture averaged down to d x d cells, row by row from the top-left, as 0xAARRGGBB
 * (straight alpha). A cell's colour is the mean of its visible pixels; its alpha is the mean alpha.
 */
std::vector<std::uint32_t> texelGrid(const Image &texture, int d);

} // namespace lamium::assets
