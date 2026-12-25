/* SPDX-License-Identifier: MIT */
/* joyeuse: where a draw of two triangles lands, if they make one upright rectangle. CoreAnimation draws nearly every layer that way:
 * "fixed_vert_lph_spc" puts out matrix (buffer 2) x position (attribute 0, four floats) and nothing else. The driver uses it to leave out
 * what a later opaque layer hides (sweet_hidden.h). Included by air_metal.c. out: left, bottom, right, top in clip space, w taken out. */
static bool
sweet_quad(const struct rwa_render *render, const struct rwa_draw *draw, enum mesa_prim prim, unsigned instances, unsigned index_size,
           const struct rwa_vertex_stream *streams, const struct rwa_buffer_bind *table, unsigned table_count, float out[4])
{
   if (!render->sweet_plain_quads || prim != MESA_PRIM_TRIANGLES || draw->vertex_count != 6 || instances != 1 || table_count <= 2 ||
       !table[2].buffer)
      return false;

   const struct pipe_vertex_element *el = NULL;
   for (unsigned i = 0; i < render->vstate.count; i++)
      if (render->vstate.attribute[i] == 0)
         el = &render->vstate.element[i];
   if (!el || el->src_format != PIPE_FORMAT_R32G32B32A32_FLOAT || el->instance_divisor || el->vertex_buffer_index >= RWA_MAX_VERTEX_BUFFERS)
      return false;

   const struct rwa_vertex_stream *stream = &streams[el->vertex_buffer_index];
   const uint8_t *vertices = stream->buffer ? stream->buffer->map : NULL, *matrix = table[2].buffer->map;
   if (!vertices || !matrix || table[2].offset + 64 > table[2].buffer->size)
      return false;

   uint32_t v[6];
   if (index_size) {
      const uint8_t *at = draw->index_buffer->map;   /* 6 of them fit: checked by the caller */
      uint16_t s[8] = { 0 };
      if (!at)
         return false;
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
         return false;
      memcpy(p[i], vertices + from, 16);
   }

   float x0 = p[0][0], x1 = x0, y0 = p[0][1], y1 = y0;
   for (unsigned i = 0; i < 6; i++) {
      if (!isfinite(p[i][0]) || !isfinite(p[i][1]) || p[i][2] != 0.0f || p[i][3] != 1.0f)
         return false;
      x0 = MIN2(x0, p[i][0]);
      x1 = MAX2(x1, p[i][0]);
      y0 = MIN2(y0, p[i][1]);
      y1 = MAX2(y1, p[i][1]);
   }
   /* each triangle has three of the four corners, and the ones they miss are opposite */
   unsigned corners[2] = { 0, 0 };
   for (unsigned i = 0; i < 6; i++) {
      if ((p[i][0] != x0 && p[i][0] != x1) || (p[i][1] != y0 && p[i][1] != y1))
         return false;
      corners[i / 3] |= 1u << ((p[i][0] == x1) | (p[i][1] == y1) << 1);
   }
   if (!(x0 < x1 && y0 < y1) || !((corners[0] == 0xe && corners[1] == 0x7) || (corners[0] == 0x7 && corners[1] == 0xe) ||
                                  (corners[0] == 0xd && corners[1] == 0xb) || (corners[0] == 0xb && corners[1] == 0xd)))
      return false;

   float m[16];
   memcpy(m, matrix + table[2].offset, sizeof m);
   if (m[1] != 0.0f || m[2] != 0.0f || m[3] != 0.0f || m[4] != 0.0f || m[6] != 0.0f || m[7] != 0.0f || !(m[15] > 0.0f) ||
       !(m[14] >= 0.0f && m[14] <= m[15]))
      return false;
   const float ax = (m[0] * x0 + m[12]) / m[15], bx = (m[0] * x1 + m[12]) / m[15];
   const float ay = (m[5] * y0 + m[13]) / m[15], by = (m[5] * y1 + m[13]) / m[15];
   if (!isfinite(ax) || !isfinite(bx) || !isfinite(ay) || !isfinite(by))
      return false;
   out[0] = MIN2(ax, bx);
   out[1] = MIN2(ay, by);
   out[2] = MAX2(ax, bx);
   out[3] = MAX2(ay, by);
   return true;
}
