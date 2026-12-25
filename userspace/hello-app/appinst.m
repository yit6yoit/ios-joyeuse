/*
 * appinst: put an unpacked app on this phone's home screen, or take it off again.
 *   appinst install [-u] Payload/NAME.app    -u: as a "User" app; without it as a "System" app, whose signer iOS does not ask for
 *   appinst remove BUNDLE_ID
 *   appinst list
 *   appinst groups [SECONDS...]              enter the shared folders of these apps and of TrollStore's in iOS's register, now and again later
 * iOS's own installer asks Apple's servers who signed an app. This one asks the container manager for a place, copies the app there and
 * tells LaunchServices about it. It marks what it installs and removes nothing without that mark.
 *
 * Shared folders ("app groups"): at every start containermanagerd deletes those that no app in its register claims. Apple's installer
 * enters each app there (-[MIExecutableBundle updateMCMWithCodeSigningInfoAsAdvanceCopy:withError:]); TrollStore does not, and its apps
 * lost what they kept in shared folders with every restart. "groups" makes the same entry.
 */
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>
#include <mach-o/loader.h>
#include <mach-o/fat.h>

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

/* what an app may do, from the signature in its program */
static NSDictionary *entitlements(NSString *app)
{
	NSString *exe = [NSDictionary dictionaryWithContentsOfFile:[app stringByAppendingPathComponent:@"Info.plist"]][@"CFBundleExecutable"];
	NSData *d = exe ? [NSData dataWithContentsOfFile:[app stringByAppendingPathComponent:exe] options:NSDataReadingMappedIfSafe error:nil] : nil;
	const uint8_t *b = d.bytes;
	size_t n = d.length, at = 0;
	if (n < 4096)
		return nil;
	const struct fat_header *fat = (const void *)b;
	if (fat->magic == FAT_CIGAM) {
		const struct fat_arch *a = (const void *)(fat + 1);
		for (uint32_t i = 0; i < OSSwapBigToHostInt32(fat->nfat_arch) && i < 16; i++)
			if (OSSwapBigToHostInt32(a[i].cputype) == CPU_TYPE_ARM64)
				at = OSSwapBigToHostInt32(a[i].offset);
	}
	if (at + sizeof(struct mach_header_64) > n)
		return nil;
	const struct mach_header_64 *h = (const void *)(b + at);
	size_t p = at + sizeof(*h);
	for (uint32_t i = 0; h->magic == MH_MAGIC_64 && i < h->ncmds && p + sizeof(struct linkedit_data_command) <= n; i++) {
		const struct linkedit_data_command *c = (const void *)(b + p);
		if (c->cmd == LC_CODE_SIGNATURE) {
			size_t sig = at + c->dataoff, end = sig + c->datasize;
#define BE(o) OSReadBigInt32(b, o)
			if (end > n || c->datasize < 12 || BE(sig) != 0xfade0cc0)
				return nil;
			for (uint32_t k = 0, all = BE(sig + 8); k < all && sig + 20 + 8 * k <= end; k++) {
				size_t blob = sig + BE(sig + 16 + 8 * k);
				if (blob + 8 > end || BE(blob) != 0xfade7171)
					continue;
				size_t len = BE(blob + 4);
				if (len < 8 || blob + len > end)
					return nil;
				NSDictionary *e = [NSPropertyListSerialization propertyListWithData:[d subdataWithRange:NSMakeRange(blob + 8, len - 8)] options:0 format:nil error:nil];
				return [e isKindOfClass:NSDictionary.class] ? e : nil;
			}
			return nil;
		}
		if (c->cmdsize < 8)
			break;
		p += c->cmdsize;
	}
	return nil;
}

static NSArray *groupsOf(NSDictionary *ents)
{
	NSArray *g = ents[@"com.apple.security.application-groups"];
	return [g isKindOfClass:NSArray.class] ? g : @[];
}

static NSString *const all = @"/private/var/containers/Bundle/Application";
static NSString *const kept = @"/private/var/local/appinst-groups.plist";

static BOOL registerGroups(NSString *ident, NSString *parent, NSDictionary *ents)
{
	static uint64_t (*set)(const char *, id, id);
	static id (*toXPC)(CFTypeRef) CF_RETURNS_RETAINED;
	if (!set) {
		set = dlsym(RTLD_DEFAULT, "container_set_code_signing_info_for_identifier");
		toXPC = dlsym(RTLD_DEFAULT, "_CFXPCCreateXPCObjectFromCFObject");
	}
	if (!set || !toXPC)
		return NO;
	NSDictionary *info = @{@"CodeInfoIdentifier": ident, @"CodeSignerType": @1, @"ProfileType": @1, @"SigningInfoSource": @2, @"SignatureVersion": @132352,
	                       @"com.apple.MobileContainerManager.Entitlements": ents};
	NSMutableDictionary *how = [@{@"com.apple.MobileContainerManager.DataContainerClass": parent ? @4 : @2} mutableCopy];
	if (parent)
		how[@"com.apple.MobileContainerManager.ParentBundleID"] = parent;
	uint64_t e = set(ident.UTF8String, toXPC((__bridge CFTypeRef)info), toXPC((__bridge CFTypeRef)how));
	if (e != 1)
		printf("%s: not entered, error %llu\n", ident.UTF8String, e);
	return e == 1;
}

