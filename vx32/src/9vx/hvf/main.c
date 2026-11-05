/*
 * ARM64 a.out loader driven by the original 9vx process scheduler.
 *
 * Each program named on the command line becomes a NinevxJob.
 * The kernel schedules the jobs; this file runs them on the
 * single vCPU and turns traps into kernel calls.  Guest
 * addresses are never dereferenced directly in the host;
 * they go through ninevxpointer.
 */

#include "../../libvx32/arm64.h"
#include <libkern/OSCacheControl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "kernel.h"
#include "ui.h"
#include "../a/sys.h"

enum {
	Header = 40,
	Magic = 0x8c47,	/* R_MAGIC */
	Textbase = 0x10000,
	Dataalign = 65536,
	Pagesize = VXARM_PAGE,
	StackSize = NinevxStackSize,
	Tosspace = 256,	/* Tos and the initial frame, at the top of the stack */
	Maxnotes = 16,
	Noteframe = 160,	/* handler arguments and note text below the saved Ureg */
};

typedef struct Guest Guest;
struct Guest
{
	int	argc;
	int	started;
	int	replaced;
	int	bootstrap;
	char	**argv;
	uint64_t	tos;
	unsigned	nnotes;
	struct {
		uint64_t	address;
		uint64_t	fpcr;
		uint64_t	fpsr;
		uint64_t	simd[32][2];
	} notes[Maxnotes];
	vxarmcpu	state;
};

static const uint64_t stackbase = NinevxStackBase;
static vxarm *vm;
static unsigned preemptions;
static unsigned faults;

static void
die(const char *message)
{
	fprintf(stderr, "run: %s\n", message);
	exit(2);
}

static void
checkvx(int result, const char *call)
{
	if(result != 0){
		fprintf(stderr, "run: %s failed: %#x\n", call, result);
		exit(2);
	}
}

#define VX(call) checkvx((call), #call)

static uint64_t
be(const unsigned char *p, unsigned n)
{
	uint64_t value;

	value = 0;
	while(n--)
		value = (value << 8) | *p++;
	return value;
}

static uint64_t
roundup(uint64_t n, uint64_t alignment)
{
	return (n + alignment - 1) & ~(alignment - 1);
}

static uint64_t
word(uint64_t address)
{
	uint64_t value;
	void *p;

	p = ninevxpointer(address, 8);
	if(p == NULL)
		ninevxexit("invalid syscall argument address", 2);
	memcpy(&value, p, 8);	/* Both guest and host are little-endian ARM64. */
	return value;
}

static void
putword(uint64_t address, uint64_t value)
{
	void *p;

	p = ninevxpointer(address, 8);
	if(p == NULL)
		die("initial stack overflow");
	memcpy(p, &value, 8);
}

static void
reject(FILE *f, const char *message)
{
	if(f)
		fclose(f);
	fprintf(stderr, "run: %s\n", message);
	ninevxexit(message, 2);
}

static void
startcpu(void *arg, uint64_t entry, uint64_t sp, uint64_t tos)
{
	Guest *g;

	g = arg;
	memset(&g->state, 0, sizeof g->state);
	g->state.pc = entry;
	g->state.sp = sp;
	g->state.reg[0] = g->tos = tos;
	g->nnotes = 0;
	g->started = g->replaced = 1;
}

/*
 * The eager loader, used only when a program is named directly
 * on the command line.  Boot uses the kernel's sysexec instead.
 */
