/*
 * #C: run macOS commands, after Inferno's devcmd.
 *
 *	/cmd/clone	open to get a new conversation's ctl
 *	/cmd/n/ctl	read n; write dir path, exec cmd args..., kill
 *	/cmd/n/data	read standard output, write standard input
 *	/cmd/n/stderr	read standard error
 *	/cmd/n/status	read the conversation's state
 *	/cmd/n/wait	read the exit status, as Inferno's wait
 *
 * Commands run with this macOS account's permissions,
 * as #Z gives the same access to its files.
 * makekprocdev runs every callback in a kproc, so the
 * blocking host calls here do not stall cpu0.
 */

#include	"u.h"
#include	<signal.h>
#include	<spawn.h>
#include	<sys/wait.h>
#include	"lib.h"
#include	"mem.h"
#include	"dat.h"
#include	"fns.h"
#include	"error.h"

extern char *hvfroot;
extern char **environ;

enum
{
	Qtopdir,
	Qcmd,
	Qclonus,
	Qconvdir,
	Qconvbase,
	Qdata = Qconvbase,
	Qstderr,
	Qctl,
	Qstatus,
	Qwait,

	Maxconv = 1000,
};
#define TYPE(x)		((ulong)(x).path & 0xf)
#define CONV(x)		(((ulong)(x).path >> 4)&0xfff)
#define QID(c, y)	(((c)<<4) | (y))

typedef struct Conv Conv;
struct Conv
{
	int	x;
	int	inuse;
	int	fd[3];		/* stdin, stdout, stderr */
	int	count[3];	/* opens of each */
	int	pid;		/* until waited for */
	char	*state;
	char	*dir;
	char	*cmd;
	char	*wait;		/* exit status, once read */
	QLock	l;
};

static struct
{
	QLock	l;
	int	nc;
	Conv	**conv;
} cmd;

static int
cmd3gen(Chan *c, int i, Dir *dp)
{
	Qid q;
	char *name;
	int perm;

	perm = 0444;
	switch(i){
	default:
		return -1;
	case Qdata:
		name = "data";
		perm = 0666;
		break;
	case Qstderr:
		name = "stderr";
		break;
	case Qctl:
		name = "ctl";
		perm = 0666;
		break;
	case Qstatus:
		name = "status";
		break;
	case Qwait:
		name = "wait";
		break;
	}
	mkqid(&q, QID(CONV(c->qid), i), 0, QTFILE);
	devdir(c, q, name, 0, eve, perm, dp);
	return 1;
}

static int
cmdgen(Chan *c, char *name, Dirtab *d, int nd, int s, Dir *dp)
{
	Qid q;

	USED(name);
	USED(d);
	USED(nd);
	if(s == DEVDOTDOT){
		switch(TYPE(c->qid)){
		case Qtopdir:
		case Qcmd:
			mkqid(&q, QID(0, Qtopdir), 0, QTDIR);
			devdir(c, q, "#C", 0, eve, DMDIR|0555, dp);
			break;
		default:
			mkqid(&q, QID(0, Qcmd), 0, QTDIR);
			devdir(c, q, "cmd", 0, eve, DMDIR|0555, dp);
			break;
		}
		return 1;
	}

	switch(TYPE(c->qid)){
	case Qtopdir:
		if(s >= 1)
			return -1;
		mkqid(&q, QID(0, Qcmd), 0, QTDIR);
		devdir(c, q, "cmd", 0, eve, DMDIR|0555, dp);
		return 1;
	case Qcmd:
		if(s < cmd.nc){
			mkqid(&q, QID(s, Qconvdir), 0, QTDIR);
			sprint(up->genbuf, "%d", s);
			devdir(c, q, up->genbuf, 0, eve, DMDIR|0555, dp);
			return 1;
		}
		if(s != cmd.nc)
			return -1;
		mkqid(&q, QID(0, Qclonus), 0, QTFILE);
		devdir(c, q, "clone", 0, eve, 0666, dp);
		return 1;
	case Qclonus:
		if(s != 0)
			return -1;
		mkqid(&q, QID(0, Qclonus), 0, QTFILE);
		devdir(c, q, "clone", 0, eve, 0666, dp);
		return 1;
	case Qconvdir:
		return cmd3gen(c, Qconvbase+s, dp);
	default:
		return cmd3gen(c, TYPE(c->qid), dp);
	}
}