/* one pass over the apps from outside; says only what changed */
static int groupsPass(void)
{
	NSDictionary *before = [NSDictionary dictionaryWithContentsOfFile:kept] ?: @{};
	NSMutableDictionary *now = [NSMutableDictionary new];
	int bad = 0;
	for (NSString *u in [FM contentsOfDirectoryAtPath:all error:nil]) {
		NSString *d = [all stringByAppendingPathComponent:u];
		if (![FM fileExistsAtPath:[d stringByAppendingPathComponent:mark]] && ![FM fileExistsAtPath:[d stringByAppendingPathComponent:@"_TrollStore"]])
			continue;
		for (NSString *f in [FM contentsOfDirectoryAtPath:d error:nil]) {
			if (![f.pathExtension isEqual:@"app"])
				continue;
			NSString *app = [d stringByAppendingPathComponent:f], *plugs = [app stringByAppendingPathComponent:@"PlugIns"];
			NSMutableArray *parts = [NSMutableArray arrayWithObject:app];
			for (NSString *x in [FM contentsOfDirectoryAtPath:plugs error:nil])
				[parts addObject:[plugs stringByAppendingPathComponent:x]];
			NSMutableArray *ids = [NSMutableArray new], *ents = [NSMutableArray new];
			BOOL any = NO;
			for (NSString *x in parts) {
				NSString *i = [NSDictionary dictionaryWithContentsOfFile:[x stringByAppendingPathComponent:@"Info.plist"]][@"CFBundleIdentifier"];
				NSDictionary *e = i ? entitlements(x) : nil;
				if (!e && x == app)
					break;                  /* still being copied, or not signed */
				if (!e)
					continue;
				[ids addObject:i];
				[ents addObject:e];
				any |= groupsOf(e).count > 0;
			}
			for (NSUInteger i = 0; any && i < ids.count; i++) {
				NSString *was = [before[ids[i]] componentsJoinedByString:@" "], *is = [groupsOf(ents[i]) componentsJoinedByString:@" "];
				if (!registerGroups(ids[i], i ? ids[0] : nil, ents[i])) {
					bad = 1;
					continue;
				}
				now[ids[i]] = groupsOf(ents[i]);
				if (![was isEqual:is])
					printf("%s: shared folders %s\n", [ids[i] UTF8String], is.length ? is.UTF8String : "none");
			}
		}
	}
	/*
	 * An entry that loses its groups makes iOS delete the folders at once. While an app is being updated its program is away for a moment;
	 * only when its own data is gone as well was it removed.
	 */
	for (NSString *i in before) {
		if (now[i])
			continue;
		if (container(@"MCMAppDataContainer", i, NO, nil) || container(@"MCMPluginKitPluginDataContainer", i, NO, nil))
			now[i] = before[i];
		else if (registerGroups(i, nil, @{}))
			printf("%s: gone, its entry is empty now\n", i.UTF8String);
	}
	if (![now isEqual:before])
		[now writeToFile:kept atomically:YES];
	fflush(stdout);
	return bad;
}

static NSMutableDictionary *entry(NSString *path, NSDictionary *info, NSString *type, NSString *data)
{
	NSString *ident = info[@"CFBundleIdentifier"];
	NSMutableDictionary *d = [@{
		@"ApplicationType": type, @"CFBundleIdentifier": ident, @"CodeInfoIdentifier": ident, @"CompatibilityState": @0,
		@"IsContainerized": @YES, @"Path": path, @"IsAdHocSigned": @YES, @"SignatureVersion": @132352,
	} mutableCopy];
	NSMutableDictionary *ents = [NSMutableDictionary dictionaryWithObject:ident forKey:@"application-identifier"];
	[ents addEntriesFromDictionary:entitlements(path) ?: @{}];
	d[@"Entitlements"] = ents;
	NSMutableDictionary *shared = [NSMutableDictionary new];
	for (NSString *g in groupsOf(ents))
		shared[g] = container(@"MCMSharedDataContainer", g, YES, nil).url.path;
	if (shared.count) {
		d[@"GroupContainers"] = shared;
		d[@"HasAppGroupContainers"] = @YES;
	}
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
	groupsPass();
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
	groupsPass();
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
		if ([cmd isEqual:@"groups"]) {
			int bad = groupsPass();
			for (int i = 2; i < argc; i++) {
				sleep(atoi(argv[i]));
				bad = groupsPass();
			}
			return bad;
		}
		fprintf(stderr, "usage: appinst install [-u] DIR.app | remove BUNDLE_ID | list | groups [SECONDS...]\n");
		return 2;
	}
}
