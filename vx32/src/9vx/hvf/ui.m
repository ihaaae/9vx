/*
 * Cocoa window for the HVF kernel.
 *
 * AppKit owns the main thread; the kernel runs on its own
 * thread.  Only copied pixels and events cross between them,
 * under one mutex.  Events travel through a queue, and a byte
 * on eventpipe wakes the kernel's poller.  A 60 Hz timer on
 * the main thread picks up new frames, cursors, warps and
 * snarf changes.
 */

#import <Cocoa/Cocoa.h>
#include <pthread.h>
#include <unistd.h>
#include <fcntl.h>
#include "ui.h"
#ifdef NINEVX_ACME_IME
#import "bridge.h"
#endif

typedef struct Eventnode Eventnode;
struct Eventnode
{
	UiEvent	event;
	Eventnode	*next;
};

typedef struct Start Start;
struct Start
{
	int	argc;
	char	**argv;
	int	(*fn)(int, char**);
};

int uienabled;
int uiinitialscale = 1;

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static int eventpipe[2];
static int finished;
static int result;
static Eventnode *head;
static Eventnode **tail = &head;
static NSData *pixels;
static int width;
static int height;
static int stride;
static int dirty;
static NSString *snarf = @"";
static NSString *shutdownerror;
static int snarfwrite;
static int cursordirty;
static int cursorx;
static int cursory;
static int warpx;
static int warpy;
static int warpdirty;
static unsigned char cursorpixels[16*16*4];
#ifdef NINEVX_UI_TEST
static int injecting;
#endif

static void
enqueue(UiEvent e)
{
	Eventnode *n;

	n = calloc(1, sizeof *n);
	if(n == NULL)
		abort();	/* AppKit thread: no kernel error() to raise */
	n->event = e;
	pthread_mutex_lock(&mutex);
	*tail = n;
	tail = &n->next;
	pthread_mutex_unlock(&mutex);
	(void)write(eventpipe[1], "e", 1);
}

int
uieventfd(void)
{
	return eventpipe[0];
}

int
uievent(UiEvent *e)
{
	char b[256];
	Eventnode *n;

	(void)read(eventpipe[0], b, sizeof b);
	pthread_mutex_lock(&mutex);
	n = head;
	if(n){
		*e = n->event;
		head = n->next;
		if(head == NULL)
			tail = &head;
	}
	pthread_mutex_unlock(&mutex);
	free(n);
	return n != NULL;
}

void
uipresent(const void *p, int w, int h, int s)
{
	NSData *copy;

	@autoreleasepool {
		copy = [[NSData alloc] initWithBytes:p length:s*h];
		pthread_mutex_lock(&mutex);
		pixels = copy;
		width = w;
		height = h;
		stride = s;
		dirty = 1;
		pthread_mutex_unlock(&mutex);
	}
}

void
uicursor(const unsigned char *clr, const unsigned char *set, int x, int y)
{
	int i, bit, black, opaque;

	pthread_mutex_lock(&mutex);
	for(i = 0; i < 256; i++){
		bit = 128 >> (i%8);
		black = set[i/8]&bit;
		opaque = (set[i/8]|clr[i/8])&bit;
		memset(cursorpixels+i*4, black ? 0 : 255, 3);
		cursorpixels[i*4+3] = opaque ? 255 : 0;
	}
	cursorx = x;
	cursory = y;
	cursordirty = 1;
	pthread_mutex_unlock(&mutex);
}

void
uiwarp(int x, int y)
{
	pthread_mutex_lock(&mutex);
	warpx = x;
	warpy = y;
	warpdirty = 1;
	pthread_mutex_unlock(&mutex);
}

char*
uisnarf(void)
{
	char *s;

	pthread_mutex_lock(&mutex);
	s = strdup(snarf.UTF8String ?: "");
	pthread_mutex_unlock(&mutex);
	return s;
}

void
uiputsnarf(const char *s)
{
	@autoreleasepool {
		pthread_mutex_lock(&mutex);
		snarf = [[NSString alloc] initWithUTF8String:s] ?: @"";
		snarfwrite = 1;
		pthread_mutex_unlock(&mutex);
	}
}

void
uishutdownerror(const char *message)
{
	@autoreleasepool {
		pthread_mutex_lock(&mutex);
		shutdownerror = [NSString stringWithUTF8String:message] ?: @"Unknown error";
		pthread_mutex_unlock(&mutex);
	}
}

/*
 * Mac function keys to Plan 9 runes (keyboard.h).
 */
