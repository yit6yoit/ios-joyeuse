/* SPDX-License-Identifier: MIT */
/* oslog [-d] [TEXT]: iOS's log, live, one line per message; -d with info and debug messages, TEXT = only lines containing it */
#import <Foundation/Foundation.h>
#import <objc/message.h>
#import <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

@protocol JoyLogEvent;
@interface NSObject (LoggingSupport)
+ (id)liveLocalStore;
- (void)prepareWithCompletionHandler:(void (^)(id source, NSError *error))done;
- (id)initWithLiveSource:(id)source;
- (void)setFlags:(NSUInteger)flags;
- (void)setEventHandler:(void (^)(id<JoyLogEvent> event))handler;
- (void)setInvalidationHandler:(void (^)(id stream, int code))handler;
- (void)activate;
@end

@protocol JoyLogEvent
- (NSString *)composedMessage;
- (NSString *)process;
- (NSString *)sender;
- (int)processIdentifier;
- (int)logType;
- (NSDate *)date;
@end

int
main(int argc, char **argv)
{
	static const char *types[256] = { [0] = "Df", [1] = "In", [2] = "De", [16] = "Er", [17] = "Ft" };
	const bool debug = argc > 1 && strcmp(argv[1], "-d") == 0;
	const char *only = argc > 1 + debug ? argv[1 + debug] : NULL;
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (!dlopen("/System/Library/PrivateFrameworks/LoggingSupport.framework/LoggingSupport", RTLD_NOW)) return printf("oslog: %s\n", dlerror()), 1;
	[[NSClassFromString(@"OSLogEventLiveStore") liveLocalStore] prepareWithCompletionHandler:^(id source, NSError *error) {
		if (!source) { printf("oslog: no live source: %s\n", error.description.UTF8String); exit(1); }
		id stream = [[NSClassFromString(@"OSLogEventLiveStream") alloc] initWithLiveSource:source];
		if (debug) [stream setFlags:3];         /* 1 info, 2 debug (0x100 and 0x200 would leave out whole kinds) */
		[stream setInvalidationHandler:^(id s, int code) { printf("oslog: stream ended (%d)\n", code); exit(1); }];
		[stream setEventHandler:^(id<JoyLogEvent> e) {
			@autoreleasepool {
				const char *text = [e composedMessage].UTF8String;
				if (!text) return;
				const char *from = [e process].lastPathComponent.UTF8String, *lib = [e sender].lastPathComponent.UTF8String;
				if (only && !strstr(text, only) && !(from && strstr(from, only)) && !(lib && strstr(lib, only))) return;
				const double t = [e date].timeIntervalSince1970;
				const time_t s = (time_t)t; struct tm tm; localtime_r(&s, &tm);
				const char *type = types[[e logType] & 255];
				printf("%02d:%02d:%02d.%03d %s %s[%d] (%s) %s\n", tm.tm_hour, tm.tm_min, tm.tm_sec, (int)((t - s) * 1000),
				    type ?: "??", from ?: "?", [e processIdentifier], lib ?: "?", text);
			}
		}];
		[stream activate];
	}];
	[[NSRunLoop currentRunLoop] addTimer:[NSTimer timerWithTimeInterval:1e6 repeats:YES block:^(NSTimer *t) {}] forMode:NSDefaultRunLoopMode];
	[[NSRunLoop currentRunLoop] run];
	return 0;
}
