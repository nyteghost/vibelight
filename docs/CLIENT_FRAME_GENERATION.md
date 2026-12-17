# Client-side frame generation prototype

Standalone research branch, independent of GPU upscaling. No active-stream change, no default preference, no bundled neural model, and no claim of production frame generation. Uses ordinary D3D11 compute shader model 5.0, not NVIDIA-specific hardware APIs. Driver feature support and throughput must be measured; this is not a promise of compatibility with every GPU.

## Initial policy

Fixed-refresh SDR only, 24–60 source FPS, maximum 1280x720 input, exact refresh match to 2x/3x/4x source cadence. Output phases are 1/2, 1/3 and 2/3, or 1/4, 1/2 and 3/4. Interpolation uses two real source frames, so an initial design budgets one source frame of lookahead (e.g. approximately 16.7 ms at 60 FPS or 33.3 ms at 30 FPS), in addition to processing and display timing; it is not zero-latency extrapolation. Plan rejects missing source IDs, epoch discontinuity, implausible gaps, scene-cut flag, late slots and insufficient time reserve. Never replace or delay a real frame merely to preserve synthetic FPS. This policy is not yet invoked by Pacer.

## GPU experiment

Two passes: bounded bidirectional 8x8 block matching (integer displacement radius 4, sparse 16-pixel SAD) then motion-compensated luma interpolation at a fractional phase. Forward/backward local consistency and error thresholds cause low-confidence blocks to select the nearest original endpoint rather than blend. This is only a local heuristic, not a scene-cut detector, optical flow, disocclusion solver, or learned model. Motion field blocks can produce seams, large motion can fail, and UI/text must be evaluated. The exhaustive search may be too expensive at video resolution; do not ship it without GPU timing and optimization.

The standalone WARP test checks static and translated synthetic patterns and a black-to-white discontinuity, plus all intermediate phases for 2x/3x/4x. It reads back pixels in tests only. No live video, chroma or real-frame presentation is tested. The next gates are bounded GPU resource lifetime, actual decoded NV12 input and chroma handling, global scene-cut detection, motion/performance benchmarks, and integration with BufferedRendererPresenter using separate generated-frame counters. Preserve source frame IDs, source network/drop counters, capture latency and VRR contracts. Never count generated frames as decoded frames or treat planned slots as confirmed display output. Real decoded frames always take priority. No live integration until hardware validation.