static void
cmdinit(void)
{
	cmd.conv = mallocz(sizeof(Conv*)*(Maxconv+1), 1);
}

static Chan*
cmdattach(char *spec)
{
	Chan *c;

	if(cmd.conv == nil)
		error(Enomem);
	c = devattach('C', spec);
	mkqid(&c->qid, QID(0, Qtopdir), 0, QTDIR);
	return c;
}

static Walkqid*
cmdwalk(Chan *c, Chan *nc, char **name, int nname)
{
	return devwalk(c, nc, name, nname, 0, 0, cmdgen);
}

static int
cmdstat(Chan *c, uchar *db, int n)
{
	return devstat(c, db, n, 0, 0, cmdgen);
}

static Conv*
cmdclone(void)
{
	Conv *c, **pp, **ep;
	int i;

	ep = &cmd.conv[Maxconv];
	for(pp = cmd.conv; pp < ep; pp++){
		c = *pp;
		if(c == nil){
			c = mallocz(sizeof(Conv), 1);
			if(c == nil)
				error(Enomem);
			c->x = pp - cmd.conv;
			*pp = c;
			cmd.nc++;
			qlock(&c->l);
			break;
		}
		if(canqlock(&c->l)){
			if(c->inuse == 0 && c->pid == 0)
				break;
			qunlock(&c->l);
		}
	}
	if(pp >= ep)
		return nil;
	c->inuse = 1;
	c->state = "Closed";
	kstrdup(&c->dir, hvfroot);
	for(i = 0; i < nelem(c->fd); i++){
		c->fd[i] = -1;
		c->count[i] = 0;
	}
	qunlock(&c->l);
	return c;
}

static Chan*
cmdopen(Chan *c, int omode)
{
	Conv *cv;

	omode = openmode(omode);
	switch(TYPE(c->qid)){
	case Qtopdir:
	case Qcmd:
	case Qconvdir:
	case Qstatus:
		if(omode != OREAD)
			error(Eperm);
		break;
	case Qclonus:
		qlock(&cmd.l);
		if(waserror()){
			qunlock(&cmd.l);
			nexterror();
		}
		cv = cmdclone();
		poperror();
		qunlock(&cmd.l);
		if(cv == nil)
			error(Enodev);
		mkqid(&c->qid, QID(cv->x, Qctl), 0, QTFILE);
		break;
	case Qdata:
	case Qstderr:
	case Qctl:
	case Qwait:
		cv = cmd.conv[CONV(c->qid)];
		qlock(&cv->l);
		if(waserror()){
			qunlock(&cv->l);
			nexterror();
		}
		switch(TYPE(c->qid)){
		case Qdata:
			if(omode == OWRITE || omode == ORDWR)
				cv->count[0]++;
			if(omode == OREAD || omode == ORDWR)
				cv->count[1]++;
			break;
		case Qstderr:
		case Qwait:
			if(omode != OREAD)
				error(Eperm);
			if(TYPE(c->qid) == Qstderr)
				cv->count[2]++;
			break;
		}
		if(cv->inuse++ == 0)
			cv->state = "Open";
		poperror();
		qunlock(&cv->l);
		break;
	}
	c->mode = omode;
	c->flag |= COPEN;
	c->offset = 0;
	return c;
}

static void
closefd(Conv *c, int i)
{
	if(c->fd[i] != -1){
		close(c->fd[i]);
		c->fd[i] = -1;
	}
}

static void
cmdfdclose(Conv *c, int i)
{
	if(--c->count[i] == 0)
		closefd(c, i);
}

