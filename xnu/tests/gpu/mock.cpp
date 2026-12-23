#include "mock.h"
#include <stdarg.h>
#include <map>
#include "unixnu/NativeAdrenoMemory.h"
#include "bsd/dev/sweet_adreno_cp.h"
#include "sim.h"
bool quiet=true; unsigned log_lines=0;
void IOLog(const char *f,...) { ++log_lines; if(quiet)return; va_list a; va_start(a,f); vprintf(f,a); va_end(a); }
IOLock *IOLockAlloc(){return new IOLock{false};}
bool IOLockTryLock(IOLock *l){if(l->held)return false;l->held=true;return true;}
void IOLockLock(IOLock *l){ if(l->held)panic("lock taken twice"); l->held=true; }
void IOLockUnlock(IOLock *l){ if(!l->held)panic("lock not held"); l->held=false; }
uint64_t sim_ns=1000000;
static void pass(uint64_t ns){ sim_ns+=ns; sim_gpu(); }
void IODelay(unsigned us){pass(us*1000ull);}
extern "C" uint64_t mach_absolute_time(void){pass(200);return sim_ns;}
void absolutetime_to_nanoseconds(uint64_t a,uint64_t *b){*b=a;} void nanoseconds_to_absolutetime(uint64_t a,uint64_t *b){*b=a;}
static uint64_t deadline;
int assert_wait_deadline_with_leeway(event_t,int,int,uint64_t d,uint64_t){deadline=d;return 0;}
int thread_block(void *){ if(sim_ns<deadline)pass(deadline-sim_ns); sim_deaths(); return 0; }
extern "C" bool sweet_bind_dummy; unsigned processor_avail_count_=8;
extern "C" { uint32_t processor_avail_count=8; processor_t thread_bind(processor_t p){return p;} processor_t cpu_to_processor(int n){return (processor_t)(uintptr_t)(n+1);} int sweet_gpu_missed=0; int sweet_panic_restart_armed(){return 0;} }
int cpu_number(){return 7;}
Process *cur=nullptr;
task_t current_task(){return (task_t)cur;} extern "C" boolean_t task_is_app_suspended(task_t t){return ((Process *)t)->suspended;}
extern "C" { proc_t current_proc(){return (proc_t)cur;} int proc_selfpid(){return cur->pid;} void proc_selfname(char *b,int n){snprintf(b,n,"%s",cur->name);}
 void proc_signal(int pid,int){sim_kill(pid);} proc_t proc_find(int){return nullptr;} int proc_rele(proc_t){return 0;} char *proc_best_name(proc_t){return nullptr;}
 vnode_t proc_getexecutablevnode(proc_t p){return (vnode_t)p;} int vnode_put(vnode_t){return 0;} int vn_getpath(vnode_t v,char *b,int *n){snprintf(b,*n,"%s",((Process *)v)->path);return 0;} }
bool mock_boot_arg(const char *,void *,size_t){return false;}
IOService *published=nullptr; void IOService::registerService(){published=this;}
// ---- memory: numbers only, but for the page tables, which the pretend memory unit walks
struct Area{uint8_t *cpu;uint64_t bytes;}; static std::map<uint64_t,Area> areas; static uint64_t next_physical=0x100000000ull; static IOBufferMemoryDescriptor some; long live_memory=0;
uint8_t *physical_to_cpu(uint64_t p){auto i=areas.upper_bound(p);if(i==areas.begin())return nullptr;--i;return p-i->first<i->second.bytes?i->second.cpu+(p-i->first):nullptr;}
static uint64_t take(uint64_t n){ n=(n+0x3fff)&~0x3fffull; if(next_physical+n>0xf00000000ull)next_physical=0x100000000ull; uint64_t p=next_physical; next_physical+=n+0x4000; return p; }
IOReturn NativeAdrenoMemory::allocate(size_t bytes,unsigned,bool contiguous,size_t budget,bool pooled){
 if(backed())return kIOReturnBusy; if(!bytes||bytes>budget)return kIOReturnBadArgument;
 if(!contiguous || pooled) { if(contiguous && bytes>0x400000)return kIOReturnNoResources; }
 const size_t piece=contiguous?bytes:0x4000,n=(bytes+piece-1)/piece; spans_=(NativeAdrenoPhysicalSpan *)calloc(n,sizeof *spans_); span_count_=n;
 for(size_t i=0;i<n;++i)spans_[i]={i*piece,take(piece),i+1<n?piece:bytes-i*piece};
 if(contiguous && !pooled){void *m=nullptr;if(posix_memalign(&m,0x4000,(bytes+0x3fff)&~0x3fffull))abort();memset(m,0,bytes);mapping_=m;areas[spans_[0].physical]={(uint8_t *)m,bytes};}
 bytes_=bytes;descriptor_=&some;++live_memory;return 0;}
