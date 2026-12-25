#!/usr/bin/env python3
"""Build the direct AIR/freedreno SweetNativeMetal.bundle (macOS, iOS SDK).

This driver has no metal2vulkan or Turnip dependency. Sources are pinned and
exported into a fresh private directory, then adapted by prepare-sweet-native-
metal.py. --prepare-only works on Linux for inspecting/reviewing generated code.
A local --donor-repo is read with git archive at the pinned revision, never edited.
"""
from pathlib import Path
import argparse
import hashlib
import json
import os
import plistlib
import shutil
import subprocess
import sys
import tarfile
import urllib.request

ROOT=Path(__file__).resolve().parents[1]
NATIVE=ROOT/'userspace/native-metal'
INPUTS=json.loads((NATIVE/'inputs.json').read_text())
WORK=ROOT/'research/sweet-native-metal-build'
CHECKS=os.environ.get('SWEET_CHECKS')=='1'   # a build that watches itself, see adapt_checks

def run(*args,**kw):
    print('+',' '.join(str(v) for v in args),flush=True)
    return subprocess.run([str(v) for v in args],check=True,**kw)

def output(*args,**kw):
    return subprocess.check_output([str(v) for v in args],text=True,**kw).strip()

def logged(path,*args,**kwargs):
    with path.open('w') as log:
        try:run(*args,stdout=log,stderr=subprocess.STDOUT,**kwargs)
        except subprocess.CalledProcessError:
            log.flush()
            print('\n'.join(path.read_text(errors='replace').splitlines()[-100:]),flush=True)
            raise

def sha(path):
    digest=hashlib.sha256()
    with Path(path).open('rb') as stream:
        for block in iter(lambda:stream.read(1024*1024),b''):digest.update(block)
    return digest.hexdigest()

def export_donor(repo):
    if repo is None:
        repo=WORK/'donor-git'
        run('git','init','-q',repo)
        run('git','-C',repo,'fetch','--depth=1',INPUTS['donor_repository'],INPUTS['donor_commit'])
    revision=output('git','-C',repo,'rev-parse',INPUTS['donor_commit']+'^{commit}')
    if revision!=INPUTS['donor_commit']:raise SystemExit('Donor pin mismatch')
    archive=WORK/'donor.tar'
    with archive.open('wb') as stream:
        run('git','-C',repo,'archive',revision,'LICENSE','tools/mesa',
            'userland/src/redwoodmetal.m','userland/src/redwood_drawable.h',
            'userland/src/redwooddrawable.m',stdout=stream)
    donor=WORK/'donor';donor.mkdir()
    with tarfile.open(archive) as tar:tar.extractall(donor,filter='data')
    run(sys.executable,ROOT/'tools/prepare-sweet-native-metal.py',donor)
    return donor

def exact(text,old,new,count=1):
    if text.count(old)!=count:raise SystemExit(f'Mesa context changed ({text.count(old)} matches): {old[:90]!r}')
    return text.replace(old,new)

def adapt_submit_merging(mesa):
    """Merge a Metal command's Gallium batch submits into one NativeAdreno ioctl.

    1a6b5dd active traces: ~7 ioctls per command buffer, 2.0s of 5s inside the
    submit ioctl. 0172 SubmitResources publishes every listed resource on every
    call, walking each imported IOSurface's pages (kernelMaintainsImport only
    covers the legacy publishMapped path), so per-ioctl cost is fixed and large.
    Upstream refuses to defer submits naming shared BOs (implicit-sync rule) or
    more than 30 BOs, so CoreAnimation batches were never merged.
    NativeAdreno has no kernel implicit sync. CPU access still flushes deferred
    work first (fd_bo_cpu_prep -> bo_flush), and fence waits flush through
    fd_pipe_wait; no_implicit_sync stays false so shared-BO CPU_PREP still
    reaches the transport's cache ownership path. Deferred submits keep their
    BO references until merged. A merged list stays within one ABI request
    (16 IBs) and the 1024-entry resource table, so the transport never resends
    a resource list for a second chunk.
    """
    p=mesa/'src/freedreno/drm/freedreno_ringbuffer_sp.c';s=p.read_text()
    s=exact(s,'''static bool
should_defer(struct fd_submit *submit)
{
   struct fd_submit_sp *fd_submit = to_fd_submit_sp(submit);

   /* if too many bo's, it may not be worth the CPU cost of submit merging: */
   if (fd_submit->nr_bos > 30)
      return false;

   /* On the kernel side, with 32K ringbuffer, we have an upper limit of 2k
    * cmds before we exceed the size of the ringbuffer, which results in
    * deadlock writing into the RB (ie. kernel doesn't finish writing into
    * the RB so it doesn't kick the GPU to start consuming from the RB)
    */
   if (submit->pipe->dev->deferred_cmds > 128)
      return false;

   return true;
}
''','''/* Sweet NativeAdreno: one SubmitResources request carries 16 IBs and 1024
 * resources. Every request revalidates and cache-publishes its whole list.
 */
#define SWEET_MERGE_MAX_CMDS 16
#define SWEET_MERGE_MAX_BOS 1024

/* Upper bound of the merged resource table if this not-yet-prepared submit
 * joined the deferred list: flush_prep appends one ring BO per cmd.
 */
static bool
sweet_merge_overflows(struct fd_device *dev, struct fd_submit *submit)
{
   if (list_is_empty(&dev->deferred_submits))
      return false;
   unsigned cmds = fd_ringbuffer_cmd_count(submit->primary);
   unsigned bos = to_fd_submit_sp(submit)->nr_bos + cmds;
   foreach_submit (deferred, &dev->deferred_submits)
      bos += to_fd_submit_sp(deferred)->nr_bos;
   return dev->deferred_cmds + cmds > SWEET_MERGE_MAX_CMDS ||
          bos > SWEET_MERGE_MAX_BOS;
}

static bool
should_defer(struct fd_submit *submit)
{
   struct fd_submit_sp *fd_submit = to_fd_submit_sp(submit);
   struct fd_device *dev = submit->pipe->dev;

   /* Earlier deferred work was flushed by sweet_merge_overflows() when this
    * submit would not fit beside it; refuse only a submit too large alone.
    */
   if (dev->deferred_cmds + fd_ringbuffer_cmd_count(submit->primary) > SWEET_MERGE_MAX_CMDS)
      return false;
   if (fd_submit->nr_bos > SWEET_MERGE_MAX_BOS)
      return false;

   return true;
}
''')
    s=exact(s,'''   if (!list_is_empty(&dev->deferred_submits) &&
       (last_submit(&dev->deferred_submits)->pipe != submit->pipe)) {
      flush_deferred_submits(dev);
   }
''','''   if (!list_is_empty(&dev->deferred_submits) &&
       ((last_submit(&dev->deferred_submits)->pipe != submit->pipe) ||
        sweet_merge_overflows(dev, submit))) {
      flush_deferred_submits(dev);
   }
''')
    s=exact(s,'''   if (!use_fence_fd && !has_shared && should_defer(submit)) {''',
'''   /* Sweet: shared IOSurface BOs are not a deferral barrier; see
    * build-sweet-native-metal.py adapt_submit_merging for the ordering rules.
    */
   (void)has_shared;
   if (!use_fence_fd && should_defer(submit)) {''')
    p.write_text(s)

def kernel_abi_header():
    """The kernel is authoritative: take NativeAdrenoABI.h, a new file in our 0100 patch."""
    rel='iokit/Kernel/arm/unixnu/NativeAdrenoABI.h'
    text=(ROOT/'xnu/patches/0100-joyeuse-adreno-metal.patch').read_text(encoding='utf-8')
    section=next((x for x in text.split('diff --git ')[1:] if x.split('\n',1)[0].endswith(' b/'+rel)),None)
    if section is None or 'new file mode' not in section:raise SystemExit('0100 does not create '+rel)
    body=section.split('\n@@',1)[1].split('\n',1)[1]
    header=WORK/'abi'/rel;header.parent.mkdir(parents=True)
    header.write_text('\n'.join(l[1:] for l in body.split('\n') if l.startswith('+'))+'\n')
    for required in ('NativeAdrenoMethodSubmitResources = 17','NativeAdrenoParamsCompositor4096 = 4',
                     'NativeAdrenoAbiMaxResources = 1024','sizeof(NativeAdrenoAbiSubmitResources) == 16808'):
        if required not in header.read_text():raise SystemExit('Kernel ABI header lost '+required)
    return header

def adapt_disk_cache(mesa):
    # 26c: the donor turns the ir3 disk cache off on Apple (no GNU build id in a Mach-O library), so every shader variant was compiled
    # on backboardd's render thread at its first draw after each start (spindump timeline: ir3/NIR/SHA1 inside 30-100 ms render stretches).
    # Key the cache on this build instead: a random id written into the source at build time, so a new build never reuses old shaders.
    import uuid
    p=mesa/'src/freedreno/ir3/ir3_disk_cache.c';text=p.read_text()
    needle="""#ifdef __APPLE__
   /* no build id in a Mach-O library to tell one build's shaders from another's: no cache */
   return;
#else"""
    if text.count(needle)!=1:raise SystemExit('ir3 disk cache Apple stub changed')
    text=text.replace(needle,"""#ifdef __APPLE__
   {
      /* Sweet: no GNU build id in Mach-O; key the cache on this library's own build */
      static const char id[] = "sweet-native-%s";
      const char *renderer = fd_dev_name(compiler->dev_id);
      struct mesa_sha1 c;
      uint8_t h[20];
      char timestamp[41];
      _mesa_sha1_init(&c);
      _mesa_sha1_update(&c, id, sizeof(id) - 1);
      _mesa_sha1_final(&c, h);
      _mesa_sha1_format(timestamp, h);
      compiler->disk_cache = disk_cache_create(renderer, timestamp, ir3_shader_debug_hash_key());
      return;
   }
#else"""%uuid.uuid4().hex)
    p.write_text(text)

def adapt_tex_prefetch(mesa):
    # 26c: the FS pre-dispatch texture fetch reads 0 for glass_background_no_bleed's shape map (dock and Search-pill
    # glass vanish after a home-screen scroll); the same read as an ordinary sam (nudged coordinates, explicit level or
    # texel fetch) is right. Cause of the bad prefetch not known. Off by default; IR3_SWEET_PREFETCH=1 in
    # /var/local/sweet-native-env turns it back on for comparison.
    p=mesa/'src/freedreno/ir3/ir3_nir_lower_tex_prefetch.c';text=p.read_text()
    needle="""   bool progress = false;

   assert(shader->info.stage == MESA_SHADER_FRAGMENT);
"""
    if text.count(needle)!=1:raise SystemExit('tex prefetch pass changed')
    text=text.replace(needle,needle+"""
   if (!getenv("IR3_SWEET_PREFETCH"))
      return false;
""")
    p.write_text('#include <stdlib.h>\n'+text)

def adapt_unused_targets(mesa):
    # QuartzCore binds a second colour target (its scratch/coverage target) to nearly every pass and masks it off in
    # most pipelines. Stock Mesa still runs every such draw with two targets. Count only the targets a draw can write
    # (shader output present and a non-zero write mask). SWEET_ALL_TARGETS=1 in sweet-native-env = old way.
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_emit.cc';text=p.read_text()
    text=exact(text,"""   if (blend->use_dual_src_blend)
      nr++;

   OUT_PKT4(ring, REG_A6XX_RB_FS_OUTPUT_CNTL0, 2);
""","""   if (blend->use_dual_src_blend)
      nr++;

   static int sweet_all_targets = -1;
   if (sweet_all_targets < 0)
      sweet_all_targets = getenv("SWEET_ALL_TARGETS") != NULL;
   if (!sweet_all_targets && !blend->use_dual_src_blend) {
      unsigned used = 0;
      for (unsigned i = 0; i < nr; i++) {
         const struct pipe_rt_blend_state *rt =
            &blend->base.rt[blend->base.independent_blend_enable ? i : 0];
         if (pfb->cbufs[i] && rt->colormask && (prog->mrt_components & (0xfu << (i * 4))))
            used = i + 1;
      }
      nr = used;
   }

   OUT_PKT4(ring, REG_A6XX_RB_FS_OUTPUT_CNTL0, 2);
""")
    text=exact(text,"""   mrt_components &= prog->mrt_components;
""","""   mrt_components &= prog->mrt_components;
   if (nr < 8)
      mrt_components &= (1u << (nr * 4)) - 1;
""")
    p.write_text('#include <stdlib.h>\n'+text)
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_context.cc';text=p.read_text()
    text=exact(text,"""                         FD_DIRTY_PROG | FD_DIRTY_BLEND_DUAL,
                      BIT(FD6_GROUP_PROG_FB_RAST));""","""                         FD_DIRTY_PROG | FD_DIRTY_BLEND_DUAL | FD_DIRTY_BLEND,
                      BIT(FD6_GROUP_PROG_FB_RAST));""")
    p.write_text(text)

def adapt_conversion_folding(mesa):
    # The pass that lets an instruction write the other register width by itself (so the conversion after it can go) also
    # took 16 to 8 bit conversions, which stay within the half registers. With a 16 to 32 bit one on the same value the
    # value moved to a full register and the 8 bit reader read the wrong place: RenderBox's stroke_lines_vertex,
    # uber_vertex and uber_fragment (line ends and flags of SwiftUI drawings).
    p=mesa/'src/freedreno/ir3/ir3_cf.c'
    p.write_text(exact(p.read_text(),"""       full_type(instr->cat1.src_type) != full_type(instr->cat1.dst_type))
      return false;
""","""       full_type(instr->cat1.src_type) != full_type(instr->cat1.dst_type))
      return false;

   /* 8 and 16 bit values both live in half registers: nothing to fold */
   if ((type_size(instr->cat1.src_type) <= 16) == (type_size(instr->cat1.dst_type) <= 16))
      return false;
"""))

def adapt_buffer_images(mesa):
    # -[MTLBuffer newTextureWithDescriptor:offset:bytesPerRow:]: a linear image in memory a buffer already has. Like
    # fd_resource_from_handle(), but the memory is the buffer's, and so is the record of who writes it, so that a pass that
    # reads the image waits for the one that wrote the buffer.
    p=mesa/'src/gallium/drivers/freedreno/freedreno_resource.c'
    p.write_text(exact(p.read_text(),"""static struct pipe_resource *
fd_resource_from_handle(struct pipe_screen *pscreen,
""","""struct pipe_resource *
fd_resource_over_buffer(struct pipe_screen *pscreen, const struct pipe_resource *tmpl,
                        struct pipe_resource *buffer, unsigned offset, unsigned stride);
struct pipe_resource *
fd_resource_over_buffer(struct pipe_screen *pscreen, const struct pipe_resource *tmpl,
                        struct pipe_resource *buffer, unsigned offset, unsigned stride)
{
   struct fd_resource *from = fd_resource(buffer);
   struct fd_resource *rsc = alloc_resource_struct(pscreen, tmpl);

   if (!rsc)
      return NULL;

   struct pipe_resource *prsc = &rsc->b.b;
   struct fdl_slice *slice = fd_resource_slice(rsc, 0);

   rsc->b.is_shared = true;
   fd_resource_layout_init(prsc);
   fd_resource_set_bo(rsc, fd_bo_ref(from->bo));
   fd_resource_tracking_reference(&rsc->track, from->track);
   rsc->internal_format = tmpl->format;
   rsc->layout.layer_first = true;
   rsc->layout.pitch0 = stride;
   rsc->layout.pitchalign = 6;
   slice->offset = offset;
   slice->size0 = stride * prsc->height0;

   if (fd_screen(pscreen)->layout_resource_for_modifier(rsc, DRM_FORMAT_MOD_LINEAR) < 0) {
      fd_resource_destroy(pscreen, prsc);
      return NULL;
   }
   rsc->valid = true;
   return prsc;
}

/* how an image lies in memory: L plain rows, T tiles, C compressed tiles; s: memory shared with others. For the record of draws. */
void fd_resource_say_layout(struct pipe_resource *prsc, char out[4]);
void
fd_resource_say_layout(struct pipe_resource *prsc, char out[4])
{
   const struct fd_resource *rsc = fd_resource(prsc);

   out[0] = rsc->layout.ubwc ? 'C' : rsc->layout.tile_mode ? 'T' : 'L';
   out[1] = rsc->b.is_shared ? 's' : 0;
   out[2] = 0;
}

static struct pipe_resource *
fd_resource_from_handle(struct pipe_screen *pscreen,
"""))

def adapt_depth_tiles(mesa):
    # The size of a tile: layout.cpp already counts every sample of a multisampled depth buffer, and Mesa multiplied it by
    # the samples once more. With four of them a tile was a quarter of what fits: 936 tiles for a full-screen pass of
    # Maps, too many for sorting the draws into them, so the GPU went through all 148 draws 936 times (0.2 s a picture).
    p=mesa/'src/gallium/drivers/freedreno/freedreno_gmem.c'
    text=exact(p.read_text(),"key->zsbuf_cpp[0] = rsc->layout.cpp * pfb->samples;",
        "/* layout.cpp includes the samples the buffer has by itself */\n      key->zsbuf_cpp[0] = rsc->layout.cpp / fd_resource_nr_samples(&rsc->b.b) * pfb->samples;")
    p.write_text(exact(text,"key->zsbuf_cpp[1] = rsc->stencil->layout.cpp * pfb->samples;",
        "key->zsbuf_cpp[1] = rsc->stencil->layout.cpp / fd_resource_nr_samples(&rsc->stencil->b.b) * pfb->samples;"))

def adapt_job_start(mesa):
    # An experiment for the black corners: a wait before the caches are emptied at the start of a job (SWEET_DESC with 16 in the sum).
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_emit.cc';s='extern "C" int sweet_desc_mode(void);\n'+p.read_text()
    s=exact(s,"""   if (CHIP == A6XX) {
      fd6_cache_inv<CHIP>(ctx, ring);
   } else {
""","""   if (CHIP == A6XX) {
      if (sweet_desc_mode() & 16)
         OUT_WFI5(ring);
      fd6_cache_inv<CHIP>(ctx, ring);
   } else {
""")
    p.write_text(s)

def adapt_fb_read_wait(mesa):
    # A shader that reads the colour target under it (Metal's [[color(n)]]) reads it through the texture cache. The donor
    # asks for a flush of the colour cache before the first such draw, but the flush is only a request: without a wait the
    # shader may run before it has arrived, and gets what the memory held before, i.e. the picture of an earlier frame or
    # nothing (zeros). Core Animation draws the shadows of the icons' names and the corners of widgets that way: black
    # boxes and old text, which stay in one of the screen's two pictures and so blink. Mesa's own framebuffer barrier
    # (fd6_texture_barrier) and its Vulkan driver wait as well.
    # SWEET_FB_READ_WAIT in sweet-native-env: 1 (normal) = before the first draw that reads the target, 2 = before every one, 3 and 4 = the
    # same with another wait between flush and invalidation, 0 = without. None of them cures the black corners of widgets (adapt_canvas_description).
    # "wait=N" in sweet-native-live does the same to a program that is running (native_live in sweet_native_ext.c).
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_draw.cc'
    p.write_text('#include <stdlib.h>\nextern "C" int sweet_live_fb_wait, sweet_desc_mode(void);\n'+exact(p.read_text(),"""   if (unlikely(emit.fs->fb_read) && !ctx->batch->prev_draw_read_fb)
      ctx->batch->barrier |= FD6_FLUSH_CCU_COLOR | FD6_INVALIDATE_CACHE;
""","""   if (unlikely(emit.fs->fb_read)) {
      static int sweet_wait = -1;
      if (sweet_wait < 0) {
         const char *e = getenv("SWEET_FB_READ_WAIT");
         sweet_wait = e && *e ? atoi(e) : 1;
      }
      const int wait = sweet_live_fb_wait >= 0 ? sweet_live_fb_wait : sweet_wait;
      if (!ctx->batch->prev_draw_read_fb || wait == 2 || wait == 4) {
         if (wait >= 3)
            fd6_emit_flushes<CHIP>(ctx, ctx->batch->draw, FD6_FLUSH_CCU_COLOR | FD6_WAIT_FOR_IDLE);
         ctx->batch->barrier |= (wait >= 3 ? 0 : FD6_FLUSH_CCU_COLOR) | FD6_INVALIDATE_CACHE |
                                (wait ? FD6_WAIT_FOR_IDLE : 0);
      }
   } else if (ctx->batch->prev_draw_read_fb && (sweet_desc_mode() & 4)) {
      ctx->batch->barrier |= FD6_WAIT_FOR_IDLE;
   }
"""))

def adapt_seen_descriptions(mesa):
    # SWEET_DESC with 64 in the sum: what does the GPU itself find where the description of a pass's own canvas lies? It copies the words at the start and at
    # the end of the job, and they are compared with what was written. And is the program's view of that memory cacheable (256 reads one after the
    # other take some 30 us from memory, under 1 us from a cache)? 128 = every 500th one is expected wrongly on purpose: the check must notice.
    p=mesa/'src/gallium/drivers/freedreno/freedreno_util.h'
    p.write_text(exact(p.read_text(),"""struct fd_cs_patch {
   uint32_t *cs;
   uint32_t val;
};
""","""struct fd_cs_patch {
   uint32_t *cs;
   uint32_t val;
   struct fd_bo *bo;
};
"""))
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_image.cc'
    p.write_text(exact(p.read_text(),"""               .cs = &desc_buf[(idx + i) * FDL6_TEX_CONST_DWORDS],
               .val = i,
""","""               .cs = &desc_buf[(idx + i) * FDL6_TEX_CONST_DWORDS],
               .val = i,
               .bo = set->bo,
"""))
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_gmem.cc';s=p.read_text()
    s=exact(s,"""   patch_fb_read_sysmem<CHIP>(batch);

   emit_common_init<CHIP>(batch);
""","""   struct util_dynarray sweet_patches;
   const bool sweet_look = (sweet_desc_mode() & 64) && fd_patch_num_elements(&batch->fb_read_patches);
   if (sweet_look)
      util_dynarray_clone(&sweet_patches, NULL, &batch->fb_read_patches);
   patch_fb_read_sysmem<CHIP>(batch);
   if (sweet_look) {
      util_dynarray_foreach (&sweet_patches, struct fd_cs_patch, patch)
         sweet_seen_start(batch, ring, patch);
      util_dynarray_fini(&sweet_patches);
   }

   emit_common_init<CHIP>(batch);
""")
    s=exact(s,"""template <chip CHIP>
static void
fd6_emit_sysmem_prep(""","""extern "C" int sweet_desc_mode(void);
#define SWEET_SEEN 2048
static struct sweet_seen {
   uint32_t want[4], mark, batch;
   uint64_t iova;
   const uint32_t *cpu;
   struct fd_bo *bo;
   unsigned handle, val, ns, off;
   bool ended;
} sweet_seens[SWEET_SEEN];
static struct fd_bo *sweet_seen_bo;
static uint32_t sweet_seen_mark, sweet_seen_wrong[2], sweet_seen_cached, sweet_seen_done;
static simple_mtx_t sweet_seen_lock = SIMPLE_MTX_INITIALIZER;

static void
sweet_seen_copy(struct fd_ringbuffer *ring, struct sweet_seen *e, unsigned to)
{
   for (unsigned i = 0; i < 2; i++) {
      OUT_PKT7(ring, CP_MEM_TO_MEM, 5);
      OUT_RING(ring, CP_MEM_TO_MEM_0_DOUBLE | 0x40000000);
      OUT_RELOC(ring, sweet_seen_bo, to + 8 * i, 0, 0);
      OUT_RELOC(ring, e->bo, e->off + 16 * i, 0, 0);
   }
   OUT_PKT7(ring, CP_WAIT_MEM_WRITES, 0);
   OUT_PKT7(ring, CP_MEM_WRITE, 3);
   OUT_RELOC(ring, sweet_seen_bo, to + 16, 0, 0);
   OUT_RING(ring, e->mark);
}

static void
sweet_seen_look(struct sweet_seen *e, const uint32_t *log)
{
   for (unsigned end = 0; end < 2; end++) {
      const uint32_t *got = log + 8 * end;
      if (got[4] != e->mark || !memcmp(got, e->want, sizeof(e->want)))
         continue;
      if (sweet_seen_wrong[end]++ < 200)
         fprintf(stderr, "SweetNativeMetal: SEEN %s: batch %u canvas %u at %llx (buffer %u, %p) wrote %x %x %x %x, the GPU found %x %x %x %x, 256 reads %u ns\\n",
                 end ? "at the end" : "at the start", e->batch, e->val, (unsigned long long)e->iova, e->handle, e->cpu,
                 e->want[0], e->want[1], e->want[2], e->want[3], got[0], got[1], got[2], got[3], e->ns);
   }
   sweet_seen_done += log[4] == e->mark;
   e->mark = 0;
}

static void
sweet_seen_start(struct fd_batch *batch, struct fd_ringbuffer *ring, struct fd_cs_patch *patch)
{
   simple_mtx_lock(&sweet_seen_lock);
   if (!sweet_seen_bo) {
      sweet_seen_bo = fd_bo_new(batch->ctx->dev, SWEET_SEEN * 64, FD_BO_CACHED_COHERENT, "seen");
      memset(fd_bo_map(sweet_seen_bo), 0, SWEET_SEEN * 64);
   }
   const uint32_t mark = ++sweet_seen_mark, slot = mark % SWEET_SEEN;
   uint32_t *log = (uint32_t *)fd_bo_map(sweet_seen_bo);
   struct sweet_seen *e = &sweet_seens[slot];
   /* A thousand descriptions later the job is long done. The description's own memory may be gone by then: only the log is read. */
   struct sweet_seen *old = &sweet_seens[(slot + SWEET_SEEN / 2) % SWEET_SEEN];
   if (old->mark)
      sweet_seen_look(old, log + 16 * ((slot + SWEET_SEEN / 2) % SWEET_SEEN));

   e->mark = mark;
   e->batch = batch->seqno;
   e->bo = patch->bo;
   e->handle = patch->bo->handle;
   e->cpu = patch->cs;
   e->off = (uint8_t *)patch->cs - (uint8_t *)fd_bo_map(patch->bo);
   e->iova = fd_bo_get_iova(patch->bo) + e->off;
   e->val = patch->val;
   e->ended = false;
   e->want[0] = patch->cs[0];
   e->want[1] = patch->cs[1];
   e->want[2] = patch->cs[4];
   e->want[3] = patch->cs[5];
   if ((sweet_desc_mode() & 128) && mark % 500 == 0)
      e->want[0] ^= 1;
   uint64_t x = 0;
   const int64_t began = os_time_get_nano();
   for (unsigned i = 0; i < 256; i++)
      __asm__ volatile("ldr %0, [%1, %0]\\n\\teor %0, %0, %0" : "+r"(x) : "r"(patch->cs) : "memory");
   e->ns = os_time_get_nano() - began;
   if (e->ns < 5000 && sweet_seen_cached++ < 50)
      fprintf(stderr, "SweetNativeMetal: SEEN CACHEABLE: buffer %u at %llx, %p: 256 reads %u ns\\n", e->handle, (unsigned long long)e->iova, e->cpu, e->ns);
   if (mark % 2000 == 0)
      fprintf(stderr, "SweetNativeMetal: SEEN: %u descriptions, %u compared, wrong at the start %u, at the end %u, cacheable %u, last 256 reads %u ns\\n",
              mark, sweet_seen_done, sweet_seen_wrong[0], sweet_seen_wrong[1], sweet_seen_cached, e->ns);
   sweet_seen_copy(ring, e, slot * 64);
   simple_mtx_unlock(&sweet_seen_lock);
}

static void
sweet_seen_end(struct fd_batch *batch, struct fd_ringbuffer *ring)
{
   simple_mtx_lock(&sweet_seen_lock);
   for (unsigned back = 0; back < 256 && back < sweet_seen_mark; back++) {
      const uint32_t slot = (sweet_seen_mark - back) % SWEET_SEEN;
      struct sweet_seen *e = &sweet_seens[slot];
      if (!e->mark || e->batch != batch->seqno || e->ended)
         continue;
      e->ended = true;
      sweet_seen_copy(ring, e, slot * 64 + 32);
   }
   simple_mtx_unlock(&sweet_seen_lock);
}

template <chip CHIP>
static void
fd6_emit_sysmem_prep(""")
    s=exact(s,"""   fd6_event_write<CHIP>(batch->ctx, ring, FD_LRZ_FLUSH);

   fd6_emit_flushes<CHIP>(batch->ctx, ring,
                          FD6_FLUSH_CCU_COLOR |
""","""   if (sweet_desc_mode() & 64)
      sweet_seen_end(batch, ring);

   fd6_event_write<CHIP>(batch->ctx, ring, FD_LRZ_FLUSH);

   fd6_emit_flushes<CHIP>(batch->ctx, ring,
                          FD6_FLUSH_CCU_COLOR |
""")
    p.write_text(s)

