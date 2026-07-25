#pragma once

#include <cstdint>

namespace despeckle {

struct Params {
    // A pixel is a seed when it differs from BOTH temporal neighbors by more
    // than this (max abs difference over R,G,B).
    int seedThresh = 48;
    // Motion guard: prev and next must agree within this, otherwise the
    // change is assumed to be real motion and left alone.
    int stableThresh = 24;
    // Lower spike threshold used when growing the mask around a seed
    // (picks up the chroma halo from 4:2:0 subsampling).
    int growThresh = 20;
    // Maximum chebyshev distance a grown pixel may be from its seed.
    int growRadius = 4;
    // Final binary dilation of the mask, in pixels.
    int dilate = 1;
};

struct FrameStats {
    int seedCount = 0;
    int maskedPixels = 0;
};

// All image buffers are interleaved RGB8 of size width*height*3.
// For the first/last frame of a sequence, pass the single available
// neighbor as both prev and next.
//
// out receives the repaired frame (may not alias cur/prev/next).
// maskOut is optional (pass nullptr to skip); if given it must hold
// width*height bytes and receives 255 for repaired pixels, 0 otherwise.
FrameStats despeckleFrame(const uint8_t* prev, const uint8_t* cur, const uint8_t* next,
                          int width, int height, const Params& params,
                          uint8_t* out, uint8_t* maskOut);

} // namespace despeckle
