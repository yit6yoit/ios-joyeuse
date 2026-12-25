// SPDX-License-Identifier: MIT
/* The 3D features of the backend, one small picture each with the pixels checked: air_3d_test shaders3d.metallib [NAME]
 * RWA_SOFTWARE=1 = Mesa's software renderer on a PC (skips what that one cannot do); otherwise the phone's GPU. */
#include <unistd.h>
#include <time.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sweet_native_ext.h"

#define W 16
enum { RGBA8 = 70, SRGB8 = 71, BGRA8 = 80, R8 = 10, RG8 = 30, RGBA32U = 123, RGBA32F = 125, RGBA16F = 115, R32F = 55, D32 = 252, D32S8 = 260, X32S8 = 261 };
enum { T2D = 2, T2DA = 3, T2DMS = 4, TCUBE = 5, T3D = 7 };
static struct rwa_device *dev; static struct rwa_library *lib; static bool soft; static char why[512];
static unsigned failed, passed, skipped; static const char *test; static const char *only;

static void bad(const char *f, ...) { va_list a; va_start(a, f); printf("FAIL %s: ", test); vprintf(f, a); printf("\n"); va_end(a); failed++; }
#define NEED(x) do { if (!(x)) { bad("%s: %s", #x, why); return; } } while (0)

static bool code(const char *name, const void **p, size_t *n)
{
   for (unsigned i = 0; i < rwa_library_count(lib); i++) { unsigned type;
      if (!strcmp(rwa_library_name(lib, i), name)) return rwa_library_function(lib, i, p, n, &type) == 0; }
   snprintf(why, sizeof why, "no function %s", name); return false;
}
static struct rwa_render *pipe_with(const char *v, const char *f, struct rwa_render_shape s)
{
   const void *vp = NULL, *fp = NULL; size_t vn = 0, fn = 0; struct rwa_render_info info;
   if (!s.sample_count) s.sample_count = 1;
   if (!s.color_blend_count) { s.color_blend_count = 8; for (unsigned i = 0; i < 8; i++) if (!s.color_blend[i].write_mask) s.color_blend[i].write_mask = 15; }
   if ((v && !code(v, &vp, &vn)) || (f && !code(f, &fp, &fn))) return NULL;
   return rwa_render_create(dev, vp, vn, v, fp, fn, f, &s, &info, why, sizeof why);
}
static struct rwa_render *pipe1(const char *v, const char *f) { return pipe_with(v, f, (struct rwa_render_shape){ .color_format = { RGBA8 }, .color_count = 1 }); }
static struct rwa_texture *tex(unsigned fmt, unsigned type, unsigned w, unsigned d, unsigned layers, unsigned mips)
{
   const bool z = fmt >= 250 && fmt <= 262;
   return rwa_texture_create(dev, &(struct rwa_texture_shape){ .pixel_format = fmt, .type = type, .width = w, .height = w, .depth = d ? d : 1,
      .array_length = layers ? layers : 1, .mip_levels = mips ? mips : 1, .sample_count = 1, .usage = 1 | 4 | (z ? 0 : 0) }, why, sizeof why);
}
static struct rwa_buffer *buf(const void *data, size_t n)
{
   struct rwa_buffer *b = rwa_buffer_create(dev, n, why, sizeof why);
   if (b) { if (data) memcpy(rwa_buffer_map(b), data, n); else memset(rwa_buffer_map(b), 0, n); }
   return b;
}
static struct rwa_sampler *smp(unsigned filter, unsigned address, unsigned cmp, unsigned border)
{
   return rwa_sampler_create(dev, &(struct rwa_sampler_state){ .address = { address, address, address }, .min_filter = filter, .mag_filter = filter,
      .mip_filter = 1, .compare_function = cmp, .max_anisotropy = 1, .normalized_coordinates = 1, .lod_max = 1000, .native_border = border }, why, sizeof why);
}
static bool px(struct rwa_texture *t, unsigned level, unsigned slice, unsigned x, unsigned y, void *out)
{
   const unsigned o[3] = { x, y, 0 }, s[3] = { 1, 1, 1 };
   return rwa_finish(dev, why, sizeof why) == 0 && rwa_texture_read(t, level, slice, o, s, out, 0, why, sizeof why) == 0;
}
static int tolerance = 2;
static void is4(struct rwa_texture *t, unsigned x, unsigned y, unsigned r, unsigned g, unsigned b, const char *what)
{
   uint8_t c[4] = { 0 };
   if (!px(t, 0, 0, x, y, c)) { bad("%s: %s", what, why); return; }
   if (abs(c[0] - (int)r) > tolerance || abs(c[1] - (int)g) > tolerance || abs(c[2] - (int)b) > tolerance) bad("%s at %u,%u: %u %u %u, wanted %u %u %u", what, x, y, c[0], c[1], c[2], r, g, b);
}
static bool clear(struct rwa_texture *t, float r, float g, float b, struct rwa_texture *z, float zv, unsigned layer)
{
   const float c[8][4] = { { r, g, b, 1 } }; const unsigned lv[8] = { 0 }, ly[8] = { layer };
   return rwa_clear(dev, &t, t ? 1 : 0, t ? 1 : 0, c, z, z ? &zv : NULL, NULL, lv, ly, 0, 0, why, sizeof why) == 0;
}
/* Uni of the shaders: identity matrix, a colour, a point size */
struct uni { float m[16], color[4], point, pad[3]; };
static struct rwa_buffer *uni(float r, float g, float b, float point)
{
   struct uni u = { .m = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }, .color = { r, g, b, 1 }, .point = point };
   return buf(&u, sizeof u);
}
/* a big triangle over the whole target, counter-clockwise on the screen (y up), at depth z */
static struct rwa_buffer *full(float z) { const float p[12] = { -1, -1, z, 1, 3, -1, z, 1, -1, 3, z, 1 }; return buf(p, sizeof p); }

struct D { struct rwa_draw d; struct rwa_buffer *vb[4], *fb[4]; struct rwa_texture *vt[1], *ft[2], *col[8]; struct rwa_sampler *vs[1], *fs[1]; };
static struct rwa_draw *D(struct D *x, struct rwa_texture *t, unsigned prim, unsigned count)
{
   x->col[0] = x->col[0] ? x->col[0] : t;
   x->d.color = x->col; x->d.color_count = x->d.color_count ? x->d.color_count : (t ? 1 : 0); x->d.primitive = prim; x->d.vertex_count = count;
   x->d.instance_count = x->d.instance_count ? x->d.instance_count : 1;
   x->d.vertex = (struct rwa_bindings){ .buffers = x->vb, .buffer_count = 4, .textures = x->vt, .texture_count = 1, .samplers = x->vs, .sampler_count = 1 };
   x->d.fragment = (struct rwa_bindings){ .buffers = x->fb, .buffer_count = 4, .textures = x->ft, .texture_count = 2, .samplers = x->fs, .sampler_count = 1 };
   return &x->d;
}
#define DRAW(p, x, t, prim, n) NEED(rwa_render_draw(p, D(&(x), t, prim, n), why, sizeof why) == 0)

