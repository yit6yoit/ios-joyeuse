/* SPDX-License-Identifier: MIT */
/* the encoder behind -parallelRenderCommandEncoderWithDescriptor: (SweetNative3D.inc has the idea) */
@implementation SweetNativeParallelEncoder
+ (void)load {
    const char *names[]={"MTLCommandEncoder","MTLParallelRenderCommandEncoder","MTLParallelRenderCommandEncoderSPI"};
    for(unsigned i=0;i<3;i++){Protocol *p=objc_getProtocol(names[i]);if(p)class_addProtocol(self,p);}
}
- (id)initWithCommandBuffer:(SweetNativeMetalCommandBuffer *)cb descriptor:(MTLRenderPassDescriptor *)d {
    self=[super init];if(!self)return nil;
    _cb=[cb retain];_lists=[[NSMutableArray alloc] init];
    _first=[d copy];_rest=[d copy];_last=[d copy];
    for(unsigned i=0;i<10;i++) {
        MTLRenderPassAttachmentDescriptor *f,*r,*l;
        if(i<8){f=[[_first colorAttachments] objectAtIndexedSubscript:i];r=[[_rest colorAttachments] objectAtIndexedSubscript:i];l=[[_last colorAttachments] objectAtIndexedSubscript:i];}
        else if(i==8){f=[_first depthAttachment];r=[_rest depthAttachment];l=[_last depthAttachment];}
        else {f=[_first stencilAttachment];r=[_rest stencilAttachment];l=[_last stencilAttachment];}
        if([l texture]==nil)continue;
        f.resolveTexture=nil;f.storeAction=MTLStoreActionStore;
        r.resolveTexture=nil;r.storeAction=MTLStoreActionStore;r.loadAction=MTLLoadActionLoad;
    }
    return self;
}
- (void)dealloc {[self endEncoding];[_first release];[_rest release];[_last release];[_lists release];[_cb release];[_nativeLabel release];[super dealloc];}
- (id)device {return [_cb device];}
- (id)commandBuffer {return _cb;}
- (NSString *)label {return _nativeLabel;}
- (void)setLabel:(NSString *)l {NSString *c=[l copy];[_nativeLabel release];_nativeLabel=c;}
- (void)insertDebugSignpost:(NSString *)s {(void)s;}
- (void)pushDebugGroup:(NSString *)s {(void)s;}
- (void)popDebugGroup {}
- (id)renderCommandEncoder {
    @synchronized(self) {
        SweetNativeWorkList *list=[[[SweetNativeWorkList alloc] initWithCommandBuffer:_cb] autorelease];
        id e=[[[SweetNativeMetalRenderEncoder alloc] initWithRedwoodCommandBuffer:_cb recorder:list
                 descriptor:[_lists count]?_rest:_first] autorelease];
        [_lists addObject:list];return e;
    }
}
- (void)setColorStoreAction:(NSUInteger)a atIndex:(NSUInteger)i {if(i<8)[[_last colorAttachments] objectAtIndexedSubscript:i].storeAction=(MTLStoreAction)a;}
- (void)setDepthStoreAction:(NSUInteger)a {[_last depthAttachment].storeAction=(MTLStoreAction)a;}
- (void)setStencilStoreAction:(NSUInteger)a {[_last stencilAttachment].storeAction=(MTLStoreAction)a;}
- (void)setColorStoreActionOptions:(NSUInteger)o atIndex:(NSUInteger)i {(void)o;(void)i;}
- (void)setDepthStoreActionOptions:(NSUInteger)o {(void)o;}
- (void)setStencilStoreActionOptions:(NSUInteger)o {(void)o;}
- (void)endEncoding {
    if(_ended)return;
    _ended=YES;
    for(SweetNativeWorkList *list in _lists)for(SweetNativeMetalWork *w in list->_list)[_cb nativeAppendWork:w];
    /* and an empty pass for what happens after the last draw: resolves and discarded contents */
    if([_lists count]) {
        for(unsigned i=0;i<8;i++)[[_last colorAttachments] objectAtIndexedSubscript:i].loadAction=MTLLoadActionLoad;
        [_last depthAttachment].loadAction=MTLLoadActionLoad;[_last stencilAttachment].loadAction=MTLLoadActionLoad;
    }
    [[[[SweetNativeMetalRenderEncoder alloc] initWithRedwoodCommandBuffer:_cb recorder:_cb descriptor:_last] autorelease] endEncoding];
    [_lists removeAllObjects];
}
@end
