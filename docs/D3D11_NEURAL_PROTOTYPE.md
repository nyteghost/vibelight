# Native D3D11 neural super-resolution proof of concept

An isolated Windows compute prototype, not a production streaming option. Original tiny 9-input, 8-hidden-ReLU, four-phase residual model, trained with a fixed-seed procedural edge/texture generator and 2x box-downsampling. 116 coefficients. No FSRCNNX weights/code, third-party images, datasets or runtimes. Regenerate the header with `node scripts/train_tiny_luma_model.js > app/streaming/video/ffmpeg-renderers/tinylumamodel.h`. Training and held-out samples use different PRNG seeds, but come from the same synthetic distribution.

Held-out 2,048 synthetic patches, mean squared error in normalized luma:
- nearest: 0.00568347
- bilinear: 0.00379485
- tiny neural model: 0.00191969

These results are only a synthetic sanity check; not an image quality benchmark on games or compressed streams. No inference latency claim. Architecture: one compute thread per input pixel, clamped 3x3 neighborhood, four subpixel outputs, no temporal input. The standalone WARP test compares three source fixtures with the CPU reference, including non-multiple-of-eight dimensions and 1x1 edge handling. The GPU test does not validate NV12 interoperability or actual hardware performance.

Do not enable this shader for live streaming yet. Next: benchmark real client GPU, obtain representative licensed training data and held-out content, evaluate temporal stability and output quality, implement bounded 2x texture resource lifetime and NV12 luma/chroma conversion without CPU readback, handle device resets and HDR bypass, and integrate only after verified low overhead. The existing renderer is untouched.
