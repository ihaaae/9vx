/*
 * Native hosted platform for the original 9vx portable kernel.
 *
 * proc.c owns scheduling, wait queues and exit;
 * page.c and segment.c own memory.  There is no vx32
 * execution and no host pthread per guest process.
 */

#include	"u.h"
#include	<sys/mman.h>
#include	<poll.h>
#include	<signal.h>
#include	<pthread.h>
#include	<sched.h>
#include	<pwd.h>
#include	<copyfile.h>
#include	"lib.h"
#include	"mem.h"
#include	"dat.h"
#include	"fns.h"
#include	"error.h"
#include	"kernel.h"
#include	"ui.h"
#include	"hostio.h"
#include	"sd.h"
#include	"ureg.h"
#include	"conf.h"
#include	<libkern/OSCacheControl.h>
#include	"sys.h"

enum {
	Maxproc = 2000,
	UserSize = NinevxUserTop,

	/* 9front ARM64 Tos: pid and clock follow the profiling words. */
	Tossize = 72,
	Tospid = 64,
	Tosclock = 68,
};

typedef struct Mapping Mapping;
typedef struct Space Space;
typedef struct Fdwait Fdwait;
typedef struct Hostwork Hostwork;
typedef struct Semwait Semwait;

struct Mapping
{
	Mapping	*next;
	ulong	va;
	ulong	pa;
	int	exec;
};

struct Space
{
	Mapping	*pages;
	NinevxJob	*job;
	int	owned;
};

struct Fdwait
{
	Fdwait	*next;
	Rendez	ready;
	struct pollfd	fd;
};

extern long	syspwrite(uint32*);
extern long	sysexits(uint32*);
extern void	_ready(Proc*);
extern Proc*	_runproc(void);
extern void	hvfschedstop(void);
extern void	kprocdevstop(void);
extern void	kprocdevfree(void);
extern void	timersstop(void);
extern int	kprocdevcount(void);
extern void	loopflush(void);
extern void	loopdev(char*, int);
extern long	bindmount(int, int, int, char*, char*, ulong, char*);
extern void	screeninit(void);
extern void	screenstop(void);
extern void	screenresize(int, int);
extern void	mousetrack(int, int, int, int);
extern _Atomic unsigned	hostfdcloses;
extern Queue	*kbdq;
extern char	*sysname;
extern char	*configfile;

static unsigned nproc = NinevxProcesses;
static unsigned physsize = NinevxMemory;
static Space spaces[Maxproc];
static Space *mapped;
static Mach machine;
static Proc *bootproc;
static __thread Mach *localmach;
static pthread_t machthreads[MAXMACH];
static uchar *physical;
static int pagefd;
static int finished;
static int failed;
static int bootmode;
static int halting;
static int shutdownpending;
static unsigned waits;
static unsigned switches;
static _Atomic unsigned releases;
static _Atomic unsigned created;
static jmp_buf stopped;
static NinevxJob *jobs;
static unsigned njobs;
static Rendez reapready;
static int signalpipe[2];
static ulong foreground;
static Fdwait *fdwaits;
static void (*mappage)(void*, uint64_t, int);
static void (*unmappage)(uint64_t);

Conf conf;
Image swapimage;
int traceprocs;
int tracekdev;
int tracesyscalls;
char *eve = "glenda";
char *canopen = "/";
char *hvfroot;

static void userstart(void);

/*
 * A scheduled kernel context can resume on another pthread.
 * Do not retain the old thread's TLS address across sched(),
 * including within this file.
 */
__attribute__((noinline)) Mach*
getmach(void)
{
	return localmach;
}

void
setmach(Mach *mp)
{
	localmach = mp;
}

int
hvfoncpu0(Proc *p)
{
	return !p->kp || p->wired == &machine;
}

static void*
machstart(void *arg)
{
	setmach(arg);
	schedinit();
	return nil;
}

void
newmach(void)
{
	unsigned n;
	Mach *mp;
	int e;

	n = conf.nmach;
	if(n >= MAXMACH)
		panic("out of kernel execution threads");
	mp = smalloc(sizeof *mp);
	mp->machno = n;
	mp->new = 1;
	mp->perf.period = 1;
	machp[n] = mp;
	conf.nmach++;
	active.machs |= 1UL<<n;
	e = pthread_create(&machthreads[n], nil, machstart, mp);
	if(e)
		panic("kernel pthread_create: %s", strerror(e));
}

static Space*
space(Proc *p)
{
	return &spaces[p - proctab(0)];
}

int
isuaddr(void *p)
{
	return up && (uintptr)p >= (uintptr)up->pmmu.uzero &&
		(uintptr)p-(uintptr)up->pmmu.uzero < UserSize;
}

/*
 * execregs installs a fresh VX CPU context, including FP/SIMD.
 */
void
procsetup(Proc *p)
{
	p->fpstate = FPinit;
}

/*
 * A host kernel stack is not a guest ARM64 Ureg.
 * Do not expose host addresses.
 */
void
setkernur(Ureg *ur, Proc *p)
{
	USED(ur);
	USED(p);
	error(Enoreg);
}

void
setregisters(Ureg *ur, char *dst, char *src, int n)
{
	Ureg next;

	next = *ur;
	memmove((char*)&next + (dst-(char*)ur), src, n);
	if(next.pc >= UserSize || (next.pc & 3) || next.sp >= UserSize || (next.sp & 15))
		error(Ebadarg);
	/* Debuggers may change condition flags, never EL or interrupt masks. */
	next.psr = (ur->psr & ~0xf0000000ULL) | (next.psr & 0xf0000000ULL);
	next.type = ur->type;
	*ur = next;
}

void
ninevxdebug(vxarmcpu *cpu)
{
	Ureg ur;

	_Static_assert(sizeof(Ureg) == 35*8, "9front ARM64 Ureg");
	_Static_assert(sizeof(FPsave) == 32*16+8, "9front ARM64 FPsave");
	memmove(ur.r, cpu->reg, sizeof ur.r);
	ur.sp = cpu->sp;
	ur.pc = cpu->pc;
	ur.psr = cpu->psr;
	ur.type = cpu->traperr;
	memmove(up->fpsave.regs, cpu->simd, sizeof cpu->simd);
	up->fpsave.control = cpu->fpcr;
	up->fpsave.status = cpu->fpsr;
	up->dbgreg = &ur;
	if(up->procctl)
		procctl(up);
	memmove(cpu->reg, ur.r, sizeof ur.r);
	cpu->sp = ur.sp;
	cpu->pc = ur.pc;
	cpu->psr = ur.psr;
	memmove(cpu->simd, up->fpsave.regs, sizeof cpu->simd);
	cpu->fpcr = up->fpsave.control;
	cpu->fpsr = up->fpsave.status;
	up->dbgreg = nil;
}

/*
 * coherence(): kernel worker threads run in parallel with cpu0.
 */
static void
barrier(void)
{
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
}

ulong
dbgpc(Proc *p)
{
	return p->pc;
}

void
procrestore(Proc *p)
{
	USED(p);
}

/*
 * VX returns the complete CPU state before the kernel can schedule.
 */
