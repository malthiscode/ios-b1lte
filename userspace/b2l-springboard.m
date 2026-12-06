// SPDX-License-Identifier: BSD-2-Clause
// b2l-springboard-v9.dylib (v9, B1L-0379: launch says "requested", register/unregister gone (lsd refuses them from SpringBoard); v8, B1L-0378: the USB agent below; v7, B1L-0339: the forced picture again; each change takes a new name, the kernel never replaces a library already there), inserted into SpringBoard by the kernel
// (b2l_exec_graphics_diag.h; AMFI dyld policy call 90 for that pid only).
// PosterBoard has no working poster renderer on the CPU path, so the wallpaper
// windows stay black. Like libherosb in wardevsa/ios-a5xelte (herolte), this
// puts a plain placeholder behind them: a solid blue view at the bottom of
// every window whose class names a wallpaper. Window class names are logged
// once to /private/var/mobile/Library/Logs/b2l-springboard.log for the next
// iteration. Kill switch: boot-arg b2l_sb_inject=0 (the kernel then does not
// insert this library).
#import <UIKit/UIKit.h>
#import <objc/runtime.h>
#import <objc/message.h>
#include <mach-o/dyld.h>
#include <stdio.h>
#include <math.h>
#include <dlfcn.h>
#include <mach-o/getsect.h>
#include <sys/sysctl.h>

#define B2L_FORCE_WALLPAPER 1   /* B1L-0337: 1 puts the built-in picture back over the wallpaper windows */
static const NSInteger kB2LTag = 0x42324c42;
static unsigned rounds;
static FILE *b2l_logfile;

static void b2l_log(NSString *s)
{
    if (!b2l_logfile) b2l_logfile = fopen("/private/var/mobile/Library/Logs/b2l-springboard.log", "a");
    if (b2l_logfile) { fprintf(b2l_logfile, "%s\n", s.UTF8String); fflush(b2l_logfile); }
}

static BOOL wants_placeholder(UIWindow *w)
{
    NSString *n = NSStringFromClass([w class]);
    NSString *r = w.rootViewController ? NSStringFromClass([w.rootViewController class]) : @"";
    return [n rangeOfString:@"Wallpaper" options:NSCaseInsensitiveSearch].location != NSNotFound ||
           [r rangeOfString:@"Wallpaper" options:NSCaseInsensitiveSearch].location != NSNotFound;
}

// v2 (B1L-0027): in a wallpaper window the view goes ON TOP of the poster's
// remote view (opaque black, which hid v1's view at index 0) and is brought
// back to the front every round; in SBHomeScreenWindow it goes behind
// everything, as libherosb does.
// v3 (B1L-0116): a real picture instead of the solid blue, so that blur, glass and transparency have something to
// show. Drawn once with CoreGraphics at the screen's size (no file to install): a diagonal gradient, soft colour
// blobs, waves and a grid of dots. Standard range (8 bits a channel): a wide-colour renderer would make an RGBA16Float
// image, a format the Mali driver of this port refuses at full screen.
// v4 (B1L-0125): the owner's photo, built into this library (section __DATA,__b2l_wall: a JPEG, sRGB, 8 bits a
// channel, already cropped to the panel's 1440x3040 by scripts/build-springboard-dylib.py). The generated picture
// below stays as the fallback when the section is missing or does not decode.
static UIImage *b2l_owner_wallpaper(void)
{
    Dl_info info;
    unsigned long size = 0;
    if (!dladdr((const void *)&b2l_owner_wallpaper, &info) || !info.dli_fbase) return nil;
    uint8_t *data = getsectiondata((const struct mach_header_64 *)info.dli_fbase, "__DATA", "__b2l_wall", &size);
    if (!data || size < 1024) return nil;
    UIImage *jpeg = [UIImage imageWithData:[NSData dataWithBytesNoCopy:data length:size freeWhenDone:NO]];
    UIImage *img = nil;
    if (jpeg) {
        /* B1L-0128: drawn once into an RGBA bitmap of the screen's size, standard range. Left as the JPEG, iOS hands
         * the render server a YCbCr (multi-plane) IOSurface decoded from it, which this port's Mali driver cannot
         * import: the wallpaper stayed black at B1L-0125. Aspect fill: the surplus is cut at the top and bottom. */
        CGSize screen = UIScreen.mainScreen.bounds.size;
        UIGraphicsImageRendererFormat *f = [UIGraphicsImageRendererFormat preferredFormat];
        f.opaque = YES;
        f.preferredRange = UIGraphicsImageRendererFormatRangeStandard;
        UIGraphicsImageRenderer *r = [[UIGraphicsImageRenderer alloc] initWithSize:screen format:f];
        img = [r imageWithActions:^(UIGraphicsImageRendererContext *ctx) {
            (void)ctx;
            CGSize js = jpeg.size;
            CGFloat k = MAX(screen.width / js.width, screen.height / js.height);
            CGSize d = CGSizeMake(js.width * k, js.height * k);
            [jpeg drawInRect:CGRectMake((screen.width - d.width) / 2, (screen.height - d.height) / 2, d.width, d.height)];
        }];
    }
    b2l_log([NSString stringWithFormat:@"owner wallpaper: %lu bytes, %@", size,
        img ? [NSString stringWithFormat:@"%.0fx%.0f", img.size.width * img.scale, img.size.height * img.scale] : @"does not decode"]);
    return img;
}

