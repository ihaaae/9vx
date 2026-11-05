/*
 * ARM64 VX execution backend.
 *
 * Like VX32, the client supplies CPU state and memory mappings
 * and receives traps.  Hypervisor.framework and the EL1 bridge
 * are private.  One owner thread runs contexts; the client owns
 * scheduling and faults.
 */

#ifndef VX_ARM64_H
#define VX_ARM64_H

#include <stdint.h>

enum {
	VXARM_PAGE = 16384,
	VXARM_USER_TOP = 0x40000000,
};

/*
 * Same trap categories as VX32, without importing
 * its x86 register layout.
 */
enum {
	VXARM_INVALID = 6,
	VXARM_PAGEFAULT = 14,
	VXARM_TIMER = 0x100,
	VXARM_SYSCALL = 0x300,
};

typedef struct vxarm vxarm;
typedef struct vxarmcpu vxarmcpu;

struct vxarmcpu
{
	uint64_t	reg[31];
	uint64_t	sp;
	uint64_t	pc;
	uint64_t	psr;
	uint64_t	fpcr;
	uint64_t	fpsr;
	uint64_t	tpidr[2];
	uint64_t	simd[32][2];
	uint64_t	traperr;
	uint64_t	trapva;
	int	trapaccess;
	int	trapstage;
};

int	vxarm_create(vxarm**);
int	vxarm_destroy(vxarm*);

/*
 * vxarm_run returns one of the traps above, or -1 on host
 * failure with errno set.  The CPU state always describes EL0,
 * including when preempted inside the bridge.  A syscall PC
 * is past the SVC; a page-fault PC still names the faulting
 * instruction.
 */
int	vxarm_run(vxarm*, vxarmcpu*);

/*
 * Same permission bits as vx32.h: read=1, write=2, execute=4.
 */
int	vxarm_map(void*, uint64_t, int);
int	vxarm_unmap(uint64_t);

#endif
