/* SPDX-License-Identifier: MIT */
/* imgtest FILE [OUT.png]: does ImageIO decode a picture here, and what does it offer CoreAnimation as texture data? */
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int
main(int argc, char **argv)
{
	if (argc < 2) return 2;
	CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)argv[1], (CFIndex)strlen(argv[1]), false);
	CGImageSourceRef src = CGImageSourceCreateWithURL(url, NULL);
	if (!src) return puts("no image source"), 1;
	CFShow(CGImageSourceGetType(src) ?: CFSTR("no type"));
	CGImageRef im = CGImageSourceCreateImageAtIndex(src, 0, NULL);
	if (!im) return puts("no image"), 1;
	CFShow(im);
	CGImageRef (*unused)(void) = NULL; (void)unused;
	void *(*provider)(CGImageRef) = dlsym(RTLD_DEFAULT, "CGImageGetImageProvider");
	CFTypeRef (*texture)(void *, CFDictionaryRef) = dlsym(RTLD_DEFAULT, "CGImageProviderCopyImageTextureData");
	void *p = provider ? provider(im) : NULL;
	printf("provider %p, texture function %p\n", p, (void *)texture);
	if (p) CFShow(p);
	if (p && texture) {
		CFTypeRef t = texture(p, NULL);
		printf("texture data %p\n", (void *)t);
		if (t) CFShow(t);
	}
	const size_t w = CGImageGetWidth(im), h = CGImageGetHeight(im);
	uint32_t *px = calloc(w * h, 4);
	CGColorSpaceRef rgb = CGColorSpaceCreateDeviceRGB();
	CGContextRef c = CGBitmapContextCreate(px, w, h, 8, w * 4, rgb, kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
	CGContextDrawImage(c, CGRectMake(0, 0, w, h), im);
	size_t set = 0;
	for (size_t i = 0; i < w * h; i++) set += px[i] != 0;
	printf("%zux%zu, %zu of %zu pixels drawn, middle %08x\n", w, h, set, w * h, px[h / 2 * w + w / 2]);
	if (argc > 2) {
		CGImageRef out = CGBitmapContextCreateImage(c);
		CFURLRef to = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)argv[2], (CFIndex)strlen(argv[2]), false);
		CGImageDestinationRef d = CGImageDestinationCreateWithURL(to, CFSTR("public.png"), 1, NULL);
		CGImageDestinationAddImage(d, out, NULL);
		printf("written: %d\n", CGImageDestinationFinalize(d));
	}
	return 0;
}