static UIImage *b2l_wallpaper(CGSize size)
{
    static UIImage *img;
    if (img) return img;
    img = b2l_owner_wallpaper();
    if (img) return img;
    if (size.width < 1 || size.height < 1) size = UIScreen.mainScreen.bounds.size;
    UIGraphicsImageRendererFormat *f = [UIGraphicsImageRendererFormat preferredFormat];
    f.opaque = YES;
    f.preferredRange = UIGraphicsImageRendererFormatRangeStandard;
    UIGraphicsImageRenderer *r = [[UIGraphicsImageRenderer alloc] initWithSize:size format:f];
    img = [r imageWithActions:^(UIGraphicsImageRendererContext *ctx) {
        CGContextRef c = ctx.CGContext;
        CGFloat W = size.width, H = size.height;
        CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
        CGFloat comps[] = { 0.13, 0.05, 0.32, 1,   0.04, 0.30, 0.50, 1,   0.93, 0.42, 0.22, 1 };
        CGFloat locs[] = { 0, 0.55, 1 };
        CGGradientRef g = CGGradientCreateWithColorComponents(cs, comps, locs, 3);
        CGContextDrawLinearGradient(c, g, CGPointMake(0, 0), CGPointMake(W, H), 0);
        CGGradientRelease(g);
        const CGFloat blobs[][6] = {
            { 0.18, 0.12, 0.55, 1.00, 0.22, 0.55 }, { 0.88, 0.30, 0.45, 0.15, 0.90, 0.70 },
            { 0.25, 0.62, 0.55, 0.55, 0.30, 1.00 }, { 0.80, 0.86, 0.50, 1.00, 0.80, 0.20 },
            { 0.55, 0.42, 0.30, 0.20, 0.55, 1.00 },
        };
        for (unsigned i = 0; i < sizeof(blobs) / sizeof(blobs[0]); i++) {
            CGFloat bc[] = { blobs[i][3], blobs[i][4], blobs[i][5], 0.80, blobs[i][3], blobs[i][4], blobs[i][5], 0.0 };
            CGFloat bl[] = { 0, 1 };
            CGGradientRef rg = CGGradientCreateWithColorComponents(cs, bc, bl, 2);
            CGPoint p = CGPointMake(blobs[i][0] * W, blobs[i][1] * H);
            CGContextDrawRadialGradient(c, rg, p, 0, p, blobs[i][2] * W, 0);
            CGGradientRelease(rg);
        }
        CGContextSetLineWidth(c, 1.5);
        for (int k = 0; k < 14; k++) {
            CGFloat y0 = H * (0.05 + k * 0.07), amp = 18 + 6 * (k % 3), alpha = 0.10 + 0.03 * (k % 4);
            CGContextSetRGBStrokeColor(c, 1, 1, 1, alpha);
            CGContextMoveToPoint(c, 0, y0);
            for (CGFloat x = 0; x <= W; x += 4)
                CGContextAddLineToPoint(c, x, y0 + amp * sin(x / W * 6.2832 * 1.5 + k * 0.7));
            CGContextStrokePath(c);
        }
        for (CGFloat y = 24; y < H; y += 48)
            for (CGFloat x = 24 + ((int)(y / 48) % 2) * 24; x < W; x += 48) {
                CGContextSetRGBFillColor(c, 1, 1, 1, 0.10);
                CGContextFillEllipseInRect(c, CGRectMake(x - 2, y - 2, 4, 4));
            }
        CGColorSpaceRelease(cs);
    }];
    return img;
}

