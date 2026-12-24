/* SPDX-License-Identifier: MIT
 * SWEET_HISTORY=1: what the driver was asked to do lately, in a ring in memory: draws, clears, copies, passes, images made and
 * given back. Touching /var/local/sweet-native-history writes it to /private/var/tmp/sweet-history.bin (looked at once a second,
 * when a pass ends). For a picture that is wrong and stays: which of all this put it there? scripts/history.py reads it. */
#ifndef SWEET_HISTORY_H
#define SWEET_HISTORY_H
#include <stdbool.h>
#include <stdint.h>

struct sweet_event {
   uint64_t time;                     /* ns */
   uint32_t kind;                     /* D draw, C clear, B copy, P pass handed over, N image made, X image gone, I image taken over */
   uint32_t batch;                    /* which pass */
   uint16_t w, h, box[4], box2[4];    /* pass or image; scissor, or from; or to */
   uint32_t count, flags, shader, textures;
   uint64_t target[2], tex[8];        /* GPU addresses */
   uint16_t format[2], tex_format[8], tex_w[8], tex_h[8];
   float view[4], color[4];
};

#ifdef __cplusplus
extern "C" {
#endif
extern int sweet_history_on;           /* -1: not asked yet */
struct sweet_event *sweet_history_slot(uint32_t kind);
void sweet_history_poll(void);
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

void
sweet_history_poll(void)
{
   static time_t looked, written;
   static bool first = true;
   if (sweet_history_on <= 0)
      return;
   const time_t now = time(NULL);
   if (now == looked)
      return;
   looked = now;
   struct stat s;
   const time_t asked = stat("/var/local/sweet-native-history", &s) ? 0 : s.st_mtime;
   const bool go = !first && asked && asked != written;
   first = false;
   written = asked;
   if (!go)
      return;
   int f = open("/private/var/tmp/sweet-history.bin", O_CREAT | O_TRUNC | O_WRONLY, 0644);
   if (f < 0)
      return;
   const uint32_t head[4] = {0x54534948, sizeof(struct sweet_event), SWEET_EVENTS, sweet_events_seen};
   ssize_t n = write(f, head, sizeof head);
   n += write(f, sweet_events, SWEET_EVENTS * sizeof *sweet_events);
   close(f);
   fprintf(stderr, "SweetNativeMetal: history of %u events written, %lld bytes\n", sweet_events_seen, (long long)n);
}
#endif
#endif
