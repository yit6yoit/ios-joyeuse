/* SPDX-License-Identifier: MIT */
/* ---- parallel render encoders: each sub-encoder records into a list of its own; the lists run in the order the
 * sub-encoders were made ------------------------------------------------------------------------------------------- */
@interface SweetNativeWorkList : NSObject {
@public
    SweetNativeMetalCommandBuffer *_real;NSMutableArray *_list;
}
@end
@implementation SweetNativeWorkList
- (id)initWithCommandBuffer:(SweetNativeMetalCommandBuffer *)cb {
    self=[super init];if(self){_real=cb;_list=[[NSMutableArray alloc] init];}return self;
}
- (void)dealloc {[_list release];[super dealloc];}
- (id)device {return [_real device];}
- (id)commandQueue {return [_real commandQueue];}
- (void)failWith:(const char *)why {[_real failWith:why];}
- (void)recordWork:(SweetNativeMetalWork *)work {[work nativeRetainAll];@synchronized(self){[_list addObject:work];}}
- (void)nativeRecordBarrier {SweetNativeMetalWork *w=[SweetNativeMetalWork new];w->nativeBarrier=YES;[self recordWork:w];[w release];}
@end
@interface SweetNativeParallelEncoder : NSObject {
    SweetNativeMetalCommandBuffer *_cb;MTLRenderPassDescriptor *_first,*_rest,*_last;NSMutableArray *_lists;NSString *_nativeLabel;BOOL _ended;
}
@end