static void
closeconv(Conv *c)
{
	int i, s;

	if(c->pid){
		kill(-c->pid, SIGKILL);
		while(waitpid(c->pid, &s, 0) < 0 && errno == EINTR)
			;
		c->pid = 0;
	}
	for(i = 0; i < nelem(c->fd); i++)
		closefd(c, i);
	c->state = "Closed";
	free(c->cmd);
	c->cmd = nil;
	free(c->wait);
	c->wait = nil;
}

static void
cmdclose(Chan *c)
{
	Conv *cv;

	if((c->flag & COPEN) == 0)
		return;
	switch(TYPE(c->qid)){
	case Qctl:
	case Qdata:
	case Qstderr:
	case Qwait:
		cv = cmd.conv[CONV(c->qid)];
		qlock(&cv->l);
		if(TYPE(c->qid) == Qdata){
			if(c->mode == OWRITE || c->mode == ORDWR)
				cmdfdclose(cv, 0);
			if(c->mode == OREAD || c->mode == ORDWR)
				cmdfdclose(cv, 1);
		}else if(TYPE(c->qid) == Qstderr)
			cmdfdclose(cv, 2);
		if(--cv->inuse == 0)
			closeconv(cv);
		qunlock(&cv->l);
		break;
	}
}

static char*
waitstatus(int pid, int s)
{
	if(WIFEXITED(s)){
		if(WEXITSTATUS(s) == 0)
			return smprint("%d 0 0 0 ''", pid);
		return smprint("%d 0 0 0 'exit: %d'", pid, WEXITSTATUS(s));
	}
	if(WIFSIGNALED(s)){
		if(WTERMSIG(s) == SIGTERM || WTERMSIG(s) == SIGKILL)
			return smprint("%d 0 0 0 killed", pid);
		return smprint("%d 0 0 0 'signal: %d'", pid, WTERMSIG(s));
	}
	return smprint("%d 0 0 0 'odd status: 0x%x'", pid, s);
}

/*
 * Only one reader waits; interrupting it with a note
 * interrupts waitpid, and a later read waits again.
 */
static long
cmdwaitread(Conv *c, void *a, long n, vlong offset)
{
	int pid, s;

	qlock(&c->l);
	pid = c->pid;
	qunlock(&c->l);
	if(c->wait == nil){
		if(pid == 0)
			error("not started");
		if(waitpid(pid, &s, 0) < 0)
			oserror();
		qlock(&c->l);
		c->pid = 0;
		c->state = "Done";
		c->wait = waitstatus(pid, s);
		qunlock(&c->l);
	}
	return readstr(offset, a, n, c->wait);
}

static long
cmdread(Chan *ch, void *a, long n, vlong offset)
{
	Conv *c;
	int fd;

	switch(TYPE(ch->qid)){
	default:
		error(Eperm);
	case Qcmd:
	case Qtopdir:
	case Qconvdir:
		return devdirread(ch, a, n, 0, 0, cmdgen);
	case Qctl:
		sprint(up->genbuf, "%ld", CONV(ch->qid));
		return readstr(offset, a, n, up->genbuf);
	case Qstatus:
		c = cmd.conv[CONV(ch->qid)];
		snprint(up->genbuf, sizeof up->genbuf, "cmd/%d %d %s %q %q\n",
			c->x, c->inuse, c->state, c->dir, c->cmd ? c->cmd : "");
		return readstr(offset, a, n, up->genbuf);
	case Qdata:
	case Qstderr:
		fd = TYPE(ch->qid) == Qstderr ? 2 : 1;
		c = cmd.conv[CONV(ch->qid)];
		qlock(&c->l);
		fd = c->fd[fd];
		qunlock(&c->l);
		if(fd == -1)
			return 0;
		n = read(fd, a, n);
		if(n < 0)
			oserror();
		return n;
	case Qwait:
		return cmdwaitread(cmd.conv[CONV(ch->qid)], a, n, offset);
	}
}

