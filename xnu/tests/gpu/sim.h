#pragma once
#include <vector>
struct Process { const char *name; int pid; const char *path; boolean_t suspended; bool dead; };
extern Process *cur; extern IOService *published; extern uint64_t sim_ns,job_us; extern bool gpu_stuck; extern unsigned jobs_run; extern long live_memory;
extern uint32_t smmu[],core_regs[],gmu_regs[]; extern a618_dma_region region; extern a618_smmu_io hardware;
void sim_init(); void sim_ring_start(uint32_t); void sim_gpu(); void sim_deaths(); void sim_kill(int pid); uint64_t translate_mock(uint64_t,bool *);
