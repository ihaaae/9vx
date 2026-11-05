#include "u.h"
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <signal.h>
#ifdef NINEVX_HVF
#include <poll.h>
#include <pthread.h>
#endif
#include "lib.h"
#include "mem.h"
#include "dat.h"
#include "fns.h"
#include "error.h"
#include "ip.h"
#include "devip.h"

#undef listen
#undef accept
#undef bind

static int
family(unsigned char *addr)
{
	if(isv4(addr))
		return AF_INET;
	return AF_INET6;
}

static int
addrlen(struct sockaddr_storage *ss)
{
	switch(ss->ss_family){
	case AF_INET:
		return sizeof(struct sockaddr_in);
	case AF_INET6:
		return sizeof(struct sockaddr_in6);
	}
	return 0;
}

void
osipinit(void)
{
#ifndef NINEVX_HVF
	char buf[1024];
#endif
	
	signal(SIGPIPE, SIG_IGN);
#ifndef NINEVX_HVF
	gethostname(buf, sizeof(buf));
	kstrdup(&sysname, buf);
#endif
}

int
so_socket(int type, unsigned char *addr)
{
	int fd, one;

	switch(type) {
	default:
		error("bad protocol type");
	case S_TCP:
		type = SOCK_STREAM;
		break;
	case S_UDP:
		type = SOCK_DGRAM;
		break;
	}

	fd = socket(family(addr), type, 0);
	if(fd < 0)
		oserror();

	one = 1;
#ifdef NINEVX_HVF
	if(type == SOCK_STREAM && setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (char*)&one, sizeof(one)) < 0){
#else
	if(setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (char*)&one, sizeof(one)) > 0){
#endif
		oserrstr();
		print("setsockopt: %r");
	}

#ifdef NINEVX_HVF
	if(fcntl(fd, F_SETFL, O_NONBLOCK) < 0){
		int saved = errno;
		close(fd);
		errno = saved;
		oserror();
	}
#endif
	return fd;
}


void
so_connect(int fd, unsigned char *raddr, unsigned short rport)
{
	struct sockaddr_storage ss;

	memset(&ss, 0, sizeof(ss));

	ss.ss_family = family(raddr);

	switch(ss.ss_family){
	case AF_INET:
		hnputs(&((struct sockaddr_in*)&ss)->sin_port, rport);
		v6tov4((unsigned char*)&((struct sockaddr_in*)&ss)->sin_addr.s_addr, raddr);
		break;
	case AF_INET6:
		hnputs(&((struct sockaddr_in6*)&ss)->sin6_port, rport);
		memcpy(&((struct sockaddr_in6*)&ss)->sin6_addr.s6_addr, raddr, sizeof(struct in6_addr));
		break;
	}

#ifdef NINEVX_HVF
	if(connect(fd, (struct sockaddr*)&ss, addrlen(&ss)) < 0){
		if(errno == EINPROGRESS){
			int err;
			socklen_t len = sizeof err;
			hvfwaitfd(fd, POLLOUT);
			if(getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0)
				oserror();
			if(err == 0)
				return;
			errno = err;
		}
		oserror();
	}
#else
	if(connect(fd, (struct sockaddr*)&ss, addrlen(&ss)) < 0)
		oserror();
#endif
}

void
so_getsockname(int fd, unsigned char *laddr, unsigned short *lport)
{
	socklen_t len;
	struct sockaddr_storage ss;

	len = sizeof(ss);
	if(getsockname(fd, (struct sockaddr*)&ss, &len) < 0)
		oserror();

	switch(ss.ss_family){
	case AF_INET:
		v4tov6(laddr, (unsigned char*)&((struct sockaddr_in*)&ss)->sin_addr.s_addr);
		*lport = nhgets(&((struct sockaddr_in*)&ss)->sin_port);
		break;
	case AF_INET6:
		memcpy(laddr, &((struct sockaddr_in6*)&ss)->sin6_addr.s6_addr, sizeof(struct in6_addr));
		*lport = nhgets(&((struct sockaddr_in6*)&ss)->sin6_port);
		break;
	default:
		error("not AF_INET or AF_INET6");
	}
}

void
so_listen(int fd)
{
	if(listen(fd, 5) < 0)
		oserror();
}

