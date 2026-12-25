/* SPDX-License-Identifier: MIT
 * SWEET_HISTORY=1: what the driver was asked to do lately, in a ring in memory: draws, clears, copies, passes, images made and
 * given back. Touching /var/local/sweet-native-history writes it to /private/var/tmp/sweet-history.bin (looked at once a second,
 * when a pass ends). For a picture that is wrong and stays: which of all this put it there? scripts/history.py reads it.
 * After every restart of a hung GPU it is written as well, to sweet-hang-PROCESS-N.bin (the first 6), after bad accesses to
 * sweet-bad-PROCESS-N.bin (the first 4), and with SWEET_HISTORY=2 the programs of
 * the last draws follow, each compared with its copy in graphics memory (a difference is said in the log). "where" is the place in the command buffer, for the kernel's report "GPU at: ... IB2=.../left". */
#ifndef SWEET_HISTORY_H
#define SWEET_HISTORY_H
#include <stdbool.h>
#include <stdint.h>

struct sweet_event {
   uint64_t time;                     /* ns */
   uint32_t kind;                     /* D draw, C clear, B copy, P pass handed over, N image made, X image gone, I image taken over, F canvas descriptor */
   uint32_t batch;                    /* which pass */
   uint16_t w, h, box[4], box2[4];    /* pass or image; scissor, or from; or to */
   uint32_t count, flags, shader, textures, vertex;
   uint64_t target[2], tex[8];        /* GPU addresses */
   uint16_t format[2], tex_format[8], tex_w[8], tex_h[8];
   float view[4], color[4];
   uint64_t where, program, vertex_program;
};

#ifdef __cplusplus
extern "C" {
#endif
extern int sweet_history_on;           /* -1: not asked yet */
struct sweet_event *sweet_history_slot(uint32_t kind);
void sweet_history_poll(void);
struct fd_ringbuffer;
uint64_t sweet_ring_iova(struct fd_ringbuffer *ring);   /* freedreno_ringbuffer_sp.c */
#ifdef __cplusplus
}
#endif

static inline struct sweet_event *
sweet_history(uint32_t kind)
{
   return sweet_history_on ? sweet_history_slot(kind) : 0;
}

#ifdef SWEET_HISTORY_BODY
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#ifdef __APPLE__
#include <sys/sysctl.h>
#endif
#include <time.h>
#include <unistd.h>
#define SWEET_EVENTS 49152u
int sweet_history_on = -1;
static struct sweet_event *sweet_events;
static uint32_t sweet_events_seen;

struct sweet_event *
sweet_history_slot(uint32_t kind)
{
   if (sweet_history_on < 0) {
      sweet_history_on = getenv("SWEET_HISTORY") != NULL;
      if (sweet_history_on && !(sweet_events = (struct sweet_event *)calloc(SWEET_EVENTS, sizeof *sweet_events)))
         sweet_history_on = 0;
   }
   if (!sweet_history_on || !sweet_events)
      return NULL;
   struct sweet_event *e = &sweet_events[__atomic_fetch_add(&sweet_events_seen, 1, __ATOMIC_RELAXED) % SWEET_EVENTS];
   memset(e, 0, sizeof *e);
   struct timespec now;
   clock_gettime(CLOCK_MONOTONIC, &now);
   e->time = now.tv_sec * 1000000000ull + now.tv_nsec;
   e->kind = kind;
   return e;
}

void *__fd_bo_map(struct fd_bo *bo);