void
procsave(Proc *p)
{
	USED(p);
}

void
vxnewproc(Proc *p)
{
	memset(space(p), 0, sizeof(Space));
	created++;
}

static void
kernelstart(void)
{
	spllo();
	up->kpfun(up->kparg);
	pexit(nil, 1);
	abort();
}

void
kprocchild(Proc *p, void (*fn)(void*), void *arg)
{
	p->kpfun = fn;
	p->kparg = arg;
	labelinit(&p->sched, (ulong)kernelstart, (ulong)p->kstack+KSTACK);
}

static void
interrupt(int sig)
{
	int saved;
	char byte;

	saved = errno;
	byte = sig;
	(void)write(signalpipe[1], &byte, 1);
	errno = saved;
}

/*
 * Host-only fallback for console output and filesystem attach,
 * which are not dispatched through kprocdev.  Filesystem Dev
 * callbacks use kprocs.  Each concurrent caller leases one
 * reusable worker until it has finished, even when a note
 * interrupts the wait.  No stack or buffer outlives its owner.
 */
struct Hostwork
{
	Hostwork	*next;
	pthread_t	thread;
	pthread_mutex_t	lock;
	pthread_cond_t	changed;
	void	(^call)(void);
	Rendez	ready;
	int	done;
	int	busy;
	int	cancelled;
	int	stop;
};

static Hostwork *hostworkers;
static int hostpipe[2];

static void
hostinterrupt(int sig)
{
	USED(sig);
}

static int
hostdone(void *arg)
{
	return __atomic_load_n(&((Hostwork*)arg)->done, __ATOMIC_ACQUIRE);
}

static void*
hostworker(void *arg)
{
	Hostwork *w;
	sigset_t signals;
	void (^call)(void);

	w = arg;
	sigemptyset(&signals);
	sigaddset(&signals, SIGUSR2);
	pthread_sigmask(SIG_UNBLOCK, &signals, nil);
	pthread_mutex_lock(&w->lock);
	for(;;){
		while(!w->call && !w->stop)
			pthread_cond_wait(&w->changed, &w->lock);
		if(w->stop)
			break;
		call = w->call;
		pthread_mutex_unlock(&w->lock);
		call();
		pthread_mutex_lock(&w->lock);
		w->call = nil;
		__atomic_store_n(&w->done, 1, __ATOMIC_RELEASE);
		/* A full nonblocking pipe already guarantees an owner wakeup. */
		(void)write(hostpipe[1], "i", 1);
	}
	pthread_mutex_unlock(&w->lock);
	return nil;
}

void
hvfhostcall(void (^work)(void))
{
	Hostwork *w;
	int e;

	/* kprocdev already moved the complete device callback off cpu0. */
	if(getmach()->machno != 0){
		work();
		return;
	}
	for(w = hostworkers; w && w->busy; w = w->next)
		;
	if(w == nil){
		w = smalloc(sizeof *w);
		pthread_mutex_init(&w->lock, nil);
		pthread_cond_init(&w->changed, nil);
		e = pthread_create(&w->thread, nil, hostworker, w);
		if(e){
			pthread_cond_destroy(&w->changed);
			pthread_mutex_destroy(&w->lock);
			free(w);
			error(strerror(e));
		}
		w->next = hostworkers;
		hostworkers = w;
	}
	w->busy = 1;
	w->cancelled = 0;
	pthread_mutex_lock(&w->lock);
	__atomic_store_n(&w->done, 0, __ATOMIC_RELEASE);
	w->call = work;
	pthread_cond_signal(&w->changed);
	pthread_mutex_unlock(&w->lock);
	while(waserror()){
		w->cancelled = 1;
		pthread_kill(w->thread, SIGUSR2);
	}
	while(!hostdone(w))
		sleep(&w->ready, hostdone, w);
	poperror();
	w->busy = 0;
	/*
	 * As in kprocdev, finish the call before delivering the pending
	 * note.  Preserve successful results (especially newly opened
	 * descriptors).
	 */
}

static int
hostevents(void)
{
	char bytes[256];
	int timeout;
	Hostwork *w;

	while(read(hostpipe[0], bytes, sizeof bytes) > 0)
		;
	timeout = -1;
	for(w = hostworkers; w; w = w->next){
		if(!w->busy)
			continue;
		if(hostdone(w))
			wakeup(&w->ready);
		else if(w->cancelled){
			/* Retry to cover a note arriving just before the host call. */
			pthread_kill(w->thread, SIGUSR2);
			timeout = 10;
		}
	}
	return timeout;
}

static void
hoststop(void)
{
	Hostwork *w;

	while(hostworkers){
		w = hostworkers;
		if(w->busy)
			panic("live host I/O at shutdown");
		pthread_mutex_lock(&w->lock);
		w->stop = 1;
		pthread_cond_signal(&w->changed);
		pthread_mutex_unlock(&w->lock);
		pthread_join(w->thread, nil);
		pthread_cond_destroy(&w->changed);
		pthread_mutex_destroy(&w->lock);
		hostworkers = w->next;
		free(w);
	}
	close(hostpipe[0]);
	close(hostpipe[1]);
}

static int
fdready(void *arg)
{
	Fdwait *w;

	w = arg;
	return poll(&w->fd, 1, 0) != 0;
}

/*
 * Called on the owner thread.  A note unwinds the waiter before
 * the socket's channel can close, so no stale fd or stack pointer
 * survives cancellation.
 */
void
hvfwaitfd(int fd, int events)
{
	Fdwait w = {.next = fdwaits, .fd = {.fd = fd, .events = events}};
	Fdwait **p;
	int interrupted;

	fdwaits = &w;
	interrupted = waserror();
	if(!interrupted)
		sleep(&w.ready, fdready, &w);
	for(p = &fdwaits; *p != &w; p = &(*p)->next)
		;
	*p = w.next;
	if(interrupted)
		nexterror();
	poperror();
}

static void
shutdownproc(void *unused)
{
	Chan *volatile c;
	char reply[2];

	USED(unused);
	c = nil;
	procwired(up, 0);
	sched();
	if(waserror()){
		if(c)
			cclose(c);
		uishutdownerror(up->errstr);
		shutdownpending = 0;
		return;
	}
	if(bootmode){
		c = namec("#s/power", Aopen, ORDWR, 0);
		if(devtab[c->type]->write(c, "h", 1, 0) != 1
		|| devtab[c->type]->read(c, reply, sizeof reply, 0) != sizeof reply
		|| memcmp(reply, "ok", 2))
			error("guest shutdown did not complete");
		cclose(c);
		c = nil;
	}
	loopflush();
	poperror();
	fprintf(stderr, "9vx: guest shutdown acknowledged; writable images synced\n");
	halting = 1;
}