def adapt_canvas_description(mesa):
    # The description of the canvas a shader reads lies in memory of its own ("bindless") and is fetched when the shader runs. To find out whether an old
    # one is ever used, SWEET_DESC (or "desc=N" in sweet-native-live) adds up: 1 = the cache of descriptions is emptied after the new address is
    # set, as Mesa's Vulkan driver does, not only before; 2 = the descriptions are loaded ahead of the draw; 4 = a wait after a draw that read the canvas; 8 = their memory is
    # not used again for the next 4096 of them; 32 = no change, but every buffer that comes back from the store is looked up in the kernel's own
    # count of jobs: is one that uses it still running?
    p=mesa/'src/freedreno/drm/freedreno_bo_cache.c'
    p.write_text(exact(p.read_text(),"""         p_atomic_set(&bo->refcnt, 1);
         bo->reloc_flags = FD_RELOC_FLAGS_INIT;
         bucket->hits++;
""","""         extern int sweet_desc_mode(void), sweet_bo_busy(uint32_t handle);
         if ((sweet_desc_mode() & 32) && sweet_bo_busy(bo->handle))
            fprintf(stderr, "SweetNativeMetal: CHECK MEMORY: a buffer of %u bytes comes back while a job still uses it\\n", bo->size);
         p_atomic_set(&bo->refcnt, 1);
         bo->reloc_flags = FD_RELOC_FLAGS_INIT;
         bucket->hits++;
"""))
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_image.cc';s=p.read_text()
    s='extern "C" int sweet_desc_mode(void);\n'+s
    s=exact(s,"""   struct fd_ringbuffer *ring = fd_submit_new_ringbuffer(
      ctx->batch->submit, 16 * 4, FD_RINGBUFFER_STREAMING);
""","""   struct fd_ringbuffer *ring = fd_submit_new_ringbuffer(
      ctx->batch->submit, 32 * 4, FD_RINGBUFFER_STREAMING);
""")
    s=exact(s,"""      if (unlikely(append_fb_read)) {
         /* Reserve A6XX_MAX_RENDER_TARGETS image slots for fb-read */
""","""      if (unlikely(append_fb_read)) {
         if (sweet_desc_mode() & 8) {
            static struct fd_bo *kept[4096];
            static unsigned next;
            struct fd_bo *old = p_atomic_xchg(&kept[p_atomic_inc_return(&next) % ARRAY_SIZE(kept)], fd_bo_ref(set->bo));
            if (old)
               fd_bo_del(old);
         }
         /* Reserve A6XX_MAX_RENDER_TARGETS image slots for fb-read */
""")
    s=exact(s,"""         OUT_REG(ring, A6XX_HLSQ_BINDLESS_BASE_DESCRIPTOR(
               idx, .desc_size = BINDLESS_DESCRIPTOR_64B, .bo = set->bo,
         ));
      }
""","""         OUT_REG(ring, A6XX_HLSQ_BINDLESS_BASE_DESCRIPTOR(
               idx, .desc_size = BINDLESS_DESCRIPTOR_64B, .bo = set->bo,
         ));
      }
      if (append_fb_read && (sweet_desc_mode() & 1))
         OUT_REG(ring, HLSQ_INVALIDATE_CMD(CHIP, .gfx_bindless = CHIP == A6XX ? 0x1f : 0xff));
      if (append_fb_read && (sweet_desc_mode() & 2))
         OUT_PKT(ring, CP_LOAD_STATE6_FRAG,
            CP_LOAD_STATE6_0(
                  .dst_off     = 0,
                  .state_type  = ST6_CONSTANTS,
                  .state_src   = SS6_BINDLESS,
                  .state_block = SB6_FS_TEX,
                  .num_unit    = ctx->batch->framebuffer.nr_cbufs,
            ),
            CP_LOAD_STATE6_EXT_SRC_ADDR(
                  .qword = ((uint64_t)idx << 28) |
                     (IR3_BINDLESS_DESC_COUNT - 1 - A6XX_MAX_RENDER_TARGETS) * FDL6_TEX_CONST_DWORDS,
            ),
         );
""")
    p.write_text(s)

def adapt_canvas_layer(mesa):
    # A shader that reads the colour target under it reads (x, y, layer, sample). Mesa takes the layer from a varying; when the
    # vertex shader writes none, which is nearly always, only the interpolation mode "zero" (emit_interp_state) answers for it. The
    # variant for such pipelines has the 0 in it and reads nothing. (Taken for the cause of the black corners at first; it was not,
    # they came just the same.) SWEET_OLD_LAYER=1 in sweet-native-env = the old way.
    # The sample number comes from a register the hardware fills. OpenGL's way to such a shader sets uses_sample_shading with it
    # (gl_nir_lower_blend_equation_advanced), and with that the per-sample mode; Metal's way through AIR asked for the number
    # without the mode, and what the register holds then is nowhere promised. Any number but 0 lies outside an image of one sample
    # and reads as zeroes. With one sample the variant now has the 0 in it and asks for nothing; with more it sets the mode.
    # SWEET_OLD_SAMPLE=1 = the old way.
    p=mesa/'src/freedreno/ir3/ir3_shader.h'
    p.write_text(exact(p.read_text(),"""         unsigned force_dual_color_blend : 1;
      };
      uint32_t global;
""","""         unsigned force_dual_color_blend : 1;

         /* The stage before the fragment shader writes gl_Layer. Without it
          * the fragment shader's layer is a constant 0.
          */
         unsigned layer_written : 1;

         /* The target has more than one sample. Without it the fragment
          * shader's sample number is a constant 0.
          */
         unsigned many_samples : 1;
      };
      uint32_t global;
"""))
    p=mesa/'src/freedreno/ir3/ir3_nir.c';s=p.read_text()
    at=s.index("\nir3_nir_lower_variant(struct ir3_shader_variant *so,")
    at=s.rindex("\nvoid",0,at)+1
    s=s[:at]+"""static bool
sweet_layer_zero(nir_builder *b, nir_intrinsic_instr *intr, UNUSED void *data)
{
   if (intr->intrinsic != nir_intrinsic_load_input ||
       nir_intrinsic_io_semantics(intr).location != VARYING_SLOT_LAYER)
      return false;

   b->cursor = nir_before_instr(&intr->instr);
   nir_def_rewrite_uses(&intr->def, nir_imm_zero(b, intr->def.num_components, intr->def.bit_size));
   nir_instr_remove(&intr->instr);
   return true;
}

static bool
sweet_sample_zero(nir_builder *b, nir_intrinsic_instr *intr, UNUSED void *data)
{
   if (intr->intrinsic != nir_intrinsic_load_sample_id &&
       intr->intrinsic != nir_intrinsic_load_sample_id_no_per_sample)
      return false;

   b->cursor = nir_before_instr(&intr->instr);
   nir_def_rewrite_uses(&intr->def, nir_imm_zero(b, 1, intr->def.bit_size));
   nir_instr_remove(&intr->instr);
   return true;
}

"""+s[at:]
    s=exact(s,"""   progress |= OPT(s, nir_lower_io_to_scalar, nir_var_mem_ssbo,
                   ir3_nir_should_scalarize_mem, so->compiler);

   if (so->key.has_gs || so->key.tessellation) {
""","""   progress |= OPT(s, nir_lower_io_to_scalar, nir_var_mem_ssbo,
                   ir3_nir_should_scalarize_mem, so->compiler);

   if (s->info.stage == MESA_SHADER_FRAGMENT && !so->key.layer_written)
      progress |= OPT(s, nir_shader_intrinsics_pass, sweet_layer_zero,
                      nir_metadata_control_flow, NULL);

   if (s->info.stage == MESA_SHADER_FRAGMENT && !so->key.many_samples)
      progress |= OPT(s, nir_shader_intrinsics_pass, sweet_sample_zero,
                      nir_metadata_control_flow, NULL);

   if (so->key.has_gs || so->key.tessellation) {
""")
    p.write_text(s)
    # what is not in the mask of the bits a shader depends on is cleared before the variant is looked up
    p=mesa/'src/freedreno/ir3/ir3_shader.c'
    p.write_text(exact(p.read_text(),"""   key->has_per_samp = true;
""","""   key->has_per_samp = true;
   key->layer_written = info->stage == MESA_SHADER_FRAGMENT;
   key->many_samples = info->stage == MESA_SHADER_FRAGMENT;
"""))
    p=mesa/'src/freedreno/ir3/ir3_compiler_nir.c'
    p.write_text('#include <stdlib.h>\n'+exact(p.read_text(),"""   ctx->so->per_samp = ctx->s->info.fs.uses_sample_shading;
""","""   ctx->so->per_samp = ctx->s->info.fs.uses_sample_shading ||
                       (ctx->samp_id && !getenv("SWEET_OLD_SAMPLE"));
"""))
    p=mesa/'src/gallium/drivers/freedreno/ir3/ir3_cache.c';s=p.read_text()
    s=exact(s,"""struct ir3_program_state *
ir3_cache_lookup(""","""static bool
sweet_layer_written(const struct ir3_shader_variant **variants)
{
   static int old = -1;
   if (old < 0)
      old = getenv("SWEET_OLD_LAYER") != NULL;
   if (old)
      return true;

   const struct ir3_shader_variant *last = variants[MESA_SHADER_VERTEX];
   if (variants[MESA_SHADER_TESS_EVAL])
      last = variants[MESA_SHADER_TESS_EVAL];
   if (variants[MESA_SHADER_GEOMETRY])
      last = variants[MESA_SHADER_GEOMETRY];
   return ir3_find_output(last, VARYING_SLOT_LAYER) >= 0;
}

static bool
sweet_many_samples(const struct ir3_cache_key *key)
{
   static int old = -1;
   if (old < 0)
      old = getenv("SWEET_OLD_SAMPLE") != NULL;
   return old || key->key.msaa;
}

struct ir3_program_state *
ir3_cache_lookup(""")
    s=exact(s,"""      if (shaders[stage]) {
         variants[stage] =
""","""      if (shaders[stage]) {
         shader_key.layer_written = stage == MESA_SHADER_FRAGMENT &&
                                    sweet_layer_written(variants);
         shader_key.many_samples = stage == MESA_SHADER_FRAGMENT &&
                                   sweet_many_samples(key);
         variants[stage] =
""")
    s=exact(s,"""      if (safe_constlens & (1 << stage)) {
         variants[stage] =
""","""      if (safe_constlens & (1 << stage)) {
         shader_key.layer_written = stage == MESA_SHADER_FRAGMENT &&
                                    sweet_layer_written(variants);
         shader_key.many_samples = stage == MESA_SHADER_FRAGMENT &&
                                   sweet_many_samples(key);
         variants[stage] =
""")
    s=exact(s,"""   const struct ir3_shader_variant *bs;

   if (ir3_has_binning_vs""","""   const struct ir3_shader_variant *bs;
   shader_key.layer_written = shader_key.many_samples = false;

   if (ir3_has_binning_vs""")
    p.write_text(s if '#include <stdlib.h>' in s else '#include <stdlib.h>\n'+s)

def adapt_block_sizes(mesa):
    # The state of a program (registers, and the constants the compiler put aside: up to 512 vec4 = 8 KB a stage) goes into
    # a block of fixed size, 4 KB. Only a debug build of Mesa notices when it does not fit. The rest lands in the next block
    # of the same memory: descriptions of textures, commands of other programs. From then on things that use them are drawn
    # with the wrong texture or none (black squares, the GPU reads from address 0) or the GPU hangs, until that block goes.
    # Now the block is as large as its constants need. Every block is checked when it is used, and what does not fit is
    # reported. SWEET_SMALL_PROGRAMS=1 in sweet-native-env = the old size.
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_program.h'
    p.write_text(exact(p.read_text(),"""struct fd6_program_state {
""","""#include <stdio.h>
#include <stdlib.h>
/* bytes of the state block of a program with these stages */
static inline unsigned
sweet_program_bytes(const struct ir3_shader_variant *const *stages, unsigned n)
{
   unsigned bytes = 0x1000;
   for (unsigned i = 0; i < n; i++)
      if (stages[i])
         bytes += 4 * align(ir3_const_state(stages[i])->immediates_count, 4) + 256;
   static int small = -1, said = 0;
   if (small < 0)
      small = getenv("SWEET_SMALL_PROGRAMS") != NULL;
   if (bytes > 0x1000 + 256 * n + 0xc00 && said < 24) {
      said++;
      fprintf(stderr, "SweetNativeMetal: a program with %u bytes of constants%s\\n", bytes - 0x1000 - 256 * n,
              small ? " in a block of 4096" : "");
   }
   return small ? 0x1000 : align(bytes, 64);
}

struct fd6_program_state {
"""))
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_program.cc'
    p.write_text(exact(p.read_text(),"""   state->binning_stateobj = fd_ringbuffer_new_object(ctx->pipe, 0x1000);
   state->stateobj = fd_ringbuffer_new_object(ctx->pipe, 0x1000);
""","""   const struct ir3_shader_variant *sweet_stages[] = { vs, hs, ds, gs, fs };
   const unsigned sweet_bytes = sweet_program_bytes(sweet_stages, ARRAY_SIZE(sweet_stages));
   state->binning_stateobj = fd_ringbuffer_new_object(ctx->pipe, sweet_bytes);
   state->stateobj = fd_ringbuffer_new_object(ctx->pipe, sweet_bytes);
"""))
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_compute.cc'
    p.write_text(exact(p.read_text(),"""      cs->stateobj = fd_ringbuffer_new_object(ctx->pipe, 0x1000);
""","""      cs->stateobj = fd_ringbuffer_new_object(ctx->pipe, sweet_program_bytes(&cs->v, 1));
"""))
    p=mesa/'src/freedreno/drm/freedreno_ringbuffer_sp_reloc.h'
    p.write_text(exact(p.read_text(),"""      size = offset_bytes(target->cur, target->start);
   }
""","""      size = offset_bytes(target->cur, target->start);
      if (unlikely(target->cur > target->end))
         sweet_block_overflow(target);
   }
"""))
    p=mesa/'src/freedreno/drm/freedreno_ringbuffer_sp.c'
    p.write_text(exact(p.read_text(),"""#define PTRSZ 64
#include "freedreno_ringbuffer_sp_reloc.h"
""","""static void
sweet_block_overflow(struct fd_ringbuffer *ring)
{
   static int said = 0;
   if (said++ < 40)
      fprintf(stderr, "SweetNativeMetal: OVERFLOW: a command block of %u bytes got %u (flags %#x)\\n",
              (unsigned)offset_bytes(ring->end, ring->start), (unsigned)offset_bytes(ring->cur, ring->start), ring->flags);
}

#define PTRSZ 64
#include "freedreno_ringbuffer_sp_reloc.h"
"""))

def adapt_leftovers(mesa):
    # A job starts with whatever the last one, possibly another program's, left in the texture and vertex buffer slots.
    # Mesa loads only the slots that have something bound; what a draw is told to have beyond them (NTEX, FETCH_CNT)
    # are descriptions of memory that may be gone by now. Every job begins with empty slots.
    # The registers that say where the descriptions lie and how many there are start empty too: in 37 % of the jobs the first draw found
    # another job's there. Tidiness only: with 16 descriptions at an address nobody has (SWEET_POISON=2 in the checks build) the GPU
    # never went there, so this is not what makes it read images long gone. SWEET_OLD_DIRECT with 256 in the sum = without this.
    # SWEET_KEEP_LEFTOVERS=1 in sweet-native-env = the old way.
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_emit.cc';s=p.read_text()
    s=exact(s,"""   OUT_PKT4(ring, REG_A6XX_VPC_SO_STREAM_CNTL, 1);
   OUT_RING(ring, 0x00000000); /* VPC_SO_STREAM_CNTL */
""","""   if (CHIP == A6XX && !getenv("SWEET_KEEP_LEFTOVERS")) {
      static const struct {unsigned opcode; enum a6xx_state_block block;} stages[] = {
         {CP_LOAD_STATE6_GEOM, SB6_VS_TEX},
         {CP_LOAD_STATE6_FRAG, SB6_FS_TEX},
         {CP_LOAD_STATE6_FRAG, SB6_CS_TEX},
      };
      struct fd_ringbuffer *nothing = fd_ringbuffer_new_object(ctx->pipe, 16 * 16 * 4);
      for (unsigned i = 0; i < 16 * 16; i++)
         OUT_RING(nothing, 0);
      for (unsigned i = 0; i < ARRAY_SIZE(stages); i++) {
         OUT_PKT7(ring, stages[i].opcode, 3);
         OUT_RING(ring, CP_LOAD_STATE6_0_DST_OFF(0) |
                           CP_LOAD_STATE6_0_STATE_TYPE(ST6_CONSTANTS) |
                           CP_LOAD_STATE6_0_STATE_SRC(SS6_INDIRECT) |
                           CP_LOAD_STATE6_0_STATE_BLOCK(stages[i].block) |
                           CP_LOAD_STATE6_0_NUM_UNIT(16));
         OUT_RB(ring, nothing);
      }
      static const struct {uint16_t samplers, textures, count;} at[] = {
         {REG_A6XX_SP_VS_TEX_SAMP, REG_A6XX_SP_VS_TEX_CONST, REG_A6XX_SP_VS_TEX_COUNT},
         {REG_A6XX_SP_HS_TEX_SAMP, REG_A6XX_SP_HS_TEX_CONST, REG_A6XX_SP_HS_TEX_COUNT},
         {REG_A6XX_SP_DS_TEX_SAMP, REG_A6XX_SP_DS_TEX_CONST, REG_A6XX_SP_DS_TEX_COUNT},
         {REG_A6XX_SP_GS_TEX_SAMP, REG_A6XX_SP_GS_TEX_CONST, REG_A6XX_SP_GS_TEX_COUNT},
         {REG_A6XX_SP_FS_TEX_SAMP, REG_A6XX_SP_FS_TEX_CONST, REG_A6XX_SP_FS_TEX_COUNT},
         {REG_A6XX_SP_CS_TEX_SAMP, REG_A6XX_SP_CS_TEX_CONST, REG_A6XX_SP_CS_TEX_COUNT},
      };
      for (unsigned i = 0; i < ARRAY_SIZE(at) && sweet_direct(256); i++) {
         OUT_PKT4(ring, at[i].samplers, 2);
         OUT_RB(ring, nothing);
         OUT_PKT4(ring, at[i].textures, 2);
         OUT_RB(ring, nothing);
         OUT_PKT4(ring, at[i].count, 1);
         OUT_RING(ring, 0);
      }
      fd_ringbuffer_del(nothing);
      for (unsigned i = 0; i < 32; i++) {
         OUT_PKT4(ring, REG_A6XX_VFD_FETCH(i), 3);
         OUT_RING(ring, 0);
         OUT_RING(ring, 0);
         OUT_RING(ring, 0);
      }
   }

   OUT_PKT4(ring, REG_A6XX_VPC_SO_STREAM_CNTL, 1);
   OUT_RING(ring, 0x00000000); /* VPC_SO_STREAM_CNTL */
""")
    p.write_text(s)

