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

    // A white speckle is invisible against an already-white background, and
    // that's exactly where a panning camera makes text edges misfire as
    // "spikes toward white" against stable neighbors. To avoid that, the
    // white (not red/blue) branch of the color gate is skipped wherever the
    // local neighborhood is already near-white. "Near-white" is decided per
    // frame, not with a fixed constant: it's the frame's own brightest
    // large-area level (from the trusted prev/next average, box-averaged
    // over whiteBgRadius) minus whiteBgMargin. That keeps the cutoff correct
    // as exposure drifts across a video instead of needing to be re-tuned.
    // Set whiteBgRadius to 0 to disable this and restore old behavior.
    int whiteBgRadius = 10;
    // How far below the frame's peak brightness still counts as "near
    // white" background for the purpose of suppressing white-spike seeds.
    int whiteBgMargin = 60;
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