static void t_cull(void)
{
   struct rwa_texture *t = tex(RGBA8, T2D, W, 0, 0, 0); struct rwa_render *p = pipe1("v_buffer", "f_face"); NEED(t && p);
   for (unsigned cull = 0; cull < 3; cull++) for (unsigned ccw = 0; ccw < 2; ccw++) {
      NEED(clear(t, 0, 0, 1, NULL, 0, 0));
      struct D x = { .vb = { full(0), uni(1, 1, 1, 1) }, .d = { .native_cull = cull, .native_winding = ccw } };
      DRAW(p, x, t, 3, 3);
      const bool front = ccw, gone = (cull == 1 && front) || (cull == 2 && !front); char n[32]; snprintf(n, sizeof n, "cull %u ccw %u", cull, ccw);
      is4(t, 8, 8, gone ? 0 : front ? 0 : 255, gone ? 0 : front ? 255 : 0, gone ? 255 : 0, n);
   }
}
static void t_lines(void)
{
   struct rwa_texture *t = tex(RGBA8, T2D, W, 0, 0, 0); struct rwa_render *p = pipe1("v_buffer", "f_color"); NEED(t && p);
   const float tri[12] = { -.9f, -.9f, 0, 1, .9f, -.9f, 0, 1, -.9f, .9f, 0, 1 };
   for (unsigned fill = 0; fill < 2; fill++) {
      NEED(clear(t, 0, 0, 0, NULL, 0, 0));
      struct D x = { .vb = { buf(tri, sizeof tri), uni(1, 1, 1, 1) }, .d = { .native_fill = fill } }; DRAW(p, x, t, 3, 3);
      is4(t, 4, 11, fill ? 0 : 255, fill ? 0 : 255, fill ? 0 : 255, fill ? "inside of a wireframe" : "inside of a filled triangle");
      uint8_t c[4]; unsigned lit = 0; for (unsigned i = 0; i < W; i++) for (unsigned y = 13; y < W; y++) if (px(t, 0, 0, i, y, c) && c[0] > 200) lit++;
      if (lit < 10) bad("fill %u: only %u pixels of the bottom edge", fill, lit);
   }
}
static struct rwa_depth_stencil *zs(unsigned cmp, bool write)
{
   struct rwa_stencil_face f = { .compare_function = 7, .read_mask = 255, .write_mask = 255 };
   return rwa_depth_stencil_create(dev, &(struct rwa_depth_stencil_state){ .depth_compare_function = cmp, .depth_write_enabled = write, .front = f, .back = f }, why, sizeof why);
}
static float zat(struct rwa_texture *z, unsigned slice, unsigned x, unsigned y)
{
   const unsigned o[3] = { x, y, 0 }, s[3] = { 1, 1, 1 }; float v = -1;
   if (rwa_finish(dev, why, sizeof why) || rwa_depth_read(z, 0, slice, o, s, &v, NULL, why, sizeof why)) printf("     depth read: %s\n", why);
   return v;
}
static void t_depth(void)
{
   struct rwa_texture *t = tex(RGBA8, T2D, W, 0, 0, 0), *z = tex(D32, T2D, W, 0, 0, 0);
   struct rwa_render *p = pipe_with("v_buffer", "f_color", (struct rwa_render_shape){ .color_format = { RGBA8 }, .color_count = 1, .depth_format = D32 }); NEED(t && z && p);
   struct rwa_depth_stencil *less = zs(1, true); NEED(less); NEED(clear(t, 0, 0, 0, z, 1, 0));
   struct D a = { .vb = { full(.5f), uni(1, 0, 0, 1) }, .d = { .depth = z, .depth_stencil = less } }; DRAW(p, a, t, 3, 3); is4(t, 8, 8, 255, 0, 0, "first");
   struct D b = { .vb = { full(.5f), uni(0, 1, 0, 1) }, .d = { .depth = z, .depth_stencil = less } }; DRAW(p, b, t, 3, 3); is4(t, 8, 8, 255, 0, 0, "same depth, Less");
   struct D c = { .vb = { full(.5f), uni(0, 1, 0, 1) }, .d = { .depth = z, .depth_stencil = less, .native_depth_bias = { -64, 0, 0 } } }; DRAW(p, c, t, 3, 3);
   is4(t, 8, 8, 0, 255, 0, "same depth with a bias towards the eye");
   /* beyond the far plane: clipped, or clamped to 1 */
   for (unsigned clamp = 0; clamp < 2; clamp++) {
      struct rwa_depth_stencil *le = zs(3, true); NEED(clear(t, 0, 0, 0, z, 1, 0));
      struct D e = { .vb = { full(1.5f), uni(0, 0, 1, 1) }, .d = { .depth = z, .depth_stencil = le, .native_depth_clamp = clamp } }; DRAW(p, e, t, 3, 3);
      is4(t, 8, 8, 0, 0, clamp ? 255 : 0, clamp ? "depth clamp" : "depth clip");
   }
}
static void t_depth_none(void)
{  /* a depth and a stencil test in a pass that has no buffer for them: both do nothing */
   const struct rwa_stencil_face never = { .compare_function = 0, .read_mask = 255, .write_mask = 255 };
   struct rwa_texture *t = tex(RGBA8, T2D, W, 0, 0, 0), *z = tex(D32, T2D, W, 0, 0, 0); struct rwa_depth_stencil *no = zs(0, true), *st = rwa_depth_stencil_create(dev, &(struct rwa_depth_stencil_state){ .depth_compare_function = 1, .depth_write_enabled = true, .front = never, .back = never }, why, sizeof why); NEED(t && z && no && st);
   struct rwa_render *p = pipe1("v_buffer", "f_color"), *q = pipe_with("v_buffer", "f_color", (struct rwa_render_shape){ .color_format = { RGBA8 }, .color_count = 1, .depth_format = D32 }); NEED(p && q);
   for (unsigned i = 0; i < 2; i++) { NEED(clear(t, 0, 0, 0, NULL, 0, 0)); struct D a = { .vb = { full(.5f), uni(1, 0, 0, 1) }, .d = { .depth_stencil = i ? st : no } }; DRAW(p, a, t, 3, 3); is4(t, 8, 8, 255, 0, 0, i ? "a stencil test without a buffer" : "a depth test without a buffer"); }
   NEED(clear(t, 0, 0, 0, z, 1, 0)); struct D b = { .vb = { full(.5f), uni(0, 1, 0, 1) }, .d = { .depth = z, .depth_stencil = st } }; DRAW(q, b, t, 3, 3); is4(t, 8, 8, 0, 255, 0, "a stencil test with a depth buffer only");
   struct D c = { .vb = { full(.75f), uni(0, 0, 1, 1) }, .d = { .depth = z, .depth_stencil = st } }; DRAW(q, c, t, 3, 3); is4(t, 8, 8, 0, 255, 0, "its depth test still works");
}
static void t_depth_only(void)
{  /* a shadow map: no fragment function, no colour; into slice 1 of an array; then read with a comparison sampler */
   struct rwa_texture *z = tex(D32, T2D, W, 0, 0, 0), *t = tex(RGBA8, T2D, W, 0, 0, 0); NEED(z && t);
   struct rwa_render *p = pipe_with("v_buffer", NULL, (struct rwa_render_shape){ .depth_format = D32 }); NEED(p); NEED(clear(NULL, 0, 0, 0, z, 1, 0));
   struct D a = { .vb = { full(.25f), uni(1, 1, 1, 1) }, .d = { .depth = z, .depth_stencil = zs(1, true) } }; DRAW(p, a, NULL, 3, 3);
   if (fabsf(zat(z, 0, 8, 8) - .25f) > 1e-6f) bad("depth %g, wanted 0.25", zat(z, 0, 8, 8));
   struct rwa_render *q = pipe1("v_buffer", "f_shadow"); NEED(q);
   for (unsigned i = 0; i < 2; i++) { const float ref = i ? .5f : .1f;
      struct D b = { .vb = { full(0), uni(1, 1, 1, 1) }, .fb = { buf(&ref, 256) }, .ft = { z }, .fs = { smp(1, 0, 3, 0) } }; NEED(b.fs[0]); DRAW(q, b, t, 3, 3);
      is4(t, 8, 8, i ? 0 : 255, i ? 0 : 255, i ? 0 : 255, i ? "behind the shadow" : "before the shadow"); }
}
static void t_slices(void)
{
   struct { unsigned type, depth, layers; const char *f; } k[] = { { T2DA, 0, 3, "f_array" }, { TCUBE, 0, 1, "f_cube" }, { T3D, 3, 0, "f_volume" } };
   struct rwa_texture *t = tex(RGBA8, T2D, W, 0, 0, 0); struct rwa_render *p = pipe1("v_buffer", "f_color"); NEED(t && p);
   for (unsigned i = 0; i < 3; i++) {
      struct rwa_texture *a = tex(RGBA8, k[i].type, W, k[i].depth, k[i].layers, 0); NEED(a);
      for (unsigned s = 0; s < 3; s++) { struct D x = { .vb = { full(0), uni(s == 0, s == 1, s == 2, 1) }, .d = { .native_color_layer = { s } } }; NEED(clear(a, 0, 0, 0, NULL, 0, s)); DRAW(p, x, a, 3, 3); }
      struct rwa_render *q = pipe1("v_buffer", k[i].f); NEED(q);
      for (unsigned s = 0; s < 3; s++) {
         union { unsigned n; float d[3]; float z; } arg = { 0 };
         if (i == 0) arg.n = s; else if (i == 1) { arg.d[0] = s == 0 ? 1 : s == 1 ? -1 : 0; arg.d[1] = s == 2; } else arg.z = (s + .5f) / 3;
         struct rwa_buffer *ab = buf(NULL, 256); memcpy(rwa_buffer_map(ab), &arg, sizeof arg);
         struct D x = { .vb = { full(0), uni(1, 1, 1, 1) }, .fb = { ab }, .ft = { a }, .fs = { smp(0, 0, 0, 0) } }; DRAW(q, x, t, 3, 3);
         char n[40]; snprintf(n, sizeof n, "%s slice %u", k[i].f, s); is4(t, 8, 8, s == 0 ? 255 : 0, s == 1 ? 255 : 0, s == 2 ? 255 : 0, n);
      }
   }
}
static void t_vertex_texture(void)
{
   struct rwa_texture *t = tex(RGBA8, T2D, W, 0, 0, 0), *s = tex(RGBA8, T2D, 2, 0, 0, 0); struct rwa_render *p = pipe1("v_texture", "f_color"); NEED(t && s && p);
   const uint8_t c[16] = { 10, 200, 90, 255 }; NEED(rwa_texture_write(s, 0, 0, NULL, NULL, c, 8, why, sizeof why) == 0);
   struct D x = { .vb = { full(0) }, .vt = { s }, .vs = { smp(0, 0, 0, 0) } }; DRAW(p, x, t, 3, 3); is4(t, 8, 8, 10, 200, 90, "colour from a texture in the vertex stage");
}
static void t_points(void)
{
   struct rwa_texture *t = tex(RGBA8, T2D, W, 0, 0, 0); struct rwa_render *p = pipe1("v_point", "f_point"); NEED(t && p); NEED(clear(t, 0, 0, 1, NULL, 0, 0));
   const float c[4] = { 0, 0, 0, 1 }; struct D x = { .vb = { buf(c, 16), uni(1, 1, 1, 8) } }; DRAW(p, x, t, 0, 1);
   is4(t, 2, 8, 0, 0, 255, "beside the point"); if (soft) tolerance = 6; is4(t, 4, 4, 16, 16, 0, "its top left"); is4(t, 11, 11, 239, 239, 0, "its bottom right"); is4(t, 11, 4, 239, 16, 0, "its top right");
}
static void t_attributes(void)
{
   struct v { float p[3]; uint8_t c[4]; float uv[2]; } v[4] = { { { -1, -1, 0 }, { 255, 128, 0, 255 }, { 0, 1 } }, { { 3, -1, 0 }, { 255, 128, 0, 255 }, { 2, 1 } }, { { -1, 3, 0 }, { 255, 128, 0, 255 }, { 0, -1 } } };
   struct rwa_render_shape s = { .color_format = { RGBA8 }, .color_count = 1 };
   s.vertex_attribute[0] = (struct rwa_vertex_attribute){ 30, 0, 2 }; s.vertex_attribute[1] = (struct rwa_vertex_attribute){ 9, 12, 2 }; s.vertex_attribute[2] = (struct rwa_vertex_attribute){ 29, 16, 2 };
   s.vertex_layout[2] = (struct rwa_vertex_layout){ sizeof v[0], 1, 1 };
   struct rwa_render *p = pipe_with("v_attr", "f_color", s), *q = pipe_with("v_attr", "f_webgl", s); struct rwa_texture *t = tex(RGBA8, T2D, W, 0, 0, 0); NEED(t && p && q);
   struct rwa_buffer *vb = buf(v, sizeof v); struct rwa_vertex_stream st[4] = { [2] = { vb, 0 } }; const uint16_t ix[6] = { 9, 9, 0, 1, 2 }; const uint32_t ix32[4] = { 5, 0 + 7, 1 + 7, 2 + 7 };
   struct D x = { .vb = { NULL, uni(1, 1, 1, 1) }, .d = { .vertex_streams = st, .vertex_stream_count = 3, .index_buffer = buf(ix, sizeof ix), .index_buffer_offset = 4 } };
   NEED(clear(t, 0, 0, 0, NULL, 0, 0)); DRAW(p, x, t, 3, 3); is4(t, 8, 8, 255, 128, 0, "indexed, 16 bits");
   NEED(clear(t, 0, 0, 0, NULL, 0, 0)); x.d.index_buffer = buf(ix32, sizeof ix32); x.d.index_type = 1; x.d.base_vertex = -7; DRAW(p, x, t, 3, 3); is4(t, 8, 8, 255, 128, 0, "indexed, 32 bits, base vertex");
   struct rwa_texture *g = tex(RGBA8, T2D, 2, 0, 0, 0); const uint8_t gc[16] = { 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255 }; NEED(rwa_texture_write(g, 0, 0, NULL, NULL, gc, 8, why, sizeof why) == 0);
   x.fb[0] = uni(1, 1, 1, 1); x.ft[0] = g; x.fs[0] = smp(0, 0, 0, 0); DRAW(q, x, t, 3, 3); is4(t, 12, 8, 0, 0, 255, "WebGL-like shader");
}
static void t_strip_restart(void)
{  /* Metal cuts strips at 0xFFFF always */
   const float v[] = { -1, -1, 0, 1, -1, 1, 0, 1, -.5f, -1, 0, 1, -.5f, 1, 0, 1, .5f, -1, 0, 1, .5f, 1, 0, 1, 1, -1, 0, 1, 1, 1, 0, 1 }; const uint16_t ix[] = { 0, 1, 2, 3, 0xffff, 4, 5, 6, 7 };
   struct rwa_texture *t = tex(RGBA8, T2D, W, 0, 0, 0); struct rwa_render *p = pipe1("v_buffer", "f_color"); NEED(t && p); NEED(clear(t, 0, 0, 0, NULL, 0, 0));
   struct D x = { .vb = { buf(v, sizeof v), uni(1, 1, 1, 1) }, .d = { .index_buffer = buf(ix, sizeof ix) } }; DRAW(p, x, t, 4, 9);
   is4(t, 1, 8, 255, 255, 255, "left strip"); is4(t, 8, 8, 0, 0, 0, "gap"); is4(t, 14, 8, 255, 255, 255, "right strip");
}
static void t_indirect(void)
{
   const float off[8] = { 0, 0, 1, 0, 1, 0, 0, 1 }; const float half_[12] = { -1, -1, 0, 1, 0, -1, 0, 1, -1, 3, 0, 1 }; const void *k; size_t kn; struct rwa_compute_info ci;
   struct rwa_texture *t = tex(RGBA8, T2D, W, 0, 0, 0); struct rwa_render *p = pipe1("v_inst", "f_color"); NEED(t && p); NEED(code("k_args", &k, &kn));
   struct rwa_compute *c = rwa_compute_create(dev, k, kn, "k_args", &ci, why, sizeof why); NEED(c); struct rwa_buffer *args = buf(NULL, 64); const unsigned one[3] = { 1, 1, 1 };
   NEED(clear(t, 0, 0, 0, NULL, 0, 0)); NEED(rwa_dispatch(c, &(struct rwa_bindings){ .buffers = &args, .buffer_count = 1 }, one, one, why, sizeof why) == 0);
   struct D x = { .vb = { buf(half_, sizeof half_), NULL, buf(off, sizeof off) }, .d = { .native_indirect = args } }; DRAW(p, x, t, 3, 0);
   is4(t, 1, 14, 255, 0, 0, "first instance"); is4(t, 9, 14, 0, 255, 0, "second instance (count written by a kernel)");
}
static void t_copies(void)
{
   struct rwa_texture *t = tex(RGBA8, T2D, W, 0, 0, 0), *v = tex(RGBA8, T3D, 4, 4, 0, 0); struct rwa_buffer *b = buf(NULL, 65536), *o = buf(NULL, 65536); NEED(t && v && b && o); uint8_t *m = rwa_buffer_map(b), *r = rwa_buffer_map(o);
   for (unsigned i = 0; i < 65536; i++) m[i] = (uint8_t)(i * 7 + i / 256);
   struct rwa_buffer_image in = { .buffer = b, .offset = 64, .row_bytes = 256, .texture = t, .origin = { 3, 2 }, .size = { 5, 6, 1 } }; NEED(rwa_copy_buffer_image(dev, &in, true, why, sizeof why) == 0);
   struct rwa_buffer_image out = in; out.buffer = o; out.offset = 128; out.row_bytes = 512; NEED(rwa_copy_buffer_image(dev, &out, false, why, sizeof why) == 0); NEED(rwa_finish(dev, why, sizeof why) == 0);
   for (unsigned y = 0; y < 6; y++) if (memcmp(r + 128 + y * 512, m + 64 + y * 256, 20)) { bad("2D row %u", y); break; }
   struct rwa_buffer_image i3 = { .buffer = b, .row_bytes = 32, .image_bytes = 256, .texture = v, .size = { 4, 4, 4 } }, o3 = i3; o3.buffer = o; o3.offset = 8192; o3.row_bytes = 16; o3.image_bytes = 64;
   NEED(rwa_copy_buffer_image(dev, &i3, true, why, sizeof why) == 0); NEED(rwa_copy_buffer_image(dev, &o3, false, why, sizeof why) == 0); NEED(rwa_finish(dev, why, sizeof why) == 0);
   for (unsigned z = 0; z < 4; z++) for (unsigned y = 0; y < 4; y++) if (memcmp(r + 8192 + z * 64 + y * 16, m + z * 256 + y * 32, 16)) { bad("3D plane %u row %u", z, y); return; }
}
static void t_views(void)
{
   struct rwa_texture *s = tex(RGBA8, T2D, 2, 0, 0, 0), *t = tex(RGBA8, T2D, W, 0, 0, 0); struct rwa_render *p = pipe1("v_buffer", "f_texture"); NEED(s && t && p);
   uint8_t c[16]; for (unsigned i = 0; i < 4; i++) { c[4 * i] = 128; c[4 * i + 1] = 60; c[4 * i + 2] = 200; c[4 * i + 3] = 255; } NEED(rwa_texture_write(s, 0, 0, NULL, NULL, c, 8, why, sizeof why) == 0);
   const uint8_t bgr[4] = { 4, 3, 2, 5 }, one[4] = { 1, 0, 2, 1 };   /* MTLTextureSwizzle: Zero 0, One 1, Red 2 ... Alpha 5 */
   struct rwa_texture *a = rwa_texture_view_as(s, 0, 0, false, 0, 1, 0, 1, bgr, why, sizeof why), *b = rwa_texture_view_as(s, 0, 0, false, 0, 1, 0, 1, one, why, sizeof why), *l = rwa_texture_view_as(s, SRGB8, 0, false, 0, 1, 0, 1, NULL, why, sizeof why); NEED(a && b && l);
   struct D x = { .vb = { full(0), uni(1, 1, 1, 1) }, .ft = { a }, .fs = { smp(0, 0, 0, 0) } }; DRAW(p, x, t, 3, 3); is4(t, 8, 8, 200, 60, 128, "swizzle B G R A");
   x.ft[0] = b; DRAW(p, x, t, 3, 3); is4(t, 8, 8, 255, 0, 128, "swizzle 1 0 R 1"); x.ft[0] = l; DRAW(p, x, t, 3, 3); is4(t, 8, 8, 55, 11, 147, "read as sRGB");
   /* the stencil of a combined format, and an array slice as a 2D texture */
   struct rwa_texture *z = tex(D32S8, T2D, W, 0, 0, 0); NEED(z); const float zv = 1; const unsigned sv = 102; NEED(rwa_clear(dev, NULL, 0, 0, NULL, z, &zv, &sv, NULL, NULL, 0, 0, why, sizeof why) == 0);
   struct rwa_texture *sten = rwa_texture_view_as(z, X32S8, 0, false, 0, 1, 0, 1, NULL, why, sizeof why); NEED(sten); struct rwa_render *q = pipe1("v_buffer", "f_stencil_read"); NEED(q); x.ft[0] = sten; DRAW(q, x, t, 3, 3); is4(t, 8, 8, 102, 102, 102, "stencil as a texture");
   struct rwa_texture *arr = tex(RGBA8, T2DA, W, 0, 3, 0); NEED(arr && clear(arr, 0, 0, 0, NULL, 0, 0) && clear(arr, 0, 1, 0, NULL, 0, 2)); struct rwa_texture *av = rwa_texture_view_as(arr, 0, T2D, true, 0, 1, 2, 1, NULL, why, sizeof why); NEED(av);
   x.ft[0] = av; DRAW(p, x, t, 3, 3); is4(t, 8, 8, 0, 255, 0, "slice 2 as a 2D texture");
}
static void t_targets(void)
{  /* two targets; a hole at 0; an integer target; raster off */
   struct rwa_texture *a = tex(RGBA8, T2D, W, 0, 0, 0), *b = tex(RGBA8, T2D, W, 0, 0, 0), *u = tex(RGBA32U, T2D, W, 0, 0, 0); struct rwa_render_shape two = { .color_format = { RGBA8, RGBA8 }, .color_count = 2 }, hole = { .color_format = { 0, RGBA8 }, .color_count = 2 };
   struct rwa_render *p = pipe_with("v_buffer", "f_mrt", two), *h = pipe_with("v_buffer", "f_mrt", hole), *q = pipe_with("v_buffer", "f_uint", (struct rwa_render_shape){ .color_format = { RGBA32U }, .color_count = 1 }); NEED(a && b && u && p && h && q);
   struct D x = { .vb = { full(0), uni(1, 0, 0, 1) }, .col = { a, b }, .d = { .color_count = 2 } }; DRAW(p, x, a, 3, 3); is4(a, 8, 8, 255, 0, 0, "target 0"); is4(b, 8, 8, 0, 255, 255, "target 1");
   NEED(clear(a, 0, 0, 0, NULL, 0, 0) && clear(b, 0, 0, 0, NULL, 0, 0)); struct D y = { .vb = { full(0), uni(1, 0, 0, 1) }, .col = { NULL, b }, .d = { .color_count = 2 } }; y.d.color = y.col; DRAW(h, y, NULL, 3, 3); is4(b, 8, 8, 0, 255, 255, "target 1 beside a hole"); is4(a, 8, 8, 0, 0, 0, "the hole");
   struct D z = { .vb = { full(0), uni(1, 0, 0, 1) } }; DRAW(q, z, u, 3, 3); uint32_t c[4] = { 0 }; NEED(px(u, 0, 0, 5, 9, c)); if (c[0] != 5 || c[1] != 9 || c[2] != 7 || c[3] != 9) bad("integer target: %u %u %u %u", c[0], c[1], c[2], c[3]);
   struct rwa_render *off = pipe_with("v_buffer", "f_color", (struct rwa_render_shape){ .color_format = { RGBA8 }, .color_count = 1, .native_raster_off = 1 }); NEED(off); NEED(clear(a, 0, 0, 1, NULL, 0, 0)); struct D w = { .vb = { full(0), uni(1, 0, 0, 1) } }; DRAW(off, w, a, 3, 3); is4(a, 8, 8, 0, 0, 255, "rasterization off");
}
static void t_unbound(void)
{
   struct rwa_texture *t = tex(RGBA8, T2D, W, 0, 0, 0); struct rwa_render *p = pipe1("v_buffer", "f_texture"), *q = pipe1("v_buffer", "f_cube"); NEED(t && p && q); NEED(clear(t, 1, 1, 1, NULL, 0, 0));
   struct D x = { .vb = { full(0), uni(1, 1, 1, 1) } }; DRAW(p, x, t, 3, 3); is4(t, 8, 8, 0, 0, 0, "no texture bound"); NEED(clear(t, 1, 1, 1, NULL, 0, 0));
   struct rwa_texture *flat = tex(RGBA8, T2D, W, 0, 0, 0); NEED(flat); NEED(clear(flat, 1, 0, 0, NULL, 0, 0)); struct D y = { .vb = { full(0), uni(1, 1, 1, 1) }, .ft = { flat } }; DRAW(q, y, t, 3, 3); is4(t, 8, 8, 0, 0, 0, "a flat texture where a cube belongs");
}
static void t_border(void)
{
   struct rwa_texture *s = tex(RGBA8, T2D, 2, 0, 0, 0), *t = tex(RGBA8, T2D, W, 0, 0, 0); struct rwa_render *p = pipe1("v_attr", "f_texture"); (void)p; NEED(s && t); uint8_t c[16]; memset(c, 100, 16); NEED(rwa_texture_write(s, 0, 0, NULL, NULL, c, 8, why, sizeof why) == 0);
   struct v { float p[3], uv[2]; } v[3] = { { { -1, -1, 0 }, { -1, -1 } }, { { 3, -1, 0 }, { 7, -1 } }, { { -1, 3, 0 }, { -1, 7 } } }; struct rwa_render_shape sh = { .color_format = { RGBA8 }, .color_count = 1 };
   sh.vertex_attribute[0] = (struct rwa_vertex_attribute){ 30, 0, 0 }; sh.vertex_attribute[1] = (struct rwa_vertex_attribute){ 30, 0, 0 }; sh.vertex_attribute[2] = (struct rwa_vertex_attribute){ 29, 12, 0 }; sh.vertex_layout[0] = (struct rwa_vertex_layout){ sizeof v[0], 1, 1 }; p = pipe_with("v_attr", "f_texture", sh); NEED(p);
   struct rwa_vertex_stream st[1] = { { buf(v, sizeof v), 0 } }; struct D x = { .vb = { NULL, uni(1, 1, 1, 1) }, .ft = { s }, .fs = { smp(0, 5, 0, 2) }, .d = { .vertex_streams = st, .vertex_stream_count = 1 } }; NEED(x.fs[0]); DRAW(p, x, t, 3, 3); is4(t, 1, 14, 255, 255, 255, "white border"); is4(t, 6, 9, 100, 100, 100, "inside");
   x.fs[0] = smp(0, 5, 0, 1); DRAW(p, x, t, 3, 3); is4(t, 1, 14, 0, 0, 0, "black border");
}
static void t_mips(void)
{
   struct rwa_texture *s = tex(RGBA8, T2D, 4, 0, 0, 3), *t = tex(RGBA8, T2D, W, 0, 0, 0); struct rwa_render *p = pipe1("v_buffer", "f_lod"); NEED(s && t && p); uint8_t c[64]; for (unsigned i = 0; i < 16; i++) { c[4 * i] = (i % 4) < 2 ? 200 : 100; c[4 * i + 1] = c[4 * i + 2] = 0; c[4 * i + 3] = 255; }
   NEED(rwa_texture_write(s, 0, 0, NULL, NULL, c, 16, why, sizeof why) == 0 && rwa_generate_mipmaps(dev, s, why, sizeof why) == 0); const float l[3] = { 0, 1, 2 }; for (unsigned i = 0; i < 3; i++) { struct rwa_buffer *lb = buf(NULL, 256); memcpy(rwa_buffer_map(lb), l + i, 4);
      struct D x = { .vb = { full(0), uni(1, 1, 1, 1) }, .fb = { lb }, .ft = { s }, .fs = { smp(0, 0, 0, 0) } }; DRAW(p, x, t, 3, 3); is4(t, 2, 8, i == 2 ? 150 : 200, 0, 0, "mip level"); }
}
static void t_shader_things(void)
{
   struct rwa_texture *t = tex(RGBA8, T2D, W, 0, 0, 0); struct rwa_render *p = pipe1("v_buffer", "f_deriv"), *d = pipe1("v_buffer", "f_discard"); NEED(t && p && d); struct D x = { .vb = { full(0), uni(1, 1, 1, 1) } }; DRAW(p, x, t, 3, 3); is4(t, 8, 8, 255, 255, 128, "derivatives");
   NEED(clear(t, 0, 0, 1, NULL, 0, 0)); DRAW(d, x, t, 3, 3); is4(t, 3, 8, 0, 0, 255, "discarded half"); is4(t, 12, 8, 255, 255, 255, "kept half");
   for (unsigned r = 0; r < 2; r++) { const struct rwa_constant k = { .index = 0, .bits = r, .bytes = 1 }; NEED(rwa_set_constants(dev, 1, &k, 1, why, sizeof why) == 0); struct rwa_render *c = pipe1("v_buffer", "f_const"); NEED(c); DRAW(c, x, t, 3, 3); is4(t, 8, 8, r ? 255 : 0, 0, r ? 0 : 255, "function constant"); }
}
static void t_layered(void)
{
   struct rwa_texture *a = tex(RGBA8, T2DA, W, 0, 3, 0); struct rwa_render *p = pipe1("v_layer", "f_layer"); NEED(a && p); for (unsigned s = 0; s < 3; s++) NEED(clear(a, 0, 0, 0, NULL, 0, s)); struct D x = { .vb = { full(0) }, .d = { .instance_count = 1 } }; DRAW(p, x, a, 3, 3); is4(a, 8, 8, 255, 0, 0, "layer 0");
}
static void t_formats(void)
{  /* every format a render target may have: draw a colour, read it back through a shader */
   static const unsigned f[] = { 10, 11, 20, 23, 25, 30, 31, 53, 54, 55, 60, 62, 63, 65, 70, 71, 73, 74, 80, 81, 90, 91, 92, 94, 103, 104, 105, 110, 112, 113, 114, 115, 123, 124, 125, 552, 553, 554, 555 };
   struct rwa_texture *t = tex(RGBA8, T2D, W, 0, 0, 0); struct rwa_render *show = pipe1("v_buffer", "f_texture"); NEED(t && show); unsigned n = 0;
   for (unsigned i = 0; i < sizeof f / sizeof *f; i++) { if (!rwa_pixel_format_usable(dev, f[i], 1, true, false)) { printf("     format %u: not a render target here\n", f[i]); continue; }
      struct rwa_texture *s = tex(f[i], T2D, W, 0, 0, 0); if (!s) { bad("format %u: %s", f[i], why); continue; } n++; NEED(clear(s, .5f, .5f, .5f, NULL, 0, 0));
      static const unsigned ints[] = { 13, 14, 23, 24, 33, 34, 53, 54, 63, 64, 73, 74, 91, 103, 104, 113, 114, 123, 124 }; bool isint = false; for (unsigned k = 0; k < sizeof ints / sizeof *ints; k++) isint |= ints[k] == f[i]; if (isint) continue;
      struct rwa_render *p = pipe_with("v_buffer", "f_color", (struct rwa_render_shape){ .color_format = { f[i] }, .color_count = 1 }); if (!p) { bad("format %u: %s", f[i], why); continue; }
      struct D x = { .vb = { full(0), uni(1, 0, 1, 1) } }; if (rwa_render_draw(p, D(&x, s, 3, 3), why, sizeof why)) { bad("format %u: %s", f[i], why); continue; }
      struct D y = { .vb = { full(0), uni(1, 1, 1, 1) }, .ft = { s }, .fs = { smp(0, 0, 0, 0) } }; if (rwa_render_draw(show, D(&y, t, 3, 3), why, sizeof why)) { bad("format %u read: %s", f[i], why); continue; }
      const bool r = f[i] < 60 && f[i] != 30 && f[i] != 31, g2 = f[i] == 30 || f[i] == 31 || (f[i] >= 60 && f[i] < 70) || (f[i] >= 103 && f[i] <= 105); char w[24]; snprintf(w, sizeof w, "format %u", f[i]); is4(t, 8, 8, 255, 0, r || g2 ? 0 : 255, w); }
   printf("     %u formats drawn\n", n);
}
static void t_samples(void)
{
   if (soft || !rwa_pixel_format_usable(dev, RGBA8, 4, true, false)) { printf("SKIP %s: no multisampling here\n", test); skipped++; return; }
   struct rwa_texture *ms = rwa_texture_create(dev, &(struct rwa_texture_shape){ .pixel_format = RGBA8, .type = T2DMS, .width = W, .height = W, .depth = 1, .array_length = 1, .mip_levels = 1, .sample_count = 4, .usage = 5 }, why, sizeof why), *t = tex(RGBA8, T2D, W, 0, 0, 0); NEED(ms && t);
   struct rwa_render *p = pipe_with("v_buffer", "f_color", (struct rwa_render_shape){ .color_format = { RGBA8 }, .color_count = 1, .sample_count = 4 }); NEED(p); NEED(clear(ms, 0, 0, 0, NULL, 0, 0)); const float tri[12] = { -1, -1, 0, 1, 1, -1, 0, 1, -1, 1, 0, 1 };
   struct D x = { .vb = { buf(tri, sizeof tri), uni(1, 1, 1, 1) } }; DRAW(p, x, ms, 3, 3); NEED(rwa_resolve(dev, ms, 0, t, 0, 0, why, sizeof why) == 0); is4(t, 2, 13, 255, 255, 255, "inside"); is4(t, 13, 2, 0, 0, 0, "outside"); unsigned grey = 0; for (unsigned i = 0; i < W; i++) { uint8_t c[4]; if (px(t, 0, 0, i, i, c) && c[0] > 40 && c[0] < 215) grey++; } if (grey < 8) bad("only %u of 16 edge pixels are smoothed", grey);
}
/* rwa_command_poll asks once and does not wait; its give_up says that the caller's own time is over. So ask until twenty seconds are. */
static bool finished(uint64_t fence)
{
   struct timespec a, b; clock_gettime(CLOCK_MONOTONIC, &a);
   for (;;) {
      clock_gettime(CLOCK_MONOTONIC, &b);
      int rc = rwa_command_poll(dev, fence, b.tv_sec - a.tv_sec >= 20, why, sizeof why);
      if (rc != 1) return rc == 0;
      usleep(250);
   }
}
static void t_samples_command(void)
{  /* the same inside a command buffer, as every Metal app does it: clear, draw, resolve, then wait for the end */
   if (soft || !rwa_pixel_format_usable(dev, RGBA8, 4, true, false)) { printf("SKIP %s: no multisampling here\n", test); skipped++; return; }
   for (unsigned way = 0; way < 4; way++) { char n[40]; snprintf(n, sizeof n, "way %u", way);
      struct rwa_texture *ms = rwa_texture_create(dev, &(struct rwa_texture_shape){ .pixel_format = RGBA8, .type = T2DMS, .width = W, .height = W, .depth = 1, .array_length = 1, .mip_levels = 1, .sample_count = 4, .usage = 5 }, why, sizeof why), *t = tex(RGBA8, T2D, W, 0, 0, 0); NEED(ms && t);
      struct rwa_render *p = pipe_with("v_buffer", "f_color", (struct rwa_render_shape){ .color_format = { RGBA8 }, .color_count = 1, .sample_count = 4 }); NEED(p); const float tri[12] = { -1, -1, 0, 1, 1, -1, 0, 1, -1, 1, 0, 1 }; uint64_t fence = 0;
      struct D x = { .vb = { buf(tri, sizeof tri), uni(1, 0, 0, 1) } }; NEED(rwa_command_begin(dev, why, sizeof why) == 0); if (way != 1) NEED(clear(ms, 0, 0, 1, NULL, 0, 0)); if (way != 2) DRAW(p, x, ms, 3, 3);
      if (way == 3) { NEED(rwa_command_submit(dev, &fence, why, sizeof why) == 0); NEED(finished(fence)); NEED(rwa_command_begin(dev, why, sizeof why) == 0); }
      NEED(rwa_resolve(dev, ms, 0, t, 0, 0, why, sizeof why) == 0); NEED(rwa_command_submit(dev, &fence, why, sizeof why) == 0); NEED(finished(fence));
      if (way != 2) is4(t, 2, 13, 255, 0, 0, n); if (way != 1) is4(t, 13, 2, 0, 0, 255, n); }
}
static void t_visibility(void)
{
   if (soft) { printf("SKIP %s: not in the software renderer\n", test); skipped++; return; }
   struct rwa_texture *t = tex(RGBA8, T2D, W, 0, 0, 0); struct rwa_render *p = pipe1("v_buffer", "f_color"); struct rwa_buffer *o = buf(NULL, 64); NEED(t && p && o); NEED(clear(t, 0, 0, 0, NULL, 0, 0)); struct D x = { .vb = { full(0), uni(1, 1, 1, 1) } };
   NEED(rwa_visibility_begin(dev, why, sizeof why) == 0); DRAW(p, x, t, 3, 3); NEED(rwa_visibility_end(dev, o, 8, why, sizeof why) == 0); NEED(rwa_visibility_begin(dev, why, sizeof why) == 0); NEED(rwa_visibility_end(dev, o, 16, why, sizeof why) == 0); NEED(rwa_finish(dev, why, sizeof why) == 0);
   const uint64_t *r = rwa_buffer_map(o); if (r[1] != W * W || r[2] != 0) bad("counted %llu and %llu, wanted %u and 0", (unsigned long long)r[1], (unsigned long long)r[2], W * W);
}
static void t_compute(void)
{
   const void *k; size_t kn; struct rwa_compute_info ci; struct rwa_texture *t = rwa_texture_create(dev, &(struct rwa_texture_shape){ .pixel_format = RGBA8, .type = T2D, .width = W, .height = W, .depth = 1, .array_length = 1, .mip_levels = 1, .sample_count = 1, .usage = 3 }, why, sizeof why); NEED(t); NEED(code("k_image", &k, &kn));
   struct rwa_compute *c = rwa_compute_create(dev, k, kn, "k_image", &ci, why, sizeof why); NEED(c); const unsigned g[3] = { 4, 4, 1 }, s[3] = { 4, 4, 1 }; NEED(rwa_dispatch(c, &(struct rwa_bindings){ .textures = &t, .texture_count = 1 }, g, s, why, sizeof why) == 0); is4(t, 15, 0, 255, 0, 128, "image written by a kernel"); is4(t, 3, 12, 51, 204, 128, "image written by a kernel");
}

