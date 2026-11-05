/*
 * Host descriptor transport.
 *
 * The original devcons owns #c and its queues.  Native
 * terminals retain POSIX editing and EOF, while Cocoa
 * input arrives through kbdputc.
 */

#include	"u.h"
#include	<poll.h>
#include	<termios.h>
#include	"lib.h"
#include	"mem.h"
#include	"dat.h"
#include	"fns.h"
#include	"error.h"
#include	"hostio.h"

extern Queue *kbdq;
extern void hvfwaitfd(int, int);

_Atomic unsigned hostfdcloses;
static QLock inputlock;
static int raw;
static struct termios terminal;

static long
hostwrite(Chan *c, void *buffer, long count, vlong offset)
{
	int fd;
	void *copy;
	long n;

	USED(offset);
	if(count < 0)
		error(Ebadarg);
	fd = c->dev;
	copy = smalloc(count);
	memmove(copy, buffer, count);
	if(waserror()){
		free(copy);
		nexterror();
	}
	n = HOSTIO(write(fd, copy, count));
	if(n < 0)
		error(Eio);
	poperror();
	free(copy);
	return n;
}

static void
hostclose(Chan *c)
{
	if(c->aux)
		hostfdcloses++;
}

long
hvfconsread(void *buf, long n)
{
	long r;

	if(!n)
		return 0;
	qlock(&inputlock);
	if(waserror()){
		qunlock(&inputlock);
		nexterror();
	}
	hvfwaitfd(0, POLLIN);
	r = read(0, buf, n);
	if(r < 0)
		error(Eio);
	poperror();
	qunlock(&inputlock);
	return r;
}

static long
hostread(Chan *c, void *buf, long n, vlong off)
{
	Chan *input;

	USED(c);
	USED(off);
	if(!conf.monitor)
		return hvfconsread(buf, n);
	input = namec("#c/cons", Aopen, OREAD, 0);
	if(waserror()){
		cclose(input);
		nexterror();
	}
	n = devtab[input->type]->read(input, buf, n, 0);
	poperror();
	cclose(input);
	return n;
}

void
hvfconsraw(int on)
{
	struct termios t;

	if(conf.monitor)
		return;
	if(on && !raw && isatty(0)){
		if(tcgetattr(0, &terminal))
			error(Eio);
		t = terminal;
		cfmakeraw(&t);
		if(tcsetattr(0, TCSANOW, &t))
			error(Eio);
		raw = 1;
	}else if(!on)
		restoretty();
}

void
restoretty(void)
{
	if(raw)
		tcsetattr(0, TCSANOW, &terminal);
	raw = 0;
}

void
hvfuartputs(char *buf, int n, int usewrite)
{
	Chan output = {.dev = 1};
	long wrote;

	if(!usewrite){
		iprint("%.*s", n, buf);
		return;
	}
	while(n > 0){
		wrote = hostwrite(&output, buf, n, 0);
		if(wrote <= 0)
			error(Eio);
		buf += wrote;
		n -= wrote;
	}
}

void
uartecho(char *buf, int n)
{
	USED(buf);
	USED(n);
}

static Chan*
hostattach(char *s)
{
	USED(s);
	error(Eperm);
	return nil;
}

static Dirtab hostfds[] = {
	".",		{3, 0, QTDIR},	0,	DMDIR|0555,
	"stdin",	{0, 0, 0},	0,	0444,
	"stdout",	{1, 0, 0},	0,	0222,
	"stderr",	{2, 0, 0},	0,	0222,
};

static int
hoststat(Chan *c, uchar *buf, int n)
{
	return devstat(c, buf, n, hostfds, nelem(hostfds), devgen);
}

static Walkqid*
hostwalk(Chan *c, Chan *nc, char **s, int n)
{
	return devwalk(c, nc, s, n, hostfds, nelem(hostfds), devgen);
}

static Chan*
hostopen(Chan *c, int mode)
{
	return devopen(c, mode, hostfds, nelem(hostfds), devgen);
}

Dev hostfddevtab = {
	'H',
	"hostfd",

	devreset,
	devinit,
	devshutdown,
	hostattach,
	hostwalk,
	hoststat,
	hostopen,
	devcreate,
	hostclose,
	hostread,
	devbread,
	hostwrite,
	devbwrite,
	devremove,
	devwstat,
};
