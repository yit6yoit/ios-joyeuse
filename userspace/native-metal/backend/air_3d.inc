/* SPDX-License-Identifier: MIT
 * What 3D needs beyond the 2D interface this backend was written for (joyeuse 3D part): raster state per draw,
 * stand-ins for resources nobody bound, GPU-independent reads of indirect arguments. Included in air_metal.c
 * right before native_render_draw. */

/* ---- raster state ------------------------------------------------------------------------------------------- */

static bool
native_shader_writes_psize(nir_shader *vs)
{
   nir_foreach_shader_out_variable(var, vs)
      if (var->data.location == VARYING_SLOT_PSIZ)
         return true;
   return (vs->info.outputs_written & VARYING_BIT_PSIZ) != 0;
}

/* Metal keeps culling, winding, fill mode, depth bias and depth clip mode on the encoder, Gallium in one state
 * object: made on demand and kept with the device. The viewport's negative y scale puts clip y = +1 in row 0, so
 * a triangle keeps the winding it has on the screen and MTLWindingCounterClockwise is Gallium's front_ccw. */
static void *
native_rasterizer(struct rwa_device *d, const struct rwa_render *render, const struct rwa_draw *draw, unsigned samples)
{
   struct native_rast_key key;
   memset(&key, 0, sizeof key);
   key.cull = draw->native_cull & 3;
   key.ccw = draw->native_winding == 1;
   key.lines = draw->native_fill == 1;
   key.clamp = draw->native_depth_clamp == 1;
   key.samples = samples > 1;
   key.psize = render->native_writes_psize;
   key.clip = render->native_clip_planes;
   key.discard = render->shape.native_raster_off != 0;
   for (unsigned i = 0; i < 3; i++)
      key.bias[i] = isfinite(draw->native_depth_bias[i]) ? draw->native_depth_bias[i] + 0.0f : 0.0f;
   for (unsigned i = 0; i < d->native_rast_count; i++)
      if (!memcmp(&d->native_rast[i].key, &key, sizeof key))
         return d->native_rast[i].cso;

   const bool bias = key.bias[0] != 0 || key.bias[1] != 0;
   const unsigned fill = key.lines ? PIPE_POLYGON_MODE_LINE : PIPE_POLYGON_MODE_FILL;
   void *cso = d->pipe->create_rasterizer_state(d->pipe, &(struct pipe_rasterizer_state){
      .cull_face = key.cull == 1 ? PIPE_FACE_FRONT : key.cull == 2 ? PIPE_FACE_BACK : PIPE_FACE_NONE,
      .front_ccw = key.ccw, .fill_front = fill, .fill_back = fill,
      .half_pixel_center = 1, .bottom_edge_rule = 1, .line_width = 1.0f, .point_size = 1.0f,
      .point_size_per_vertex = key.psize, .point_quad_rasterization = 1,
      .sprite_coord_mode = PIPE_SPRITE_COORD_UPPER_LEFT,
      .offset_tri = bias, .offset_line = bias, .offset_point = bias,
      .offset_units = key.bias[0], .offset_scale = key.bias[1], .offset_clamp = key.bias[2],
      .depth_clip_near = !key.clamp, .depth_clip_far = !key.clamp, .depth_clamp = key.clamp,
      .clip_plane_enable = key.clip,
      .clip_halfz = 1, .scissor = 1, .multisample = key.samples, .rasterizer_discard = key.discard });
   if (!cso)
      return render->rast;
   unsigned at;
   if (d->native_rast_count < ARRAY_SIZE(d->native_rast)) {
      at = d->native_rast_count++;
   } else {
      /* full: the oldest goes. It may be the bound one, so the new one is bound before it is deleted. */
      at = d->native_rast_next++ % ARRAY_SIZE(d->native_rast);
      d->pipe->bind_rasterizer_state(d->pipe, cso);
      d->pipe->delete_rasterizer_state(d->pipe, d->native_rast[at].cso);
   }
   d->native_rast[at].key = key;
   d->native_rast[at].cso = cso;
   return cso;
}

/* The fragment stage of a pipeline without a fragment function (depth-only passes: shadow maps, z pre-pass). */
static nir_shader *
native_empty_fragment(const nir_shader_compiler_options *options)
{
   nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_FRAGMENT, options, "no fragment function");
   return b.shader;
}

/* ---- reading GPU memory at the point of a command ------------------------------------------------------------- */

/* The bytes of a buffer as the commands before this one leave them. A write the GPU still owes is waited for by
 * the driver (its map flushes the batch that writes it); otherwise this is a copy out of shared memory. */
