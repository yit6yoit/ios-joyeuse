#include "SweetNativeAdrenoClient.cpp"
#include "bsd/dev/sweet_adreno_cp.h"
#include "sim.h"
#include <vector>
#include <algorithm>
extern "C" int sweet_native_adreno_prepare_vm(const a618_smmu_io *,const a618_dma_region *,a618_smmu_result *);
extern "C" int sweet_native_adreno_adopt(const a618_dma_region *,uintptr_t,uintptr_t,uintptr_t,unsigned);
extern "C" int sweet_native_adreno_render_profile(uintptr_t,NativeAdrenoAbiDeviceInfo *info){*info={0x06010800,512u*1024u,0x100000,0x1fffffffff000ull,0x40000000ull,0x30000000ull,14,6,0,2,NativeAdrenoDeviceClientIova,0};return 0;}
extern "C" void *sweet_native_adreno_kmap(void *,uint64_t,uint64_t,size_t,uint64_t,int);
static int failures=0,checks=0; extern bool dead_core;
extern "C" int sweet_native_adreno_submit(const uint32_t *,unsigned,unsigned *); int kernel_copy(){uint32_t w[2]={0x70108000,0};unsigned f=0;return sweet_native_adreno_submit(w,1,&f);}
#define CHECK(c) do{++checks;if(!(c)){++failures;printf("FAILED line %d: %s\n",__LINE__,#c);}}while(0)
struct Bo{uint64_t handle,iova,bytes;};
struct App{ Process p; IOUserClient *c=nullptr; NativeAdrenoAbiDeviceInfo info{}; std::vector<Bo> bos; std::vector<uint64_t> fences; uint64_t at=0; };
static std::vector<App *> apps; static std::vector<int> dying;
void sim_kill(int pid){dying.push_back(pid);}
static void closed(App *a){ cur=&a->p; IOUserClient *c=a->c; a->c=nullptr; c->clientClose(); c->release(); a->bos.clear(); }
void sim_deaths(){ static bool in; if(in)return; in=true; while(!dying.empty()){int pid=dying.back();dying.pop_back();Process *was=cur;for(App *a:apps)if(a->p.pid==pid&&a->c){a->p.dead=true;closed(a);}cur=was;} in=false; }
template<class I,class O> static IOReturn call(App *a,unsigned m,const I *i,O *o){ cur=&a->p; IOExternalMethodArguments x; x.structureInput=i;x.structureInputSize=i?sizeof *i:0;x.structureOutput=o;x.structureOutputSize=o?sizeof *o:0; return a->c->externalMethod(m,&x,nullptr,nullptr,nullptr); }
static char none;
static IOReturn open(App *a){ cur=&a->p; IOReturn e=published->newUserClient((task_t)&a->p,nullptr,0x4147,nullptr,&a->c); if(e)return e; e=call<char,NativeAdrenoAbiDeviceInfo>(a,NativeAdrenoMethodGetDeviceInfo,nullptr,&a->info); a->at=a->info.va_start; return e; }
static App *app(const char *name,const char *path,int pid){ App *a=new App; a->p={name,pid,path,0,false}; apps.push_back(a); return a; }
static IOReturn buffer(App *a,uint64_t bytes){ NativeAdrenoAbiBoAlloc r{bytes,12,0};NativeAdrenoAbiBoAllocReply h{}; IOReturn e=call(a,NativeAdrenoMethodBoAlloc,&r,&h);if(e)return e;
 if(a->at+bytes>a->info.va_start+a->info.va_size){NativeAdrenoAbiBoFree f{h.handle};call<NativeAdrenoAbiBoFree,char>(a,NativeAdrenoMethodBoFree,&f,nullptr);return kIOReturnNoMemory;}
 NativeAdrenoAbiBoMap m{h.handle,a->at,3,0,2,0};NativeAdrenoAbiBoMapReply mr{}; e=call(a,NativeAdrenoMethodBoMap,&m,&mr); if(e){NativeAdrenoAbiBoFree f{h.handle};call<NativeAdrenoAbiBoFree,char>(a,NativeAdrenoMethodBoFree,&f,nullptr);return e;}
 a->bos.push_back({h.handle,a->at,bytes});a->at+=bytes+4096;return 0; }