static struct rwa_compute *kernel(const char *name)
{
   const void *k; size_t n; struct rwa_compute_info info; return code(name, &k, &n) ? rwa_compute_create(dev, k, n, name, &info, why, sizeof why) : NULL;
}
static void t_cube(void)
{  /* a cube map written and read by (x, y, side), as WebGL's mipmap maker does */
   struct rwa_texture *t = rwa_texture_create(dev, &(struct rwa_texture_shape){ .pixel_format = RGBA8, .type = TCUBE, .width = 8, .height = 8, .depth = 1, .array_length = 1, .mip_levels = 1, .sample_count = 1, .usage = 3 }, why, sizeof why); struct rwa_compute *w = kernel("k_cube"), *r = kernel("k_cube_read"); NEED(t && w && r);
   const unsigned one[3] = { 1, 1, 1 }, s[3] = { 8, 8, 1 }, line[3] = { 8, 1, 1 }; NEED(rwa_dispatch(w, &(struct rwa_bindings){ .textures = &t, .texture_count = 1 }, one, s, why, sizeof why) == 0);
   for (unsigned side = 0; side < 6; side++) { uint8_t c[4] = { 0 }; NEED(px(t, 0, side, 5, 2, c)); if (abs(c[0] - (int)(side * 51)) > 2 || abs(c[1] - 182) > 2 || abs(c[2] - 73) > 2) bad("side %u: %u %u %u", side, c[0], c[1], c[2]); }
   struct rwa_buffer *o = buf(NULL, 256); NEED(o); NEED(rwa_dispatch(r, &(struct rwa_bindings){ .buffers = &o, .buffer_count = 1, .textures = &t, .texture_count = 1 }, one, line, why, sizeof why) == 0 && rwa_finish(dev, why, sizeof why) == 0); const float *f = rwa_buffer_map(o);
   for (unsigned i = 0; i < 8; i++) if (fabsf(f[4 * i] - (i % 6) / 5.f) > .01f || fabsf(f[4 * i + 1] - i / 7.f) > .01f || fabsf(f[4 * i + 2] - (7 - i) / 7.f) > .01f) bad("read %u: %.2f %.2f %.2f", i, f[4 * i], f[4 * i + 1], f[4 * i + 2]);
   if (soft) return;   /* the software renderer has no 16-bit numbers */
   struct rwa_texture *t2 = rwa_texture_create(dev, &(struct rwa_texture_shape){ .pixel_format = RGBA8, .type = T2D, .width = W, .height = W, .depth = 1, .array_length = 1, .mip_levels = 1, .sample_count = 1, .usage = 3 }, why, sizeof why); struct rwa_compute *n = kernel("k_image16"); NEED(t2 && n); const unsigned g[3] = { 4, 4, 1 }, q[3] = { 4, 4, 1 };
   NEED(rwa_dispatch(n, &(struct rwa_bindings){ .textures = &t2, .texture_count = 1 }, g, q, why, sizeof why) == 0); is4(t2, 15, 0, 255, 0, 128, "written with a 16-bit place");
}
static void t_levels(void)
{  /* 64 texels on 16 pixels are level 2 */
   struct rwa_texture *s = tex(RGBA8, T2D, 64, 0, 0, 7), *t = tex(RGBA8, T2D, W, 0, 0, 0); struct rwa_render *p = pipe1("v_buffer", "f_min_lod"), *q = pipe1("v_buffer", "f_which_lod"); NEED(s && t && p && q); static uint8_t c[64 * 64 * 4]; for (unsigned l = 0; l < 7; l++) { memset(c, 30 * (int)l, sizeof c); NEED(rwa_texture_write(s, l, 0, NULL, NULL, c, (64 >> l) * 4, why, sizeof why) == 0); }
   for (unsigned l = 0; l < 5; l += 4) { struct rwa_buffer *lb = buf(NULL, 256); NEED(lb); *(float *)rwa_buffer_map(lb) = (float)l; struct D x = { .vb = { full(0), uni(1, 1, 1, 1) }, .fb = { lb }, .ft = { s }, .fs = { smp(0, 0, 0, 0) } }; DRAW(p, x, t, 3, 3); is4(t, 8, 8, l ? 120 : 60, l ? 120 : 60, l ? 120 : 60, l ? "level 4 at least" : "no limit"); }
   struct D y = { .vb = { full(0), uni(1, 1, 1, 1) }, .ft = { s }, .fs = { smp(0, 0, 0, 0) } }; DRAW(q, y, t, 3, 3); is4(t, 8, 8, 128, 191, 0, "the level asked for");
}