static void give_placeholder(UIWindow *w, BOOL on_top)
{
    UIView *v = [w viewWithTag:kB2LTag];
    if (v) {
        if (on_top && w.subviews.lastObject != v) [w bringSubviewToFront:v];
        return;
    }
    UIImageView *iv = [[UIImageView alloc] initWithFrame:w.bounds];
    iv.image = b2l_wallpaper(UIScreen.mainScreen.bounds.size);
    iv.contentMode = UIViewContentModeScaleAspectFill;
    iv.clipsToBounds = YES;
    v = iv;
    v.tag = kB2LTag;
    v.userInteractionEnabled = NO;
    v.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    v.backgroundColor = [UIColor colorWithRed:0.07 green:0.30 blue:0.78 alpha:1.0];   /* under the picture, if it fails */
    if (on_top) [w addSubview:v]; else [w insertSubview:v atIndex:0];
    b2l_log([NSString stringWithFormat:@"placeholder %@ in %@ (%@) %.0fx%.0f level %.1f",
        on_top ? @"on top" : @"behind", NSStringFromClass([w class]), NSStringFromClass([w.rootViewController class]),
        w.bounds.size.width, w.bounds.size.height, (double)w.windowLevel]);
}

static NSArray *all_windows(void)
{
    SEL s = NSSelectorFromString(@"allWindowsIncludingInternalWindows:onlyVisibleWindows:");
    if ([UIWindow respondsToSelector:s]) {
        NSArray *(*f)(id, SEL, BOOL, BOOL) = (void *)objc_msgSend;
        return f([UIWindow class], s, YES, NO);
    }
    return @[];
}

static void look(void)
{
    rounds++;
    NSArray *ws = all_windows();
    if (rounds == 1 || rounds == 10 || rounds == 60) {
        NSMutableString *m = [NSMutableString stringWithFormat:@"round %u: %lu windows:", rounds, (unsigned long)ws.count];
        for (UIWindow *w in ws) [m appendFormat:@" %@/%@", NSStringFromClass([w class]), NSStringFromClass([w.rootViewController class])];
        b2l_log(m);
    }
    for (UIWindow *w in ws) {
        if (!B2L_FORCE_WALLPAPER) break;   /* B1L-0337: Apple's wallpaper system (PosterBoard) draws instead */
        if (wants_placeholder(w)) give_placeholder(w, YES);
        else if ([NSStringFromClass([w class]) isEqualToString:@"SBHomeScreenWindow"]) give_placeholder(w, NO);
    }
    double next = rounds < 120 ? 1.0 : 10.0;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(next * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{ look(); });
}

// Control Center (B1L-0027): every module's metadata requires "arm64e", which
// MobileGestalt does not answer here (CPUArchitecture "arm64"), so
// CCSModuleRepository finds none loadable and the default layout is emptied
// ("Remove invalid module ... for module not loadable"). The emulated CPU does
// run arm64e code, so the requirement is dropped from what the metadata says.
static NSSet *(*caps_was)(id, SEL);
static NSSet *caps_without_arm64e(id self, SEL cmd)
{
    NSSet *s = caps_was(self, cmd);
    if (![s containsObject:@"arm64e"]) return s;
    NSMutableSet *m = [s mutableCopy];
    [m removeObject:@"arm64e"];
    return m;
}
static void hook_module_caps(void)
{
    static BOOL done;
    if (done) return;
    Class c = objc_getClass("CCSModuleMetadata");
    Method meth = c ? class_getInstanceMethod(c, NSSelectorFromString(@"requiredDeviceCapabilities")) : NULL;
    if (!meth) return;
    caps_was = (NSSet *(*)(id, SEL))method_setImplementation(meth, (IMP)caps_without_arm64e);
    done = YES;
    b2l_log(@"CCSModuleMetadata requiredDeviceCapabilities: arm64e dropped");
}
static void image_added(const struct mach_header *mh, intptr_t slide)
{
    (void)mh; (void)slide;
    hook_module_caps();
}

// B1L-0378: the USB agent. The kernel's USB console ("sb VERB ARGS", b1l-tools/b2l-usb.py) puts "SEQ VERB ARGS" in the
// sysctl kern.redwood.usb_sb (bsd/dev/b2l_usb_tools.c); this looks at it three times a second and does each new request
// once. Answers go to standard error as "sb: SEQ ..." lines: the kernel sends what SpringBoard writes there to the USB
// host (sys_generic.c, B1L-0377). A request already there when SpringBoard starts is not done again.
//   launch ID        LSApplicationWorkspace openApplicationWithBundleID:
//   open URL         -[UIApplication openURL:options:completionHandler:]
//   apps             every installed app: "sb: SEQ app ID | NAME | PATH | TYPE", then "sb: SEQ apps end N"
static unsigned long agent_seq;
static BOOL agent_started;