static int
events(void)
{
	ulong now;
	int timeout, interrupted;
	Fdwait *w;
	UiEvent e;
	char buf[64];
	unsigned i;
	Proc *p;

	now = msec();
	timeout = hostevents();
	for(w = fdwaits; w; w = w->next)
		if(fdready(w))
			wakeup(&w->ready);
	if(uienabled){
		while(uievent(&e)){
			switch(e.kind){
			case UiMouse:
				mousetrack(e.x, e.y, e.buttons, e.msec ? e.msec : now);
				break;
			case UiKey:
				kbdputc(kbdq, e.rune);
				break;
			case UiResize:
				screenresize(e.x, e.y);
				break;
			case UiClose:
				if(!shutdownpending && !halting){
					shutdownpending = 1;
					kproc("shutdown", shutdownproc, nil);
				}
				break;
			}
		}
	}
	interrupted = read(signalpipe[0], buf, sizeof buf) > 0;
	for(i = 0; i < nproc; i++){
		p = proctab(i);
		if(!p->pid || !space(p)->job)
			continue;
		if(halting && p->procctl != Proc_exitme){
			p->procctl = Proc_exitme;
			postnote(p, 1, "shutdown", NUser);
		}
		if(interrupted && p->noteid == foreground)
			postnote(p, 1, "interrupt", NUser);
	}
	return timeout;
}

/*
 * Readiness-driven host transport shares the owner poller with Cocoa.
 */
static void
pollinput(int timeout)
{
	int due, n;
	Fdwait *w;
	struct pollfd fd[Maxproc+3] = {
		{.fd = signalpipe[0], .events = POLLIN},
		{.fd = uienabled ? uieventfd() : -1, .events = POLLIN},
		{.fd = hostpipe[0], .events = POLLIN},
	};

	due = events();
	if(anyready())
		timeout = 0;
	if(finished && releases == created)
		timeout = 0;
	if(due >= 0 && (timeout < 0 || due < timeout))
		timeout = due;
	n = 3;
	for(w = fdwaits; w; w = w->next)
		fd[n++] = w->fd;
	(void)poll(fd, n, timeout);
	events();
}

void
ninevxyield(void)
{
	pollinput(0);
	machine.readied = nil;
	sched();
}

void
hvfwake(void)
{
	(void)write(hostpipe[1], "k", 1);
}

void
hvfidle(void)
{
	if(finished && bootproc->state == Dead){
		/*
		 * pexit may itself close host channels.  Stop servers only
		 * after the supervisor's namespace and channels have been
		 * released.
		 */
		if(finished == 1){
			timersstop();
			kprocdevstop();
			finished = 2;
		}
		if(releases == created)
			longjmp(stopped, 1);
	}
	pollinput(-1);
}

/*
 * No swapping yet: never silently emulate success.
 */
int
swapfull(void)
{
	return 0;
}

int
swapcount(ulong addr)
{
	USED(addr);
	panic("swap not enabled");
	return 0;
}

void
putswap(Page *p)
{
	USED(p);
	panic("swap not enabled");
}

void
dupswap(Page *p)
{
	USED(p);
	panic("swap not enabled");
}

void
kickpager(void)
{
	panic("page pool exhausted; pager not enabled");
}

void
edfstop(Proc *p)
{
	if(p->edf)
		panic("EDF not enabled");
}

KMap*
kmap(Page *p)
{
	return (KMap*)(physical + p->pa);
}

void
kunmap(KMap *k)
{
	USED(k);
}

static void
unmapcurrent(void)
{
	Mapping *p;

	if(mapped)
		for(p = mapped->pages; p; p = p->next)
			unmappage(p->va);
	mapped = nil;
}

void
mmuswitch(Proc *p)
{
	Mapping *q;

	if(getmach()->machno != 0){
		if(!p->kp || space(p)->job)
			panic("user process on kernel worker");
		return;
	}
	/*
	 * A timer yield often selects the same process.  Reinstalling
	 * thousands of unchanged HVF mappings then can cost more than
	 * the whole quantum.
	 */
	if(mapped != space(p) || p->newtlb){
		unmapcurrent();
		if(p->newtlb){
			flushmmu();
			p->newtlb = 0;
		}
		mapped = space(p);
		for(q = mapped->pages; q; q = q->next)
			mappage(p->pmmu.uzero + q->va, q->va, q->exec);
	}
	switches++;
}

void
mmurelease(Proc *p)
{
	Space *s;
	Mapping *q;

	s = space(p);
	if(getmach()->machno == 0 && mapped == s)
		unmapcurrent();
	while(s->pages){
		q = s->pages;
		s->pages = q->next;
		free(q);
	}
	if(p->pmmu.uzero)
		munmap(p->pmmu.uzero, UserSize);
	p->pmmu.uzero = nil;
	if(s->owned){
		free(s->job->arg);
		free(s->job);
	}
	s->job = nil;
	releases++;
	wakeup(&reapready);
	if(p->kp)
		hvfwake();
}

void
flushmmu(void)
{
	Space *s;
	Mapping *q;

	s = space(up);
	if(mapped == s)
		unmapcurrent();
	while(s->pages){
		q = s->pages;
		s->pages = q->next;
		free(q);
	}
	if(up->pmmu.uzero && mmap(up->pmmu.uzero, UserSize, PROT_NONE,
	    MAP_PRIVATE|MAP_ANON|MAP_FIXED, -1, 0) != up->pmmu.uzero)
		panic("reset user aliases");
	mapped = s;
}

void
ninevxreset(void)
{
	int i;

	flushmmu();
	for(i = 0; i < NSEG; i++){
		if(i > BSEG && up->seg[i] && !(up->seg[i]->type & SG_CEXEC))
			continue;
		putseg(up->seg[i]);
		up->seg[i] = nil;
	}
}

int
ninevxexecoverlap(uint64_t base, uint64_t size)
{
	int i;
	Segment *s;

	for(i = BSEG+1; i < NSEG; i++){
		s = up->seg[i];
		if(s && !(s->type & SG_CEXEC) && base < s->top && base+size > s->base)
			return 1;
	}
	return 0;
}

void
forkchild(Proc *p, Ureg *ureg)
{
	NinevxJob *parent, *child;

	USED(ureg);
	parent = space(up)->job;
	child = smalloc(sizeof *child);
	*child = *parent;
	child->arg = parent->clone(parent->arg);
	child->status = 0;
	space(p)->job = child;
	space(p)->owned = 1;
	p->pmmu.uzero = mmap(nil, UserSize, PROT_NONE, MAP_PRIVATE|MAP_ANON, -1, 0);
	if(p->pmmu.uzero == MAP_FAILED)
		panic("fork aliases");
	labelinit(&p->sched, (ulong)userstart, (ulong)p->kstack+KSTACK);
}

void
ninevxregion(uint64_t base, uint64_t size, int executable)
{
	int slot, type;
	Segment *s;

	if(!size || base % BY2PG || size % BY2PG || base >= UserSize || size > UserSize-base)
		panic("invalid loader region");
	for(slot = 0; slot < NSEG; slot++){
		s = up->seg[slot];
		if(s && base < s->top && base + size > s->base)
			panic("overlapping regions");
	}
	if(executable)
		slot = TSEG;
	else if(base == NinevxStackBase)
		slot = SSEG;
	else
		slot = BSEG;
	if(up->seg[slot])
		panic("duplicate image segment");
	if(!up->pmmu.uzero){
		up->pmmu.uzero = mmap(nil, UserSize, PROT_NONE, MAP_PRIVATE|MAP_ANON, -1, 0);
		if(up->pmmu.uzero == MAP_FAILED)
			panic("reserve user aliases");
	}
	type = slot == SSEG ? SG_STACK : SG_BSS;
	if(executable)
		type |= SG_RONLY;
	up->seg[slot] = newseg(type, base, size/BY2PG);
}