static const char*
loadimage(void *arg, const void *contents, size_t length, int argc, char **argv)
{
	Guest *g;
	const unsigned char *header;
	unsigned char *image;
	uint64_t text, data, bss, entry, textend, database, dataend;
	uint64_t needed, tos, cursor, slots, sp, *args;
	size_t textsize, n;
	unsigned narg, i;
	int j;

	g = arg;
	header = contents;
	if(length < Header)
		return "truncated executable header";
	if(be(header, 4) != Magic)
		return "not a Plan 9 ARM64 executable (R_MAGIC)";
	text = be(header + 4, 4);
	data = be(header + 8, 4);
	bss = be(header + 12, 4);
	entry = be(header + 32, 8);
	textend = Textbase + Header + text;
	database = roundup(textend, Dataalign);
	dataend = database + data + bss;
	if(dataend > stackbase || entry < Textbase + Header
	|| entry >= textend || (entry & 3))
		return "unsupported image size or invalid entry";
	if(Header+text+data > length)
		return "truncated text or data segment";
	needed = Tosspace + ((uint64_t)argc+2)*8 + 16 + 4096;
	for(j = 0; j < argc; j++)
		needed += strlen(argv[j])+1;
	if(needed > StackSize)
		return "arguments exceed stack";
	if(ninevxexecoverlap(Textbase, roundup(Header+text, Pagesize))
	|| ninevxexecoverlap(database, roundup(data+bss, Pagesize))
	|| ninevxexecoverlap(stackbase, StackSize))
		return "attached segment overlaps executable";

	/* Commit only after executable and arguments have been validated. */
	ninevxreset();
	memset(&g->state, 0, sizeof g->state);
	textsize = (size_t)roundup(Header + text, Pagesize);
	ninevxregion(Textbase, textsize, 1);
	if(data+bss)
		ninevxregion(database, roundup(data+bss, Pagesize), 0);
	image = ninevxpointer(Textbase, Header+text);
	memcpy(image, header, Header+text);
	if(data)
		memcpy(ninevxpointer(database, data), header+Header+text, data);
	/* newpage's zero fill supplies BSS, including on recycled physical pages. */
	ninevxregion(stackbase, StackSize, 0);
	tos = stackbase + StackSize - Tosspace;
	g->tos = tos;
	g->nnotes = 0;
	cursor = tos;
	narg = (unsigned)argc;
	args = calloc(narg, sizeof(*args));
	if(args == NULL)
		die("out of memory");
	for(i = 0; i < narg; i++){
		n = strlen(argv[i]) + 1;
		if(n > cursor - stackbase){
			free(args);
			reject(NULL, "arguments exceed stack");
		}
		cursor -= n;
		memcpy(ninevxpointer(cursor, n), argv[i], n);
		args[i] = cursor;
	}
	slots = ((uint64_t)narg + 2) * 8;
	if(slots > cursor - stackbase){
		free(args);
		reject(NULL, "arguments exceed stack");
	}
	sp = (cursor - slots) & ~UINT64_C(15);
	if(sp < stackbase + 4096){
		free(args);
		reject(NULL, "insufficient initial stack space");
	}
	putword(sp, narg);
	for(i = 0; i < narg; i++)
		putword(sp + 8 + i * 8, args[i]);
	putword(sp + 8 + narg * 8, 0);
	free(args);

	sys_icache_invalidate(image, Header+text);
	g->state.pc = entry;
	g->state.sp = sp;
	g->state.reg[0] = tos;
	g->started = g->replaced = 1;
	fprintf(stderr, "loaded ARM64: entry=%#llx text=%llu data=%llu bss=%llu argc=%u\n",
		(unsigned long long)entry, (unsigned long long)text,
		(unsigned long long)data, (unsigned long long)bss, narg);
	return NULL;
}

/*
 * Like the original initcode, the first process only needs
 * arguments and an exec of /boot/boot.  The portable kernel
 * loads this image too.
 */
static void
bootexec(Guest *g)
{
	uint64_t bytes, args, cursor;
	uint64_t call[5];
	size_t n;
	int i;

	bytes = ((uint64_t)g->argc+1)*8;
	for(i = 0; i < g->argc; i++)
		bytes += strlen(g->argv[i])+1;
	if(bytes > StackSize-4096)
		reject(NULL, "boot arguments exceed stack");
	ninevxregion(stackbase, StackSize, 0);
	args = stackbase+4096;
	cursor = args+((uint64_t)g->argc+1)*8;
	for(i = 0; i < g->argc; i++){
		n = strlen(g->argv[i])+1;
		memcpy(ninevxpointer(cursor, n), g->argv[i], n);
		putword(args+i*8, cursor);
		cursor += n;
	}
	putword(args+g->argc*8, 0);
	memset(call, 0, sizeof call);
	call[0] = word(args);
	call[1] = args;
	if(ninevxcall(EXEC, call) < 0)
		ninevxexit("cannot exec /boot/boot", 2);
}

/*
 * Deliver (action == -1) or return from (noted action) a note.
 * The saved context is a stock 9front ARM64 Ureg:
 * x0..x30, sp, pc, psr, exception type.
 */
