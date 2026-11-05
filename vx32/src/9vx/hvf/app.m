/*
 * Launcher for the packaged 9vx.app.
 *
 * Bundle and persistent-data policy belongs here, not in VX.
 * The first launch copies the bundled root into Application
 * Support; later launches and app upgrades never replace it.
 * A lock file keeps two sessions off the same root.
 */

#import <Cocoa/Cocoa.h>
#include <sys/file.h>
#include <unistd.h>
#include "ui.h"

int
uibundlemain(int (*run)(int, char**))
{
	NSBundle *bundle;
	NSFileManager *fm;
	NSURL *support, *data, *root, *pending, *seed, *ini;
	NSError *error;
	NSString *failure, *log;
	NSAlert *alert;
	char *argv[8];
	int lock, argc, status;

	@autoreleasepool {
		bundle = NSBundle.mainBundle;
		if(![bundle.bundlePath.pathExtension isEqualToString:@"app"])
			return -1;
		[NSApplication sharedApplication];
		fm = NSFileManager.defaultManager;
		support = [fm URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask].firstObject;
#ifdef NINEVX_UI_TEST
		if(getenv("NINEVX_APP_DATA"))
			support = [NSURL fileURLWithPath:@(getenv("NINEVX_APP_DATA"))];
#endif
		data = [support URLByAppendingPathComponent:@"9vx ARM64" isDirectory:YES];
		error = nil;
		lock = -1;
		failure = nil;
		if(![fm createDirectoryAtURL:data withIntermediateDirectories:YES attributes:nil error:&error])
			failure = error.localizedDescription;
		if(failure == nil){
			lock = open([[data URLByAppendingPathComponent:@"session.lock"] fileSystemRepresentation],
				O_CREAT|O_RDWR, 0600);
			if(lock < 0 || flock(lock, LOCK_EX|LOCK_NB) < 0)
				failure = @"Another 9vx session is using this data directory, or it cannot be locked.";
		}
		root = [data URLByAppendingPathComponent:@"root" isDirectory:YES];
		if(failure == nil && ![fm fileExistsAtPath:root.path]){
			/* Install under a temporary name so a failed copy is never used. */
			pending = [data URLByAppendingPathComponent:@"root.installing" isDirectory:YES];
			[fm removeItemAtURL:pending error:NULL];
			seed = [bundle.resourceURL URLByAppendingPathComponent:@"root" isDirectory:YES];
			if(![fm copyItemAtURL:seed toURL:pending error:&error]
			|| ![fm moveItemAtURL:pending toURL:root error:&error])
				failure = error.localizedDescription;
		}
		if(failure){
#ifdef NINEVX_UI_TEST
			if(getenv("NINEVX_UI_TEST")){
				fprintf(stderr, "%s\n", failure.UTF8String);
				if(lock >= 0)
					close(lock);
				return 1;
			}
#endif
			alert = [[NSAlert alloc] init];
			alert.messageText = @"9vx could not start";
			alert.informativeText = failure;
			[alert runModal];
			if(lock >= 0)
				close(lock);
			return 1;
		}
		log = [[data URLByAppendingPathComponent:@"session.log"] path];
		if(!freopen(log.fileSystemRepresentation, "a", stderr)
		|| !freopen(log.fileSystemRepresentation, "a", stdout)
		|| !freopen("/dev/null", "r", stdin)){
			close(lock);
			return 1;
		}
		setvbuf(stderr, NULL, _IONBF, 0);
		fprintf(stderr, "\n9vx desktop session: %s\n", root.fileSystemRepresentation);
		ini = [data URLByAppendingPathComponent:@"plan9.ini"];
		memset(argv, 0, sizeof argv);
		argv[0] = "9vx";
		argc = 1;
		if([fm fileExistsAtPath:ini.path]){
			argv[argc++] = "-f";
			argv[argc++] = (char*)ini.fileSystemRepresentation;
		}
#ifdef NINEVX_UI_TEST
		/* test_app.py watches the syscall trace for Acme's font lookups. */
		if(getenv("NINEVX_UI_TEST"))
			argv[argc++] = "-S";
#endif
		argv[argc++] = "--root";
		argv[argc++] = (char*)root.fileSystemRepresentation;
		argv[argc++] = "--boot";
		status = uimain(argc, argv, run);
		close(lock);
		return status;
	}
}