void
putmmu(ulong va, ulong mmuphys, Page *page)
{
	Mapping *q;
	Segment *s;
	void *alias;

	USED(mmuphys);
	for(q = space(up)->pages; q; q = q->next)
		if(q->va == va)
			break;
	if(q && q->pa == page->pa)
		return;
	if(q)
		unmappage(va);
	else{
		q = smalloc(sizeof *q);
		q->next = space(up)->pages;
		space(up)->pages = q;
	}
	q->va = va;
	q->pa = page->pa;
	s = seg(up, va, 0);
	q->exec = (s->type & SG_RONLY) ? 1 : 2 | (s->flushme ? 1 : 0);
	alias = up->pmmu.uzero + va;
	if(mmap(alias, BY2PG, PROT_READ|PROT_WRITE, MAP_SHARED|MAP_FIXED, pagefd, page->pa) != alias)
		panic("map physical page alias");
	if(q->exec & 1)
		sys_icache_invalidate(alias, BY2PG);
	mappage(alias, va, q->exec);
}

int
ninevxfault(uint64_t address, int writing, int executing)
{
	Segment *s;

	if(address >= UserSize)
		return -1;
	s = seg(up, address, 0);
	if(!s || (executing && !(s->type & SG_RONLY) && !s->flushme))
		return -1;
	return fault(address, !writing);
}

void*
ninevxpointer(uint64_t address, uint64_t n)
{
	uint64_t a;
	ulong va;
	Segment *s;

	if(address >= UserSize || n > UserSize-address || !seg(up, address, 0))
		return nil;
	/* A valid buffer may span adjacent data/BSS segments, but never a hole. */
	for(a = address; a < address+n; a = s->top){
		s = seg(up, a, 0);
		if(s == nil)
			return nil;
	}
	for(va = PPN(address); va < address+n; va += BY2PG)
		if(fault(va, 1))
			return nil;
	return up->pmmu.uzero + address;
}

void*
uvalidaddr(ulong address, ulong n, int writing)
{
	void *p;
	ulong va;

	p = ninevxpointer(address, n);
	if(p == nil)
		error(Ebadarg);
	if(writing)
		for(va = PPN(address); va < address+n; va += BY2PG)
			if(fault(va, 0))
				error(Ebadarg);
	return p;
}

void*
vmemchr(void *p, int c, int n)
{
	ulong address;
	int i;
	uchar *q;

	address = (uchar*)p - up->pmmu.uzero;
	for(i = 0; i < n; i++){
		q = uvalidaddr(address+i, 1, 0);
		if(*q == (uchar)c)
			return q;
	}
	return nil;
}

void
reboot(void *a, void *b, ulong c)
{
	USED(a);
	USED(b);
	USED(c);
	loopflush();
	halting = 1;
}

void
rebootcmd(int n, char **s)
{
	USED(n);
	USED(s);
	error("reboot unsupported; use halt");
}

void
pagersummary(void)
{
	iprint("swap disabled\n");
}

void
setswapchan(Chan *c)
{
	cclose(c);
	error("swap disabled");
}

extern Dev consdevtab;
extern Dev hostfddevtab;
extern Dev cmddevtab;
extern Dev rootdevtab;
extern Dev fsdevtab;
extern Dev envdevtab;
extern Dev dupdevtab;
extern Dev pipedevtab;
extern Dev procdevtab;
extern Dev srvdevtab;
extern Dev mntdevtab;
extern Dev drawdevtab;
extern Dev mousedevtab;
extern Dev pipdevtab;
extern Dev sddevtab;
extern Dev ramdevtab;
extern Dev mntloopdevtab;
extern SDifc sdloopifc;

SDifc *sdifc[] = {
	&sdloopifc,
	nil,
};

Dev *devtab[] = {
	&rootdevtab,	/* must be first: sysremove relies on its close being a no-op */
	&consdevtab,
	&fsdevtab,
	&envdevtab,
	&dupdevtab,
	&pipedevtab,
	&procdevtab,
	&srvdevtab,
	&mntdevtab,
	&drawdevtab,
	&mousedevtab,
	&pipdevtab,
	&sddevtab,
	&ramdevtab,
	&mntloopdevtab,
	&hostfddevtab,
	&cmddevtab,
	nil,
};

void
ninevxexit(const char *message, int status)
{
	space(up)->job->status = status;
	pexit((char*)message, 1);
	abort();
}

extern long	sysbind(uint32*);
extern long	syschdir(uint32*);
extern long	sysclose(uint32*);
extern long	sysdup(uint32*);
extern long	syspipe(uint32*);
extern long	sysmount(uint32*);
extern long	sysunmount(uint32*);
extern long	sysrendezvous(const uint64_t*);
extern long	sysfauth(uint32*);
extern long	sysfversion(uint32*);
extern long	syssleep(uint32*);
extern long	sysalarm(uint32*);
extern long	syswstat(uint32*);
extern long	sysfwstat(uint32*);
extern long	sysopen(uint32*);
extern long	sysrfork(uint32*);
extern long	syscreate(uint32*);
extern long	sysfd2path(uint32*);
extern long	sysbrk_(uint32*);
extern long	sysremove(uint32*);
extern long	sysnotify(uint32*);
extern long	sysseek(uint32*);
extern long	syserrstr(uint32*);
extern long	sysstat(uint32*);
extern long	sysfstat(uint32*);
extern long	sysawait(uint32*);
extern long	syspread(uint32*);
extern long	sys_errstr(uint32*);
extern long	sys_fsession(uint32*);
extern long	sys_stat(uint32*);
extern long	sys_fstat(uint32*);
extern long	sys_mount(uint32*);
extern long	sys_read(uint32*);
extern long	sys_write(uint32*);
extern long	sys_wait(uint32*);
extern long	sysoseek(uint32*);
extern long	sys_wstat(uint32*);
extern long	sys_fwstat(uint32*);
extern long	syssegdetach(uint32*);
extern long	syssegbrk(uint32*);
extern long	syssegflush(uint32*);
extern long	sysexec(uint32*);

/*
 * 9front expands an unaligned attachment to cover the requested
 * byte range.  Segment lookup, allocation and overlap policy
 * remain in segment.c.
 */
static long
armsegattach(uint32 *a)
{
	char *name;
	ulong len, va;

	name = uvalidaddr(a[1], 1, 0);
	if(!vmemchr(name, 0, 4096))
		error(Ebadarg);
	len = PGROUND((ulong)a[3]+(a[2] & (BY2PG-1)));
	va = PPN((ulong)a[2]);
	if(!len || len > UserSize || va >= UserSize || len > UserSize-va)
		error(Ebadarg);
	if(a[2] && !va)
		error(Ebadarg);
	return segattach(up, a[0] & (SG_RONLY|SG_CEXEC), name, va, len);
}

