// B2LHello: the smallest UIKit app, to check b2l-usb.py install (sideload) end to end.
#import <UIKit/UIKit.h>

@interface B2LApp : UIResponder <UIApplicationDelegate>
@property (strong, nonatomic) UIWindow *window;
@end

@implementation B2LApp
- (BOOL)application:(UIApplication *)app didFinishLaunchingWithOptions:(NSDictionary *)options
{
	NSLog(@"B2LHello: launched, sideloaded over USB");
	self.window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
	UIViewController *vc = [UIViewController new];
	vc.view.backgroundColor = [UIColor systemTealColor];
	UILabel *label = [UILabel new];
	label.text = @"B2L Hello\nsideload USB OK";
	label.numberOfLines = 0;
	label.textAlignment = NSTextAlignmentCenter;
	label.font = [UIFont boldSystemFontOfSize:40];
	label.frame = vc.view.bounds;
	label.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
	[vc.view addSubview:label];
	self.window.rootViewController = vc;
	[self.window makeKeyAndVisible];
	return YES;
}
@end

int main(int argc, char *argv[])
{
	@autoreleasepool {
		return UIApplicationMain(argc, argv, nil, NSStringFromClass([B2LApp class]));
	}
}
