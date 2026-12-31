/* The choice of an APN and the store of texts, on the Mac (build.sh test). Every operator here is made up (country 999). */
#define CELLULAR_TEST
#include "cellular.m"
#include <assert.h>

static NSString *root;

static void
bundle(NSString *name, NSArray *sims, NSDictionary *carrier)
{
	NSFileManager *files = [NSFileManager defaultManager];
	NSString *path = [root stringByAppendingPathComponent:name];

	assert([files createDirectoryAtPath:path withIntermediateDirectories:YES attributes:nil error:nil]);
	assert([carrier writeToURL:[NSURL fileURLWithPath:[path stringByAppendingPathComponent:@"carrier.plist"]] error:nil]);
	for (NSString *sim in sims) {
		assert([files createSymbolicLinkAtPath:[root stringByAppendingPathComponent:sim] withDestinationPath:name error:nil]);
	}
}

static NSDictionary *
apn(NSString *name, int mask)
{
	return @{ @"apn": name, @"type-mask": @(mask), @"username": @"", @"password": @"" };
}

static NSString *
pick(const char *code, int digits, const char *iccid, int gid_n, const char *gid)
{
	struct hakios_cp_card card = { .version = CP_GIVE_VERSION, .code_digits = (uint8_t)digits, .gid_n = { (uint8_t)gid_n, 0 } };
	NSString *why = nil, *got;

	strlcpy(card.code, code, sizeof(card.code));
	strlcpy(card.iccid, iccid, sizeof(card.iccid));
	memcpy(card.gid[0], gid, gid_n == CP_GID_UNKNOWN ? 0 : (size_t)gid_n);
	got = choose(root, &card, &why);
	assert((got == nil) == (why != nil));
	return got != nil ? got : [@"no: " stringByAppendingString:why];
}

/* one card for every name of iOS' own folder: only counts are printed */
static void
real(NSString *folder)
{
	NSCountedSet *ends = [NSCountedSet set];

	for (NSString *name in [[NSFileManager defaultManager] contentsOfDirectoryAtPath:folder error:nil]) {
		struct hakios_cp_card card = { .version = CP_GIVE_VERSION };
		NSArray<NSString *> *parts = [name componentsSeparatedByString:@"_"];
		NSString *why = nil;

		if (parts[0].length < 5 || parts[0].length > 6 || parts[0].intValue == 0 || [name hasSuffix:@".bundle"]) {
			continue;
		}
		card.code_digits = (uint8_t)parts[0].length;
		strlcpy(card.code, parts[0].UTF8String, sizeof(card.code));
		strlcpy(card.iccid, "0000000000000", sizeof(card.iccid));
		for (NSString *part in parts) {
			NSString *value = [part componentsSeparatedByString:@"-"].lastObject;

			if ([part hasPrefix:@"ID-"]) {
				memcpy(card.iccid, value.UTF8String, MIN(value.length, CP_ICCID_DIGITS));
			} else if ([part hasPrefix:@"GID"]) {
				const int which = [part characterAtIndex:3] - '1';

				for (NSUInteger i = 0; i + 2 <= value.length && i / 2 < CP_GID_BYTES; i += 2) {
					card.gid[which][i / 2] = (uint8_t)strtoul([value substringWithRange:NSMakeRange(i, 2)].UTF8String, NULL, 16);
					card.gid_n[which]++;
				}
			}
		}
		[ends addObject:choose(folder, &card, &why) != nil ? @"an APN" : why];
	}
	for (NSString *end in ends) {
		printf("%5lu %s\n", (unsigned long)[ends countForObject:end], end.UTF8String);
	}
}