def adapt_direct_mode(mesa):
    # Drawing straight into memory (FD_MESA_DEBUG=sysmem, what the compositor does) as today's Mesa does it. 25.0.7 there
    #  1 leaves RB_DBG_ECO_CNTL at 0 after every 2D clear or copy instead of at the chip's own value (0x04100000 on A618),
    #  2 clears without telling the CP (marker) and goes on drawing without emptying the depth cache and waiting,
    #  4 ends a job with the colour and depth caches written back but not emptied, and does not wait: they still know images
    #    that may be freed next,
    #  8 empties them at the start of a job without writing back first, of which Mesa itself says that it does not work,
    # 16 clears with the source of the last copy, possibly freed by now, still in the registers of the 2D engine.
    # 32 is in adapt_flag_addresses.
    # SWEET_OLD_DIRECT=sum of these in sweet-native-env = the old way of those points (63: all of them).
    d=mesa/'src/gallium/drivers/freedreno/a6xx'
    p=d/'fd6_emit.h';s=p.read_text()
    s=exact(s,"""template <chip CHIP>
static inline void
fd6_cache_inv(struct fd_context *ctx, struct fd_ringbuffer *ring)
{
""","""static inline bool
sweet_direct(unsigned point)
{
   static int old = -1;
   if (old < 0) {
      const char *e = getenv("SWEET_OLD_DIRECT");
      old = e ? atoi(e) : 0;
   }
   return !(old & point);
}

template <chip CHIP>
static inline void
fd6_cache_inv(struct fd_context *ctx, struct fd_ringbuffer *ring)
{
   if (sweet_direct(8)) {
      fd6_event_write<CHIP>(ctx, ring, FD_CCU_CLEAN_COLOR);
      fd6_event_write<CHIP>(ctx, ring, FD_CCU_CLEAN_DEPTH);
   }
""")
    p.write_text(s)
    p=d/'fd6_blitter.cc';s=p.read_text()
    s=exact(s,"""   OUT_RING(ring, 0); /* RB_DBG_ECO_CNTL */
""","""   OUT_RING(ring, sweet_direct(1) ? ctx->screen->info->a6xx.magic.RB_DBG_ECO_CNTL : 0);
""")
    s=exact(s,"""   /* This register is probably badly named... it seems that it's
    * controlling the internal/accumulator format or something like
""","""   if (CHIP == A6XX && color && sweet_direct(16)) {
      OUT_REG(ring, SP_PS_2D_SRC_INFO(CHIP), SP_PS_2D_SRC_SIZE(CHIP), SP_PS_2D_SRC(CHIP), SP_PS_2D_SRC_PITCH(CHIP));
      OUT_REG(ring, SP_PS_2D_SRC_FLAGS(CHIP), SP_PS_2D_SRC_FLAGS_PITCH(CHIP, 0));
   }

   /* This register is probably badly named... it seems that it's
    * controlling the internal/accumulator format or something like
""")
    p.write_text(s)
    p=d/'fd6_gmem.cc';s=p.read_text()
    s=exact(s,"""         fd6_emit_flushes<CHIP>(batch->ctx, ring, flushes);
         emit_sysmem_clears<CHIP>(batch, subpass);
      }
""","""         if (sweet_direct(2)) {
            flushes |= FD6_WAIT_FOR_IDLE;
            fd6_emit_flushes<CHIP>(batch->ctx, ring, flushes);
            OUT_PKT7(ring, CP_SET_MARKER, 1);
            OUT_RING(ring, A6XX_CP_SET_MARKER_0_MODE(RM6_BLIT2DSCALE));
            emit_sysmem_clears<CHIP>(batch, subpass);
            fd6_emit_flushes<CHIP>(batch->ctx, ring, flushes);
            OUT_PKT7(ring, CP_SET_MARKER, 1);
            OUT_RING(ring, A6XX_CP_SET_MARKER_0_MODE(RM6_DIRECT_RENDER));
         } else {
            fd6_emit_flushes<CHIP>(batch->ctx, ring, flushes);
            emit_sysmem_clears<CHIP>(batch, subpass);
         }
      }
""")
    s=exact(s,"""   fd6_emit_flushes<CHIP>(batch->ctx, ring,
                          FD6_FLUSH_CCU_COLOR |
                          FD6_FLUSH_CCU_DEPTH);
}
""","""   fd6_emit_flushes<CHIP>(batch->ctx, ring,
                          FD6_FLUSH_CCU_COLOR |
                          FD6_FLUSH_CCU_DEPTH |
                          (sweet_direct(4) ? FD6_INVALIDATE_CCU_COLOR | FD6_INVALIDATE_CCU_DEPTH |
                                             FD6_FLUSH_CACHE | FD6_WAIT_FOR_IDLE : 0));
}
""")
    p.write_text(s)

def adapt_flag_addresses(mesa):
    # The render backend reads the flags of compressed images ahead, now and then also for a target that is not compressed.
    # 25.0.7 leaves address 0 there, or that of an image of an earlier job: bad accesses at 0x80...0x4100, or in freed
    # memory. Today's Mesa names real memory everywhere; here it is a block of zeroes that lives as long as the screen.
    # SWEET_OLD_DIRECT with 32 in the sum = the old way.
    d=mesa/'src/gallium/drivers/freedreno'
    p=d/'freedreno_screen.h';s=p.read_text()
    s=exact(s,"   struct fd_bo *tess_bo;\n","   struct fd_bo *tess_bo;\n   struct fd_bo *no_flags_bo; /* sweet: flags of everything that has none */\n")
    p.write_text(s)
    p=d/'freedreno_screen.c';s=p.read_text()
    s=exact(s,"   if (screen->tess_bo)\n","   if (screen->no_flags_bo)\n      fd_bo_del(screen->no_flags_bo);\n\n   if (screen->tess_bo)\n")
    p.write_text(s)
    d=d/'a6xx'
    p=d/'fd6_screen.cc';s=p.read_text()
    s=exact(s,"   screen->max_rts = A6XX_MAX_RENDER_TARGETS;\n","""   screen->max_rts = A6XX_MAX_RENDER_TARGETS;

   if (screen->gen == 6 && sweet_direct(32)) {
      screen->no_flags_bo = fd_bo_new(screen->dev, 0x40000, 0, "no flags");
      void *map = screen->no_flags_bo ? fd_bo_map(screen->no_flags_bo) : NULL;
      if (map)
         memset(map, 0, 0x40000);
   }
""")
    p.write_text(s)
    p=d/'fd6_gmem.cc';s=p.read_text()
    s=exact(s,"""   } else {
      OUT_RING(ring, 0x00000000); /* RB_MRT_FLAG_BUFFER[i].ADDR_LO */
""","""   } else if (fd_screen(rsc->b.b.screen)->no_flags_bo) {
      OUT_RELOC(ring, fd_screen(rsc->b.b.screen)->no_flags_bo, 0, 0, 0);
      OUT_RING(ring, 0x00000000);
   } else {
      OUT_RING(ring, 0x00000000); /* RB_MRT_FLAG_BUFFER[i].ADDR_LO */
""")
    p.write_text(s)
    p=d/'fd6_emit.cc';s=p.read_text()
    s=exact(s,"""   OUT_WFI5(ring);

   fd6_emit_ib(ring, fd6_context(ctx)->restore);
""","""   OUT_WFI5(ring);

   if (CHIP == A6XX && screen->no_flags_bo) {
      /* nothing of the last job's: 8 colour targets, depth, both sides of the 2D engine */
      OUT_PKT4(ring, REG_A6XX_RB_MRT_FLAG_BUFFER(0), 8 * 3);
      for (unsigned i = 0; i < 8; i++) {
         OUT_RELOC(ring, screen->no_flags_bo, 0, 0, 0);
         OUT_RING(ring, 0);
      }
      OUT_PKT4(ring, REG_A6XX_RB_DEPTH_FLAG_BUFFER_BASE, 3);
      OUT_RELOC(ring, screen->no_flags_bo, 0, 0, 0);
      OUT_RING(ring, 0);
      OUT_PKT4(ring, REG_A6XX_RB_2D_DST_FLAGS, 6);
      OUT_RELOC(ring, screen->no_flags_bo, 0, 0, 0);
      OUT_RING(ring, 0);
      OUT_RELOC(ring, screen->no_flags_bo, 0, 0, 0);
      OUT_RING(ring, 0);
      OUT_REG(ring, SP_PS_2D_SRC_FLAGS(CHIP, .bo = screen->no_flags_bo, .bo_offset = 0), SP_PS_2D_SRC_FLAGS_PITCH(CHIP, 0));
   }

   fd6_emit_ib(ring, fd6_context(ctx)->restore);
""")
    p.write_text(s)
    p=d/'fd6_blitter.cc';s=p.read_text()
    # a clear: job start and every copy leave an address there that this job holds
    s=exact(s,"""      OUT_REG(ring, SP_PS_2D_SRC_FLAGS(CHIP), SP_PS_2D_SRC_FLAGS_PITCH(CHIP, 0));
   }
""","""      if (!sweet_direct(32))
         OUT_REG(ring, SP_PS_2D_SRC_FLAGS(CHIP), SP_PS_2D_SRC_FLAGS_PITCH(CHIP, 0));
   }
""")
    s=exact(s,"""   if (ubwc_enabled) {
      OUT_PKT4(ring, REG_A6XX_RB_2D_DST_FLAGS, 6);
""","""   if (ubwc_enabled || fd_screen(prsc->screen)->no_flags_bo) {
      OUT_PKT4(ring, REG_A6XX_RB_2D_DST_FLAGS, 6);
""")
    s=exact(s,"""                    CHIP, fdl_ubwc_pitch(&src->layout, info->src.level)),
      );
   }
}
""","""                    CHIP, fdl_ubwc_pitch(&src->layout, info->src.level)),
      );
   } else if (CHIP == A6XX && fd_screen(info->src.resource->screen)->no_flags_bo) {
      OUT_REG(ring,
              SP_PS_2D_SRC_FLAGS(CHIP, .bo = fd_screen(info->src.resource->screen)->no_flags_bo, .bo_offset = 0),
              SP_PS_2D_SRC_FLAGS_PITCH(CHIP, 0));
   }
}
""")
    p.write_text(s)

def adapt_tile_choice(mesa):
    # QuartzCore's second colour target is bound to nearly every pass and written by hardly any. In tiles it halves their
    # size and is written back with every one of them. Known is what the draws of a pass write; what none does goes before
    # the tiles are laid out. SWEET_ALL_TARGETS=1 keeps it.
    # And which way is faster? A618, 1125x2436 (2026-12-25): direct 0.65 ns per sample, every layer goes through memory;
    # tiles 0.33 ns plus about 2 ms for writing back, 1.5 ms more for loading. Mesa asks for 3000 (cost x samples / draws),
    # i.e. nearly always tiles. Here: from SWEET_TILES_FROM tenths of a layer over the whole picture (30), 20 more with
    # loading; what a pass covers is known from the last ones with as many draws in the same target. 0 = Mesa's way.
    # SWEET_TILES_LOG=1 tells what was chosen.
    d=mesa/'src/gallium/drivers/freedreno'
    p=d/'freedreno_batch.h';s=p.read_text()
    s=exact(s,"   BITMASK_ENUM(fd_buffer_mask) invalidated, cleared, restore, resolve;\n",
"""   BITMASK_ENUM(fd_buffer_mask) invalidated, cleared, restore, resolve;

   uint8_t sweet_written; /* colour targets a draw may have written */
""")
    p.write_text(s)
    p=d/'a6xx/fd6_emit.cc';s=p.read_text()
    s=exact(s,"""      unsigned used = 0;
      for (unsigned i = 0; i < nr; i++) {
""","""      unsigned used = 0;
      for (unsigned i = 0; i < nr && i < 8; i++) {
""")
    s=exact(s,"            used = i + 1;\n","""         {
            used = i + 1;
            ctx->batch->sweet_written |= 1u << i;
         }
""")
    s=exact(s,"""      nr = used;
   }
""","""      nr = used;
   } else {
      ctx->batch->sweet_written = 0xff;
   }
""")
    p.write_text(s)
    p=d/'freedreno_gmem.c';s=p.read_text()
    s=exact(s,"""   if (!batch->nondraw) {
#if HAVE_PERFETTO
""","""   if (is_a6xx(ctx->screen) && !batch->nondraw && !(batch->gmem_reason & FD_GMEM_FB_READ)) {
      for (unsigned i = 1; i < pfb->nr_cbufs; i++) {
         if (!pfb->cbufs[i] || (batch->sweet_written & (1u << i)) || (batch->cleared & (PIPE_CLEAR_COLOR0 << i)))
            continue;
         pipe_surface_reference(&pfb->cbufs[i], NULL);
         batch->restore &= ~(PIPE_CLEAR_COLOR0 << i);
         batch->resolve &= ~(PIPE_CLEAR_COLOR0 << i);
      }
      while (pfb->nr_cbufs > 1 && !pfb->cbufs[pfb->nr_cbufs - 1])
         pfb->nr_cbufs--;
   }

   if (!batch->nondraw) {
#if HAVE_PERFETTO
""")
    p.write_text(s)
    p=d/'freedreno_autotune.h';s=p.read_text()
    s=exact(s,"   uint32_t cost;\n   uint64_t samples_passed;\n","   uint32_t cost;\n   uint32_t draws;\n   uint64_t samples_passed;\n")
    p.write_text(s)
    p=d/'freedreno_autotune.c';s=p.read_text()
    s=exact(s,"#define MAX_RESULTS 5\n","#define MAX_RESULTS 32\n")
    s=exact(s,"""bool
fd_autotune_use_bypass(""","""static int
sweet_tiles_env(const char *name, int otherwise)
{
   const char *e = getenv(name);
   return e ? atoi(e) : otherwise;
}

/* -1: cannot tell */
static int
sweet_use_bypass(struct fd_batch *batch, struct fd_batch_history *history)
{
   static int from = -1, tell;
   if (from < 0) {
      tell = sweet_tiles_env("SWEET_TILES_LOG", 0);
      from = MAX2(sweet_tiles_env("SWEET_TILES_FROM", 30), 0);
   }
   const uint64_t area = (uint64_t)batch->framebuffer.width * batch->framebuffer.height;
   if (!from || !area)
      return -1;

   const struct fd_batch_result *best = NULL;
   unsigned off = MAX2(2, batch->num_draws / 8) + 1;
   list_for_each_entry (struct fd_batch_result, result, &history->results, node) {
      const unsigned d = abs((int)result->draws - (int)batch->num_draws);
      if (d < off) {
         off = d;
         best = result;
      }
   }
   const unsigned limit = from + ((batch->restore & FD_BUFFER_COLOR) ? 20 : 0);
   const uint64_t tenths = best ? best->samples_passed * 10 / area : batch->num_draws > 30 ? ~0ull : 0;
   const bool bypass = area < 200 * 200 || tenths < limit;
   if (tell) {
      static unsigned told;
      if (told++ < 6000)
         fprintf(stderr, "SweetNativeMetal: TILES %ux%u draws %u targets %u load %#x covers %lld/10 -> %s\\n", batch->framebuffer.width,
                 batch->framebuffer.height, batch->num_draws, batch->framebuffer.nr_cbufs, batch->restore,
                 best ? (long long)tenths : -1ll, bypass ? "direct" : "tiles");
   }
   return bypass;
}

bool
fd_autotune_use_bypass(""")
    s=exact(s,"""   batch->autotune_result->cost = batch->cost;
""","""   batch->autotune_result->cost = batch->cost;
   batch->autotune_result->draws = batch->num_draws;

   const int sweet = sweet_use_bypass(batch, history);
   if (sweet >= 0)
      return sweet;
""")
    p.write_text(s)

