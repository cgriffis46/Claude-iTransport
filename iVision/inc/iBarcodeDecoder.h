#pragma once
#include <cstddef>
#include "VisionTypes.h"

namespace vision {

// Finds and decodes barcodes in one grey image. Implemented by
// ZXingDecoder (zxing/, on the CPU). A Hailo stage that finds barcodes
// in a wide view and hands crops to another decoder (phase 2) is a
// decorator of this same interface.
//
// decode() runs to the end in the caller's thread (it is CPU work, not
// I/O): call it from a thread that may take tens of ms, never from a
// camera's completion callback.
class iBarcodeDecoder {
public:
    virtual ~iBarcodeDecoder() = default;

    // Up to max barcodes found in img, written to out[0..n). Returns n.
    virtual size_t decode(const GrayImage& img, BarcodeRead* out, size_t max) = 0;
};

}  // namespace vision
