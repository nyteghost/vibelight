# Experimental GPU upscaling

Settings → Advanced video & decoding → GPU upscaling: Off (default), Quality, Sharp. The setting is saved globally and snapshotted into the next stream. No automatic renderer switch, codec change, bitrate change, host modification or generated frames. Decoder capability probes and calibration stay on the baseline.

- Vulkan/libplacebo: EWA Lanczos or sharp EWA Lanczos for SDR enlargement only.
- Windows D3D11: original single-pass 4:2:0 color conversion with an optional luma cubic reconstruction shader; chroma remains bilinear. Quality uses Catmull–Rom coefficients, Sharp uses a sharper cubic kernel; clamp to the local source range to limit ringing. Only NV12 8-bit SDR enlargement qualifies. 10-bit, HDR, PyroWave, 4:4:4 and other paths retain standard scaling. Source texel coordinates clamp to active video, not decoder padding. Separate 2D and single-slice array-view shader variants preserve the existing copy and direct decoder-texture paths. The renderer logs activation/bypass transitions. The shaders are compiled at renderer setup using the Windows system D3D compiler, with baseline fallback if unavailable.
- No imported neural model, frame interpolation, or DELOS code.

The dedicated Windows shader test compiles both variants and checks their D3D reflection layout and WARP shader creation. It does not establish physical GPU image quality or performance.

Validation: compare identical scenes, codec, source FPS, bitrate and display dimensions with Off/Quality/Sharp. Test 720p→1080p, 1080p→1440p/4K, aspect ratios, padded 1080p NV12, resize, SDR/HDR and unsupported codecs; compare GPU cost, p95/p99 frame timing, image detail and ringing. Turn Off if GPU load or pacing worsens. This is experimental; no claim of hardware performance or neural enhancement until measured. Remove the old developer environment variable; the saved UI setting now controls the experiment.
