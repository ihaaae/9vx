#include	"u.h"
#include	"lib.h"
#include	"mem.h"
#include	"dat.h"
#include	"fns.h"

#include	"fs.h"

#include	"conf.h"

#ifndef NINEVX_HVF
#include	"netif.h"
#include	"etherif.h"
#include 	"vether.h"
#endif

char	filebuf[BOOTARGSLEN];
char	*configfile = "";

#ifdef NINEVX_HVF
void
inifatal(char *message)
{
	fprintf(stderr, "9vx configuration: %s\n", message);
	exit(2);
}

static int
inimemsize(char *value)
{
	char *end;
	long size;

	size = strtol(value, &end, 10);
	if(*end || size < 32 || size > 1024)
		inifatal("memsize must be 32..1024 MiB");
	return size;
}
#endif

#ifndef NINEVX_HVF
static void
addether(char *name, char *value)
{
	char *p, *q;
	int ctlrno;

	ctlrno = atoi(&name[5]);
	if(ctlrno > MaxEther)
		return;
	p = value;
	/* default ea = 00:00:09:00:00:xx */
	memset(ve[ctlrno].ea, 0, 6);
	ve[ctlrno].ea[2] = 9;
	ve[ctlrno].ea[5] = ctlrno;
	while(*p){
		while(*p == ' ' || *p == '\t')
			p++;
		if(*p == '\0')
			break;
		if(strncmp(p, "type=", 5) == 0){
			p += 5;
			if(strncmp(p, "tap", 3) == 0)
				ve[ctlrno].tap = 1;
			else if(strncmp(p, "pcap", 4) == 0)
				ve[ctlrno].tap = 0;
			else
				return;
		}
		else if(strncmp(p, "dev=", 4) == 0){
			p += 4;
			q = p;
			while(*q && *q != ' ' && *q != '\t')
				q++;
			ve[ctlrno].dev = malloc(q - p + 1);
			strncpy(ve[ctlrno].dev, p, q - p);
			ve[ctlrno].dev[q-p] = '\0';
			continue;
		}
		else if(strncmp(p, "ea=", 3) == 0){
			if(parseether(ve[ctlrno].ea, p+3) == -1)
				memset(ve[ctlrno].ea, 0, 6);
		}
		while(*p && *p != ' ' && *p != '\t')
			p++;
	}
	nve++;
}
#endif

void
setinioptions()
{
	static int i;
	char *name, *value;

	for(; i < MAXCONF; i++){
		if(!inifield[i])
			break;
		name = inifield[i];
		if(*name == '*')
			name++;
		value = strchr(inifield[i], '=');
		if(value == 0)
			continue;
		*value++ = 0;
		if(strcmp(name, "cpulimit") == 0)
			cpulimit = atoi(value);
		else if(strcmp(name, "memsize") == 0)
#ifdef NINEVX_HVF
			memsize = inimemsize(value);
#else
			memsize = atoi(value);
#endif
		else if(strcmp(name, "canopenpath") == 0)
			canopen = value;
		else if(strncmp(name, "ether", 5) == 0)
#ifdef NINEVX_HVF
			inifatal("ether devices are not supported by hosted HVF networking");
#else
			addether(name, value);
#endif
		else if(strcmp(name, "initarg") == 0)
			initarg = value;
		else if(strcmp(name, "localroot") == 0)
			localroot = value;
		else if(strcmp(name, "user") == 0)
			username = value;
		/* Restore '=' for setinienv and printconfig */
		*(--value) = '=';
	}
}

