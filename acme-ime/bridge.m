#import "bridge.h"
#include <fcntl.h>
#include <unistd.h>

@interface AcmeIME ()
@property NSString *directory;
@property unsigned serial;
@property unsigned target;
@property unsigned q0;
@property unsigned q1;
@end

@implementation AcmeIME
- (instancetype)init
{
	if((self = [super init])){
		const char *path = getenv("NINEVX_ACME_IME");
		if(path)
			_directory = @(path);
	}
	return self;
}

- (BOOL)request:(char)op text:(NSString*)text selection:(NSRange)selection
{
	NSData *bytes = [text dataUsingEncoding:NSUTF8StringEncoding];
	/* UTF-16 ranges stop at Cocoa; Acme positions count Unicode scalars. */
	NSUInteger start = [[text substringToIndex:selection.location] lengthOfBytesUsingEncoding:NSUTF32LittleEndianStringEncoding]/4;
	NSUInteger count = [[text substringWithRange:selection] lengthOfBytesUsingEncoding:NSUTF32LittleEndianStringEncoding]/4;
	NSString *payload = bytes.length ? [bytes base64EncodedStringWithOptions:0] : @"-";
	if(payload.length > 24000)
		return NO;
	unsigned serial = ++_serial;
	NSString *line = [NSString stringWithFormat:@"%u %c %u %u %u %u %lu %lu %@\n",
		serial, op, _mouseStamp, _target, _q0, _q1, (unsigned long)start, (unsigned long)count, payload];
	int fd = open([[_directory stringByAppendingPathComponent:@"request"] fileSystemRepresentation], O_WRONLY|O_APPEND);
	if(fd < 0)
		return NO;
	NSData *packet = [line dataUsingEncoding:NSUTF8StringEncoding];
	BOOL sent = write(fd, packet.bytes, packet.length) == (ssize_t)packet.length;
	close(fd);
	if(!sent)
		return NO;
	/* Prototype only: bound main-thread waiting; never replay a timed-out commit. */
	NSTimeInterval deadline = NSProcessInfo.processInfo.systemUptime + 1;
	do{
		NSString *reply = [NSString stringWithContentsOfFile:[_directory stringByAppendingPathComponent:@"reply"]
			encoding:NSUTF8StringEncoding error:NULL];
		unsigned received;
		int ok, x, y, w, h;
		if(reply && sscanf(reply.UTF8String, "%u %d %d %d %d %d", &received, &ok, &x, &y, &w, &h) == 6 && received == serial){
			if(ok && (op == 'b' || op == 'm'))
				_caret = NSMakeRect(x, y, w, h);
			return ok != 0;
		}
		usleep(1000);
	}while(NSProcessInfo.processInfo.systemUptime < deadline);
	fprintf(stderr, "9vx inline IME: request %u (%c) timed out; no replay\n", serial, op);
	return NO;
}

- (int)mark:(NSString*)text selection:(NSRange)selection
{
	char op = _active ? 'm' : 'b';
	if(!_directory)
		return 0;
	if(!_active){
		NSString *focus = [NSString stringWithContentsOfFile:[_directory stringByAppendingPathComponent:@"focus"]
			encoding:NSUTF8StringEncoding error:NULL];
		unsigned stamp, target, q0, q1;
		if(!focus || sscanf(focus.UTF8String, "%u %u %u %u", &stamp, &target, &q0, &q1) != 4
		|| stamp != _mouseStamp || !target)
			return 0;
		_target = target;
		_q0 = q0;
		_q1 = q1;
	}
	_active = YES;
	if([self request:op text:text selection:selection])
		return 1;
	/* Clear a late paint too; never reroute a rejected inline session. */
	[self cancel];
	NSBeep();
	return -1;
}

- (void)commit:(NSString*)text
{
	if(_active && ![self request:'c' text:text selection:NSMakeRange(0, 0)]){
		[self cancel];
		NSBeep();
		fprintf(stderr, "9vx inline IME: commit not acknowledged; not replayed\n");
	}
	_active = NO;
}

- (void)cancel
{
	if(_active)
		[self request:'x' text:@"" selection:NSMakeRange(0, 0)];
	_active = NO;
}
@end
