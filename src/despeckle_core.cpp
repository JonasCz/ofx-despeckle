#include "despeckle_core.h"

#include <algorithm>
#include <cstring>
#include <memory>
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
//
// suppressWhite is set when the pixel sits in a region that's already
// near-white in the trusted prev/next content (see whiteBgRadius/Margin in
// despeckle_core.h): a white speckle there wouldn't be visible anyway, and
// that's precisely where panning text edges misfire, so the white branch is
// skipped. Red/blue checks are unaffected since those false positives don't
// occur on a whiteboard.
inline bool colorGate(const uint8_t* cur, const uint8_t* prev, const uint8_t* next,
                       bool suppressWhite) {
    int r = cur[0], g = cur[1], b = cur[2];

    // Near-white: all channels high and brighter than both neighbors.
    if (!suppressWhite && r > 180 && g > 180 && b > 180) {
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

// Summed-area table over a single-channel 0..255 field, for O(1) box-average
// queries. Used to estimate local "how bright/white is this neighborhood"
// from the trusted prev/next content.
class IntegralImage {
public:
    IntegralImage(const std::vector<int>& field, int width, int height)
        : width_(width), height_(height), sum_(size_t(width + 1) * (height + 1), 0) {
        for (int y = 0; y < height; ++y) {
            int64_t rowSum = 0;
            for (int x = 0; x < width; ++x) {
                rowSum += field[size_t(y) * width + x];
                sum_[size_t(y + 1) * (width + 1) + (x + 1)] = sum_[size_t(y) * (width + 1) + (x + 1)] + rowSum;
            }
        }
    }

    // Average value over the (2r+1)x(2r+1) box centered at (x,y), clamped
    // to image bounds.
    int boxAverage(int x, int y, int r) const {
        int x0 = std::max(0, x - r), x1 = std::min(width_, x + r + 1);
        int y0 = std::max(0, y - r), y1 = std::min(height_, y + r + 1);
        int64_t total = sum_[size_t(y1) * (width_ + 1) + x1] - sum_[size_t(y0) * (width_ + 1) + x1] -
                        sum_[size_t(y1) * (width_ + 1) + x0] + sum_[size_t(y0) * (width_ + 1) + x0];
        int64_t area = int64_t(x1 - x0) * (y1 - y0);
        return area > 0 ? int(total / area) : 0;
    }

private:
    int width_, height_;
    std::vector<int64_t> sum_;
};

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

    // Local background brightness (from the trusted prev/next average),
    // used to tell whether a candidate sits on top of an already-white
    // area. whiteFloor is the frame's own peak brightness minus the
    // configured margin, so it tracks exposure instead of a fixed constant.
    std::unique_ptr<IntegralImage> bgIntegral;
    int whiteFloor = 256; // unreachable by an 8-bit average -> feature off
    if (params.whiteBgRadius > 0) {
        std::vector<int> bgGrey(n);
        for (int i = 0; i < n; ++i) {
            const uint8_t* p = prev + i * 3;
            const uint8_t* q = next + i * 3;
            bgGrey[i] = (int(p[0]) + p[1] + p[2] + q[0] + q[1] + q[2]) / 6;
        }
        bgIntegral.reset(new IntegralImage(bgGrey, width, height));
        // Peak of the box-averaged field, i.e. the brightest sizeable flat
        // area in the frame (the whiteboard, typically) rather than a
        // single stray bright pixel like a specular highlight.
        int peak = 0;
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
                peak = std::max(peak, bgIntegral->boxAverage(x, y, params.whiteBgRadius));
        whiteFloor = std::max(0, peak - params.whiteBgMargin);
    }

    // Seeds + breadth-first region grow, limited to growRadius steps.
    std::vector<int> queue;
    std::vector<uint8_t> depth(n, 0);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            int i = y * width + x;
            if (spike[i] <= params.seedThresh || mask[i])
                continue;
            bool suppressWhite = bgIntegral && bgIntegral->boxAverage(x, y, params.whiteBgRadius) >= whiteFloor;
            if (!colorGate(cur + i * 3, prev + i * 3, next + i * 3, suppressWhite))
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
