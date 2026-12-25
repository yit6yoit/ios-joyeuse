/* SPDX-License-Identifier: MIT */
/* joyeuse: what a later opaque layer hides is not drawn.
 *
 * CoreAnimation paints whole-screen layers on top of each other: under the home screen's wallpaper lie four plain fills of the whole
 * screen, each 1.4 to 1.8 ms on this chip, in every picture. Apple's GPUs find out by themselves what is seen; this one draws all of it.
 * 27 % of the drawing time on the home pages, 30 % in the Notification Centre, 19 % in the Control Centre (2026-12-25).
 *
 * A draw's commands lie in memory until the pass is handed to the kernel. So each draw is noted with the pixels it can touch, and when an
 * opaque rectangle comes that covers one of them, that one's draw packet is turned into a CP_NOP of the same length. All state stays, and
 * so does everything between the two: such a draw could only have used the hidden pixel for the same pixel, which is painted over too.
 * The rectangle comes with the draw (sweet_quad.h). SWEET_HIDDEN=0 turns it off, 2 also counts. */
#define SWEET_DRAWN_MAX 128

extern "C" int sweet_live_hidden;   /* "hidden=N" in sweet-native-live, for a program that is running; -1: as started */

static inline int
sweet_hidden_mode(void)
{
   static int mode = -1;
   if (mode < 0) {
      const char *e = getenv("SWEET_HIDDEN");
      mode = e && *e ? atoi(e) : 1;
   }
   return sweet_live_hidden >= 0 ? sweet_live_hidden : mode;
}

/* First pixel whose centre is not left of `edge`. The GPU rounds corners to 1/256 pixel by its own sums: 1/64 either way is left open. */
static inline int
sweet_first_pixel(float edge, float slack)
{
   return (int)ceilf(CLAMP(edge, -30000.0f, 30000.0f) - 0.5f + slack);
}

/* Not from the variant: its num_ibos and has_ssbo count the buffers a program only reads, too, which nearly all of CoreAnimation's do. */
static inline bool
sweet_writes_memory(void *state)
{
   const struct shader_info *info = ir3_get_shader_info((struct ir3_shader_state *)state);
   return !info || info->writes_memory;
}

