/* appinst.m -- installs on the phone the .ipa files that the computer puts there over USB (b2l-usb.py install).
 *
 *   appinst watch            as root, from the boot's job list: every 3 s, each NAME.ipa in INBOX is given to iOS's own
 *                            installer, then deleted; each NAME.url is a file whose text is a URL to open, or
 *                            app:BUNDLE_ID to start an app, or remove:BUNDLE_ID to delete it and its data. A big .ipa comes as NAME.ipa.0, .1, ... and then
 *                            NAME.ipa.join, whose text is "PARTS BYTES".
 *   appinst install FILE     as mobile (501): one .ipa
 *   appinst open TEXT        as mobile: one URL, app:BUNDLE_ID or remove:BUNDLE_ID
 *
 * The install is the call Apple's mobile_installation_proxy makes for Xcode (24B119: IXAppInstallCoordinator
 * installApplication:consumeSource:options:legacyProgressBlock:completion:), with its entitlements, so the app is a normal
 * user app: in /private/var/containers, its data beside, both on the permanent volume. installd takes an ad-hoc signature
 * because it asks the kernel whether signatures are enforced (amfi_interface_query_bootarg_state) and this kernel says no.
 * Nothing here touches FairPlay: an app from the App Store stays encrypted, and does not start without its own licence.
 *
 * INBOX is root's alone: an app on the phone cannot ask for an install.
 */
#import <Foundation/Foundation.h>
#import <dirent.h>
#import <dlfcn.h>
#import <fcntl.h>
#import <mach-o/dyld.h>
#import <objc/message.h>
#import <spawn.h>
#import <sys/stat.h>
#import <sys/wait.h>
#import <unistd.h>

#define INBOX   "/private/var/local/appinst"
#define STAGING "/private/var/mobile/Media/PublicStaging"   /* where mobile_installation_proxy takes its files from */
#define MOBILE  501

static void say(NSString *format, ...) NS_FORMAT_FUNCTION(1, 2);
static void say(NSString *format, ...)
{
	va_list args;
	va_start(args, format);
	NSString *line = [[NSString alloc] initWithFormat:format arguments:args];
	va_end(args);
	int fd = open("/dev/console", O_WRONLY | O_NOCTTY);
	dprintf(fd >= 0 ? fd : STDOUT_FILENO, "appinst: %s\n", line.UTF8String);
	if (fd >= 0)
		close(fd);
}

@interface NSObject (InstallCoordination)
+ (void)installApplication:(NSURL *)url consumeSource:(BOOL)consume options:(id)options
    legacyProgressBlock:(void (^)(NSDictionary *))progress completion:(void (^)(id, NSError *))completion;
- (instancetype)initWithLegacyOptionsDictionary:(NSDictionary *)options;
+ (BOOL)uninstallAppWithBundleID:(NSString *)identifier requestUserConfirmation:(BOOL)ask waitForDeletion:(BOOL)wait error:(NSError **)error;
+ (instancetype)defaultWorkspace;
- (BOOL)openApplicationWithBundleID:(NSString *)identifier;
- (BOOL)openSensitiveURL:(NSURL *)url withOptions:(NSDictionary *)options error:(NSError **)error;
@end

static int install(NSString *path)
{
	NSString *name = path.lastPathComponent;
	dlopen("/System/Library/PrivateFrameworks/MobileInstallation.framework/MobileInstallation", RTLD_NOW);
	dlopen("/System/Library/PrivateFrameworks/InstallCoordination.framework/InstallCoordination", RTLD_NOW);
	Class coordinator = NSClassFromString(@"IXAppInstallCoordinator"), options = NSClassFromString(@"MIInstallOptions");
	if (![coordinator respondsToSelector:@selector(installApplication:consumeSource:options:legacyProgressBlock:completion:)] ||
	    ![options instancesRespondToSelector:@selector(initWithLegacyOptionsDictionary:)]) {
		say(@"%@: failed: this iOS has no such installer call", name);
		return 1;
	}
	__block int result = 1;
	dispatch_semaphore_t done = dispatch_semaphore_create(0);
	[coordinator installApplication:[NSURL fileURLWithPath:path] consumeSource:YES
	    options:[[options alloc] initWithLegacyOptionsDictionary:@{ @"AllowInstallLocalProvisioned" : @YES }]
	    legacyProgressBlock:^(NSDictionary *step) { say(@"%@: %@ %@ %%", name, step[@"Status"], step[@"PercentComplete"]); }
	    completion:^(__unused id installed, NSError *error) {
		result = error ? 1 : 0;
		for (NSError *e = error; e; e = e.userInfo[NSUnderlyingErrorKey])
			say(@"%@: reason: %@ %ld: %@", name, e.domain, (long)e.code, e.localizedDescription);
		dispatch_semaphore_signal(done);
	    }];
	if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 600 * (int64_t)NSEC_PER_SEC)) != 0)
		say(@"%@: reason: no answer in 10 minutes", name);
	return result;
}

static BOOL remove_app(NSString *identifier, NSError **error)
{
	dlopen("/System/Library/PrivateFrameworks/InstallCoordination.framework/InstallCoordination", RTLD_NOW);
	Class coordinator = NSClassFromString(@"IXAppInstallCoordinator");
	if (![coordinator respondsToSelector:@selector(uninstallAppWithBundleID:requestUserConfirmation:waitForDeletion:error:)]) {
		say(@"open: reason: this iOS has no such uninstaller call");
		return NO;
	}
	return [coordinator uninstallAppWithBundleID:identifier requestUserConfirmation:NO waitForDeletion:YES error:error];
}

