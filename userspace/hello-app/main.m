/*
 * Hello: the smallest app that shows whether this phone takes apps of its own. It draws text, counts taps, keeps a file
 * in its own Documents folder and says all of it in the log ("HELLO ...").
 */
#import <UIKit/UIKit.h>
#include <unistd.h>

@interface Page : UIViewController
@end

@implementation Page {
	UILabel *_text;
	NSInteger _taps;
}
- (NSString *)file { return [NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES).firstObject stringByAppendingPathComponent:@"starts.txt"]; }
- (void)show:(NSString *)kept
{
	UIDevice *d = UIDevice.currentDevice;
	_text.text = [NSString stringWithFormat:@"%@ %@\n%@\nTaps: %ld", d.systemName, d.systemVersion, kept, (long)_taps];
}
- (void)tap { _taps++; [self show:[self kept]]; NSLog(@"HELLO tap %ld", (long)_taps); }
- (void)copyText
{
	UIPasteboard.generalPasteboard.string = [NSString stringWithFormat:@"Copied in Hello, tap %ld", (long)++_taps];
	[self show:[self kept]];
	NSLog(@"HELLO copy %ld", (long)_taps);
}
- (NSString *)kept
{
	NSString *s = [NSString stringWithContentsOfFile:self.file encoding:NSUTF8StringEncoding error:nil];
	return s ? [NSString stringWithFormat:@"Started %@ times (kept in a file)", s] : @"The file could not be kept";
}
- (void)viewDidLoad
{
	[super viewDidLoad];
	self.view.backgroundColor = UIColor.systemBackgroundColor;
	NSInteger n = [NSString stringWithContentsOfFile:self.file encoding:NSUTF8StringEncoding error:nil].integerValue + 1;
	NSError *e = nil;
	[NSFileManager.defaultManager createDirectoryAtPath:self.file.stringByDeletingLastPathComponent withIntermediateDirectories:YES attributes:nil error:nil];
	BOOL ok = [@(n).stringValue writeToFile:self.file atomically:YES encoding:NSUTF8StringEncoding error:&e];
	NSLog(@"HELLO start %ld uid %d file kept %d %@ in %@", (long)n, getuid(), ok, e ?: @"", self.file);

	UILabel *title = [UILabel new];
	title.text = @"Hello, joyeuse";
	title.font = [UIFont systemFontOfSize:34 weight:UIFontWeightBold];
	_text = [UILabel new];
	_text.numberOfLines = 0;
	_text.textAlignment = NSTextAlignmentCenter;
	_text.font = [UIFont systemFontOfSize:19];
	UIButton *b = [UIButton buttonWithConfiguration:UIButtonConfiguration.filledButtonConfiguration primaryAction:nil];
	[b setTitle:@"Tap me" forState:UIControlStateNormal];
	[b addTarget:self action:@selector(tap) forControlEvents:UIControlEventTouchUpInside];
	UIButton *c = [UIButton buttonWithConfiguration:UIButtonConfiguration.grayButtonConfiguration primaryAction:nil];
	[c setTitle:@"Copy text" forState:UIControlStateNormal];
	[c addTarget:self action:@selector(copyText) forControlEvents:UIControlEventTouchUpInside];
	UIStackView *s = [[UIStackView alloc] initWithArrangedSubviews:@[title, _text, b, c]];
	s.axis = UILayoutConstraintAxisVertical;
	s.alignment = UIStackViewAlignmentCenter;
	s.spacing = 28;
	s.translatesAutoresizingMaskIntoConstraints = NO;
	[self.view addSubview:s];
	[NSLayoutConstraint activateConstraints:@[
		[s.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
		[s.centerYAnchor constraintEqualToAnchor:self.view.centerYAnchor],
		[s.widthAnchor constraintLessThanOrEqualToAnchor:self.view.widthAnchor constant:-40],
	]];
	[self show:[self kept]];
}
@end

@interface App : UIResponder <UIApplicationDelegate>
@property (nonatomic, strong) UIWindow *window;
@end

@implementation App
- (BOOL)application:(UIApplication *)a didFinishLaunchingWithOptions:(NSDictionary *)o
{
	self.window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
	self.window.rootViewController = [Page new];
	[self.window makeKeyAndVisible];
	return YES;
}
@end

int main(int argc, char **argv)
{
	@autoreleasepool { return UIApplicationMain(argc, argv, nil, NSStringFromClass(App.class)); }
}