static long
armsegbrk(uint32 *a)
{
	int i;
	Segment *s;

	/*
	 * The direct-run loader (ninevxregion) builds text and data
	 * as SG_BSS segments, so syssegbrk's type check alone would
	 * let a program grow them.  Refuse every slot below BSEG.
	 */
	for(i = 0; i < NSEG; i++){
		s = up->seg[i];
		if(!s || a[0] < s->base || a[0] >= s->top)
			continue;
		if(i < BSEG)
			error(Ebadarg);
		return syssegbrk(a);
	}
	error(Ebadarg);
	return -1;
}

static long
armsegfree(uint32 *a)
{
	ulong end, va, limit, from, to, pos, next, offset;
	Segment *s;
	Pte *pte;

	end = (ulong)a[0]+a[1];
	if(end > UserSize)
		error(Ebadarg);
	for(va = a[0]; va < end; va = s->top){
		s = seg(up, va, 0);
		if(s == nil)
			error(Ebadarg);
	}
	for(va = a[0]; va < end; va = limit){
		s = seg(up, va, 0);
		limit = end < s->top ? end : s->top;
		if(s->type & SG_RONLY)
			continue;
		/*
		 * Match 9front: clear resident partial pages, discard whole
		 * pages.  Stack partial pages use its diagnostic 0xfe fill.
		 */
		from = PGROUND(va);
		to = PPN(limit);
		for(pos = va; pos < limit; pos = next){
			next = PGROUND(pos+1);
			if(next > limit)
				next = limit;
			if(pos % BY2PG || next % BY2PG){
				offset = pos-s->base;
				pte = s->map[offset/PTEMAPMEM];
				if(pte && pte->pages[(offset%PTEMAPMEM)/BY2PG])
					memset(uvalidaddr(pos, next-pos, 1),
						(s->type & SG_TYPE) == SG_STACK ? 0xfe : 0, next-pos);
			}
			if(next == from && to > from)
				next = to;
		}
		qlock(&s->lk);
		if(to > from)
			mfreeseg(s, from, (to-from)/BY2PG);
		qunlock(&s->lk);
	}
	flushmmu();
	return 0;
}

static long
armsegflush(uint32 *a)
{
	ulong end, va;
	Segment *s;

	end = (ulong)a[0]+a[1];
	if(end > UserSize)
		error(Ebadarg);
	/* Validate the entire range before changing executable permissions. */
	for(va = a[0]; va < end; va = s->top){
		s = seg(up, va, 0);
		if(s == nil)
			error(Ebadarg);
	}
	return syssegflush(a);
}

/*
 * The owner serializes guest execution and kernel accesses.
 * Waiters key on segment+guest address, never the per-process
 * host alias.  Revalidate after every sleep: another process
 * may have freed pages or resized the segment.
 */
struct Semwait
{
	Semwait	*next;
	Segment	*segment;
	ulong	address;
	Rendez	ready;
	int	signaled;
};

static Semwait *semwaits;

static int
semready(void *arg)
{
	return ((Semwait*)arg)->signaled;
}

static int32*
semaddr(ulong va, Segment *s)
{
	int32 *p;

	if(va & 3 || seg(up, va, 0) != s)
		error(Ebadarg);
	p = uvalidaddr(va, 4, 1);
	if(*p < 0)
		error(Ebadarg);
	return p;
}

static long
armsema(uint64_t number, const uint64_t *a)
{
	Segment *s;
	int32 *p, delta, value;
	Semwait w, *x, **link;
	int caught, acquired;
	ulong deadline, now;

	if(a[0] >= UserSize)
		error(Ebadarg);
	s = seg(up, a[0], 0);
	p = semaddr(a[0], s);
	if(number == SEMRELEASE){
		delta = a[1];
		if(delta < 0 || delta > INT32_MAX-*p)
			error(Ebadarg);
		value = *p += delta;
		if(delta)
			for(x = semwaits; x; x = x->next)
				if(x->segment == s && x->address == a[0]){
					x->signaled = 1;
					wakeup(&x->ready);
				}
		return value;
	}
	if(*p > 0){
		--*p;
		return 1;
	}
	if(!(uint32)a[1])
		return 0;
	w = (Semwait){.next = semwaits, .segment = s, .address = a[0]};
	incref(&s->ref);
	semwaits = &w;
	caught = waserror();
	acquired = 0;
	if(!caught){
		deadline = msec()+(uint32)a[1];
		for(;;){
			p = semaddr(a[0], s);
			if(*p > 0){
				--*p;
				acquired = 1;
				break;
			}
			w.signaled = 0;
			if(number == TSEMACQUIRE){
				now = msec();
				if(now >= deadline)
					break;
				tsleep(&w.ready, semready, &w, deadline-now);
			}else
				sleep(&w.ready, semready, &w);
		}
		poperror();
	}
	for(link = &semwaits; *link != &w; link = &(*link)->next)
		;
	*link = w.next;
	putseg(s);
	if(caught)
		nexterror();
	return acquired;
}

/*
 * Legacy 32-bit argument handlers.  The pointer-bit mask
 * separates low-window addresses from signed 32-bit ints.
 */
static const struct {
	long	(*fn)(uint32*);
	unsigned	n;
	unsigned	pointers;
} calls[54] = {
	[_ERRSTR]	= {sys_errstr, 1, 1},
	[BIND]		= {sysbind, 3, 3},
	[CHDIR]		= {syschdir, 1, 1},
	[CLOSE]		= {sysclose, 1, 0},
	[DUP]		= {sysdup, 2, 0},
	[ALARM]		= {sysalarm, 1, 0},
	[EXITS]		= {sysexits, 1, 1},
	[_FSESSION]	= {sys_fsession, 3, 2},
	[FAUTH]		= {sysfauth, 2, 2},
	[_FSTAT]	= {sys_fstat, 2, 2},
	[SEGBRK]	= {armsegbrk, 2, 3},
	[_MOUNT]	= {sys_mount, 4, 10},
	[OPEN]		= {sysopen, 2, 1},
	[_READ]		= {sys_read, 3, 2},
	[OSEEK]		= {sysoseek, 3, 0},
	[SLEEP]		= {syssleep, 1, 0},
	[_STAT]		= {sys_stat, 2, 3},
	[RFORK]		= {sysrfork, 1, 0},
	[_WRITE]	= {sys_write, 3, 2},
	[PIPE]		= {syspipe, 1, 1},
	[CREATE]	= {syscreate, 3, 1},
	[FD2PATH]	= {sysfd2path, 3, 2},
	[BRK_]		= {sysbrk_, 1, 1},
	[REMOVE]	= {sysremove, 1, 1},
	[_WSTAT]	= {sys_wstat, 0, 0},
	[_FWSTAT]	= {sys_fwstat, 0, 0},
	[NOTIFY]	= {sysnotify, 1, 1},
	[SEGATTACH]	= {armsegattach, 4, 6},
	[SEGDETACH]	= {syssegdetach, 1, 1},
	[SEGFREE]	= {armsegfree, 2, 1},
	[SEGFLUSH]	= {armsegflush, 2, 1},
	[UNMOUNT]	= {sysunmount, 2, 3},
	[_WAIT]		= {sys_wait, 1, 1},
	[SEEK]		= {sysseek, 4, 1},
	[FVERSION]	= {sysfversion, 4, 4},
	[ERRSTR]	= {syserrstr, 2, 1},
	[STAT]		= {sysstat, 3, 3},
	[FSTAT]		= {sysfstat, 3, 2},
	[WSTAT]		= {syswstat, 3, 3},
	[FWSTAT]	= {sysfwstat, 3, 2},
	[MOUNT]		= {sysmount, 5, 20},
	[AWAIT]		= {sysawait, 2, 1},
	[PREAD]		= {syspread, 4, 2},
	[PWRITE]	= {syspwrite, 4, 2},
};

