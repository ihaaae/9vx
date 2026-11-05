/* Exercise the unchanged ARM64 libthread across real RFMEM processes. */
#include <u.h>
#include <libc.h>
#include <thread.h>

static Channel *values;
static QLock gate;
static int total;

static void
worker(void *arg)
{
	int id = (uintptr)arg, i;
	for(i = 0; i < 80; i++){
		qlock(&gate);
		total += id;
		sleep(1);
		qunlock(&gate);
		sendul(values, id*1000+i);
	}
	threadexits(nil);
}

void
threadmain(int, char**)
{
	int i, a = 0, b = 0;
	ulong v;
	values = chancreate(sizeof(ulong), 0);
	if(proccreate(worker, (void*)3, 16384) < 0 ||
	   proccreate(worker, (void*)7, 16384) < 0)
		sysfatal("proccreate: %r");
	for(i = 0; i < 160; i++){
		v = recvul(values);
		if(v/1000 == 3 && v%1000 == a) a++;
		else if(v/1000 == 7 && v%1000 == b) b++;
		else sysfatal("channel value/order %lud", v);
	}
	if(a != 80 || b != 80 || total != 800)
		sysfatal("shared QLock total %d", total);
	print("libthread: 160 cross-process channel messages, total 800\n");
	threadexitsall(nil);
}