static bool
native_peek(struct rwa_device *d, struct rwa_buffer *b, size_t offset, size_t size, void *out)
{
   if (!b || offset > b->size || size > b->size - offset)
      return false;
   struct pipe_box box = { .x = (int)offset, .width = (int)size, .height = 1, .depth = 1 };
   struct pipe_transfer *xfer = NULL;
   const void *map = d->pipe->buffer_map(d->pipe, b->res, 0, PIPE_MAP_READ, &box, &xfer);
   if (!map)
      return false;
   memcpy(out, map, size);
   d->pipe->buffer_unmap(d->pipe, xfer);
   return true;
}

/* ---- resources nobody bound ------------------------------------------------------------------------------------ */

/* Metal lets a draw run with an argument unset, or with a texture of the wrong kind: the shader reads zeros. This
 * library refused the draw, and with it the whole command buffer. Now the slot gets an object of the declared
 * kind that holds zeros. */
#define NATIVE_NULL_BUFFER_BYTES 65536u
static struct rwa_buffer *
native_null_buffer(struct rwa_device *d)
{
   if (!d->native_null_buffer) {
      char why[128];
      d->native_null_buffer = rwa_buffer_create(d, NATIVE_NULL_BUFFER_BYTES, why, sizeof why);
      if (d->native_null_buffer && rwa_buffer_map(d->native_null_buffer))
         memset(rwa_buffer_map(d->native_null_buffer), 0, NATIVE_NULL_BUFFER_BYTES);
   }
   return d->native_null_buffer;
}

static struct rwa_sampler *
native_null_sampler(struct rwa_device *d)
{
   if (!d->native_null_sampler) {
      char why[128];
      const struct rwa_sampler_state st = { .normalized_coordinates = 1, .lod_max = 1000.0f, .max_anisotropy = 1 };
      d->native_null_sampler = rwa_sampler_create(d, &st, why, sizeof why);
   }
   return d->native_null_sampler;
}

static struct rwa_texture *
native_null_texture(struct rwa_device *d, const struct rwa_slot *s)
{
   unsigned type = RWA_TYPE_2D, el = 0, format = 70;   /* RGBA8Unorm */
   nir_alu_type want;
   const char *word;
   if (s->shape_known && !metal_texture_type(s->dim, s->is_array, &type))
      return NULL;
   if (slot_element(s, &want, &word, NULL)) {
      want = nir_alu_type_get_base_type(want);
      if (want == nir_type_uint) { el = 1; format = 73; }
      else if (want == nir_type_int) { el = 2; format = 74; }
   }
   if (s->shadow) { el = 3; format = 252; }
   if (type >= ARRAY_SIZE(d->native_null_texture))
      return NULL;
   struct rwa_texture **slot = &d->native_null_texture[type][el];
   if (*slot)
      return *slot;
   const bool ms = type == RWA_TYPE_2D_MULTISAMPLE || type == RWA_TYPE_2D_MULTISAMPLE_ARRAY;
   const struct rwa_texture_shape shape = {
      .pixel_format = format, .type = type, .width = AIR_NULL_TEXTURE_WIDTH,
      .height = type == RWA_TYPE_1D || type == RWA_TYPE_1D_ARRAY ? 1 : type == RWA_TYPE_CUBE || type == RWA_TYPE_CUBE_ARRAY ?
                AIR_NULL_TEXTURE_WIDTH : AIR_NULL_TEXTURE_HEIGHT, .depth = 1, .array_length = 1, .mip_levels = 1,
      .sample_count = ms ? 4 : 1,
      .usage = RWA_USAGE_SHADER_READ | (ms || el == 3 ? RWA_USAGE_RENDER_TARGET : RWA_USAGE_SHADER_WRITE),
   };
   char why[256];
   *slot = rwa_texture_create(d, &shape, why, sizeof why);
   if (!*slot) {
      static unsigned told;
      if (told++ < 4)
         fprintf(stderr, "SweetNativeMetal: no stand-in texture of type %u: %s\n", type, why);
      return NULL;
   }
   if (!ms && el != 3) {
      static const uint8_t zero[AIR_NULL_TEXTURE_WIDTH * AIR_NULL_TEXTURE_WIDTH * 4];
      for (unsigned layer = 0; layer < (*slot)->layers; layer++)
         rwa_texture_write(*slot, 0, layer, NULL, NULL, zero, AIR_NULL_TEXTURE_WIDTH * 4, why, sizeof why);
   }
   return *slot;
}

