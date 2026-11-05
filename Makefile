CC = clang
CFLAGS = -Wall -Wextra -Werror -O2 -g
VX = vx32/src

.PHONY: all clean
all: probe

probe: probe.c $(VX)/libvx32/arm64-bridge.S entitlements.plist
	$(CC) $(CFLAGS) -framework Hypervisor -pthread probe.c $(VX)/libvx32/arm64-bridge.S -o $@
	codesign --force --sign - --entitlements entitlements.plist $@

clean:
	rm -f probe
	rm -rf probe.dSYM