def adapt_chip_faults(mesa):
    # Two faults of this chip generation (a6xx_gen1) that stop the GPU, known to today's Mesa and not to 25.0.7.
    # QCTDD04741152: the instruction after a predicated block must not be a jump target that also waits: a nop between.
    p=mesa/'src/freedreno/ir3/ir3_legalize.c';s=p.read_text()
    s=exact(s,"bool\nir3_legalize(struct ir3 *ir,","""static void
sweet_fixup_prede_jp_sync(struct ir3 *ir)
{
   struct ir3_instruction *prev = NULL;
   foreach_block (block, &ir->block_list) {
      if (list_is_empty(&block->instr_list))
         continue;

      struct ir3_instruction *first =
         list_first_entry(&block->instr_list, struct ir3_instruction, node);
      if (prev && prev->opc == OPC_PREDE && (first->flags & IR3_INSTR_JP) &&
          (first->flags & (IR3_INSTR_SS | IR3_INSTR_SY))) {
         struct ir3_builder build = ir3_builder_at(ir3_after_instr(prev));
         ir3_NOP(&build);
      }

      prev = list_last_entry(&block->instr_list, struct ir3_instruction, node);
   }
}

bool
ir3_legalize(struct ir3 *ir,""")
    s=exact(s,"""   ir3_insert_alias_tex(ir);
   ir3_count_instructions(ir);
   resolve_jumps(ir);

   mark_xvergence_points(ir);
""","""   ir3_insert_alias_tex(ir);

   /* before the count: a nop may be added */
   mark_xvergence_points(ir);
   if (ir->compiler->gen == 6)
      sweet_fixup_prede_jp_sync(ir);

   ir3_count_instructions(ir);
   resolve_jumps(ir);
""")
    p.write_text(s)
    # QCTDD05884411: draws with and without stencil test in turn, depth D32S8, early LRZ with late Z.
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_emit.cc';s=p.read_text()
    s=exact(s,"      return lrz_valid ? A6XX_EARLY_LRZ_LATE_Z : A6XX_LATE_Z;\n","""      if (lrz_valid && ctx->screen->gen == 6 && ctx->batch->framebuffer.zsbuf &&
          ctx->batch->framebuffer.zsbuf->format == PIPE_FORMAT_Z32_FLOAT_S8X24_UINT &&
          zsa->base.stencil[0].enabled)
         return A6XX_LATE_Z;

      return lrz_valid ? A6XX_EARLY_LRZ_LATE_Z : A6XX_LATE_Z;
""")
    p.write_text(s)

def adapt_draw_wait(mesa):
    # To find the draw that stops the GPU: SWEET_DRAW_WAIT=1 in sweet-native-env waits after every draw, so the kernel's
    # report ("IB2 ... left") ends right behind it.
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_draw.cc';s=p.read_text()
    s=exact(s,"""   emit_marker6(ring, 7);

   flush_streamout<CHIP>(ctx, &emit);
""","""   emit_marker6(ring, 7);

   static int sweet_draw_wait = -1;
   if (sweet_draw_wait < 0)
      sweet_draw_wait = getenv("SWEET_DRAW_WAIT") != NULL;
   if (unlikely(sweet_draw_wait))
      OUT_WFI5(ring);

   flush_streamout<CHIP>(ctx, &emit);
""")
    p.write_text(s)

def adapt_unset_addresses(mesa):
    # Tiles: RB_BLIT_FLAG_DST is written for a compressed image only, and a clear of the tile memory finds there what an earlier job
    # left, or 0. RB_UNK_FLAG_BUFFER_BASE nobody writes at all. Both get the block of zeroes (adapt_flag_addresses) as well;
    # SWEET_OLD_DIRECT with 64 in the sum = the old way.
    # SWEET_REG_PEEK=1: what every job finds in the registers with addresses, before it writes its own: which of them hold 0,
    # and which something no memory of ours has?
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_emit.cc';s=p.read_text()
    s=exact(s,"""   if (CHIP == A6XX && screen->no_flags_bo) {
      /* nothing of the last job's: 8 colour targets, depth, both sides of the 2D engine */
""","""   if (CHIP == A6XX && screen->no_flags_bo) {
      sweet_peek(ring, screen);
      if (sweet_direct(64)) {
         OUT_PKT4(ring, REG_A6XX_RB_BLIT_FLAG_DST, 3);
         OUT_RELOC(ring, screen->no_flags_bo, 0, 0, 0);
         OUT_RING(ring, 0);
         OUT_PKT4(ring, REG_A6XX_RB_UNK_FLAG_BUFFER_BASE, 3);
         OUT_RELOC(ring, screen->no_flags_bo, 0, 0, 0);
         OUT_RING(ring, 0);
      }
      /* nothing of the last job's: 8 colour targets, depth, both sides of the 2D engine */
""")
    at=s.index("template <chip CHIP>\nvoid\nfd6_emit_restore(")
    at=s.rindex("/*",0,at)
    s=s[:at]+"""static void
sweet_peek(struct fd_ringbuffer *ring, struct fd_screen *screen)
{
   static const uint16_t regs[] = {0x8103, 0x8106, 0x8825, 0x882d, 0x8875, 0x88d8, 0x88dc, 0x88f1, 0x8900, 0x8903, 0x8906, 0x8909, 0x890c,
                                   0x8918, 0x8c18, 0x8c20, 0x8c23, 0xa9e4, 0xb4c2, 0xb4c5, 0xb4ca, 0xab10, 0xab12, 0xab14};
   static int on = -1;
   static struct fd_bo *bo;
   static uint64_t *seen, told[ARRAY_SIZE(regs)][8];
   static unsigned job, zero[ARRAY_SIZE(regs)], far[ARRAY_SIZE(regs)], other[ARRAY_SIZE(regs)];
   if (on < 0) {
      on = getenv("SWEET_REG_PEEK") != NULL;
      if (on && (bo = fd_bo_new(screen->dev, 64 * 256, 0, "peek")))
         seen = (uint64_t *)fd_bo_map(bo);
   }
   if (!on || !seen)
      return;
   job++;
   for (unsigned i = 0; i < ARRAY_SIZE(regs); i++) {
      /* the job before last but thirty has long run */
      const uint64_t v = seen[(job + 32) % 64 * 32 + i];
      if (job > 64) {
         if (!v)
            zero[i]++;
         else if (v >> 33) {
            far[i]++;
            for (unsigned k = 0; k < 8 && told[i][k] != v; k++) {
               if (told[i][k])
                  continue;
               told[i][k] = v;
               fprintf(stderr, "SweetNativeMetal: PEEK %04x held %#llx at the start of job %u\\n", regs[i], (unsigned long long)v, job - 32);
               break;
            }
         } else
            other[i]++;
      }
      OUT_PKT7(ring, CP_REG_TO_MEM, 3);
      OUT_RING(ring, CP_REG_TO_MEM_0_64B | CP_REG_TO_MEM_0_CNT(2) | CP_REG_TO_MEM_0_REG(regs[i]));
      OUT_RELOC(ring, bo, (job % 64 * 32 + i) * 8, 0, 0);
   }
   if (!(job % 2048))
      for (unsigned i = 0; i < ARRAY_SIZE(regs); i++)
         fprintf(stderr, "SweetNativeMetal: PEEK %04x: zero %u, ours or alike %u, nobody's %u\\n", regs[i], zero[i], other[i], far[i]);
}

"""+s[at:]
    p.write_text(s)

def adapt_absent_targets(mesa):
    # A pass sets the registers of the colour targets it has. Those of the others kept what an earlier pass had put there: the address of
    # an image that may be long gone, its layout, and that it is compressed. Nothing of that now (the addresses of the
    # flags have been cleared for every pass before). SWEET_OLD_DIRECT with 128 in the sum = the old way.
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_gmem.cc';s=p.read_text()
    s=exact(s,"""   for (i = 0; i < pfb->nr_cbufs; i++) {
      enum a3xx_color_swap swap = WZYX;
""","""   if (CHIP == A6XX && sweet_direct(128)) {
      for (i = 0; i < 8; i++) {
         if (i < pfb->nr_cbufs && pfb->cbufs[i])
            continue;
         OUT_REG(ring, RB_MRT_BUF_INFO(CHIP, i), A6XX_RB_MRT_PITCH(i, 0), A6XX_RB_MRT_ARRAY_PITCH(i, 0), A6XX_RB_MRT_BASE(i, .qword = 0),
                 A6XX_RB_MRT_BASE_GMEM(i, 0));
         OUT_REG(ring, A6XX_SP_FS_MRT_REG(i));
      }
   }

   for (i = 0; i < pfb->nr_cbufs; i++) {
      enum a3xx_color_swap swap = WZYX;
""")
    p.write_text(s)

def adapt_late_descriptions(mesa):
    # Two places where a description of an image could stay as it was. A pass drawn directly fills in the descriptions of its own canvas
    # when it ends; at the first colour target that is absent it gave up, with the ones after it never written and the list not emptied.
    # And the note "some cached texture states are outdated" was taken away after the outdated ones had been thrown out and the lock was
    # free again: one that another thread had noted in between stayed in use.
    d=mesa/'src/gallium/drivers/freedreno/a6xx'
    p=d/'fd6_gmem.cc'
    p.write_text(exact(p.read_text(),"""      struct pipe_surface *psurf = pfb->cbufs[buf];
      if (!psurf)
         return;
""","""      struct pipe_surface *psurf = pfb->cbufs[buf];
      if (!psurf)
         continue;
"""))
    p=d/'fd6_texture.cc';s=p.read_text()
    s=exact(s,"""   fd_screen_lock(ctx->screen);

   hash_table_foreach (fd6_ctx->tex_cache, entry) {
      struct fd6_texture_state *state = (struct fd6_texture_state *)entry->data;

      if (state->invalidate)""","""   fd_screen_lock(ctx->screen);
   fd6_ctx->tex_cache_needs_invalidate = false;

   hash_table_foreach (fd6_ctx->tex_cache, entry) {
      struct fd6_texture_state *state = (struct fd6_texture_state *)entry->data;

      if (state->invalidate)""")
    s=exact(s,"""   fd6_ctx->tex_cache_needs_invalidate = false;
}""","""}""")
    p.write_text(s)

