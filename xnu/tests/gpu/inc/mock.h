// Stand-ins for the kernel around the GPU code, for a test on the PC.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <errno.h>
typedef uintptr_t vm_offset_t; typedef size_t vm_size_t;
typedef int IOReturn; typedef uint32_t UInt32; typedef uint32_t IOOptionBits; typedef uint32_t boolean_t;
#define APPLE_KEXT_OVERRIDE override
#define NSEC_PER_SEC 1000000000ull
#define NSEC_PER_USEC 1000ull
#define MAXPATHLEN 1024
enum : IOReturn { kIOReturnSuccess=0, kIOReturnBase=(int)0xe00002bc, kIOReturnNoMemory=(int)0xe00002bd, kIOReturnNoResources=(int)0xe00002be,
 kIOReturnBadArgument=(int)0xe00002c2, kIOReturnUnsupported=(int)0xe00002c7, kIOReturnIOError=(int)0xe00002ca, kIOReturnBusy=(int)0xe00002d5,
 kIOReturnTimeout=(int)0xe00002d6, kIOReturnNotReady=(int)0xe00002d8, kIOReturnNotPrivileged=(int)0xe00002c1, kIOReturnVMError=(int)0xe00002c8,
 kIOReturnNotAttached=(int)0xe00002d9, kIOReturnInternalError=(int)0xe00002c9, kIOReturnError=(int)0xe00002bc };
enum { kIOMapDefaultCache=0, kIODirectionOut=2 };
#define IONew(T,n) ((T *)calloc((n),sizeof(T)))
#define IODelete(p,T,n) ::free(p)
#define IOMalloc(n) malloc(n)
#define IOFree(p,n) ::free(p)
#define IOMallocData(n) malloc(n)
#define IOFreeData(p,n) ::free(p)
extern bool quiet; extern unsigned log_lines;
void IOLog(const char *,...) __attribute__((format(printf,1,2)));
struct IOLock { bool held; };
IOLock *IOLockAlloc(); bool IOLockTryLock(IOLock *); void IOLockLock(IOLock *); void IOLockUnlock(IOLock *);
void IODelay(unsigned us);
extern "C" { uint64_t mach_absolute_time(void); }
void absolutetime_to_nanoseconds(uint64_t,uint64_t *); void nanoseconds_to_absolutetime(uint64_t,uint64_t *);
bool mock_boot_arg(const char *,void *,size_t);
#define PE_parse_boot_argn(n,p,s) mock_boot_arg(n,p,s)
#define panic(...) (fprintf(stderr,__VA_ARGS__),fprintf(stderr,"\n"),abort())
// threads
typedef void *event_t; enum { THREAD_UNINT, TIMEOUT_URGENCY_SYS_CRITICAL }; typedef void (*thread_continue_t)(void *,int);
#define THREAD_CONTINUE_NULL nullptr
typedef struct processor *processor_t;
int assert_wait_deadline_with_leeway(event_t,int,int,uint64_t,uint64_t); int thread_block(void *);
int cpu_number();
typedef struct mock_task *task_t;
#define TASK_NULL nullptr
task_t current_task();
extern "C" boolean_t task_is_app_suspended(task_t);
// processes
typedef struct proc *proc_t; typedef struct vnode *vnode_t;
extern "C" { proc_t current_proc(); int proc_selfpid(); void proc_selfname(char *,int); void proc_signal(int,int); proc_t proc_find(int); int proc_rele(proc_t);
 char *proc_best_name(proc_t); int vn_getpath(vnode_t,char *,int *); int vnode_put(vnode_t); vnode_t proc_getexecutablevnode(proc_t); }
#ifndef SIGKILL
#define SIGKILL 9
#endif
#define SYSCTL_DECL(x)
#define SYSCTL_INT(a,b,c,d,e,f,g) static_assert(true,"")
#define SYSCTL_STRING(a,b,c,d,e,f,g) static_assert(true,"")
static inline char *strnstr(const char *s,const char *f,size_t){return (char *)strstr(s,f);}
// objects
class OSObject { int refs=1; public: virtual ~OSObject(){} virtual void free(){delete this;} void retain(){++refs;} void release(){assert(refs>0);if(!--refs)free();} int count() const{return refs;} };
class OSDictionary : public OSObject {};
#define OSDeclareDefaultStructors(C) public: C(){}
#define OSDefineMetaClassAndStructors(C,B)
class IOMemoryDescriptor : public OSObject { public: size_t getLength(){return 0;} int prepare(int){return 0;} int complete(int){return 0;} size_t readBytes(size_t,void *,size_t){return 0;} };
class IOBufferMemoryDescriptor : public IOMemoryDescriptor {};
class IOUserClient;
class IOService : public OSObject { public: bool init(){return true;} bool attach(IOService *){return true;} bool start(IOService *){return true;} void setName(const char *){} 
 void setProperty(const char *,const char *){} void setProperty(const char *,uint64_t,int){} void registerService(); bool terminate(){return true;} static IOService *getPlatform(){return nullptr;}
 virtual IOReturn newUserClient(task_t,void *,UInt32,OSDictionary *,IOUserClient **){return kIOReturnUnsupported;} };
struct IOExternalMethodArguments { uint32_t scalarInputCount=0,scalarOutputCount=0; IOMemoryDescriptor *structureInputDescriptor=nullptr,*structureOutputDescriptor=nullptr;
 const void *structureInput=nullptr; void *structureOutput=nullptr; uint32_t structureInputSize=0,structureOutputSize=0; };
struct IOExternalMethodDispatch;
class IOUserClient : public IOService { public: bool initWithTask(task_t,void *,UInt32,OSDictionary *){return true;}
 virtual IOReturn externalMethod(uint32_t,IOExternalMethodArguments *,IOExternalMethodDispatch *,OSObject *,void *){return 0;}
 virtual IOReturn clientMemoryForType(UInt32,IOOptionBits *,IOMemoryDescriptor **){return 0;} virtual IOReturn clientClose(){return 0;} };