unsigned
ninevxnargs(uint64_t number)
{
	switch(number){
	case SEMACQUIRE:
	case SEMRELEASE:
	case TSEMACQUIRE:
	case EXEC:
	case RENDEZVOUS:
		return 2;
	case NOTED:
		return 1;
	}
	if(number < nelem(calls))
		return calls[number].n;
	return 0;
}

void
ninevxtos(uint64_t address)
{
	uint32 pid, clock;
	uchar *p;

	pid = up->pid;
	clock = msec();
	p = uvalidaddr(address, Tossize, 1);
	memcpy(p+Tospid, &pid, 4);
	memcpy(p+Tosclock, &clock, 4);
}

void
ninevxnotify(void)
{
	Note note;

	if(!up->nnote)
		return;
	note = up->note[0];
	if((note.flag != NUser && up->notified) || !up->notify)
		ninevxexit(note.msg, 1);
	if(up->notified)
		return;
	if(space(up)->job->note(space(up)->job->arg, up->notify, note.msg, -1))
		ninevxexit("bad note stack", 1);
	up->lastnote = note;
	up->notified = 1;
	up->notepending = 0;
	up->nnote--;
	memmove(up->note, up->note+1, up->nnote*sizeof(Note));
}

long
execregs(ulong entry, ulong ssize, ulong nargs)
{
	uint64_t sp, argc;
	NinevxJob *j;

	sp = USTKTOP-ssize-8;
	argc = nargs;
	memcpy(uvalidaddr(sp, 8, 1), &argc, 8);
	j = space(up)->job;
	j->start(j->arg, entry, sp, USTKTOP-Tossize);
	return 0;
}

int64_t
ninevxcall(uint64_t number, const uint64_t args[5])
{
	uint32 legacy[5] = {0};
	uint32 a[2];
	long result;
	int action;
	unsigned i;

	if(waserror()){
		kstrcpy(up->syserrstr, up->errstr, ERRMAX);
		if(tracesyscalls)
			iprint("%lud [%s] syscall %llud -> -1: %s\n", up->pid, up->text,
				(uvlong)number, up->errstr);
		return -1;
	}
	result = -1;
	switch(number){
	case SYSR1:
		if(!iseve())
			error(Eperm);
		result = 0;
		break;
	case NSEC:
		result = todget(nil);
		break;
	case SEMACQUIRE:
	case SEMRELEASE:
	case TSEMACQUIRE:
		result = armsema(number, args);
		break;
	case NOTED:
		action = (int32)args[0];
		if(action == NDFLT)
			ninevxexit(up->lastnote.msg, 1);
		if((action != NRSTR && !up->notified)
		|| space(up)->job->note(space(up)->job->arg, 0, nil, action))
			ninevxexit("bad noted context", 1);
		up->notified = 0;
		result = 0;
		break;
	case EXEC:
		if(args[0] >= UserSize || args[1] >= UserSize)
			error(Ebadarg);
		a[0] = args[0];
		a[1] = args[1];
		result = sysexec(a);
		break;
	case RENDEZVOUS:
		result = sysrendezvous(args);
		break;
	default:
		if(number >= nelem(calls) || calls[number].fn == nil){
			postnote(up, 1, "sys: bad sys call", NDebug);
			error(Ebadarg);
		}
		if(number == BRK_ && args[0] > NinevxStackBase)
			error(Enovmem);
		for(i = 0; i < calls[number].n; i++){
			/*
			 * int/long occupy only four bytes of each eight-byte
			 * ABI slot; the upper half is unspecified, not
			 * necessarily sign-extended.
			 */
			if((calls[number].pointers & (1U << i)) && args[i] > UINT32_MAX)
				error(Ebadarg);
			legacy[i] = args[i];
		}
		if(number == PREAD || number == PWRITE){
			if((int32_t)args[2] < 0)
				error(Ebadarg);
			memcpy(&legacy[3], &args[3], 8);
		}else if(number == SEEK){
			memcpy(&legacy[2], &args[2], 8);
			legacy[4] = args[3];
		}
		result = calls[number].fn(legacy);
		break;
	}
	poperror();
	return result;
}

static void
userstart(void)
{
	NinevxJob *j;

	spllo();
	up->psstate = nil;
	j = space(up)->job;
	j->run(j->arg);
	ninevxexit("user entry returned", 2);
}

static void
launch(NinevxJob *j)
{
	Proc *p;
	Chan *c;
	int fd;

	p = newproc();
	p->nerrlab = 0;	/* Like rfork/kproc: a recycled Proc gets a fresh kernel stack. */
	kstrdup(&p->text, "arm64");
	kstrdup(&p->user, eve);
	p->procmode = 0640;
	p->parent = up;
	p->parentpid = up->pid;
	up->nchild++;
	p->pgrp = newpgrp();
	pgrpcpy(p->pgrp, up->pgrp);
	p->egrp = smalloc(sizeof(Egrp));
	p->egrp->ref.ref = 1;
	envcpy(p->egrp, up->egrp);
	p->rgrp = newrgrp();
	p->slash = up->slash;
	p->dot = cclone(up->dot);
	p->fgrp = dupfgrp(nil);
	p->fgrp->maxfd = 2;
	for(fd = 0; fd <= 2; fd++){
		c = newchan();
		c->type = devno('H', 0);
		c->mode = fd == 0 ? OREAD : OWRITE;
		c->flag = COPEN;
		c->dev = fd;
		mkqid(&c->qid, fd, 0, QTFILE);
		c->path = newpath("#H");
		c->aux = (void*)1;	/* The launcher's three descriptors, counted at teardown. */
		p->fgrp->fd[fd] = c;
	}
	space(p)->job = j;
	if(!foreground)
		foreground = p->noteid;
	p->time[TReal] = msec();
	labelinit(&p->sched, (ulong)userstart, (ulong)p->kstack+KSTACK);
	ready(p);
}

static int
usersreaped(void *unused)
{
	USED(unused);
	return releases+2+(unsigned)kprocdevcount() == created;
}