static IOReturn drop(App *a,size_t i){ NativeAdrenoAbiBoFree f{a->bos[i].handle}; IOReturn e=call<NativeAdrenoAbiBoFree,char>(a,NativeAdrenoMethodBoFree,&f,nullptr); if(!e)a->bos.erase(a->bos.begin()+i); return e; }
static IOReturn draw(App *a,size_t n){ static NativeAdrenoAbiSubmitResources r; memset(&r,0,sizeof r); r.commands.buffer_count=1; r.commands.buffers[0]={a->bos[0].handle,a->bos[0].iova,64}; r.resource_count=(uint32_t)std::min(n,a->bos.size()); for(unsigned i=0;i<r.resource_count;++i)r.resources[i]={a->bos[i].handle,3,0}; NativeAdrenoAbiSubmitReply o{}; IOReturn e=call(a,NativeAdrenoMethodSubmitResources,&r,&o); if(!e)a->fences.push_back(o.fence); return e; }
static IOReturn waitf(App *a,uint64_t f,uint64_t ns){ NativeAdrenoAbiWaitFence w{f,ns}; return call<NativeAdrenoAbiWaitFence,char>(a,NativeAdrenoMethodWaitFence,&w,nullptr); }
static bool tables_right(){ for(App *a:apps)if(a->c)for(auto &b:a->bos){bool ok;translate_mock(b.iova,&ok);if(!ok)return false;translate_mock(b.iova+b.bytes-1,&ok);if(!ok)return false;translate_mock(b.iova+b.bytes,&ok);if(ok)return false;} return true; }
#define BUNDLE "/private/var/containers/Bundle/Application/0-1/"
int main(int argc,char **){ quiet=argc<2; sim_init(); a618_smmu_result r{};
 int e=sweet_native_adreno_prepare_vm(&hardware,&region,&r); CHECK(e==0); if(e){printf("prepare %d\n",e);return 1;}
 core_regs[0x800]=A618_CP_RING_IOVA;core_regs[0x802]=(1u<<27)|(2u<<8)|12;core_regs[0x804]=A618_CP_SHADOW_IOVA;core_regs[0x807]=29;core_regs[0x808]=1;
 *(uint32_t *)(region.cpu+A618_CP_SHADOW_OFFSET)=29;*(uint32_t *)(region.cpu+A618_CP_FENCE_OFFSET)=1;sim_ring_start(29);
 e=sweet_native_adreno_adopt(&region,(uintptr_t)core_regs,(uintptr_t)gmu_regs,(uintptr_t)smmu,1); CHECK(e==0); CHECK(published!=nullptr); if(e||!published)return 1;
 // who gets it
 App *bb=app("backboardd","/usr/libexec/backboardd",10); CHECK(open(bb)==0); CHECK(bb->info.va_start==0x40000000&&bb->info.va_size==0x30000000);
 App *again=app("backboardd","/usr/libexec/backboardd",11); CHECK(open(again)==kIOReturnBusy);
 App *daemon=app("locationd","/usr/libexec/locationd",12); CHECK(open(daemon)==kIOReturnNotPrivileged);
 App *widget=app("WeatherWidget",BUNDLE "Weather.app/PlugIns/WeatherWidget.appex/WeatherWidget",13); CHECK(open(widget)==kIOReturnNotPrivileged);
 App *webkit=app("com.apple.WebKit.GPU","/System/Library/Frameworks/WebKit.framework/XPCServices/com.apple.WebKit.GPU.xpc/com.apple.WebKit.GPU",14); CHECK(open(webkit)==0); CHECK(webkit->info.va_size==0x20000000);
 App *content=app("com.apple.WebKit.WebContent","/x",15); CHECK(open(content)==kIOReturnNotPrivileged);
 App *poster=app("PridePosterExtension","/x",16); CHECK(open(poster)==0); CHECK(poster->info.va_size==0x8000000&&poster->info.va_start==0x94000000);
 strlcpy(sweet_gpu_names,"-com.apple.WebKit.GPU,locationd",sizeof sweet_gpu_names); App *w2=app("com.apple.WebKit.GPU","/x",17); CHECK(open(w2)==kIOReturnNotPrivileged); CHECK(open(daemon)==0); closed(daemon);
 sweet_gpu_apps=2; CHECK(open(widget)==0); closed(widget); CHECK(open(w2)==kIOReturnNotPrivileged); sweet_gpu_apps=0; App *none1=app("Game",BUNDLE "Game.app/Game",18); CHECK(open(none1)==kIOReturnNotPrivileged); sweet_gpu_apps=1;
 // buffers, both kinds of address, drawing
 for(int i=0;i<200;++i)CHECK(buffer(bb,0x4000*(1+i%9))==0); for(int i=0;i<3000;++i)CHECK(buffer(webkit,i%50?0x4000:0x300000)==0); CHECK(tables_right()); CHECK(draw(bb,200)==0); CHECK(draw(webkit,1000)==0); CHECK(waitf(webkit,webkit->fences.back(),1000000000)==0);
 { NativeAdrenoAbiBoAlloc q{0x4000,12,0};NativeAdrenoAbiBoAllocReply h{};CHECK(call(webkit,NativeAdrenoMethodBoAlloc,&q,&h)==0);NativeAdrenoAbiBoMap m{h.handle,0x40000000,3,0,2,0};NativeAdrenoAbiBoMapReply mr{};CHECK(call(webkit,NativeAdrenoMethodBoMap,&m,&mr)==kIOReturnBadArgument);
   NativeAdrenoAbiBoFree f{h.handle};CHECK((call<NativeAdrenoAbiBoFree,char>(webkit,NativeAdrenoMethodBoFree,&f,nullptr))==0);CHECK((call<NativeAdrenoAbiBoFree,char>(webkit,NativeAdrenoMethodBoFree,&f,nullptr))==kIOReturnBadArgument); }
 // random work: allocate, free, draw; the tables stay right
 srand(7); for(int i=0;i<6000;++i){ App *a=rand()%3?webkit:rand()%2?bb:poster; int what=rand()%10; if(what<4)buffer(a,0x1000*(1+rand()%40));/*may be out of addresses: this test only counts upwards*/ else if(what<8&&a->bos.size()>2)CHECK(drop(a,1+rand()%(a->bos.size()-1))==0); else if(!a->bos.empty()){IOReturn d=draw(a,300);CHECK(d==0||d==kIOReturnBusy);} if(i%500==0)CHECK(tables_right()); }
 CHECK(tables_right()); CHECK(!backend.lost);
 // an app's jobs: three at most, the compositor still gets its own
 CHECK(waitf(webkit,webkit->fences.back(),2000000000)==0); job_us=30000; int given=0; for(int i=0;i<10;++i)if(draw(webkit,50)==0)++given; CHECK(given==3); for(int i=0;i<4;++i)CHECK(draw(bb,50)==0); CHECK(waitf(bb,bb->fences.back(),2000000000)==0); job_us=500;
 // a bad address: reported, everything goes on; a fault of another kind is fatal later
 smmu[0x8060/4]=0x12345000; smmu[0x8058/4]=0x80000002; CHECK(draw(bb,10)==0); CHECK(!backend.lost); CHECK(sweet_gpu_bad_accesses==1); CHECK((smmu[0x8058/4]&0xc00001fe)==0); core_regs[0x201]=1u<<24; { IOReturn d=draw(bb,10); CHECK(d==0); CHECK(!backend.lost); }  CHECK(waitf(bb,bb->fences.back(),1000000000)==0);
 // the report says whose address it was
 { char what[96]; const Bo b=bb->bos[1]; backend.vm->explain(b.iova+0x10,what,sizeof what); CHECK(!strncmp(what,"mapped: +0x10 ",14)); CHECK(drop(bb,1)==0); sim_ns+=5000000; backend.vm->explain(b.iova+0x10,what,sizeof what); CHECK(strstr(what,"freed ")&&strstr(what,"+0x10 of ")); backend.vm->explain(0x1d9d9bd5b5600,what,sizeof what); CHECK(!strncmp(what,"not among",9)); }
 // an app killed while its long jobs run: others keep drawing, everything comes back
 long before=live_memory; size_t mine=webkit->bos.size(); job_us=900000; for(int i=0;i<3;++i)draw(webkit,300); uint64_t t0=sim_ns; closed(webkit); CHECK(!backend.lost); CHECK(live_memory==before-(long)mine); printf("killed with %zu buffers and 3 jobs of 0.9 s: %.2f s\n",mine,(sim_ns-t0)/1e9); job_us=500; CHECK(tables_right()); CHECK(draw(bb,50)==0);
 // windows: apps until there is no room, then the oldest suspended one goes
 std::vector<App *> g; static char names[20][16]; for(int i=0;i<12;++i){ snprintf(names[i],16,"Game%d",i); App *a=app(names[i],BUNDLE "Game.app/Game",100+i); IOReturn o=open(a); CHECK(o==0); if(o){printf("open %d: %#x\n",i,o);break;} printf("%s %#llx+%#llx\n",a->p.name,(unsigned long long)a->info.va_start,(unsigned long long)a->info.va_size); CHECK(buffer(a,0x100000)==0); CHECK(draw(a,1)==0); CHECK(waitf(a,a->fences.back(),1000000000)==0); g.push_back(a); a->p.suspended=1; sim_ns+=1000000000ull; }
 int alive=0; for(App *a:g)alive+=a->c!=nullptr; printf("apps alive %d\n",alive); CHECK(alive>=3&&alive<=4); CHECK(tables_right()); CHECK(!backend.lost);
 for(App *a:apps)for(App *b:apps)if(a!=b&&a->c&&b->c)CHECK(a->info.va_start+a->info.va_size<=b->info.va_start||b->info.va_start+b->info.va_size<=a->info.va_start);
 // all awake and busy: no victim, smaller windows, then a refusal
 for(App *a:apps)a->p.suspended=0; int extra=0; std::vector<App *> more; static char n2[30][16]; for(int i=0;i<30;++i){ snprintf(n2[i],16,"Busy%d",i); for(App *a:apps)if(a->c&&a!=bb)draw(a,1); sim_ns+=1000000; App *a=app(n2[i],BUNDLE "Busy.app/Busy",200+i); IOReturn o=open(a); if(o){CHECK(o==kIOReturnBusy);break;} buffer(a,0x4000);++extra; more.push_back(a);} printf("busy apps let in: %d, windows %#llx\n",extra,(unsigned long long)backend.windows); CHECK(extra<15);
 // everything ends
 for(App *a:apps)if(a->c&&a!=bb)closed(a); CHECK(backend.windows==0x0000f0001fffffffull); for(unsigned i=1;i<MaxSlots;++i)CHECK(!backend.slot[i]); size_t bbn=bb->bos.size(); CHECK(backend.vm->objectCount()==bbn+3); while(bb->bos.size()>1)CHECK(drop(bb,1)==0); CHECK(draw(bb,1)==0);
 // the compositor is started again
 closed(bb); CHECK(backend.vm->objectCount()==3); CHECK(open(bb)==0); CHECK(buffer(bb,0x4000)==0); CHECK(draw(bb,1)==0); CHECK(live_memory==2);
 // a job that never ends: the GPU is started again, the compositor's frames go on, the third time the app is refused
 App *bad=app("Hang",BUNDLE "Hang.app/Hang",300); CHECK(open(bad)==0); CHECK(buffer(bad,0x4000)==0); CHECK(waitf(bb,bb->fences.back(),1000000000)==0);
 sweet_gpu_restarts=0; for(int round=1;round<=3;++round){ CHECK(draw(bad,1)==0); gpu_stuck=true; CHECK(draw(bb,1)==0); t0=sim_ns; IOReturn w=waitf(bb,bb->fences.back(),5000000000ull); CHECK(w==0); printf("hang %d: the compositor went on after %.2f s, restarts %d\n",round,(sim_ns-t0)/1e9,sweet_gpu_restarts); CHECK(!backend.lost); CHECK(sweet_gpu_restarts==round); CHECK(waitf(bad,bad->fences.back(),1000000000)==0); for(int i=0;i<20;++i){CHECK(draw(bb,1)==0);CHECK(waitf(bb,bb->fences.back(),1000000000)==0);} }
 CHECK(draw(bad,1)==kIOReturnNotReady); CHECK(buffer(bb,0x8000)==0); CHECK(tables_right()); closed(bad); CHECK(!backend.lost); CHECK(backend.windows==0x0000f0001fffffffull);
 // an app that ends while its job hangs; an error of the command processor
 App *b2=app("Hang2",BUNDLE "Hang.app/Hang",301); CHECK(open(b2)==0); CHECK(buffer(b2,0x4000)==0); CHECK(draw(b2,1)==0); gpu_stuck=true; closed(b2); CHECK(!backend.lost); CHECK(sweet_gpu_restarts==4); CHECK(draw(bb,1)==0); CHECK(waitf(bb,bb->fences.back(),1000000000)==0);
 CHECK(draw(bb,1)==0); core_regs[0x201]=1u<<9; CHECK(draw(bb,1)==0); CHECK(sweet_gpu_restarts==5); CHECK(waitf(bb,bb->fences.back(),1000000000)==0); CHECK(!backend.lost);
 // the frame buffer's own copies share the ring
 { extern int kernel_copy(); CHECK(kernel_copy()==0); }
 // a core that does not come back
 CHECK(draw(bb,1)==0); gpu_stuck=true; dead_core=true; t0=sim_ns; IOReturn w=waitf(bb,bb->fences.back(),20000000000ull); CHECK(w!=0); CHECK(backend.lost); printf("dead core: given up after %.1f s\n",(sim_ns-t0)/1e9);
 printf("%d checks, %d failed\n",checks,failures); return failures!=0; }
