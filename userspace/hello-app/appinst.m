/*
 * appinst: put an unpacked app on this phone's home screen, or take it off again.
 *   appinst install [-u] Payload/NAME.app    -u: as a "User" app; without it as a "System" app, whose signer iOS does not ask for
 *   appinst remove BUNDLE_ID
 *   appinst list
 * iOS's own installer asks Apple's servers who signed an app. This one asks the container manager for a place, copies the app there and
 * tells LaunchServices about it. It marks what it installs and removes nothing without that mark.
 */
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>

@interface MCMContainer : NSObject
+ (instancetype)containerWithIdentifier:(NSString *)i createIfNecessary:(BOOL)c existed:(BOOL *)x error:(NSError **)e;
- (NSURL *)url;
@end
@interface LSApplicationProxy : NSObject
+ (instancetype)applicationProxyForIdentifier:(NSString *)i;
- (NSURL *)bundleURL;
- (NSURL *)dataContainerURL;
@end
@interface LSApplicationWorkspace : NSObject
+ (instancetype)defaultWorkspace;
- (BOOL)registerApplicationDictionary:(NSDictionary *)d;
- (BOOL)unregisterApplication:(NSURL *)url;
@end

static NSString *const mark = @"_joyeuse_appinst";
#define FM NSFileManager.defaultManager
#define fail(...) do { printf(__VA_ARGS__); printf("\n"); return 1; } while (0)

static MCMContainer *container(NSString *cls, NSString *ident, BOOL create, NSError **e)
{
	return [NSClassFromString(cls) containerWithIdentifier:ident createIfNecessary:create existed:nil error:e];
}

/* what installd does: everything belongs to _installd, folders and programs can be entered and started */
static void owner(NSString *dir)
{
	NSMutableArray *all = [NSMutableArray arrayWithObject:dir];
	for (NSString *f in [FM enumeratorAtPath:dir])
		[all addObject:[dir stringByAppendingPathComponent:f]];
	for (NSString *f in all) {
		struct stat st; uint32_t magic = 0;
		if (lstat(f.fileSystemRepresentation, &st))
			continue;
		lchown(f.fileSystemRepresentation, 33, 33);
		if (S_ISREG(st.st_mode)) {
			FILE *h = fopen(f.fileSystemRepresentation, "rb");
			if (h) {
				if (fread(&magic, 4, 1, h) != 1)
					magic = 0;
				fclose(h);
			}
		}
		if (S_ISDIR(st.st_mode) || magic == 0xfeedfacf || magic == 0xbebafeca)
			chmod(f.fileSystemRepresentation, 0755);
	}
}

static NSMutableDictionary *entry(NSString *path, NSDictionary *info, NSString *type, NSString *data)
{
	NSString *ident = info[@"CFBundleIdentifier"];
	NSMutableDictionary *d = [@{
		@"ApplicationType": type, @"CFBundleIdentifier": ident, @"CodeInfoIdentifier": ident, @"CompatibilityState": @0,
		@"IsContainerized": @YES, @"Path": path, @"IsAdHocSigned": @YES, @"SignatureVersion": @132352,
		@"Entitlements": @{@"application-identifier": ident},
	} mutableCopy];
	if (data) {
		d[@"Container"] = data;
		d[@"EnvironmentVariables"] = @{@"HOME": data, @"CFFIXED_USER_HOME": data, @"TMPDIR": [data stringByAppendingPathComponent:@"tmp"]};
	}
	return d;
}