static void
supervisor(void)
{
	unsigned i;
	char key[32], *value, *words[3], *copy, *home;
	unsigned launched;
	Waitmsg w;
	Proc *p;

	spllo();
	kstrdup(&up->user, eve);
	kstrdup(&up->text, "supervisor");
	up->psstate = nil;
	if(waserror())
		panic("namespace boot: %s", up->errstr);
	up->pgrp = newpgrp();
	up->egrp = smalloc(sizeof(Egrp));
	up->egrp->ref.ref = 1;
	up->rgrp = newrgrp();
	chandevinit();
	up->slash = namec("#/", Atodir, 0, 0);
	pathclose(up->slash->path);
	up->slash->path = newpath("/");
	up->dot = cclone(up->slash);
	if(!bootmode){
		/* Mounted, not attached, so .. at the root stays there. */
		home = smprint("#Z%s", hvfroot);
		bindmount(0, -1, -1, home, "/", MREPL|MCREATE, nil);
		free(home);
	}
	bindmount(0, -1, -1, "#e", "/env", MREPL|MCREATE, nil);
	bindmount(0, -1, -1, "#d", "/fd", MREPL, nil);
	bindmount(0, -1, -1, "#c", "/dev", MBEFORE, nil);
	bindmount(0, -1, -1, "#p", "/proc", MREPL, nil);
	bindmount(0, -1, -1, "#s", "/srv", MREPL|MCREATE, nil);
	bindmount(0, -1, -1, "#I", "/net", MREPL, nil);
	bindmount(0, -1, -1, "#S", "/dev", MAFTER, nil);
	for(i = 0; i < 10; i++){
		snprint(key, sizeof key, "sdloop%d", i);
		if((value = getconf(key)) == nil)
			continue;
		copy = strdup(value);
		if(tokenize(copy, words, nelem(words)) != 2
		|| (strcmp(words[0], "ro") && strcmp(words[0], "rw")))
			panic("%s requires ro|rw and a guest image path", key);
		loopdev(words[1], strcmp(words[0], "ro") == 0 ? OREAD : ORDWR);
		free(copy);
	}
	if(uienabled){
		screeninit();
		if(!bootmode){
			bindmount(0, -1, -1, "#i", "/dev", MBEFORE, nil);
			bindmount(0, -1, -1, "#m", "/dev", MBEFORE, nil);
		}
	}
	ksetenv("cputype", "arm64", 0);
	ksetenv("user", eve, 0);
	home = smprint("/usr/%s", eve);
	ksetenv("home", home, 0);
	free(home);
	ksetenv("timezone", "GMT 0 GMT 0", 0);
	ksetenv("terminal", "9vx arm64 hvf", 0);
	ksetenv("service", "terminal", 0);
	ksetenv("sysname", sysname, 0);
	snprint(key, sizeof key, "%d", uiinitialscale);
	ksetenv("uiscale", key, 0);
	ksetenv("rootdir", "/root", 0);
	ksetenv("rootspec", "", 0);
	setinienv();
	poperror();
	timersinit();

	/* Bounded resident set; completed slots are reused for remaining jobs. */
	launched = 0;
	while(launched < njobs && launched < 8)
		launch(&jobs[launched++]);
	for(i = 0; i < njobs; i++){
		pwait(&w);
		waits++;
		fprintf(stderr, "9vx: wait pid=%d exits(\"%s\")\n", w.pid, w.msg);
		if(w.msg[0] && !halting){
			/* sysexits failures carry status in the original Waitmsg. */
			failed = 1;
		}
		if(launched < njobs)
			launch(&jobs[launched++]);
	}

	/*
	 * The launcher owns its session, including detached children.
	 * Shut them down before reclaiming the VM, rather than leaving
	 * live Proc slots.
	 */
	for(i = 0; i < nproc; i++){
		p = proctab(i);
		if(p != up && p->pid && space(p)->job){
			p->procctl = Proc_exitme;
			postnote(p, 1, "hangup", NUser);
		}
	}
	if(uienabled)
		screenstop();
	while(!usersreaped(nil))
		sleep(&reapready, usersreaped, nil);
	chandevshutdown();
	finished = 1;
	pexit(nil, 1);
	abort();
}

/*
 * As in 9vx/main.c: the guest user defaults to the host login name.
 */
static char*
getuser(void)
{
	struct passwd pwd, *result;
	char buf[512];

	getpwuid_r(getuid(), &pwd, buf, sizeof buf, &result);
	if(result == nil)
		return "glenda";
	return strdup(result->pw_name);
}

/*
 * The namespace, profile and plumber use /usr/$user.
 * A user without a home starts from a copy of /usr/glenda.
 */
static void
mkhome(void)
{
	char *home, *template;
	struct stat st;

	home = smprint("%s/usr/%s", hvfroot, username);
	template = smprint("%s/usr/glenda", hvfroot);
	if(stat(home, &st) < 0 && stat(template, &st) == 0)
	if(copyfile(template, home, nil, COPYFILE_ALL|COPYFILE_RECURSIVE) < 0)
		fprintf(stderr, "9vx: cannot create %s: %s\n", home, strerror(errno));
	free(home);
	free(template);
}

/*
 * As in the original 9vx, the boot programs are #//boot files.
 * They are read from the root's boot directory, not linked in.
 */
static void
loadboot(void)
{
	char *dir, *path;
	uchar *data;
	DIR *d;
	struct dirent *de;
	struct stat st;
	int fd;

	dir = smprint("%s/boot", hvfroot);
	d = opendir(dir);
	if(d == nil)
		panic("boot directory %s: %s", dir, strerror(errno));
	while((de = readdir(d)) != nil){
		if(de->d_name[0] == '.')
			continue;
		path = smprint("%s/%s", dir, de->d_name);
		fd = open(path, O_RDONLY);
		if(fd < 0 || fstat(fd, &st) < 0 || !S_ISREG(st.st_mode))
			panic("boot file %s", path);
		data = smalloc(st.st_size);
		if(read(fd, data, st.st_size) != st.st_size)
			panic("boot file %s: short read", path);
		close(fd);
		addbootfile(strdup(de->d_name), data, st.st_size);
		free(path);
	}
	closedir(d);
	free(dir);
}

