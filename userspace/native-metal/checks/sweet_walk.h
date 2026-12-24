/* SPDX-License-Identifier: MIT
 * Check build only: goes through the commands of every submit the way the GPU will, before the kernel gets them.
 * Is every address they name in memory that this submit holds? Has every program the textures it asks for, or would
 * the GPU take what an earlier draw or job left behind? Included by msm_ringbuffer_sp.c. */
#ifndef SWEET_WALK_H
#define SWEET_WALK_H
#include <stdio.h>
#include <string.h>
#include "util/hash_table.h"
#include "util/u_math.h"
#include "sweet_regs.h"

void sweet_checks_say(const char *line);

#define SWEET_SEEN 4096u
#define SWEET_BINDLESS 64u                  /* IR3_BINDLESS_DESC_COUNT: 32 buffers, 32 images; the framebuffer sits in 55 to 62 */

struct sweet_span {uint64_t from, to; struct fd_bo *bo;};
struct sweet_group {uint64_t iova; uint32_t dwords, flags; uint16_t tex[6]; bool on, dirty;};
struct sweet_walk {
   struct fd_device *dev;
   struct sweet_span *spans;
   unsigned nr_spans, cmd, group, depth, draws;
   struct sweet_group groups[32];
   uint32_t config[6];
   uint16_t tex[6], seen_tex[6], *into;     /* loaded outside of groups, by anything in this job */
   uint32_t fetches, vfd;
   uint32_t marker;
   bool drawn;
};
static struct {uint32_t key, count;} sweet_told[SWEET_SEEN];
static uint8_t *sweet_is_address;           /* by register: 1 + index in sweet_regs */
static uint32_t *sweet_value, *sweet_when;  /* by register: what the job wrote last, and which job that was */
static uint32_t *sweet_jobs_with, sweet_job, sweet_first_draws;  /* by register: in how many jobs it was written before the first draw */
static uint8_t *sweet_ever;                 /* by register: written by any job, anywhere */
static uint64_t sweet_walked[4];            /* submits, draws, addresses, wrong ones */
static pthread_mutex_t sweet_walk_lock = PTHREAD_MUTEX_INITIALIZER;

/* the first few of a kind, then ever fewer */
static uint32_t
sweet_tell(uint32_t key)
{
   key = key * 2654435761u | 1;
   for (unsigned i = 0; i < 16; i++) {
      const unsigned at = (key + i) % SWEET_SEEN;
      if (sweet_told[at].key && sweet_told[at].key != key)
         continue;
      sweet_told[at].key = key;
      const uint32_t n = ++sweet_told[at].count;
      return n <= 4 || !(n & (n - 1)) ? n : 0;
   }
   return 0;
}

static struct sweet_span *
sweet_span_of(struct sweet_walk *w, uint64_t iova)
{
   unsigned lo = 0, hi = w->nr_spans;
   while (lo < hi) {
      const unsigned mid = (lo + hi) / 2;
      if (iova < w->spans[mid].from) hi = mid;
      else if (iova >= w->spans[mid].to) lo = mid + 1;
      else return &w->spans[mid];
   }
   return NULL;
}

static bool
sweet_check(struct sweet_walk *w, uint64_t iova, const char *what, uint32_t which)
{
   sweet_walked[2]++;
   if (sweet_span_of(w, iova))
      return true;
   sweet_walked[3]++;
   uint32_t key = which * 131 + w->group;
   for (const char *c = what; *c; c++)
      key = key * 31 + (unsigned char)*c;
   const uint32_t n = sweet_tell(key);
   if (!n)
      return false;
   char owner[120] = "nobody's";
   simple_mtx_lock(&table_lock);
   hash_table_foreach (w->dev->handle_table, entry) {
      struct fd_bo *bo = (struct fd_bo *)entry->data;
      if (iova >= bo->iova && iova < bo->iova + bo->size) {
         snprintf(owner, sizeof owner, "in memory %#llx+%#x that this job does not hold, %d users", (unsigned long long)bo->iova, bo->size, bo->refcnt);
         break;
      }
   }
   simple_mtx_unlock(&table_lock);
   char line[330];
   snprintf(line, sizeof line, "WRONG ADDRESS: %#llx in %s %#x is %s; submit %llu, command %u, draw %u, group %d, depth %u (%u times)",
            (unsigned long long)iova, what, which, owner, (unsigned long long)sweet_walked[0], w->cmd, w->draws, w->group == ~0u ? -1 : (int)w->group, w->depth, n);
   sweet_checks_say(line);
   return false;
}