static int
note(void *arg, uint64_t handler, const char *message, int action)
{
	Guest *g;
	uint64_t u[35];
	uint64_t frame, sp, va;
	uint64_t arguments[3];
	unsigned char *p;
	unsigned i;

	g = arg;
	if(action == -1){
		if(g->nnotes == Maxnotes || ninevxfault(handler, 0, 1))
			return -1;
		memcpy(u, g->state.reg, sizeof g->state.reg);
		u[31] = g->state.sp;
		u[32] = g->state.pc;
		u[33] = g->state.psr;
		u[34] = 0;
		frame = (u[31]-256-sizeof u) & ~UINT64_C(15);
		sp = frame-Noteframe;
		if(sp > u[31])
			return -1;
		for(va = sp & ~(uint64_t)(Pagesize-1); va < frame+sizeof u; va += Pagesize)
			if(ninevxfault(va, 1, 0))
				return -1;
		p = ninevxpointer(sp, frame+sizeof u-sp);
		if(p == NULL)
			return -1;
		memset(p, 0, frame+sizeof u-sp);
		memcpy(p+Noteframe, u, sizeof u);
		memcpy(p+24, message, strlen(message)+1);
		arguments[0] = 0;
		arguments[1] = frame;
		arguments[2] = sp+24;
		memcpy(p, arguments, sizeof arguments);
		i = g->nnotes++;
		g->notes[i].address = frame;
		g->notes[i].fpcr = g->state.fpcr;
		g->notes[i].fpsr = g->state.fpsr;
		memcpy(g->notes[i].simd, g->state.simd, sizeof g->state.simd);
		g->state.reg[0] = frame;
		g->state.reg[30] = 0;
		g->state.sp = sp;
		g->state.pc = handler;
		g->state.psr = u[33] & 0xf0000000;
	}else{
		if(!g->nnotes || (action != 0 && action != 2 && action != 3))
			return -1;
		i = g->nnotes-1;
		p = ninevxpointer(g->notes[i].address, sizeof u);
		if(p == NULL)
			return -1;
		memcpy(u, p, sizeof u);
		if((u[32]&3) || (u[31]&7) || ninevxfault(u[32], 0, 1) || !ninevxpointer(u[31], 8))
			return -1;
		if(action == 2){
			u[31] = g->notes[i].address-Noteframe;
			u[0] = g->notes[i].address;
		}else
			g->nnotes--;
		memcpy(g->state.reg, u, sizeof g->state.reg);
		memcpy(g->state.simd, g->notes[i].simd, sizeof g->state.simd);
		g->state.fpcr = g->notes[i].fpcr;
		g->state.fpsr = g->notes[i].fpsr;
		g->state.sp = u[31];
		g->state.pc = u[32];
		g->state.psr = u[33] & 0xf0000000;
		g->replaced = 1;
	}
	return 0;
}

static void
execute(void *arg)
{
	Guest *g;
	FILE *f;
	long length;
	void *contents;
	const char *err;
	int trap, writing, executing;
	uint64_t address, number, argp;
	uint64_t args[5];
	unsigned nargs, i;
	int64_t result;

	g = arg;
	if(!g->started && g->bootstrap)
		bootexec(g);
	if(!g->started){
		f = fopen(g->argv[0], "rb");
		if(f == NULL)
			reject(NULL, "cannot open executable");
		if(fseek(f, 0, SEEK_END))
			reject(f, "cannot size executable");
		length = ftell(f);
		if(length < 0 || (uint64_t)length > stackbase)
			reject(f, "unsupported file size");
		rewind(f);
		contents = malloc(length ? (size_t)length : 1);
		if(contents == NULL)
			die("out of memory");
		if(fread(contents, 1, length, f) != (size_t)length)
			reject(f, "cannot read executable");
		fclose(f);
		err = loadimage(g, contents, length, g->argc, g->argv);
		free(contents);
		if(err)
			reject(NULL, err);
	}
	g->replaced = 0;
	for(;;){
		ninevxdebug(&g->state);
		ninevxtos(g->tos);
		ninevxnotify();
		trap = vxarm_run(vm, &g->state);
		if(trap < 0){
			perror("vxarm_run");
			die("execution backend failed");
		}
		switch(trap){
		case VXARM_TIMER:
			preemptions++;
			ninevxyield();
			continue;
		case VXARM_PAGEFAULT:
			address = g->state.trapva;
			writing = g->state.trapaccess == 2;
			executing = g->state.trapaccess == 4;
			if(g->state.trapstage == 1){
				fprintf(stderr, "run: stage-1 access denied at %#llx\n",
					(unsigned long long)address);
				ninevxexit("invalid guest memory access", 2);
			}
			if(ninevxfault(address, writing, executing)){
				fprintf(stderr, "run: invalid guest %s at %#llx\n",
					executing ? "execute" : writing ? "write" : "read",
					(unsigned long long)address);
				ninevxexit("invalid guest memory access", 2);
			}
			faults++;
			continue;	/* Retry the faulting instruction, not PC+4. */
		case VXARM_SYSCALL:
			break;
		default:
			fprintf(stderr, "run: unexpected trap=%u syndrome=%#llx pc=%#llx address=%#llx\n",
				trap, (unsigned long long)g->state.traperr,
				(unsigned long long)g->state.pc, (unsigned long long)g->state.trapva);
			ninevxexit("unexpected guest trap", 2);
		}
		number = g->state.reg[0];
		argp = g->state.sp + 8;
		memset(args, 0, sizeof args);
		nargs = ninevxnargs(number);
		for(i = 0; i < nargs; i++)
			args[i] = word(argp + i * 8);
		result = ninevxcall(number, args);
		if(!g->replaced)
			g->state.reg[0] = (uint64_t)result;
		g->replaced = 0;
		ninevxyield();
	}
}