int
ninevxoptions(int argc, char **argv, const char **root)
{
	int i, j;
	char *arg, *key, *value;
	size_t bytes;

	setmach(&machine);
	quotefmtinstall();
	memsize = NinevxMemory/(1024*1024);
	username = getuser();
	for(i = 1; i < argc; i++){
		arg = argv[i];
		key = nil;
		if(!strcmp(arg, "--boot"))
			break;
		if(!strcmp(arg, "--")){
			i++;
			break;
		}
		if(!strcmp(arg, "--root") || !strcmp(arg, "-r"))
			key = "localroot";
		else if(!strcmp(arg, "-u"))
			key = "user";
		else if(!strcmp(arg, "-i"))
			key = "initarg";
		else if(!strcmp(arg, "-S")){
			tracesyscalls++;
			continue;
		}else if(!strcmp(arg, "-im")){
			addini(strdup("initarg=-m"));
			continue;
		}
		if(key || !strcmp(arg, "-f")){
			if(++i == argc)
				inifatal(smprint("missing argument for %s", arg));
			if(key)
				addini(smprint("%s=%s", key, argv[i]));
			else if(addinifile(argv[i]) < 0)
				inifatal(smprint("cannot read ini file (limit %d bytes): %s",
					BOOTARGSLEN, argv[i]));
		}else if(strchr(arg, '='))
			addini(strdup(arg));
		else if(arg[0] == '-')
			inifatal(smprint("unsupported launcher option: %s", arg));
		else
			break;
	}
	if(cpulimit || getconf("cpulimit") || getconf("*cpulimit"))
		inifatal("cpulimit is not implemented on HVF");
	value = getconf("cputype");
	if(value && strcmp(value, "arm64"))
		inifatal("cputype must be arm64");
	if(!*username || strchr(username, '/'))
		inifatal("invalid user");
	physsize = (unsigned)memsize*1024*1024;
	nproc = 100+5*memsize;
	if(nproc > Maxproc)
		nproc = Maxproc;
	if(localroot)
		*root = localroot;
	eve = username;
	bytes = strlen("terminal=9vx arm64 hvf\n")+1;
	for(j = 0; j < MAXCONF && inifield[j]; j++)
		bytes += strlen(inifield[j])+1;
	configfile = smalloc(bytes);
	strcpy(configfile, "terminal=9vx arm64 hvf\n");
	for(j = 0; j < MAXCONF && inifield[j]; j++){
		strcat(configfile, inifield[j]);
		strcat(configfile, "\n");
	}
	return i-1;
}

int
ninevxboot(NinevxJob *list, unsigned count,
	void (*map)(void*, uint64_t, int), void (*unmap)(uint64_t),
	const char *root, int startup)
{
	struct sigaction ioaction = {0}, oldio, oldkio, oldtimer;
	struct sigaction sa = {0}, oldint;
	sigset_t timerblock, oldmask;
	char path[] = "/tmp/9vx-hvf-pages.XXXXXX";
	Proc *p;
	unsigned i;
	int status;

	setmach(&machine);
	bootmode = startup;
	hvfroot = realpath(root, nil);
	if(hvfroot == nil)
		panic("rootfs: %s", strerror(errno));
	localroot = hvfroot;
	mkhome();
	if(startup)
		loadboot();
	quotefmtinstall();
	if(pipe(hostpipe))
		panic("host I/O pipe");
	for(i = 0; i < 2; i++)
		fcntl(hostpipe[i], F_SETFL, O_NONBLOCK);
	ioaction.sa_handler = hostinterrupt;
	sigemptyset(&ioaction.sa_mask);
	sigaction(SIGUSR2, &ioaction, &oldio);
	sigaction(SIGUSR1, &ioaction, &oldkio);
	sigaction(SIGURG, &ioaction, &oldtimer);
	sigemptyset(&timerblock);
	sigaddset(&timerblock, SIGURG);
	pthread_sigmask(SIG_BLOCK, &timerblock, &oldmask);
	todinit();
	if(pipe(signalpipe))
		panic("signal pipe");
	for(i = 0; i < 2; i++)
		fcntl(signalpipe[i], F_SETFL, O_NONBLOCK);
	sa.sa_handler = interrupt;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGINT, &sa, &oldint);
	jobs = list;
	njobs = count;
	mappage = map;
	unmappage = unmap;
	coherence = barrier;
	conf.monitor = uienabled;
	conf.ialloc = 1<<20;	/* Nonblocking input queue blocks, as in 9vx/main.c. */
	kbdq = qopen(65536, 0, nil, nil);
	printinit();
	eve = strdup(eve);
	sysname = strdup(getconf("sysname") ? getconf("sysname") : "9vx-hvf");
	conf.nproc = nproc;
	conf.nmach = 1;
	conf.copymode = 1;
	machine.perf.period = 1;
	active.machs = 1;
	fprintf(stderr, "9vx: capacity %u MiB physical, %u process slots, "
		"%u MiB user address space, %u MiB stack\n",
		physsize/(1024*1024), nproc, UserSize/(1024*1024), NinevxStackSize/(1024*1024));
	conf.mem[0].npage = conf.npage = conf.upages = physsize/BY2PG;
	machp[0] = &machine;
	pagefd = mkstemp(path);
	if(pagefd < 0)
		panic("page backing file");
	unlink(path);
	if(ftruncate(pagefd, physsize))
		panic("page backing size");
	physical = mmap(nil, physsize, PROT_READ|PROT_WRITE, MAP_SHARED, pagefd, 0);
	if(physical == MAP_FAILED)
		panic("physical memory map");
	palloc.mem[0].npage = physsize/BY2PG;
	pageinit();
	conf.nimage = 200;
	initseg();
	procinit0();
	chandevreset();
	makekprocdev(&fsdevtab);
	makekprocdev(&cmddevtab);
	p = newproc();
	bootproc = p;
	p->kp = 1;	/* Supervisor is pinned to cpu0 by hvfoncpu0. */
	procwired(p, 0);
	labelinit(&p->sched, (ulong)supervisor, (ulong)p->kstack+KSTACK);
	ready(p);
	fprintf(stderr, "9vx: booting legacy scheduler, %u ARM64 jobs\n", count);
	if(!setjmp(stopped))
		schedinit();

	hvfschedstop();
	for(i = 1; i < conf.nmach; i++)
		pthread_join(machthreads[i], nil);
	for(i = 1; i < conf.nmach; i++){
		free(machp[i]);
		machp[i] = nil;
	}
	kprocdevfree();
	restoretty();
	hoststop();
	sigaction(SIGUSR2, &oldio, nil);
	sigaction(SIGUSR1, &oldkio, nil);
	sigaction(SIGURG, &oldtimer, nil);
	pthread_sigmask(SIG_SETMASK, &oldmask, nil);
	if(palloc.freecount != palloc.user || waits != count || releases != created
	|| hostfdcloses != count*3)
		panic("unbalanced resources: pages %lud/%lud waits %ud/%ud "
			"releases %ud/%ud closes %ud/%ud",
			palloc.freecount, palloc.user, waits, count,
			releases, created, hostfdcloses, count*3);
	for(i = 0; i < nproc; i++){
		p = proctab(i);
		if(p->state != Dead || p->pid || p->nlocks.ref)
			panic("live process at shutdown");
		free(p->kstack);
		free(p->user);
		free(p->text);
		free(p->args);
	}
	free(proctab(0));
	free(palloc.pages);
	munmap(physical, physsize);
	close(pagefd);
	sigaction(SIGINT, &oldint, nil);
	close(signalpipe[0]);
	close(signalpipe[1]);
	fprintf(stderr, "9vx: %u waits, %u releases, %u channel closes, %u switches; "
		"pages %lu/%lu free\n",
		waits, releases, hostfdcloses, switches, palloc.freecount, palloc.user);
	fprintf(stderr, "9vx: %lu kernel worker threads joined, %d I/O kprocs reclaimed\n",
		conf.nmach-1, kprocdevcount());
	status = failed;
	for(i = 0; i < count; i++)
		if(list[i].status > status)
			status = list[i].status;
	return status;
}