static const uint32_t *
sweet_at(struct sweet_walk *w, uint64_t iova, uint32_t dwords, const char *what, uint32_t which)
{
   if (!sweet_check(w, iova, what, which))
      return NULL;
   struct sweet_span *s = sweet_span_of(w, iova);
   if (iova + dwords * 4ull > s->to) {
      if (sweet_tell(which ^ 0x5a5a))
         sweet_checks_say("WRONG LENGTH: a block ends behind its memory");
      return NULL;
   }
   const char *map = (const char *)__fd_bo_map(s->bo);
   return map ? (const uint32_t *)(map + (iova - s->from)) : NULL;
}

/* compressed images: the flag cache reads the state of every block from an address of its own */
static void
sweet_unflagged(struct sweet_walk *w, const char *what, uint32_t which, uint32_t a, uint32_t b, uint32_t c)
{
   const uint32_t n = sweet_tell(0xf1a60000u ^ which);
   if (!n)
      return;
   char line[240];
   snprintf(line, sizeof line, "COMPRESSION: %s %#x (%#x %#x %#x); submit %llu, command %u, draw %u, group %d (%u times)", what, which, a, b, c,
            (unsigned long long)sweet_walked[0], w->cmd, w->draws, w->group == ~0u ? -1 : (int)w->group, n);
   sweet_checks_say(line);
}

static uint32_t
sweet_now(uint32_t reg)
{
   return sweet_when[reg] == sweet_job ? sweet_value[reg] : 0;
}

/* a draw: do the targets, their flags and the switch that says which are compressed go together? */
static void
sweet_targets(struct sweet_walk *w)
{
   const uint32_t cntl = sweet_now(0x8801), nr = sweet_now(0x880c) & 0xf, components = sweet_now(0x880d);
   if (sweet_when[0x8801] != sweet_job)
      sweet_unflagged(w, "a draw without RB_RENDER_CNTL in its job", 0x8801, sweet_value[0x8801], nr, 0);
   for (unsigned i = 0; i < nr && i < 8; i++) {
      const uint32_t base = sweet_now(0x8825 + i * 8), flags = sweet_now(0x8903 + i * 3), on = cntl >> (16 + i) & 1;
      if (!(components >> (i * 4) & 0xf))
         continue;
      if (!base)
         sweet_unflagged(w, "a draw to a target the job has not set", i, cntl, nr, components);
      else if (on && !flags)
         sweet_unflagged(w, "a compressed target without flags", 0x10 | i, cntl, base, sweet_now(0x8822 + i * 8));
      else if (!on && flags)
         sweet_unflagged(w, "a target with flags drawn uncompressed", 0x20 | i, cntl, base, flags);
   }
   if (cntl & 1u << 14 && !sweet_now(0x8900) && sweet_now(0x8875))
      sweet_unflagged(w, "a compressed depth buffer without flags", 0x8900, cntl, sweet_now(0x8875), 0);
}

/* A shader that reads the target it draws to finds it through the table of its stage, entries 55 and up, one for each
 * target (fd6_build_bindless_state). They are written last, when it is known whether the job draws in tiles. */
