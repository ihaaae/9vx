#ifndef NINEVX_HVF_KERNEL_H
#define NINEVX_HVF_KERNEL_H

#include <stdint.h>
#include <stddef.h>
#include "../../libvx32/arm64.h"

/*
 * Match 9vx/main.c and a/mem.h; HVF retains its 16 KiB page granule.
 */
enum {
	NinevxMemory = 256*1024*1024,
	NinevxProcesses = (100+5*(NinevxMemory/(1024*1024)) < 2000 ?
		100+5*(NinevxMemory/(1024*1024)) : 2000),
	NinevxUserTop = 0x40000000,
	NinevxStackSize = 16*1024*1024,
	NinevxStackBase = NinevxUserTop-NinevxStackSize,
};

/*
 * One guest program, as seen by the kernel.  The loader in
 * main.c supplies the callbacks; the kernel owns scheduling.
 */
typedef struct NinevxJob NinevxJob;
struct NinevxJob
{
	void	(*run)(void*);
	void	*arg;
	int	status;
	void*	(*clone)(void*);
	void	(*start)(void*, uint64_t, uint64_t, uint64_t);
	int	(*note)(void*, uint64_t, const char*, int);
};

/*
 * One owner thread, one vCPU, multiple kernel-scheduled user contexts.
 */
int	ninevxoptions(int, char**, const char**);
int	ninevxboot(NinevxJob*, unsigned, void (*)(void*, uint64_t, int),
		void (*)(uint64_t), const char*, int);
void	ninevxreset(void);
int	ninevxexecoverlap(uint64_t, uint64_t);
unsigned	ninevxnargs(uint64_t);
void	ninevxregion(uint64_t, uint64_t, int);
void*	ninevxpointer(uint64_t, uint64_t);
int	ninevxfault(uint64_t, int, int);
int64_t	ninevxcall(uint64_t, const uint64_t[5]);
void	ninevxyield(void);
void	ninevxnotify(void);
void	ninevxdebug(vxarmcpu*);
void	ninevxtos(uint64_t);
void	ninevxexit(const char*, int) __attribute__((noreturn));

#endif