def adapt_history(mesa):
    # SWEET_HISTORY=1: the last 49152 draws, clears, copies, passes and images, written to a file on request (checks/sweet_history.h)
    d=mesa/'src/gallium/drivers/freedreno'
    shutil.copy2(NATIVE/'checks'/'sweet_history.h',d/'sweet_history.h')
    p=d/'freedreno_gmem.c';s=p.read_text()
    s=exact(s,'#include "freedreno_context.h"\n','#include "freedreno_context.h"\n#include "ir3/ir3_shader.h"\n#define SWEET_HISTORY_BODY\n#include "sweet_history.h"\n')
    s=exact(s,"""   fd_reset_wfi(batch);

   ctx->stats.batch_total++;
""","""   fd_reset_wfi(batch);

   struct sweet_event *sweet = sweet_history('P');
   if (sweet) {
      sweet->batch = batch->seqno;
      sweet->w = pfb->width;
      sweet->h = pfb->height;
      sweet->count = batch->num_draws;
      sweet->flags = (sysmem ? 1 : 0) | (batch->nondraw ? 2 : 0) | (batch->sweet_written & 0xff) << 8;
      sweet->shader = batch->cleared;
      sweet->textures = batch->restore;
      for (unsigned i = 0; i < 2 && i < pfb->nr_cbufs; i++) {
         if (!pfb->cbufs[i])
            continue;
         sweet->target[i] = fd_resource(pfb->cbufs[i]->texture)->bo->iova + (pfb->cbufs[i]->u.tex.level << 4 | pfb->cbufs[i]->u.tex.first_layer);
         sweet->format[i] = pfb->cbufs[i]->format;
      }
      sweet->tex[0] = batch->resolve;
      sweet->tex[1] = ctx->screen->gen;
      sweet->where = batch->draw ? sweet_ring_iova(batch->draw) : 0;
   }
   sweet_history_poll();

   ctx->stats.batch_total++;
""")
    p.write_text(s)
    p=d/'freedreno_resource.c';s=p.read_text()
    s=exact(s,'#include "freedreno_context.h"\n','#include "freedreno_context.h"\n#include "sweet_history.h"\n')
    note="""{
      struct sweet_event *sweet = sweet_history('%s');
      if (sweet) {
         sweet->w = %s->width0;
         sweet->h = %s->height0;
         sweet->format[0] = %s->format;
         sweet->count = rsc->bo ? rsc->bo->size : 0;
         sweet->flags = %s->target << 8 | (rsc->layout.ubwc ? 1 : 0) | (rsc->is_replacement ? 2 : 0) | rsc->layout.tile_mode << 4;
         sweet->target[0] = rsc->bo ? rsc->bo->iova : 0;
         sweet->tex[0] = (uintptr_t)rsc;
      }
   }
"""
    s=exact(s,"   fd_resource_set_bo(rsc, bo);\n\n   /* Zero out","   fd_resource_set_bo(rsc, bo);\n   "+note%(('N',)+('prsc',)*4)+"\n   /* Zero out") if "   fd_resource_set_bo(rsc, bo);\n\n   /* Zero out" in s else exact(s,"""                prsc->height0, prsc->depth0, rsc->layout.cpp, prsc->bind);
   fd_resource_set_bo(rsc, bo);
""","""                prsc->height0, prsc->depth0, rsc->layout.cpp, prsc->bind);
   fd_resource_set_bo(rsc, bo);
   """+note%(('N',)+('prsc',)*4))
    s=exact(s,"   if (!rsc->is_replacement)\n      fd_bc_invalidate_resource(rsc, true);\n   if (rsc->bo)\n","   "+note%(('X',)+('prsc',)*4)+"   if (!rsc->is_replacement)\n      fd_bc_invalidate_resource(rsc, true);\n   if (rsc->bo)\n")
    s=exact(s,"   rsc->valid = true;\n\n   return prsc;\n\nfail:\n","   rsc->valid = true;\n   "+note%(('I',)+('prsc',)*4)+"\n   return prsc;\n\nfail:\n")
    p.write_text(s)
    p=d/'a6xx/fd6_draw.cc';s=p.read_text()
    s=exact(s,'#include "fd6_zsa.h"\n','#include "fd6_zsa.h"\n#include "sweet_history.h"\n')
    s=exact(s,"""   ctx->batch->prev_draw_read_fb = emit.fs->fb_read;
""","""   ctx->batch->prev_draw_read_fb = emit.fs->fb_read;

   struct sweet_event *sweet = sweet_history('D');
   if (sweet) {
      struct pipe_framebuffer_state *pfb = &ctx->batch->framebuffer;
      const struct pipe_scissor_state *sc = fd_context_get_scissor(ctx);
      const struct pipe_viewport_state *vp = &ctx->viewport[0];
      const struct pipe_rt_blend_state *rt = ctx->blend ? &ctx->blend->rt[0] : NULL;
      sweet->batch = ctx->batch->seqno;
      sweet->w = pfb->width;
      sweet->h = pfb->height;
      sweet->box[0] = sc->minx;
      sweet->box[1] = sc->miny;
      sweet->box[2] = sc->maxx;
      sweet->box[3] = sc->maxy;
      sweet->count = is_indirect(DRAW) ? 0 : draws[0].count;
      sweet->flags = (emit.fs->fb_read ? 1 : 0) | (rt && rt->blend_enable ? 2 : 0) | (ctx->batch->nondraw ? 4 : 0) |
                     (rt ? rt->colormask << 4 : 0) |
                     (rt && rt->blend_enable ? rt->rgb_src_factor << 8 | rt->rgb_dst_factor << 16 : 0) | (uint32_t)info->instance_count << 24;
      sweet->shader = emit.fs->shader_id << 4 | (emit.fs->id & 15);
      sweet->view[0] = vp->scale[0];
      sweet->view[1] = vp->scale[1];
      sweet->view[2] = vp->translate[0];
      sweet->view[3] = vp->translate[1];
      memcpy(sweet->color, ctx->blend_color.color, sizeof sweet->color);
      sweet->where = sweet_ring_iova(ring);
      sweet->program = (uintptr_t)emit.fs;
      sweet->vertex_program = (uintptr_t)emit.vs;
      sweet->vertex = emit.vs->shader_id << 4 | (emit.vs->id & 15);
      for (unsigned i = 0; i < 2 && i < pfb->nr_cbufs; i++) {
         if (!pfb->cbufs[i])
            continue;
         sweet->target[i] = fd_resource(pfb->cbufs[i]->texture)->bo->iova + (pfb->cbufs[i]->u.tex.level << 4 | pfb->cbufs[i]->u.tex.first_layer);
         sweet->format[i] = pfb->cbufs[i]->format;
      }
      struct fd_texture_stateobj *tex = &ctx->tex[PIPE_SHADER_FRAGMENT];
      sweet->textures = tex->num_textures;
      for (unsigned i = 0; i < 8 && i < tex->num_textures; i++) {
         if (!tex->textures[i])
            continue;
         struct pipe_resource *t = tex->textures[i]->texture;
         sweet->tex[i] = fd_resource(t)->bo->iova;
         sweet->tex_format[i] = tex->textures[i]->format;
         sweet->tex_w[i] = t->width0;
         sweet->tex_h[i] = t->height0;
      }
   }
""")
    s=exact(s,"fd6_clear(struct fd_context *ctx, enum fd_buffer_mask buffers,\n","fd6_clear(struct fd_context *ctx, enum fd_buffer_mask buffers,\n") 
    m=s.index("fd6_clear(struct fd_context *ctx, enum fd_buffer_mask buffers,\n");m=s.index("{\n",m)+2
    s=s[:m]+"""   struct sweet_event *sweet = sweet_history('C');
   if (sweet) {
      struct pipe_framebuffer_state *pfb = &ctx->batch->framebuffer;
      sweet->batch = ctx->batch->seqno;
      sweet->w = pfb->width;
      sweet->h = pfb->height;
      sweet->flags = buffers;
      sweet->count = ctx->batch->num_draws;
      if (color)
         memcpy(sweet->color, color->f, sizeof sweet->color);
      for (unsigned i = 0; i < 2 && i < pfb->nr_cbufs; i++)
         if (pfb->cbufs[i])
            sweet->target[i] = fd_resource(pfb->cbufs[i]->texture)->bo->iova + (pfb->cbufs[i]->u.tex.level << 4 | pfb->cbufs[i]->u.tex.first_layer);
   }
"""+s[m:]
    p.write_text(s)
    p=d/'a6xx/fd6_blitter.cc';s=p.read_text()
    s=exact(s,'#include "fd6_blitter.h"\n','#include "fd6_blitter.h"\n#include "sweet_history.h"\n')
    s=exact(s,"""   DBG_BLIT(info, batch);

   trace_start_blit(""","""   DBG_BLIT(info, batch);

   struct sweet_event *sweet = sweet_history('B');
   if (sweet) {
      const struct pipe_box *from = &info->src.box, *to = &info->dst.box;
      sweet->batch = batch->seqno;
      sweet->w = dst->b.b.width0;
      sweet->h = dst->b.b.height0;
      const int boxes[8] = {from->x, from->y, from->width, from->height, to->x, to->y, to->width, to->height};
      for (unsigned i = 0; i < 4; i++) {
         sweet->box[i] = boxes[i];
         sweet->box2[i] = boxes[i + 4];
      }
      sweet->flags = info->src.level | info->dst.level << 8 | (dst->b.b.target == PIPE_BUFFER ? 1u << 16 : 0);
      sweet->target[0] = dst->bo->iova;
      sweet->format[0] = info->dst.format;
      sweet->tex[0] = src->bo->iova;
      sweet->tex_format[0] = info->src.format;
      sweet->tex_w[0] = src->b.b.width0;
      sweet->tex_h[0] = src->b.b.height0;
   }

   trace_start_blit(""")
    p.write_text(s)
    p=d/'a6xx/fd6_gmem.cc';s=p.read_text()
    s=exact(s,'#include "fd6_zsa.h"\n','#include "fd6_zsa.h"\n#include "sweet_history.h"\n')
    s=exact(s,"""      memcpy(patch->cs, view.descriptor, FDL6_TEX_CONST_DWORDS * 4);
""","""      memcpy(patch->cs, view.descriptor, FDL6_TEX_CONST_DWORDS * 4);

      struct sweet_event *sweet = sweet_history('F');
      if (sweet) {
         sweet->batch = batch->seqno;
         sweet->w = pfb->width;
         sweet->h = pfb->height;
         sweet->count = i;
         sweet->flags = num_patches;
         sweet->shader = buf;
         sweet->target[0] = fd_bo_get_iova(rsc->bo);
         sweet->format[0] = psurf->format;
         memcpy(sweet->tex, patch->cs, sizeof sweet->tex < FDL6_TEX_CONST_DWORDS * 4 ? sizeof sweet->tex : FDL6_TEX_CONST_DWORDS * 4);
      }
""")
    p.write_text(s)
    p=mesa/'src/freedreno/drm/freedreno_ringbuffer_sp.c';s=p.read_text()
    s+="""
/* where the next command of this buffer goes, as the GPU sees it (sweet_history.h) */
uint64_t sweet_ring_iova(struct fd_ringbuffer *ring);
uint64_t
sweet_ring_iova(struct fd_ringbuffer *ring)
{
   struct fd_ringbuffer_sp *r = to_fd_ringbuffer_sp(ring);
   return r->ring_bo->iova + r->offset + 4 * (uint64_t)(ring->cur - ring->start);
}
"""
    p.write_text(s)

