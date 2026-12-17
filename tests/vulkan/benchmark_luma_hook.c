// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone test, not used in the streaming renderer.
#define _POSIX_C_SOURCE 200809L
#include <libplacebo/vulkan.h>
#include <libplacebo/renderer.h>
#include <libplacebo/shaders/custom.h>
#include <libplacebo/filters.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { W = 128, H = 72, OW = W * 2, OH = H * 2, BYTES = OW * OH * 4,
       SAMPLES = 9, MAX_SHADER = 512 * 1024 };
static const char fixture[] =
    "//!HOOK LUMA\n"
    "//!BIND HOOKED\n"
    "//!WIDTH HOOKED.w 2 *\n"
    "//!HEIGHT HOOKED.h 2 *\n"
    "//!DESC Vibelight luma fixture\n"
    "vec4 hook() { return vec4(HOOKED_tex(HOOKED_pos).r * 0.75, 0.0, 0.0, 1.0); }\n";

static uint64_t now_ns(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) return 0;
    return (uint64_t)t.tv_sec * 1000000000ULL + (uint64_t)t.tv_nsec;
}
static int cmp_time(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t*)a, y = *(const uint64_t*)b;
    return (x > y) - (x < y);
}
static double delta(const uint8_t *a, const uint8_t *b)
{
    uint64_t sum = 0;
    for (size_t i = 0; i < BYTES; i += 4)
        for (size_t c = 0; c < 3; ++c)
            sum += (unsigned)abs((int)a[i+c] - b[i+c]);
    return (double)sum / (OW * OH * 3);
}
static int render_sample(pl_gpu gpu, pl_renderer renderer, const struct pl_frame *src,
                         const struct pl_frame *dst, const struct pl_render_params *params,
                         uint8_t *pixels, double *median_ms)
{
    uint64_t times[SAMPLES];
    for (int i = -2; i < SAMPLES; ++i) {
        const uint64_t start = now_ns();
        if (!pl_render_image(renderer, src, dst, params) ||
            !pl_tex_download(gpu, &(struct pl_tex_transfer_params){
                .tex = dst->planes[0].texture, .ptr = pixels,
            })) return 0;
        const uint64_t end = now_ns();
        if (!start || end < start) return 0;
        if (i >= 0) times[i] = end - start;
    }
    qsort(times, SAMPLES, sizeof(times[0]), cmp_time);
    *median_ms = times[SAMPLES / 2] / 1000000.0;
    return 1;
}
int main(int argc, char **argv)
{
    int rc = 1;
    char *file = NULL;
    size_t len = sizeof(fixture) - 1;
    const char *shader = fixture;
    pl_vulkan vk = NULL;
    pl_renderer renderer = NULL;
    const struct pl_hook *hook = NULL;
    pl_tex planes[3] = {0}, output = NULL;
    static uint8_t y[W*H], uv[W*H/4], baseline[BYTES], enhanced[BYTES], restored[BYTES];
    if (argc > 2) { fprintf(stderr, "Usage: %s [trusted-local-shader]\n", argv[0]); goto done; }
    if (argc == 2) {
        FILE *fp = fopen(argv[1], "rb");
        if (!fp) { perror("shader"); goto done; }
        file = malloc(MAX_SHADER + 1);
        if (!file) { fclose(fp); goto done; }
        len = fread(file, 1, MAX_SHADER+1, fp);
        int valid = !ferror(fp) && feof(fp) && len && len <= MAX_SHADER && !memchr(file, 0, len);
        fclose(fp);
        if (!valid) { fprintf(stderr, "Invalid or oversized shader\n"); goto done; }
        shader = file;
    }

    struct pl_vulkan_params vp = pl_vulkan_default_params;
    vp.allow_software = true;
    vk = pl_vulkan_create(NULL, &vp);
    if (!vk) { fprintf(stderr, "Vulkan initialization failed\n"); goto done; }
    pl_gpu gpu = vk->gpu;
    pl_fmt r8 = pl_find_named_fmt(gpu, "r8"), rgba = pl_find_named_fmt(gpu, "rgba8");
    if (!r8 || r8->texel_size != 1 || !rgba || rgba->texel_size != 4) {
        fprintf(stderr, "Required formats unavailable\n"); goto done;
    }
    for (int row = 0; row < H; ++row)
        for (int col = 0; col < W; ++col) {
            int checker = ((row / 3 + col / 3) & 1) ? 24 : -24;
            y[row*W+col] = (uint8_t)(48 + col * 120 / (W-1) + checker + (row > H/2 ? 24 : 0));
        }
    memset(uv, 128, sizeof(uv));
    for (int i = 0; i < 3; ++i) {
        planes[i] = pl_tex_create(gpu, &(struct pl_tex_params){
            .w = i ? W/2 : W, .h = i ? H/2 : H, .format = r8,
            .sampleable = true, .initial_data = i ? uv : y,
        });
        if (!planes[i]) { fprintf(stderr, "Source plane unavailable\n"); goto done; }
    }
    output = pl_tex_create(gpu, &(struct pl_tex_params){
        .w = OW, .h = OH, .format = rgba, .renderable = true, .host_readable = true,
    });
    renderer = pl_renderer_create(NULL, gpu);
    if (!output || !renderer) { fprintf(stderr, "Render resources unavailable\n"); goto done; }
    struct pl_frame src = {
        .num_planes = 3,
        .repr = { .sys = PL_COLOR_SYSTEM_BT_709, .levels = PL_COLOR_LEVELS_FULL },
        .color = pl_color_space_bt709, .crop = {0,0,W,H},
    };
    for (int i = 0; i < 3; ++i)
        src.planes[i] = (struct pl_plane){
            .texture = planes[i], .components = 1, .component_mapping = {i,-1,-1,-1},
        };
    struct pl_frame dst = {
        .num_planes = 1,
        .planes = {{ .texture = output, .components = 3, .component_mapping = {0,1,2,-1} }},
        .repr = { .sys = PL_COLOR_SYSTEM_RGB, .levels = PL_COLOR_LEVELS_FULL },
        .color = pl_color_space_bt709, .crop = {0,0,OW,OH},
    };
    struct pl_render_params params = pl_render_fast_params;
    params.upscaler = &pl_filter_ewa_lanczos;
    double base_ms, hook_ms, restore_ms;
    if (!render_sample(gpu, renderer, &src, &dst, &params, baseline, &base_ms)) {
        fprintf(stderr, "Baseline render failed\n"); goto done;
    }
    hook = pl_mpv_user_shader_parse(gpu, shader, len);
    if (!hook) { fprintf(stderr, "Shader parse failed\n"); goto done; }
    const struct pl_hook *hooks[] = {hook};
    params.hooks = hooks;
    params.num_hooks = 1;
    if (!render_sample(gpu, renderer, &src, &dst, &params, enhanced, &hook_ms)) {
        fprintf(stderr, "Hook render failed\n"); goto done;
    }
    params.hooks = NULL;
    params.num_hooks = 0;
    if (!render_sample(gpu, renderer, &src, &dst, &params, restored, &restore_ms)) {
        fprintf(stderr, "Restoration render failed\n"); goto done;
    }
    double changed = delta(baseline, enhanced), reset = delta(baseline, restored);
    printf("128x72 BT.709 4:2:0 -> 256x144, %s\n", argc == 2 ? "external model" : "test fixture");
    printf("Median render+readback ms: baseline %.3f, hook %.3f, restored %.3f\n",
           base_ms, hook_ms, restore_ms);
    printf("Mean absolute RGB code-value delta: hook %.4f, restored %.4f\n", changed, reset);
    if (changed < (argc == 2 ? 0.05 : 5.0) || reset > 0.5) {
        fprintf(stderr, "Output change inconclusive or baseline restoration failed\n"); goto done;
    }
    puts("Luma hook output and restoration passed (not an image-quality score)");
    rc = 0;
done:
    if (vk) {
        pl_renderer_destroy(&renderer);
        if (hook) pl_mpv_user_shader_destroy(&hook);
        pl_tex_destroy(vk->gpu, &output);
        for (int i = 0; i < 3; ++i) pl_tex_destroy(vk->gpu, &planes[i]);
        pl_vulkan_destroy(&vk);
    }
    free(file);
    return rc;
}