/* A copy of a stage's bindings with every hole the shader would read filled in. */
static const struct rwa_bindings *
native_complete_bindings(struct rwa_device *d, const struct air_shader_info *info, const struct rwa_slot *slots,
                         const struct rwa_bindings *in, const struct rwa_buffer_bind **table, unsigned *table_count,
                         const char *name, struct native_bindings *out)
{
   memset(out, 0, sizeof *out);
   out->b = *in;
   for (unsigned i = 0; i < ARRAY_SIZE(out->buffers); i++) {
      if (in->buffers && i < in->buffer_count)
         out->buffers[i] = in->buffers[i];
      if (*table && i < *table_count)
         out->table[i] = (*table)[i];
   }
   for (unsigned i = 0; i < ARRAY_SIZE(out->textures); i++) {
      if (in->textures && i < in->texture_count)
         out->textures[i] = in->textures[i];
      if (in->samplers && i < in->sampler_count)
         out->samplers[i] = in->samplers[i];
   }
   out->b.buffers = out->buffers;
   out->b.textures = out->textures;
   out->b.samplers = out->samplers;
   out->b.buffer_count = MAX2(in->buffer_count, 1);
   out->b.texture_count = in->texture_count;
   out->b.sampler_count = in->sampler_count;
   static unsigned told;
   for (unsigned i = 0; i < info->num_resources; i++) {
      const struct air_resource *r = &info->resources[i];
      if (r->argbuf_set != ~0u || (r->kind == AIR_RESOURCE_SAMPLER && r->inline_sampler))
         continue;
      switch (r->kind) {
      case AIR_RESOURCE_CONSTANT_BUFFER:
      case AIR_RESOURCE_DEVICE_BUFFER:
         if (r->index >= ARRAY_SIZE(out->buffers))
            break;
         if (!out->buffers[r->index] || out->table[r->index].offset > out->buffers[r->index]->size) {
            if (told < 24 && ++told)
               fprintf(stderr, "SweetNativeMetal: %s: buffer %u is %s: zeros\n", name, r->index,
                       out->buffers[r->index] ? "bound past its end" : "not bound");
            out->buffers[r->index] = native_null_buffer(d);
            out->table[r->index] = (struct rwa_buffer_bind){ 0 };
         }
         out->b.buffer_count = MAX2(out->b.buffer_count, r->index + 1);
         break;
      case AIR_RESOURCE_TEXTURE:
      case AIR_RESOURCE_IMAGE: {
         if (r->index >= ARRAY_SIZE(out->textures))
            break;
         struct rwa_texture *t = out->textures[r->index];
         char why[320] = "not bound";
         const bool stored = r->kind == AIR_RESOURCE_IMAGE;
         if (!t || (stored && !t->shader_write) || !texture_fits(t, &slots[r->index], name, r->index, why, sizeof why)) {
            struct rwa_texture *z = native_null_texture(d, &slots[r->index]);
            if (told < 24 && ++told)
               fprintf(stderr, "SweetNativeMetal: %s: texture %u reads zeros: %s\n", name, r->index,
                       t && stored && !t->shader_write ? "made without shader write" : why);
            if (z)
               out->textures[r->index] = z;
         }
         out->b.texture_count = MAX2(out->b.texture_count, r->index + 1);
         break;
      }
      case AIR_RESOURCE_SAMPLER:
         if (r->index >= ARRAY_SIZE(out->samplers))
            break;
         if (!out->samplers[r->index])
            out->samplers[r->index] = native_null_sampler(d);
         out->b.sampler_count = MAX2(out->b.sampler_count, r->index + 1);
         break;
      default:
         break;
      }
   }
   *table = out->table;
   *table_count = ARRAY_SIZE(out->table);
   return &out->b;
}

static void
native_3d_close(struct rwa_device *d)
{
   for (unsigned i = 0; i < d->native_rast_count; i++)
      d->pipe->delete_rasterizer_state(d->pipe, d->native_rast[i].cso);
   d->native_rast_count = 0;
   for (unsigned t = 0; t < ARRAY_SIZE(d->native_null_texture); t++)
      for (unsigned e = 0; e < ARRAY_SIZE(d->native_null_texture[0]); e++)
         if (d->native_null_texture[t][e])
            rwa_texture_destroy(d->native_null_texture[t][e]);
   if (d->native_null_buffer)
      rwa_buffer_destroy(d->native_null_buffer);
   if (d->native_null_sampler)
      rwa_sampler_destroy(d->native_null_sampler);
}