int
main(int argc, char **argv)
{
	@autoreleasepool {
		root = [@(argv[1]) stringByAppendingPathComponent:@"bundles"];
		bundle(@"One.bundle", @[ @"99901", @"99901_GID1-AB", @"99901_GID1-ABCD_ID-89999" ], @{ @"apns": @[ apn(@"mms.test", 4), apn(@"one.test", 49) ],
			@"MVNOOverrides": @{ @"Configuration_1": @{ @"SupportedSIMs": @[ @"99901_GID1-ab" ],
			    @"OverrideConfiguration": @{ @"apns": @[ apn(@"ab.test", 1) ] } } } });
		bundle(@"Two.bundle", @[ @"99901_ID-89777", @"999011", @"99907" ], @{ @"apns": @[ @{ @"apn": @"two.test", @"type-mask": @1, @"username": @"u",
			@"password": @"p" } ] });
		bundle(@"Three.bundle", @[ @"99903" ], @{ @"apns": @[ apn(@"a.test", 1), apn(@"b.test", 1) ] });
		bundle(@"Four.bundle", @[ @"99904" ], @{ @"apns": @[ apn(@"mms.test", 4) ] });
		bundle(@"Five.bundle", @[ @"99905" ], @{ @"apns": @[ @{ @"apn": @"six.test", @"type-mask": @1, @"AllowedProtocolMask": @2 } ] });
		bundle(@"Six.bundle", @[ @"99906" ], @{ @"apns": @[ @{ @"apn": @"c.test", @"type-mask": @1, @"username": @"u", @"auth_type": @"CHAP" } ] });
		bundle(@"Seven.bundle", @[ @"99908" ], @{ @"apns": @[ @{ @"technology-mask": @1, @"configuration": @[ apn(@"d.test", 1) ] },
			@{ @"technology-mask": @2, @"configuration": @[ apn(@"mms.test", 4), apn(@"d.test", 49) ] } ] });

		assert([pick("99908", 5, "", 0, "") isEqual:@"d.test"]);
		assert([pick("99901", 5, "8900000000000", 0, "") isEqual:@"one.test"]);
		assert([pick("99901", 5, "8900000000000", 2, "\xAB\xFF") isEqual:@"ab.test"]);
		assert([pick("99901", 5, "8999900000000", 2, "\xAB\xCD") isEqual:@"one.test"]);  /* the closest name, whose part it is not */
		assert([pick("99901", 5, "8977700000000", 0, "") isEqual:@"two.test\nu\np\nP"]);
		assert([pick("99901", 5, "8977700000000", 1, "\xAB") containsString:@"more than one"]);
		assert([pick("99901", 5, "8900000000000", CP_GID_UNKNOWN, "") containsString:@"did not say which"]);
		assert([pick("99901", 5, "89", 0, "") containsString:@"did not say which"]);
		assert([pick("999011", 6, "", 0, "") isEqual:@"two.test\nu\np\nP"]);
		assert([pick("999011", 0, "8900000000000", 0, "") containsString:@"more than one"]);    /* 5 digits or 6? */
		assert([pick("999012", 0, "8900000000000", 0, "") isEqual:@"one.test"]);
		assert([pick("99907", 5, "", CP_GID_UNKNOWN, "") hasPrefix:@"two.test"]);               /* one carrier alone: no group needed */
		assert([pick("99903", 5, "", 0, "") containsString:@"more than one"]);
		assert([pick("99904", 5, "", 0, "") containsString:@"no APN"]);
		assert([pick("99905", 5, "", 0, "") containsString:@"IPv6"]);
		assert([pick("99906", 5, "", 0, "") isEqual:@"c.test\nu\n\nC"]);
		assert([pick("99909", 5, "", 0, "") containsString:@"no settings"]);
		assert([pick("", 0, "", 0, "") containsString:@"did not say its"]);

		/* a text: whole, only ours to read, the same one once */
		NSString *texts = [@(argv[1]) stringByAppendingPathComponent:@"texts"];
		struct hakios_cp_text text = { .version = CP_GIVE_VERSION, .number = 1, .kind = 2, .reference = 9, .n = 255 };
		struct stat about;

		text.bytes[254] = 7;
		assert(keep(texts, &text) && keep(texts, &text));
		NSArray *files = [[NSFileManager defaultManager] contentsOfDirectoryAtPath:texts error:nil];
		assert(files.count == 1 && ![files[0] hasSuffix:@".part"]);
		NSData *data = [NSData dataWithContentsOfFile:[texts stringByAppendingPathComponent:files[0]]];
		assert(data.length == 256 && ((const uint8_t *)data.bytes)[0] == 2 && ((const uint8_t *)data.bytes)[255] == 7);
		assert(stat([texts stringByAppendingPathComponent:files[0]].fileSystemRepresentation, &about) == 0 && (about.st_mode & 0777) == 0600);
		text.bytes[0] = 1;
		assert(keep(texts, &text) && [[NSFileManager defaultManager] contentsOfDirectoryAtPath:texts error:nil].count == 2);
		assert(!keep([texts stringByAppendingPathComponent:@"none/there"], &text));
		if (argc > 2) {
			real(@(argv[2]));
		}
	}
	puts("cellular: good");
	return 0;
}
