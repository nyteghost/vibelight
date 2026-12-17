// SPDX-License-Identifier: GPL-3.0-or-later
// Original deterministic test workload, not a trained super-resolution model.
#include <libplacebo/vulkan.h>
#include <libplacebo/renderer.h>
#include <libplacebo/shaders/custom.h>
#include <libplacebo/filters.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char fixture[] =
    "//!HOOK MAIN\n"
    "//!BIND HOOKED\n"
    "//!WIDTH HOOKED.w 2 *\n"
    "//!HEIGHT HOOKED.h 2 *\n"
    "//!DESC Vibelight deterministic 2x test\n"
    "vec4 hook() {\n"
    "    vec4 p = HOOKED_tex(HOOKED_pos);\n"
    "    return vec4(max(p.rgb * 0.5, vec3(0.0)), p.a);\n"
    "}\n";

static int near_rgb(const uint8_t *data, int expected)
{
    for (int i = 0; i < 16 * 16; i++)
        for (int c = 0; c < 3; c++)
            if (abs((int)data[i * 4 + c] - expected) > 5) {
                fprintf(stderr, "Pixel %d channel %d: got %u, expected %d\n",
                        i, c, (unsigned)data[i * 4 + c], expected);
                return 0;
            }
    return 1;
}

static int render_and_read(pl_gpu gpu, pl_renderer renderer,
                           const struct pl_frame *src, const struct pl_frame *dst,
                           const struct pl_render_params *params, uint8_t *pixels)
{
    if (!pl_render_image(renderer, src, dst, params)) return 0;
    return pl_tex_download(gpu, &(struct pl_tex_transfer_params){
        .tex = dst->planes[0].texture, .ptr = pixels,
    });
}

int main(void)
{
    int rc = 1;
    pl_vulkan vk = NULL;
    pl_renderer renderer = NULL;
    pl_tex input = NULL, output = NULL;
    const struct pl_hook *hook = NULL;
    struct pl_vulkan_params vp = pl_vulkan_default_params;
    vp.allow_software = true;
    vk = pl_vulkan_create(NULL, &vp);
    if (!vk) { fprintf(stderr, "Vulkan initialization failed\n"); goto done; }
    pl_gpu gpu = vk->gpu;
    pl_fmt fmt = pl_find_named_fmt(gpu, "rgba8");
    if (!fmt || fmt->texel_size != 4) { fprintf(stderr, "rgba8 unavailable\n"); goto done; }
    uint8_t source[8 * 8 * 4], baseline[16 * 16 * 4], enhanced[16 * 16 * 4], restored[16 * 16 * 4];
    for (int i = 0; i < 8 * 8; i++) {
        source[i*4] = source[i*4+1] = source[i*4+2] = 128;
        source[i*4+3] = 255;
    }
    input = pl_tex_create(gpu, &(struct pl_tex_params){
        .w = 8, .h = 8, .format = fmt, .sampleable = true, .initial_data = source,
    });
    output = pl_tex_create(gpu, &(struct pl_tex_params){
        .w = 16, .h = 16, .format = fmt, .renderable = true, .host_readable = true,
    });
    renderer = pl_renderer_create(NULL, gpu);
    if (!input || !output || !renderer) { fprintf(stderr, "Render resources unavailable\n"); goto done; }

    struct pl_frame src = {
        .num_planes = 1,
        .planes = {{ .texture = input, .components = 3, .component_mapping = {0,1,2,-1} }},
        .repr = { .sys = PL_COLOR_SYSTEM_RGB, .levels = PL_COLOR_LEVELS_FULL },
        .color = pl_color_space_srgb,
        .crop = {0,0,8,8},
    };
    struct pl_frame dst = src;
    dst.planes[0].texture = output;
    dst.crop = (struct pl_rect2df){0,0,16,16};
    struct pl_render_params params = pl_render_fast_params;
    params.upscaler = &pl_filter_ewa_lanczos;
    if (!render_and_read(gpu, renderer, &src, &dst, &params, baseline) ||
            !near_rgb(baseline, 128)) {
        fprintf(stderr, "Baseline failed\n"); goto done;
    }
    hook = pl_mpv_user_shader_parse(gpu, fixture, sizeof(fixture)-1);
    if (!hook) { fprintf(stderr, "Fixture parse failed\n"); goto done; }
    const struct pl_hook *hooks[] = {hook};
    params.hooks = hooks;
    params.num_hooks = 1;
    if (!render_and_read(gpu, renderer, &src, &dst, &params, enhanced) ||
            !near_rgb(enhanced, 64)) {
        fprintf(stderr, "Hook was not executed correctly\n"); goto done;
    }
    params.hooks = NULL;
    params.num_hooks = 0;
    if (!render_and_read(gpu, renderer, &src, &dst, &params, restored) ||
            !near_rgb(restored, 128)) {
        fprintf(stderr, "Baseline restoration failed\n"); goto done;
    }
    puts("Vulkan 2x hook pixel output and baseline restoration passed");
    rc = 0;
done:
    if (vk) {
        pl_renderer_destroy(&renderer);
        if (hook) pl_mpv_user_shader_destroy(&hook);
        pl_tex_destroy(vk->gpu, &output);
        pl_tex_destroy(vk->gpu, &input);
        pl_vulkan_destroy(&vk);
    }
    return rc;
}
