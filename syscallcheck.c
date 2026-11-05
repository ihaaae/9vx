/* Public guest ABI regression tests, built by the pinned 9front compiler. */
#include <u.h>
#include <libc.h>

extern vlong rawcall(uvlong, uvlong, uvlong, uvlong, uvlong, uvlong, uvlong);
#define sc(n,a,b,c,d,e) rawcall(n,0,(uvlong)(a),(uvlong)(b),(uvlong)(c),(uvlong)(d),(uvlong)(e))
static void check(int c) { if(!c) sysfatal("check failed at pc=%p: %r", getcallerpc(&c)); }
enum { Page = 16384 };
#define P16 "0123456789abcdef"
#define P256 P16 P16 P16 P16 P16 P16 P16 P16 P16 P16 P16 P16 P16 P16 P16 P16
#define P4096 P256 P256 P256 P256 P256 P256 P256 P256 P256 P256 P256 P256 P256 P256 P256 P256
static char filedata[] = P4096 P4096 P4096 P4096 P4096 P4096 P4096 P4096
                         P4096 P4096 P4096 P4096 P4096 P4096 P4096 P4096;
static int notes;
extern uvlong fpresult;
extern uvlong debugspin(void);
extern void debugloop(void), debugresume(void);
static void reap(int);

static void
debugregs(void)
{
	uvlong r[35], original[35], v;
	struct { uvlong v[32][2]; ulong control, status; } fp;
	char path[80];
	int pid, ctl, regs, fregs, tries;
	pid = fork();
	check(pid >= 0);
	if(pid == 0){
		check(debugspin() == 0x987654321ULL);
		check(fpresult == 0x400921fb54442d18ULL);
		exits(nil);
	}
	snprint(path, sizeof path, "/proc/%d/ctl", pid); ctl = open(path, OWRITE);
	snprint(path, sizeof path, "/proc/%d/regs", pid); regs = open(path, ORDWR);
	snprint(path, sizeof path, "/proc/%d/fpregs", pid); fregs = open(path, ORDWR);
	check(ctl >= 0 && regs >= 0 && fregs >= 0);
	for(tries=0; tries<30; tries++){
		sleep(20);
		check(write(ctl, "stop", 4) == 4);
		check(pread(regs, r, sizeof r, 0) == sizeof r);
		if(r[32] == (uintptr)debugloop) break;
		check(write(ctl, "start", 5) == 5);
	}
	check(tries < 30 && r[0] == 0x12345);
	memmove(original, r, sizeof r);
	check(pread(regs, &v, 8, sizeof r) == 0);
	v = 0x40000000;
	check(pwrite(regs, &v, 8, 32*8) == -1);
	check(pread(regs, r, sizeof r, 0) == sizeof r && memcmp(r, original, sizeof r) == 0);
	v = 0x987654321ULL;
	check(pwrite(regs, &v, 8, 0) == 8);
	v = (uintptr)debugresume;
	check(pwrite(regs, &v, 8, 32*8) == 8);
	v = 0xf00003c5; /* NZCV is writable; privileged PSR bits are not. */
	check(pwrite(regs, &v, 8, 33*8) == 8);
	check(pread(regs, r, sizeof r, 0) == sizeof r);
	check(r[33] == ((original[33]&~0xf0000000ULL)|0xf0000000ULL));
	check(pread(fregs, &fp, sizeof fp, 0) == sizeof fp);
	fp.v[0][0] = 0x400921fb54442d18ULL;
	fp.v[31][1] = 0x1122334455667788ULL;
	check(pwrite(fregs, &fp, sizeof fp, 0) == sizeof fp);
	check(pread(fregs, &v, 8, 31*16+8) == 8 && v == fp.v[31][1]);
	check(write(ctl, "start", 5) == 5);
	close(ctl); close(regs); close(fregs);
	reap(pid);
	print("debug: stop, ARM64 regs, SIMD, guarded writes, PC redirect, resume\n");
}
static int
note(void*, char *s)
{
	if(strcmp(s, "alarm") == 0 || strcmp(s, "sys: bad sys call") == 0){
		notes++;
		return 1;
	}
	return 0;
}
static void
reap(int pid)
{
	Waitmsg *w = wait();
	check(w != nil && w->pid == pid && w->msg[0] == 0);
	free(w);
}
static void
segments(void)
{
	uchar *p, *q;
	int pid;
	p = segattach(0, "shared", (void*)0x1800000, 3*Page);
	check(p == (void*)0x1800000);
	check(p[0] == 0 && p[3*Page-1] == 0);
	p[0] = 19; p[1] = 37; p[Page] = 43; p[2*Page] = 71; p[2*Page+1] = 83;
	check(segfree(p+1, 1) == 0 && p[0] == 19 && p[1] == 0);
	check(segfree(p+1, 2*Page) == 0);
	check(p[0] == 19 && p[Page] == 0 && p[2*Page] == 0 && p[2*Page+1] == 83);
	check(segfree(p+Page, ~0UL) == -1);
	check(segattach(0, "memory", p, Page) == (void*)-1);
	check(segattach(0, "memory", p-Page, 5*Page) == (void*)-1);
	check(segattach(0, "memory", (void*)0x40000000, Page) == (void*)-1);
	check(segattach(0, "memory", nil, ~0UL) == (void*)-1);
	q = segattach(0, "memory", p+4*Page, Page);
	check(q == p+4*Page);
	check(segbrk(p, p+6*Page) == (void*)-1); /* must not jump over q */
	check(segbrk(p, p+4*Page) == 0);
	check(p[3*Page] == 0);
	p[3*Page] = 91;
	check(segbrk(p, p+3*Page) == 0);
	check(segbrk(p, p+4*Page) == 0 && p[3*Page] == 0);
	q[0] = 13;
	pid = fork();
	check(pid >= 0);
	if(pid == 0){
		p[0] = 87; q[0] = 29;
		check(segbrk(p, p+Page) == (void*)-1); /* shared shrink must not invalidate another caller */
		check(segfree(p+2*Page, Page) == 0);
		exits(nil);
	}
	reap(pid);
	check(p[0] == 87 && p[2*Page] == 0 && q[0] == 13);
	check(segdetach(p) == 0 && segdetach(p) == -1);
	check(segdetach(q) == 0);
	p = segattach(0, "memory", nil, Page);
	check(p != (void*)-1 && p[0] == 0);
	check(segdetach(p) == 0);
	p = segattach(0, "memory", (void*)0x1800001, Page);
	check(p == (void*)0x1800000);
	p[Page] = 59; /* unaligned requested base expands the mapped length */
	check(p[Page] == 59 && segdetach(p) == 0);
	print("segments: zero fill, free, grow, shrink, fork, detach\n");
}
static void
semaphores(void)
{
	long *p;
	int pid, i, fds[2];
	vlong start;
	char b;
	p = segattach(0, "shared", nil, Page);
	check(p != (void*)-1);
	p[1] = 0x12345678; /* a native-long implementation corrupts this */
	check(semacquire(p, 0) == 0);
	check(semrelease(p, 2) == 2);
	check(semacquire(p, 0) == 1 && tsemacquire(p, 0) == 1);
	check(p[0] == 0 && p[1] == 0x12345678);
	check(semrelease(p, -1) == -1);
	check(semacquire((long*)((uchar*)p+1), 0) == -1);
	check(semacquire((long*)0x100000000ULL, 0) == -1);
	check(semrelease(p+Page/4-1, 1) == 1 && semacquire(p+Page/4-1, 0) == 1);
	p[0] = -1; check(semacquire(p, 0) == -1); p[0] = 0;
	start = nsec();
	check(tsemacquire(p, 40) == 0);
	check(nsec()-start >= 30000000LL && nsec()-start < 2000000000LL);
	check(pipe(fds) == 0);
	pid = fork(); check(pid >= 0);
	if(pid == 0){
		close(fds[0]);
		check(write(fds[1], "r", 1) == 1);
		for(i = 0; i < 80; i++){
			check(tsemacquire(p, 2000) == 1);
			check(semrelease(p+2, 1) >= 1);
		}
		exits(nil);
	}
	close(fds[1]); check(read(fds[0], &b, 1) == 1); close(fds[0]);
	sleep(30); /* ensure child waits using a different host alias */
	for(i = 0; i < 80; i++){
		check(semrelease(p, 1) >= 1);
		check(semacquire(p+2, 1) == 1);
	}
	reap(pid);
	atnotify(note, 1);
	alarm(30);
	check(semacquire(p, 1) == -1 && notes == 1);
	alarm(30);
	check(tsemacquire(p, 2000) == -1 && notes == 2);
	check(semrelease(p, 1) == 1 && semacquire(p, 0) == 1);
	check(p[1] == 0x12345678);
	/* Three waiters: an interrupted waiter must not consume another's wakeup. */
	for(i = 0; i < 3; i++){
		pid = fork(); check(pid >= 0);
		if(pid == 0){
			if(i == 0){
				alarm(40);
				check(semacquire(p, 1) == -1);
			}else check(tsemacquire(p, 2000) == 1);
			exits(nil);
		}
	}
	sleep(100);
	check(semrelease(p, 2) == 2);
	for(i = 0; i < 3; i++){
		Waitmsg *w = wait();
		check(w != nil && w->msg[0] == 0);
		free(w);
	}
	check(p[0] == 0 && p[1] == 0x12345678);
	check(segdetach(p) == 0);
	print("semaphores: width, blocking, timeout, notes, cross-process wakeup\n");
}
static void
flush(void)
{
	ulong *code;
	int (*fn)(void);
	code = segattach(0, "memory", nil, Page);
	check(code != (void*)-1);
	code[0] = 0x52800520; /* MOV W0, #41 */
	code[1] = 0xd65f03c0; /* RET */
	fn = (int(*)(void))code;
	check(segflush(code, 8) == 0 && fn() == 41);
	code[0] = 0x52800ae0; /* MOV W0, #87 */
	check(segflush(code, 8) == 0 && fn() == 87);
	check(segflush((void*)0x3fffffff, 32) == -1);
	check(segdetach(code) == 0);
	print("segflush: generated and modified ARM64 instructions executed\n");
}
static void
capacitymem(int mib)
{
	ulong i, len = mib*1024*1024;
	uchar *p, *high;
	volatile uchar stack[256*1024];
	check(mib > 0 && mib <= 224);
	/* Touch and check every physical page, not just a large virtual reserve. */
	p = malloc(len);
	check(p != nil);
	for(i = 0; i < len; i += Page){
		p[i] = i/Page*37+mib;
		p[i+Page-1] = i/Page*19+mib+7;
	}
	for(i = 0; i < sizeof stack; i += 4096) stack[i] = i/4096+31;
	high = segattach(0, "memory", (void*)0x3ef00000, Page);
	check(high == (void*)0x3ef00000);
	high[0] = mib; high[Page-1] = mib+17;
	for(i = 0; i < len; i += Page){
		check(p[i] == (uchar)(i/Page*37+mib));
		check(p[i+Page-1] == (uchar)(i/Page*19+mib+7));
	}
	for(i = 0; i < sizeof stack; i += 4096) check(stack[i] == (uchar)(i/4096+31));
	check(high[0] == mib && high[Page-1] == mib+17);
	check(segattach(0, "memory", (void*)0x40000000, Page) == (void*)-1);
	check(segdetach(high) == 0);
	free(p);
	print("capacity: %d MiB touched, high addresses and 256 KiB stack verified\n", mib);
}
static void
capacityproc(int count)
{
	long *gates;
	int i, round, pid;
	check(count > 0 && count <= 1378);
	gates = segattach(0, "shared", nil, Page);
	check(gates != (void*)-1);
	for(round = 0; round < 2; round++){
		for(i = 0; i < count; i++){
			pid = rfork(RFPROC|RFMEM|RFFDG);
			check(pid >= 0);
			if(pid == 0){
				check(semrelease(gates, 1) >= 1);
				check(semacquire(gates+i+1, 1) == 1);
				exits(nil);
			}
		}
		for(i = 0; i < count; i++) check(semacquire(gates, 1) == 1);
		print("capacity: %d simultaneous children, round %d\n", count, round+1);
		/* Reap individually: the original kernel caps pending wait records at 128. */
		for(i = 0; i < count; i++){
			Waitmsg *w;
			check(semrelease(gates+i+1, 1) == 1);
			w = wait(); check(w != nil && w->msg[0] == 0); free(w);
		}
	}
	check(segdetach(gates) == 0);
}
static void
compat(void)
{
	char buf[256], statbuf[116], fstatbuf[116];
	int fd, pid;
	vlong a, b;
	check(sc(0,0,0,0,0,0) == 0);
	a = sc(53,0,0,0,0,0); sleep(10); b = sc(53,0,0,0,0,0);
	check(a > (1LL<<32) && b-a >= 5000000LL && b-a < 2000000000LL);
	check(sc(9,-1,buf,sizeof buf,0,0) == 0 && buf[0] == 0);
	fd = create("/tmp/syscall-compat", ORDWR, 0600); check(fd >= 0);
	check(sc(20,fd,"abcdefg",7,0,0) == 7);
	check(sc(16,fd,-3,2,0,0) == 4);
	check(sc(15,fd,buf,3,0,0) == 3 && memcmp(buf,"efg",3) == 0);
	check(sc(18,"/tmp/syscall-compat",statbuf,0,0,0) == 0);
	check(sc(11,fd,fstatbuf,0,0,0) == 0 && memcmp(statbuf,fstatbuf,116) == 0);
	check(statbuf[104] == 7); /* old stat length, little endian */
	check(sc(26,0,0,0,0,0) == -1);
	check(sc(1,buf,0,0,0,0) == 0 && strstr(buf,"recompile") != nil);
	check(sc(27,0,0,0,0,0) == -1);
	check(sc(13,-1,"/mnt",0,"",0) == -1);
	close(fd); remove("/tmp/syscall-compat");
	pid = fork(); check(pid >= 0);
	if(pid == 0) exits(nil);
	check(sc(36,buf,0,0,0,0) == pid && atoi(buf) == pid);
	atnotify(note, 1);
	check(sc(48,0,0,0,0,0) == -1 && notes == 1);
	check(sc(49,0,0,0,0,0) == -1 && notes == 2);
	check(sc(255,0,0,0,0,0) == -1 && notes == 3);
	print("compat: legacy IO/stat/wait, nsec, deprecated calls, bad-syscall notes\n");
}
static void
storage(void)
{
	int fd, ctl, other, i, n = 2*Page+37;
	uchar *data = malloc(n+17), *got = malloc(n+17);
	check(data != nil && got != nil);
	for(i=0; i<n; i++) data[i] = i*37+19;
	check(bind("#R", "/mnt/temp", MREPL) >= 0);
	fd = open("/mnt/temp/data", ORDWR); check(fd >= 0);
	check(pread(fd, got, n, 0) == 0);
	check(pwrite(fd, data, n, 3*Page+13) == n);
	check(pread(fd, got, n+17, 3*Page+13) == n);
	check(memcmp(data, got, n) == 0);
	check(pread(fd, got, n, Page-7) == n);
	for(i=0; i<2*Page+20; i++) check(got[i] == 0);
	other = open("#R/data", OREAD); check(other >= 0);
	check(read(other, got, 1) == 0); close(other);
	ctl = open("/mnt/temp/ctl", OWRITE); check(ctl >= 0);
	check(write(ctl, "free\n", 5) == 5);
	check(pread(fd, got, 1, 0) == 0);
	check(pwrite(fd, data, 1, Page+11) == 1);
	check(pread(fd, got, Page+11, 0) == Page+11);
	for(i=0; i<Page+11; i++) check(got[i] == 0);
	check(pwrite(fd, data, 1, 0x80000000LL) == -1);
	close(fd); close(ctl); check(unmount(nil, "/mnt/temp") == 0);
	ctl = open("/dev/sdctl", OWRITE); check(ctl >= 0);
	check(fprint(ctl, "loop rw /tmp/a-long-storage-image-name.img") > 0);
	fd = open("#S/sd00/data", ORDWR); check(fd >= 0);
	check(pwrite(fd, data, 513, 509) == 513);
	check(pread(fd, got, 513, 509) == 513 && memcmp(data, got, 513) == 0);
	check(pread(fd, got, 17, 1024*1024-3) == 3);
	check(pread(fd, got, 1, 1024*1024) == 0);
	check(pwrite(fd, data, 1, 1024*1024) == -1);
	check(fprint(ctl, "loop ro /tmp/a-long-storage-image-name.img") > 0);
	other = open("#S/sd10/data", ORDWR); check(other >= 0);
	check(pwrite(other, data, 1, 0) == -1); close(other);
	other = open("#S/sd00/ctl", OWRITE); check(other >= 0);
	check(fprint(other, "part slice 2 5") > 0); close(other);
	other = open("#S/sd00/slice", ORDWR); check(other >= 0);
	check(pwrite(other, data, 23, 19) == 23);
	check(pread(fd, got, 23, 2*512+19) == 23 && memcmp(data, got, 23) == 0);
	check(pread(other, got, 10, 3*512-2) == 2);
	close(other); close(fd); close(ctl);
	free(data); free(got);
	print("storage: RAM holes, page boundaries, EOF, reset; loop sectors, partitions, read-only\n");
}