int
so_accept(int fd, unsigned char *raddr, unsigned short *rport)
{
	int nfd;
	socklen_t len;
	struct sockaddr_storage ss;

	len = sizeof(ss);
#ifdef NINEVX_HVF
	while((nfd = accept(fd, (struct sockaddr*)&ss, &len)) < 0){
		if(errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
			oserror();
		hvfwaitfd(fd, POLLIN);
		len = sizeof(ss);
	}
	if(fcntl(nfd, F_SETFL, O_NONBLOCK) < 0){
		int saved = errno;
		close(nfd);
		errno = saved;
		oserror();
	}
#else
	nfd = accept(fd, (struct sockaddr*)&ss, &len);
	if(nfd < 0)
		oserror();
#endif

	switch(ss.ss_family){
	case AF_INET:
		v4tov6(raddr, (unsigned char*)&((struct sockaddr_in*)&ss)->sin_addr.s_addr);
		*rport = nhgets(&((struct sockaddr_in*)&ss)->sin_port);
		break;
	case AF_INET6:
		memcpy(raddr, &((struct sockaddr_in6*)&ss)->sin6_addr.s6_addr, sizeof(struct in6_addr));
		*rport = nhgets(&((struct sockaddr_in6*)&ss)->sin6_port);
		break;
	default:
		error("not AF_INET or AF_INET6");
	}
	return nfd;
}

void
so_bind(int fd, int su, unsigned short port, unsigned char *addr)
{
	int i, one;
	struct sockaddr_storage ss;

	one = 1;
	if(setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (char*)&one, sizeof(one)) < 0){
		oserrstr();
		print("setsockopt: %r");
	}

	if(su) {
		for(i = 600; i < 1024; i++) {
			memset(&ss, 0, sizeof(ss));
			ss.ss_family = family(addr);

			switch(ss.ss_family){
			case AF_INET:
#ifdef NINEVX_HVF
				hnputs(&((struct sockaddr_in*)&ss)->sin_port, i);
				v6tov4((uchar*)&((struct sockaddr_in*)&ss)->sin_addr, addr);
#else
				((struct sockaddr_in*)&ss)->sin_port = i;
#endif
				break;
			case AF_INET6:
#ifdef NINEVX_HVF
				hnputs(&((struct sockaddr_in6*)&ss)->sin6_port, i);
				memcpy(&((struct sockaddr_in6*)&ss)->sin6_addr, addr, 16);
#else
				((struct sockaddr_in6*)&ss)->sin6_port = i;
#endif
				break;
			}

			if(bind(fd, (struct sockaddr*)&ss, addrlen(&ss)) >= 0)	
				return;
		}
		oserror();
	}

	memset(&ss, 0, sizeof(ss));
	ss.ss_family = family(addr);

	switch(ss.ss_family){
	case AF_INET:
		hnputs(&((struct sockaddr_in*)&ss)->sin_port, port);
#ifdef NINEVX_HVF
		v6tov4((uchar*)&((struct sockaddr_in*)&ss)->sin_addr, addr);
#endif
		break;
	case AF_INET6:
		hnputs(&((struct sockaddr_in6*)&ss)->sin6_port, port);
#ifdef NINEVX_HVF
		memcpy(&((struct sockaddr_in6*)&ss)->sin6_addr, addr, 16);
#endif
		break;
	}

	if(bind(fd, (struct sockaddr*)&ss, addrlen(&ss)) < 0)
		oserror();
}

int
so_gethostbyname(char *host, char**hostv, int n)
{
	int i;
	char buf[32];
	unsigned char *p;
	struct hostent *hp;

	hp = gethostbyname(host);
	if(hp == 0)
		return 0;

	for(i = 0; hp->h_addr_list[i] && i < n; i++) {
		p = (unsigned char*)hp->h_addr_list[i];
		sprint(buf, "%d.%d.%d.%d", p[0], p[1], p[2], p[3]);
		hostv[i] = strdup(buf);
		if(hostv[i] == 0)
			break;
	}
	return i;
}

#ifdef NINEVX_HVF
/* Resolver workers own only libc memory and a pipe. They never enter the
 * kernel, and can finish safely after a guest note cancels the request. */