static uint32_t
keyrune(uint32_t r)
{
	switch(r){
	case NSUpArrowFunctionKey:
		return 0xf00e;
	case NSDownArrowFunctionKey:
		return 0xf800;
	case NSLeftArrowFunctionKey:
		return 0xf011;
	case NSRightArrowFunctionKey:
		return 0xf012;
	case NSHomeFunctionKey:
		return 0xf00d;
	case NSEndFunctionKey:
		return 0xf018;
	case NSPageUpFunctionKey:
		return 0xf00f;
	case NSPageDownFunctionKey:
		return 0xf013;
	case 0x7f:
		return 8;
	case '\r':
		return '\n';
	}
	return r;
}

@interface NineView : NSView <NSTextInputClient, NSWindowDelegate, NSApplicationDelegate>
@property CGImageRef guestImage;
@property NSCursor *guestCursor;
@property int buttons;
@property int kbuttons;
@property int leftbutton;
@property NSPoint lastpoint;
@property NSPoint inputpoint;
@property NSString *preedit;
@property NSRange preselection;
@property NSEvent *inputEvent;
@property BOOL shuttingDown;
@property BOOL confirmingClose;
@property NSAlert *closeAlert;
#ifdef NINEVX_UI_TEST
@property CGFloat testScale;
@property NSPoint lastWarp;
#endif
#ifdef NINEVX_ACME_IME
@property AcmeIME *acmeIME;
#endif
@end

@implementation NineView

- (BOOL)isFlipped
{
	return YES;
}

- (BOOL)acceptsFirstResponder
{
	return YES;
}

/* Guest draw/mouse coordinates are pixels; AppKit and local preedit use points. */
- (CGFloat)guestScale
{
#ifdef NINEVX_UI_TEST
	if(_testScale)
		return _testScale;
#endif
	return self.window.backingScaleFactor;
}

- (NSPoint)guestToView:(NSPoint)p
{
	CGFloat scale = [self guestScale];
	return NSMakePoint(p.x/scale, p.y/scale);
}

- (void)windowDidChangeBackingProperties:(NSNotification*)notification
{
	[self windowDidResize:notification];
}

- (void)windowDidResize:(NSNotification*)notification
{
	UiEvent e = {.kind = UiResize};

	(void)notification;
#ifdef NINEVX_ACME_IME
	[self cancelComposition];
#endif
	e.x = (int)round(self.bounds.size.width * [self guestScale]);
	e.y = (int)round(self.bounds.size.height * [self guestScale]);
	enqueue(e);
	[self.inputContext invalidateCharacterCoordinates];
	[self setNeedsDisplay:YES];
}

- (void)drawRect:(NSRect)r
{
	CGContextRef c;

	(void)r;
	if(_guestImage == NULL)
		return;
	c = NSGraphicsContext.currentContext.CGContext;
	CGContextSaveGState(c);
	CGContextTranslateCTM(c, 0, self.bounds.size.height);
	CGContextScaleCTM(c, 1, -1);
	CGContextSetInterpolationQuality(c, kCGInterpolationNone);
	CGContextDrawImage(c, NSRectToCGRect(self.bounds), _guestImage);
	CGContextRestoreGState(c);
#ifdef NINEVX_ACME_IME
	if(_acmeIME.active)
		return;
#endif
	if([self hasMarkedText]){
		NSRect box = [self preeditRect];
		NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:box xRadius:4 yRadius:4];
		[[NSColor colorWithCalibratedWhite:1 alpha:0.97] setFill];
		[path fill];
		[NSColor.darkGrayColor setStroke];
		[path stroke];
		[[self preeditDisplay] drawWithRect:NSInsetRect(box, 8, 6)
			options:NSStringDrawingUsesLineFragmentOrigin|NSStringDrawingUsesFontLeading];
	}
}

- (void)resetCursorRects
{
	[self addCursorRect:self.bounds cursor:_guestCursor ?: NSCursor.arrowCursor];
}

/*
 * Plan 9 buttons: left 1, middle 2, right 4, wheel 8 and 16.
 * Option-click is middle, Command-click is right.  As in
 * osx/screen.c, pressing Option or Command while a button is
 * held adds that button, so chords work without a 3-button mouse.
 */