/* one row of threads over buffers and threadgroup memory; the threads per group fit every kernel here */
static bool run1(struct rwa_compute *k, struct rwa_buffer **b, unsigned nb, unsigned threads, unsigned per)
{
   const unsigned groups[3] = { threads / per, 1, 1 }, size[3] = { per, 1, 1 };
   return rwa_dispatch(k, &(struct rwa_bindings){ .buffers = b, .buffer_count = nb }, groups, size, why, sizeof why) == 0 && rwa_finish(dev, why, sizeof why) == 0;
}
static void near(const char *what, float x, float got, float want, float eps)
{
   if (!(fabsf(got - want) <= eps * fmaxf(1, fabsf(want))) && !(isinf(want) && got == want)) bad("%s(%g) = %.7g, wanted %.7g", what, x, got, want);
}
static uint32_t norm(float v, float top, bool sign) { v = fminf(fmaxf(v, sign ? -1 : 0), 1) * top; return (uint32_t)(int32_t)rintf(v); }
static const float some[32] = { 0.5f, -0.5f, 1, -1, 2, -2, 3.7f, -3.7f, 0.001f, -0.001f, 7.25f, -7.25f, 0.125f, 0.3f, -0.3f, 10, -10, 31.5f, -31.5f, 5, 6, 0.75f, -0.75f, 1.5f, -1.5f, 0.1f, 0.9f, 4.4f, -4.4f, 12.3f, 20.2f, -20.2f };
static void t_math(void)
{
   struct rwa_compute *k = kernel("k_math"); struct rwa_buffer *b[3] = { buf(some, sizeof some), buf(NULL, 32 * 24 * 4), buf(NULL, 32 * 16 * 4) }; NEED(k && b[0] && b[1] && b[2]); NEED(run1(k, b, 3, 32, 8));
   for (unsigned i = 0; i < 32; i++) {
      const float x = some[i], *o = (const float *)rwa_buffer_map(b[1]) + i * 24, e = 2e-3f; const uint32_t *w = (const uint32_t *)rwa_buffer_map(b[2]) + i * 16; int ex; const float m = frexpf(x, &ex);
      near("sin", x, o[0], sinf(x), e); near("cos", x, o[1], cosf(x), e); near("frexp", x, o[2], m, 0); near("exponent", x, o[3], ex, 0); near("asinh", x, o[4], asinhf(x), e); near("acosh", 1 + fabsf(x), o[5], acoshf(1 + fabsf(x)), 5e-3f);
      near("atanh", x / 64, o[6], atanhf(x / 64), e); near("sinpi", x, o[7], (float)sin(M_PI * x), 4e-3f); near("cospi", x, o[8], (float)cos(M_PI * x), 4e-3f); if (fabs(cos(M_PI * x / 8)) > .1) near("tanpi", x / 8, o[9], (float)tan(M_PI * x / 8), 1e-2f);
      near("ilogb", x, o[10], ilogbf(x), 0); near("modf", x, o[11], x - truncf(x), 1e-6f); near("whole", x, o[12], truncf(x), 0); near("sinh", x / 8, o[13], sinhf(x / 8), e); if (fabsf(cosf(x)) > .1f) near("tan", x, o[14], tanf(x), 1e-2f); near("ldexp", x, o[15], x * 8, 0);
      const float v[4] = { x / 4, -x / 4, .25f, .6f }; uint32_t want[12] = { 0 };
      for (unsigned c = 0; c < 4; c++) { want[0] |= norm(v[c], 255, 0) << 8 * c; want[1] |= (norm(v[c], 127, 1) & 255) << 8 * c; want[4] |= norm(v[c], c == 3 ? 3 : 1023, 0) << 10 * c; }
      want[2] = norm(.25f, 65535, 0) | norm(.6f, 65535, 0) << 16; want[3] = (norm(v[0], 32767, 1) & 65535) | norm(v[1], 32767, 1) << 16; want[5] = (i * 77 + 9) / 2; want[6] = (i * 77 + 8 + 1) / 2;
      const int64_t sat = (int64_t)(int32_t)(i << 24) * ((int)i + 100) + 5; want[7] = (uint32_t)(sat > INT32_MAX ? INT32_MAX : sat < INT32_MIN ? INT32_MIN : (int32_t)sat); want[8] = (uint32_t)(((uint64_t)(i << 28) * 0x12345u) >> 32);
      want[9] = (uint32_t)((int)i * -3 + 7); want[10] = (uint32_t)((-(int)i + 2 + 1) >> 1); want[11] = i > 3 ? i - 3 : 0;
      static const char *const n[12] = { "unorm4x8", "snorm4x8", "unorm2x16", "snorm2x16", "unorm10a2", "hadd", "rhadd", "madsat", "mulhi", "mad24", "rhadd signed", "subsat" };
      for (unsigned c = 0; c < 12; c++) { uint32_t d = w[c] ^ want[c]; if (c < 5 && d) { d = 0; for (unsigned s = 0; s < 32; s += 8) d |= abs((int)(w[c] >> s & 255) - (int)(want[c] >> s & 255)) > 1; } if (d) bad("%s of %g (%u): %08x, wanted %08x", n[c], x, i, w[c], want[c]); }
      near("from 10a2", x, o[16], fminf(fmaxf(v[0], 0), 1), 2e-3f); near("from 10a2 alpha", x, o[17], 2 / 3.f, 1e-3f); near("from unorm2x16", x, o[18], .6f, 1e-3f); near("from snorm4x8", x, o[19], fminf(fmaxf(v[1], -1), 1), 6e-3f);
      near("from snorm2x16", x, o[20], fminf(fmaxf(v[0], -1), 1), 1e-3f); near("from unorm4x8", x, o[21], .25f, 3e-3f);
   }
   if (soft) return;   /* the software renderer has no 16-bit numbers */
   struct rwa_compute *h = kernel("k_math16"); struct rwa_buffer *hb[3] = { b[0], buf(NULL, 32 * 8 * 4), buf(NULL, 64 * 4) }; NEED(h && hb[1] && hb[2]); for (unsigned i = 0; i < 32; i++) ((uint32_t *)rwa_buffer_map(hb[2]))[32 + i] = i << 16; NEED(run1(h, hb, 3, 32, 8));
   for (unsigned i = 0; i < 32; i++) { const float x = some[i], *o = (const float *)rwa_buffer_map(hb[1]) + i * 8; int ex; const float m = frexpf(x, &ex), e = 2e-2f; const uint32_t w = ((const uint32_t *)rwa_buffer_map(hb[2]))[i], want = (i | (i + 1) << 8 | (i + 2) << 16 | (i + 3) << 24) + i;
      near("half sin", x, o[0], sinf(x), e); near("half cos", x, o[1], cosf(x), e); near("half frexp", x, o[2], m, 2e-3f); near("half exponent", x, o[3], ex, 0); near("half asinh", x, o[4], asinhf(x), e); near("half sinpi", x, o[5], (float)sin(M_PI * x), 4e-2f);
      near("half 10a2", x, o[6], fminf(fmaxf(x / 4, 0), 1), 3e-3f); if (w != want) bad("bytes %u: %08x, wanted %08x", i, w, want); }
}
static void t_pointers(void)
{
   uint32_t a[256] = { 0 }, c[256] = { 0 }, n = 40; for (unsigned i = 0; i < 40; i++) a[i] = i % 13 ? i : 0; for (unsigned i = 0; i < 32; i++) c[i] = 1000 * i;
   struct rwa_compute *k = kernel("k_walk"); struct rwa_buffer *b[4] = { buf(a, sizeof a), buf(c, sizeof c), buf(NULL, 256), buf(&n, 256 > sizeof n ? sizeof n : 256) }; NEED(k && b[0] && b[1] && b[2] && b[3]); NEED(run1(k, b, 4, 32, 8));
   for (unsigned i = 0; i < 32; i++) { uint32_t s = 0; for (unsigned p = i; p != n && p < 256 && a[p]; p += 2) s = s * 3 + a[p]; const uint32_t g = ((uint32_t *)rwa_buffer_map(b[2]))[i]; if (g != s + c[i]) bad("walk from %u: %u, wanted %u", i, g, s + c[i]); }
   float f[256]; for (unsigned i = 0; i < 256; i++) f[i] = (float)(i % 17) + .25f; struct rwa_compute *q = kernel("k_calls"); struct rwa_buffer *d[3] = { buf(f, sizeof f), buf(f, sizeof f), buf(NULL, 32 * 8 * 4) }; NEED(q && d[0] && d[1] && d[2]); NEED(run1(q, d, 3, 32, 8));
   for (unsigned i = 0; i < 32; i++) { uint32_t s = i; float w[8]; for (unsigned j = 0; j < 3; j++) { s = s * 5 + 1; w[j] = s & 255; } w[3] = i + .5f; w[4] = s; w[5] = i + 1.5f; w[6] = 0; for (unsigned j = 0; j < 3; j++) w[6] += f[2 * i + j] * f[i + j]; w[7] = s;
      for (unsigned j = 0; j < 8; j++) near("call", i * 8 + j, ((float *)rwa_buffer_map(d[2]))[i * 8 + j], w[j], 1e-5f); }
   struct rwa_compute *x = kernel("k_exchange"); struct rwa_buffer *e = buf(NULL, 256); NEED(x && e); const unsigned g[3] = { 4, 1, 1 }, s[3] = { 16, 1, 1 };
   NEED(rwa_dispatch(x, &(struct rwa_bindings){ .buffers = &e, .buffer_count = 1, .threadgroup_bytes = 16 }, g, s, why, sizeof why) == 0 && rwa_finish(dev, why, sizeof why) == 0);
   const uint32_t *r = rwa_buffer_map(e); if (r[0] != 64 * 65 / 2 || r[1] != 4 * 16 * 17 / 2) bad("exchange: %u and %u, wanted %u and %u", r[0], r[1], 64 * 65 / 2, 4 * 16 * 17 / 2);
}
static void t_lanes(void)
{
   if (soft) { printf("SKIP %s: not in the software renderer\n", test); skipped++; return; }
   struct rwa_compute *k = kernel("k_lanes"); struct rwa_buffer *b = buf(NULL, 64 * 12 * 4); NEED(k && b); NEED(run1(k, &b, 1, 64, 64)); const uint32_t *o = rwa_buffer_map(b); const uint32_t n = o[1]; unsigned firsts = 0; (void)firsts;
   if (n != 32 && n != 64 && n != 128) { bad("a SIMD group of %u", n); return; } const uint32_t w = n < 64 ? n : 64;
   for (unsigned i = 0; i < 64; i++, o += 12) { const uint32_t l = i % w, base = i - l, max = base + w - 1; uint32_t sum = 0; for (uint32_t j = base; j < i; j++) sum += j; firsts += o[7];
      const uint32_t want[12] = { l, n, i + 1, i - 2, max, base, sum, l == 0, base + 3, w, 0xffff, l + 1 }; static const char *const nm[12] = { "lane", "size", "shuffle down", "shuffle up", "max", "min", "sum before", "first", "broadcast", "sum", "or", "sum up to" };
      for (unsigned c = 0; c < 12; c++) { if ((c == 2 && l == w - 1) || (c == 3 && l < 2)) continue; if (o[c] != want[c]) bad("%s of %u: %u, wanted %u", nm[c], i, o[c], want[c]); } }
}
static void t_clip(void)
{  /* the right half of a full picture, without its lowest quarter */
   struct rwa_texture *t = tex(RGBA8, T2D, W, 0, 0, 0); struct rwa_render *p = pipe1("v_clip", "f_clip"); NEED(t && p); struct D x = { .vb = { full(0), uni(1, 1, 0, 1) } }; DRAW(p, x, t, 3, 3);
   is4(t, 12, 4, 255, 255, 0, "inside both planes"); is4(t, 3, 4, 0, 0, 0, "left of the first plane"); is4(t, 12, 14, 0, 0, 0, "under the second plane"); is4(t, 9, 10, 255, 255, 0, "close to the corner");
}
static void t_unset(void)
{
   struct rwa_texture *t = tex(RGBA8, T2D, W, 0, 0, 0), *s = tex(RGBA8, T2D, 1, 0, 0, 0), *z = rwa_texture_create(dev, &(struct rwa_texture_shape){ .pixel_format = D32, .type = T2D, .width = 40, .height = 20, .depth = 1, .array_length = 1, .mip_levels = 3, .sample_count = 1, .usage = 5 }, why, sizeof why);
   struct rwa_render *p = pipe1("v_buffer", "f_unset"), *q = pipe1("v_buffer", "f_depth_size"); NEED(t && s && z && p && q); const uint8_t red[4] = { 255, 0, 0, 255 }; NEED(rwa_texture_write(s, 0, 0, NULL, NULL, red, 4, why, sizeof why) == 0);
   struct D x = { .vb = { full(0), uni(1, 1, 1, 1) }, .fs = { smp(0, 0, 0, 0) } }; DRAW(p, x, t, 3, 3); is4(t, 8, 8, 0, 255, 0, "no texture"); x.ft[0] = s; DRAW(p, x, t, 3, 3); is4(t, 8, 8, 255, 0, 0, "a texture");
   struct D y = { .vb = { full(0), uni(1, 1, 1, 1) }, .ft = { z } }; DRAW(q, y, t, 3, 3); is4(t, 8, 8, 20, 20, 3, "the size of a depth texture");
}

