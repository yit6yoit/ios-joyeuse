
/* 26c: the blit encoder (see tools/prepare-sweet-native-metal.py adapt_blit). Every copy is recorded as a
 * SweetNativeMetalWork and runs in order with the draws and dispatches at -commit. */
@interface SweetNativeMetalBlitEncoder : NSObject {
@public
	id _cb;
	NSString *_label;
}
@end
@implementation SweetNativeMetalBlitEncoder
+ (void)load
{
	const char *names[] = { "MTLCommandEncoder", "MTLBlitCommandEncoder", "MTLBlitCommandEncoderSPI" };
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		Protocol *p = objc_getProtocol(names[i]);
		if (p != NULL && !class_conformsToProtocol(self, p)) class_addProtocol(self, p);
	}
}
- (void)dealloc { [_cb release]; [_label release]; [super dealloc]; }
- (id)device { return [_cb device]; }
- (NSString *)label { return _label; }
- (void)setLabel:(NSString *)label { [_label release]; _label = [label copy]; }
- (void)endEncoding {}
- (void)insertDebugSignpost:(NSString *)s { (void)s; }
- (void)pushDebugGroup:(NSString *)s { (void)s; }
- (void)popDebugGroup {}
- (void)updateFence:(id)fence { (void)fence; }
- (void)waitForFence:(id)fence { (void)fence; }
- (void)synchronizeResource:(id)r { (void)r; }
- (void)synchronizeTexture:(id)t slice:(NSUInteger)s level:(NSUInteger)l { (void)t; (void)s; (void)l; }
- (void)optimizeContentsForGPUAccess:(id)t { (void)t; }
- (void)optimizeContentsForGPUAccess:(id)t slice:(NSUInteger)s level:(NSUInteger)l { (void)t; (void)s; (void)l; }
- (void)optimizeContentsForCPUAccess:(id)t { (void)t; }
- (void)optimizeContentsForCPUAccess:(id)t slice:(NSUInteger)s level:(NSUInteger)l { (void)t; (void)s; (void)l; }
- (void)nativeRecord:(SweetNativeMetalWork *)work { [_cb recordWork:work]; [work release]; }
- (void)copyFromTexture:(id)src sourceSlice:(NSUInteger)ss sourceLevel:(NSUInteger)sl sourceOrigin:(MTLOrigin)so
             sourceSize:(MTLSize)size toTexture:(id)dst destinationSlice:(NSUInteger)ds destinationLevel:(NSUInteger)dl
      destinationOrigin:(MTLOrigin)dorg
{
	if (src == nil || dst == nil) return;
	SweetNativeMetalWork *work = [SweetNativeMetalWork new];
	work->nativeBlit = 1; work->color[0] = src; work->color[1] = dst;
	work->blitSrcSlice = (unsigned)ss; work->blitSrcLevel = (unsigned)sl; work->blitDstSlice = (unsigned)ds; work->blitDstLevel = (unsigned)dl;
	work->blitSrcOrigin[0] = (unsigned)so.x; work->blitSrcOrigin[1] = (unsigned)so.y; work->blitSrcOrigin[2] = (unsigned)so.z;
	work->blitSize[0] = (unsigned)size.width; work->blitSize[1] = (unsigned)size.height; work->blitSize[2] = (unsigned)size.depth;
	work->blitDstOrigin[0] = (unsigned)dorg.x; work->blitDstOrigin[1] = (unsigned)dorg.y; work->blitDstOrigin[2] = (unsigned)dorg.z;
	[self nativeRecord:work];
}
- (void)copyFromTexture:(id)src sourceSlice:(NSUInteger)ss sourceLevel:(NSUInteger)sl sourceOrigin:(MTLOrigin)so
             sourceSize:(MTLSize)size toTexture:(id)dst destinationSlice:(NSUInteger)ds destinationLevel:(NSUInteger)dl
      destinationOrigin:(MTLOrigin)dorg options:(NSUInteger)options
{
	(void)options;
	[self copyFromTexture:src sourceSlice:ss sourceLevel:sl sourceOrigin:so sourceSize:size toTexture:dst
	     destinationSlice:ds destinationLevel:dl destinationOrigin:dorg];
}
- (void)copyFromTexture:(id)src sourceSlice:(NSUInteger)ss sourceLevel:(NSUInteger)sl toTexture:(id)dst
       destinationSlice:(NSUInteger)ds destinationLevel:(NSUInteger)dl sliceCount:(NSUInteger)slices levelCount:(NSUInteger)levels
{
	if (src == nil || dst == nil) return;
	for (NSUInteger l = 0; l < levels; l++)
		for (NSUInteger i = 0; i < slices; i++) {
			NSUInteger w = [src width] >> (sl + l), h = [src height] >> (sl + l);
			NSUInteger d = [src textureType] == MTLTextureType3D ? [src depth] >> (sl + l) : 1;
			MTLSize size = MTLSizeMake(w ? w : 1, h ? h : 1, d ? d : 1);
			[self copyFromTexture:src sourceSlice:ss + i sourceLevel:sl + l sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:size
			            toTexture:dst destinationSlice:ds + i destinationLevel:dl + l destinationOrigin:MTLOriginMake(0, 0, 0)];
		}
}
- (void)copyFromTexture:(id)src toTexture:(id)dst
{
	if (src == nil || dst == nil) return;
	NSUInteger levels = MIN([src mipmapLevelCount], [dst mipmapLevelCount]), slices = MIN([src arrayLength], [dst arrayLength]);
	if ([src textureType] == MTLTextureTypeCube || [src textureType] == MTLTextureTypeCubeArray) slices *= 6;
	[self copyFromTexture:src sourceSlice:0 sourceLevel:0 toTexture:dst destinationSlice:0 destinationLevel:0
	           sliceCount:slices ? slices : 1 levelCount:levels ? levels : 1];
}
- (void)generateMipmapsForTexture:(id)texture
{
	if (texture == nil || [texture mipmapLevelCount] < 2) return;
	SweetNativeMetalWork *work = [SweetNativeMetalWork new];
	work->nativeBlit = 2; work->color[0] = texture;
	[self nativeRecord:work];
}
- (void)copyFromBuffer:(id)src sourceOffset:(NSUInteger)so toBuffer:(id)dst destinationOffset:(NSUInteger)dof size:(NSUInteger)size
{
	if (src == nil || dst == nil || size == 0) return;
	SweetNativeMetalWork *work = [SweetNativeMetalWork new];
	work->nativeBlit = 3; work->color[0] = src; work->color[1] = dst;
	work->blitSrcOffset = so; work->blitDstOffset = dof; work->blitBytes = size;
	[self nativeRecord:work];
}
- (void)fillBuffer:(id)buffer range:(NSRange)range value:(uint8_t)value
{
	if (buffer == nil || range.length == 0) return;
	SweetNativeMetalWork *work = [SweetNativeMetalWork new];
	work->nativeBlit = 4; work->color[0] = buffer;
	work->blitDstOffset = range.location; work->blitBytes = range.length; work->blitValue = value;
	[self nativeRecord:work];
}
/* MTLBlitOption: 1 = the depth, 2 = the stencil of a combined format */
- (void)nativeCopy:(unsigned)kind buffer:(id)buffer offset:(NSUInteger)o row:(NSUInteger)bpr image:(NSUInteger)bpi texture:(id)t slice:(NSUInteger)s
             level:(NSUInteger)l origin:(MTLOrigin)org size:(MTLSize)size options:(NSUInteger)options
{
	if (buffer == nil || t == nil || size.width == 0 || size.height == 0 || size.depth == 0) return;
	SweetNativeMetalWork *work = [SweetNativeMetalWork new];
	work->nativeBlit = kind; work->color[0] = buffer; work->color[1] = t;
	work->blitSrcOffset = o; work->blitRowBytes = bpr; work->blitImageBytes = bpi; work->blitDstSlice = (unsigned)s; work->blitDstLevel = (unsigned)l;
	work->blitDstOrigin[0] = (unsigned)org.x; work->blitDstOrigin[1] = (unsigned)org.y; work->blitDstOrigin[2] = (unsigned)org.z;
	work->blitSize[0] = (unsigned)size.width; work->blitSize[1] = (unsigned)size.height; work->blitSize[2] = (unsigned)size.depth;
	work->blitAspect = options & 1 ? 1 : options & 2 ? 2 : 0;
	[self nativeRecord:work];
}
- (void)copyFromBuffer:(id)src sourceOffset:(NSUInteger)so sourceBytesPerRow:(NSUInteger)bpr sourceBytesPerImage:(NSUInteger)bpi
            sourceSize:(MTLSize)size toTexture:(id)dst destinationSlice:(NSUInteger)ds destinationLevel:(NSUInteger)dl
     destinationOrigin:(MTLOrigin)dorg options:(NSUInteger)options
{
	[self nativeCopy:5 buffer:src offset:so row:bpr image:bpi texture:dst slice:ds level:dl origin:dorg size:size options:options];
}
- (void)copyFromBuffer:(id)src sourceOffset:(NSUInteger)so sourceBytesPerRow:(NSUInteger)bpr sourceBytesPerImage:(NSUInteger)bpi
            sourceSize:(MTLSize)size toTexture:(id)dst destinationSlice:(NSUInteger)ds destinationLevel:(NSUInteger)dl
     destinationOrigin:(MTLOrigin)dorg
{
	[self nativeCopy:5 buffer:src offset:so row:bpr image:bpi texture:dst slice:ds level:dl origin:dorg size:size options:0];
}
- (void)copyFromTexture:(id)src sourceSlice:(NSUInteger)ss sourceLevel:(NSUInteger)sl sourceOrigin:(MTLOrigin)so
             sourceSize:(MTLSize)size toBuffer:(id)dst destinationOffset:(NSUInteger)dof destinationBytesPerRow:(NSUInteger)bpr
