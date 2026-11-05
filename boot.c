/* ARM64 hosted bootstrap: original 9vx's /srv/boot -> stock init contract. */
#include <u.h>
#include <libc.h>

static void
publish(int fd)
{
	int srv = create("/srv/boot", OWRITE, 0600);
	if(srv < 0 || fprint(srv, "%d", fd) < 0)
		sysfatal("publish /srv/boot: %r");
	close(srv);
}

static void
flushroot(void)
{
	int fd;
	char *pid = getenv("bootfspid"), path[80];
	/* hjfs halt completes two synchronous flushes before exiting. Its
	 * console output is diagnostic stderr, not a reply on the command fd. */
	if(pid){
		snprint(path, sizeof path, "#p/%s/status", pid);
		fd = open("/srv/bootfs.cmd", OWRITE);
		if(fd < 0 || write(fd, "halt\n", 5) != 5)
			sysfatal("halt boot filesystem: %r");
		close(fd);
		while(access(path, AEXIST) == 0) sleep(20);
		free(pid);
	}
}

static void
halt(void)
{
	int fd;
	flushroot();
	fd = open("#c/reboot", OWRITE);
	if(fd < 0 || write(fd, "halt", 4) != 4) sysfatal("halt: %r");
	for(;;) sleep(1000);
}

/* Keep boot's environment and filesystem-server identity across init/newns.
 * The host requests shutdown; the guest owns filesystem shutdown policy. */
static void
power(void)
{
	int p[2], fd, pid;
	char request;
	if(pipe(p) < 0) sysfatal("power pipe: %r");
	fd = create("#s/power", OWRITE, 0600);
	if(fd < 0 || fprint(fd, "%d", p[0]) < 0) sysfatal("publish power: %r");
	close(fd);
	pid = rfork(RFPROC|RFFDG|RFNAMEG|RFENVG|RFNOTEG);
	if(pid < 0) sysfatal("power fork: %r");
	if(pid == 0){
		close(p[0]);
		if(read(p[1], &request, 1) == 1 && request == 'h'){
			flushroot();
			if(write(p[1], "ok", 2) != 2) sysfatal("power reply: %r");
		}
		remove("#s/power");
		exits(nil);
	}
	close(p[0]); close(p[1]);
}

void
main(int argc, char **argv)
{
	char *method = getenv("bootmethod"), *disk = getenv("bootdisk"), *command = nil;
	char *root = "#Z", *spec = getenv("nobootprompt"), *init = getenv("init");
	int fd, p[2], pid;

	quotefmtinstall();
	if(method == nil && spec && *spec){
		method = spec;
		char *path = strchr(spec, '!');
		if(path){
			*path++ = 0;
			if(strcmp(method, "local") == 0) root = path;
			else disk = path;
		}
	}
	if(method == nil) method = "local";
	ARGBEGIN {
	case 'm': method = EARGF(sysfatal("missing method")); break;
	case 'd': disk = EARGF(sysfatal("missing disk")); break;
	case 'i': command = EARGF(sysfatal("missing init command")); break;
	case 'h': halt(); break;
	default: sysfatal("usage: boot [-m local|hjfs|iso] [-d guest-image] [-i init-command] | -h");
	} ARGEND;
	if(argc || (strcmp(method, "local") && strcmp(method, "hjfs") && strcmp(method, "iso")))
		sysfatal("bad boot method or arguments");
	if(strcmp(method, "local") == 0){
		if(disk) sysfatal("local boot does not take a disk");
		fd = open("#~/mntloop", ORDWR);
		if(fd < 0 || write(fd, root, strlen(root)) != strlen(root)) sysfatal("local root: %r");
	}else{
		if(disk == nil) sysfatal("disk boot requires -d; images are never automatically formatted");
		if(strncmp(disk, "#S/", 3) != 0){
			fd = open("#S/sdctl", OWRITE);
			if(fd < 0 || fprint(fd, "loop %s %q", strcmp(method, "iso") ? "rw" : "ro", disk) < 0)
				sysfatal("attach disk: %r");
			close(fd);
			disk = "#S/sd00/data";
		}
		if(pipe(p) < 0) sysfatal("filesystem pipe: %r");
		pid = rfork(RFPROC|RFFDG|RFNAMEG|RFENVG);
		if(pid < 0) sysfatal("filesystem fork: %r");
		if(pid == 0){
			close(p[0]); dup(p[1], 0); dup(p[1], 1); close(p[1]);
			if(strcmp(method, "hjfs") == 0)
				execl("/boot/hjfs", "hjfs", "-s", "-S", "-m", "8", "-n", "bootfs", "-f", disk, nil);
			else
				execl("/boot/9660srv", "9660srv", "-s", "-f", disk, nil);
			sysfatal("start filesystem: %r");
		}
		close(p[1]); fd = p[0];
		if(strcmp(method, "hjfs") == 0){
			char id[32];
			snprint(id, sizeof id, "%d", pid);
			putenv("bootfspid", id);
		}
	}
	publish(fd);
	if(mount(fd, -1, "/root", MREPL|MCREATE, "") < 0) sysfatal("mount root: %r");
	close(fd);
	if(bind("/root", "/", MAFTER) < 0) sysfatal("bind root: %r");
	putenv("bootmethod", method);
	power();
	fprint(2, "boot: %s root published; starting /arm64/init\n", method);
	if(command) execl("/arm64/init", "init", "-t", command, nil);
	else if(init && *init){
		char *av[32];
		int n = tokenize(init, av, nelem(av)-1);
		av[n] = nil;
		if(n) exec(av[0], av);
	}else execl("/arm64/init", "init", "-t", nil);
	sysfatal("exec /arm64/init: %r");
}