static void*
cloneguest(void *arg)
{
	Guest *child;

	child = malloc(sizeof *child);
	if(child == NULL)
		die("out of memory");
	*child = *(Guest*)arg;
	child->state.reg[0] = 0;
	return child;
}

static void
mappage(void *host, uint64_t address, int permissions)
{
	VX(vxarm_map(host, address, 1 | ((permissions&1) ? 4 : 0) | (permissions&2)));
}

static void
unmappage(uint64_t address)
{
	VX(vxarm_unmap(address));
}

static int
kernelmain(int argc, char **argv)
{
	const char *root;
	int options, startup, status, i, start, end;
	char **bootargv;
	Guest *guests;
	NinevxJob *jobs;
	unsigned count;

	root = "rootfs";
	options = ninevxoptions(argc, argv, &root);
	argc -= options;
	argv += options;
	startup = argc == 1 || !strcmp(argv[1], "--boot");
	bootargv = NULL;
	if(startup){
		bootargv = calloc((size_t)argc+2, sizeof *bootargv);
		if(bootargv == NULL)
			die("boot arguments");
		bootargv[0] = argv[0];
		bootargv[1] = "/boot/boot";
		for(i = 2; i < argc; i++)
			bootargv[i] = argv[i];
		if(argc == 1)
			argc = 2;
		argv = bootargv;
	}
	guests = calloc((size_t)argc, sizeof *guests);
	jobs = calloc((size_t)argc, sizeof *jobs);
	if(guests == NULL || jobs == NULL)
		die("out of memory");
	count = 0;
	for(start = 1, end = 1; end <= argc; end++){
		if(end != argc && strcmp(argv[end], "--next"))
			continue;
		if(start == end)
			die("empty program after --next");
		guests[count].argc = end-start;
		guests[count].argv = argv+start;
		guests[count].bootstrap = startup && count == 0;
		jobs[count].run = execute;
		jobs[count].arg = &guests[count];
		jobs[count].status = 0;
		jobs[count].clone = cloneguest;
		jobs[count].start = startcpu;
		jobs[count].note = note;
		count++;
		start = end+1;
	}
	_Static_assert(NinevxUserTop == VXARM_USER_TOP, "9vx/VX address-space contract");
	VX(vxarm_create(&vm));
	status = ninevxboot(jobs, count, mappage, unmappage, root, startup);
	fprintf(stderr, "9vx: %u HVF preemptions, %u guest page faults resolved\n",
		preemptions, faults);
	VX(vxarm_destroy(vm));
	free(jobs);
	free(guests);
	free(bootargv);
	return status;
}

int
main(int argc, char **argv)
{
	int bundled;

	bundled = uibundlemain(kernelmain);
	if(bundled >= 0)
		return bundled;
	if(argc > 1 && !strcmp(argv[1], "--gui"))
		return uimain(argc-1, argv+1, kernelmain);
	return kernelmain(argc, argv);
}
