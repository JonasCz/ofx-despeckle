#include "despeckle_core.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace despeckle {

namespace {

inline int maxChannelDiff(const uint8_t* a, const uint8_t* b) {
    int d0 = std::abs(int(a[0]) - int(b[0]));
    int d1 = std::abs(int(a[1]) - int(b[1]));
    int d2 = std::abs(int(a[2]) - int(b[2]));
    return std::max(d0, std::max(d1, d2));
}

// The defect is a fully white, red, or blue pixel. Accept a seed only when
// the current pixel looks like one of those AND the spike goes toward that
// color relative to both temporal neighbors.
inline bool colorGate(const uint8_t* cur, const uint8_t* prev, const uint8_t* next) {
    int r = cur[0], g = cur[1], b = cur[2];

    // Near-white: all channels high and brighter than both neighbors.
    if (r > 180 && g > 180 && b > 180) {
        int lumCur = r + g + b;
        int lumPrev = prev[0] + prev[1] + prev[2];
        int lumNext = next[0] + next[1] + next[2];
        if (lumCur > lumPrev && lumCur > lumNext)
            return true;
    }
    // Red-dominant: R well above G and B, and R rose against both neighbors.
    if (r - std::max(g, b) > 40 && r > prev[0] && r > next[0])
        return true;
    // Blue-dominant.
    if (b - std::max(r, g) > 40 && b > prev[2] && b > next[2])
        return true;

    return false;
}

} // namespace

FrameStats despeckleFrame(const uint8_t* prev, const uint8_t* cur, const uint8_t* next,
                          int width, int height, const Params& params,
                          uint8_t* out, uint8_t* maskOut) {
    FrameStats stats;
    const int n = width * height;

    // Per-pixel temporal spike strength (min of diff-to-prev and diff-to-next),
    // gated by the motion guard. 0 means "not a one-frame event here".
    std::vector<uint8_t> spike(n, 0);
    std::vector<uint8_t> mask(n, 0);

    for (int i = 0; i < n; ++i) {
        const uint8_t* p = prev + i * 3;
        const uint8_t* c = cur + i * 3;
        const uint8_t* q = next + i * 3;
        int dPN = maxChannelDiff(p, q);
        if (dPN >= params.stableThresh)
            continue;
        int s = std::min(maxChannelDiff(c, p), maxChannelDiff(c, q));
        spike[i] = uint8_t(std::min(s, 255));
    }

    // Seeds + breadth-first region grow, limited to growRadius steps.
    std::vector<int> queue;
    std::vector<uint8_t> depth(n, 0);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            int i = y * width + x;
            if (spike[i] <= params.seedThresh || mask[i])
                continue;
            if (!colorGate(cur + i * 3, prev + i * 3, next + i * 3))
                continue;
            ++stats.seedCount;
            mask[i] = 255;
            depth[i] = 0;
            queue.push_back(i);
            while (!queue.empty()) {
                int j = queue.back();
                queue.pop_back();
                if (depth[j] >= params.growRadius)
                    continue;
                int jx = j % width, jy = j / width;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        int nx = jx + dx, ny = jy + dy;
                        if (nx < 0 || ny < 0 || nx >= width || ny >= height)
                            continue;
                        int k = ny * width + nx;
                        if (mask[k] || spike[k] <= params.growThresh)
                            continue;
                        mask[k] = 255;
                        depth[k] = uint8_t(depth[j] + 1);
                        queue.push_back(k);
                    }
                }
            }
        }
    }

    // Binary dilation (3x3, iterated).
    if (params.dilate > 0) {
        std::vector<uint8_t> tmp(n);
        for (int it = 0; it < params.dilate; ++it) {
            std::memcpy(tmp.data(), mask.data(), n);
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    if (tmp[y * width + x] != 255)
                        continue;
                    for (int dy = -1; dy <= 1; ++dy) {
                        for (int dx = -1; dx <= 1; ++dx) {
                            int nx = x + dx, ny = y + dy;
                            if (nx < 0 || ny < 0 || nx >= width || ny >= height)
                                continue;
                            mask[ny * width + nx] = 255;
                        }
                    }
                }
            }
        }
    }

    // Repair: blend of prev and next (they agree wherever we detected).
    std::memcpy(out, cur, size_t(n) * 3);
    for (int i = 0; i < n; ++i) {
        if (!mask[i])
            continue;
        ++stats.maskedPixels;
        for (int ch = 0; ch < 3; ++ch)
            out[i * 3 + ch] = uint8_t((int(prev[i * 3 + ch]) + int(next[i * 3 + ch]) + 1) / 2);
    }

    if (maskOut)
        std::memcpy(maskOut, mask.data(), n);

    return stats;
}

} // namespace despeckle