char*
getconf(char *name)
{
	int i, n;
	char *field, *eq;

	n = strlen(name);
#ifdef NINEVX_HVF
	/* Match setinienv: later files and command-line fields override earlier ones. */
	for(i = MAXCONF-1; i >= 0; i--){
		field = inifield[i];
		if(field == nil)
			continue;
#else
	for(i = 0; i < MAXCONF; i++){
		field = inifield[i];
		if(field == nil)
			break;
#endif
		eq = strchr(field, '=');
		if(eq == nil)
			continue;
		if(eq - field == n && strncmp(field, name, n) == 0)
			return eq + 1;
	}
	return nil;
}

void
addini(char *buf)
{
	static int n = 0;
	int blankline, incomment, inspace, inquote;
	char *p, *q;

	/*
	 * Strip out '\r', change '\t' -> ' '.
	 * Change runs of spaces into single spaces.
	 * Strip out trailing spaces, blank lines.
         * The text between single quotes is not touched.
	 *
	 * We do this before we make the copy so that if we 
	 * need to change the copy, it is already fairly clean.
	 * The main need is in the case when plan9.ini has been
	 * padded with lots of trailing spaces, as is the case 
	 * for those created during a distribution install.
	 */
	p = buf;
	blankline = 1;
	incomment = inquote =inspace = 0;
	for(q = buf; *q; q++){
		if(inquote){
			if(*q == '\'')
				inquote = 0;
			*p++ = *q;
			continue;
		}
		if(!incomment && *q == '\'')
			inquote = 1;
		if(*q == '\r')
			continue;
		if(*q == '\t')
			*q = ' ';
		if(*q == ' '){
			inspace = 1;
			continue;
		}
		if(*q == '\n'){
			if(!blankline){
				if(!incomment)
					*p++ = '\n';
				blankline = 1;
			}
			incomment = inspace = 0;
			continue;
		}
		if(inspace){
			if(!blankline && !incomment)
				*p++ = ' ';
			inspace = 0;
		}
		if(blankline && *q == '#')
			incomment = 1;
		blankline = 0;
		if(!incomment)
			*p++ = *q;	
	}
	*p++ = 0;

#ifdef NINEVX_HVF
	int count = 0;
	for(p = buf; *p; p++)
		if(*p == '\n') count++;
	if(p > buf && p[-1] != '\n') count++;
	if(count > MAXCONF-n)
		inifatal("too many ini fields (maximum 100)");
#endif
	n += gettokens(buf, &inifield[n], MAXCONF-n, "\n");
	setinioptions();
}

int
addinifile(char *file)
{
#ifdef NINEVX_HVF
	/* Keep each parsed buffer alive: inifield points into it. */
	char *buf = malloc(BOOTARGSLEN+1);
	if(buf == nil)
		inifatal("out of memory reading ini file");
	int fd = strcmp(file, "-") == 0 ? dup(0) : open(file, OREAD);
	int used = 0, n;
	if(fd < 0){ free(buf); return -1; }
	while((n = read(fd, buf+used, BOOTARGSLEN-used)) > 0)
		used += n;
	char extra;
	int overflow = used == BOOTARGSLEN && read(fd, &extra, 1) != 0;
	close(fd);
	if(n < 0 || overflow){ free(buf); return -1; }
	buf[used] = 0;
	addini(buf);
	return used;
#else
	static char *fb = filebuf;
	char *buf;
	int n, fd;

	if(strcmp(file, "-") == 0)
		fd = fileno(stdin);
	else if((fd = open(file, OREAD)) < 0)
		return -1;

	buf = fb;
	*buf = 0;
	while((n = read(fd, buf, BOOTARGSLEN-1)) > 0)
		if(n<0)
			return -1;
		else
			buf += n;
	close(fd);
	*buf = 0;
	addini(fb);
	fb = buf;
	return n;
#endif
}

char*
fullpath(char *root) {
	char cwd[1024];

	if(root[0] != '/'){
		if(getcwd(cwd, sizeof cwd) == nil)
			panic("getcwd: %r");
		root = cleanname(smprint("%s/%s", cwd, root));
	}
	return root;
}

/*
 * Poor man's quotestrdup to avoid needing quote.c
 */
char*
quoted(char *in) {
	char *out, *p;
	int i, n;

	n = 0;
	for(i = 0; i < strlen(in); i++)
		if(in[i] == '\'')
			n++;
#ifdef NINEVX_HVF
	out = malloc(strlen(in) + n + 3);	/* two quotes and the NUL */
#else
	out = malloc(strlen(in) + n + 2);
#endif
	p = out;
	if(*in != '\'')
	*p++ = '\'';
	for(i = 0; i < strlen(in); i++){
		if(in[i] == '\'')
			*p++ = in[i];
		*p++ = in[i];
	}
	*p++ = '\'';
	*p = 0;
	return out;
}

void
setinienv()
{
	int i;
	char *name, *value;

	for(i = 0; i < MAXCONF; i++){
		if(!inifield[i])
			break;
		name = inifield[i];
		value = strchr(inifield[i], '=');
		if(*name == '*' || value == 0 || value[0] == 0)
			continue;
		*value++ = 0;
		ksetenv(name, value, 0);
#ifdef NINEVX_HVF
		value[-1] = '=';	/* getconf and #c/config still read inifield */
#endif
	}
	if(initarg){
		if(*initarg != '\'')
			initarg = quoted(initarg);
#ifdef NINEVX_HVF
		value = smprint("/arm64/init -t %s", initarg);
#else
		value = smprint("/386/init -t %s", initarg);
#endif
		ksetenv("init", value, 0);
	}
	if(localroot){
#ifdef NINEVX_HVF
		value = getconf("nobootprompt");
		if(value == nil) value = "local!#Z"; /* #Z selects the configured host root. */
#else
		value = smprint("local!#Z%s", fullpath(localroot));
#endif
		ksetenv("nobootprompt", value, 0);
	}
	ksetenv("user", username, 0);
}

/*
 * Debugging: tell user what options we guessed.
*/
void
printconfig(char *argv0){
	int i;

	print(argv0);
	if(usetty)
		print(" -%c", nogui ? 'g' : 't');
	print(" \n");
	for(i = 0; i < MAXCONF; i++){
		if(!inifield[i])
			break;
		print("\t%s\n", inifield[i]);
	}
	if(initarg)
		print("\tinit=/386/init -t %s\n", initarg);
	if(localroot)
		print("\tnobootprompt=#Z%s\n", localroot);
	print("\tuser=%s\n", username);
}
