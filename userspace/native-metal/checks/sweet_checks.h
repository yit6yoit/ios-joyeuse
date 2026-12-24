/* SPDX-License-Identifier: MIT
 * Check build only (SWEET_CHECKS=1 for tools/build-sweet-native-metal.py): who owns which piece of the command
 * memory, and whether what the GPU is pointed at still is what was written. Included by freedreno_ringbuffer_sp.c. */
#ifndef SWEET_CHECKS_H
#define SWEET_CHECKS_H
#include <pthread.h>
#include <dlfcn.h>
#include <stdarg.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define SWEET_GRAIN 6u                      /* the 64 bytes blocks are aligned to */
#define SWEET_GRAINS (1u << (32 - SWEET_GRAIN))   /* the GPU's addresses end at 4 GiB */
#define SWEET_INFOS (1u << 18)
#define SWEET_WAITING 8192u                 /* released objects that stay readable for a while */
#define SWEET_LIVE 0x5ee7a11eu
#define SWEET_DEAD 0xdeadb10cu

struct sweet_info {uint32_t id, iova, size; const void *site; char kind;};
struct sweet_use {const uint32_t *at; uint32_t dwords, id; uint64_t sum;};

void sweet_checks_find(uint32_t address);

static pthread_mutex_t sweet_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t *sweet_owner, sweet_ids;
static struct sweet_info *sweet_infos;
static struct fd_ringbuffer_sp *sweet_first, *sweet_waiting[SWEET_WAITING];
static unsigned sweet_wait_at;
static struct sweet_use *sweet_uses;
static unsigned sweet_nr_uses, sweet_max_uses;
static uint64_t sweet_counts[4];            /* objects, uses, compared at a submit, reports */

static void
sweet_say(const char *format, ...)
{
   if (++sweet_counts[3] > 300)
      return;
   char line[400];
   va_list args;
   va_start(args, format);
   vsnprintf(line, sizeof line, format, args);
   va_end(args);
   fprintf(stderr, "SweetNativeMetal: CHECK %s\n", line);
}

void sweet_checks_say(const char *line);
void
sweet_checks_say(const char *line)
{
   pthread_mutex_lock(&sweet_lock);
   sweet_say("%s", line);
   pthread_mutex_unlock(&sweet_lock);
}

/* the offset in the library, as in the build's symbol list */
static unsigned long
sweet_site(const void *site)
{
   Dl_info where;
   return site && dladdr(site, &where) ? (unsigned long)((const char *)site - (const char *)where.dli_fbase) : 0;
}

static const char *
sweet_name(uint32_t id, char *text, size_t bytes)
{
   const struct sweet_info *i = sweet_infos ? &sweet_infos[id % SWEET_INFOS] : NULL;
   if (i && i->id == id)
      snprintf(text, bytes, "%s #%u of %u bytes at %#x from +%#lx", i->kind == 'o' ? "object" : "stream", id, i->size, i->iova, sweet_site(i->site));
   else
      snprintf(text, bytes, "#%u", id);
   return text;
}

static uint64_t
sweet_sum(const uint32_t *at, uint32_t dwords)
{
   uint64_t sum = 0xcbf29ce484222325ull;
   for (uint32_t i = 0; i < dwords; i++)
      sum = (sum ^ at[i]) * 0x100000001b3ull;
   return sum;
}

static void
sweet_born(struct fd_ringbuffer_sp *r, uint32_t size, char kind, const void *site)
{
   const uint64_t iova = r->ring_bo->iova + r->offset;
   pthread_mutex_lock(&sweet_lock);
   if (!sweet_owner) {
      sweet_owner = (uint32_t *)calloc(SWEET_GRAINS, sizeof(uint32_t));
      sweet_infos = (struct sweet_info *)calloc(SWEET_INFOS, sizeof(struct sweet_info));
      fprintf(stderr, "SweetNativeMetal: CHECK build: command memory is watched\n");
   }
   if (!++sweet_ids)
      ++sweet_ids;
   r->sweet_id = sweet_ids;
   r->sweet_magic = SWEET_LIVE;
   r->sweet_kind = kind;
   r->sweet_limit = 0;
   r->sweet_dwords = 0;
   r->sweet_copy = NULL;
   r->sweet_next = r->sweet_prev = NULL;
   sweet_counts[0]++;
   char a[120], b[120];
   if (r->offset + size > r->ring_bo->size)
      sweet_say("BEYOND: %s: %u bytes from %u in a buffer of %u (+%#lx)", kind == 'o' ? "object" : "stream", size, r->offset, r->ring_bo->size, sweet_site(site));
   if (iova + size <= 1ull << 32) {
      sweet_infos[r->sweet_id % SWEET_INFOS] = (struct sweet_info){r->sweet_id, (uint32_t)iova, size, site, kind};
      uint32_t told = 0;
      for (uint32_t g = (uint32_t)(iova >> SWEET_GRAIN), end = (uint32_t)((iova + size + 63) >> SWEET_GRAIN); g < end; g++) {
         if (sweet_owner[g] && sweet_owner[g] != told) {
            told = sweet_owner[g];
            sweet_say("OVERLAP: new %s lies over live %s", sweet_name(r->sweet_id, a, sizeof a), sweet_name(told, b, sizeof b));
         }
         sweet_owner[g] = r->sweet_id;
      }
   }
   if (kind == 'o') {
      r->sweet_next = sweet_first;
      if (sweet_first)
         sweet_first->sweet_prev = r;
      sweet_first = r;
   }
   pthread_mutex_unlock(&sweet_lock);
}

