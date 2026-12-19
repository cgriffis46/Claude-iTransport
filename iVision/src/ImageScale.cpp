#include "ImageScale.h"
#include <cstring>

namespace vision {

uint32_t scaledSize(uint32_t n, uint32_t scalePermille) {
    return static_cast<uint32_t>((static_cast<uint64_t>(n) * scalePermille + 500) / 1000);
}

namespace {
// Overlap of [a0, a1) and [b0, b1).
inline uint64_t overlap(uint64_t a0, uint64_t a1, uint64_t b0, uint64_t b1) {
    const uint64_t lo = a0 > b0 ? a0 : b0;
    const uint64_t hi = a1 < b1 ? a1 : b1;
    return hi > lo ? hi - lo : 0;
}
}  // namespace

bool placeScaled(const GrayImage& src, uint32_t scalePermille, uint8_t* dst, uint16_t dw, uint16_t dh,
                 uint8_t fill, Placement* where) {
    if (!src.valid() || dst == nullptr || scalePermille == 0 || dw == 0 || dh == 0) return false;
    const uint32_t sw = scaledSize(src.width, scalePermille);
    const uint32_t sh = scaledSize(src.height, scalePermille);
    if (sw == 0 || sh == 0 || sw > dw || sh > dh) return false;

    std::memset(dst, fill, static_cast<size_t>(dw) * dh);
    const uint16_t ox = static_cast<uint16_t>((dw - sw) / 2);
    const uint16_t oy = static_cast<uint16_t>((dh - sh) / 2);

    // In units where a source pixel is sw (across) by sh (down) long and a
    // scaled pixel src.width by src.height: both span the same whole.
    const uint64_t W = src.width, H = src.height;
    const uint64_t area = W * H;
    for (uint32_t y = 0; y < sh; ++y) {
        const uint64_t y0 = y * H, y1 = y0 + H;
        const uint32_t ry0 = static_cast<uint32_t>(y0 / sh);
        const uint32_t ry1 = static_cast<uint32_t>((y1 + sh - 1) / sh);   // exclusive
        uint8_t*       out = dst + static_cast<size_t>(oy + y) * dw + ox;
        for (uint32_t x = 0; x < sw; ++x) {
            const uint64_t x0 = x * W, x1 = x0 + W;
            const uint32_t rx0 = static_cast<uint32_t>(x0 / sw);
            const uint32_t rx1 = static_cast<uint32_t>((x1 + sw - 1) / sw);
            uint64_t       sum = 0;
            for (uint32_t r = ry0; r < ry1 && r < src.height; ++r) {
                const uint64_t wy = overlap(y0, y1, uint64_t(r) * sh, uint64_t(r + 1) * sh);
                if (wy == 0) continue;
                const uint8_t* row = src.data + static_cast<size_t>(r) * src.stride;
                uint64_t       rowSum = 0;
                for (uint32_t c = rx0; c < rx1 && c < src.width; ++c) {
                    rowSum += overlap(x0, x1, uint64_t(c) * sw, uint64_t(c + 1) * sw) * row[c];
                }
                sum += rowSum * wy;
            }
            out[x] = static_cast<uint8_t>((sum + area / 2) / area);
        }
    }
    if (where != nullptr) {
        where->x = ox;
        where->y = oy;
        where->w = static_cast<uint16_t>(sw);
        where->h = static_cast<uint16_t>(sh);
    }
    return true;
}

}  // namespace vision