static void
sweet_read_back(struct sweet_walk *w)
{
   if ((w->config[4] & 0x101) != 0x101)
      return;
   const uint32_t at = 0xab10 + 2 * 4;
   if (sweet_when[at] != sweet_job) {
      sweet_unflagged(w, "READ BACK: a draw with a table and no table in its job", 0x30, w->config[4], 0, 0);
      return;
   }
   const uint64_t iova = (sweet_value[at] & ~3u) | (uint64_t)(sweet_value[at + 1] & 0x1ffff) << 32;
   const uint32_t *d = sweet_at(w, iova, SWEET_BINDLESS * 16, "the table of a draw", at);
   for (unsigned i = 0; d && i < 8; i++) {
      const uint32_t target = sweet_now(0x8825 + i * 8), *e = d + (55 + i) * 16;
      if (!target)
         continue;
      if (!e[0] && !e[1])
         sweet_unflagged(w, "READ BACK: no entry for target", i, target, sweet_value[at], 0);
      else if ((e[4] & ~0x3fu) != (target & ~0x3fu))
         sweet_unflagged(w, "READ BACK: the entry is about another target", 0x40 | i, target, e[4], sweet_value[at]);
   }
}

static void
sweet_blit(struct sweet_walk *w)
{
   const uint32_t src = sweet_now(0xb4c0), dst = sweet_now(0x8c17);
   if (src & 1u << 12 && !sweet_now(0xb4ca))
      sweet_unflagged(w, "a copy from a compressed image without flags", 0xb4ca, src, sweet_now(0xb4c2), 0);
   if (dst & 1u << 12 && !sweet_now(0x8c20))
      sweet_unflagged(w, "a copy to a compressed image without flags", 0x8c20, dst, sweet_now(0x8c18), 0);
}

static void
sweet_descriptors(struct sweet_walk *w, const uint32_t *d, unsigned n, const char *what, uint32_t which)
{
   for (unsigned i = 0; d && i < n; i++, d += 16) {
      const uint64_t base = (d[4] & ~0x1full) | (uint64_t)(d[5] & 0x1ffff) << 32, flags = (d[7] & ~0x1full) | (uint64_t)(d[8] & 0x1ffff) << 32;
      if (!d[0] && !d[1]) {
         if (which < 0x10000)
            sweet_unflagged(w, "EMPTY: loaded, but empty,", 0x200000 | which | i, n, 0, 0);
         continue;
      }
      if (base)
         sweet_check(w, base, what, which | i);
      if (flags)
         sweet_check(w, flags, "the second address of a texture", which | i);
      else if (d[3] & 1u << 28)
         sweet_unflagged(w, what, 0x100000 | which | i, d[0], d[1], d[4]);
   }
}

static void sweet_commands(struct sweet_walk *w, const uint32_t *at, uint32_t dwords);

static void
sweet_draw(struct sweet_walk *w, bool compute)
{
   static const char stage[] = "VHDGFC";
   uint16_t tex[6];
   w->draws++;
   sweet_walked[1]++;
   for (unsigned g = 0; g < 32; g++) {
      struct sweet_group *s = &w->groups[g];
      if (!s->on || !s->dirty)
         continue;
      s->dirty = false;
      memset(s->tex, 0, sizeof s->tex);
      if (s->dwords && (compute || (s->flags & (3u << 21)))) {
         w->into = s->tex;
         w->group = g;
         sweet_commands(w, sweet_at(w, s->iova, s->dwords, "a draw state", g), s->dwords);
         w->group = ~0u;
         w->into = w->tex;
      }
   }
   memcpy(tex, w->tex, sizeof tex);
   for (unsigned g = 0; g < 32; g++)
      for (unsigned s = 0; w->groups[g].on && s < 6; s++)
         tex[s] = MAX2(tex[s], w->groups[g].tex[s]);
   for (unsigned s = compute ? 5 : 0; s < (compute ? 6u : 5u); s++) {
      const unsigned wants = (w->config[s] & 1u << 8) ? w->config[s] >> 9 & 0xff : 0;
      if (wants <= tex[s])
         continue;
      const uint32_t n = sweet_tell(0x7e700000u | s << 16 | wants << 8 | tex[s]);
      if (n) {
         char line[240];
         snprintf(line, sizeof line, "MISSING TEXTURES: %cS asks for %u, has %u, %u loaded earlier in this job; submit %llu, command %u, draw %u (%u times)",
                  stage[s], wants, tex[s], w->seen_tex[s], (unsigned long long)sweet_walked[0], w->cmd, w->draws, n);
         sweet_checks_say(line);
      }
   }
   if (!compute) {
      /* what the job has not set yet when it draws for the first time: there the last job, possibly another program's, shows through */
      if (!w->drawn) {
         w->drawn = true;
         sweet_first_draws++;
         for (uint32_t r = 0; r < 0x10000; r++)
            if (sweet_when[r] == sweet_job)
               sweet_jobs_with[r]++;
      }
      sweet_targets(w);
      sweet_read_back(w);
   }
   if (!compute && (w->vfd & 0x3f) && (w->vfd & 0x3f) > util_last_bit(w->fetches) && sweet_tell(0x7e7f0000u))
      sweet_checks_say("MISSING VERTEX BUFFERS");
}