- (void)mouse:(NSEvent*)e wheel:(int)wheel
{
	NSPoint p;
	NSEventType t;
	int bit, buttons;
	UiEvent ev = {.kind = UiMouse};

	if(self.shuttingDown)
		return;
#ifdef NINEVX_UI_TEST
	/* Keep OS cursor movement from interleaving with scripted gestures. */
	if(getenv("NINEVX_UI_TEST") && !injecting)
		return;
#endif
	t = e.type;
	/* A modifier alone is not a mouse gesture and must preserve preedit. */
	if(t == NSEventTypeFlagsChanged && _buttons == 0 && _kbuttons == 0)
		return;
	#ifdef NINEVX_ACME_IME
	if(!_acmeIME)
		_acmeIME = [AcmeIME new];
	if(_acmeIME.active)
		[self cancelComposition];
	#endif
	if(t == NSEventTypeFlagsChanged){
		/* A modifier event has no position; the pointer has not moved. */
		p = _lastpoint;
		_kbuttons = 0;
		if(e.modifierFlags & NSEventModifierFlagOption)
			_kbuttons |= 2;
		if(e.modifierFlags & NSEventModifierFlagCommand)
			_kbuttons |= 4;
	}else{
		p = [self convertPoint:e.locationInWindow fromView:nil];
		_lastpoint = p;
		if(t == NSEventTypeLeftMouseDown || t == NSEventTypeRightMouseDown
		|| t == NSEventTypeOtherMouseDown){
			[self cancelComposition];
			_inputpoint = p;
		}
		if(e.buttonNumber == 0)
			bit = 1;
		else if(e.buttonNumber == 1)
			bit = 4;
		else
			bit = 2;
		if(t == NSEventTypeLeftMouseDown){
			/* A modified click alone is the other button until released. */
			if(_buttons == 0 && e.modifierFlags & NSEventModifierFlagOption)
				bit = 2;
			else if(_buttons == 0 && e.modifierFlags & NSEventModifierFlagCommand)
				bit = 4;
			_leftbutton = bit;
		}
		if(t == NSEventTypeLeftMouseUp)
			bit = _leftbutton;
		if(t == NSEventTypeLeftMouseDown || t == NSEventTypeRightMouseDown
		|| t == NSEventTypeOtherMouseDown)
			_buttons |= bit;
		if(t == NSEventTypeLeftMouseUp || t == NSEventTypeRightMouseUp
		|| t == NSEventTypeOtherMouseUp)
			_buttons &= ~bit;
	}
	buttons = _buttons|_kbuttons;
	ev.x = (int)floor(p.x * [self guestScale]);
	ev.y = (int)floor(p.y * [self guestScale]);
	ev.buttons = buttons|wheel;
#ifdef NINEVX_ACME_IME
	ev.msec = (uint32_t)(uint64_t)(NSProcessInfo.processInfo.systemUptime*1000);
	if(ev.msec == _acmeIME.mouseStamp || ev.msec == 0)
		ev.msec++;
	_acmeIME.mouseStamp = ev.msec;
#endif
	enqueue(ev);
}

- (void)mouseDown:(NSEvent*)e { [self mouse:e wheel:0]; }
- (void)mouseUp:(NSEvent*)e { [self mouse:e wheel:0]; }
- (void)mouseMoved:(NSEvent*)e { [self mouse:e wheel:0]; }
- (void)mouseDragged:(NSEvent*)e { [self mouse:e wheel:0]; }
- (void)rightMouseDown:(NSEvent*)e { [self mouse:e wheel:0]; }
- (void)rightMouseUp:(NSEvent*)e { [self mouse:e wheel:0]; }
- (void)rightMouseDragged:(NSEvent*)e { [self mouse:e wheel:0]; }
- (void)otherMouseDown:(NSEvent*)e { [self mouse:e wheel:0]; }
- (void)otherMouseUp:(NSEvent*)e { [self mouse:e wheel:0]; }
- (void)otherMouseDragged:(NSEvent*)e { [self mouse:e wheel:0]; }
- (void)flagsChanged:(NSEvent*)e { [self mouse:e wheel:0]; }

- (void)scrollWheel:(NSEvent*)e
{
	if(e.scrollingDeltaY == 0)
		return;
	[self mouse:e wheel:e.scrollingDeltaY > 0 ? 8 : 16];
	[self mouse:e wheel:0];
}

- (void)keyDown:(NSEvent*)e
{
	if(self.shuttingDown)
		return;
#ifdef NINEVX_UI_TEST
	if(getenv("NINEVX_UI_TEST") && !injecting)
		return;
#endif
	/* As in plan9port's devdraw, let AppKit interpret input sources first. */
	_inputEvent = e;
	[self interpretKeyEvents:@[e]];
	_inputEvent = nil;
}

- (void)sendText:(NSString*)s keys:(BOOL)keys
{
	NSUInteger i;
	uint32_t r, low;
	UiEvent ev = {.kind = UiKey};

	if(self.shuttingDown)
		return;
	for(i = 0; i < s.length; i++){
		r = [s characterAtIndex:i];
		if(CFStringIsSurrogateHighCharacter(r) && i+1 < s.length
		&& CFStringIsSurrogateLowCharacter(low = [s characterAtIndex:i+1])){
			r = CFStringGetLongCharacterForSurrogatePair(r, low);
			i++;
		}else if(r >= 0xd800 && r <= 0xdfff)
			r = 0xfffd;
		ev.rune = keys ? keyrune(r) : r;
		enqueue(ev);
	}
}

