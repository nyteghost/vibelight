# Experimental GPU upscaling

This is a first, opt-in quality experiment inspired by DELOS's image enhancement features, not a port of Pearl or neural model weights. It uses the existing libplacebo Vulkan renderer's EWA Lanczos and sharp EWA Lanczos filters. It is disabled by default, applies only when SDR video is actually enlarged, and does not change renderer selection, HDR handling, capture, encoder bitrate, or GPU-copy architecture. D3D11/Metal/other renderer paths are unchanged.

For a controlled development session, set VIBELIGHT_EXPERIMENTAL_UPSCALER=1 (quality) or 2 (sharp) in the launching process environment. Unset it to return to the baseline; restart the process to switch. This does not add a production setting yet. Do not use it for unattended streams until tested.

A/B test the same moving scene, codec, resolution, source FPS, network bitrate, and output dimensions with the baseline and both filters. Compare image detail, ringing, GPU preparation, present timing, p95/p99 frame times and network/pacer drops. Verify that 1:1, downscaled and HDR streams use the baseline. Test the actual Windows and Linux graphics drivers; no performance guarantee. If image quality, timing or stability worsens, keep the default disabled. No frame interpolation or neural inference is implemented here.

Next steps: D3D11 shader pipeline with opt-in per-session control and GPU timestamp measurement; inspect the current libplacebo dependency's supported interpolation API and establish latency limits before attempting frame generation; audit licenses and provenance of any third-party neural weights/shaders before importing. See [DELOS graphics architecture](https://github.com/DELOS-STREAM/DELOS-linux/blob/main/linux-desktop/package/linux/GRAPHICS_ARCHITECTURE.md).