IOReturn NativeAdrenoMemory::importTask(void *,uint64_t,size_t bytes,unsigned out,size_t budget){IOReturn e=allocate(bytes,out,false,budget);imported_=&some;return e;}
IOReturn NativeAdrenoMemory::reservePool(unsigned,size_t){return kIOReturnNoResources;} size_t NativeAdrenoMemory::poolBytes(){return 0;} IOReturn NativeAdrenoMemory::writeCombinePool(){return 0;}
IOReturn NativeAdrenoMemory::makeWriteCombined(){write_combined_=true;return 0;}
IOReturn NativeAdrenoMemory::borrowBootStorage(void *m,uint64_t p,size_t bytes,unsigned){mapping_=m;spans_=(NativeAdrenoPhysicalSpan *)calloc(1,sizeof *spans_);spans_[0]={0,p,bytes};span_count_=1;bytes_=bytes;borrowed_nc_=true;return 0;}
IOReturn NativeAdrenoMemory::release(){ if(device_references_||quarantined_)return kIOReturnBusy; if(!backed())return 0; ::free(spans_);spans_=nullptr;span_count_=0;bytes_=0;descriptor_=nullptr;imported_=nullptr;mapping_=nullptr;write_combined_=false;borrowed_nc_=false;--live_memory;return 0;}
IOReturn NativeAdrenoMemory::holdForDevice(){if(!backed()||quarantined_)return kIOReturnNotReady;++device_references_;return 0;}
IOReturn NativeAdrenoMemory::retireAfterQuiescence(){if(!device_references_)return kIOReturnNotReady;--device_references_;return 0;}
IOReturn NativeAdrenoMemory::publishForDevice(size_t,size_t,bool,bool){return backed()&&!quarantined_?0:kIOReturnNotReady;}
IOReturn NativeAdrenoMemory::acquireDeviceWrites(size_t,size_t){return backed()&&!quarantined_?0:kIOReturnNotReady;}
IOMemoryDescriptor *NativeAdrenoMemory::userDescriptor() const{return descriptor_;}
IOReturn NativeAdrenoReassertWriteCombined(const NativeAdrenoPhysicalSpan *,size_t,uint32_t *){return 0;}
// ---- the memory unit's and the GPU's registers
uint32_t smmu[0x10000/4],core_regs[0x40000/4],gmu_regs[0x40000/4]; a618_dma_region region;
static uint32_t rd(void *,uint32_t o){return smmu[o/4];}
static void wr(void *,uint32_t o,uint32_t v){ if(o==0x8058)smmu[o/4]&=~v; else smmu[o/4]=v; }
uint64_t translate_mock(uint64_t va,bool *ok){ // 4 KiB pages, 32-bit input: levels 1 to 3
 *ok=false; uint64_t t=((uint64_t)smmu[0x8024/4]<<32|smmu[0x8020/4])&0x0000fffffffff000ull;
 if(va>>32)return 0;
 for(int level=1;level<=3;++level){ int shift=39-9*level; auto *p=(uint64_t *)physical_to_cpu(t); if(!p)return 0; uint64_t d=p[(va>>shift)&511]; if((d&3)!=3)return 0; t=d&0x0000fffffffff000ull; }
 *ok=true; return t|(va&4095);}
static uint64_t rd64(void *,uint32_t o){return (uint64_t)smmu[o/4+1]<<32|smmu[o/4];}
static void wr64(void *,uint32_t o,uint64_t v){ if(o==0x8800){bool ok;uint64_t p=translate_mock(v,&ok);v=ok?p&~4095ull:1;o=0x8050;} smmu[o/4]=(uint32_t)v;smmu[o/4+1]=(uint32_t)(v>>32); }
static void bar(void *){} static void del(void *,unsigned us){IODelay(us);}
a618_smmu_io hardware;
void sim_init(){ smmu[0x20/4]=0x48016605;smmu[0x24/4]=0x20008005;smmu[0x28/4]=0x7511;smmu[0]=0x40a&~8u;
 hardware={}; hardware.registers.read=rd;hardware.registers.write=wr;hardware.registers.delay_us=del;hardware.read64=rd64;hardware.write64=wr64;hardware.barrier=bar;
 void *m;if(posix_memalign(&m,0x4000,A618_CP_DMA_BYTES))abort();memset(m,0,A618_CP_DMA_BYTES);region.cpu=(decltype(region.cpu))m;region.bytes=A618_CP_DMA_BYTES;region.physical=0xa0000000;region.uncached=1; }