/*
 * The guest is a byte/rune stream, not an NSTextStorage. Unlike plan9port's
 * synthetic arrows/backspaces, preedit never enters that stream: raw readers
 * cannot undo input. NSTextInputClient ranges describe only this local text.
 */
- (BOOL)hasMarkedText { return _preedit.length != 0; }
- (NSRange)markedRange { return NSMakeRange([self hasMarkedText] ? 0 : NSNotFound, _preedit.length); }
- (NSRange)selectedRange { return _preselection; }
- (NSArray<NSAttributedStringKey>*)validAttributesForMarkedText { return @[]; }

- (void)setMarkedText:(id)value selectedRange:(NSRange)selection replacementRange:(NSRange)replacement
{
	NSString *text = [value isKindOfClass:NSAttributedString.class] ? [value string] : value;
	NSMutableString *next = [NSMutableString stringWithString:_preedit ?: @""];

	if(self.shuttingDown)
		return;
	if(replacement.location == NSNotFound)
		replacement = NSMakeRange(0, next.length);
	/* We cannot replace previously committed guest text. */
	if(replacement.location > next.length || replacement.length > next.length-replacement.location)
		return;
	[next replaceCharactersInRange:replacement withString:text];
	_preedit = next;
	_preselection.location = MIN(next.length, replacement.location + MIN(selection.location, text.length));
	_preselection.length = MIN(selection.length, next.length-_preselection.location);
#ifdef NINEVX_ACME_IME
	if(next.length == 0)
		[_acmeIME cancel];
	else if([_acmeIME mark:_preedit selection:_preselection] < 0)
		[self cancelComposition];
#endif
	[self.inputContext invalidateCharacterCoordinates];
	[self setNeedsDisplay:YES];
}

- (void)clearComposition
{
	_preedit = @"";
	_preselection = NSMakeRange(0, 0);
	[self setNeedsDisplay:YES];
}

- (void)cancelComposition
{
#ifdef NINEVX_ACME_IME
	[_acmeIME cancel];
#endif
	[self clearComposition];
	[self.inputContext discardMarkedText];
}

- (void)unmarkText
{
	/* Unmark commits the existing marked text; cancellation is separate. */
#ifdef NINEVX_ACME_IME
	if(_acmeIME.active)
		[_acmeIME commit:_preedit];
	else
#endif
	[self sendText:_preedit keys:NO];
	[self clearComposition];
}

- (void)insertText:(id)value replacementRange:(NSRange)replacement
{
	NSString *text = [value isKindOfClass:NSAttributedString.class] ? [value string] : value;

	(void)replacement;
#ifdef NINEVX_ACME_IME
	if(_acmeIME.active)
		[_acmeIME commit:text];
	else
#endif
	[self sendText:text keys:NO];
	[self clearComposition];
}

- (void)doCommandBySelector:(SEL)selector
{
	/* One key binding can invoke several commands; consume its event once. */
	NSEvent *event = _inputEvent;
	_inputEvent = nil;

	if(selector == @selector(cancelOperation:) && [self hasMarkedText])
		[self cancelComposition];
	else
		/* Preserve Plan 9 control keys instead of Cocoa editor bindings. */
		[self sendText:event.characters keys:YES];
}

- (NSAttributedString*)attributedSubstringForProposedRange:(NSRange)range actualRange:(NSRangePointer)actual
{
	if(range.location == NSNotFound || range.location >= _preedit.length){
		if(actual)
			*actual = NSMakeRange(NSNotFound, 0);
		return nil;
	}
	range.length = MIN(range.length, _preedit.length-range.location);
	if(actual)
		*actual = range;
	return [[NSAttributedString alloc] initWithString:[_preedit substringWithRange:range]];
}

- (NSUInteger)characterIndexForPoint:(NSPoint)point
{
	(void)point;
	return NSNotFound;
}

- (NSAttributedString*)preeditDisplay
{
	NSMutableAttributedString *text = [[NSMutableAttributedString alloc]
		initWithString:_preedit ?: @"" attributes:@{
			NSFontAttributeName: [NSFont systemFontOfSize:16],
			NSForegroundColorAttributeName: NSColor.blackColor,
			NSUnderlineStyleAttributeName: @(NSUnderlineStyleSingle),
		}];
	if(_preselection.length)
		[text addAttributes:@{
			NSBackgroundColorAttributeName: NSColor.selectedTextBackgroundColor,
			NSForegroundColorAttributeName: NSColor.selectedTextColor,
		} range:_preselection];
	return text;
}