static void
sweet_register(struct sweet_walk *w, uint32_t reg, const uint32_t *v, uint32_t left)
{
   static const uint16_t configs[6] = {0xa823, 0xa83b, 0xa863, 0xa894, 0xab04, 0xa9bb};
   if (reg < 0x10000) {
      sweet_value[reg] = v[0];
      sweet_when[reg] = sweet_job;
      sweet_ever[reg] = 1;
   }
   for (unsigned s = 0; s < 6; s++)
      if (reg == configs[s])
         w->config[s] = v[0];
   if (reg == 0xa000)
      w->vfd = v[0];
   if (reg >= 0xa010 && reg < 0xa090 && !(reg & 3))
      w->fetches |= 1u << ((reg - 0xa010) / 4);
   if (reg > 0xffff || !sweet_is_address[reg] || left < 2)
      return;
   const char *name = sweet_regs[sweet_is_address[reg] - 1].name;
   const uint64_t iova = v[0] | (uint64_t)v[1] << 32;
   if (!iova)
      return;
   if (strstr(name, "BINDLESS_BASE")) {
      if (strncmp(name, "HLSQ", 4))
         sweet_descriptors(w, sweet_at(w, iova & ~3ull, SWEET_BINDLESS * 16, name, reg), SWEET_BINDLESS, "a bindless table entry", 0x10000);
   } else
      sweet_check(w, iova, name, reg);
}

static void
sweet_load_state(struct sweet_walk *w, const uint32_t *p, uint32_t n)
{
   const unsigned type = p[0] >> 14 & 3, src = p[0] >> 16 & 3, block = p[0] >> 18 & 15, units = p[0] >> 22;
   const uint32_t which = block << 8;
   if (n < 3 || src == 1 || src == 3)
      return;
   const uint64_t iova = (p[1] & ~3ull) | (uint64_t)p[2] << 32;
   const uint32_t *data = p + 3;
   if (block < 6) {
      if (type == 1) {
         w->into[block] = MAX2(w->into[block], (p[0] & 0x3fff) + units);
         w->seen_tex[block] = MAX2(w->seen_tex[block], (p[0] & 0x3fff) + units);
         sweet_descriptors(w, src == 2 ? sweet_at(w, iova, units * 16, "a load of textures", block) : data, units, "a texture", which);
      } else if (src == 2)
         sweet_check(w, iova, "a load of samplers", block);
   } else if (type == 2) {
      if (src == 2)
         data = sweet_at(w, iova, units * 2, "a load of constant buffers", block);
      for (unsigned i = 0; data && i < units; i++) {
         const uint64_t base = data[i * 2] | (uint64_t)(data[i * 2 + 1] & 0x1ffff) << 32;
         if (base && data[i * 2 + 1] >> 17)
            sweet_check(w, base, "a constant buffer", which | i);
      }
   } else if (type == 3) {
      sweet_descriptors(w, src == 2 ? sweet_at(w, iova, units * 16, "a load of images", block) : data, units, "an image", which);
   } else if (src == 2)
      sweet_check(w, iova, type ? "a load of constants" : "a load of a program", block);
}

