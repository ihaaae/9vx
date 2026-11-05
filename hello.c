/* Build with the stock 9front ARM64 compiler and libc. */
#include <u.h>
#include <libc.h>

static volatile ulong initialized = 0x1234abcd;
static volatile uchar zeros[65537];
static volatile ulong counter;
extern void unknownsyscall(void);
static int alarms;

static int
onote(void*, char *s)
{
	if(strcmp(s, "alarm") == 0){
		alarms++;
		return 1;
	}
	return 0;
}

void
main(int argc, char **argv)
{
	int i;
	char local[] = "hello from 9front arm64\n";

	if(initialized != 0x1234abcd)
		exits("data");
	for(i = 0; i < sizeof zeros; i++)
		if(zeros[i] != 0)
			exits("bss");
	zeros[8192] = 93;
	if(argc > 1 && strcmp(argv[1], "alarm") == 0){
		vlong start = nsec();
		atnotify(onote, 1);
		alarm(40);
		sleep(1000);
		if(alarms != 1 || nsec()-start > 900000000LL)
			exits("alarm delivery");
		alarm(30);
		sleep(1000);
		if(alarms != 2)
			exits("note return");
		print("two alarms returned through noted\n");
		exits(nil);
	}
	if(argc > 1 && strcmp(argv[1], "shared") == 0){
		int pid = rfork(RFPROC|RFMEM|RFFDG);
		void *tag = (void*)0x123456789abcULL;
		Waitmsg *w;
		if(pid < 0) sysfatal("shared fork: %r");
		if(pid == 0){
			initialized = 87;
			zeros[8192] = 41;
			if(rendezvous(tag, (void*)0x112233445566ULL) != (void*)0x776655443322ULL)
				exits("child rendezvous width");
			exits(nil);
		}
		if(rendezvous(tag, (void*)0x776655443322ULL) != (void*)0x112233445566ULL)
			exits("parent rendezvous width");
		w = wait();
		if(w == nil || w->pid != pid || w->msg[0] || initialized != 87 || zeros[8192] != 41)
			exits("shared memory visibility");
		free(w);
		print("shared memory and 64-bit rendezvous survived\n");
		exits(nil);
	}
	if(argc > 1 && strcmp(argv[1], "stdin") == 0){
		char buf[64];
		int n = read(0, buf, sizeof buf);
		if(n <= 0 || write(1, buf, n) != n)
			exits("console input");
		exits(nil);
	}
	if(argc > 1 && strcmp(argv[1], "burst") == 0){
		for(i = 0; i < sizeof zeros; i++)
			zeros[i] = (i*17+3)%251;
		if(write(1, (void*)zeros, sizeof zeros) != sizeof zeros)
			exits("pipe burst write");
		exits(nil);
	}
	if(argc > 1 && strcmp(argv[1], "fork") == 0){
		int pid, fd;
		volatile ulong stackmark = 17;
		Waitmsg *w;
		char *value;
		char *av[] = {"missing", nil};
		fd = dup(1, -1);
		if(fd < 3 || close(fd) < 0)
			exits("dup negative target");
		if(putenv("probe", "parent") < 0)
			exits("environment");
		pid = rfork(RFPROC|RFFDG|RFENVG|RFNAMEG);
		if(pid < 0)
			exits("rfork");
		if(pid == 0){
			initialized = 42;
			zeros[8192] = 71;
			stackmark = 71;
			if(putenv("probe", "child") < 0)
				exits("child environment");
			exits(nil);
		}
		w = wait();
		if(w == nil || w->pid != pid || w->msg[0])
			exits("wait");
		free(w);
		value = getenv("probe");
		if(initialized != 0x1234abcd || zeros[8192] != 93 || stackmark != 17 ||
		   value == nil || strcmp(value, "parent"))
			exits("fork isolation");
		free(value);
		if(exec("/missing", av) != -1)
			exits("failed exec returned success");
		print("fork isolation and failed exec survived\n");
		exits(nil);
	}
	if(argc > 1 && strcmp(argv[1], "textwrite") == 0){
		volatile ulong *volatile target = (ulong*)main;
		*target = 0;
	}
	if(argc > 1 && strcmp(argv[1], "badload") == 0)
		counter = *(volatile ulong*)0xdeadbeef;
	if(argc > 1 && strcmp(argv[1], "bridge") == 0)
		counter = *(volatile ulong*)0x40000000;
	if(argc > 1 && strcmp(argv[1], "noexec") == 0){
		void (*volatile fn)(void) = (void (*)(void))zeros;
		fn();
	}
	if(argc > 2 && strcmp(argv[1], "isolate") == 0){
		ulong token = atoi(argv[2]);
		double value = token + 0.5;
		char line[64];
		volatile ulong saved[8];
		initialized = token;
		for(i = 0; i < 8; i++)
			saved[i] = token*17 + i;
		for(i = 0; i < sizeof zeros; i++)
			zeros[i] = (token+i)%251;
		snprint(line, sizeof line, "job %ud start\n", token);
		write(1, line, strlen(line));
		/* No system calls: progress by other jobs requires forced HVF exit. */
		for(counter = 0; counter < 20000000; counter++)
			value += 0.25;
		if(counter != 20000000 || value != token + 5000000.5 || initialized != token)
			exits("context corruption");
		for(i = 0; i < 8; i++)
			if(saved[i] != token*17+i)
				exits("stack corruption");
		for(i = 0; i < sizeof zeros; i++)
			if(zeros[i] != (token+i)%251)
				exits("address space corruption");
		snprint(line, sizeof line, "job %ud done\n", token);
		write(1, line, strlen(line));
		exits(nil);
	}
	if(argc > 1 && strcmp(argv[1], "fail") == 0)
		exits("requested failure");
	if(argc > 1 && strcmp(argv[1], "badfd") == 0){
		if(write(99, local, sizeof local - 1) != -1)
			exits("bad fd accepted");
		exits(nil);
	}
	if(argc > 1 && strcmp(argv[1], "badptr") == 0){
		if(write(1, (void*)0xdeadbeef, 8) != -1)
			exits("bad pointer accepted");
		exits(nil);
	}
	if(argc > 1 && strcmp(argv[1], "badexit") == 0)
		exits((char*)0xdeadbeef);
	if(argc > 1 && strcmp(argv[1], "recover") == 0){
		for(i = 0; i < 64; i++)
			if(write(99, local, sizeof local - 1) != -1)
				exits("error recovery");
	}
	if(argc > 1 && strcmp(argv[1], "offsets") == 0){
		if(pwrite(1, local, sizeof local - 1, -0x100000000LL) != -1)
			exits("negative offset accepted");
		if(pwrite(1, local, sizeof local - 1, 0x100000001LL) != sizeof local - 1)
			exits("64-bit offset rejected");
		exits(nil);
	}
	if(argc > 1 && strcmp(argv[1], "unsupported") == 0)
		unknownsyscall();
	if(write(1, local, sizeof local - 1) != sizeof local - 1)
		exits("short write");
	for(i = 1; i < argc; i++){
		if(write(1, argv[i], strlen(argv[i])) != strlen(argv[i]))
			exits("argument write");
		write(1, "\n", 1);
	}
	exits("");
}