- (NSRect)preeditRect
{
#ifdef NINEVX_ACME_IME
	if(_acmeIME.active){
		NSRect caret = _acmeIME.caret;
		caret.origin = [self guestToView:caret.origin];
		caret.size.width /= [self guestScale];
		caret.size.height /= [self guestScale];
		return caret;
	}
#endif
	NSSize available = NSMakeSize(MAX(1, self.bounds.size.width-32), MAX(1, self.bounds.size.height-28));
	NSRect text = [[self preeditDisplay] boundingRectWithSize:available
		options:NSStringDrawingUsesLineFragmentOrigin|NSStringDrawingUsesFontLeading];
	NSSize size = NSMakeSize(MIN(available.width, MAX(16, ceil(text.size.width)))+16,
		MIN(available.height, MAX(20, ceil(text.size.height)))+12);
	return NSMakeRect(MAX(8, MIN(_inputpoint.x, self.bounds.size.width-size.width-8)),
		MAX(8, MIN(_inputpoint.y+22, self.bounds.size.height-size.height-8)), size.width, size.height);
}

- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actual
{
	(void)range;
	if(actual)
		*actual = [self markedRange];
	return [self.window convertRectToScreen:[self convertRect:[self preeditRect] toView:nil]];
}

- (void)windowDidResignKey:(NSNotification*)notification
{
	(void)notification;
	[self cancelComposition];
}

- (void)beginShutdown
{
	UiEvent e = {.kind = UiClose};

	if(self.shuttingDown)
		return;
	[self cancelComposition];
	self.shuttingDown = YES;
	self.window.title = @"9vx — shutting down…";
	enqueue(e);
}

- (BOOL)windowShouldClose:(NSWindow*)w
{
	NSAlert *alert;

	if(self.shuttingDown || self.confirmingClose)
		return NO;
#ifdef NINEVX_UI_TEST
	if(getenv("NINEVX_UI_TEST") && injecting != 2){
		[self beginShutdown];
		return NO;
	}
#endif
	self.confirmingClose = YES;
	alert = [[NSAlert alloc] init];
	alert.messageText = @"Shut down 9vx?";
	alert.informativeText = @"Save your work in Acme first. "
		"Shutdown flushes the boot filesystem, but does not save unsaved editor buffers. "
		"The window stays open until shutdown finishes.";
	[alert addButtonWithTitle:@"Cancel"];
	[alert addButtonWithTitle:@"Shut Down"];
	self.closeAlert = alert;
	[alert beginSheetModalForWindow:w completionHandler:^(NSModalResponse response){
		self.confirmingClose = NO;
		self.closeAlert = nil;
		if(response == NSAlertSecondButtonReturn)
			[self beginShutdown];
	}];
	return NO;
}

/*
 * The run loop stops only after kernel teardown.
 */
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender
{
	(void)sender;
	[self windowShouldClose:self.window];
	return NSTerminateCancel;
}

#ifdef NINEVX_UI_TEST
/*
 * test_gui.py drives the window by writing one JSON command
 * to $NINEVX_UI_TEST; the reply goes to the same path plus ".done".
 */
- (void)testCommand
{
	const char *path;
	NSString *file, *text;
	NSData *data;
	NSDictionary *cmd, *state;
	NSBitmapImageRep *rep;
	NSEvent *ev;
	NSPoint p;
	NSEventType type;
	NSArray *size;
	NSRange selection, replacement;

	path = getenv("NINEVX_UI_TEST");
	if(path == NULL)
		return;
	file = @(path);
	data = [NSData dataWithContentsOfFile:file];
	if(data == nil)
		return;
	[[NSFileManager defaultManager] removeItemAtPath:file error:NULL];
	cmd = [NSJSONSerialization JSONObjectWithData:data options:0 error:NULL];
	injecting = 1;
	if(cmd[@"capture"]){
		rep = [self bitmapImageRepForCachingDisplayInRect:self.bounds];
		[self cacheDisplayInRect:self.bounds toBitmapImageRep:rep];
		[[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}]
			writeToFile:cmd[@"capture"] atomically:YES];
	}else if(cmd[@"text"]){
		text = cmd[@"text"];
		/* A key event represents one key, not an entire scripted command. */
		[text enumerateSubstringsInRange:NSMakeRange(0, text.length)
			options:NSStringEnumerationByComposedCharacterSequences
			usingBlock:^(NSString *s, NSRange r, NSRange enclosing, BOOL *stop){
				(void)r;
				(void)enclosing;
				(void)stop;
				NSEvent *key = [NSEvent keyEventWithType:NSEventTypeKeyDown
					location:NSZeroPoint modifierFlags:0 timestamp:0
					windowNumber:self.window.windowNumber context:nil
					characters:s charactersIgnoringModifiers:s isARepeat:NO keyCode:0];
				[self keyDown:key];
			}];
	}else if(cmd[@"key"]){
		text = cmd[@"key"];
		ev = [NSEvent keyEventWithType:NSEventTypeKeyDown
			location:NSZeroPoint
			modifierFlags:[cmd[@"modifiers"] unsignedIntegerValue]
			timestamp:NSProcessInfo.processInfo.systemUptime
			windowNumber:self.window.windowNumber
			context:nil
			characters:text
			charactersIgnoringModifiers:cmd[@"unmodified"] ?: text
			isARepeat:NO
			keyCode:[cmd[@"keycode"] unsignedShortValue]];
		if(getenv("NINEVX_UI_NATIVE")){
			/* IMK ignores keyEventWithType's synthetic text-only events. */
			CGEventRef key = CGEventCreateKeyboardEvent(NULL, [cmd[@"keycode"] unsignedShortValue], true);
			CGEventSetFlags(key, [cmd[@"modifiers"] unsignedIntegerValue]);
			ev = [NSEvent eventWithCGEvent:key];
			CFRelease(key);
		}
		[self keyDown:ev];
	}else if(cmd[@"marked"]){
		size = cmd[@"selection"];
		selection = size ? NSMakeRange([size[0] unsignedIntegerValue], [size[1] unsignedIntegerValue]) : NSMakeRange(0, 0);
		size = cmd[@"replacement"];
		replacement = size ? NSMakeRange([size[0] unsignedIntegerValue], [size[1] unsignedIntegerValue]) : NSMakeRange(NSNotFound, 0);
		[self setMarkedText:[[NSAttributedString alloc] initWithString:cmd[@"marked"]]
			selectedRange:selection replacementRange:replacement];
	}else if(cmd[@"commit"])
		[self insertText:[[NSAttributedString alloc] initWithString:cmd[@"commit"]]
			replacementRange:NSMakeRange(NSNotFound, 0)];
	else if(cmd[@"unmark"])
		[self unmarkText];
	else if(cmd[@"cancel"])
		[self doCommandBySelector:@selector(cancelOperation:)];
	else if(cmd[@"blur"])
		[self windowDidResignKey:[NSNotification notificationWithName:NSWindowDidResignKeyNotification object:self.window]];
	else if(cmd[@"inputSource"]){
		[self cancelComposition];
		self.inputContext.selectedKeyboardInputSource = cmd[@"inputSource"];
	}else if(cmd[@"mouse"]){
		p = NSMakePoint([cmd[@"x"] doubleValue], [cmd[@"y"] doubleValue]);
		p = [self convertPoint:p toView:nil];
		type = [cmd[@"mouse"] unsignedIntegerValue];
		ev = [NSEvent mouseEventWithType:type
			location:p
			modifierFlags:[cmd[@"modifiers"] unsignedIntegerValue]
			timestamp:0
			windowNumber:self.window.windowNumber
			context:nil
			eventNumber:0
			clickCount:1
			pressure:1];
		[self mouse:ev wheel:0];
	}else if(cmd[@"flags"]){
		ev = [NSEvent keyEventWithType:NSEventTypeFlagsChanged
			location:NSZeroPoint
			modifierFlags:[cmd[@"flags"] unsignedIntegerValue]
			timestamp:0
			windowNumber:self.window.windowNumber
			context:nil
			characters:@""
			charactersIgnoringModifiers:@""
			isARepeat:NO
			keyCode:0];
		[self mouse:ev wheel:0];
	}else if(cmd[@"resize"]){
		size = cmd[@"resize"];
		[self.window setContentSize:NSMakeSize([size[0] doubleValue], [size[1] doubleValue])];
	}else if(cmd[@"scale"]){
		self.testScale = [cmd[@"scale"] doubleValue];
		[self windowDidChangeBackingProperties:[NSNotification
			notificationWithName:NSWindowDidChangeBackingPropertiesNotification object:self.window]];
	}else if(cmd[@"prompt"]){
		injecting = 2;
		[self windowShouldClose:self.window];
	}else if(cmd[@"answer"])
		[self.closeAlert.buttons[[cmd[@"answer"] integerValue]-1000] performClick:nil];
	else if(cmd[@"close"])
		[self windowShouldClose:self.window];
	else if(cmd[@"quit"])
		[NSApp terminate:nil];
	injecting = 0;
	state = @{
		@"width": @(CGImageGetWidth(_guestImage)),
		@"height": @(CGImageGetHeight(_guestImage)),
	};
	if(cmd[@"geometry"])
		state = @{
			@"scale": @([self guestScale]),
			@"points": @[@(self.bounds.size.width), @(self.bounds.size.height)],
			@"pixels": @[@(CGImageGetWidth(_guestImage)), @(CGImageGetHeight(_guestImage))],
			@"warp": @[@(_lastWarp.x), @(_lastWarp.y)],
		};
	if(cmd[@"lifecycle"])
		state = @{
			@"closing": @(self.shuttingDown),
			@"confirming": @(self.confirmingClose),
			@"title": self.window.title,
			@"buttons": [self.closeAlert.buttons valueForKey:@"title"] ?: @[],
		};
	if(cmd[@"ime"]){
		NSRect box = [self preeditRect];
		state = @{
			@"marked": _preedit ?: @"",
			@"selection": @[@(_preselection.location), @(_preselection.length)],
			@"rect": @[@(box.origin.x), @(box.origin.y), @(box.size.width), @(box.size.height)],
			@"source": self.inputContext.selectedKeyboardInputSource ?: @"",
			@"sources": self.inputContext.keyboardInputSources ?: @[],
			@"active": @(NSApp.active),
			@"keyWindow": @(self.window.keyWindow),
			@"contextActive": @(NSTextInputContext.currentInputContext == self.inputContext),
#ifdef NINEVX_ACME_IME
			@"inline": @(_acmeIME.active),
			@"mouseStamp": @(_acmeIME.mouseStamp),
#endif
		};
	}
	[[NSJSONSerialization dataWithJSONObject:state options:0 error:NULL]
		writeToFile:[file stringByAppendingString:@".done"] atomically:YES];
}
#endif