static void
sweet_commands(struct sweet_walk *w, const uint32_t *at, uint32_t dwords)
{
   if (!at || w->depth > 4)
      return;
   w->depth++;
   for (uint32_t i = 0; i < dwords;) {
      const uint32_t head = at[i];
      const uint32_t *p = at + i + 1;
#define ADDRESS(k) (p[k] | (uint64_t)p[(k) + 1] << 32)
      if (head >> 28 == 4) {
         const uint32_t n = head & 0x7f, reg = head >> 8 & 0x3ffff;
         for (uint32_t k = 0; k < n && i + 1 + k < dwords; k++)
            sweet_register(w, reg + k, p + k, MIN2(n - k, dwords - i - 1 - k));
         i += 1 + n;
         continue;
      }
      if (head >> 28 != 7) {
         if (sweet_tell(0x4bad0000u | w->depth)) {
            char line[200];
            snprintf(line, sizeof line, "NOT A COMMAND: %08x at dword %u of %u, submit %llu, command %u, group %d, depth %u",
                     head, i, dwords, (unsigned long long)sweet_walked[0], w->cmd, w->group == ~0u ? -1 : (int)w->group, w->depth);
            sweet_checks_say(line);
         }
         break;
      }
      const uint32_t n = head & 0x3fff, op = head >> 16 & 0x7f;
      if (i + 1 + n > dwords) {
         if (sweet_tell(0x4bae0000u | op))
            sweet_checks_say("A COMMAND ENDS BEHIND ITS BLOCK");
         break;
      }
      switch (op) {
      case 0x3f: case 0x37: case 0x57:
         sweet_commands(w, sweet_at(w, ADDRESS(0), p[2] & 0xfffff, "a call", op), p[2] & 0xfffff);
         break;
      case 0x43:
         for (uint32_t k = 0; k + 2 < n; k += 3) {
            const uint32_t flags = p[k];
            struct sweet_group *g = &w->groups[flags >> 24 & 31];
            if (flags & 1u << 18) {
               memset(w->groups, 0, sizeof w->groups);
               continue;
            }
            *g = (struct sweet_group){ADDRESS(k + 1), flags & 0xffff, flags, {0}, !(flags & 1u << 17) && (flags & 0xffff), true};
            if (flags & 1u << 19) {
               g->dirty = false;
               w->into = g->tex;
               w->group = flags >> 24 & 31;
               if (g->on)
                  sweet_commands(w, sweet_at(w, g->iova, g->dwords, "a draw state", w->group), g->dwords);
               w->group = ~0u;
               w->into = w->tex;
            }
         }
         break;
      case 0x32: case 0x34: case 0x36:
         sweet_load_state(w, p, n);
         break;
      case 0x55:
         if (n >= 3 && (p[2] & 0xfffff))
            sweet_commands(w, sweet_at(w, ADDRESS(0), p[2] & 0xfffff, "an amble", 0), p[2] & 0xfffff);
         break;
      case 0x46:
         if (n >= 3)
            sweet_check(w, ADDRESS(1), "an event", p[0] & 0xff);
         break;
      case 0x3d:
         sweet_check(w, ADDRESS(0), "a memory write", op);
         break;
      case 0x3e: case 0x42:
         sweet_check(w, ADDRESS(1), op == 0x42 ? "memory to register" : "register to memory", p[0] & 0x3ffff);
         break;
      case 0x73:
         for (uint32_t k = 1; k + 1 < n; k += 2)
            sweet_check(w, ADDRESS(k), "memory to memory", k);
         break;
      case 0x38:
         if (n >= 7)
            sweet_check(w, ADDRESS(4), "the indices of a draw", 0);
         sweet_draw(w, false);
         break;
      case 0x28: case 0x29:
         sweet_check(w, ADDRESS(1), "an indirect draw", op);
         if (op == 0x29 && n >= 6)
            sweet_check(w, ADDRESS(4), "an indirect draw", op + 1);
         sweet_draw(w, false);
         break;
      case 0x2a:
         sweet_check(w, ADDRESS(3), "an indirect draw", op);
         sweet_draw(w, false);
         break;
      case 0x24:
         sweet_draw(w, false);
         break;
      case 0x2c:
         sweet_blit(w);
         break;
      case 0x6d: /* CP_REG_WRITE: RB_RENDER_CNTL */
         if (n >= 3)
            sweet_register(w, p[1] & 0x3ffff, p + 2, 1);
         break;
      case 0x5c:
         for (uint32_t k = 0; k + 1 < n; k += 2)
            sweet_register(w, p[k] & 0x3ffff, p + k + 1, 1);
         break;
      case 0x33: case 0x41:
         if (op == 0x41 && n >= 3)
            sweet_check(w, ADDRESS(1), "an indirect dispatch", op);
         sweet_draw(w, true);
         break;
      }
#undef ADDRESS
      i += 1 + n;
   }
   w->depth--;
}