static uchar randbuf[1<<20];

static void
randomcheck(void)
{
	static int sizes[] = {1, 7, 4096, 65536, 1<<20};
	uchar first[4096];
	int fd, i, n, zeros;
	Waitmsg *w;

	/* randomread panics the kernel on any short host read. */
	fd = open("/dev/random", OREAD);
	check(fd >= 0);
	for(i = 0; i < nelem(sizes); i++)
		check(read(fd, randbuf, sizes[i]) == sizes[i]);
	zeros = 0;
	for(i = 0; i < sizeof randbuf; i++)
		zeros += randbuf[i] == 0;
	check(zeros < 2*sizeof randbuf/256);
	memmove(first, randbuf, sizeof first);
	check(read(fd, randbuf, sizeof first) == sizeof first);
	check(memcmp(first, randbuf, sizeof first) != 0);

	/* Notes arrive while the kernel is reading host entropy. */
	atnotify(note, 1);
	for(n = 0; notes < 20; n++){
		if(n%8 == 0)
			alarm(1);
		check(read(fd, randbuf, sizeof randbuf) == sizeof randbuf);
	}
	alarm(0);

	for(i = 0; i < 8; i++){
		switch(fork()){
		case -1:
			sysfatal("fork: %r");
		case 0:
			for(n = 0; n < 32; n++)
				check(read(fd, randbuf, 65536) == 65536);
			exits(nil);
		}
	}
	for(i = 0; i < 8; i++){
		w = wait();
		check(w != nil && w->msg[0] == 0);
		free(w);
	}
	close(fd);
	print("random: full reads up to 1 MiB, during notes and from 8 processes\n");
}