static void
cmdexec(Conv *c, Cmdbuf *cb)
{
	posix_spawn_file_actions_t fa;
	posix_spawnattr_t sa;
	sigset_t none, all;
	int in[2], out[2], err[2], i, r, pid;
	char **argv;

	if(cb->nf < 2)
		error(Etoosmall);
	if(c->pid || c->cmd || c->fd[0] != -1)
		error(Einuse);
	argv = smalloc(cb->nf*sizeof argv[0]);
	for(i = 1; i < cb->nf; i++)
		argv[i-1] = cb->f[i];
	if(pipe(in) < 0){
		free(argv);
		oserror();
	}
	if(pipe(out) < 0){
		close(in[0]); close(in[1]);
		free(argv);
		oserror();
	}
	if(pipe(err) < 0){
		close(in[0]); close(in[1]);
		close(out[0]); close(out[1]);
		free(argv);
		oserror();
	}

	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_adddup2(&fa, in[0], 0);
	posix_spawn_file_actions_adddup2(&fa, out[1], 1);
	posix_spawn_file_actions_adddup2(&fa, err[1], 2);
	posix_spawn_file_actions_addchdir(&fa, c->dir);
	posix_spawnattr_init(&sa);
	sigemptyset(&none);
	sigfillset(&all);
	posix_spawnattr_setsigmask(&sa, &none);
	posix_spawnattr_setsigdefault(&sa, &all);
	posix_spawnattr_setpgroup(&sa, 0);
	posix_spawnattr_setflags(&sa, POSIX_SPAWN_SETPGROUP|POSIX_SPAWN_SETSIGMASK|
		POSIX_SPAWN_SETSIGDEF|POSIX_SPAWN_CLOEXEC_DEFAULT);
	r = posix_spawnp(&pid, argv[0], &fa, &sa, argv, environ);
	posix_spawnattr_destroy(&sa);
	posix_spawn_file_actions_destroy(&fa);
	free(argv);
	close(in[0]);
	close(out[1]);
	close(err[1]);
	if(r != 0){
		close(in[1]);
		close(out[0]);
		close(err[0]);
		snprint(up->genbuf, sizeof up->genbuf, "exec %s: %s", cb->f[1], strerror(r));
		error(up->genbuf);
	}
	c->pid = pid;
	c->fd[0] = in[1];
	c->fd[1] = out[0];
	c->fd[2] = err[0];
	c->cmd = strdup(cb->f[1]);
	c->state = "Execute";
}

enum
{
	CMdir,
	CMexec,
	CMkill,
};

static Cmdtab cmdtab[] = {
	CMdir,	"dir",	2,
	CMexec,	"exec",	0,
	CMkill,	"kill",	1,
};

static long
cmdwrite(Chan *ch, void *a, long n, vlong offset)
{
	Conv *c;
	Cmdbuf *cb;
	Cmdtab *ct;
	int fd;

	USED(offset);
	switch(TYPE(ch->qid)){
	default:
		error(Eperm);
	case Qctl:
		c = cmd.conv[CONV(ch->qid)];
		cb = parsecmd(a, n);
		qlock(&c->l);
		if(waserror()){
			qunlock(&c->l);
			free(cb);
			nexterror();
		}
		ct = lookupcmd(cb, cmdtab, nelem(cmdtab));
		switch(ct->index){
		case CMdir:
			kstrdup(&c->dir, cb->f[1]);
			break;
		case CMexec:
			cmdexec(c, cb);
			break;
		case CMkill:
			if(c->pid == 0)
				error("not started");
			if(kill(-c->pid, SIGTERM) < 0)
				oserror();
			break;
		}
		poperror();
		qunlock(&c->l);
		free(cb);
		return n;
	case Qdata:
		c = cmd.conv[CONV(ch->qid)];
		qlock(&c->l);
		fd = c->fd[0];
		qunlock(&c->l);
		if(fd == -1)
			error(Ehungup);
		n = write(fd, a, n);
		if(n < 0)
			oserror();
		return n;
	}
}

Dev cmddevtab = {
	'C',
	"cmd",

	devreset,
	cmdinit,
	devshutdown,
	cmdattach,
	cmdwalk,
	cmdstat,
	cmdopen,
	devcreate,
	cmdclose,
	cmdread,
	devbread,
	cmdwrite,
	devbwrite,
	devremove,
	devwstat,
};