static void
sweet_disown(struct fd_ringbuffer_sp *r, uint32_t from, uint32_t to)
{
   const uint64_t iova = r->ring_bo->iova + r->offset;
   if (iova + to > 1ull << 32)
      return;
   for (uint32_t g = (uint32_t)((iova + from + 63) >> SWEET_GRAIN), end = (uint32_t)((iova + to + 63) >> SWEET_GRAIN); g < end; g++)
      if (sweet_owner[g] == r->sweet_id)
         sweet_owner[g] = 0;
}

/* the next stream begins behind what this one holds so far */
static void
sweet_trimmed(struct fd_ringbuffer_sp *r, uint32_t used)
{
   pthread_mutex_lock(&sweet_lock);
   sweet_disown(r, used, r->base.size);
   r->sweet_limit = align(used, 64) + 1;
   pthread_mutex_unlock(&sweet_lock);
}

static void
sweet_gone(struct fd_ringbuffer_sp *r)
{
   char a[120];
   pthread_mutex_lock(&sweet_lock);
   if (r->sweet_magic != SWEET_LIVE)
      sweet_say("RELEASED TWICE: %s (%#x)", sweet_name(r->sweet_id, a, sizeof a), r->sweet_magic);
   else if (r->sweet_kind) {
      sweet_disown(r, 0, r->base.size);
      if (r->sweet_kind == 'o') {
         if (r->sweet_prev) r->sweet_prev->sweet_next = r->sweet_next; else sweet_first = r->sweet_next;
         if (r->sweet_next) r->sweet_next->sweet_prev = r->sweet_prev;
      }
      free(r->sweet_copy);
      r->sweet_copy = NULL;
   }
   r->sweet_magic = SWEET_DEAD;
   pthread_mutex_unlock(&sweet_lock);
}

/* released objects are given back late, so that a use after the release is seen and not some other object */
static void
sweet_free_late(struct fd_ringbuffer_sp *r)
{
   pthread_mutex_lock(&sweet_lock);
   struct fd_ringbuffer_sp *old = sweet_waiting[sweet_wait_at];
   sweet_waiting[sweet_wait_at] = r;
   sweet_wait_at = (sweet_wait_at + 1) % SWEET_WAITING;
   pthread_mutex_unlock(&sweet_lock);
   free(old);
}

static void
sweet_differs(const char *what, uint32_t id, const uint32_t *was, const uint32_t *now, uint32_t dwords)
{
   char a[120];
   uint32_t first = dwords, count = 0;
   for (uint32_t i = 0; was && i < dwords; i++)
      if (was[i] != now[i]) {
         if (first == dwords) first = i;
         count++;
      }
   if (!was || first == dwords) {
      sweet_say("CHANGED %s: %s", what, sweet_name(id, a, sizeof a));
      return;
   }
   const uint32_t i = first;
#define AT(p, k) ((k) < dwords ? (p)[k] : 0)
   sweet_say("CHANGED %s: %s: %u of %u dwords from %u: was %08x %08x %08x %08x %08x %08x is %08x %08x %08x %08x %08x %08x", what,
             sweet_name(id, a, sizeof a), count, dwords, first, AT(was, i), AT(was, i + 1), AT(was, i + 2), AT(was, i + 3), AT(was, i + 4), AT(was, i + 5),
             AT(now, i), AT(now, i + 1), AT(now, i + 2), AT(now, i + 3), AT(now, i + 4), AT(now, i + 5));
#undef AT
}

