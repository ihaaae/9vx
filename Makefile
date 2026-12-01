CC = clang
CFLAGS = -Wall -Wextra -Werror -O2 -g
VX = vx32/src
KBUILD = kernel-build
KFLAGS = -O2 -g -std=gnu99 -fblocks -fcommon -DNINEVX_HVF -D_XOPEN_SOURCE -D_DARWIN_C_SOURCE -I$(VX) -I$(VX)/9vx -I$(VX)/9vx/a -I$(KBUILD)
KCORE = sysfile sysproc proc qlock pgrp chan devenv page segment fault fmt utf dev devcons devroot devdup devpipe devproc devsrv devmnt auth parse tokenize strecpy fcallfmt cleanname convD2M convM2D convS2M convM2S allocb qio bo eipfmt ipaux parseip classmask getfields devsd sdscsi part
KOBJS = $(addprefix $(KBUILD)/,$(addsuffix .o,$(KCORE))) $(KBUILD)/kernel.o $(KBUILD)/hvf/tty.o $(KBUILD)/hvf/devcmd.o $(KBUILD)/sched.o $(KBUILD)/time.o $(KBUILD)/kprocdev.o $(KBUILD)/devfs.o $(KBUILD)/devmntloop.o $(KBUILD)/label.o $(KBUILD)/devip.o $(KBUILD)/devip-posix.o $(KBUILD)/sdloop.o $(KBUILD)/devram.o
KOBJS += $(KBUILD)/conf.o $(KBUILD)/stub.o
DRAW = arith bytesperline chan computil defont drawrepl fmt icossin icossin2 rectclip rgb
MEMDRAW = alloc arc cload cmap defont draw ellipse fillpoly line load poly string subfont unload
MEMLAYER = draw lalloc layerop ldelete lhide line load lorigin lsetrefresh ltofront ltorear unload
GOBJS = $(addprefix $(KBUILD)/libdraw/,$(addsuffix .o,$(DRAW))) $(addprefix $(KBUILD)/libmemdraw/,$(addsuffix .o,$(MEMDRAW))) $(addprefix $(KBUILD)/libmemlayer/,$(addsuffix .o,$(MEMLAYER))) $(KBUILD)/devdraw.o $(KBUILD)/devmouse.o $(KBUILD)/osx/draw.o $(KBUILD)/hvf/screen.o $(KBUILD)/ui.o
KHEADERS = $(wildcard $(VX)/9vx/a/*.h) $(VX)/9vx/u.h $(VX)/9vx/unix.h $(VX)/9vx/hvf/kernel.h $(VX)/9vx/hvf/hostio.h $(VX)/9vx/screen.h
VXOBJS = $(KBUILD)/vxarm.o $(KBUILD)/vxarm-bridge.o
RUN = $(VX)/9vx/hvf/main.c
GOBJS += $(KBUILD)/app.o

# This build is darwin/arm64 + HVF; guest inputs are independent of the backend.
GUEST_ASSETS = guest/9front/arm64
GUEST_PROGRAMS = hello.arm64 threadcheck.arm64 netcheck.arm64 syscallcheck.arm64 boot.arm64 os.arm64 acme-ime.arm64
GUEST_ROOT_PROGRAMS = hello.arm64 boot.arm64 os.arm64

.PHONY: all test test-gui clean
all: probe run

probe: probe.c $(VX)/libvx32/arm64-bridge.S entitlements.plist
	$(CC) $(CFLAGS) -framework Hypervisor -pthread probe.c $(VX)/libvx32/arm64-bridge.S -o $@
	codesign --force --sign - --entitlements entitlements.plist $@

run: $(RUN) $(VX)/libvx32/arm64.h entitlements.plist $(KOBJS) $(GOBJS) $(VXOBJS)
	$(CC) $(CFLAGS) -framework Hypervisor -framework Cocoa -Wl,-dead_strip $(RUN) $(KOBJS) $(GOBJS) $(VXOBJS) -o $@
	codesign --force --sign - --entitlements entitlements.plist $@

run-ui-test: $(RUN) $(VX)/libvx32/arm64.h entitlements.plist $(KOBJS) $(GOBJS) $(KBUILD)/ui-test.o $(KBUILD)/app-test.o $(VXOBJS)
	$(CC) $(CFLAGS) -framework Hypervisor -framework Cocoa -Wl,-dead_strip $(RUN) $(KOBJS) $(filter-out $(KBUILD)/ui.o $(KBUILD)/app.o,$(GOBJS)) $(KBUILD)/ui-test.o $(KBUILD)/app-test.o $(VXOBJS) -o $@
	codesign --force --sign - --entitlements entitlements.plist $@

# Explicit experimental builds; normal run/app never link the Acme bridge.
run-ime: $(RUN) $(VX)/libvx32/arm64.h entitlements.plist $(KOBJS) $(GOBJS) $(VXOBJS) $(KBUILD)/ui-ime.o $(KBUILD)/app-ime.o $(KBUILD)/ime-bridge.o
	$(CC) $(CFLAGS) -framework Hypervisor -framework Cocoa -Wl,-dead_strip $(RUN) $(KOBJS) $(filter-out $(KBUILD)/ui.o $(KBUILD)/app.o,$(GOBJS)) $(KBUILD)/ui-ime.o $(KBUILD)/app-ime.o $(KBUILD)/ime-bridge.o $(VXOBJS) -o $@
	codesign --force --sign - --entitlements entitlements.plist $@

run-ime-test: $(RUN) $(VX)/libvx32/arm64.h entitlements.plist $(KOBJS) $(GOBJS) $(VXOBJS) $(KBUILD)/ui-ime-test.o $(KBUILD)/app-ime-test.o $(KBUILD)/ime-bridge.o
	$(CC) $(CFLAGS) -framework Hypervisor -framework Cocoa -Wl,-dead_strip $(RUN) $(KOBJS) $(filter-out $(KBUILD)/ui.o $(KBUILD)/app.o,$(GOBJS)) $(KBUILD)/ui-ime-test.o $(KBUILD)/app-ime-test.o $(KBUILD)/ime-bridge.o $(VXOBJS) -o $@
	codesign --force --sign - --entitlements entitlements.plist $@

$(KBUILD)/ui-ime.o: $(VX)/9vx/hvf/ui.m $(VX)/9vx/hvf/ui.h acme-ime/bridge.h
	$(CC) $(CFLAGS) -fobjc-arc -DNINEVX_ACME_IME -Iacme-ime -c $< -o $@

$(KBUILD)/ui-ime-test.o: $(VX)/9vx/hvf/ui.m $(VX)/9vx/hvf/ui.h acme-ime/bridge.h
	$(CC) $(CFLAGS) -fobjc-arc -DNINEVX_ACME_IME -DNINEVX_UI_TEST -Iacme-ime -c $< -o $@

$(KBUILD)/ime-bridge.o: acme-ime/bridge.m acme-ime/bridge.h | $(KBUILD)
	$(CC) $(CFLAGS) -fobjc-arc -c $< -o $@

.PHONY: test-acme-ime
test-acme-ime: run-ime-test acme-ime.arm64 $(GUEST_ROOT_PROGRAMS)
	python3 test_acme_ime.py

$(KBUILD)/vxarm.o: $(VX)/libvx32/arm64.c $(VX)/libvx32/arm64.h | $(KBUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(KBUILD)/vxarm-bridge.o: $(VX)/libvx32/arm64-bridge.S | $(KBUILD)
	$(CC) -c $< -o $@

$(KBUILD):
	mkdir -p $@

$(KBUILD)/%.o: $(VX)/9vx/a/%.c $(KHEADERS) $(KBUILD)/errstr.h | $(KBUILD)
	$(CC) $(KFLAGS) -c $< -o $@

$(KBUILD)/errstr.h: $(VX)/9vx/a/error.h | $(KBUILD)
	sed 's/extern //; s!;.*/\* ! = "!; s! \*/!";!' $< > $@

$(KBUILD)/stub.o: $(KBUILD)/kerndate.h

$(KBUILD)/kerndate.h: | $(KBUILD)
	echo 'ulong kerndate =' `date +%s` ';' >$@

$(KBUILD)/kernel.o: $(VX)/9vx/hvf/kernel.c $(VX)/9vx/hvf/ui.h $(KHEADERS) $(KBUILD)/errstr.h
	$(CC) $(KFLAGS) -Wall -Wextra -Werror -c $< -o $@

$(KBUILD)/devfs.o: $(VX)/9vx/devfs-posix.c $(KHEADERS)
	$(CC) $(KFLAGS) -c $< -o $@

$(KBUILD)/devmntloop.o: $(VX)/9vx/devmntloop.c $(KHEADERS)
	$(CC) $(KFLAGS) -c $< -o $@

$(KBUILD)/devip.o $(KBUILD)/devip-posix.o: $(VX)/9vx/devip.h

$(KBUILD)/%.o: $(VX)/9vx/%.c $(KHEADERS) $(VX)/9vx/hvf/ui.h
	mkdir -p $(dir $@)
	$(CC) $(KFLAGS) -c $< -o $@

$(KBUILD)/ui.o: $(VX)/9vx/hvf/ui.m $(VX)/9vx/hvf/ui.h
	$(CC) $(CFLAGS) -fobjc-arc -c $< -o $@

$(KBUILD)/ui-test.o: $(VX)/9vx/hvf/ui.m $(VX)/9vx/hvf/ui.h
	$(CC) $(CFLAGS) -fobjc-arc -DNINEVX_UI_TEST -c $< -o $@

$(KBUILD)/app.o: $(VX)/9vx/hvf/app.m $(VX)/9vx/hvf/ui.h
	$(CC) $(CFLAGS) -fobjc-arc -c $< -o $@

$(KBUILD)/app-test.o: $(VX)/9vx/hvf/app.m $(VX)/9vx/hvf/ui.h
	$(CC) $(CFLAGS) -fobjc-arc -DNINEVX_UI_TEST -c $< -o $@

$(KBUILD)/app-ime.o: $(VX)/9vx/hvf/app.m $(VX)/9vx/hvf/ui.h
	$(CC) $(CFLAGS) -fobjc-arc -DNINEVX_ACME_IME -c $< -o $@

$(KBUILD)/app-ime-test.o: $(VX)/9vx/hvf/app.m $(VX)/9vx/hvf/ui.h
	$(CC) $(CFLAGS) -fobjc-arc -DNINEVX_ACME_IME -DNINEVX_UI_TEST -c $< -o $@

$(KBUILD)/label.o: $(VX)/9vx/hvf/label.S | $(KBUILD)
	$(CC) -c $< -o $@

$(GUEST_PROGRAMS): $(GUEST_ASSETS)/assets.tar.gz $(GUEST_ASSETS)/manifest.json $(GUEST_ASSETS)/assets.py hello.c threadcheck.c netcheck.c syscallcheck.c boot.c os.c abi.s build-guest.sh acme-ime/ime.c acme-ime/9front.patch acme-ime/frame.patch acme-ime/build.sh
	python3 $(GUEST_ASSETS)/assets.py program $@ .

.PHONY: guest-root rebuild-guest
guest-root: $(GUEST_ROOT_PROGRAMS)
	sh prepare-root.sh

# Explicit opt-in: these commands use only the VM selected by NINEFRONT_VM.
rebuild-guest:
	sh build-guest.sh
	sh acme-ime/build.sh

test: probe run guest-root threadcheck.arm64 netcheck.arm64 syscallcheck.arm64
	python3 -m unittest -v test_guest_assets test_fonts
	./probe
	python3 test_run.py

test-gui: run-ui-test $(GUEST_ROOT_PROGRAMS)
	python3 test_gui.py

.PHONY: app test-app
app: run $(GUEST_ROOT_PROGRAMS)
	sh package-app.sh

test-app: app run-ui-test
	python3 -m unittest -v test_app.DesktopTest

.PHONY: app-ime test-app-ime
app-ime: run-ime acme-ime.arm64 $(GUEST_ROOT_PROGRAMS)
	sh package-app.sh --inline-ime

test-app-ime: app-ime run-ime-test
	python3 -m unittest -v test_app.InlineDesktopTest

clean:
	rm -f probe run run-ui-test run-ime run-ime-test
	rm -rf probe.dSYM run.dSYM run-ui-test.dSYM $(KBUILD)
