# despeckle

Removes single-frame hot-pixel speckles (fully white, red, or blue) from DV footage
shot with a defective sensor. Works on a folder of PNG frames; the filter core is kept
separate from the I/O so it can later be reused in an OFX plugin for DaVinci Resolve.

Generic denoisers struggle with these specks because suppressing them requires strength
settings that also destroy legitimate grain. This tool instead targets the one property
that distinguishes them: they exist in exactly one frame.

## Build

Requires Visual Studio 2022 (C++ toolset) and CMake. From a normal command prompt:

```
build.cmd
```

Produces `build\Release\despeckle.exe`. No external libraries are installed; PNG I/O uses
the vendored stb headers in `third_party/`.

## Usage

```
despeckle <in_dir> <out_dir> [options]

  --seed N      seed spike threshold        (default 48)
  --stable N    prev/next motion guard      (default 24)
  --grow N      grow spike threshold        (default 20)
  --radius N    max grow radius from seed   (default 4)
  --dilate N    final mask dilation, px     (default 1)
  --white-bg-radius N  box radius for near-white background test (default 10, 0 disables)
  --white-bg-margin N  how far below frame peak still counts as white bg (default 60)
  --mask-dir D  write green-overlay debug PNGs to D
  --first N     firsstableThresht frame to process (1-based, default 1)
  --last N      last frame to process  (default: all)
```

PNGs are processed in sorted filename order, and each output keeps its input filename.
Frames are processed in parallel via OpenMP; one minute of 720x576 footage takes roughly
20 seconds.

### Workflow with ffmpeg

Extract frames (add `-t 60` to limit to the first minute):

```
ffmpeg -i input.avi frames_in\%06d.png
```

Despeckle, writing debug overlays alongside the result:

```
despeckle.exe frames_in frames_out --mask-dir frames_mask
```

Reassemble for viewing:

```
ffmpeg -framerate 25 -i frames_out\%06d.png -c:v libx264 -crf 14 -pix_fmt yuv420p preview.mp4
```

For a lossless comparison in DaVinci, use `-c:v ffv1` with an `.mkv` output instead.

## How it works

For each frame the previous and next frames are loaded, and per pixel:

1. **Temporal spike detection.** A pixel is a candidate when it differs from both
  neighbors by more than `--seed` (max absolute difference across R, G, B) while the two
   neighbors agree with each other within `--stable`. That second condition is the motion
   guard: if prev and next match, the change is a one-frame event rather than something
   moving through the scene.
2. **Color gate.** Candidates must also look like the defect: near-white with all channels
   high, or strongly red- or blue-dominant, and spiked toward that color relative to both
   neighbors. This keeps genuine one-frame highlights intact.
3. **Near-white background suppression.** The white branch of the color gate above is
   skipped wherever the local neighborhood is already close to white. This targets a
   specific false positive: a whiteboard with black text panned by the camera causes
   text edges to sweep across pixels, and a pixel losing/gaining thin dark strokes
   between frames can look exactly like a one-frame white spike with stable neighbors.
   A white speckle is invisible on a white background anyway, so suppressing detection
   there costs nothing visually while removing most of these false positives. "Close to
   white" is decided per pixel from a box average (`--white-bg-radius`) of the trusted
   prev/next content (wide enough to span a text stroke and see the paper around it),
   compared against that frame's own peak brightness minus `--white-bg-margin` — so the
   cutoff tracks each frame's actual exposure instead of a fixed constant. Red/blue
   detection is unaffected. Set `--white-bg-radius 0` to disable this and detect white
   speckles everywhere, including on light backgrounds.
4. **Region grow.** From each seed, 8-connected neighbors that also spike (at the lower
  `--grow` threshold) are absorbed, up to `--radius` steps, then the mask is dilated by
   `--dilate`. White specks stay about a pixel; red and blue ones pick up the surrounding
   smear introduced by 4:2:0 chroma subsampling.
5. **Repair.** Masked pixels are replaced with the average of the previous and next frame.
  The motion guard already established that those two agree here, so the blend is clean
   and no inpainting is needed. The first and last frame of a sequence use their single
   available neighbor for both.

Tuning: lower `--seed` to catch fainter specks, raise `--radius` if colored halos survive
around a repair. If white text/highlights on a light background are still getting
misdetected, raise `--white-bg-margin` (accepts more of the frame as "background") or
`--white-bg-radius` (looks further to decide if you're on that background). Run with
`--mask-dir` and inspect the overlays to see exactly what a setting catches before
committing to it.

DV PAL is interlaced, but a single-field defect is still a one-frame event at frame level,
so frames are processed whole and never deinterlaced or resampled.

Larger one-frame DV macroblock corruptions are deliberately out of scope; the color gate
restricts repairs to white, red, and blue specks.

## Layout

- `src/despeckle_core.h` / `.cpp` - the filter itself: takes three RGB8 buffers plus
parameters, returns the repaired frame and its mask. This is the part that becomes the
OFX render function.
- `src/main.cpp` - CLI, PNG folder I/O, parallelism.
- `third_party/` - stb_image / stb_image_write.



## Next step

Port the core to OFX. The Image Effect API can fetch source frames at other times, which
DaVinci Resolve supports, so `despeckleFrame` can be called unchanged with the images at
`t-1`, `t`, and `t+1`, exposing the thresholds as plugin parameters.