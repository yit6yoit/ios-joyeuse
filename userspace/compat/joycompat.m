/*
 * joycompat.dylib: loaded into every app and extension by the kernel (xnu/patches/0118, boot argument sweetcompat=0 = off).
 *
 * Only backboardd has a Metal device on this port. CoreImage then takes its OpenGL path, which has no driver either and
 * ends in a call through a null pointer: Settings > Notifications, for example, dies while it scales app icons.
 * Without a Metal device every CIContext becomes a JoyContext, which draws the few things a system app needs on the CPU:
 * a CGImage or 32-bit pixel buffer, moved, scaled, cropped or blurred. Anything else comes out as "no image", which
 * callers have to handle on a real iPhone too. PosterBoard (the wallpaper gallery) gets its preview from CALayer instead
 * of a Metal texture.
 */
#import <Accelerate/Accelerate.h>
#import <CoreImage/CoreImage.h>
#import <QuartzCore/QuartzCore.h>
#import <dlfcn.h>
#import <objc/message.h>
#import <objc/runtime.h>
#import <os/log.h>

enum { STEP_MOVE, STEP_CROP, STEP_PASS, STEP_BLUR };
static char step_key, target_key;

/* what one CoreImage operation did to its input */
@interface JoyStep : NSObject {
@public
	int kind;
	CIImage *from;
	CGAffineTransform move;
	CGRect crop;
	double sigma;
}
@end
@implementation JoyStep
- (void)dealloc { [from release]; [super dealloc]; }
@end

static bool
has_metal(void)
{
	static dispatch_once_t once;
	static bool yes;
	dispatch_once(&once, ^{
		id (*create)(void) = (id (*)(void))dlsym(RTLD_DEFAULT, "MTLCreateSystemDefaultDevice");
		id device = create ? create() : nil;
		yes = device != nil;
		[device release];
	});
	return yes;
}

static CIImage *
note(CIImage *out, CIImage *from, int kind, CGAffineTransform move, CGRect crop, double sigma)
{
	if (out && from && out != from && !has_metal()) {
		JoyStep *s = [JoyStep new];
		s->kind = kind; s->from = [from retain]; s->move = move; s->crop = crop; s->sigma = sigma;
		objc_setAssociatedObject(out, &step_key, s, OBJC_ASSOCIATION_RETAIN);
		[s release];
	}
	return out;
}

/* ---- drawing */

static bool draw(CIImage *im, CGContextRef c, CGRect visible, int depth);

static CGContextRef
bitmap(void *data, size_t w, size_t h, size_t row, CGColorSpaceRef cs, uint32_t info)
{
	if (!w || !h || w > 16384 || h > 16384) return NULL;
	CGColorSpaceRef srgb = NULL;
	if (!cs || CGColorSpaceGetModel(cs) != kCGColorSpaceModelRGB) cs = srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
	CGContextRef c = CGBitmapContextCreate(data, w, h, 8, row, cs, info);
	CGColorSpaceRelease(srgb);
	if (c) CGContextSetInterpolationQuality(c, kCGInterpolationHigh);
	return c;
}
#define BGRA (kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little)

static CGContextRef
render(CIImage *im, CGRect r, void *data, size_t row, CGColorSpaceRef cs, uint32_t info, int depth)
{
	r = CGRectStandardize(r);
	if (CGRectIsNull(r) || CGRectIsInfinite(r) || !(r.size.width > 0) || !(r.size.height > 0)) return NULL;
	CGContextRef c = bitmap(data, (size_t)ceil(r.size.width), (size_t)ceil(r.size.height), row, cs, info);
	if (!c) return NULL;
	if (data) CGContextClearRect(c, CGRectMake(0, 0, ceil(r.size.width), ceil(r.size.height)));
	CGContextTranslateCTM(c, -r.origin.x, -r.origin.y);
	if (!draw(im, c, r, depth)) { CGContextRelease(c); return NULL; }
	return c;
}

