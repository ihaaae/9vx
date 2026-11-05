#include <u.h>
#include <libc.h>

/* Exercise the stock libc dial/announce/listen interfaces, not host sockets. */
void
main(int argc, char **argv)
{
	char dir[128], accepted[128], path[160], buf[8192];
	int fd, ctl, listener, n;

	if(argc != 3)
		sysfatal("usage: netcheck client|udp|listen|send address");
	if(strcmp(argv[1], "listen") == 0){
		ctl = announce(argv[2], dir);
		if(ctl < 0) sysfatal("announce: %r");
		snprint(path, sizeof path, "%s/local", dir);
		fd = open(path, OREAD);
		if(fd < 0) sysfatal("local: %r");
		n = read(fd, buf, sizeof buf);
		if(n <= 0) sysfatal("local read: %r");
		write(1, buf, n);
		close(fd);
		listener = listen(dir, accepted);
		if(listener < 0) sysfatal("listen: %r");
		fd = accept(listener, accepted);
		if(fd < 0) sysfatal("accept: %r");
		while((n = read(fd, buf, sizeof buf)) > 0)
			if(write(fd, buf, n) != n) sysfatal("echo: %r");
		if(n < 0) sysfatal("receive: %r");
		close(fd); close(listener); close(ctl);
		exits(nil);
	}
	fd = dial(argv[2], nil, dir, &ctl);
	if(fd < 0) sysfatal("dial: %r");
	if(strcmp(argv[1], "send") == 0){
		while((n = read(0, buf, sizeof buf)) > 0){
			int off = 0, nw;
			while(off < n){
				nw = write(fd, buf+off, n-off);
				if(nw <= 0) sysfatal("send: %r");
				off += nw;
			}
		}
		if(n < 0) sysfatal("stdin: %r");
	}else{
		if(write(fd, "network request\n", 16) != 16) sysfatal("request: %r");
		if(strcmp(argv[1], "udp") == 0){
			/* Empty datagrams must not accumulate stream EOF/hangup state. */
			for(n=0; n<4; n++)
				if(read(fd, buf, sizeof buf) != 0) sysfatal("expected empty datagram");
			n = read(fd, buf, sizeof buf);
			if(n < 0) sysfatal("udp: %r");
			write(1, buf, n);
		}else{
			while((n = read(fd, buf, sizeof buf)) > 0)
				if(write(1, buf, n) != n) sysfatal("stdout: %r");
			if(n < 0) sysfatal("receive: %r");
		}
	}
	close(fd); close(ctl);
	exits(nil);
}