void
main(int argc, char **argv)
{
	check(argc >= 2);
	if(strcmp(argv[1], "hostio") == 0){
		int fd, i;
		char byte;
		check(argc == 4);
		atnotify(note, 1);
		fd = -1;
		if(strcmp(argv[2], "read") == 0){
			fd = open(argv[3], OREAD);
			check(fd >= 0);
		}
		for(i = 0; i < 3; i++){
			alarm(50);
			if(fd < 0) check(open(argv[3], OREAD) == -1);
			else check(read(fd, &byte, 1) == -1);
			alarm(0);
			check(notes == i+1);
		}
		if(fd >= 0) close(fd);
		print("hostio: three interrupted calls, process recovered\n");
		exits(nil);
	}
	if(strcmp(argv[1], "capacitymem") == 0){
		capacitymem(argc == 3 ? atoi(argv[2]) : 224); exits(nil);
	}
	if(strcmp(argv[1], "capacityproc") == 0){
		check(argc == 3); capacityproc(atoi(argv[2])); exits(nil);
	}
	check(argc == 2);
	if(strcmp(argv[1], "storage") == 0) storage();
	else if(strcmp(argv[1], "debug") == 0) debugregs();
	else if(strcmp(argv[1], "debugtarget") == 0)
		print("debug target resumed: %llux\n", debugspin());
	else if(strcmp(argv[1], "segments") == 0) segments();
	else if(strcmp(argv[1], "semaphores") == 0) semaphores();
	else if(strcmp(argv[1], "flush") == 0) flush();
	else if(strcmp(argv[1], "compat") == 0) compat();
	else if(strcmp(argv[1], "random") == 0) randomcheck();
	else if(strcmp(argv[1], "reload") == 0){
		char *p = (char*)(((uintptr)filedata+Page-1)&~(uintptr)(Page-1));
		int i;
		for(i = 0; i < 2*Page; i++) check(p[i] == P16[(p-filedata+i)%16]);
		memset(p, 'X', 2*Page);
		check(segfree(p, 2*Page) == 0);
		for(i = 0; i < 2*Page; i++) check(p[i] == P16[(p-filedata+i)%16]);
		print("exec: initialized data reloaded from Image after segfree\n");
	}
	else if(strcmp(argv[1], "exec") == 0){
		ulong *p = segattach(0, "shared", (void*)0x1800000, Page);
		check(p == (void*)0x1800000); *p = 0x12345678;
		check(segattach(SG_CEXEC, "memory", (void*)0x1900000, Page) == (void*)0x1900000);
		p = segattach(0, "shared", (void*)0x3ef00000, Page);
		check(p == (void*)0x3ef00000); *p = 0x87654321;
		execl("/bin/syscallcheck", "syscallcheck", "afterexec", nil);
		sysfatal("exec: %r");
	}else if(strcmp(argv[1], "afterexec") == 0){
		check(*(ulong*)0x1800000 == 0x12345678);
		check(*(ulong*)0x3ef00000 == 0x87654321);
		check(segdetach((void*)0x3ef00000) == 0);
		check(segdetach((void*)0x1900000) == -1);
		check(segdetach((void*)0x1800000) == 0);
		print("exec: attached segment retained, CEXEC segment removed\n");
	}else sysfatal("unknown mode");
	exits(nil);
}