static int
sweet_span_order(const void *a, const void *b)
{
   const struct sweet_span *x = (const struct sweet_span *)a, *y = (const struct sweet_span *)b;
   return x->from < y->from ? -1 : x->from > y->from;
}

static void
sweet_walk_submit(struct fd_submit_sp *submit, const struct drm_msm_gem_submit_cmd *cmds, unsigned nr_cmds)
{
   pthread_mutex_lock(&sweet_walk_lock);
   if (!sweet_is_address) {
      sweet_is_address = (uint8_t *)calloc(1u << 16, 1);
      STATIC_ASSERT(ARRAY_SIZE(sweet_regs) < 255);
      for (unsigned i = 0; i < ARRAY_SIZE(sweet_regs); i++)
         sweet_is_address[sweet_regs[i].reg] = i + 1;
      sweet_value = (uint32_t *)calloc(1u << 16, 4);
      sweet_when = (uint32_t *)calloc(1u << 16, 4);
      sweet_jobs_with = (uint32_t *)calloc(1u << 16, 4);
      sweet_ever = (uint8_t *)calloc(1u << 16, 1);
   }
   sweet_walked[0]++;
   struct sweet_walk w = {.dev = submit->base.pipe->dev, .nr_spans = submit->nr_bos};
   w.spans = (struct sweet_span *)malloc((w.nr_spans + 1) * sizeof *w.spans);
   for (unsigned i = 0; i < w.nr_spans; i++)
      w.spans[i] = (struct sweet_span){submit->bos[i]->iova, submit->bos[i]->iova + submit->bos[i]->size, submit->bos[i]};
   qsort(w.spans, w.nr_spans, sizeof *w.spans, sweet_span_order);
   for (unsigned c = 0; c < nr_cmds; c++) {
      struct sweet_walk one = w;
      one.cmd = c;
      one.group = ~0u;
      one.into = one.tex;
      sweet_job++;
      const uint64_t iova = submit->bos[cmds[c].submit_idx]->iova + cmds[c].submit_offset;
      sweet_commands(&one, sweet_at(&one, iova, cmds[c].size / 4, "a job", c), cmds[c].size / 4);
   }
   free(w.spans);
   if (!(sweet_walked[0] & 0x3ff)) {
      char line[200];
      snprintf(line, sizeof line, "walked %llu submits, %llu draws, %llu addresses, %llu wrong", (unsigned long long)sweet_walked[0],
               (unsigned long long)sweet_walked[1], (unsigned long long)sweet_walked[2], (unsigned long long)sweet_walked[3]);
      fprintf(stderr, "SweetNativeMetal: CHECK %s\n", line);
      /* what jobs write, but not before their first draw or not at all: there the last job, possibly another program's, shows through */
      unsigned at = 0, lines = 0;
      for (uint32_t r = 0; r < 0x10000 && lines < 40; r++) {
         if (!sweet_ever[r] || sweet_jobs_with[r] >= sweet_first_draws)
            continue;
         at += snprintf(line + at, sizeof line - at, " %x:%u", r, sweet_jobs_with[r]);
         if (at > sizeof line - 20) {
            fprintf(stderr, "SweetNativeMetal: CHECK missing at the first draw of %u jobs (set in):%s\n", sweet_first_draws, line);
            at = 0;
            lines++;
         }
      }
      if (at)
         fprintf(stderr, "SweetNativeMetal: CHECK missing at the first draw of %u jobs (set in):%s\n", sweet_first_draws, line);
   }
   pthread_mutex_unlock(&sweet_walk_lock);
}
#endif