/* One program: head, what the compiler made, and what lies in graphics memory if that is something else. */
static ssize_t
sweet_history_program(int f, const struct ir3_shader_variant *v)
{
   const uint32_t words = v->info.sizedwords;
   const uint32_t *there = v->bo ? (const uint32_t *)__fd_bo_map(v->bo) : NULL;
   uint32_t bad = 0, first = 0;
   for (uint32_t i = 0; there && i < words; i++)
      if (there[i] != v->bin[i] && !bad++)
         first = i;
   const uint64_t at = v->bo ? v->bo->iova : 0;
   const uint32_t head[10] = {0x324f5250, v->shader_id, v->id, words, v->constlen, v->info.max_reg + 1, (uint32_t)at, (uint32_t)(at >> 32), v->type, bad};
   ssize_t n = write(f, head, sizeof head);
   n += write(f, v->bin, words * 4);
   if (bad) {
      n += write(f, there, words * 4);
      fprintf(stderr, "SweetNativeMetal: program %x.%u at 0x%llx is damaged in graphics memory: %u of %u words, the first at %u is %08x and should be %08x\n",
              v->shader_id, v->id, (unsigned long long)at, bad, words, first, there[first], v->bin[first]);
   }
   return n;
}

static void
sweet_history_write(const char *path)
{
   int f = open(path, O_CREAT | O_TRUNC | O_WRONLY, 0644);
   if (f < 0)
      return;
   const uint32_t head[4] = {0x54534948, sizeof(struct sweet_event), SWEET_EVENTS, sweet_events_seen};
   ssize_t n = write(f, head, sizeof head);
   n += write(f, sweet_events, SWEET_EVENTS * sizeof *sweet_events);
   if (atoi(getenv("SWEET_HISTORY")) >= 2) {
      const void *had[512];
      unsigned count = 0;
      for (uint32_t back = 1; back <= 12000 && back < sweet_events_seen && count < 510; back++) {
         const struct sweet_event *e = &sweet_events[(sweet_events_seen - back) % SWEET_EVENTS];
         for (unsigned stage = 0; e->kind == 'D' && stage < 2; stage++) {
            const struct ir3_shader_variant *v = (const struct ir3_shader_variant *)(uintptr_t)(stage ? e->vertex_program : e->program);
            bool known = !v;
            for (unsigned i = 0; i < count && !known; i++)
               known = had[i] == v;
            if (known || v->shader_id != (stage ? e->vertex : e->shader) >> 4 || !v->bin)
               continue;
            had[count++] = v;
            n += sweet_history_program(f, v);
         }
      }
   }
   close(f);
   fprintf(stderr, "SweetNativeMetal: history of %u events written, %lld bytes: %s\n", sweet_events_seen, (long long)n, path);
}

void
sweet_history_poll(void)
{
   static time_t looked, written;
   static bool first = true;
   static int restarts, hangs, accesses, marks;
   if (sweet_history_on <= 0)
      return;
   const time_t now = time(NULL);
   if (now == looked)
      return;
   looked = now;
   struct stat s;
   const time_t asked = stat("/var/local/sweet-native-history", &s) ? 0 : s.st_mtime;
   const bool go = !first && asked && asked != written;
   written = asked;
   int count = 0;
#ifdef __APPLE__
   size_t size = sizeof count;
   if (sysctlbyname("kern.sweet_gpu_restarts", &count, &size, NULL, 0))
      count = 0;
#endif
   if (!first && count != restarts && hangs < 6) {
      char path[64];
      snprintf(path, sizeof path, "/private/var/tmp/sweet-hang-%d-%d.bin", (int)getpid(), ++hangs);
      sweet_history_write(path);
   }
   restarts = count;
   int wrong = 0;                  /* the same after an access to memory that is not there, which need not end in a hang */
#ifdef __APPLE__
   size = sizeof wrong;
   if (sysctlbyname("kern.sweet_gpu_bad_accesses", &wrong, &size, NULL, 0))
      wrong = 0;
#endif
   if (!first && wrong != accesses && marks < 4) {
      char path[64];
      snprintf(path, sizeof path, "/private/var/tmp/sweet-bad-%d-%d.bin", (int)getpid(), ++marks);
      sweet_history_write(path);
   }
   accesses = wrong;
   first = false;
   if (go)
      sweet_history_write("/private/var/tmp/sweet-history.bin");
}
#endif
#endif
