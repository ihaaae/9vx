CC = clang
CFLAGS = -Wall -Wextra -Werror -O2 -g
VX = vx32/src

.PHONY: all clean
all: probe

probe: probe.c $(VX)/libvx32/arm64-bridge.S entitlements.plist
	$(CC) $(CFLAGS) -framework Hypervisor -pthread probe.c $(VX)/libvx32/arm64-bridge.S -o $@
	codesign --force --sign - --entitlements entitlements.plist $@

hello.arm64: hello.c threadcheck.c netcheck.c syscallcheck.c boot.c abi.s build-guest.sh
	sh build-guest.sh

threadcheck.arm64: hello.arm64
	test -s $@ || sh build-guest.sh

netcheck.arm64: hello.arm64
	test -s $@ || sh build-guest.sh

syscallcheck.arm64: hello.arm64
	test -s $@ || sh build-guest.sh

boot.arm64: hello.arm64
	test -s $@ || sh build-guest.sh

clean:
	rm -f probe
	rm -rf probe.dSYM
