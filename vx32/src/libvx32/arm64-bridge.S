//
// VX ARM64 EL1 exception bridge.
//
// arm64.c copies this code into a page of its own and maps it at
// VXARM_USER_TOP, so it must be position-independent; the host
// never executes it.  Guest code runs at EL0.  Entering at
// _guest_start erets to the EL0 context in ELR_EL1/SPSR_EL1.
// Every synchronous exception from EL0 issues HVC #1 so that
// the host sees it; any other exception is a bridge bug.
//

	.text
	.balign	16384
	.globl	_guest_start, _guest_end, _guest_vectors, _guest_user
	.globl	_guest_after_first, _guest_after_second, _guest_loop, _guest_hvc
_guest_start:
	eret

// VBAR_EL1: 16 vectors of 128 bytes each.
	.balign	2048
_guest_vectors:
	.rept	8
	b	bad_exception
	.space	124
	.endr
	b	sync_exception		// lower EL, AArch64, synchronous
	.space	124
	.rept	7
	b	bad_exception
	.space	124
	.endr

sync_exception:
_guest_hvc:
	hvc	#1
	eret

bad_exception:
	hvc	#0xbad
	b	bad_exception

// EL0 test program used only by probe.c.
_guest_user:
	svc	#0x42
_guest_after_first:
	add	x0, x0, #7
	svc	#0x43
_guest_after_second:
_guest_loop:
	add	x20, x20, #1
	b	_guest_loop
_guest_end:
