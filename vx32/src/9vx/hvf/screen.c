/*
 * Software screen for the original draw device,
 * presented in a Cocoa window by ui.m.
 */

#include	"u.h"
#include	"lib.h"
#include	"mem.h"
#include	"dat.h"
#include	"fns.h"
#define	Image	IMAGE
#include	"draw.h"
#include	"memdraw.h"
#include	"cursor.h"
#include	"screen.h"
#include	"ui.h"

static Memimage *framebuffer;
static Rendez resized;
static int pendingwidth;
static int pendingheight;
static int stopping;

/*
 * Each image owns a reference, including the native screen.
 * Old draw clients may keep their image after resize;
 * never give them a borrowed pixel buffer.
 */
static Memimage*
shareimage(Memimage *m)
{
	Memimage *copy;

	copy = allocmemimaged(m->r, m->chan, m->data, nil);
	if(copy)
		m->data->ref++;
	return copy;
}

Memimage*
hvfattachscreen(void)
{
	return shareimage(framebuffer);
}

void
screenresize(int width, int height)
{
	pendingwidth = width;
	pendingheight = height;
	wakeup(&resized);
}

void
screenstop(void)
{
	stopping = 1;
	wakeup(&resized);
}

static int
resizepending(void *unused)
{
	USED(unused);
	return stopping || pendingwidth != 0;
}

static void
resizeproc(void *unused)
{
	int w, h, result;
	Memimage *m, *copy, *old;

	USED(unused);
	/*
	 * Framebuffer lifetime, mouse input and draw calls share cpu0.
	 * Keep this platform kproc there; general I/O kprocs use host
	 * threads.
	 */
	procwired(up, 0);
	sched();
	for(;;){
		sleep(&resized, resizepending, nil);
		if(stopping)
			pexit(nil, 1);
		w = pendingwidth;
		h = pendingheight;
		pendingwidth = 0;
		if(w <= 0 || h <= 0 || (w == Dx(framebuffer->r) && h == Dy(framebuffer->r)))
			continue;
		m = allocmemimage(Rect(0, 0, w, h), XBGR32);
		if(m == nil)
			continue;
		memfillcolor(m, 0x777777ff);
		copy = shareimage(m);
		if(copy == nil){
			freememimage(m);
			continue;
		}
		result = drawreplacescreenimage(copy);
		if(result < 0){
			freememimage(m);
			continue;
		}
		if(result == 0)
			freememimage(copy);
		old = framebuffer;
		framebuffer = m;
		mouserect = m->r;
		freememimage(old);
		flushmemscreen(mouserect);
	}
}

void
screeninit(void)
{
	_memimageinit();
	framebuffer = allocmemimage(Rect(0, 0, 1024, 768), XBGR32);
	if(framebuffer == nil)
		panic("framebuffer allocation");
	mouserect = framebuffer->r;
	memfillcolor(framebuffer, 0x777777ff);
	flushmemscreen(mouserect);
	kproc("screenresize", resizeproc, nil);
}

uchar*
attachscreen(Rectangle *r, ulong *chan, int *depth, int *width, int *soft, void **x)
{
	if(framebuffer == nil)
		return nil;
	*r = framebuffer->r;
	*chan = framebuffer->chan;
	*depth = 32;
	*width = framebuffer->width;
	*soft = 1;
	*x = nil;
	return framebuffer->data->bdata;
}

void
flushmemscreen(Rectangle r)
{
	if(framebuffer && rectclip(&r, framebuffer->r))
		uipresent(framebuffer->data->bdata, Dx(framebuffer->r), Dy(framebuffer->r),
			framebuffer->width*4);
}

void
setcursor(struct Cursor *c)
{
	uicursor(c->clr, c->set, -c->offset.x, -c->offset.y);
}

void
setmouse(Point p)
{
	uiwarp(p.x, p.y);
}

char*
getsnarf(void)
{
	return uisnarf();
}

void
putsnarf(char *s)
{
	uiputsnarf(s);
}

void
getcolor(ulong p, ulong *r, ulong *g, ulong *b)
{
	USED(p);
	*r = *g = *b = 0;
}

int
setcolor(ulong p, ulong r, ulong g, ulong b)
{
	USED(p);
	USED(r);
	USED(g);
	USED(b);
	return 0;
}

int
hwdraw(Memdrawparam *p)
{
	USED(p);
	return 0;
}

/*
 * There is no graphical kernel console beneath rio; keep its last frame.
 */
void
termredraw(void)
{
	flushmemscreen(mouserect);
}
