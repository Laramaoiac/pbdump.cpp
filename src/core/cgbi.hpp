// PNG encoding helper and Apple CgBI PNG uncrusher.
// Standard PNGs are returned unchanged; Apple CgBI PNGs (raw deflate, premultiplied BGRA)
// are decoded into straight RGBA8888 and re-encoded as standard IHDR PNGs.
#pragma once
#include <cstdint>
#include <vector>

namespace pb {

// Encodes straight RGBA8888 pixels into a standard PNG byte buffer.
std::vector<uint8_t> encode_rgba_png(const uint8_t* rgba, int width, int height);

// Converts a PNG buffer into standard RGBA PNG bytes if it contains an Apple CgBI chunk.
// Returns true on success (including passthrough for already-standard PNGs).
bool uncrush_apple_png(const std::vector<uint8_t>& input, std::vector<uint8_t>& out_png);

// Returns true if the buffer starts with the PNG signature and contains a CgBI chunk.
bool is_apple_cgbi_png(const std::vector<uint8_t>& data);

}  // namespace pb
