/* SPDX-License-Identifier: MIT
 * joyeuse 3D part: the small Metal objects games and WebGL need around the encoders. Included by
 * SweetNativeMetal.m before the command buffer. */

/* ---- events ----------------------------------------------------------------------------------------------------
 * Apple's shared events live in a kernel interface this port does not have, so they are objects of this process:
 * signalled when the command buffer's fence retires, waited for by order (one GPU queue runs everything in commit
 * order) or, when nobody has committed the signal yet, by blocking the commit for a bounded time. */
@interface SweetNativeEvent : NSObject {
@public
    pthread_mutex_t _m;pthread_cond_t _c;
    uint64_t _value,_pending;   /* reached; and promised by committed command buffers */
    NSMutableArray *_waiters;
    id _nativeDevice;NSString *_nativeLabel;
}
- (void)setSignaledValue:(uint64_t)value;
@end
@implementation SweetNativeEvent
+ (void)load {
    const char *names[]={"MTLEvent","MTLSharedEvent","MTLSharedEventSPI"};
    for(unsigned i=0;i<3;i++){Protocol *p=objc_getProtocol(names[i]);if(p)class_addProtocol(self,p);}
}
- (id)initWithDevice:(id)device {
    self=[super init];if(!self)return nil;
    pthread_mutex_init(&_m,NULL);pthread_cond_init(&_c,NULL);_nativeDevice=[device retain];return self;
}
- (void)dealloc {
    pthread_cond_destroy(&_c);pthread_mutex_destroy(&_m);
    [_waiters release];[_nativeDevice release];[_nativeLabel release];[super dealloc];
}
- (id)device {return _nativeDevice;}
- (NSString *)label {return _nativeLabel;}
- (NSString *)retainedLabel {return [_nativeLabel retain];}
- (void)setLabel:(NSString *)l {NSString *c=[l copy];[_nativeLabel release];_nativeLabel=c;}
- (uint64_t)labelTraceID {return 0;}
- (uint64_t)globalTraceObjectID {return 0;}
- (BOOL)enableBarrier {return NO;}
- (void)setEnableBarrier:(BOOL)on {(void)on;}
- (unsigned)eventPort {return 0;}
- (id)newSharedEventHandle {
    static unsigned told;if(!told++)rw_print("a shared event was asked for a handle for another process: not supported\n");
    return nil;
}
- (uint64_t)signaledValue {pthread_mutex_lock(&_m);uint64_t v=_value;pthread_mutex_unlock(&_m);return v;}
- (void)nativePromise:(uint64_t)v {pthread_mutex_lock(&_m);if(v>_pending)_pending=v;pthread_mutex_unlock(&_m);}
- (void)setSignaledValue:(uint64_t)value {
    NSMutableArray *ready=nil;
    pthread_mutex_lock(&_m);
    _value=value;
    for(NSUInteger i=0;i<[_waiters count];) {
        NSDictionary *w=[_waiters objectAtIndex:i];
        if([[w objectForKey:@"value"] unsignedLongLongValue]>value){i++;continue;}
        if(!ready)ready=[[NSMutableArray alloc] init];
        [ready addObject:w];[_waiters removeObjectAtIndex:i];
    }
    pthread_cond_broadcast(&_c);pthread_mutex_unlock(&_m);
    for(NSDictionary *w in ready) {
        void (^block)(id,uint64_t)=[w objectForKey:@"block"];dispatch_queue_t q=(dispatch_queue_t)[w objectForKey:@"queue"];
        dispatch_async(q,^{block(self,value);});
    }
    [ready release];
}
- (void)notifyListener:(id)listener atValue:(uint64_t)value block:(void (^)(id,uint64_t))block {
    if(!block)return;
    dispatch_queue_t q=listener&&[listener respondsToSelector:@selector(dispatchQueue)]?[(MTLSharedEventListener *)listener dispatchQueue]:nil;
    if(!q)q=dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0);
    void (^copy)(id,uint64_t)=[block copy];
    pthread_mutex_lock(&_m);
    const uint64_t now=_value;
    if(now<value) {
        if(!_waiters)_waiters=[[NSMutableArray alloc] init];
        [_waiters addObject:[NSDictionary dictionaryWithObjectsAndKeys:[NSNumber numberWithUnsignedLongLong:value],@"value",
                                copy,@"block",(id)q,@"queue",nil]];
    }
    pthread_mutex_unlock(&_m);
    if(now>=value)dispatch_async(q,^{copy(self,now);});
    [copy release];
}
/* yes: reached (or, with promised, somebody earlier in commit order will reach it) */
- (BOOL)nativeWait:(uint64_t)value promised:(BOOL)promised milliseconds:(uint64_t)ms {
    struct timespec end;clock_gettime(CLOCK_REALTIME,&end);
    end.tv_sec+=(time_t)(ms/1000);end.tv_nsec+=(long)(ms%1000)*1000000;
    if(end.tv_nsec>=1000000000){end.tv_sec++;end.tv_nsec-=1000000000;}
    pthread_mutex_lock(&_m);
    int rc=0;
    while(_value<value && !(promised&&_pending>=value) && !rc)rc=pthread_cond_timedwait(&_c,&_m,&end);
    const BOOL ok=_value>=value||(promised&&_pending>=value);
    pthread_mutex_unlock(&_m);return ok;
}
- (BOOL)waitUntilSignaledValue:(uint64_t)value timeoutMS:(uint64_t)ms {
    return [self nativeWait:value promised:NO milliseconds:ms>3600000?3600000:ms];
}
@end

