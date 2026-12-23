// SPDX-License-Identifier: MIT
/* The 3D features of the backend, one small picture each with the pixels checked: air_3d_test shaders3d.metallib [NAME]
 * RWA_SOFTWARE=1 = Mesa's software renderer on a PC (skips what that one cannot do); otherwise the phone's GPU. */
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
   static const unsigned f[] = { 10, 11, 20, 23, 25, 30, 31, 53, 54, 55, 60, 62, 63, 65, 70, 71, 73, 74, 80, 81, 90, 91, 92, 94, 103, 104, 105, 110, 112, 113, 114, 115, 123, 124, 125 };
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

static const struct { const char *name; void (*run)(void); } tests[] = {
   { "cull", t_cull }, { "lines", t_lines }, { "depth", t_depth }, { "depth-only", t_depth_only }, { "slices", t_slices }, { "vertex-texture", t_vertex_texture }, { "points", t_points }, { "attributes", t_attributes }, { "strip-restart", t_strip_restart }, { "indirect", t_indirect },
   { "copies", t_copies }, { "views", t_views }, { "targets", t_targets }, { "unbound", t_unbound }, { "border", t_border }, { "mips", t_mips }, { "shader", t_shader_things }, { "layered", t_layered }, { "formats", t_formats }, { "samples", t_samples }, { "visibility", t_visibility }, { "compute", t_compute }, { "cube", t_cube }, { "levels", t_levels },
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