static void t_pvrtc(void)
{  /* blocks of chance bits: the checksums are of what an independent decoder (texture2ddecoder 1.0.6) makes of them */
   static const struct { unsigned format, bytes, sum; } k[] = { { 162, 512, 0x6ea6530d }, { 166, 512, 0x1235f411 }, { 160, 256, 0x31a75552 }, { 164, 256, 0x96a6408a } };
   uint8_t data[512], out[32 * 32 * 4]; uint32_t x = 12345; for (unsigned i = 0; i < sizeof data; i++) { x = x * 1103515245u + 12345u; data[i] = x >> 16; }
   for (unsigned i = 0; i < 8; i++) {
      struct rwa_texture *t = tex(k[i & 3].format, T2D, 32, 0, 0, 0); NEED(t);
      if (i < 4) NEED(rwa_texture_write(t, 0, 0, NULL, NULL, data, 0, why, sizeof why) == 0);
      else { struct rwa_buffer *b = buf(NULL, 1024); NEED(b); memcpy((char *)rwa_buffer_map(b) + 64, data, k[i & 3].bytes);
         NEED(rwa_copy_buffer_image(dev, &(struct rwa_buffer_image){ .buffer = b, .offset = 64, .texture = t, .size = { 32, 32, 1 } }, true, why, sizeof why) == 0); }
      struct rwa_texture *v = rwa_texture_view_as(t, RGBA8, 0, false, 0, 1, 0, 1, NULL, why, sizeof why); NEED(v);
      NEED(rwa_finish(dev, why, sizeof why) == 0 && rwa_texture_read(v, 0, 0, NULL, NULL, out, 0, why, sizeof why) == 0);
      unsigned a = 1, c = 0; for (unsigned n = 0; n < sizeof out; n++) { a = (a + out[n]) % 65521; c = (c + a) % 65521; }
      if ((c << 16 | a) != k[i & 3].sum) bad("format %u%s: %08x, wanted %08x", k[i & 3].format, i < 4 ? "" : " from a buffer", c << 16 | a, k[i & 3].sum);
   }
   struct rwa_texture *t = tex(166, T2D, 32, 0, 0, 0); NEED(t); const unsigned o[3] = { 0, 0, 0 }, s[3] = { 16, 16, 1 };
   if (rwa_texture_write(t, 0, 0, o, s, data, 0, why, sizeof why) == 0) bad("a quarter of a level was taken");
}
static void t_gather_compare(void)
{  /* four comparisons at once: the texels around the middle, two of them nearer than the value */
   struct rwa_texture *t = tex(RGBA8, T2D, W, 0, 0, 0), *z = tex(D32, T2D, 2, 0, 0, 0); struct rwa_render *p = pipe1("v_buffer", "f_gather_compare"); NEED(t && z && p);
   const float d[4] = { .2f, .8f, .9f, .1f }, r[4] = { .5f }; NEED(rwa_texture_write(z, 0, 0, NULL, NULL, d, 0, why, sizeof why) == 0); NEED(clear(t, 0, 0, 0, NULL, 0, 0));
   struct D x = { .vb = { full(0), uni(1, 1, 1, 1) }, .fb = { buf(r, sizeof r) }, .ft = { z }, .fs = { smp(0, 0, 3, 0) } }; DRAW(p, x, t, 3, 3);
   /* order of a gather: (0,1), (1,1), (1,0), (0,0); LessEqual: the value against the texel */
   is4(t, 8, 8, 255, 0, 255, "0.5 <= .9, .1, .8, .2");
}
static void t_over_buffer(void)
{  /* a texture whose texels are a buffer's bytes: read what was written into the buffer, find in the buffer what was drawn */
   if (soft) { printf("SKIP %s: not in the software renderer\n", test); skipped++; return; }
   struct rwa_buffer *b = rwa_buffer_create_alone(dev, 16384, why, sizeof why), *small = buf(NULL, 4096); NEED(b && small);
   if ((uintptr_t)rwa_buffer_map(b) % 4096) bad("a buffer of its own begins at %p", rwa_buffer_map(b));
   struct rwa_render *show = pipe1("v_buffer", "f_texture"), *fill = pipe1("v_buffer", "f_color"); NEED(show && fill);
   for (unsigned i = 0; i < 2; i++) { struct rwa_buffer *at = i ? small : b; uint8_t *m = rwa_buffer_map(at);
      struct rwa_texture *o = rwa_texture_over_buffer(dev, &(struct rwa_texture_shape){ .pixel_format = RGBA8, .type = T2D, .width = 12, .height = 16, .depth = 1, .array_length = 1, .mip_levels = 1, .sample_count = 1, .usage = 1 | 4 }, at, 256, 64, why, sizeof why), *t = tex(RGBA8, T2D, W, 0, 0, 0); NEED(o && t);
      for (unsigned n = 0; n < 12 * 16; n++) memcpy(m + 256 + n / 12 * 64 + n % 12 * 4, (uint8_t[4]){ 200, 100, 50, 255 }, 4); NEED(clear(t, 0, 0, 0, NULL, 0, 0));
      struct D y = { .vb = { full(0), uni(1, 1, 1, 1) }, .ft = { o }, .fs = { smp(0, 0, 0, 0) } }; DRAW(show, y, t, 3, 3); is4(t, 8, 8, 200, 100, 50, "the buffer's bytes as a texture");
      struct D x = { .vb = { full(0), uni(0, 1, 0, 1) } }; DRAW(fill, x, o, 3, 3); NEED(rwa_finish(dev, why, sizeof why) == 0);
      const uint8_t *q = m + 256 + 15 * 64 + 11 * 4; if (q[0] != 0 || q[1] != 255 || q[2] != 0) bad("drawn into the buffer: %u %u %u", q[0], q[1], q[2]); }
}
static const struct { const char *name; void (*run)(void); } tests[] = {
   { "cull", t_cull }, { "lines", t_lines }, { "depth", t_depth }, { "depth-only", t_depth_only }, { "depth-none", t_depth_none }, { "slices", t_slices }, { "vertex-texture", t_vertex_texture }, { "points", t_points }, { "attributes", t_attributes }, { "strip-restart", t_strip_restart }, { "indirect", t_indirect },
   { "copies", t_copies }, { "views", t_views }, { "targets", t_targets }, { "unbound", t_unbound }, { "border", t_border }, { "mips", t_mips }, { "shader", t_shader_things }, { "layered", t_layered }, { "formats", t_formats }, { "samples", t_samples }, { "samples-command", t_samples_command }, { "visibility", t_visibility }, { "compute", t_compute }, { "cube", t_cube }, { "levels", t_levels },
   { "math", t_math }, { "pointers", t_pointers }, { "lanes", t_lanes }, { "clip", t_clip }, { "unset", t_unset }, { "pvrtc", t_pvrtc }, { "gather-compare", t_gather_compare }, { "over-buffer", t_over_buffer },
};
int main(int n, char **a)
{
   if (n < 2) { puts("air_3d_test shaders3d.metallib [TEST]"); return 2; }
   only = n > 2 ? a[2] : NULL; soft = getenv("RWA_SOFTWARE") != NULL; setvbuf(stdout, NULL, _IOLBF, 0);
   FILE *f = fopen(a[1], "rb"); if (!f) { perror(a[1]); return 2; } static uint8_t data[1 << 21]; const size_t size = fread(data, 1, sizeof data, f); fclose(f);
   dev = rwa_device_open(why, sizeof why); if (!dev) { printf("no device: %s\n", why); return 2; } lib = rwa_library_open(data, size, why, sizeof why); if (!lib) { printf("no library: %s\n", why); return 2; }
   printf("device %s\n", rwa_device_name(dev));
   for (unsigned i = 0; i < sizeof tests / sizeof *tests; i++) { if (only && strcmp(only, tests[i].name)) continue; test = tests[i].name; const unsigned f0 = failed, s0 = skipped; why[0] = 0; tests[i].run(); if (failed == f0 && skipped == s0) { passed++; printf("ok   %s\n", test); } }
   printf("%u passed, %u failures, %u skipped\n", passed, failed, skipped); return failed != 0;
}
