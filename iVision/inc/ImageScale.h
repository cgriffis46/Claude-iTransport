#pragma once
#include <cstdint>
#include "VisionTypes.h"

namespace vision {

// Where placeScaled() put the image in the frame.
struct Placement {
    uint16_t x = 0, y = 0;   // top-left corner in the frame
    uint16_t w = 0, h = 0;   // the scaled image's size
};

// Scales `src` by scalePermille/1000 (area resampling: each frame pixel is
// the mean of the source area it covers, in exact integer arithmetic, so a
// downscale blurs as a lens and a sensor's pixels would, and an upscale is
// a blocky enlargement) and centres it in a dw x dh frame filled with
// `fill`. For the decode bench: what a code of a given size looks like to a
// camera of a given resolution (the Coral Dev Board Micro's 324 x 324).
//
// False, with the frame untouched, when the source isn't valid, the scale
// is 0, or the scaled image is empty or doesn't fit the frame. dst is
// dw x dh bytes, packed rows. No allocation.
bool placeScaled(const GrayImage& src, uint32_t scalePermille, uint8_t* dst, uint16_t dw, uint16_t dh,
                 uint8_t fill, Placement* where = nullptr);

// The scaled size placeScaled() would use: round(n * scalePermille / 1000).
uint32_t scaledSize(uint32_t n, uint32_t scalePermille);

}  // namespace vision
