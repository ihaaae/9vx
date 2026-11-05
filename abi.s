TEXT unknownsyscall(SB), 1, $0
	MOV $255, R0
	SVC
	RETURN

/* Skip number and padding, leaving the syscall arguments at SP+8. */
TEXT rawcall(SB), 1, $0
	ADD $16, RSP
	SVC
	SUB $16, RSP
	RETURN

TEXT debugspin(SB), 1, $0
	MOV $0x12345, R0
TEXT debugloop(SB), 1, $0
	B debugloop(SB)
TEXT debugresume(SB), 1, $0
	FMOVD F0, fpresult(SB)
	RETURN
GLOBL fpresult(SB), $8