- (void)tick:(NSTimer*)timer
{
	CGDataProviderRef provider;
	CGColorSpaceRef cs;
	CGImageRef image;
	NSBitmapImageRep *rep;
	NSImage *im;
	NSPoint p;
	NSPasteboard *pb;
	NSString *error;
	NSAlert *alert;
	NSEvent *wake;
	int done;

	(void)timer;
#ifdef NINEVX_UI_TEST
	[self testCommand];
#endif
	pthread_mutex_lock(&mutex);
	if(dirty){
		provider = CGDataProviderCreateWithCFData((__bridge CFDataRef)pixels);
		cs = CGColorSpaceCreateDeviceRGB();
		image = CGImageCreate(width, height, 8, 32, stride, cs,
			(CGBitmapInfo)kCGImageAlphaNoneSkipLast, provider,
			NULL, false, kCGRenderingIntentDefault);
		CGColorSpaceRelease(cs);
		CGDataProviderRelease(provider);
		if(_guestImage)
			CGImageRelease(_guestImage);
		_guestImage = image;
		dirty = 0;
		[self setNeedsDisplay:YES];
	}
	if(cursordirty){
		rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL
			pixelsWide:16
			pixelsHigh:16
			bitsPerSample:8
			samplesPerPixel:4
			hasAlpha:YES
			isPlanar:NO
			colorSpaceName:NSDeviceRGBColorSpace
			bytesPerRow:64
			bitsPerPixel:32];
		memcpy(rep.bitmapData, cursorpixels, sizeof cursorpixels);
		im = [[NSImage alloc] initWithSize:NSMakeSize(16, 16)];
		[im addRepresentation:rep];
		self.guestCursor = [[NSCursor alloc] initWithImage:im hotSpot:NSMakePoint(cursorx, cursory)];
		[self.window invalidateCursorRectsForView:self];
		cursordirty = 0;
	}
	if(warpdirty){
		p = [self guestToView:NSMakePoint(warpx, warpy)];
#ifdef NINEVX_UI_TEST
		_lastWarp = p;
#endif
		p = [self convertPoint:p toView:nil];
		p = [self.window convertPointToScreen:p];
#ifdef NINEVX_UI_TEST
		if(!getenv("NINEVX_UI_TEST"))
#endif
			CGWarpMouseCursorPosition(CGPointMake(p.x, NSScreen.screens[0].frame.size.height-p.y));
		warpdirty = 0;
	}
	pb = NSPasteboard.generalPasteboard;
	if(snarfwrite){
		[pb clearContents];
		[pb setString:snarf forType:NSPasteboardTypeString];
		snarfwrite = 0;
	}else
		snarf = [pb stringForType:NSPasteboardTypeString] ?: @"";
	done = finished;
	error = shutdownerror;
	shutdownerror = nil;
	pthread_mutex_unlock(&mutex);

	if(error){
		self.shuttingDown = NO;
		self.window.title = @"9vx — shutdown failed";
		fprintf(stderr, "9vx: shutdown failed: %s\n", error.UTF8String);
#ifdef NINEVX_UI_TEST
		if(!getenv("NINEVX_UI_TEST"))
#endif
		{
			alert = [[NSAlert alloc] init];
			alert.messageText = @"9vx has not shut down";
			alert.informativeText = [error stringByAppendingString:
				@"\nThe process has been kept alive; no forced exit was performed."];
			[alert beginSheetModalForWindow:self.window completionHandler:nil];
		}
	}
	if(done){
		[NSApp stop:nil];
		/* -stop: takes effect only after the next event. */
		wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
			location:NSZeroPoint
			modifierFlags:0
			timestamp:0
			windowNumber:0
			context:nil
			subtype:0
			data1:0
			data2:0];
		[NSApp postEvent:wake atStart:YES];
	}
}

