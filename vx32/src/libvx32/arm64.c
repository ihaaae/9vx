/*
 * ARM64 execution through Hypervisor.framework.
 *
 * The guest runs at EL0 under a tiny EL1 exception bridge
 * (arm64-bridge.S) that is copied into its own page.  Every
 * synchronous exception from EL0 goes to the bridge, which
 * immediately issues HVC so that the host sees the trap.
 * Stage 1 translation is a fixed identity map; stage 2 holds
 * the client's per-process pages and permissions.
 */

#include "arm64.h"
#include <Hypervisor/Hypervisor.h>
#include <errno.h>
#include <libkern/OSCacheControl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

/*
 * Stage 1 level 2 block descriptor (16K granule, 32M blocks).
 */
#define	PTEVALID	(1ULL<<0)
#define	PTEUSER		(1ULL<<6)	/* AP[1]: EL0 may access */
#define	PTERONLY	(1ULL<<7)	/* AP[2]: read only */
#define	PTEINNER	(3ULL<<8)	/* SH: inner shareable */
#define	PTEAF		(1ULL<<10)	/* access flag */
#define	PTEPXN		(1ULL<<53)	/* EL1 may not execute */
#define	PTEUXN		(1ULL<<54)	/* EL0 may not execute */
#define	PTENORMAL	(PTEVALID|PTEAF|PTEINNER)	/* MAIR attribute 0 */
#define	BLOCKSIZE	(32*1024*1024)

/*
 * TCR_EL1: 31-bit TTBR0 region with a 16K granule,
 * write-back cacheable inner shareable walks, no TTBR1.
 */
#define	TCRT0SZ		33
#define	TCRIRGN0	(1ULL<<8)
#define	TCRORGN0	(1ULL<<10)
#define	TCRSH0		(3ULL<<12)
#define	TCRTG0		(2ULL<<14)
#define	TCREPD1		(1ULL<<23)

/*
 * SCTLR_EL1: the ARMv8.0 RES1 bits, MMU, D-cache and I-cache on.
 */
#define	SCTLRRES1	0x30d00800
#define	SCTLRM		(1<<0)
#define	SCTLRC		(1<<2)
#define	SCTLRI		(1<<12)

#define	CPACRFPEN	(3ULL<<20)	/* no FP/SIMD traps */
#define	MAIRNORMAL	0xff		/* attribute 0: write-back normal memory */
#define	PSREL1H		0x3c5		/* EL1h, DAIF masked */
#define	PSRMODE		15		/* M[3:0]; 0 is EL0t */
#define	PSRFLAGS	0xf0000000	/* NZCV */

/*
 * ESR exception classes.
 */
enum {
	EcSvc = 0x15,
	EcHvc = 0x16,
	EcIabort = 0x20,	/* from a lower EL */
	EcDabort = 0x24,	/* from a lower EL */
};
#define	ESRWNR		(1ULL<<6)	/* data abort was a write */

extern const char guest_start[], guest_vectors[], guest_hvc[], guest_end[];

static const uint64_t bridgebase = VXARM_USER_TOP;
static const uint64_t tablebase = VXARM_USER_TOP + VXARM_PAGE;

struct vxarm
{
	hv_vcpu_t	cpu;
	hv_vcpu_exit_t	*event;
	void		*bridge;
	void		*table;
	pthread_t	timer;
	atomic_bool	stop;
	atomic_bool	running;
	_Atomic hv_return_t	timererr;
};

static uint64_t
bridgeaddr(const char *p)
{
	return bridgebase + (uintptr_t)p - (uintptr_t)guest_start;
}

/*
 * Preemption timer.  hv_vcpus_exit forces the owner's
 * hv_vcpu_run to return; vxarm_run reports VXARM_TIMER.
 */
static void*
tick(void *arg)
{
	vxarm *v;
	hv_return_t e;

	v = arg;
	while(!atomic_load(&v->stop)){
		usleep(5000);
		/* Don't consume a quantum while the owner installs an address space. */
		if(atomic_load(&v->running)){
			e = hv_vcpus_exit(&v->cpu, 1);
			if(e != HV_SUCCESS)
				atomic_store(&v->timererr, e);
		}
	}
	return NULL;
}

#define TRY(call) do { status = (call); if(status != HV_SUCCESS) goto fail; } while(0)