/* the GPU is pointed at this block */
static void
sweet_used(struct fd_ringbuffer_sp *r)
{
   const uint32_t *at = r->base.start;
   const uint32_t dwords = (uint32_t)(r->base.cur - r->base.start);
   char a[120];
   if (!r->sweet_kind && r->sweet_magic == SWEET_LIVE)
      return;
   pthread_mutex_lock(&sweet_lock);
   sweet_counts[1]++;
   if (r->sweet_magic != SWEET_LIVE) {
      sweet_say("USED AFTER RELEASE: %s (%#x)", sweet_name(r->sweet_id, a, sizeof a), r->sweet_magic);
      pthread_mutex_unlock(&sweet_lock);
      return;
   }
   if (r->sweet_limit && dwords * 4 > r->sweet_limit - 1)
      sweet_say("WOVEN: %s grew to %u bytes after the next one began at %u", sweet_name(r->sweet_id, a, sizeof a), dwords * 4, r->sweet_limit - 1);
   if (r->sweet_kind == 'o') {
      if (!r->sweet_copy) {
         r->sweet_copy = (uint32_t *)malloc(dwords * 4 + 4);
         r->sweet_dwords = dwords;
         memcpy(r->sweet_copy, at, dwords * 4);
      } else if (r->sweet_dwords != dwords) {
         sweet_say("GREW: %s from %u to %u dwords", sweet_name(r->sweet_id, a, sizeof a), r->sweet_dwords, dwords);
         free(r->sweet_copy);
         r->sweet_copy = NULL;
      } else if (memcmp(r->sweet_copy, at, dwords * 4)) {
         sweet_differs("SINCE ITS FIRST USE", r->sweet_id, r->sweet_copy, at, dwords);
         memcpy(r->sweet_copy, at, dwords * 4);
      }
   }
   if (sweet_nr_uses == sweet_max_uses && sweet_max_uses < 1u << 16) {
      sweet_max_uses = sweet_max_uses ? sweet_max_uses * 2 : 4096;
      sweet_uses = (struct sweet_use *)realloc(sweet_uses, sweet_max_uses * sizeof *sweet_uses);
   }
   if (sweet_nr_uses < sweet_max_uses)
      sweet_uses[sweet_nr_uses++] = (struct sweet_use){at, dwords, r->sweet_id, sweet_sum(at, dwords)};
   pthread_mutex_unlock(&sweet_lock);
}

/* before the kernel gets the jobs: is everything they point at as it was? */
static void
sweet_submitting(void)
{
   pthread_mutex_lock(&sweet_lock);
   for (unsigned i = 0; i < sweet_nr_uses; i++) {
      const struct sweet_use *u = &sweet_uses[i];
      sweet_counts[2]++;
      if (sweet_sum(u->at, u->dwords) != u->sum)
         sweet_differs("BEFORE ITS SUBMIT", u->id, NULL, u->at, u->dwords);
   }
   sweet_nr_uses = 0;
   pthread_mutex_unlock(&sweet_lock);
}

/* `find=ADDRESS` in the live file: which live objects name this address? As the CPU reads them now, and as they were. */
void
sweet_checks_find(uint32_t address)
{
   unsigned live = 0, found = 0;
   char a[120];
   pthread_mutex_lock(&sweet_lock);
   for (struct fd_ringbuffer_sp *r = sweet_first; r; r = r->sweet_next) {
      const uint32_t dwords = (uint32_t)(r->base.cur - r->base.start);
      live++;
      for (uint32_t i = 0; i < dwords; i++) {
         const bool now = (r->base.start[i] & ~0xfffu) == (address & ~0xfffu);
         const bool was = r->sweet_copy && i < r->sweet_dwords && (r->sweet_copy[i] & ~0xfffu) == (address & ~0xfffu);
         if ((now || was) && ++found <= 24)
            fprintf(stderr, "SweetNativeMetal: CHECK FOUND %#x in dword %u of %u, %s%s: %s, next %08x\n", r->base.start[i], i, dwords,
                    now ? "now" : "", was ? " at first use" : "", sweet_name(r->sweet_id, a, sizeof a), i + 1 < dwords ? r->base.start[i + 1] : 0);
      }
   }
   fprintf(stderr, "SweetNativeMetal: CHECK looked for %#x in %u live objects: %u places; %llu blocks so far, %llu uses, %llu compared at submits, %llu reports\n",
           address, live, found, (unsigned long long)sweet_counts[0], (unsigned long long)sweet_counts[1], (unsigned long long)sweet_counts[2], (unsigned long long)sweet_counts[3]);
   pthread_mutex_unlock(&sweet_lock);
}

void
sweet_assert_failed(const char *func, const char *file, int line, const char *what)
{
   static struct {int line; const char *file; unsigned count;} seen[512];
   static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
   pthread_mutex_lock(&lock);
   unsigned i = 0;
   while (i < 511 && seen[i].count && (seen[i].line != line || seen[i].file != file))
      i++;
   seen[i].line = line;
   seen[i].file = file;
   const unsigned count = ++seen[i].count;
   pthread_mutex_unlock(&lock);
   if (count <= 3 || (count & (count - 1)) == 0) {
      const char *base = strrchr(file, '/');
      fprintf(stderr, "SweetNativeMetal: ASSERT %s:%d %s: %s (%u times)\n", base ? base + 1 : file, line, func, what, count);
   }
}
#endif