static bool
draw_blurred(JoyStep *s, CGContextRef c, CGRect visible, int depth)
{
	const double grow = ceil(3 * s->sigma);
	CGRect r = CGRectInset(visible, -grow, -grow);
	JoyStep *in = objc_getAssociatedObject(s->from, &step_key);
	if (in && in->kind == STEP_PASS) {      /* clamped: vImage repeats the edge pixels */
		r = CGRectIntersection(r, [in->from extent]);
	} else {
		r = CGRectIntersection(r, CGRectInset([s->from extent], -grow, -grow));
	}
	r = CGRectIntegral(r);
	CGContextRef a = CGRectIsEmpty(r) ? NULL : render(s->from, r, NULL, 0, CGBitmapContextGetColorSpace(c), BGRA, depth);
	if (!a) return false;
	vImage_Buffer one = { CGBitmapContextGetData(a), CGBitmapContextGetHeight(a), CGBitmapContextGetWidth(a), CGBitmapContextGetBytesPerRow(a) };
	vImage_Buffer two = one;
	two.data = malloc(one.rowBytes * one.height);
	uint32_t box = (uint32_t)floor(s->sigma * 3 * sqrt(2 * M_PI) / 4 + 0.5) | 1;     /* three boxes make a Gaussian */
	if (two.data && box > 1) {
		vImageBoxConvolve_ARGB8888(&one, &two, NULL, 0, 0, box, box, NULL, kvImageEdgeExtend);
		vImageBoxConvolve_ARGB8888(&two, &one, NULL, 0, 0, box, box, NULL, kvImageEdgeExtend);
		vImageBoxConvolve_ARGB8888(&one, &two, NULL, 0, 0, box, box, NULL, kvImageEdgeExtend);
		memcpy(one.data, two.data, one.rowBytes * one.height);
	}
	free(two.data);
	CGImageRef g = CGBitmapContextCreateImage(a);
	CGContextRelease(a);
	if (g) CGContextDrawImage(c, r, g);
	CGImageRelease(g);
	return g != NULL;
}

static bool
draw_pixels(CVPixelBufferRef b, CGContextRef c, CGRect extent)
{
	if (CVPixelBufferGetPixelFormatType(b) != kCVPixelFormatType_32BGRA ||
	    CVPixelBufferLockBaseAddress(b, kCVPixelBufferLock_ReadOnly)) return false;
	CGContextRef a = bitmap(CVPixelBufferGetBaseAddress(b), CVPixelBufferGetWidth(b), CVPixelBufferGetHeight(b),
	    CVPixelBufferGetBytesPerRow(b), NULL, BGRA);
	CGImageRef g = a ? CGBitmapContextCreateImage(a) : NULL;
	if (g) CGContextDrawImage(c, extent, g);
	CGImageRelease(g);
	CGContextRelease(a);
	CVPixelBufferUnlockBaseAddress(b, kCVPixelBufferLock_ReadOnly);
	return g != NULL;
}

/* visible: the part of IM's plane that matters */
static bool
draw(CIImage *im, CGContextRef c, CGRect visible, int depth)
{
	if (!im || depth > 24) return false;
	JoyStep *s = objc_getAssociatedObject(im, &step_key);
	bool ok = false;
	if (s) {
		CGContextSaveGState(c);
		switch (s->kind) {
		case STEP_MOVE:
			if (s->move.a * s->move.d - s->move.b * s->move.c == 0) break;
			CGContextConcatCTM(c, s->move);
			ok = draw(s->from, c, CGRectApplyAffineTransform(visible, CGAffineTransformInvert(s->move)), depth + 1);
			break;
		case STEP_CROP:
			CGContextClipToRect(c, s->crop);
			ok = draw(s->from, c, CGRectIntersection(visible, s->crop), depth + 1);
			break;
		case STEP_BLUR:
			ok = draw_blurred(s, c, visible, depth + 1);
			break;
		default:
			ok = draw(s->from, c, visible, depth + 1);
		}
		CGContextRestoreGState(c);
		return ok;
	}
	CGImageRef g = im.CGImage;
	if (g) {
		CGContextDrawImage(c, im.extent, g);
		return true;
	}
	return im.pixelBuffer && draw_pixels(im.pixelBuffer, c, im.extent);
}

/* ---- the CIContext that apps get */