int
vxarm_create(vxarm **out)
{
	hv_return_t status;
	int vm, cpu;
	vxarm *v;
	size_t n;
	uint64_t *table;
	unsigned i;

	status = HV_NO_RESOURCES;
	vm = 0;
	cpu = 0;
	*out = NULL;
	v = calloc(1, sizeof *v);
	if(v == NULL)
		return status;
	v->bridge = mmap(NULL, VXARM_PAGE, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANON, -1, 0);
	v->table = mmap(NULL, VXARM_PAGE, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANON, -1, 0);
	if(v->bridge == MAP_FAILED || v->table == MAP_FAILED)
		goto fail;
	n = (uintptr_t)guest_end - (uintptr_t)guest_start;
	if(n > VXARM_PAGE){
		status = HV_BAD_ARGUMENT;
		goto fail;
	}
	memcpy(v->bridge, guest_start, n);
	sys_icache_invalidate(v->bridge, n);

	/*
	 * Stage 1: cacheable identity map with an EL1-only exception bridge.
	 * Stage 2: the client's per-process pages and read/write/execute policy.
	 */
	table = v->table;
	for(i = 0; i < VXARM_USER_TOP/BLOCKSIZE; i++)
		table[i] = (uint64_t)i*BLOCKSIZE | PTENORMAL | PTEUSER | PTEPXN;
	table[VXARM_USER_TOP/BLOCKSIZE] = bridgebase | PTENORMAL | PTERONLY | PTEUXN;

	TRY(hv_vm_create(NULL));
	vm = 1;
	TRY(hv_vm_map(v->bridge, bridgebase, VXARM_PAGE, HV_MEMORY_READ|HV_MEMORY_EXEC));
	TRY(hv_vm_map(v->table, tablebase, VXARM_PAGE, HV_MEMORY_READ));
	TRY(hv_vcpu_create(&v->cpu, &v->event, NULL));
	cpu = 1;
	TRY(hv_vcpu_set_vtimer_mask(v->cpu, true));
	TRY(hv_vcpu_set_sys_reg(v->cpu, HV_SYS_REG_MAIR_EL1, MAIRNORMAL));
	TRY(hv_vcpu_set_sys_reg(v->cpu, HV_SYS_REG_TCR_EL1,
		TCRT0SZ|TCRTG0|TCRSH0|TCRORGN0|TCRIRGN0|TCREPD1));
	TRY(hv_vcpu_set_sys_reg(v->cpu, HV_SYS_REG_TTBR0_EL1, tablebase));
	TRY(hv_vcpu_set_sys_reg(v->cpu, HV_SYS_REG_SCTLR_EL1, SCTLRRES1|SCTLRI|SCTLRC|SCTLRM));
	TRY(hv_vcpu_set_sys_reg(v->cpu, HV_SYS_REG_CPACR_EL1, CPACRFPEN));
	TRY(hv_vcpu_set_sys_reg(v->cpu, HV_SYS_REG_VBAR_EL1, bridgeaddr(guest_vectors)));
	if(pthread_create(&v->timer, NULL, tick, v)){
		status = HV_NO_RESOURCES;
		goto fail;
	}
	*out = v;
	return HV_SUCCESS;

fail:
	if(cpu)
		hv_vcpu_destroy(v->cpu);
	if(vm)
		hv_vm_destroy();
	if(v->bridge != MAP_FAILED)
		munmap(v->bridge, VXARM_PAGE);
	if(v->table != MAP_FAILED)
		munmap(v->table, VXARM_PAGE);
	free(v);
	return status;
}

#undef TRY

int
vxarm_destroy(vxarm *v)
{
	hv_return_t status, vmstatus;

	atomic_store(&v->stop, true);
	pthread_join(v->timer, NULL);
	status = hv_vcpu_destroy(v->cpu);
	vmstatus = hv_vm_destroy();
	munmap(v->bridge, VXARM_PAGE);
	munmap(v->table, VXARM_PAGE);
	free(v);
	return status != HV_SUCCESS ? status : vmstatus;
}

int
vxarm_map(void *host, uint64_t address, int permissions)
{
	return hv_vm_map(host, address, VXARM_PAGE,
		((permissions&1) ? HV_MEMORY_READ : 0) |
		((permissions&2) ? HV_MEMORY_WRITE : 0) |
		((permissions&4) ? HV_MEMORY_EXEC : 0));
}

int
vxarm_unmap(uint64_t address)
{
	return hv_vm_unmap(address, VXARM_PAGE);
}

/*
 * The public CPU is an EL0 context, not a dump of our exception
 * machinery.  As with vxproc_run, the caller can inspect and
 * change it after every return.
 */
#define TRY(call) do { if((call) != HV_SUCCESS){ errno = EIO; return -1; } } while(0)