@end

static void*
kernel(void *arg)
{
	Start *s;
	int status;

	s = arg;
	status = s->fn(s->argc, s->argv);
	pthread_mutex_lock(&mutex);
	result = status;
	finished = 1;
	pthread_mutex_unlock(&mutex);
	return NULL;
}

int
uimain(int argc, char **argv, int (*fn)(int, char**))
{
	NSWindow *w;
	NineView *v;
	NSMenu *menu, *appmenu;
	NSMenuItem *item;
	NSTimer *timer;
	NSWindowStyleMask style;
	Start start;
	pthread_t thread;
	int i;
#ifdef NINEVX_UI_TEST
	NSRunningApplication *previousApp = nil;
#endif

	@autoreleasepool {
		uienabled = 1;
		if(pipe(eventpipe))
			abort();
		for(i = 0; i < 2; i++)
			fcntl(eventpipe[i], F_SETFL, O_NONBLOCK);
		[NSApplication sharedApplication];
#ifdef NINEVX_UI_TEST
		if(getenv("NINEVX_UI_NATIVE"))
			previousApp = NSWorkspace.sharedWorkspace.frontmostApplication;
#endif
		[NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
		style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
			| NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
		w = [[NSWindow alloc] initWithContentRect:NSMakeRect(50, 50, 1024, 768)
			styleMask:style
			backing:NSBackingStoreBuffered
			defer:NO];
		w.title = @"9vx — rio";
		w.contentMinSize = NSMakeSize(320, 240);
		v = [[NineView alloc] initWithFrame:NSMakeRect(0, 0, 1024, 768)];
		w.contentView = v;
		w.delegate = v;
#ifdef NINEVX_UI_TEST
		if(getenv("NINEVX_UI_SCALE"))
			v.testScale = atof(getenv("NINEVX_UI_SCALE"));
#endif
		w.acceptsMouseMovedEvents = YES;
		NSApp.delegate = v;
		menu = [[NSMenu alloc] init];
		item = [[NSMenuItem alloc] init];
		[menu addItem:item];
		appmenu = [[NSMenu alloc] initWithTitle:@"9vx"];
		[appmenu addItemWithTitle:@"Quit 9vx" action:@selector(terminate:) keyEquivalent:@"q"];
		item.submenu = appmenu;
		NSApp.mainMenu = menu;
		[w makeFirstResponder:v];
#ifdef NINEVX_UI_TEST
		/*
		 * Render offscreen so window management and user input cannot
		 * race scripted gestures.  AppKit still lays out and draws the
		 * real view.
		 */
		if(getenv("NINEVX_UI_TEST") && !getenv("NINEVX_UI_NATIVE"))
			[w setContentSize:NSMakeSize(1024, 768)];
		else
#endif
		{
			[w makeKeyAndOrderFront:nil];
			[NSApp activateIgnoringOtherApps:YES];
		}
		uiinitialscale = (int)[v guestScale];
		[v windowDidResize:[NSNotification notificationWithName:NSWindowDidResizeNotification object:w]];
		timer = [NSTimer timerWithTimeInterval:1.0/60 target:v selector:@selector(tick:)
			userInfo:nil repeats:YES];
		[NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];
		start.argc = argc;
		start.argv = argv;
		start.fn = fn;
		if(pthread_create(&thread, NULL, kernel, &start))
			abort();
		[NSApp run];
		pthread_join(thread, NULL);
		[w orderOut:nil];
#ifdef NINEVX_UI_TEST
		[previousApp activateWithOptions:0];
#endif
		close(eventpipe[0]);
		close(eventpipe[1]);
		return result;
	}
}
