#ifndef NINEVX_HOSTIO_H
#define NINEVX_HOSTIO_H

/*
 * HOSTIO(expr) evaluates expr on a host worker thread when called
 * on cpu0, so a blocking host call cannot stall guest scheduling.
 * The expression may call host APIs only: no kernel globals, locks
 * or error().  Its caller's stack and address-space aliases stay
 * alive until it completes.  errno travels with the call.
 */
void	hvfhostcall(void (^work)(void));

#define HOSTIO(expr) ({ \
	__block __typeof__(expr) result; \
	__block int hosterrno; \
	int callererrno = errno; \
	hvfhostcall(^{ errno = callererrno; result = (expr); hosterrno = errno; }); \
	errno = hosterrno; \
	result; \
})

#endif