int
vxarm_run(vxarm *v, vxarmcpu *s)
{
	int trap;
	unsigned i, ec;
	uint64_t psr, esr, origin;
	hv_return_t status;

	for(i = 0; i < 31; i++)
		TRY(hv_vcpu_set_reg(v->cpu, HV_REG_X0+i, s->reg[i]));
	TRY(hv_vcpu_set_sys_reg(v->cpu, HV_SYS_REG_SP_EL0, s->sp));
	TRY(hv_vcpu_set_sys_reg(v->cpu, HV_SYS_REG_ELR_EL1, s->pc));
	TRY(hv_vcpu_set_sys_reg(v->cpu, HV_SYS_REG_SPSR_EL1, s->psr & PSRFLAGS));
	TRY(hv_vcpu_set_reg(v->cpu, HV_REG_FPCR, s->fpcr));
	TRY(hv_vcpu_set_reg(v->cpu, HV_REG_FPSR, s->fpsr));
	TRY(hv_vcpu_set_sys_reg(v->cpu, HV_SYS_REG_TPIDR_EL0, s->tpidr[0]));
	TRY(hv_vcpu_set_sys_reg(v->cpu, HV_SYS_REG_TPIDRRO_EL0, s->tpidr[1]));
	for(i = 0; i < 32; i++){
		hv_simd_fp_uchar16_t q;

		memcpy(&q, s->simd[i], sizeof q);
		TRY(hv_vcpu_set_simd_fp_reg(v->cpu, HV_SIMD_FP_REG_Q0+i, q));
	}
	TRY(hv_vcpu_set_reg(v->cpu, HV_REG_PC, bridgebase));
	TRY(hv_vcpu_set_reg(v->cpu, HV_REG_CPSR, PSREL1H));

	esr = 0;
	s->traperr = s->trapva = 0;
	s->trapaccess = s->trapstage = 0;
	for(;;){
		TRY(atomic_load(&v->timererr));
		atomic_store(&v->running, true);
		status = hv_vcpu_run(v->cpu);
		atomic_store(&v->running, false);
		TRY(status);
		TRY(hv_vcpu_get_reg(v->cpu, HV_REG_CPSR, &psr));
		if(v->event->reason == HV_EXIT_REASON_CANCELED){
			/*
			 * Finish the tiny bridge before exposing a preemption.
			 * In particular, do not lose an SVC interrupted before its HVC.
			 */
			if((psr & PSRMODE) != 0)
				continue;
			trap = VXARM_TIMER;
			break;
		}
		if(v->event->reason != HV_EXIT_REASON_EXCEPTION){
			errno = EIO;
			return -1;
		}
		esr = v->event->exception.syndrome;
		ec = esr >> 26;
		trap = VXARM_INVALID;
		if((psr & PSRMODE) == 0 && (ec == EcIabort || ec == EcDabort)){
			/* stage 2 fault taken directly from EL0 */
			trap = VXARM_PAGEFAULT;
			s->trapstage = 2;
			s->trapva = v->event->exception.physical_address;
		}else if(ec == EcHvc && (esr & 0xffff) == 1){
			/* the bridge forwarded an EL0 exception */
			TRY(hv_vcpu_get_sys_reg(v->cpu, HV_SYS_REG_SPSR_EL1, &origin));
			TRY(hv_vcpu_get_sys_reg(v->cpu, HV_SYS_REG_ESR_EL1, &esr));
			if((origin & PSRMODE) == 0){
				ec = esr >> 26;
				if(ec == EcSvc)
					trap = VXARM_SYSCALL;
				else if(ec == EcIabort || ec == EcDabort){
					trap = VXARM_PAGEFAULT;
					s->trapstage = 1;
					TRY(hv_vcpu_get_sys_reg(v->cpu, HV_SYS_REG_FAR_EL1, &s->trapva));
				}
			}
		}
		s->traperr = esr;
		if(trap == VXARM_PAGEFAULT)
			s->trapaccess = (esr >> 26) == EcIabort ? 4 : (esr & ESRWNR) ? 2 : 1;
		break;
	}

	for(i = 0; i < 31; i++)
		TRY(hv_vcpu_get_reg(v->cpu, HV_REG_X0+i, &s->reg[i]));
	TRY(hv_vcpu_get_sys_reg(v->cpu, HV_SYS_REG_SP_EL0, &s->sp));
	if((psr & PSRMODE) == 0){
		TRY(hv_vcpu_get_reg(v->cpu, HV_REG_PC, &s->pc));
		s->psr = psr;
	}else{
		TRY(hv_vcpu_get_sys_reg(v->cpu, HV_SYS_REG_ELR_EL1, &s->pc));
		TRY(hv_vcpu_get_sys_reg(v->cpu, HV_SYS_REG_SPSR_EL1, &s->psr));
	}
	TRY(hv_vcpu_get_reg(v->cpu, HV_REG_FPCR, &s->fpcr));
	TRY(hv_vcpu_get_reg(v->cpu, HV_REG_FPSR, &s->fpsr));
	TRY(hv_vcpu_get_sys_reg(v->cpu, HV_SYS_REG_TPIDR_EL0, &s->tpidr[0]));
	TRY(hv_vcpu_get_sys_reg(v->cpu, HV_SYS_REG_TPIDRRO_EL0, &s->tpidr[1]));
	for(i = 0; i < 32; i++){
		hv_simd_fp_uchar16_t q;

		TRY(hv_vcpu_get_simd_fp_reg(v->cpu, HV_SIMD_FP_REG_Q0+i, &q));
		memcpy(s->simd[i], &q, sizeof q);
	}
	return trap;
}