static int open_text(NSString *text)
{
	dlopen("/System/Library/Frameworks/CoreServices.framework/CoreServices", RTLD_NOW);
	id workspace = [NSClassFromString(@"LSApplicationWorkspace") defaultWorkspace];
	NSError *error = nil;
	BOOL ok = NO;
	if ([text hasPrefix:@"app:"])
		ok = [workspace openApplicationWithBundleID:[text substringFromIndex:4]];
	else if ([text hasPrefix:@"remove:"])
		ok = remove_app([text substringFromIndex:7], &error);
	else if ([NSURL URLWithString:text])
		ok = [workspace openSensitiveURL:[NSURL URLWithString:text] withOptions:@{} error:&error];
	if (error)
		say(@"open: reason: %@ %ld", error.domain, (long)error.code);
	return ok ? 0 : 1;
}

/* this program again, as mobile: installcoordinationd and the workspace answer the phone's user */
static int as_mobile(const char *verb, NSString *argument)
{
	char self[1024];
	uint32_t size = sizeof(self);
	if (_NSGetExecutablePath(self, &size) != 0)
		return 1;
	pid_t pid = fork();
	if (pid == 0) {
		/* with mobile's groups, as launchd gives them: a container's access list names "systemusers", not mobile */
		if (initgroups("mobile", MOBILE) != 0 || setgid(MOBILE) != 0 || setuid(MOBILE) != 0)
			_exit(1);
		execl(self, self, verb, argument.UTF8String, (char *)NULL);
		_exit(1);
	}
	int status = 1;
	return pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

/* NAME.ipa made of its parts, which are deleted as they are read */
static BOOL join(NSString *joinName)
{
	NSString *joinPath = [@INBOX stringByAppendingPathComponent:joinName], *path = joinPath.stringByDeletingPathExtension;
	NSString *temporary = [@INBOX stringByAppendingPathComponent:@".join"];
	int parts = 0;
	long long bytes = 0, written = 0;
	NSString *text = [NSString stringWithContentsOfFile:joinPath encoding:NSUTF8StringEncoding error:nil];
	unlink(joinPath.fileSystemRepresentation);
	BOOL ok = text && sscanf(text.UTF8String, "%d %lld", &parts, &bytes) == 2;
	int out = open(temporary.fileSystemRepresentation, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	for (int i = 0; i < parts; i++) {
		@autoreleasepool {
			NSString *part = [path stringByAppendingFormat:@".%d", i];
			NSData *data = [NSData dataWithContentsOfFile:part];
			ok = ok && data && write(out, data.bytes, data.length) == (ssize_t)data.length;
			written += data.length;
			unlink(part.fileSystemRepresentation);
		}
	}
	ok = out >= 0 && close(out) == 0 && ok && written == bytes &&
	    rename(temporary.fileSystemRepresentation, path.fileSystemRepresentation) == 0;
	if (!ok)
		unlink(temporary.fileSystemRepresentation);
	return ok;
}

static void take(NSString *name)
{
	NSFileManager *fm = NSFileManager.defaultManager;
	NSString *path = [@INBOX stringByAppendingPathComponent:name];
	if ([name.pathExtension isEqualToString:@"url"]) {
		NSString *text = [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:nil];
		unlink(path.fileSystemRepresentation);
		text = [text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
		say(@"open: %@", text.length && as_mobile("open", text) == 0 ? @"done" : @"failed");
	} else if ([name.pathExtension isEqualToString:@"join"]) {
		NSString *ipa = name.stringByDeletingPathExtension;
		if (join(name))
			take(ipa);
		else
			say(@"%@: failed: its parts do not make the file", ipa);
	} else if ([name.pathExtension isEqualToString:@"ipa"]) {
		NSString *staged = [@STAGING stringByAppendingPathComponent:name];
		[fm createDirectoryAtPath:@STAGING withIntermediateDirectories:YES
		    attributes:@{ NSFileOwnerAccountID : @MOBILE, NSFileGroupOwnerAccountID : @MOBILE } error:nil];
		unlink(staged.fileSystemRepresentation);
		say(@"%@: install begins", name);
		if (rename(path.fileSystemRepresentation, staged.fileSystemRepresentation) != 0 ||
		    chown(staged.fileSystemRepresentation, MOBILE, MOBILE) != 0) {
			say(@"%@: failed: not staged: %s", name, strerror(errno));
			unlink(path.fileSystemRepresentation);   /* or it is tried again every 3 s */
			return;
		}
		int result = as_mobile("install", staged);
		unlink(staged.fileSystemRepresentation);
		say(@"%@: %@", name, result == 0 ? @"installed" : @"failed");
	}
}

int main(int argc, char **argv)
{
	@autoreleasepool {
		if (argc == 3 && !strcmp(argv[1], "install"))
			return install(@(argv[2]));
		if (argc == 3 && !strcmp(argv[1], "open"))
			return open_text(@(argv[2]));
	}
	if (argc != 2 || strcmp(argv[1], "watch") != 0) {
		fprintf(stderr, "usage: appinst watch | install FILE.ipa | open URL|app:BUNDLE_ID|remove:BUNDLE_ID\n");
		return 2;
	}
	mkdir(INBOX, 0700);
	if (chown(INBOX, 0, 0) != 0 || chmod(INBOX, 0700) != 0) {   /* kept from the last boot, or made by "mkdir" */
		say(@"failed: %s is not root's: %s", INBOX, strerror(errno));
		return 1;
	}
	say(@"ready");
	for (;; sleep(3)) {
		@autoreleasepool {
			DIR *d = opendir(INBOX);
			NSMutableArray *names = [NSMutableArray new];
			for (struct dirent *e; d && (e = readdir(d));)
				if (e->d_name[0] != '.')
					[names addObject:@(e->d_name)];
			if (d)
				closedir(d);
			for (NSString *name in names)
				take(name);
		}
	}
}
