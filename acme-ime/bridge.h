/* Opt-in experimental bridge; not linked into the normal application. */
#import <Cocoa/Cocoa.h>

@interface AcmeIME : NSObject
@property uint32_t mouseStamp;
@property BOOL active;
@property NSRect caret;
/* 0: unsupported destination, 1: painted, -1: session rejected. */
- (int)mark:(NSString*)text selection:(NSRange)selection;
- (void)commit:(NSString*)text;
- (void)cancel;
@end