def adapt_checks(mesa):
    """SWEET_CHECKS=1: a build that looks for its own mistakes, not one to use every day.

    Mesa's assert() says what does not hold and goes on (checks/include/assert.h, in front of the SDK's), and the
    command memory is watched: every block has an owner, what the GPU is pointed at is compared with what was
    written (checks/sweet_checks.h).
    """
    for name in ('sweet_checks.h','sweet_walk.h','sweet_regs.h'):
        shutil.copy2(NATIVE/'checks'/name,mesa/'src/freedreno/drm'/name)
    # every submit is gone through as the GPU will, with the memory it holds (checks/sweet_walk.h)
    p=mesa/'src/freedreno/drm/msm/msm_ringbuffer_sp.c';s=p.read_text()
    s=exact(s,'#include "msm_priv.h"\n','#include "msm_priv.h"\n#include "drm/sweet_walk.h"\n')
    s=exact(s,'   if (fd_submit->in_fence_fd != -1) {\n','   sweet_walk_submit(fd_submit, cmds, cmd_idx);\n\n   if (fd_submit->in_fence_fd != -1) {\n')
    p.write_text(s)
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_gmem.cc';s=p.read_text()
    s=exact(s,'''      struct pipe_surface *psurf = pfb->cbufs[buf];
      if (!psurf)
         continue;
''','''      struct pipe_surface *psurf = pfb->cbufs[buf];
      if (!psurf) {
         static unsigned told;
         if (++told <= 20)
            fprintf(stderr, "SweetNativeMetal: CHECK UNREADABLE TARGET: %u of %u is empty, description %u of %u stays as it is\\n",
                    buf, pfb->nr_cbufs, i + 1, num_patches);
         continue;
      }
''')
    p.write_text(s)
    p=mesa/'src/freedreno/drm/freedreno_ringbuffer_sp.h';s=p.read_text()
    s=exact(s,'''struct fd_ringbuffer_sp {
   struct fd_ringbuffer base;
''','''struct fd_ringbuffer_sp {
   struct fd_ringbuffer base;

   uint32_t sweet_id, sweet_magic, sweet_limit, sweet_dwords, *sweet_copy;
   struct fd_ringbuffer_sp *sweet_next, *sweet_prev;
   char sweet_kind; /* 'o' object, 's' stream, 0 neither */
''')
    p.write_text(s)
    p=mesa/'src/freedreno/drm/freedreno_ringbuffer.h';s=p.read_text()
    s=exact(s,'   if (--ring->refcnt > 0)\n','   assert(ring->refcnt > 0);\n   if (--ring->refcnt > 0)\n')
    s=exact(s,'   ring->refcnt++;\n','   assert(ring->refcnt > 0);\n   ring->refcnt++;\n')
    p.write_text(s)
    p=mesa/'src/freedreno/drm/freedreno_ringbuffer_sp.c';s=p.read_text()
    s=exact(s,'#include "freedreno_ringbuffer_sp.h"\n','#include "freedreno_ringbuffer_sp.h"\n#include "sweet_checks.h"\n')
    s=exact(s,'      suballoc_bo = suballoc_ring->ring_bo;\n','''      sweet_trimmed(suballoc_ring, fd_ringbuffer_size(fd_submit->suballoc_ring));
      suballoc_bo = suballoc_ring->ring_bo;
''')
    s=exact(s,'''   if (!fd_ringbuffer_sp_init(fd_ring, size, flags))
      return NULL;

   return &fd_ring->base;
''','''   if (!fd_ringbuffer_sp_init(fd_ring, size, flags))
      return NULL;

   if (flags & FD_RINGBUFFER_STREAMING)
      sweet_born(fd_ring, size, 's', __builtin_return_address(0));
   else {
      fd_ring->sweet_kind = 0;
      fd_ring->sweet_magic = SWEET_LIVE;
   }
   return &fd_ring->base;
''')
    s=exact(s,'''   simple_mtx_unlock(&dev->suballoc_lock);

   return fd_ringbuffer_sp_init(fd_ring, size, _FD_RINGBUFFER_OBJECT);
''','''   simple_mtx_unlock(&dev->suballoc_lock);

   struct fd_ringbuffer *made = fd_ringbuffer_sp_init(fd_ring, size, _FD_RINGBUFFER_OBJECT);
   sweet_born(fd_ring, size, 'o', __builtin_return_address(0));
   return made;
''')
    s=exact(s,'''   struct fd_ringbuffer_sp *fd_ring = to_fd_ringbuffer_sp(ring);

   fd_bo_del(fd_ring->ring_bo);
''','''   struct fd_ringbuffer_sp *fd_ring = to_fd_ringbuffer_sp(ring);

   sweet_gone(fd_ring);
   fd_bo_del(fd_ring->ring_bo);
''')
    s=exact(s,'''#endif
      free(fd_ring);
   } else {''','''#endif
      sweet_free_late(fd_ring);
   } else {''')
    s=exact(s,'   fd_submit->flush_submit_list(&fd_submit->submit_list);\n','   sweet_submitting();\n   fd_submit->flush_submit_list(&fd_submit->submit_list);\n')
    p.write_text(s)
    p=mesa/'src/freedreno/drm/freedreno_ringbuffer_sp_reloc.h';s=p.read_text()
    s=exact(s,'         sweet_block_overflow(target);\n','         sweet_block_overflow(target);\n      sweet_used(fd_target);\n')
    p.write_text(s)
    # which textures the finished code of a shader reads, and whether each has something loaded when it draws
    p=mesa/'src/freedreno/ir3/ir3.h';t=p.read_text()
    t=exact(t,'   /* Number of instructions of a given category: */\n   uint16_t instrs_per_cat[8];\n','   /* Number of instructions of a given category: */\n   uint16_t instrs_per_cat[8];\n\n   uint32_t sweet_tex, sweet_samp;   /* slots of textures and samplers read directly */\n   uint16_t sweet_table, sweet_dynamic;   /* reads through a table, and with a slot from a register */\n')
    p.write_text(t)
    p=mesa/'src/freedreno/ir3/ir3.c';t=p.read_text()
    t=exact(t,'         if (is_tex(instr)) {\n            /* All aliases','''         if (is_tex(instr) && instr->opc != OPC_DSX && instr->opc != OPC_DSY && instr->opc != OPC_DSXPP_1 &&
             instr->opc != OPC_DSYPP_1 && instr->opc != OPC_RGETPOS && instr->opc != OPC_RGETINFO) {
            if (instr->flags & IR3_INSTR_B)
               info->sweet_table++;
            else if (instr->flags & IR3_INSTR_S2EN)
               info->sweet_dynamic++;
            else {
               info->sweet_tex |= 1u << (instr->cat5.tex & 31);
               info->sweet_samp |= 1u << (instr->cat5.samp & 31);
            }
         }

         if (is_tex(instr)) {
            /* All aliases''')
    p.write_text(t)
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_emit.cc';t=p.read_text()
    t=exact(t,'   u_foreach_bit (b, emit->dirty_groups) {\n      enum fd6_state_id group = (enum fd6_state_id)b;\n      struct fd_ringbuffer *state = NULL;\n\n      switch (group) {\n      case FD6_GROUP_VTXSTATE:','''   for (unsigned k = 0; k < 2; k++) {
      const struct ir3_shader_variant *v = k ? emit->fs : emit->vs;
      const struct fd_texture_stateobj *tex = &ctx->tex[k ? PIPE_SHADER_FRAGMENT : PIPE_SHADER_VERTEX];
      const uint32_t missing = v->info.sweet_tex & ~tex->valid_textures;
      static unsigned told[2], dynamic;
      if (missing && (++told[k] <= 20 || !(told[k] & (told[k] - 1))))
         fprintf(stderr, "SweetNativeMetal: CHECK UNLOADED TEXTURES: %cS %s reads slots %#x, loaded %#x (%u), missing %#x; reads the canvas %d, %u through the table; %u times\\n",
                 k ? 'F' : 'V', v->name ? v->name : "?", v->info.sweet_tex, tex->valid_textures, tex->num_textures, missing, v->fb_read,
                 v->info.sweet_table, told[k]);
      if (v->info.sweet_dynamic && ++dynamic <= 8)
         fprintf(stderr, "SweetNativeMetal: CHECK DYNAMIC SLOT: %cS %s has %u reads with a slot from a register\\n", k ? 'F' : 'V',
                 v->name ? v->name : "?", v->info.sweet_dynamic);
   }

   u_foreach_bit (b, emit->dirty_groups) {
      enum fd6_state_id group = (enum fd6_state_id)b;
      struct fd_ringbuffer *state = NULL;

      switch (group) {
      case FD6_GROUP_VTXSTATE:''')
    p.write_text(t)
    # SWEET_POISON=1: the empty slots of a job are not empty but name addresses nobody has, one for each slot, so a
    # bad access tells which slot was used without being loaded: textures 0x1S0N0000 (S: 0 vertex, 1 fragment,
    # 2 compute; N the slot), vertex buffers 0x20NN0000, constant buffers 0x3S0N0000 (S: 0 vertex, 1 fragment)
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_emit.cc';s=p.read_text()
    s=exact(s,'''      struct fd_ringbuffer *nothing = fd_ringbuffer_new_object(ctx->pipe, 16 * 16 * 4);
      for (unsigned i = 0; i < 16 * 16; i++)
         OUT_RING(nothing, 0);
      for (unsigned i = 0; i < ARRAY_SIZE(stages); i++) {
''','''      const char *mark = getenv("SWEET_POISON");
      const bool marked = mark && *mark == '2', poison = mark && !marked;
      struct fd_ringbuffer *nothing = NULL;
      for (unsigned i = 0; i < ARRAY_SIZE(stages); i++) {
         if (nothing)
            fd_ringbuffer_del(nothing);
         nothing = fd_ringbuffer_new_object(ctx->pipe, 16 * 16 * 4);
         for (unsigned k = 0; k < 16; k++) {
            const uint32_t slot[16] = {
               A6XX_TEX_CONST_0_FMT(FMT6_8_8_8_8_UNORM) | A6XX_TEX_CONST_0_SWIZ_X(A6XX_TEX_X) | A6XX_TEX_CONST_0_SWIZ_Y(A6XX_TEX_Y) |
                  A6XX_TEX_CONST_0_SWIZ_Z(A6XX_TEX_Z) | A6XX_TEX_CONST_0_SWIZ_W(A6XX_TEX_W),
               A6XX_TEX_CONST_1_WIDTH(64) | A6XX_TEX_CONST_1_HEIGHT(64),
               A6XX_TEX_CONST_2_PITCH(256) | A6XX_TEX_CONST_2_TYPE(A6XX_TEX_2D),
               0, 0x10000000u | i << 24 | k << 16, A6XX_TEX_CONST_5_DEPTH(1),
            };
            for (unsigned d = 0; d < 16; d++)
               OUT_RING(nothing, poison ? slot[d] : 0);
         }
         if (poison && i < 2) {
            OUT_PKT7(ring, stages[i].opcode, 3 + 16 * 2);
            OUT_RING(ring, CP_LOAD_STATE6_0_DST_OFF(0) |
                              CP_LOAD_STATE6_0_STATE_TYPE(ST6_UBO) |
                              CP_LOAD_STATE6_0_STATE_SRC(SS6_DIRECT) |
                              CP_LOAD_STATE6_0_STATE_BLOCK(i ? SB6_FS_SHADER : SB6_VS_SHADER) |
                              CP_LOAD_STATE6_0_NUM_UNIT(16));
            OUT_RING(ring, 0);
            OUT_RING(ring, 0);
            for (unsigned k = 0; k < 16; k++) {
               OUT_RING(ring, 0x30000000u | i << 24 | k << 16);
               OUT_RING(ring, A6XX_UBO_1_SIZE(256));
            }
         }
''')
    # SWEET_POISON=2: only this: does the GPU go to where the registers say, for draws that have no textures? 16 of them at 0x14S00000,
    # the samplers at 0x15S00000 (S = stage): the kernel's report of bad accesses tells
    s=exact(s,'''      for (unsigned i = 0; i < ARRAY_SIZE(at) && sweet_direct(256); i++) {
''','''      for (unsigned i = 0; i < ARRAY_SIZE(at) && marked; i++) {
         OUT_PKT4(ring, at[i].samplers, 2);
         OUT_RING(ring, 0x15000000u | i << 20);
         OUT_RING(ring, 0);
         OUT_PKT4(ring, at[i].textures, 2);
         OUT_RING(ring, 0x14000000u | i << 20);
         OUT_RING(ring, 0);
         OUT_PKT4(ring, at[i].count, 1);
         OUT_RING(ring, 16);
      }
      for (unsigned i = 0; i < ARRAY_SIZE(at) && !marked && sweet_direct(256); i++) {
''')
    s=exact(s,'''         OUT_PKT4(ring, REG_A6XX_VFD_FETCH(i), 3);
         OUT_RING(ring, 0);
         OUT_RING(ring, 0);
         OUT_RING(ring, 0);
      }
   }
''','''         OUT_PKT4(ring, REG_A6XX_VFD_FETCH(i), 3);
         OUT_RING(ring, poison ? 0x20000000u | i << 16 : 0);
         OUT_RING(ring, 0);
         OUT_RING(ring, poison ? 0x1000 : 0);
      }
   }
''')
    p.write_text(s)
    # the texture state cache: is a state it hands out about the memory its textures have now?
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_texture.h';s=p.read_text()
    s=exact(s,'   uint16_t view_rsc_seqno[16];\n','   uint16_t view_rsc_seqno[16];\n   uint64_t sweet_iova[16];\n')
    p.write_text(s)
    p=mesa/'src/gallium/drivers/freedreno/a6xx/fd6_texture.cc';s=p.read_text()
    s=exact(s,'         assert(state->view_rsc_seqno[i] == seqno);\n','''         assert(state->view_rsc_seqno[i] == seqno);
         if (tex->textures[i]) {
            struct fd6_pipe_sampler_view *sv = fd6_pipe_sampler_view(tex->textures[i]);
            const uint64_t iova = sv->ptr1 ? sv->ptr1->bo->iova : 0;
            static unsigned told;
            if (iova != state->sweet_iova[i] && ++told <= 40)
               fprintf(stderr, "SweetNativeMetal: CHECK STALE TEXTURE STATE: slot %u of %u, view %u, was %#llx, is %#llx, resource %u/%u\\n",
                       i, tex->num_textures, sv->seqno, (unsigned long long)state->sweet_iova[i], (unsigned long long)iova,
                       state->view_rsc_seqno[i], seqno);
         }
''')
    s=exact(s,'      state->view_rsc_seqno[i] = rsc->seqno;\n','''      state->view_rsc_seqno[i] = rsc->seqno;
      struct fd6_pipe_sampler_view *sv = fd6_pipe_sampler_view(tex->textures[i]);
      state->sweet_iova[i] = sv->ptr1 ? sv->ptr1->bo->iova : 0;
''')
    p.write_text(s)
    # what the shader compiler checks of itself takes long and may end the program
    p=mesa/'src/compiler/nir/nir_validate.c';s=p.read_text()
    s=exact(s,'nir_validate_shader(nir_shader *shader, const char *when)\n{\n','nir_validate_shader(nir_shader *shader, const char *when)\n{\n   if (!getenv("SWEET_VALIDATE"))\n      return;\n')
    p.write_text(s)

    # SWEET_TWICE=1: every program is compiled a second time. Two results that differ mean that the compiler went by memory it had not set.
    p=mesa/'src/freedreno/ir3/ir3_shader.c';s=p.read_text()
    s=exact(s,"""static struct ir3_shader_variant *
create_variant(struct ir3_shader *shader, const struct ir3_shader_key *key,
""","""static void
sweet_compare(const struct ir3_shader *shader, const struct ir3_shader_variant *a, const struct ir3_shader_variant *b)
{
   static unsigned programs, differ;
   const unsigned n = __atomic_add_fetch(&programs, 1, __ATOMIC_RELAXED);
   unsigned at = 0, words = MIN2(a->info.size, b->info.size) / 4, wrong = 0;
   for (unsigned i = 0; i < words; i++)
      if (a->bin[i] != b->bin[i] && !wrong++)
         at = i;
   if (wrong || a->info.size != b->info.size || a->constlen != b->constlen || a->num_samp != b->num_samp ||
       a->info.max_reg != b->info.max_reg || a->info.max_half_reg != b->info.max_half_reg || a->instrlen != b->instrlen ||
       a->pvtmem_size != b->pvtmem_size || a->total_in != b->total_in || a->outputs_count != b->outputs_count ||
       a->branchstack != b->branchstack || a->fb_read != b->fb_read || a->need_pixlod != b->need_pixlod)
      fprintf(stderr, "SweetNativeMetal: CHECK COMPILED DIFFERENTLY %u: program %x type %d%s, %u and %u bytes, %u words differ, the first is %u: "
              "%08x %08x; constlen %u %u, samplers %u %u, registers %d.%d %d.%d\\n", __atomic_add_fetch(&differ, 1, __ATOMIC_RELAXED),
              shader->id, a->type, a->binning_pass ? " (binning)" : "", a->info.size, b->info.size, wrong, at, wrong ? a->bin[at] : 0,
              wrong ? b->bin[at] : 0, a->constlen, b->constlen, a->num_samp, b->num_samp, a->info.max_reg, a->info.max_half_reg,
              b->info.max_reg, b->info.max_half_reg);
   if (!(n % 100))
      fprintf(stderr, "SweetNativeMetal: CHECK compiled twice: %u programs, %u differ\\n", n, __atomic_load_n(&differ, __ATOMIC_RELAXED));
}

static void
sweet_compile_again(struct ir3_shader *shader, const struct ir3_shader_key *key, const struct ir3_shader_variant *v)
{
   const unsigned count = shader->variant_count;
   struct ir3_shader_variant *again = alloc_variant(shader, key, NULL, NULL);
   if (!again)
      return;
   again->cs.force_linear_dispatch = v->cs.force_linear_dispatch;
   ir3_const_state_mut(again)->num_app_ubos = MAX2(1, shader->nir->info.num_ubos);
   if (compile_variant(shader, again)) {
      sweet_compare(shader, v, again);
      if (v->binning && (again->binning = alloc_variant(shader, key, again, NULL)) && compile_variant(shader, again->binning))
         sweet_compare(shader, v->binning, again->binning);
   }
   ralloc_free(again);
   shader->variant_count = count;
}

static struct ir3_shader_variant *
create_variant(struct ir3_shader *shader, const struct ir3_shader_key *key,
""")
    s=exact(s,"""   ir3_disk_cache_store(shader, v);

   return v;
""","""   ir3_disk_cache_store(shader, v);
   if (getenv("SWEET_TWICE"))
      sweet_compile_again(shader, key, v);

   return v;
""")
    p.write_text(s)

def adapt_hidden_draws(mesa):
    # What a later opaque rectangle hides is not drawn (driver/sweet_hidden.h). The rectangle comes with the draw: air_metal.c works it out
    # (driver/sweet_quad.h). After the copy of the AIR frontend.
    p=mesa/'src/gallium/include/pipe/p_state.h';s=p.read_text()
    s=exact(s,"""   unsigned restart_index;

   /* Pointers must be placed appropriately for optimal structure packing on
""","""   unsigned restart_index;

   /* In front of the index buffer: u_threaded_context.c checks that nothing is between that and the last two members. */
   const float *sweet_quad; /**< NULL, or this draw is one upright rectangle: left, bottom, right, top in clip space */

   /* Pointers must be placed appropriately for optimal structure packing on
""")
    p.write_text(s)
    d=mesa/'src/gallium/drivers/freedreno'
    shutil.copy2(NATIVE/'driver'/'sweet_hidden.h',d/'a6xx/sweet_hidden.h')
    p=d/'freedreno_batch.h';s=p.read_text()
    s=exact(s,"   uint8_t sweet_written; /* colour targets a draw may have written */\n","""   uint8_t sweet_written; /* colour targets a draw may have written */

   struct sweet_drawn sweet_drawn[128];
   unsigned sweet_drawn_count;
""")
    s=exact(s,"struct fd_batch {\n","""/* a draw that a later one may hide (a6xx/sweet_hidden.h) */
struct sweet_drawn {
   uint32_t *head;   /* of the draw packet */
   int16_t box[4];   /* pixels it can touch: left, top, right, bottom */
   uint8_t words, writes;
};

struct fd_batch {
""")
    p.write_text(s)
    p=d/'a6xx/fd6_draw.cc';s=p.read_text()
    s=exact(s,"""template <chip CHIP, fd6_pipeline_type PIPELINE, draw_type DRAW>
static void
draw_vbos(""","""#include "sweet_hidden.h"

template <chip CHIP, fd6_pipeline_type PIPELINE, draw_type DRAW>
static void
draw_vbos(""")
    s=exact(s,"""   } else {
      draw_emit<DRAW>(ring, &draw0, info, &draws[0], index_offset);

      if (unlikely(num_draws > 1)) {
""","""   } else {
      BEGIN_RING(ring, 16);
      uint32_t *sweet_head = ring->cur;
      draw_emit<DRAW>(ring, &draw0, info, &draws[0], index_offset);
      if (sweet_hidden_mode())
         sweet_hide(ctx, info, &emit, sweet_head, ring->cur - sweet_head,
                    PIPELINE == NO_TESS_GS && num_draws == 1 && !emit.prog->stream_output);

      if (unlikely(num_draws > 1)) {
""")
    p.write_text(s)
    d=mesa/'src/compiler/air'
    shutil.copy2(NATIVE/'driver'/'sweet_quad.h',d/'sweet_quad.h')
    p=d/'air_metal.c';s=p.read_text()
    s=exact(s,"   bool native_writes_psize, native_no_fragment;\n","   bool native_writes_psize, native_no_fragment;\n   bool sweet_plain_quads;  /* opaque, and its vertices are only multiplied by a matrix (sweet_quad.h) */\n")
    s=exact(s,"   render->blend = device->pipe->create_blend_state(device->pipe, &blend);\n","""   render->blend = device->pipe->create_blend_state(device->pipe, &blend);
   render->sweet_plain_quads = !blend.rt[0].blend_enable && !render->generated_vertex && render->vinfo.entry_point &&
                               !strcmp(render->vinfo.entry_point, "fixed_vert_lph_spc");
""")
    s=exact(s,"static uint64_t native_now_ns(void);\nstatic void native_draw_checkpoint(",'#include "sweet_quad.h"\nstatic uint64_t native_now_ns(void);\nstatic void native_draw_checkpoint(')
    s=exact(s,"""         info.index.resource = draw->index_buffer->res;
      struct pipe_draw_start_count_bias sc = {
""","""         info.index.resource = draw->index_buffer->res;
      float quad[4];
      if (sweet_quad(render, draw, prim, instances, index_size, streams, vtable, vtable_count, quad))
         info.sweet_quad = quad;
      struct pipe_draw_start_count_bias sc = {
""")
    p.write_text(s)