// ---- the pretend GPU: runs the ring, a job takes job_us
extern "C" { int a618_cp_restart(const a618_io *,const a618_io *,const a618_dma_region *,void (*)(void *),void *,a618_cp_result *); }
uint64_t job_us=500; bool gpu_stuck=false; unsigned jobs_run=0; static uint32_t rptr; static uint64_t busy_until; bool booting=false,dead_core=false; unsigned resets=0;
void sim_ring_start(uint32_t at){rptr=at;}
void sim_gpu(){
 if(!region.cpu||gpu_stuck)return;
 auto *ring=(volatile uint32_t *)((uint8_t *)region.cpu+A618_CP_RING_OFFSET); const uint32_t mask=0x8000/4-1;
 for(;;){ uint32_t wptr=core_regs[0x807]; if(rptr==wptr)return;
  // find this job's timestamp
  uint32_t at=rptr,seq=0,words[2]={0,0}; bool done=false;
  while(at!=wptr){ uint32_t h=ring[at],type=h>>28,n; if(type==7){n=h&0x3fff;uint32_t op=(h>>16)&0x7f; if(op==0x3d&&n==3&&ring[(at+1)&mask]==A618_CP_FENCE_IOVA+4){words[0]=1;words[1]=ring[(at+3)&mask];} if(op==0x46&&(ring[(at+1)&mask]&0xff)==4&&n==4){seq=ring[(at+4)&mask];} at=(at+1+n)&mask; if(op==0x62){done=true;break;} } else if(type==4){n=h&0x7f;at=(at+1+n)&mask;} else panic("bad packet %#x at %u",h,at); }
  if(!done)panic("job without an end");
  if(!busy_until)busy_until=sim_ns+(booting?10:job_us)*1000;
  if(sim_ns<busy_until)return;
  busy_until=0; ++jobs_run; rptr=at;
  if(words[0])((volatile uint32_t *)((uint8_t *)region.cpu+A618_CP_FENCE_OFFSET))[1]=words[1];
  if(seq)*(volatile uint32_t *)((uint8_t *)region.cpu+A618_CP_FENCE_OFFSET)=seq; *(volatile uint32_t *)((uint8_t *)region.cpu+A618_CP_SHADOW_OFFSET)=at; }
}
extern "C" { volatile uint32_t native_adreno_trace_stage,native_adreno_import_stage,native_adreno_pool_stats[8]; vm_offset_t ml_io_map(vm_offset_t,vm_size_t){return 0;} }
extern "C" int get_task_userstop(task_t t){return 0;}

// ---- the core as the restart code sees it
static uint32_t c_rd(void *b,uint32_t o){return ((uint32_t *)b)[o/4];}
static void c_wr(void *b,uint32_t o,uint32_t v){ uint32_t *r=(uint32_t *)b;
 if(b==(void *)core_regs){ if(o==0x10c&&v==1){memset(core_regs,0,sizeof core_regs);rptr=0;busy_until=0;gpu_stuck=false;++resets;} if(o==0x58){core_regs[0x5c/4]=gpu_stuck?0:v;} if(o==0x2020&&v==1&&!dead_core)core_regs[0x2048/4]|=4; if(o==0xdc){core_regs[0x804/4]&=~v;return;} }
 r[o/4]=v; }
static void c_del(void *,unsigned us){IODelay(us);}
extern "C" int a618_cp_configure_aperture(a618_pas_result *){return 0;}
extern "C" int sweet_gpu_restart(unsigned *wptr){ static a618_cp_result cp; a618_io g={core_regs,c_rd,c_wr,c_del},m={gmu_regs,c_rd,c_wr,c_del}; booting=true; int e=a618_cp_restart(&g,&m,&region,bar,nullptr,&cp); if(!e)e=a618_cp_leave_secure(&g,&m,&region,bar,nullptr,&cp); booting=false; *wptr=cp.wptr; if(e&&!dead_core)printf("restart errno %d phase %u first %s\n",e,cp.phase,cp.first_fault?cp.first_fault:"-"); return e; }