@interface JoyContext : CIContext
@end
@implementation JoyContext
- (CGImageRef)joyImage:(CIImage *)im rect:(CGRect)r space:(CGColorSpaceRef)cs CF_RETURNS_RETAINED
{
	CGContextRef c = im ? render(im, r, NULL, 0, cs, BGRA, 0) : NULL;
	if (!c) {
		static int told;
		if (told++ < 8) os_log(OS_LOG_DEFAULT, "joycompat: no picture for %{public}@", im.description);
		return NULL;
	}
	CGImageRef g = CGBitmapContextCreateImage(c);
	CGContextRelease(c);
	return g;
}
- (CGImageRef)createCGImage:(CIImage *)im fromRect:(CGRect)r { return [self joyImage:im rect:r space:NULL]; }
- (CGImageRef)createCGImage:(CIImage *)im fromRect:(CGRect)r format:(CIFormat)f colorSpace:(CGColorSpaceRef)cs { return [self joyImage:im rect:r space:cs]; }
- (CGImageRef)createCGImage:(CIImage *)im fromRect:(CGRect)r format:(CIFormat)f colorSpace:(CGColorSpaceRef)cs deferred:(BOOL)d { return [self joyImage:im rect:r space:cs]; }
- (CGImageRef)createCGImage:(CIImage *)im fromRect:(CGRect)r format:(CIFormat)f premultiplied:(BOOL)p colorSpace:(CGColorSpaceRef)cs deferred:(BOOL)d renderCallback:(id)b { return [self joyImage:im rect:r space:cs]; }
- (void)drawImage:(CIImage *)im inRect:(CGRect)to fromRect:(CGRect)from
{
	CGContextRef c = (CGContextRef)objc_getAssociatedObject(self, &target_key);
	CGImageRef g = c ? [self joyImage:im rect:from space:NULL] : NULL;
	if (g) CGContextDrawImage(c, to, g);
	CGImageRelease(g);
}
- (void)drawImage:(CIImage *)im atPoint:(CGPoint)p fromRect:(CGRect)from { [self drawImage:im inRect:(CGRect){p, from.size} fromRect:from]; }
- (void)render:(CIImage *)im toBitmap:(void *)data rowBytes:(ptrdiff_t)row bounds:(CGRect)r format:(CIFormat)f colorSpace:(CGColorSpaceRef)cs
{
	if (data && row > 0 && (f == kCIFormatBGRA8 || f == kCIFormatRGBA8))
		CGContextRelease(render(im, r, data, (size_t)row, cs,
		    f == kCIFormatBGRA8 ? BGRA : (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big, 0));
}
- (void)render:(CIImage *)im toCVPixelBuffer:(CVPixelBufferRef)b bounds:(CGRect)r colorSpace:(CGColorSpaceRef)cs
{
	if (!b || CVPixelBufferGetPixelFormatType(b) != kCVPixelFormatType_32BGRA || CVPixelBufferLockBaseAddress(b, 0)) return;
	r.size.width = MIN(ceil(r.size.width), CVPixelBufferGetWidth(b)); r.size.height = MIN(ceil(r.size.height), CVPixelBufferGetHeight(b));
	CGContextRelease(render(im, r, CVPixelBufferGetBaseAddress(b), CVPixelBufferGetBytesPerRow(b), cs, BGRA, 0));
	CVPixelBufferUnlockBaseAddress(b, 0);
}
- (void)render:(CIImage *)im toCVPixelBuffer:(CVPixelBufferRef)b
{
	if (b) [self render:im toCVPixelBuffer:b bounds:CGRectMake(0, 0, CVPixelBufferGetWidth(b), CVPixelBufferGetHeight(b)) colorSpace:NULL];
}
- (void)render:(CIImage *)im toIOSurface:(IOSurfaceRef)s bounds:(CGRect)r colorSpace:(CGColorSpaceRef)cs
{
	CVPixelBufferRef b = NULL;
	if (s && !CVPixelBufferCreateWithIOSurface(NULL, s, NULL, &b)) [self render:im toCVPixelBuffer:b bounds:r colorSpace:cs];
	CVPixelBufferRelease(b);
}
- (CIRenderTask *)startTaskToRender:(CIImage *)im fromRect:(CGRect)r toDestination:(CIRenderDestination *)d atPoint:(CGPoint)p error:(NSError **)e
{
	if (e) *e = [NSError errorWithDomain:@"CIContext" code:1 userInfo:nil];
	return nil;
}
- (CIRenderTask *)startTaskToRender:(CIImage *)im toDestination:(CIRenderDestination *)d error:(NSError **)e { return [self startTaskToRender:im fromRect:CGRectNull toDestination:d atPoint:CGPointZero error:e]; }
- (BOOL)prepareRender:(CIImage *)im fromRect:(CGRect)r toDestination:(CIRenderDestination *)d atPoint:(CGPoint)p error:(NSError **)e { return NO; }
- (CGColorSpaceRef)workingColorSpace
{
	static CGColorSpaceRef cs;
	static dispatch_once_t once;
	dispatch_once(&once, ^{ cs = CGColorSpaceCreateWithName(kCGColorSpaceExtendedLinearSRGB); });
	return cs;
}
- (CIFormat)workingFormat { return kCIFormatRGBAh; }
- (CGSize)inputImageMaximumSize { return CGSizeMake(16384, 16384); }
- (CGSize)outputImageMaximumSize { return CGSizeMake(16384, 16384); }
- (void)clearCaches {}
- (void)reclaimResources {}
- (NSString *)description { return [NSString stringWithFormat:@"<CIContext: %p (joycompat, CPU)>", self]; }
@end

/* ---- replaced methods */

static IMP
swap(Class c, SEL s, IMP mine)
{
	Method m = c ? class_getInstanceMethod(c, s) : NULL;
	if (!m) return NULL;
	IMP old = method_getImplementation(m);
	/* a method the class only inherits must not be changed in its superclass */
	return class_addMethod(c, s, mine, method_getTypeEncoding(m)) ? old : method_setImplementation(m, mine);
}

static id (*old_init)(id, SEL, id), (*old_init_cg)(id, SEL, CGContextRef, id);
static id (*old_move)(id, SEL, CGAffineTransform), (*old_move_hq)(id, SEL, CGAffineTransform, BOOL), (*old_crop)(id, SEL, CGRect),
    (*old_clamp_to)(id, SEL, CGRect), (*old_clamp)(id, SEL), (*old_blur)(id, SEL, double);
static id (*old_lanczos)(id, SEL), (*old_affine)(id, SEL), (*old_blur_filter)(id, SEL), (*old_crop_filter)(id, SEL);
static id (*old_preview)(id, SEL, id);

static id
plain_init(id self)
{
	struct objc_super up = { self, [NSObject class] };
	object_setClass(self, [JoyContext class]);
	return ((id (*)(struct objc_super *, SEL))objc_msgSendSuper)(&up, @selector(init));
}
static id my_init(id self, SEL s, id options) { return has_metal() ? old_init(self, s, options) : plain_init(self); }
static id
my_init_cg(id self, SEL s, CGContextRef c, id options)
{
	if (has_metal()) return old_init_cg(self, s, c, options);
	self = plain_init(self);
	if (c) objc_setAssociatedObject(self, &target_key, (id)c, OBJC_ASSOCIATION_RETAIN);
	return self;
}
static void *no_context(id self, SEL s, id a, id b) { return NULL; }

static id my_move(id self, SEL s, CGAffineTransform t) { return note(old_move(self, s, t), self, STEP_MOVE, t, CGRectNull, 0); }
static id my_move_hq(id self, SEL s, CGAffineTransform t, BOOL hq) { return note(old_move_hq(self, s, t, hq), self, STEP_MOVE, t, CGRectNull, 0); }
static id my_crop(id self, SEL s, CGRect r) { return note(old_crop(self, s, r), self, STEP_CROP, CGAffineTransformIdentity, r, 0); }
static id my_clamp_to(id self, SEL s, CGRect r) { return note(old_clamp_to(self, s, r), self, STEP_CROP, CGAffineTransformIdentity, r, 0); }
static id my_clamp(id self, SEL s) { return note(old_clamp(self, s), self, STEP_PASS, CGAffineTransformIdentity, CGRectNull, 0); }
static id my_blur(id self, SEL s, double sigma) { return note(old_blur(self, s, sigma), self, STEP_BLUR, CGAffineTransformIdentity, CGRectNull, sigma); }

static double
number(id filter, NSString *key, double other)
{
	id v = [filter valueForKey:key];
	return [v respondsToSelector:@selector(doubleValue)] ? [v doubleValue] : other;
}
static id
my_lanczos(id self, SEL s)
{
	const double k = number(self, kCIInputScaleKey, 1), a = number(self, kCIInputAspectRatioKey, 1);
	return note(old_lanczos(self, s), [self valueForKey:kCIInputImageKey], STEP_MOVE, CGAffineTransformMakeScale(k * a, k), CGRectNull, 0);
}
static id
my_affine(id self, SEL s)
{
	CGAffineTransform t = CGAffineTransformIdentity;
	id v = [self valueForKey:kCIInputTransformKey];
	if (![v isKindOfClass:[NSValue class]] || strcmp([v objCType], @encode(CGAffineTransform))) return old_affine(self, s);
	[v getValue:&t size:sizeof(t)];
	return note(old_affine(self, s), [self valueForKey:kCIInputImageKey], STEP_MOVE, t, CGRectNull, 0);
}
static id
my_blur_filter(id self, SEL s)
{
	return note(old_blur_filter(self, s), [self valueForKey:kCIInputImageKey], STEP_BLUR, CGAffineTransformIdentity, CGRectNull,
	    number(self, kCIInputRadiusKey, 10));
}
static id
my_crop_filter(id self, SEL s)
{
	id v = [self valueForKey:@"inputRectangle"];
	if (![v isKindOfClass:[CIVector class]]) return old_crop_filter(self, s);
	return note(old_crop_filter(self, s), [self valueForKey:kCIInputImageKey], STEP_CROP, CGAffineTransformIdentity, [v CGRectValue], 0);
}

/* -[PBFHomeScreenPreviewImageBuilder _imageForView:] puts a nil command queue into a dictionary */
static id
my_preview(id self, SEL s, id view)
{
	if (has_metal()) return old_preview(self, s, view);
	CALayer *layer = ((CALayer *(*)(id, SEL))objc_msgSend)(view, @selector(layer));
	const CGFloat k = layer.contentsScale;
	const CGSize z = layer.bounds.size;
	CGContextRef c = bitmap(NULL, (size_t)(z.width * k), (size_t)(z.height * k), 0, NULL, BGRA);
	if (!c) return nil;
	CGContextTranslateCTM(c, 0, z.height * k);
	CGContextScaleCTM(c, k, -k);
	[layer layoutIfNeeded];
	[layer renderInContext:c];
	CGImageRef g = CGBitmapContextCreateImage(c);
	CGContextRelease(c);
	id image = ((id (*)(id, SEL, CGImageRef))objc_msgSend)(objc_getClass("UIImage"), sel_registerName("imageWithCGImage:"), g);
	CGImageRelease(g);
	return image;
}

__attribute__((constructor)) static void
start(void)
{
	Class context = objc_getClass("CIContext"), image = objc_getClass("CIImage");
	if (context && image) {
		old_init = (void *)swap(context, @selector(initWithOptions:), (IMP)my_init);
		old_init_cg = (void *)swap(context, sel_registerName("initWithCGContext:options:"), (IMP)my_init_cg);
		swap(object_getClass(context), sel_registerName("internalContextWithEAGLContext:options:"), (IMP)no_context);
		old_move = (void *)swap(image, @selector(imageByApplyingTransform:), (IMP)my_move);
		old_move_hq = (void *)swap(image, @selector(imageByApplyingTransform:highQualityDownsample:), (IMP)my_move_hq);
		old_crop = (void *)swap(image, @selector(imageByCroppingToRect:), (IMP)my_crop);
		old_clamp = (void *)swap(image, @selector(imageByClampingToExtent), (IMP)my_clamp);
		old_clamp_to = (void *)swap(image, @selector(imageByClampingToRect:), (IMP)my_clamp_to);
		old_blur = (void *)swap(image, @selector(imageByApplyingGaussianBlurWithSigma:), (IMP)my_blur);
		old_lanczos = (void *)swap(objc_getClass("CILanczosScaleTransform"), @selector(outputImage), (IMP)my_lanczos);
		old_affine = (void *)swap(objc_getClass("CIAffineTransform"), @selector(outputImage), (IMP)my_affine);
		old_blur_filter = (void *)swap(objc_getClass("CIGaussianBlur"), @selector(outputImage), (IMP)my_blur_filter);
		old_crop_filter = (void *)swap(objc_getClass("CICrop"), @selector(outputImage), (IMP)my_crop_filter);
	}
	old_preview = (void *)swap(objc_getClass("PBFHomeScreenPreviewImageBuilder"), sel_registerName("_imageForView:"), (IMP)my_preview);
}