def prepare_mesa(donor,archive):
    if archive is None:
        archive=WORK/('mesa-'+INPUTS['mesa_version']+'.tar.xz')
        print('Downloading pinned Mesa archive',flush=True)
        with urllib.request.urlopen(INPUTS['mesa_url'],timeout=120) as source,archive.open('wb') as destination:
            shutil.copyfileobj(source,destination)
    if sha(archive)!=INPUTS['mesa_sha256']:raise SystemExit('Mesa archive checksum mismatch')
    with tarfile.open(archive) as tar:tar.extractall(WORK,filter='data')
    mesa=WORK/('mesa-'+INPUTS['mesa_version'])
    # Runtime library only: the donor air-ir3.patch modifies standalone tools,
    # which are deliberately not built here. Our Meson target below is explicit.
    for name in ('air-frontend.patch','freedreno-darwin.patch','ir3-round-default.patch',
                 'ir3-shift-split.patch','ir3-ssbo-subdword.patch'):
        with (donor/'tools/mesa'/name).open('rb') as patch:
            run('patch','--batch','--forward','--fuzz=0','-p1',cwd=mesa,stdin=patch)
    adapt_submit_merging(mesa)
    adapt_tex_prefetch(mesa)
    adapt_disk_cache(mesa)
    adapt_unused_targets(mesa)
    adapt_conversion_folding(mesa)
    adapt_buffer_images(mesa)
    adapt_depth_tiles(mesa)
    adapt_fb_read_wait(mesa)
    adapt_job_start(mesa)
    adapt_canvas_description(mesa)
    adapt_canvas_layer(mesa)
    adapt_block_sizes(mesa)
    adapt_leftovers(mesa)
    adapt_direct_mode(mesa)
    adapt_flag_addresses(mesa)
    adapt_tile_choice(mesa)
    adapt_chip_faults(mesa)
    adapt_draw_wait(mesa)
    adapt_unset_addresses(mesa)
    adapt_absent_targets(mesa)
    adapt_late_descriptions(mesa)
    adapt_history(mesa)
    adapt_seen_descriptions(mesa)
    if CHECKS:adapt_checks(mesa)
    shutil.copytree(donor/'tools/mesa/air',mesa/'src/compiler/air')
    adapt_hidden_draws(mesa)
    shutil.copytree(NATIVE/'transport',mesa/'src/redwood-drm')
    header=kernel_abi_header()
    shutil.copy2(header,mesa/'src/redwood-drm/NativeAdrenoABI.h')
    drm=mesa/'src/freedreno/drm/meson.build'
    text=drm.read_text().replace('../../redwood-drm/redwood_drm.c','../../redwood-drm/sweet_drm.cpp')
    if 'sweet_drm.cpp' not in text:raise SystemExit('MSM transport Meson integration missing')
    drm.write_text(text)
    # The custom winsys needs IOSurface lookup/retention and C++17. Every external
    # selector remains ABI1, not Linux ioctl numbers sent to an IOKit connection.
    p=mesa/'meson.build';text=p.read_text()
    needle="link_args : ['-framework', 'IOKit', '-framework', 'CoreFoundation'],"
    if text.count(needle)!=1:raise SystemExit('Missing Darwin framework dependency')
    p.write_text(text.replace(needle,"link_args : ['-framework', 'IOKit', '-framework', 'CoreFoundation', '-framework', 'IOSurface'],"))
    p=mesa/'src/gallium/meson.build'
    p.write_text(p.read_text()+'''
# Sweet native Metal C ABI. AIR -> NIR -> Gallium/ir3, with no Vulkan target.
libsweetnative = shared_library(
  'SweetNativeBackend', files('../compiler/air/air_metal.c'),
  include_directories : [inc_include, inc_src, inc_mapi, inc_mesa, inc_gallium,
    inc_gallium_aux, inc_gallium_winsys, inc_gallium_winsys_sw,
    include_directories('drivers')],
  dependencies : [dep_m, idep_air, idep_mesautil, driver_freedreno,
    idep_xmlconfig, dep_libdrm],
  link_with : [libgallium, libgalliumvl_stub, libfreedrenowinsys],
  gnu_symbol_visibility : 'default',
  link_args : ['-Wl,-install_name,@loader_path/libSweetNativeBackend.dylib', '-Wl,-headerpad_max_install_names'],
  build_by_default : false, install : false,
)
''')
    return mesa,header

def try_tool(*args):
    """A test tool that does not build is an error to read, not a reason to deliver no driver."""
    try:run(*args)
    except subprocess.CalledProcessError:print(f'::error::{Path(str(args[-1])).name} did not build',flush=True)

def main():
    global WORK
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--donor-repo',type=Path)
    parser.add_argument('--mesa-archive',type=Path)
    parser.add_argument('--prepare-only',action='store_true',help='export/adapt donor without compiling')
    parser.add_argument('--work',type=Path,default=WORK)
    args=parser.parse_args()
    WORK=args.work.resolve()
    if WORK.exists():raise SystemExit('Refusing to reuse build tree: '+str(WORK))
    if not args.prepare_only and sys.platform!='darwin':raise SystemExit('Full bundle build requires macOS and the iPhoneOS SDK')
    WORK.mkdir(parents=True)
    donor=export_donor(args.donor_repo)
    if args.prepare_only:
        print('Prepared source only; no binary compiled.',flush=True);return
    mesa,header=prepare_mesa(donor,args.mesa_archive)
    sdk=output('xcrun','--sdk','iphoneos','--show-sdk-path')
    clang=output('xcrun','--sdk','iphoneos','--find','clang')
    clangxx=output('xcrun','--sdk','iphoneos','--find','clang++')
    flags=['-target','arm64-apple-ios16.0','-isysroot',sdk,'-O2','-fstack-protector-strong']
    extra=['-I'+str(NATIVE/'checks/include'),'-DSWEET_CHECKS=1'] if CHECKS else []
    venv=WORK/'venv';run(sys.executable,'-m','venv',venv)
    run(venv/'bin/python3','-m','pip','install','meson==1.7.2','Mako==1.3.10','PyYAML==6.0.2','packaging==24.2','ninja==1.13.0')
    env=dict(os.environ);env['PATH']=str(venv/'bin')+os.pathsep+env.get('PATH','')
    cross=WORK/'ios.cross'
    cross.write_text('''[binaries]
c = %s
cpp = %s
objc = %s
ar = %s
strip = %s
pkg-config = '/usr/bin/false'
[host_machine]
system = 'darwin'
subsystem = 'ios'
cpu_family = 'aarch64'
cpu = 'arm64'
endian = 'little'
[properties]
needs_exe_wrapper = true
[built-in options]
c_args = %s
cpp_args = %s
c_link_args = %s
cpp_link_args = %s
cpp_std = 'c++17'
'''%(repr(clang),repr(clangxx),repr(clang),repr(output('xcrun','--find','ar')),
     repr(output('xcrun','--find','strip')),repr(flags+extra),repr(flags+extra),repr(flags),repr(flags)))
    build=WORK/'build-ios'
    options=['-Dgallium-drivers=freedreno','-Dfreedreno-kmds=msm','-Dvulkan-drivers=',
      '-Dplatforms=','-Dglx=disabled','-Degl=disabled','-Dgbm=disabled','-Dosmesa=false',
      '-Dopengl=false','-Dgles1=disabled','-Dgles2=disabled','-Dllvm=disabled',
      '-Dshared-glapi=disabled','-Dzstd=disabled','-Dxmlconfig=disabled','-Dexpat=disabled',
      '-Dshader-cache=enabled','-Dvalgrind=disabled','-Dlibunwind=disabled','-Dglvnd=disabled',
      '-Dvideo-codecs=','-Dtools=','-Dgallium-vdpau=disabled','-Dgallium-va=disabled',
      '-Dgallium-xa=disabled','-Dlmsensors=disabled','-Dbuild-tests=false',
      '-Dbuildtype=release','-Db_ndebug='+('false' if CHECKS else 'true')]
    logged(WORK/'configure.log',venv/'bin/meson','setup',build,mesa,'--cross-file',cross,'--wrap-mode=nodownload',*options,env=env)
    # Capture source diagnostics early, before the full Mesa dependency graph.
    src=donor/'userland/src';air=mesa/'src/compiler/air'
    frontend=WORK/'SweetNativeMetal.o';drawable=WORK/'SweetNativeDrawable.o'
    archobj=WORK/'SweetMTLArchitecture.o'   # iOS 26 -targetDeviceArchitecture (MTLLoader slice selection)
    common=[*flags,'-fno-objc-arc','-fblocks','-Wall','-Werror=implicit-function-declaration',
            '-I'+str(air),'-I'+str(src)]
    run(clang,*common,'-c',src/'redwoodmetal.m','-o',frontend)
    run(clang,*common,'-c',src/'redwooddrawable.m','-o',drawable)
    run(clang,*common,'-c',ROOT/'userspace/native-metal/frontend/SweetMTLArchitecture.m','-o',archobj)
    tests=ROOT/'userspace/out/native-metal-tests';tests.mkdir(parents=True)
    for name in ('mtltest',):   # the Metal side's test tool: loads a bundle from a path, see its head
        try_tool(clang,*common,'-framework','Foundation','-framework','Metal','-framework','IOKit','-framework','IOSurface',
            *[x for f in ('QuartzCore','CoreText','CoreGraphics','CoreImage','MetalPerformanceShaders','SceneKit','SpriteKit') for x in ('-framework',f)],
            NATIVE/'tests'/(name+'.m'),'-o',tests/name)
    logged(WORK/'ninja.log',venv/'bin/ninja','-j','4','-C',build,'src/gallium/libSweetNativeBackend.dylib',env=env)
    out=ROOT/'userspace/out';out.mkdir(parents=True,exist_ok=True)
    bundle=out/'SweetNativeMetal.bundle'
    if bundle.exists():raise SystemExit('Refusing to overwrite prior bundle')
    bundle.mkdir();backend=bundle/'libSweetNativeBackend.dylib'
    shutil.copy2(build/'src/gallium/libSweetNativeBackend.dylib',backend)
    run('install_name_tool','-id','@loader_path/libSweetNativeBackend.dylib',backend)
    try_tool(clang,*flags,'-I'+str(air),NATIVE/'tests/air_3d_test.c',backend,'-o',tests/'air_3d_test')
    for tool in tests.iterdir():
        run('codesign','--force','--sign','-','--pagesize','4096','--entitlements',ROOT/'userspace/phone-tools/shell-ents.plist',tool)
    executable=bundle/'SweetNativeMetal'
    run(clangxx,*flags,'-bundle','-Wl,-dead_strip',frontend,drawable,archobj,backend,
        '-framework','Foundation','-framework','Metal','-framework','IOKit',
        '-framework','IOSurface','-framework','CoreFoundation','-lobjc','-o',executable)
    (bundle/'Info.plist').write_bytes(plistlib.dumps(dict(CFBundleIdentifier='org.sweet.SweetNativeMetal',
      CFBundleExecutable='SweetNativeMetal',CFBundlePackageType='BNDL',CFBundleVersion='1',
      MinimumOSVersion='16.0',NSPrincipalClass='SweetNativeMetalDevice')))
    licenses=bundle/'Licenses';licenses.mkdir()
    shutil.copy2(donor/'LICENSE',licenses/'HakiOS.txt')
    shutil.copy2(mesa/'docs/license.rst',licenses/'Mesa.txt')
    symbols=out/'native-metal-symbols';symbols.mkdir()
    for name,binary in (('backend',backend),('frontend',executable)):
        (symbols/(name+'.symbols.txt')).write_text(output('nm','-an',binary)+'\n')
        (symbols/(name+'.macho.txt')).write_text(output('otool','-l',binary)+'\n')
    for binary in (backend,executable):
        run('strip','-x',binary);run('codesign','--force','--sign','-','--pagesize','4096',binary)
    run('codesign','--force','--sign','-','--pagesize','4096',bundle)
    run('codesign','--verify','--strict',bundle)
    dependencies=output('otool','-L',executable)+'\n'+output('otool','-L',backend)
    if any(x in dependencies.lower() for x in ('vulkan','turnip','metal2vulkan')):
        raise SystemExit('Unexpected Vulkan dependency in native build')
    (out/'native-metal-dependencies.txt').write_text(dependencies+'\n')
    report=dict(INPUTS,built=True,installed=False,hardware_qualified=False,
      abi_sha256=sha(header),source_commit=output('git','-C',ROOT,'rev-parse','HEAD'),
      completion='synchronous once per command buffer; no per-draw fence waits',
      files={str(p.relative_to(bundle)):sha(p) for p in bundle.rglob('*') if p.is_file()})
    (out/'native-metal-build.json').write_text(json.dumps(report,indent=2)+'\n')
    # Older kernels select this public class/name. Keep a separate package so the
    # original SweetMetal2 installation is never overwritten by the build itself.
    legacy=out/'native-legacy'/'SweetMetal2.bundle'
    if legacy.exists():raise SystemExit('Refusing to overwrite prior compatibility bundle')
    shutil.copytree(bundle,legacy)
    shutil.rmtree(legacy/'_CodeSignature')
    (legacy/'SweetNativeMetal').unlink()
    alias=WORK/'SweetNativeLegacyAlias.m'
    alias.write_text('#import <Foundation/Foundation.h>\n'
      '@interface SweetNativeMetalDevice : NSObject @end\n'
      '@interface SweetMTL2Device : SweetNativeMetalDevice @end\n'
      '@implementation SweetMTL2Device @end\n')
    alias_obj=WORK/'SweetNativeLegacyAlias.o'
    run(clang,*common,'-c',alias,'-o',alias_obj)
    legacy_exe=legacy/'SweetMetal2'
    run(clangxx,*flags,'-bundle','-Wl,-dead_strip',frontend,drawable,archobj,alias_obj,
        legacy/'libSweetNativeBackend.dylib','-framework','Foundation',
        '-framework','Metal','-framework','IOKit','-framework','IOSurface',
        '-framework','CoreFoundation','-lobjc','-o',legacy_exe)
    (legacy/'Info.plist').write_bytes(plistlib.dumps(dict(
      CFBundleIdentifier='org.sweet.SweetMetal2',CFBundleExecutable='SweetMetal2',
      CFBundlePackageType='BNDL',CFBundleVersion='1',MinimumOSVersion='16.0',
      NSPrincipalClass='SweetMTL2Device')))
    (symbols/'legacy.symbols.txt').write_text(output('nm','-an',legacy_exe)+'\n')
    (symbols/'legacy.macho.txt').write_text(output('otool','-l',legacy_exe)+'\n')
    run('strip','-x',legacy_exe)
    run('codesign','--force','--sign','-','--pagesize','4096',legacy_exe)
    run('codesign','--force','--sign','-','--pagesize','4096',legacy)
    run('codesign','--verify','--strict',legacy)
    legacy_dependencies=output('otool','-L',legacy_exe)
    if any(x in legacy_dependencies.lower() for x in ('vulkan','turnip','metal2vulkan')):
        raise SystemExit('Unexpected Vulkan dependency in compatibility build')
    (out/'native-legacy'/'build.json').write_text(json.dumps(dict(
      source_commit=report['source_commit'],built=True,installed=False,
      hardware_qualified=False,kernel_plugin='SweetMetal2',
      kernel_class='SweetMTL2Device',required_boot_args='sweetmtl=2 sweetgles=0',
      kernel_changed=False,dependencies=legacy_dependencies,
      files={str(p.relative_to(legacy)):sha(p) for p in legacy.rglob('*') if p.is_file()}
    ),indent=2)+'\n')
    print('Built',bundle,'; hardware operation and CoreAnimation coverage remain unqualified.',flush=True)

if __name__=='__main__':main()