static void sb_say(NSString *s)
{
    fprintf(stderr, "sb: %s\n", s.UTF8String);
    fflush(stderr);
    b2l_log([@"agent: " stringByAppendingString:s]);
}

static id workspace(void)
{
    Class c = NSClassFromString(@"LSApplicationWorkspace");
    return c ? ((id (*)(id, SEL))objc_msgSend)(c, NSSelectorFromString(@"defaultWorkspace")) : nil;
}

static void agent_do(unsigned long seq, NSString *verb, NSString *arg)
{
    id ws = workspace();
    if ([verb isEqualToString:@"launch"]) {
        /* B1L-0379: openApplicationWithBundleID: answers NO from inside SpringBoard even when the app opens (0378) */
        BOOL there = ws && ((BOOL (*)(id, SEL, id))objc_msgSend)(ws, NSSelectorFromString(@"applicationIsInstalled:"), arg);
        if (there) {
            (void)((BOOL (*)(id, SEL, id))objc_msgSend)(ws, NSSelectorFromString(@"openApplicationWithBundleID:"), arg);
        }
        sb_say([NSString stringWithFormat:@"%lu launch %@ %@", seq, arg, there ? @"requested" : @"failed: not installed"]);
    } else if ([verb isEqualToString:@"open"]) {
        NSURL *u = [NSURL URLWithString:arg];
        if (!u) { sb_say([NSString stringWithFormat:@"%lu open %@ failed: not a URL", seq, arg]); return; }
        [[UIApplication sharedApplication] openURL:u options:@{} completionHandler:^(BOOL ok) {
            sb_say([NSString stringWithFormat:@"%lu open %@ %@", seq, arg, ok ? @"ok" : @"failed"]);
        }];
    } else if ([verb isEqualToString:@"apps"]) {
        NSArray *apps = ws ? ((NSArray *(*)(id, SEL))objc_msgSend)(ws, NSSelectorFromString(@"allInstalledApplications")) : nil;
        for (id a in apps) {
            NSString *ident = [a respondsToSelector:NSSelectorFromString(@"applicationIdentifier")] ? [a valueForKey:@"applicationIdentifier"] : @"?";
            NSString *name = [a respondsToSelector:NSSelectorFromString(@"localizedName")] ? [a valueForKey:@"localizedName"] : @"?";
            NSURL *url = [a respondsToSelector:NSSelectorFromString(@"bundleURL")] ? [a valueForKey:@"bundleURL"] : nil;
            NSString *type = [a respondsToSelector:NSSelectorFromString(@"applicationType")] ? [a valueForKey:@"applicationType"] : @"?";
            sb_say([NSString stringWithFormat:@"%lu app %@ | %@ | %@ | %@", seq, ident, name, url.path ?: @"?", type]);
        }
        sb_say([NSString stringWithFormat:@"%lu apps end %lu", seq, (unsigned long)apps.count]);
    } else {
        sb_say([NSString stringWithFormat:@"%lu %@: unknown (launch, open, apps)", seq, verb]);
    }
}

static void agent_poll(void)
{
    char buf[1024];
    size_t n = sizeof(buf) - 1;
    if (sysctlbyname("kern.redwood.usb_sb", buf, &n, NULL, 0) == 0 && n > 0) {
        buf[n < sizeof(buf) ? n : sizeof(buf) - 1] = 0;
        char *end = NULL;
        unsigned long seq = strtoul(buf, &end, 10);
        if (!agent_started) {
            agent_seq = seq;
            agent_started = YES;
            sb_say([NSString stringWithFormat:@"agent ready (last request %lu)", seq]);
        } else if (seq != agent_seq && end && *end == ' ') {
            agent_seq = seq;
            NSString *rest = [NSString stringWithUTF8String:end + 1] ?: @"";
            NSRange sp = [rest rangeOfString:@" "];
            NSString *verb = sp.location == NSNotFound ? rest : [rest substringToIndex:sp.location];
            NSString *arg = sp.location == NSNotFound ? @"" : [rest substringFromIndex:sp.location + 1];
            @try { agent_do(seq, verb, arg); }
            @catch (NSException *e) { sb_say([NSString stringWithFormat:@"%lu %@ failed: %@", seq, verb, e.reason]); }
        }
    } else if (!agent_started) {
        agent_started = YES;   /* no such sysctl (an older kernel): every later request is new */
    }
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.3 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{ agent_poll(); });
}

__attribute__((constructor)) static void b2l_springboard_init(void)
{
    b2l_log(@"b2l-springboard-v9 loaded");
    hook_module_caps();
    _dyld_register_func_for_add_image(image_added);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(2 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{ look(); });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(3 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{ agent_poll(); });
}
