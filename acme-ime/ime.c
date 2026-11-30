/* Experimental 9vx preedit display. No temporary edits enter File or Undo. */
#include <u.h>
#include <libc.h>
#include <draw.h>
#include <thread.h>
#include <cursor.h>
#include <mouse.h>
#include <keyboard.h>
#include <frame.h>
#include <fcall.h>
#include <plumb.h>
#include "dat.h"
#include "fns.h"

char *imedir;
Channel *cime;
static Text *pending;
static uint pendingseq, pendingnc, pendingq0, pendingq1;
static int requestfd;

static void
publish(char *name, char *value)
{
	char *path;
	int fd;

	path = smprint("%s/%s", imedir, name);
	fd = create(path, OWRITE, 0600);
	free(path);
	if(fd >= 0){
		write(fd, value, strlen(value));
		close(fd);
	}
}

void
imefocus(void)
{
	Text *t;
	char buf[160];

	if(imedir == nil)
		return;
	t = rowwhich(&row, mouse->xy);
	if(mouse->buttons || t == nil || t->what != Body || t->w->isdir
	|| !ptinrect(mouse->xy, t->r) || t->w->nopen[QWevent])
		snprint(buf, sizeof buf, "%lud 0 0 0\n", mouse->msec);
	else
		snprint(buf, sizeof buf, "%lud %d %ud %ud\n", mouse->msec, t->w->id, t->q0, t->q1);
	publish("focus", buf);
}

void
imecancel(Text *t)
{
	Text *old;

	if(pending == nil || (t != nil && t != pending))
		return;
	old = pending;
	pending = nil;
	/* Rebuild the real frame; neither its text nor its selection was changed. */
	textresize(old, old->all, TRUE);
}

void
imeinvalidate(File *f)
{
	if(pending && pending->file == f)
		imecancel(nil);
}

void
imeselect(Text *t, uint q0, uint q1)
{
	if(pending == t && (q0 != pendingq0 || q1 != pendingq1))
		imecancel(t);
}

static Rectangle
paint(Text *t, Rune *r, int nr, uint s0, uint sn)
{
	Frame f;
	Rune *text;
	uint before, after, i;
	Point a, b, caret;

	before = t->q0-t->org;
	after = min(t->file->nc-t->q1, t->nchars+4096);
	text = runemalloc(before+nr+after);
	bufread(t->file, t->org, text, before);
	runemove(text+before, r, nr);
	bufread(t->file, t->q1, text+before+nr, after);
	memset(&f, 0, sizeof f);
	frinit(&f, t->r, t->font, t->b, t->cols);
	f.maxtab = t->maxtab;
	draw(t->b, t->r, t->cols[BACK], nil, ZP);
	frinsert(&f, text, text+before+nr+after, 0);
	s0 = min(s0, nr);
	sn = min(sn, nr-s0);
	frdrawsel(&f, frptofchar(&f, before+s0), before+s0, before+s0+sn, 1);
	for(i=before; i<before+nr && i<f.nchars; i++){
		a = frptofchar(&f, i);
		b = frptofchar(&f, i+1);
		if(a.y != b.y)
			b.x = f.r.max.x;
		draw(t->b, Rect(a.x, a.y+f.font->height-1, b.x, a.y+f.font->height), t->cols[TEXT], nil, ZP);
	}
	caret = frptofchar(&f, min(f.nchars, before+s0+sn));
	frclear(&f, 1);
	free(text);
	return Rect(caret.x, caret.y, caret.x+1, caret.y+t->font->height);
}

void
imerequest(char *line)
{
	char *v[9], reply[160], *bytes;
	int n, nr, nb, ok;
	uint stamp, id, q0, q1;
	ulong serial;
	Text *t;
	Rune *r;
	Rectangle rect;

	if(tokenize(line, v, nelem(v)) != nelem(v)){
		free(line);
		return;
	}
	serial = strtoul(v[0], nil, 10);
	stamp = strtoul(v[2], nil, 10);
	id = strtoul(v[3], nil, 10);
	q0 = strtoul(v[4], nil, 10);
	q1 = strtoul(v[5], nil, 10);
	ok = 0;
	rect = Rect(0, 0, 0, 0);
	qlock(&row);
	/* Cancellation must also work after the target was moved or closed. */
	if(v[1][0] == 'x'){
		imecancel(nil);
		ok = 1;
		goto Done;
	}
	t = rowwhich(&row, mouse->xy);
	if(t == nil || t->what != Body || t->w->id != id || t->w->isdir
	|| t->w->nopen[QWevent] || mouse->buttons || mouse->msec != stamp)
		goto Done;
	winlock(t->w, 'I');
	if(t->q0 != q0 || t->q1 != q1)
		goto Unlock;
	if(v[1][0] != 'b' && pending != t)
		goto Unlock;
	if(pending && (pending != t || pendingseq != t->file->seq || pendingnc != t->file->nc)){
		imecancel(nil);
		goto Unlock;
	}
	n = strlen(v[8]);
	bytes = emalloc(n+1);
	n = strcmp(v[8], "-") == 0 ? 0 : dec64((uchar*)bytes, n, v[8], n);
	if(n < 0){
		free(bytes);
		goto Unlock;
	}
	r = runemalloc(n+1);
	cvttorunes(bytes, n, r, &nb, &nr, nil);
	free(bytes);
	if(v[1][0] == 'b' || v[1][0] == 'm'){
		if(pending == nil){
			wincommit(t->w, t);
			textshow(t, q0, q1, TRUE);
			pending = t;
			pendingseq = t->file->seq;
			pendingnc = t->file->nc;
			pendingq0 = q0;
			pendingq1 = q1;
		}
		rect = paint(t, r, nr, strtoul(v[6], nil, 10), strtoul(v[7], nil, 10));
		ok = 1;
	}else if(v[1][0] == 'c' && pending == t && pendingq0 == q0 && pendingq1 == q1){
		imecancel(t);
		/* A replacement, including all committed runes, is one undo group. */
		seq++;
		filemark(t->file);
		textdelete(t, q0, q1, TRUE);
		textinsert(t, q0, r, nr, TRUE);
		textsetselect(t, q0+nr, q0+nr);
		textshow(t, q0+nr, q0+nr, TRUE);
		winsettag(t->w);
		ok = 1;
	}
	free(r);
Unlock:
	winunlock(t->w);
Done:
	if(!ok)
		imecancel(nil);
	imefocus();
	flushimage(display, 1);
	qunlock(&row);
	snprint(reply, sizeof reply, "%lud %d %d %d %d %d\n", serial, ok,
		rect.min.x, rect.min.y, Dx(rect), Dy(rect));
	publish("reply", reply);
	free(line);
}

static void
reader(void*)
{
	char buf[32768], c;
	int n;

	n = 0;
	for(;;){
		if(read(requestfd, &c, 1) != 1){
			sleep(5);
			continue;
		}
		if(c == '\n'){
			buf[n] = 0;
			sendp(cime, estrdup(buf));
			n = 0;
		}else if(n < sizeof buf-1)
			buf[n++] = c;
	}
}

void
imeinit(void)
{
	char *path;

	if(imedir == nil)
		return;
	path = smprint("%s/request", imedir);
	requestfd = open(path, OREAD);
	free(path);
	if(requestfd < 0)
		sysfatal("IME request stream: %r");
	cime = chancreate(sizeof(char*), 0);
	proccreate(reader, nil, 64*1024);
}