typedef struct Lookup Lookup;
struct Lookup { int refs, ready, notify; char *host; char address[INET6_ADDRSTRLEN]; };
static void lookuprelease(Lookup *q) {
	if(__atomic_sub_fetch(&q->refs, 1, __ATOMIC_ACQ_REL) == 0){
		free(q->host);
		free(q);
	}
}
static void *resolve(void *arg) {
	Lookup *q = arg;
	struct addrinfo hints = {0}, *all, *p;
	hints.ai_socktype = SOCK_STREAM;
	if(getaddrinfo(q->host, nil, &hints, &all) == 0){
		/* Preserve the old IPv4 preference, but allow IPv6-only names. */
		for(int pass=0; pass<2 && !q->address[0]; pass++)
			for(p=all; p; p=p->ai_next){
				int af = pass == 0 ? AF_INET : AF_INET6;
				if(p->ai_family != af) continue;
				void *addr = af == AF_INET ?
					(void*)&((struct sockaddr_in*)p->ai_addr)->sin_addr :
					(void*)&((struct sockaddr_in6*)p->ai_addr)->sin6_addr;
				if(inet_ntop(af, addr, q->address, sizeof q->address)) break;
			}
		freeaddrinfo(all);
	}
	__atomic_store_n(&q->ready, 1, __ATOMIC_RELEASE);
	(void)write(q->notify, "r", 1);
	close(q->notify);
	lookuprelease(q);
	return nil;
}
char *hostlookup(char *host) {
	Lookup *q = calloc(1, sizeof *q);
	if(!q) error(Enomem);
	q->host = strdup(host);
	if(!q->host){ free(q); error(Enomem); }
	int fd[2];
	if(pipe(fd) < 0){ free(q->host); free(q); oserror(); }
	q->notify = fd[1];
	q->refs = 2;
	pthread_t thread;
	int err = pthread_create(&thread, nil, resolve, q);
	if(err){
		close(fd[0]); close(fd[1]);
		lookuprelease(q); lookuprelease(q);
		errno = err; oserror();
	}
	pthread_detach(thread);
	if(waserror()){
		close(fd[0]); lookuprelease(q); nexterror();
	}
	while(!__atomic_load_n(&q->ready, __ATOMIC_ACQUIRE))
		hvfwaitfd(fd[0], POLLIN);
	char *address = q->address[0] ? strdup(q->address) : nil;
	poperror();
	close(fd[0]); lookuprelease(q);
	return address;
}
#else
char*
hostlookup(char *host)
{
	char buf[INET6_ADDRSTRLEN];
	uchar *p;
	struct hostent *he;
	struct addrinfo *result;

	he = gethostbyname(host);
	if(he != 0 && he->h_addr_list[0]) {
		p = (uchar*)he->h_addr_list[0];
		sprint(buf, "%ud.%ud.%ud.%ud", p[0], p[1], p[2], p[3]);
	} else if(getaddrinfo(host, NULL, NULL, &result) == 0) {
		switch (result->ai_family) {
		case AF_INET:
			inet_ntop(AF_INET, &((struct sockaddr_in*)result->ai_addr)->sin_addr, buf, sizeof(buf));
			break;
		case AF_INET6:
			inet_ntop(AF_INET6, &((struct sockaddr_in6*)result->ai_addr)->sin6_addr, buf, sizeof(buf));
			break;
		default:
			return nil;
		}
	} else
		return nil;

	return strdup(buf);
}
#endif

int
so_getservbyname(char *service, char *net, char *port)
{
	struct servent *s;

	s = getservbyname(service, net);
	if(s == 0)
		return -1;

	sprint(port, "%d", nhgets(&s->s_port));
	return 0;
}

int
so_send(int fd, void *d, int n, int f)
{
#ifdef NINEVX_HVF
	int r;
	while((r = send(fd, d, n, f)) < 0){
		if(errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
			return -1;
		hvfwaitfd(fd, POLLOUT);
	}
	return r;
#else
	return send(fd, d, n, f);
#endif
}

int
so_recv(int fd, void *d, int n, int f)
{
#ifdef NINEVX_HVF
	int r;
	while((r = recv(fd, d, n, f)) < 0){
		if(errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
			return -1;
		hvfwaitfd(fd, POLLIN);
	}
	return r;
#else
	return recv(fd, d, n, f);
#endif
}

#ifdef NINEVX_HVF
void so_shutdown(int fd) {
	if(shutdown(fd, SHUT_RDWR) < 0)
		oserror();
}
#endif