destinationBytesPerImage:(NSUInteger)bpi options:(NSUInteger)options
{
	[self nativeCopy:6 buffer:dst offset:dof row:bpr image:bpi texture:src slice:ss level:sl origin:so size:size options:options];
}
- (void)copyFromTexture:(id)src sourceSlice:(NSUInteger)ss sourceLevel:(NSUInteger)sl sourceOrigin:(MTLOrigin)so
             sourceSize:(MTLSize)size toBuffer:(id)dst destinationOffset:(NSUInteger)dof destinationBytesPerRow:(NSUInteger)bpr
destinationBytesPerImage:(NSUInteger)bpi
{
	[self nativeCopy:6 buffer:dst offset:dof row:bpr image:bpi texture:src slice:ss level:sl origin:so size:size options:0];
}
@end
#include "SweetNative3DParallelImpl.inc"
static id native_blit_encoder_new(id commandBuffer)
{
	SweetNativeMetalBlitEncoder *e = [[SweetNativeMetalBlitEncoder alloc] init];
	e->_cb = [commandBuffer retain];
	static unsigned told;
	if (told++ < 4) rw_print("blit encoder made (26c)\n");
	return [e autorelease];
}

/* 26c glass dump writer (declared in SweetNativeDrawLog.inc) */
static void
native_glass_write(struct rwa_device *dev, id tex, unsigned n, const char *what)
{
	if (tex == nil || ![tex respondsToSelector:@selector(mesaTexture)])
		return;
	const unsigned fmt = (unsigned)[tex pixelFormat], w = (unsigned)[tex width], h = (unsigned)[tex height];
	const unsigned bpp = (fmt == 80 || fmt == 81 || fmt == 70 || fmt == 71) ? 4 : fmt == 115 ? 8 : (fmt == 1 || fmt == 10) ? 1 : 0;
	if (!bpp || !w || !h || (size_t)w * h * bpp > (64u << 20))
		return;
	char why[256] = {0};
	if (mesa.finish(dev, why, sizeof why) != 0) {
		fprintf(stderr, "SweetNativeMetal: glass-dump %u %s: finish failed: %s\n", n, what, why);
		return;
	}
	void *px = malloc((size_t)w * h * bpp);
	if (!px)
		return;
	const unsigned origin[3] = {0, 0, 0}, size[3] = {w, h, 1};
	if (mesa.texture_read([tex mesaTexture], 0, 0, origin, size, px, (size_t)w * bpp, why, sizeof why) != 0) {
		fprintf(stderr, "SweetNativeMetal: glass-dump %u %s: read failed: %s\n", n, what, why);
		free(px);
		return;
	}
	char path[96];
	snprintf(path, sizeof path, "/var/tmp/glass-%u-%s.raw", n, what);
	FILE *f = fopen(path, "wb");
	if (f) {
		const uint32_t hdr[5] = {0x44475753u, w, h, fmt, bpp};
		fwrite(hdr, sizeof hdr, 1, f);
		fwrite(px, (size_t)w * h * bpp, 1, f);
		fclose(f);
	}
	fprintf(stderr, "SweetNativeMetal: glass-dump %u %s %ux%u fmt %u -> %s%s\n", n, what, w, h, fmt, path, f ? "" : " (open failed)");
	free(px);
}
