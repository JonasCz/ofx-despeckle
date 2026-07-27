// despeckle: removes single-frame white/red/blue hot-pixel speckles from a
// folder of PNG frames by temporal spike detection and prev/next blending.

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image.h"
#include "stb_image_write.h"

#include "despeckle_core.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> rgb;
    bool ok() const { return !rgb.empty(); }
};

Image loadPng(const fs::path& path) {
    Image img;
    int comp = 0;
    unsigned char* data = stbi_load(path.string().c_str(), &img.w, &img.h, &comp, 3);
    if (data) {
        img.rgb.assign(data, data + size_t(img.w) * img.h * 3);
        stbi_image_free(data);
    }
    return img;
}

void usage() {
    std::fprintf(stderr,
        "Usage: despeckle <in_dir> <out_dir> [options]\n"
        "  --seed N      seed spike threshold        (default 48)\n"
        "  --stable N    prev/next motion guard      (default 24)\n"
        "  --grow N      grow spike threshold        (default 20)\n"
        "  --radius N    max grow radius from seed   (default 4)\n"
        "  --dilate N    final mask dilation, px     (default 1)\n"
        "  --white-bg-radius N  box radius for near-white background test (default 10, 0 disables)\n"
        "  --white-bg-margin N  how far below frame peak still counts as white bg (default 60)\n"
        "  --mask-dir D  write green-overlay debug PNGs to D\n"
        "  --first N     first frame to process (1-based, default 1)\n"
        "  --last N      last frame to process  (default: all)\n");
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        usage();
        return 1;
    }
    fs::path inDir = argv[1];
    fs::path outDir = argv[2];
    fs::path maskDir;
    despeckle::Params params;
    int firstFrame = 1, lastFrame = 0;

    for (int i = 3; i < argc; ++i) {
        std::string a = argv[i];
        auto intArg = [&](int& dst) {
            if (i + 1 >= argc) { usage(); std::exit(1); }
            dst = std::atoi(argv[++i]);
        };
        if (a == "--seed") intArg(params.seedThresh);
        else if (a == "--stable") intArg(params.stableThresh);
        else if (a == "--grow") intArg(params.growThresh);
        else if (a == "--radius") intArg(params.growRadius);
        else if (a == "--dilate") intArg(params.dilate);
        else if (a == "--white-bg-radius") intArg(params.whiteBgRadius);
        else if (a == "--white-bg-margin") intArg(params.whiteBgMargin);
        else if (a == "--first") intArg(firstFrame);
        else if (a == "--last") intArg(lastFrame);
        else if (a == "--mask-dir") {
            if (i + 1 >= argc) { usage(); return 1; }
            maskDir = argv[++i];
        } else {
            std::fprintf(stderr, "Unknown option: %s\n", a.c_str());
            usage();
            return 1;
        }
    }

    if (!fs::is_directory(inDir)) {
        std::fprintf(stderr, "Input directory not found: %s\n", inDir.string().c_str());
        return 1;
    }

    std::vector<fs::path> files;
    for (const auto& e : fs::directory_iterator(inDir)) {
        if (e.is_regular_file()) {
            std::string ext = e.path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
            if (ext == ".png")
                files.push_back(e.path());
        }
    }
    std::sort(files.begin(), files.end());
    const int total = int(files.size());
    if (total == 0) {
        std::fprintf(stderr, "No PNG files in %s\n", inDir.string().c_str());
        return 1;
    }

    int lo = std::max(1, firstFrame) - 1;
    int hi = (lastFrame > 0 ? std::min(lastFrame, total) : total) - 1;
    if (lo > hi) {
        std::fprintf(stderr, "Empty frame range.\n");
        return 1;
    }

    fs::create_directories(outDir);
    if (!maskDir.empty())
        fs::create_directories(maskDir);

    std::printf("despeckle: %d frames (%d..%d of %d), seed=%d stable=%d grow=%d radius=%d dilate=%d "
                "white-bg-radius=%d white-bg-margin=%d\n",
                hi - lo + 1, lo + 1, hi + 1, total,
                params.seedThresh, params.stableThresh, params.growThresh,
                params.growRadius, params.dilate,
                params.whiteBgRadius, params.whiteBgMargin);

    std::vector<despeckle::FrameStats> stats(static_cast<size_t>(total));
    std::vector<uint8_t> failed(static_cast<size_t>(total), 0);

    const auto startTime = std::chrono::steady_clock::now();

#pragma omp parallel for schedule(dynamic)
    for (int idx = lo; idx <= hi; ++idx) {
        // Edge frames use their single neighbor as both prev and next.
        int prevIdx = std::max(idx - 1, 0);
        int nextIdx = std::min(idx + 1, total - 1);

        Image cur = loadPng(files[idx]);
        Image prev = (prevIdx == idx) ? cur : loadPng(files[prevIdx]);
        Image next = (nextIdx == idx) ? cur : loadPng(files[nextIdx]);

        if (!cur.ok() || !prev.ok() || !next.ok() ||
            prev.w != cur.w || prev.h != cur.h || next.w != cur.w || next.h != cur.h) {
            failed[idx] = 1;
            continue;
        }

        std::vector<uint8_t> out(cur.rgb.size());
        std::vector<uint8_t> mask(size_t(cur.w) * cur.h);
        stats[idx] = despeckle::despeckleFrame(prev.rgb.data(), cur.rgb.data(), next.rgb.data(),
                                               cur.w, cur.h, params, out.data(), mask.data());

        fs::path outPath = outDir / files[idx].filename();
        if (!stbi_write_png(outPath.string().c_str(), cur.w, cur.h, 3, out.data(), cur.w * 3))
            failed[idx] = 1;

        if (!maskDir.empty()) {
            // Original frame with detected pixels painted green (green is
            // visible against white/red/blue defects).
            std::vector<uint8_t> overlay = cur.rgb;
            for (size_t i = 0; i < mask.size(); ++i) {
                if (mask[i]) {
                    overlay[i * 3 + 0] = 0;
                    overlay[i * 3 + 1] = 255;
                    overlay[i * 3 + 2] = 0;
                }
            }
            fs::path maskPath = maskDir / files[idx].filename();
            stbi_write_png(maskPath.string().c_str(), cur.w, cur.h, 3, overlay.data(), cur.w * 3);
        }
    }

    const auto endTime = std::chrono::steady_clock::now();
    const double elapsedSeconds = std::chrono::duration<double>(endTime - startTime).count();

    long long totalSeeds = 0, totalMasked = 0;
    int framesWithHits = 0, failures = 0;
    for (int idx = lo; idx <= hi; ++idx) {
        if (failed[idx]) {
            std::fprintf(stderr, "FAILED: %s\n", files[idx].filename().string().c_str());
            ++failures;
            continue;
        }
        if (stats[idx].seedCount > 0) {
            std::printf("%s: %d speckles, %d px repaired\n",
                        files[idx].filename().string().c_str(),
                        stats[idx].seedCount, stats[idx].maskedPixels);
            ++framesWithHits;
        }
        totalSeeds += stats[idx].seedCount;
        totalMasked += stats[idx].maskedPixels;
    }
    std::printf("Done: %lld speckles across %d/%d frames, %lld px repaired total.\n",
                totalSeeds, framesWithHits, hi - lo + 1, totalMasked);

    const int processedFrames = hi - lo + 1;
    const double avgFps = elapsedSeconds > 0.0 ? processedFrames / elapsedSeconds : 0.0;
    std::printf("Average FPS: %.2f (%d frames in %.2fs)\n", avgFps, processedFrames, elapsedSeconds);

    return failures ? 2 : 0;
}
