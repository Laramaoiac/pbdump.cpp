#include "cgbi.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "miniz.h"

namespace pb {
namespace {

constexpr uint8_t kPngSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};

uint32_t read_be32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

uint8_t paeth_predictor(int a, int b, int c) {
    int p = a + b - c;
    int pa = std::abs(p - a);
    int pb = std::abs(p - b);
    int pc = std::abs(p - c);
    if (pa <= pb && pa <= pc) return uint8_t(a);
    if (pb <= pc) return uint8_t(b);
    return uint8_t(c);
}

}  // namespace

std::vector<uint8_t> encode_rgba_png(const uint8_t* rgba, int width, int height) {
    if (!rgba || width <= 0 || height <= 0) return {};
    size_t png_len = 0;
    void* mem = tdefl_write_image_to_png_file_in_memory_ex(rgba, width, height, 4, &png_len, 6, MZ_FALSE);
    if (!mem || png_len == 0) return {};
    std::vector<uint8_t> out(static_cast<const uint8_t*>(mem), static_cast<const uint8_t*>(mem) + png_len);
    mz_free(mem);
    return out;
}

bool is_apple_cgbi_png(const std::vector<uint8_t>& data) {
    if (data.size() < 24 || std::memcmp(data.data(), kPngSig, 8) != 0) return false;
    return std::memcmp(data.data() + 12, "CgBI", 4) == 0;
}

bool uncrush_apple_png(const std::vector<uint8_t>& input, std::vector<uint8_t>& out_png) {
    if (input.size() < 24 || std::memcmp(input.data(), kPngSig, 8) != 0) return false;

    bool has_cgbi = false;
    int width = 0, height = 0;
    uint8_t bit_depth = 0, color_type = 0, interlace = 0;
    std::vector<uint8_t> idat;

    size_t p = 8;
    while (p + 12 <= input.size()) {
        uint32_t len = read_be32(input.data() + p);
        const uint8_t* type = input.data() + p + 4;
        if (p + 12 + len > input.size()) return false;
        const uint8_t* payload = input.data() + p + 8;

        if (std::memcmp(type, "CgBI", 4) == 0) {
            has_cgbi = true;
        } else if (std::memcmp(type, "IHDR", 4) == 0 && len >= 13) {
            width = int(read_be32(payload));
            height = int(read_be32(payload + 4));
            bit_depth = payload[8];
            color_type = payload[9];
            interlace = payload[12];
        } else if (std::memcmp(type, "IDAT", 4) == 0) {
            idat.insert(idat.end(), payload, payload + len);
        } else if (std::memcmp(type, "IEND", 4) == 0) {
            break;
        }
        p += 12 + len;
    }

    if (!has_cgbi) {
        out_png = input;
        return true;
    }
    if (width <= 0 || height <= 0 || bit_depth != 8 || interlace != 0) return false;
    int ch = 0;
    if (color_type == 6) ch = 4;      // BGRA premultiplied
    else if (color_type == 2) ch = 3; // BGR
    else if (color_type == 4) ch = 2; // GA
    else if (color_type == 0) ch = 1; // Gray
    else return false;

    size_t raw_len = 0;
    // CgBI stores a raw deflate stream (no zlib header, no Adler32).
    void* raw_ptr = tinfl_decompress_mem_to_heap(idat.data(), idat.size(), &raw_len, 0);
    if (!raw_ptr) {
        // Fallback: try zlib header in case a hybrid file was tagged CgBI.
        raw_ptr = tinfl_decompress_mem_to_heap(idat.data(), idat.size(), &raw_len, TINFL_FLAG_PARSE_ZLIB_HEADER);
    }
    if (!raw_ptr) return false;

    const size_t row_bytes = size_t(width) * ch;
    const size_t expected = (row_bytes + 1) * size_t(height);
    if (raw_len < expected) {
        mz_free(raw_ptr);
        return false;
    }

    const uint8_t* raw = static_cast<const uint8_t*>(raw_ptr);
    std::vector<uint8_t> recon(row_bytes * size_t(height), 0);
    std::vector<uint8_t> rgba(size_t(width) * size_t(height) * 4, 255);

    for (int y = 0; y < height; ++y) {
        const uint8_t* src_row = raw + size_t(y) * (row_bytes + 1);
        uint8_t filter = src_row[0];
        const uint8_t* in = src_row + 1;
        uint8_t* out = recon.data() + size_t(y) * row_bytes;
        const uint8_t* prev = y > 0 ? recon.data() + size_t(y - 1) * row_bytes : nullptr;

        for (size_t i = 0; i < row_bytes; ++i) {
            uint8_t a = i >= size_t(ch) ? out[i - ch] : 0;
            uint8_t b = prev ? prev[i] : 0;
            uint8_t c = (prev && i >= size_t(ch)) ? prev[i - ch] : 0;
            uint8_t val = in[i];
            switch (filter) {
                case 0: break;
                case 1: val = uint8_t(val + a); break;
                case 2: val = uint8_t(val + b); break;
                case 3: val = uint8_t(val + ((int(a) + int(b)) >> 1)); break;
                case 4: val = uint8_t(val + paeth_predictor(a, b, c)); break;
                default: break;
            }
            out[i] = val;
        }

        uint8_t* dst = rgba.data() + size_t(y) * size_t(width) * 4;
        for (int x = 0; x < width; ++x) {
            const uint8_t* px = out + size_t(x) * ch;
            uint8_t R = 0, G = 0, B = 0, A = 255;
            if (ch == 4) {
                B = px[0]; G = px[1]; R = px[2]; A = px[3];
                if (A > 0 && A < 255) {
                    R = uint8_t(std::min(255, (int(R) * 255 + int(A) / 2) / int(A)));
                    G = uint8_t(std::min(255, (int(G) * 255 + int(A) / 2) / int(A)));
                    B = uint8_t(std::min(255, (int(B) * 255 + int(A) / 2) / int(A)));
                } else if (A == 0) {
                    R = G = B = 0;
                }
            } else if (ch == 3) {
                B = px[0]; G = px[1]; R = px[2];
            } else if (ch == 2) {
                R = G = B = px[0]; A = px[1];
            } else {
                R = G = B = px[0];
            }
            dst[x * 4 + 0] = R;
            dst[x * 4 + 1] = G;
            dst[x * 4 + 2] = B;
            dst[x * 4 + 3] = A;
        }
    }

    mz_free(raw_ptr);
    out_png = encode_rgba_png(rgba.data(), width, height);
    return !out_png.empty();
}

}  // namespace pb