static int install(NSString *app, BOOL user)
{
	NSError *e = nil;
	NSDictionary *info = [NSDictionary dictionaryWithContentsOfFile:[app stringByAppendingPathComponent:@"Info.plist"]];
	NSString *ident = info[@"CFBundleIdentifier"];
	if (!ident || !info[@"CFBundleExecutable"])
		fail("%s is not an app", app.UTF8String);
	MCMContainer *c = container(@"MCMAppContainer", ident, NO, nil);
	if ((c && ![FM fileExistsAtPath:[c.url.path stringByAppendingPathComponent:mark]]) ||
	    (!c && [[NSClassFromString(@"LSApplicationProxy") applicationProxyForIdentifier:ident] bundleURL]))
		fail("%s is already there and not from this tool: left alone", ident.UTF8String);
	if (!c)
		c = container(@"MCMAppContainer", ident, YES, &e);
	if (!c)
		fail("no place for the app: %s", e.description.UTF8String);
	NSString *to = [c.url.path stringByAppendingPathComponent:app.lastPathComponent];
	[[NSData data] writeToFile:[c.url.path stringByAppendingPathComponent:mark] atomically:NO];
	[FM removeItemAtPath:to error:nil];
	if (![FM copyItemAtPath:app toPath:to error:&e])
		fail("not copied: %s", e.description.UTF8String);
	owner(to);
	MCMContainer *data = container(@"MCMAppDataContainer", ident, YES, &e);
	NSMutableDictionary *d = entry(to, info, user ? @"User" : @"System", data.url.path);
	d[@"IsDeletable"] = @YES;
	d[@"LSInstallType"] = @1;
	d[@"HasMIDBasedSINF"] = d[@"MissingSINF"] = d[@"FamilyID"] = d[@"IsOnDemandInstallCapable"] = @0;
	NSMutableDictionary *plugins = [NSMutableDictionary new];
	NSString *dir = [to stringByAppendingPathComponent:@"PlugIns"];
	for (NSString *p in [FM contentsOfDirectoryAtPath:dir error:nil]) {
		NSString *path = [dir stringByAppendingPathComponent:p];
		NSDictionary *i = [NSDictionary dictionaryWithContentsOfFile:[path stringByAppendingPathComponent:@"Info.plist"]];
		if (!i[@"CFBundleIdentifier"])
			continue;
		NSMutableDictionary *x = entry(path, i, @"PluginKitPlugin", container(@"MCMPluginKitPluginDataContainer", i[@"CFBundleIdentifier"], YES, nil).url.path);
		x[@"PluginOwnerBundleID"] = ident;
		plugins[i[@"CFBundleIdentifier"]] = x;
	}
	d[@"_LSBundlePlugins"] = plugins;
	BOOL ok = [[NSClassFromString(@"LSApplicationWorkspace") defaultWorkspace] registerApplicationDictionary:d];
	printf("%s %s: %s in %s, data in %s, %lu extensions\n", ident.UTF8String, [info[@"CFBundleShortVersionString"] description].UTF8String,
	       ok ? "installed" : "NOT registered", to.UTF8String, data.url.path.UTF8String ?: "-", (unsigned long)plugins.count);
	return !ok;
}

static int removeApp(NSString *ident)
{
	MCMContainer *c = container(@"MCMAppContainer", ident, NO, nil);
	if (!c || ![FM fileExistsAtPath:[c.url.path stringByAppendingPathComponent:mark]])
		fail("%s: not an app of this tool, left alone", ident.UTF8String);
	NSString *app = nil;
	for (NSString *f in [FM contentsOfDirectoryAtPath:c.url.path error:nil])
		if ([f.pathExtension isEqual:@"app"])
			app = [c.url.path stringByAppendingPathComponent:f];
	BOOL un = app && [[NSClassFromString(@"LSApplicationWorkspace") defaultWorkspace] unregisterApplication:[NSURL fileURLWithPath:app]];
	MCMContainer *data = container(@"MCMAppDataContainer", ident, NO, nil);
	for (NSString *p in app ? [FM contentsOfDirectoryAtPath:[app stringByAppendingPathComponent:@"PlugIns"] error:nil] : @[]) {
		NSString *i = [NSDictionary dictionaryWithContentsOfFile:[NSString stringWithFormat:@"%@/PlugIns/%@/Info.plist", app, p]][@"CFBundleIdentifier"];
		MCMContainer *x = i ? container(@"MCMPluginKitPluginDataContainer", i, NO, nil) : nil;
		if (x)
			[FM removeItemAtURL:x.url error:nil];
	}
	if (data)
		[FM removeItemAtURL:data.url error:nil];
	BOOL gone = [FM removeItemAtURL:c.url error:nil];
	printf("%s: unregistered %d, removed %d\n", ident.UTF8String, un, gone);
	return !gone;
}

int main(int argc, char **argv)
{
	@autoreleasepool {
		dlopen("/System/Library/PrivateFrameworks/MobileContainerManager.framework/MobileContainerManager", RTLD_NOW);
		NSString *cmd = argc > 1 ? @(argv[1]) : @"";
		if ([cmd isEqual:@"install"] && argc > 2)
			return install(@(argv[argc - 1]).stringByStandardizingPath, !strcmp(argv[2], "-u"));
		if ([cmd isEqual:@"remove"] && argc == 3)
			return removeApp(@(argv[2]));
		if ([cmd isEqual:@"list"]) {
			NSString *all = @"/private/var/containers/Bundle/Application";
			for (NSString *u in [FM contentsOfDirectoryAtPath:all error:nil]) {
				NSString *d = [all stringByAppendingPathComponent:u];
				if (![FM fileExistsAtPath:[d stringByAppendingPathComponent:mark]])
					continue;
				for (NSString *f in [FM contentsOfDirectoryAtPath:d error:nil])
					if ([f.pathExtension isEqual:@"app"])
						printf("%s/%s\n", d.UTF8String, f.UTF8String);
			}
			return 0;
		}
		fprintf(stderr, "usage: appinst install [-u] DIR.app | remove BUNDLE_ID | list\n");
		return 2;
	}
}
