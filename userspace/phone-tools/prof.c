/* SPDX-License-Identifier: MIT */
/* prof PID [SECONDS] [MS]: samples the running threads of a process; prints per thread its CPU time, and every different
 * stack with its count (raw addresses; scripts/prof.py on the PC names them). */
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach-o/dyld_images.h>
#include <mach-o/loader.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern kern_return_t mach_vm_read_overwrite(vm_map_t, uint64_t, uint64_t, uint64_t, uint64_t *);
enum { DEPTH = 24, STACKS = 8192, THREADS = 256 };
static struct stack { uint64_t tid; uint32_t count, depth; uint64_t pc[DEPTH]; } stacks[STACKS];
static struct thr { uint64_t tid, first, last; uint32_t running, seen; char name[64]; } threads[THREADS];
static unsigned nstacks, nthreads;
static task_t task;

static bool
get(uint64_t address, void *to, uint64_t size)
{
	uint64_t got = 0;
	return mach_vm_read_overwrite(task, address, size, (uint64_t)to, &got) == KERN_SUCCESS && got == size;
}

static struct thr *
thread_slot(uint64_t tid)
{
	for (unsigned i = 0; i < nthreads; i++) if (threads[i].tid == tid) return &threads[i];
	if (nthreads == THREADS) return NULL;
	threads[nthreads].tid = tid;
	return &threads[nthreads++];
}

static void
sample(thread_t t)
{
	thread_identifier_info_data_t id; thread_basic_info_data_t basic; mach_msg_type_number_t n = THREAD_IDENTIFIER_INFO_COUNT;
	if (thread_info(t, THREAD_IDENTIFIER_INFO, (thread_info_t)&id, &n)) return;
	n = THREAD_BASIC_INFO_COUNT;
	if (thread_info(t, THREAD_BASIC_INFO, (thread_info_t)&basic, &n)) return;
	struct thr *s = thread_slot(id.thread_id);
	if (!s) return;
	const uint64_t us = (basic.user_time.seconds + (uint64_t)basic.system_time.seconds) * 1000000 + basic.user_time.microseconds + basic.system_time.microseconds;
	if (!s->seen++) {
		thread_extended_info_data_t ext; n = THREAD_EXTENDED_INFO_COUNT; s->first = us;
		if (!thread_info(t, THREAD_EXTENDED_INFO, (thread_info_t)&ext, &n)) strlcpy(s->name, ext.pth_name, sizeof(s->name));
	}
	const bool ran = us != s->last && s->seen > 1;
	s->last = us;
	if (basic.run_state != TH_STATE_RUNNING && !ran) return;
	s->running++;
	arm_thread_state64_t state; n = ARM_THREAD_STATE64_COUNT;
	if (thread_suspend(t)) return;
	struct stack now = { .tid = id.thread_id, .count = 1 };
	if (!thread_get_state(t, ARM_THREAD_STATE64, (thread_state_t)&state, &n)) {
		uint64_t fp = state.__fp, frame[2];
		now.pc[now.depth++] = state.__pc; now.pc[now.depth++] = state.__lr;
		while (now.depth < DEPTH && fp && !(fp & 7) && get(fp, frame, 16)) {
			if (frame[1] < 0x1000) break;
			if (now.depth > 2 || frame[1] != state.__lr) now.pc[now.depth++] = frame[1];
			if (frame[0] <= fp) break;
			fp = frame[0];
		}
	}
	thread_resume(t);
	for (unsigned i = 0; i < nstacks; i++)
		if (stacks[i].tid == now.tid && stacks[i].depth == now.depth && !memcmp(stacks[i].pc, now.pc, now.depth * 8)) { stacks[i].count++; return; }
	if (nstacks < STACKS) stacks[nstacks++] = now;
}

static void
images(void)
{
	task_dyld_info_data_t info; mach_msg_type_number_t n = TASK_DYLD_INFO_COUNT; struct dyld_all_image_infos all;
	if (task_info(task, TASK_DYLD_INFO, (task_info_t)&info, &n) || !get(info.all_image_info_addr, &all, sizeof(all))) return;
	printf("slide %#lx\n", (unsigned long)all.sharedCacheSlide);
	for (uint32_t i = 0; i < all.infoArrayCount; i++) {
		struct dyld_image_info image; char path[256] = ""; struct mach_header_64 mh;
		if (!get((uint64_t)&all.infoArray[i], &image, sizeof(image)) || !get((uint64_t)image.imageLoadAddress, &mh, sizeof(mh))) continue;
		if (mh.flags & 0x80000000u) continue;           /* in the shared cache: the slide is enough */
		for (unsigned k = 0; k < sizeof(path) - 1 && get((uint64_t)image.imageFilePath + k, path + k, 1) && path[k]; k++) {}
		printf("image %p %s\n", (void *)image.imageLoadAddress, path);
	}
}

int
main(int argc, char **argv)
{
	if (argc < 2) return fprintf(stderr, "usage: prof PID [SECONDS] [MS]\n"), 2;
	const double secs = argc > 2 ? atof(argv[2]) : 5, ms = argc > 3 ? atof(argv[3]) : 2;
	if (task_for_pid(mach_task_self(), atoi(argv[1]), &task)) return fprintf(stderr, "prof: no access to %s\n", argv[1]), 1;
	mach_timebase_info_data_t tb; mach_timebase_info(&tb);
	const uint64_t start = mach_absolute_time(), length = (uint64_t)(secs * 1e9 * tb.denom / tb.numer);
	unsigned rounds = 0;
	while (mach_absolute_time() - start < length) {
		thread_act_array_t list; mach_msg_type_number_t n;
		if (task_threads(task, &list, &n)) break;
		for (unsigned i = 0; i < n; i++) { sample(list[i]); mach_port_deallocate(mach_task_self(), list[i]); }
		vm_deallocate(mach_task_self(), (vm_address_t)list, n * sizeof(*list));
		rounds++; usleep((useconds_t)(ms * 1000));
	}
	const double took = (double)(mach_absolute_time() - start) * tb.numer / tb.denom / 1e9;
	printf("prof: %u rounds in %.2f s\n", rounds, took);
	images();
	for (unsigned i = 0; i < nthreads; i++)
		if (threads[i].last - threads[i].first > 1000)
			printf("thread %#llx %.1f%% %s\n", threads[i].tid, (double)(threads[i].last - threads[i].first) / took / 1e4, threads[i].name);
	for (unsigned i = 0; i < nstacks; i++) {
		printf("stack %#llx %u", stacks[i].tid, stacks[i].count);
		for (unsigned k = 0; k < stacks[i].depth; k++) printf(" %#llx", stacks[i].pc[k] & 0x7fffffffffull);
		printf("\n");
	}
	return 0;
}
