/* SPDX-License-Identifier: MIT */
/* joyeuse: where a draw of two triangles lands, if they make one upright rectangle. CoreAnimation draws nearly every layer that way:
 * "fixed_vert_lph_spc" puts out matrix (buffer 2) x position (attribute 0, four floats) and nothing else. The driver uses it to leave out
 * what a later opaque layer hides (sweet_hidden.h). Included by air_metal.c. out: left, bottom, right, top in clip space, w taken out. */
static unsigned long sweet_quad_why[16];   /* SWEET_HIDDEN=2: at which check a draw was let go; [0] is a rectangle */
#define SWEET_NO(n) do { sweet_quad_why[n]++; return false; } while (0)
static void
sweet_quad_tell(void)
{
   static int tell = -1;
   static unsigned long calls;
   if (tell < 0)
      tell = getenv("SWEET_HIDDEN") && atoi(getenv("SWEET_HIDDEN")) > 1;
   if (!tell || ++calls % 8192)
      return;
   char line[256];
   int at = 0;
   for (unsigned i = 0; i < 16; i++)
      at += snprintf(line + at, sizeof(line) - at, " %lu", sweet_quad_why[i]);
   fprintf(stderr, "SweetNativeMetal: RECTANGLES of %lu draws:%s\n", calls, line);
}

static bool
sweet_quad(const struct rwa_render *render, const struct rwa_draw *draw, enum mesa_prim prim, unsigned instances, unsigned index_size,
           const struct rwa_vertex_stream *streams, const struct rwa_buffer_bind *table, unsigned table_count, float out[4])
{
   sweet_quad_tell();
   if (!render->sweet_plain_quads)
      SWEET_NO(1);
   if (prim != MESA_PRIM_TRIANGLES || draw->vertex_count != 6 || instances != 1)
      SWEET_NO(2);
   if (table_count <= 2 || !table[2].buffer)
      SWEET_NO(3);

   const struct pipe_vertex_element *el = NULL;
   for (unsigned i = 0; i < render->vstate.count; i++)
      if (render->vstate.attribute[i] == 0)
         el = &render->vstate.element[i];
   if (!el || el->src_format != PIPE_FORMAT_R32G32B32A32_FLOAT || el->instance_divisor || el->vertex_buffer_index >= RWA_MAX_VERTEX_BUFFERS)
      SWEET_NO(4);

   const struct rwa_vertex_stream *stream = &streams[el->vertex_buffer_index];
   const uint8_t *vertices = stream->buffer ? stream->buffer->map : NULL, *matrix = table[2].buffer->map;
   if (!vertices || !matrix || table[2].offset + 64 > table[2].buffer->size)
      SWEET_NO(5);

   uint32_t v[6];
   if (index_size) {
      const uint8_t *at = draw->index_buffer->map;   /* 6 of them fit: checked by the caller */
      uint16_t s[8] = { 0 };
      if (!at)
         SWEET_NO(6);
      if (index_size == 2)
         memcpy(s, at + draw->index_buffer_offset, 12);
      else
         memcpy(v, at + draw->index_buffer_offset, 24);
      for (unsigned i = 0; i < 6; i++)
         v[i] = (index_size == 2 ? s[i] : v[i]) + draw->base_vertex;
   } else {
      for (unsigned i = 0; i < 6; i++)
         v[i] = draw->vertex_start + i;
   }

   float p[6][4];
   for (unsigned i = 0; i < 6; i++) {
      unsigned same = 0;
      while (same < i && v[same] != v[i])
         same++;
      if (same < i) {   /* the memory is not cached: no word twice */
         memcpy(p[i], p[same], sizeof p[i]);
         continue;
      }
      const uint64_t from = (uint64_t)stream->offset + el->src_offset + (uint64_t)v[i] * el->src_stride;
      if (from + 16 > stream->buffer->size)
         SWEET_NO(7);
      memcpy(p[i], vertices + from, 16);
   }

   float x0 = p[0][0], x1 = x0, y0 = p[0][1], y1 = y0;
   for (unsigned i = 0; i < 6; i++) {
      if (!isfinite(p[i][0]) || !isfinite(p[i][1]) || p[i][2] != 0.0f || p[i][3] != 1.0f)
         SWEET_NO(8);
      x0 = MIN2(x0, p[i][0]);
      x1 = MAX2(x1, p[i][0]);
      y0 = MIN2(y0, p[i][1]);
      y1 = MAX2(y1, p[i][1]);
   }
   /* each triangle has three of the four corners, and the ones they miss are opposite */
   unsigned corners[2] = { 0, 0 };
   for (unsigned i = 0; i < 6; i++) {
      if ((p[i][0] != x0 && p[i][0] != x1) || (p[i][1] != y0 && p[i][1] != y1))
         SWEET_NO(9);
      corners[i / 3] |= 1u << ((p[i][0] == x1) | (p[i][1] == y1) << 1);
   }
   if (!(x0 < x1 && y0 < y1) || !((corners[0] == 0xe && corners[1] == 0x7) || (corners[0] == 0x7 && corners[1] == 0xe) ||
                                  (corners[0] == 0xd && corners[1] == 0xb) || (corners[0] == 0xb && corners[1] == 0xd)))
      SWEET_NO(10);

   float m[16];
   memcpy(m, matrix + table[2].offset, sizeof m);
   if (m[1] != 0.0f || m[2] != 0.0f || m[3] != 0.0f || m[4] != 0.0f || m[6] != 0.0f || m[7] != 0.0f || !(m[15] > 0.0f) ||
       !(m[14] >= 0.0f && m[14] <= m[15]))
      SWEET_NO(11);
   const float ax = (m[0] * x0 + m[12]) / m[15], bx = (m[0] * x1 + m[12]) / m[15];
   const float ay = (m[5] * y0 + m[13]) / m[15], by = (m[5] * y1 + m[13]) / m[15];
   if (!isfinite(ax) || !isfinite(bx) || !isfinite(ay) || !isfinite(by))
      SWEET_NO(12);
   out[0] = MIN2(ax, bx);
   out[1] = MIN2(ay, by);
   out[2] = MAX2(ax, bx);
   out[3] = MAX2(ay, by);
   sweet_quad_why[0]++;
   return true;
}
