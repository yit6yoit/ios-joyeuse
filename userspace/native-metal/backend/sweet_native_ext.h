/* SPDX-License-Identifier: MIT */
#ifndef SWEET_NATIVE_METAL_EXT_H
#define SWEET_NATIVE_METAL_EXT_H
#include "air_metal.h"
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define SWEET_NATIVE_METAL_ABI 0x53574e01u
unsigned rwa_native_abi(void);
struct rwa_library;
struct rwa_library *rwa_library_open(const void *, size_t, char *, size_t);
void rwa_library_close(struct rwa_library *);
unsigned rwa_library_count(const struct rwa_library *);
const char *rwa_library_name(const struct rwa_library *, unsigned);
int rwa_library_function(const struct rwa_library *, unsigned, const void **, size_t *, unsigned *);
/* Constant bytes are packed little endian. The AIR frontend supports up to
 * 64 bits, including small vectors such as QuartzCore's uchar3 opcodes. */
struct rwa_constant { unsigned index; const char *name; uint64_t bits; unsigned bytes; };
int rwa_set_constants(struct rwa_device *, unsigned stage, const struct rwa_constant *, unsigned, char *, size_t);
/* One context transaction per committed Metal command buffer. end waits once,
 * including the prefix of a command buffer whose later encoding was refused. */
int rwa_barrier(struct rwa_device *, char *, size_t);
int sweet_transport_command_begin(void);
void sweet_transport_command_end(void);
uint64_t sweet_transport_submitted_fence(void);
int sweet_transport_poll_fence(uint64_t);
int sweet_transport_wait_fence(uint64_t, uint64_t ns);
int rwa_command_begin(struct rwa_device *, char *, size_t);
int rwa_command_end(struct rwa_device *, char *, size_t);
/* Asynchronous end: hands the transaction to the GPU without waiting and
 * returns the kernel fence that retires it. rwa_command_poll answers 0 when
 * that fence has retired (GPU-written imports returned to the CPU), 1 while
 * pending, -1 on failure or when give_up is set and it is still pending. */
int rwa_command_submit(struct rwa_device *, uint64_t *, char *, size_t);
int rwa_command_poll(struct rwa_device *, uint64_t, bool, char *, size_t);
void rwa_texture_layout(const struct rwa_texture *, char out[4]);   /* L, T or C and s, see fd_resource_say_layout */
bool rwa_command_ask_only(void);   /* ask and sleep in between (the default); SWEET_POLL=0: rwa_command_wait waits in the kernel */
int rwa_command_wait(struct rwa_device *, uint64_t, uint64_t ns, bool, char *, size_t);
/* 26c: levels/layers (may be NULL = level 0, layer 0) are the colour attachments' MTLRenderPass level/slice */
int rwa_clear(struct rwa_device *, struct rwa_texture *const *, unsigned, unsigned,
              const float [8][4], struct rwa_texture *, const float *, const unsigned *,
              const unsigned *levels, const unsigned *layers, unsigned depth_level, unsigned depth_layer, char *, size_t);
/* MTLLoadActionDontCare / MTLStoreActionDontCare: the contents of these colour targets are not needed (from here on
 * until something writes them), so the tile memory is neither filled from nor written back to them. Whole
 * one-level one-layer textures only; others are left alone. Always succeeds. */
void rwa_discard(struct rwa_device *, struct rwa_texture *const *, unsigned count, unsigned mask);
void rwa_discard_depth(struct rwa_device *, struct rwa_texture *);   /* depth and stencil both */
/* MTLBlitCommandEncoder primitives (26c: the donor had no blit encoder, so QuartzCore's copies were dropped).
 * Origins/sizes are {x, y, z}; slice is the array layer (or cube face). Inside a command transaction they are
 * recorded on the context; outside one they finish before returning. */
int rwa_copy_texture(struct rwa_device *, struct rwa_texture *src, unsigned src_slice, unsigned src_level,
                     const unsigned src_origin[3], const unsigned size[3], struct rwa_texture *dst,
                     unsigned dst_slice, unsigned dst_level, const unsigned dst_origin[3], char *, size_t);
int rwa_generate_mipmaps(struct rwa_device *, struct rwa_texture *, char *, size_t);
int rwa_copy_buffer(struct rwa_device *, struct rwa_buffer *src, size_t src_offset, struct rwa_buffer *dst,
                    size_t dst_offset, size_t size, char *, size_t);
int rwa_fill_buffer(struct rwa_device *, struct rwa_buffer *, size_t offset, size_t size, uint8_t value, char *, size_t);
/* 26c: a view of levels [first_level, +levels) and layers [first_layer, +layers) of a texture, same format; it
 * shares the parent's resource (a reference of its own). NULL and a sentence when the range is outside. */
struct rwa_texture *rwa_texture_view(struct rwa_texture *parent, unsigned first_level, unsigned levels,
                                     unsigned first_layer, unsigned layers, char *, size_t);
/* 3D: a view with a pixel format, a type and a channel order of its own. format/type 0 = the parent's; swizzle
 * holds MTLTextureSwizzle values or is NULL. */
struct rwa_texture *rwa_texture_view_as(struct rwa_texture *parent, unsigned pixel_format, unsigned type, bool has_type,
                                        unsigned first_level, unsigned levels, unsigned first_layer, unsigned layers,
                                        const uint8_t swizzle[4], char *, size_t);
/* MTLStoreActionMultisampleResolve and friends: the samples of src become one value per texel of dst. */
int rwa_resolve(struct rwa_device *, struct rwa_texture *src, unsigned src_layer, struct rwa_texture *dst,
                unsigned dst_level, unsigned dst_layer, char *, size_t);
/* -copyFromBuffer:...toTexture: and back. aspect 0 = the whole texel, 1 = depth, 2 = stencil of a combined format. */
struct rwa_buffer_image {
   struct rwa_buffer *buffer; size_t offset, row_bytes, image_bytes;
   struct rwa_texture *texture; unsigned slice, level, origin[3], size[3], aspect;
};
int rwa_copy_buffer_image(struct rwa_device *, const struct rwa_buffer_image *, bool to_texture, char *, size_t);
/* Visibility results: begin counts the samples that pass from here on; end stores the count (64 bits). */
int rwa_visibility_begin(struct rwa_device *, char *, size_t);
int rwa_visibility_end(struct rwa_device *, struct rwa_buffer *, size_t offset, char *, size_t);
/* The contents of a buffer at this point of the commands (indirect dispatch arguments). */
int rwa_buffer_peek(struct rwa_device *, struct rwa_buffer *, size_t offset, size_t size, void *, char *, size_t);
/* A buffer that shares its pages with nothing else, for memory an app brings itself. */
struct rwa_buffer *rwa_buffer_create_alone(struct rwa_device *, size_t size, char *, size_t);
/* A texture made of a buffer's bytes; offset and row_bytes go by 64. The caller keeps the buffer alive. */
struct rwa_texture *rwa_texture_over_buffer(struct rwa_device *, const struct rwa_texture_shape *, struct rwa_buffer *,
                                            size_t offset, unsigned row_bytes, char *, size_t);
bool rwa_pixel_format_usable(struct rwa_device *, unsigned pixel_format, unsigned samples, bool render, bool write);
unsigned rwa_texture_levels(const struct rwa_texture *);
/* What a function takes, as JSON text (air_reflect.inc); rwa_reflect_free it. */
char *rwa_reflect(const void *air, size_t);
void rwa_reflect_free(char *);
unsigned rwa_texture_slices(const struct rwa_texture *);
#ifdef __cplusplus
}
#endif
#endif