/* ---- fences: one GPU queue runs everything in order, so a fence has nothing to do ------------------------------- */
@interface SweetNativeFence : NSObject {id _nativeDevice;NSString *_nativeLabel;}
@end
@implementation SweetNativeFence
+ (void)load {Protocol *p=objc_getProtocol("MTLFence");if(p)class_addProtocol(self,p);}
- (id)initWithDevice:(id)device {self=[super init];if(self)_nativeDevice=[device retain];return self;}
- (void)dealloc {[_nativeDevice release];[_nativeLabel release];[super dealloc];}
- (id)device {return _nativeDevice;}
- (NSString *)label {return _nativeLabel;}
- (void)setLabel:(NSString *)l {NSString *c=[l copy];[_nativeLabel release];_nativeLabel=c;}
@end

/* ---- heaps: every resource gets memory of its own; aliasing resources then simply do not share it ---------------- */
@interface SweetNativeHeap : NSObject {
    id _nativeDevice;NSString *_nativeLabel;NSUInteger _size,_used,_storage,_cache,_hazard,_type,_options;
}
@end
@implementation SweetNativeHeap
+ (void)load {
    const char *names[]={"MTLHeap","MTLHeapSPI"};
    for(unsigned i=0;i<2;i++){Protocol *p=objc_getProtocol(names[i]);if(p)class_addProtocol(self,p);}
}
- (id)initWithDevice:(id)device descriptor:(MTLHeapDescriptor *)d {
    self=[super init];if(!self)return nil;
    _nativeDevice=[device retain];_size=[d size];_storage=[d storageMode];_cache=[d cpuCacheMode];
    _hazard=[d hazardTrackingMode];_type=[d type];_options=[d resourceOptions];return self;
}
- (void)dealloc {[_nativeDevice release];[_nativeLabel release];[super dealloc];}
- (id)device {return _nativeDevice;}
- (NSString *)label {return _nativeLabel;}
- (void)setLabel:(NSString *)l {NSString *c=[l copy];[_nativeLabel release];_nativeLabel=c;}
- (NSUInteger)size {return _size;}
- (NSUInteger)usedSize {return _used;}
- (NSUInteger)currentAllocatedSize {return _used;}
- (NSUInteger)storageMode {return _storage;}
- (NSUInteger)cpuCacheMode {return _cache;}
- (NSUInteger)hazardTrackingMode {return _hazard;}
- (NSUInteger)resourceOptions {return _options;}
- (NSUInteger)type {return _type;}
/* what fits: an engine that suballocates asks this before every resource; nothing is given back until the heap goes */
- (NSUInteger)maxAvailableSizeWithAlignment:(NSUInteger)a {(void)a;return _used<_size?_size-_used:0;}
- (NSUInteger)setPurgeableState:(NSUInteger)state {(void)state;return 2;}
- (id)newBufferWithLength:(NSUInteger)length options:(NSUInteger)options {
    id b=[_nativeDevice newBufferWithLength:length options:options];if(b)_used+=length;return b;
}
- (id)newBufferWithLength:(NSUInteger)length options:(NSUInteger)options offset:(NSUInteger)offset {
    (void)offset;return [_nativeDevice newBufferWithLength:length options:options];
}
- (id)newTextureWithDescriptor:(MTLTextureDescriptor *)d {return [_nativeDevice newTextureWithDescriptor:d];}
- (id)newTextureWithDescriptor:(MTLTextureDescriptor *)d offset:(NSUInteger)offset {
    (void)offset;return [_nativeDevice newTextureWithDescriptor:d];
}
@end

/* ---- a retained binding slot ------------------------------------------------------------------------------------- */
static inline void native_bind(id *slot,id value) {
    if(*slot==value)return;
    [value retain];[*slot release];*slot=value;
}
