/* os: run a macOS command through #C, after Inferno's os(1). */
#include <u.h>
#include <libc.h>

void
usage(void)
{
	fprint(2, "usage: os [-n] [-d dir] command [arg ...]\n");
	exits("usage");
}

/* Copy in a child process; the caller keeps no copy of to. */
int
copier(int from, int to)
{
	char buf[8192];
	int n, pid;

	switch(pid = fork()){
	case -1:
		sysfatal("fork: %r");
	case 0:
		while((n = read(from, buf, sizeof buf)) > 0)
			if(write(to, buf, n) != n)
				break;
		exits(nil);
	}
	return pid;
}

void
main(int argc, char *argv[])
{
	char buf[256], *dir, *conv, *cmd, *f[5];
	int nflag, ctl, in, out, err, wait, inpid, errpid, i, n;

	nflag = 0;
	dir = nil;
	ARGBEGIN{
	case 'd':
		dir = EARGF(usage());
		break;
	case 'n':
		nflag = 1;
		break;
	default:
		usage();
	}ARGEND
	if(argc < 1)
		usage();
	quotefmtinstall();

	if(access("/cmd/clone", AEXIST) < 0 && bind("#C", "/", MAFTER) < 0)
		sysfatal("bind #C: %r");
	ctl = open("/cmd/clone", ORDWR);
	if(ctl < 0)
		sysfatal("open /cmd/clone: %r");
	n = read(ctl, buf, sizeof buf-1);
	if(n <= 0)
		sysfatal("read /cmd/clone: %r");
	buf[n] = 0;
	conv = smprint("/cmd/%s", buf);
	if(dir != nil && fprint(ctl, "dir %q", dir) < 0)
		sysfatal("dir %s: %r", dir);
	cmd = "exec";
	for(i = 0; i < argc; i++)
		cmd = smprint("%s %q", cmd, argv[i]);
	if(write(ctl, cmd, strlen(cmd)) < 0)
		sysfatal("%r");

	in = open(smprint("%s/data", conv), OWRITE);
	out = open(smprint("%s/data", conv), OREAD);
	err = open(smprint("%s/stderr", conv), OREAD);
	wait = open(smprint("%s/wait", conv), OREAD);
	if(in < 0 || out < 0 || err < 0 || wait < 0)
		sysfatal("open %s: %r", conv);
	inpid = 0;
	if(!nflag)
		inpid = copier(0, in);
	close(in);
	errpid = copier(err, 2);
	close(err);
	while((n = read(out, buf, sizeof buf)) > 0)
		if(write(1, buf, n) != n)
			break;

	n = read(wait, buf, sizeof buf-1);
	if(inpid)
		postnote(PNPROC, inpid, "kill");
	while((i = waitpid()) != -1 && i != errpid)
		;
	if(n <= 0)
		sysfatal("wait: %r");
	buf[n] = 0;
	if(tokenize(buf, f, nelem(f)) != 5)
		sysfatal("bad wait message: %s", buf);
	exits(f[4]);
}