static void
sweet_hide(struct fd_context *ctx, const struct pipe_draw_info *info, struct fd6_emit *emit, uint32_t *head, unsigned words,
           bool simple) assert_dt
{
   struct fd_batch *batch = ctx->batch;
   const struct pipe_framebuffer_state *pfb = &batch->framebuffer;
   const struct fd6_blend_stateobj *blend = fd6_blend_stateobj(ctx->blend);
   const struct fd6_zsa_stateobj *zsa = fd6_zsa_stateobj(ctx->zsa);
   const struct pipe_rasterizer_state *rast = ctx->rasterizer;
   const struct fd6_program_state *prog = fd6_emit_get_prog(emit);
   const struct ir3_shader_variant *fs = emit->fs;

   if (!blend || !zsa || !rast || batch->nondraw)
      return;

   /* the colour targets it writes, and those where nothing of what was there before is left */
   unsigned writes = 0, replaces = 0;
   for (unsigned i = 0; i < pfb->nr_cbufs && i < 8; i++) {
      const struct pipe_rt_blend_state *rt = &blend->base.rt[blend->base.independent_blend_enable ? i : 0];
      const unsigned parts = prog->mrt_components >> (i * 4) & 0xf;
      if (!pfb->cbufs[i] || !rt->colormask || !parts)
         continue;
      writes |= 1u << i;
      if (!rt->blend_enable && rt->colormask == 0xf && parts == 0xf)
         replaces |= 1u << i;
   }
   if (blend->use_dual_src_blend) {
      writes = 0xff;
      replaces = 0;
   }
   if (!writes)
      return;

   const struct pipe_scissor_state *sc = fd_context_get_scissor(ctx);
   int box[4] = { sc->minx, sc->miny, sc->maxx + 1, sc->maxy + 1 };   /* the most it can touch */
   int full[4] = { box[0], box[1], box[2], box[3] };                  /* what it surely fills */
   const bool quad = info->sweet_quad != NULL;
   if (quad) {
      const struct pipe_viewport_state *vp = &ctx->viewport[0];
      const float ax = info->sweet_quad[0] * vp->scale[0] + vp->translate[0], bx = info->sweet_quad[2] * vp->scale[0] + vp->translate[0];
      const float ay = info->sweet_quad[1] * vp->scale[1] + vp->translate[1], by = info->sweet_quad[3] * vp->scale[1] + vp->translate[1];
      const float x0 = MIN2(ax, bx), x1 = MAX2(ax, bx), y0 = MIN2(ay, by), y1 = MAX2(ay, by), slack = 1.0f / 64;
      box[0] = MAX2(box[0], sweet_first_pixel(x0, -slack));
      box[1] = MAX2(box[1], sweet_first_pixel(y0, -slack));
      box[2] = MIN2(box[2], sweet_first_pixel(x1, slack));
      box[3] = MIN2(box[3], sweet_first_pixel(y1, slack));
      full[0] = MAX2(full[0], sweet_first_pixel(x0, slack));
      full[1] = MAX2(full[1], sweet_first_pixel(y0, slack));
      full[2] = MIN2(full[2], sweet_first_pixel(x1, -slack));
      full[3] = MIN2(full[3], sweet_first_pixel(y1, -slack));
   }

   const bool tests = pfb->zsbuf && (zsa->base.depth_enabled || zsa->base.stencil[0].enabled || zsa->base.stencil[1].enabled);
   static unsigned long drawn, hidden, noted, why[8];   /* why: rectangles, those that hide what is under them, and what stopped the others */
   drawn++;
   if (quad) {
      why[0]++;
      if (!simple)
         why[2]++;
      else if (!replaces)
         why[3]++;
      else if (tests || zsa->alpha_test || pfb->samples > 1)
         why[4]++;
      else if (fs->fb_read || fs->has_kill || fs->writes_pos || fs->writes_smask || fs->writes_stencilref)
         why[5]++;
      else if (rast->cull_face != PIPE_FACE_NONE || rast->clip_plane_enable)
         why[6]++;
   }

   if (quad && simple && replaces && full[0] < full[2] && full[1] < full[3] && !tests && !zsa->alpha_test && pfb->samples <= 1 &&
       !blend->base.logicop_enable && !blend->base.alpha_to_coverage && (ctx->sample_mask & 1) && !fs->fb_read && !fs->has_kill &&
       !fs->writes_pos && !fs->writes_smask && !fs->writes_stencilref && rast->cull_face == PIPE_FACE_NONE && !rast->rasterizer_discard &&
       rast->fill_front == PIPE_POLYGON_MODE_FILL && rast->fill_back == PIPE_POLYGON_MODE_FILL && !rast->clip_plane_enable) {
      unsigned kept = 0;
      why[1]++;
      why[7] += batch->sweet_drawn_count;
      for (unsigned i = 0; i < batch->sweet_drawn_count; i++) {
         struct sweet_drawn *old = &batch->sweet_drawn[i];
         if (!(old->writes & ~replaces) && old->box[0] >= full[0] && old->box[1] >= full[1] && old->box[2] <= full[2] &&
             old->box[3] <= full[3]) {
            *old->head = pm4_pkt7_hdr(CP_NOP, old->words - 1);
            hidden++;
            continue;
         }
         if (kept != i)
            batch->sweet_drawn[kept] = *old;
         kept++;
      }
      batch->sweet_drawn_count = kept;
   }
   if (unlikely(sweet_hidden_mode() > 1) && drawn % 4096 == 0)
      fprintf(stderr,
              "SweetNativeMetal: HIDDEN %lu of %lu draws left out, %lu noted; %lu rectangles, %lu hide (over %lu draws); not simple %lu, not opaque %lu, "
              "tests %lu, shader %lu, culled %lu\n",
              hidden, drawn, noted, why[0], why[1], why[7], why[2], why[3], why[4], why[5], why[6]);

   /* May it be left out itself? Not when it does more than paint: depth, stencil, memory, or a count somebody asked for. */
   if (!simple || (pfb->zsbuf && zsa->writes_zs) || fs->writes_pos || fs->writes_stencilref || sweet_writes_memory(ctx->prog.fs) ||
       sweet_writes_memory(ctx->prog.vs) || ctx->occlusion_queries_active || !list_is_empty(&ctx->hw_active_queries) ||
       !list_is_empty(&ctx->acc_active_queries))
      return;
   if (batch->sweet_drawn_count == SWEET_DRAWN_MAX) {   /* forget the oldest half */
      memmove(batch->sweet_drawn, batch->sweet_drawn + SWEET_DRAWN_MAX / 2, sizeof(batch->sweet_drawn) / 2);
      batch->sweet_drawn_count = SWEET_DRAWN_MAX / 2;
   }
   noted++;
   struct sweet_drawn *now = &batch->sweet_drawn[batch->sweet_drawn_count++];
   now->head = head;
   now->words = words;
   now->writes = writes;
   for (unsigned i = 0; i < 4; i++)
      now->box[i] = CLAMP(box[i], -32768, 32767);
}
