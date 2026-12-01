# 9vx hosted kernel

The implemented platform is macOS/ARM64 using Hypervisor.framework (HVF),
running ARM64 9front user programs. Linux/x86-64 using KVM with amd64 9front
user programs is a planned platform, not an implemented or tested target.

The original 9vx scheduler, process lifecycle, channels, segments and page
allocator now run natively on macOS. ARM64 9front user programs run in HVF,
with per-process mappings, demand-zero faults and timer-driven preemption.
Stock ARM64 rc, rio and Acme now run. The old kernel also supplies local 9P
mounts, process notes, timers and shared-memory processes; its software draw
server and renderer feed a native Cocoa window. Acme can edit and save files
and execute commands inside rio. This is a hosted kernel, not a complete
9front machine, and not a security sandbox.

## Repository and external inputs

This directory is one Git repository. `vx32/` is an ordinary tracked directory,
not a submodule or nested repository. All 376 original VX32 commits remain
unchanged ancestors, ending at `9d17e4db4a1718a9a6a50c89cc9ca0af149ccd05`.
A separate relocation commit prefixes the original tree with `vx32/`; the
following commit records this ARM64 port and the outer build/test/package files.
Use `git log --follow -- vx32/src/9vx/conf.c` to follow a file across the move.
The `upstream` remote is `https://github.com/9fans/vx32.git`; `origin` is the
Amp-hosted project at `https://ampcode.com/@lukeliu/9vx-arm64-hvf`.
Do not pull upstream directly over the prefixed tree without accounting for
that relocation.

Generated host executables, `.arm64` fixtures, `kernel-build/`, `dist/`,
`rootfs/`, debug symbols and `.amp/in/` are excluded. Existing binaries in the
original VX32 history remain tracked; that history is not rewritten. Personal
APP data stays outside the checkout in Application Support.

Normal application builds and tests use the pinned inputs in
`guest/9front/arm64/`. They do not read sibling directories, download files or
contact a compiler VM. See that directory's README for the allowlist, checksums,
licenses and explicit asset-update procedure. The archive includes only the
stock VGA font, not the full reference font collection; the project adds its
separately licensed WenQuanYi font during root preparation.

Recompiling guest programs from source remains a separate, opt-in operation:
set `NINEFRONT_VM` explicitly to a directory containing `root/` and
`drawterm.sh -G -c <command>` connected to a running ARM64 compiler VM, then
run `make rebuild-guest`. There is no implicit VM location and this repository
does not provision that toolchain. The prebuilt archive makes application
assembly self-contained; it does not make a full source rebuild self-contained.

The current reference was extracted from
`https://iso.only9fans.com/9front/9front-12117.arm64.qcow2.gz`, identified by
the original setup record as 9front revision
`9610f85bab9e03f8c183ce43fc31d8ac5da41384`. Recorded SHA-256 values:

- Installer gzip: `aaedd41e533827a9c790d0cdab373577b76efba30a0ee224e85e6e502340cc97`.
- Extracted pristine `root.tar`: `167dff0d9e267fd112acbbe79002bf49f6658e20196358db88d9a54dcf11de8b`
  (a locally produced archive, not a published download).

To reconstruct the stock root, boot that ARM64 installer separately, export
`arm64 rc lib sys usr adm cfg acme mail cron dist` from `/` into a tar archive,
and extract into a fresh reference `root/`. Provide the compiler VM's drawterm
wrapper with access to the same root. Do not extract over personal data.
`build-guest.sh` uses its `7c`, `7a`, and `7l`. Only an explicit asset import
reads the reference root; `prepare-root.sh` reads the in-repository archive
and installs this repository's namespace/profile/boot defaults.
Reference disk images, authentication material and personal roots are excluded.

## Platform boundaries

- `vx32/src/libvx32/` owns CPU execution backends. The current
  `arm64.{c,h}` and `arm64-bridge.S` implement macOS/ARM64/HVF only. Future
  Linux/x86-64/KVM code belongs alongside them, not inside HVF conditionals.
- `vx32/src/9vx/a/` and the portable 9vx sources own processes, memory,
  channels, devices and scheduling. Guest ABI adapters must remain separate
  from the CPU execution backend; KVM does not imply booting a 9front kernel.
- `vx32/src/9vx/hvf/` currently contains both ARM64 ABI adaptation and macOS
  platform/UI integration. This directory is not portable. Split individual
  responsibilities when a second platform actually needs them; do not copy
  its whole launcher or introduce a speculative common backend API now.
- `guest/9front/arm64/` identifies the guest OS and architecture, not the host
  hypervisor. Future x86-64 inputs belong in `guest/9front/amd64/` (9front's
  architecture name), with their own manifest and ABI fixtures. Never reuse
  ARM64 binaries or runtime roots for that target.
- The root Makefile and Cocoa packaging currently target macOS/ARM64/HVF.
  A future Linux build must select its own backend, flags, UI and packaging;
  it must not inherit Cocoa, Apple signing, HVF's 16 KiB page assumptions or
  the old VX32 x86 execution engine merely because it runs on x86-64.
- `kernel-build/`, `rootfs/` and `dist/` remain local outputs for the one
  implemented target. Before adding another build target, give each target
  separate object, root and package directories. Personal application data
  and optional host font caches are never build inputs.

## Current desktop

`make app` builds `dist/9vx.app`, with the original 9vx ball icon. Copy it to `~/Applications` and
double-click it: the bundle contains its executable and a clean ARM64 root,
starts rio/Acme directly, and opens no Terminal or console window. This local
ad-hoc-signed build targets Apple Silicon/macOS 27; it is not notarized for
download distribution. Runtime needs neither the checkout nor QEMU. Building
the bundle uses the checked-in guest archive via `prepare-root.sh`.

On first launch the bundle copies its seed atomically to
`~/Library/Application Support/9vx ARM64/root`. Subsequent launches and app
replacement do not overwrite that personal root. `session.log` and optional
`plan9.ini` live beside it. An exclusive session lock prevents two instances
from using the same data directory. Back up this directory, not the app bundle.
No automatic migration of an older personal root is performed.

Closing the window or selecting Quit (⌘Q) first offers Cancel/Shut Down.
Save Acme buffers before confirming; shutdown is not autosave. Cocoa sends a
request through the kernel to the guest `/srv/power` service installed by boot.
The guest halts its managed HJFS boot server and waits for exit; the host then
fsyncs writable loop backing files before terminating processes and joining
workers. An error keeps the application alive and reports failure; there is
no timeout that silently forces exit. A stalled server may require diagnosis.
This covers the managed boot root, not arbitrary additional filesystem servers
started by the user, forced kills, power failure, or unsaved application data.

`make test-app` verifies a relocated bundle through LaunchServices, startup
from `/` with no terminal, first-run copying, restart persistence, session
locking, native Cancel/Shut Down actions, Quit, shutdown failure, and HJFS
write → window close → restart → readback. The test binary alone includes an
AppKit control channel; the distributed binary does not. Desktop captures are
checked visually; native alert capture is unavailable in the offscreen harness,
so its button labels and actions are checked through AppKit instead.

For development, the existing CLI remains available:

```sh
make run
sh prepare-root.sh
./run --gui --root rootfs --boot
```

Run those commands from this directory. `prepare-root.sh` copies the pinned
ARM64 binaries, fonts, rc scripts and Acme support files from the reference
image. QEMU does **not** need to be running for preparation or execution.
Only explicit guest recompilation uses a compiler VM.

The native window is resizable: the guest framebuffer follows its backing
pixel size, and rio/Acme receive resize events and relayout. On Retina, a
1024×768-point window has a 2048×1536-pixel framebuffer, without enlarging a
low-resolution image. Mouse input converts points to guest pixels; cursor
warps and inline IME caret rectangles convert back to points. Backing-scale
changes also trigger resize. Native cursor images and the fallback preedit
overlay retain their point sizes.
Left click selects, **Option-left is middle click** and
**Command-left is right click**; a three-button mouse also works. In Acme,
middle-click `Put` to save, or middle-drag a command to execute it. Files live
under `rootfs`; e.g. guest `/usr/luke/file` is `rootfs/usr/luke/file`.

The GUI has a prototype macOS IME adapter, using the same `NSTextInputClient`
entry points as plan9port's devdraw. Unconfirmed text stays in a Cocoa overlay;
only confirmed Unicode text enters the guest keyboard stream. Unlike
plan9port's temporary text plus synthetic backspaces, this also works for raw
input readers that cannot undo received bytes. Clicking in the guest or losing
window focus cancels the pending composition. Option/Command mouse chords
retain their existing behavior.

The overlay and system candidate anchor sit near the last click, constrained
to the host view; they do not track the guest's text caret. Re-conversion of
already committed text and Plan 9 compose are not implemented. Apple
Chinese/Japanese/Korean IMEs and physical keyboard delivery have not yet been
validated.

### Opt-in Acme inline IME experiment

`make test-acme-ime` builds a separate `run-ime-test` host and uses the pinned
`acme-ime.arm64`, patched using `acme-ime/9front.patch`. Only rebuilding that
guest binary requires the explicitly selected compiler VM; the test itself
runs entirely in 9vx. `make run-ime` builds the
interactive host without test controls. Neither `make app` nor the normal
`run` links this bridge, and no personal root is changed.

`make app-ime` builds the self-contained experimental bundle at
`dist/inline/9vx.app` (bundle ID `org.9vx.arm64.inline-ime`). Double-clicking
it starts the patched Acme with the Chinese font and creates the private
bridge automatically; no environment variables or Terminal are needed.
It uses `~/Library/Application Support/9vx ARM64 Inline IME/root`, separate
from the normal app's data, and does not copy or modify existing personal
files. The reserved `tmp/acme-ime` directory is reset under the session lock
on launch and removed on normal shutdown. `make test-app-ime` checks bundle
launch, inline composition/commit, restart persistence, stale-bridge cleanup
and rejection of a second session without disturbing the first.

Acme paints preedit into a temporary libframe frame, leaving its `File`,
selection and undo log alone. Confirmation replaces the selected runes in one
undo group. The adapter uses the mouse timestamp actually received by Acme
to acknowledge a destination; an overlapping rio terminal is not mistaken
for Acme merely because its coordinates match. Tags, directories and windows
whose event file is owned by another program use the normal host overlay.
Mouse movement, resize, window close, document edits and selection changes
invalidate the pending inline session; rejected sessions are not replayed
into the keyboard stream.

The test uses a disposable root with a private mode-0700 `/tmp/acme-ime`
directory and an empty mode-0600 `request` file. For a manual session, set
`NINEVX_ACME_IME` to that directory's **host absolute path**, run `run-ime`,
and start the patched Acme with `-I /tmp/acme-ime` in the guest. Use a fresh
directory per session and only one patched Acme process per bridge. The
test script contains the complete profile, font arguments and launch setup.

The suite observes Acme's public file interface and actual saved files:
preedit updates/cancellation, selected Chinese and ASCII, Put during
composition, atomic Undo/Redo, supplementary Unicode, external edit and
selection invalidation, wrapping, resize, window switching/closing, and
zero preedit bytes in an overlapping raw terminal. It also checks shutdown
page reclamation. `python3 test_acme_ime.py --native` uses the installed
Doubao Pinyin IME and ABC dead keys through IMK on an unlocked desktop,
restoring the original input source afterwards. Events are generated inside
the app, not delivered from a physical keyboard; captures include the Acme
view, not the system's separate candidate-list window.

This is a feasibility prototype, not the default implementation. The file
bridge synchronously waits up to one second per request on Cocoa's main
thread, with another request for cleanup on failure. A failed or timed-out
commit beeps and is not retried, so input can be lost rather than duplicated.
Timeout/recovery, sustained typing latency, very long preedit at the bottom
of the viewport, and other IMEs still need validation. Candidate coordinates
follow the returned guest caret, but candidate-list placement has not been
visually verified. Shipping needs a nonblocking, session-aware transport and
broader input-method testing. Font coverage remains the same as below.

Fresh roots and app seeds start `acme-start`, selecting locally imported
plan9port fonts when present, otherwise the bundled WenQuanYi Micro Hei
regular and monospace outline faces. Both faces are rasterized as grayscale
Plan 9 fonts at 16 pixels for 1× displays and 32 pixels for Retina/2× displays.
Clean installations therefore have HiDPI defaults without personal font caches,
host font services or network access. The source TTC is distributed under its
Apache 2.0 option, with original notices, provenance and converter under
`fonts/microhei/` and in each application seed. Explicit user `font` and `fixed`
settings take precedence; otherwise each face independently prefers its local
PingFang SC or Ioskeley Mono cache before the bundled face. The 32-pixel fonts
are rendered from outlines, not enlarged low-resolution bitmaps.

The existing `acme-wqy14` launcher remains available for the legacy bitmap
font and its regression fixtures. With that font, ASCII stays VGA;
21,728 WenQuanYi glyphs cover additional Chinese and punctuation,
including `你`, `仅`, `单` and `，`. The font uses a 17-pixel line height and
13-pixel ascent. Coverage is not complete: `𠮷` remains unsupported, and two
oversized source glyphs (`揾`, `锕`) are deliberately omitted.

`prepare-root.sh` regenerates both font families from the checked-in sources
and converters under `fonts/`, including licenses and provenance in the seed.
Preparation needs Python 3, Pillow and FontTools pinned in
`requirements-build.txt`; the installed app needs none of these.
There are no build-time font downloads. Existing profiles
are preserved: preparing an older root installs the launcher but does not
change its chosen font. An existing profile can opt in by replacing its
startup `acme` command with `acme-start`; replacing the app alone does not
upgrade an existing personal root.

### Local plan9port fonts and Retina

Import the complete cached `16a` and `32a` directories for `PingFangSC-Regular`
and `IoskeleyMonoNF` from the local plan9port installation:

```sh
python3 fonts/import-plan9port.py rootfs
```

An optional second argument names another cache directory; the default is
`~/Library/Application Support/plan9port/fonts`. The importer checks all
relative subfont references before copying. It copies the font descriptions
and subfonts unchanged into `ROOT/lib/font/bit/plan9port`. Neither CoreText nor
a running fontsrv is needed in the guest. The desktop profile sources
`/lib/fontenv` before starting rio, selecting PingFang with `16a` on 1×
displays and `32a` on Retina. Rio terminals and later plain `acme` commands
inherit that font, rather than reverting to the small VGA default.
`acme-start` and `acme-ime-start` use the same defaults, with Ioskeley for
fixed text. Explicit `font` and `fixed` environment settings are preserved.
These grayscale fonts supply the detail that the 1-bit bitmap fallback lacks;
the bundled Micro Hei fallback also supplies density-matched grayscale glyphs.
The optional legacy VGA/WenQuanYi bitmap font retains its original dimensions.

The inline-IME Acme build also scales its insertion caret like plan9port:
on Retina its stem is 2 pixels wide and its end caps are 6×6 pixels; 1×
rendering is unchanged. Two private libframe objects implement the scaled
mask and matching save/restore rectangle without changing the reference
library or its ABI. Like font selection, this uses the startup `uiscale`.

The guest environment variable `uiscale` records the **startup** backing scale.
Stock guest libdraw has no live DPI font switching: moving between 1× and 2×
displays resizes the framebuffer and updates coordinates, but retains the open
fonts. Restart the session on the destination display to select the other size.
Fresh profiles also scale the initial rio window rectangle. Existing profiles
are preserved; adopt the `uiscale` branches in this repository's `profile` to
keep the same initial window size in points.

For an existing app root, run the importer against
`~/Library/Application Support/9vx ARM64/root` (or `9vx ARM64 Inline IME/root`),
install `fonts/fontenv` as `lib/fontenv` and `fonts/acme-start` as executable
`bin/acme-start` and `arm64/bin/acme-start`. Add `. /lib/fontenv` before
`plumber`/`rio` in the user's profile and update its startup command as above.
Save buffers and restart the session to update rio and its inherited environment;
existing windows do not change fonts when the profile is edited.
Packaging deliberately does **not** run the importer or include local caches.
Font licenses still apply to generated bitmaps; check redistribution rights
before sharing a root containing PingFang. No font downloads are performed.

As in the original 9vx, the guest user is the macOS login name unless `-u`
or `user=` names another. A booted terminal whose `/usr/$user` does not exist
gets a copy of `/usr/glenda`, which holds the default profile and plumbing.
A disk root such as HJFS has its own user table: add the user there
(`echo newuser luke >>/srv/hjfs.cmd`) or boot it with `-u glenda`.

As in the original 9vx, `#Z` is the macOS root directory and the Plan 9
root is `#Z` followed by its macOS path (for the app,
`~/Library/Application Support/9vx ARM64/root`). Bind any other macOS
directory into the namespace, for example in `/usr/$user/lib/namespace`:

```rc
bind '#Z/Users/luke/Documents/Notes' /usr/luke/Notes
```

The mount point must exist. Guest programs get the same access to `#Z` as
your macOS account, as in the original 9vx.

The HVF build adds Inferno's command device `#C`, which the original 9vx
does not have. `os` runs a macOS command with its standard input, output
and error connected to the Plan 9 process, and exits with its status:

```rc
os ls -l
os -d /Users/luke/Documents/Notes git status
echo hello | os tr a-z A-Z
```

`-d` sets the macOS directory (default: the root); `-n` gives the command
an empty standard input. `os` binds `#C` after `/`, adding `/cmd`, whose `clone`,
`ctl`, `data`, `stderr`, `status` and `wait` files are those of Inferno's
cmd(3). Closing the conversation, or interrupting `os`, kills the command's
process group. Commands run with your macOS account's permissions.
Closing the native window ends the guest session and reclaims its processes.
The Cocoa main thread never enters the kernel: copied events go to the kernel
owner, and immutable pixel snapshots return to Cocoa.

The default profile starts plumber **before rio**, so rio and every window inherit its
mount namespace. `prepare-root.sh` installs the stock `plumber` and `plumb`,
the mountpoint, and default text-file rules in `/usr/glenda/lib/plumbing`.
Existing user rules are preserved. `plumb /path/to/file:2` opens the file in
Acme and selects line 2. These defaults route text files to the `edit` port;
browser, mail and media applications/rules are not included in this desktop.

## Hosted boot and storage

With no program argument, `run` boots the staged system. The ARM64 bootstrap
starts on synthetic `#/`, publishes `/srv/boot`, and execs stock `/arm64/init`.
Init reconstructs the namespace, runs `/rc/bin/termrc` and the user's profile,
and supervises subsequent shells. Local directory roots use original 9vx's
`#~/mntloop`, so `/srv/boot` remains mountable after namespace reconstruction.
Direct executable arguments remain available for diagnostics and tests.

`prepare-root.sh` preserves existing namespace, termrc, profile and local
customizations. Fresh roots install the hosted defaults from this directory.
`termrc.local`, `profile.local`, and namespace includes provide customization.
Authentication daemons and Internet/TLS configuration are not required.

The original `#S` storage driver, file-backed `sdloop`, partition parser and
`#R` RAM disk run in the hosted kernel. Only explicitly supplied files are
attached; host physical disks are never automatically probed or formatted.
The loop device retains its opened backing channel across namespace changes.

Already-populated filesystem images can supply the root through stock ARM64
filesystem servers (`#Z` paths are macOS paths):

```sh
./run --root rootfs --boot -m hjfs -d '#Z/tmp/system.img'
./run --root rootfs --boot -m iso -d '#Z/tmp/system.iso'
```

HJFS attaches read/write; ISO attaches read-only through `9660srv`. Images
must contain `/arm64/init`, binaries, namespace and startup files. As in the
original 9vx, `/boot` is the kernel's `#//boot`; its files (`/boot/boot` and
the filesystem servers) are read at startup from the root's `boot` directory;
this is not a standalone firmware-bootable disk. Historical 386 `bzfs`, kfs,
fossil and venti boot payloads have not been ported or validated here.

Use `halt` in the default profile, or `/boot/boot -h`, for orderly shutdown.
For HJFS this requests its synchronous shutdown flush and waits for the
server to exit before terminating the guest kernel. Closing the native window
or selecting Quit now requests the same guest-managed flush, followed by host
image fsync. **Forcibly killing the runner bypasses this protocol.** Nothing
shuts down or reboots macOS. Direct `/dev/reboot` halt bypasses the helper.

Verification includes real init/profile execution and root remounting, RAM
holes/reset/cross-page I/O, long loop paths, unaligned/end-of-disk writes,
partitions and read-only rejection. A disposable HJFS image is formatted,
populated, booted, written, cleanly halted, and booted again to verify persisted
data. A generated ISO boots successfully, rejects writes and remains byte-for-byte
unchanged. The full suite passes 48 tests plus the HVF mechanism probe.
Desktop regression uses normal init/profile boot, not the direct rc launcher.

Current supported paths:

- **CLI:** rc, pipes/backpressure/EOF, command substitution, file creation,
  metadata changes, shebang exec, `/proc` notes/status, sleep/alarm, ARM64
  notify/noted, Tos PID, background-process cleanup and host SIGINT notes.
- **Shared runtime:** RFMEM, RFNOWAIT, full-width rendezvous, stock libthread
  channel/QLock scheduling, `/srv`, authenticated-or-no-auth 9P negotiation,
  mount/read/write/stat/unmount. Stock ramfs exercises a real user-space server.
- **Desktop:** old `/dev/draw`, layered software rendering, mouse/cursor/snarf,
  UTF-8 console input, resizable native presentation, stock rio and Acme,
  plumber file/address routing and unmatched-message rejection.
- **Network:** `/net/tcp`, `/net/udp`, `/net/cs` and `/net/dns` use macOS
  sockets and its resolver. TCP dial/listen/accept work on IPv4 and IPv6;
  connected UDP preserves datagram boundaries (including empty datagrams).
  Socket waits sleep only the calling guest process and can be interrupted by
  notes. DNS runs in isolated libc workers, never on the kernel owner thread.

No QEMU network or virtual NIC is needed. Addresses and routes are the Mac's;
guest `127.0.0.1` reaches the Mac, not a private VM. A guest wildcard listener
can expose a port on the Mac's network interfaces, so bind `127.0.0.1`/`::1`
for local-only services. Examples inside guest rc:

```sh
ndb/csquery /net/cs tcp!example.com!http
echo example.com ip | ndb/dnsquery
```

This is the hosted 9vx socket device, not 9front's full IP stack: no Ethernet,
DHCP, routing configuration, ICMP/ping, UDP headers mode or full DNS record
service. `/net/dns` supports host-address (`ip`) lookup. HTTPS/TLS and webfs
are not validated by the networking tests. The deterministic tests cover
loopback transfers, concurrent guests, notes, connection failures and address
binding; a separate live check fetched example.com with HTTP 200 through guest
rc and `/net/cs` (evidence: `.amp/in/artifacts/network-http.{out,log}`).

Validation commands:

```sh
make test       # execution probe and CLI/kernel black-box tests
make test-gui   # renders rio/Acme, saves, executes, plumbs, resizes, closes
make test-app   # packaged launch, persistence, native exit, HJFS restart
```

The GUI test prepares a fresh disposable root through the same script as
packaging and launches `acme-wqy14` with a separately built `run-ui-test`.
It feeds AppKit events through the view handlers and captures the real view
in an offscreen window, without taking focus or warping the user's cursor.
It does not require system-wide screen recording or input permissions.
It checks twelve screen replacements at 800×600, 1200×800 and 1024×768,
then edits and saves again. Physical edge-dragging and multi-monitor/fullscreen
transitions are not covered by this automated test.
The normal `run` binary contains no test-control channel. Artifacts are in
`.amp/in/artifacts/`. The default test also calls the text-input protocol to
check preedit replacement/selection, cancellation, exact committed UTF-8, and
overlay bounds at 320×240. It checks WQY subfont loads for Chinese/punctuation
and captures the saved mixed-language text for visual inspection, including
an explicitly unsupported glyph. A second guest runs a raw console reader to verify
that preedit/cancellation send no bytes and commit/unmark send text exactly
once. These protocol calls do not exercise a system IME.

`python3 test_gui.py --hidpi` additionally imports the local font caches into a
disposable root and tests 1× selection and real Retina backing scale, Chinese
subfont loads, exact saved input through point-coordinate clicks, preedit,
2×→1×→2× backing changes, odd-sized resize, editing after resize and clean
shutdown. It requires the caches above and a Retina display. Add `--inline`
with `run-ime-test` and `acme-ime.arm64` built to check inline composition,
the guest-pixel-to-Cocoa-point caret conversion, the rendered insertion caret's
stem/end-cap dimensions and complete erasure when it moves. Scale transitions are injected
through the real resize handler; physically moving between monitors and native
IME candidate panels are not covered. The original bitmap fixtures explicitly
use a test-only 1× override; production always uses AppKit's backing scale.

Add `--bundled-fonts` to the `--hidpi` command to test clean installations
without importing any local caches. This runs the same 1×/Retina, input,
resize and new-window font-inheritance checks using the bundled regular and
monospace faces. It can be combined with `--inline`. `test_fonts.py` separately
checks serialized glyphs, coverage, proportional versus monospace advances,
grayscale antialiasing and independently rendered 16/32-pixel masks.

`python3 test_gui.py --ime-native` is a separate, opt-in smoke test requiring
an unlocked desktop, an enabled Doubao Pinyin input source and Apple ABC.
It brings up a visible test window and feeds CG-backed key events into that
view (no global event injection). It checks real IME `ni` → Escape,
`ni` → Space twice, ABC Option-E
then E, and exact `你你é` bytes saved by Acme. It restores the input source and
previous foreground application on normal completion. The ordinary synthetic
`NSEvent` text fixtures bypass IMK, so they cannot substitute for this test.
Neither test covers physical keyboard/mouse delivery or the system candidate
panel's visual placement; view captures include only the app-owned overlay.

## Memory and process capacity

Defaults now match the original 9vx `main.c` and `a/mem.h`:

| Resource | Earlier HVF prototype | Current / original 9vx default |
| --- | --- | --- |
| Guest physical page pool | 64 MiB | 256 MiB |
| Process slots | 32 | 1380 |
| Per-process user virtual-address window | 64 MiB | 1 GiB |
| User stack reservation | 64 KiB | 16 MiB |

Process capacity follows the original formula `min(100 + 5 × memory MiB, 2000)`:
the default is **1380**, not 2000. Slots include kernel processes. The CLI
supervisor, test parent, timer and filesystem I/O kproc leave 1376 slots in the capacity
test. Concurrent I/O can create more kprocs; the GUI also uses a resize kernel
process. These are scheduled guest processes, not
1380 macOS processes or threads.

The stack occupies the upper 16 MiB of the user window; heap growth is no
longer capped at 32 MiB. The prototype's 16 MiB image / 32 MiB file limits are
also removed: image layout is checked against the stack boundary. All 32
user-address blocks are mapped at stage 1; the EL1 bridge remains inaccessible
to EL0 immediately above the 1 GiB window. Pages and stacks are demand-backed,
not eagerly committed for every process. HVF still requires 16 KiB pages,
so the pool contains 16384 pages rather than the original x86's 65536.

Capacity tests touch and verify 224 MiB, exercise two independent 96/112 MiB
address spaces, high-address mappings, a 256 KiB stack frame, a 40+ MiB
executable through both initial load and exec, and two rounds of 1376 live
children with complete slot/page reclamation. Timer yields to the same
process retain its mappings, and the preemption thread does not request exits
while the kernel installs mappings for another address space.

This aligns capacity, not exhaustion recovery: no guest swap/pager is enabled
(original 9vx also sets `conf.nswap = 0`), and exhausting the page pool or
process table can still panic. Host kernel allocations are additional to the
256 MiB guest pool. The historical sections below retain their old counts.

## Blocking host I/O isolation

The port now links original `sched.c` and `kprocdev.c`: ordinary processes run
on cpu0; kernel processes use the original separate run queue and dynamically
created pthread execution contexts, each with a thread-local `Mach`. A kernel
process is not permanently tied to one pthread. The original MAXMACH limit
remains 32, including cpu0; this is not multi-vCPU user execution.

`makekprocdev(&fsdevtab)` moves complete filesystem device callbacks onto
reusable `*io*` kernel processes. Channel operations, error stacks and wakeups
now execute there, not just the underlying POSIX calls. Spin locks support
contention; shared filesystem identity/Qid caches are synchronized. The old
per-POSIX-call filesystem wrappers and duplicate I/O copies are removed.
The kprocdev wrappers copy buffers and resolve user destinations again after
sleeping, since shared-memory siblings may change their mappings.

Platform exceptions remain deliberate: HVF and the bootstrap supervisor stay
on cpu0; the resize kproc uses original `procwired` affinity to join cpu0 before
touching framebuffer state. Cocoa stays on the native main thread. Network
sockets retain their existing nonblocking/poll integration and DNS workers.
Console writes and filesystem attach (not wrapped by original kprocdev)
retain the host-only work adapter. No worker executes guest ARM64 code.

Notes interrupt blocking I/O with a non-restarting signal; cancellation retries
cover the pre-call race. Completion is published with acquire/release atomics,
and callers retain their buffers until completion. Shutdown drains guest
processes and their channel closes, stops I/O kprocs, wakes every idle scheduler
thread, joins them all, then frees their state. A kernel process consumes a
process slot, as in the original; the final log reports reclaimed I/O kprocs.
Uninterruptible macOS operations still cannot be forced to finish. Diagnostic
stderr and startup plumbing are not a claim of universally asynchronous I/O.

Regression tests block one and eight simultaneous FIFO opens, release the
eight in reverse order, stall Unix-socket reads/writes, and fill stdout while
another guest makes progress. They verify payloads, repeated alarm cancellation,
process recovery, worker shutdown and full guest-page reclamation.

## VX / 9vx ownership

`vx32/src/libvx32/arm64.{c,h}` and `arm64-bridge.S` own the ARM64 execution
mechanism: HVF VM/vCPU lifecycle, stage-1 exception bridge, stage-2 page mapping,
register/SIMD context switching and preemption. This backend has no 9vx headers,
processes, executable formats, syscall numbers or note handlers. Its permissions
use the original VX read/write/execute bits. A standalone native validation
linked only the backend and exercised traps, saved state, preemption, NX,
failed creation and repeated destruction without linking the Plan 9 kernel.
The implementation remains macOS/HVF-specific; the existing x86 VX32
implementation remains intact. The goal is to replace VX32's execution backend,
not redesign its clients or remove coupling already present in original 9vx.
This is not an OpenBSD port or an architecture-neutral VM framework.

Like the original VX32 run contract, `vxarm_run` accepts ordinary CPU state and
returns a trap with updated state. Its public header contains no HVF types or
vCPU handles. PC/SP/NZCV, general/SIMD registers and TLS describe EL0 only;
EL1 entry/resume addresses, HVC decoding and bridge-interrupted preemption stay
inside the backend. Syscalls return a PC past SVC; page faults retain the
faulting PC. The kernel still decides fault resolution and scheduling.
Fork copies CPU state; notes save/change/restore it directly. There are no
HVF register operations in 9vx and no separate scheduler save/restore callbacks
for the shared vCPU. The ARM64 layout and fault metadata remain explicit rather
than pretending to be x86 registers.

Validation after this boundary change: the existing probe and 48 tests pass,
as does the rio/Acme/plumber GUI regression. A standalone backend-only check
also verified syscall/fault PCs, state copies and isolation, NZCV, SIMD, TLS,
preemption, NX, bridge protection and repeated teardown. Logs are under
`.amp/in/artifacts/vx-boundary-{tests,gui,standalone}.log`.

The former root `run.c` is now `vx32/src/9vx/hvf/main.c`. It owns the ARM64
CPU entry, syscall and note ABI, and the hosted launcher. Normal executable
loading belongs to original `a/sysproc.c:sysexec`, with ARM64 format/stack parameters.
The portable 9vx kernel continues to own processes, segments, namespaces,
channels and devices. Its MMU adapter maps kernel-owned physical pages into VX;
the VX backend does not allocate Plan 9 segments or decide how faults resolve.

Segment attachment now uses original `segattach` and its `Physseg` registry,
hole search and allocation. Segment growth uses `syssegbrk`/`ibrk`, `brk_`
uses its original syscall directly, and code flushing uses `syssegflush`.
The ARM64 adapters retain byte-range/ABI validation, unaligned-attachment
normalization and protection of the diagnostic loader's image slots. The previous
HVF window bounds and shared-shrink restriction now live in `segment.c`, with
HVF-only guards; executable shared mappings are invalidated there as well.
These changes are mirrored in `segment.ed`; applying the added generator
commands to the prior generated source produces the current file byte-for-byte.
The probe, 48 existing regressions and GUI regression pass again (logs:
`.amp/in/artifacts/segment-{tests,gui}.log`).

Normal boot and guest exec now use original `sysexec`: two-pass argv copying,
temporary ESEG, close-on-exec, Image-backed TEXT/DATA, separate zero-fill BSS,
stack relocation and process reset. ARM64 adaptations specify the extended
entry header, 64 KiB data alignment, 64-bit argv, 16-byte SP alignment and Tos.
The temporary stack avoids retained attached segments, including those enclosing
the old fixed stack location. Host buffers may cross adjacent DATA/BSS segments
but cannot cross unmapped holes. `sysproc.ed` contains the same exec body.

Normal startup constructs only initial arguments, then execs guest `/boot/boot`
through that same path. The eager host-file loader survives solely for explicit
direct-binary diagnostics; it is not the desktop or guest-exec path. That debug
mode still combines data/BSS and must not be used to validate file-backed reload.
Modern 9front partial-page `segfree` semantics remain a deliberate compatibility
addition rather than a second exec implementation.

Device reset/init/shutdown now go through original `chandevreset`, `chandevinit`
and `chandevshutdown`, replacing the launcher's manually selected callbacks.
This also fixes stray device-attach diagnostics in interactive terminals.
Storage remains explicit-only: reset does not probe host physical disks.

Validation: `make test` passes the probe and 48 tests, including nonzero DATA
reload after freeing two modified pages, retained high-address segments, failed
exec, large images, pipelines, HJFS persistence and ISO boot. The diagnostic eager
loader fails the same reload check, confirming it distinguishes file backing
from zero-fill. Normal-boot rio/Acme/plumber, save/commands/resize and teardown
pass `make test-gui`. Logs: `.amp/in/artifacts/exec-full-final.log`,
`exec-gui-final.log`, and `exec-reload-negative.log`.

Original `a/devcons.c` now supplies `#c`, kmesg/kprint, identity/configuration
files, cooked/raw GUI keyboard queues and time interfaces. Native descriptor
transport lives in `hvf/tty.c`; inherited fd0/1/2 are separate `#H` channels,
not fake console qids. CLI input deliberately retains host terminal editing,
configured erase and transient EOF; guest raw controls adapt host termios.
Kernel diagnostics retain stderr routing. Host identity strings are writable
allocations, 32-bit time fields remain four bytes on LP64, and guest panic/swap
controls return errors instead of crashing the host.

Original `time.c` supplies the sorted timer list, alarms and independent
`*timer*` kproc using SIGURG wakeups. Scheduling uses a monotonic host clock;
wall-clock reads remain separate. Shutdown stops and joins this service with
the existing kernel workers. The owner event poller no longer implements
Plan 9 timers; VX's preemption helper only exits the vCPU.

The hosted bootstrap still publishes `/srv/boot` and runs stock ARM64 init.
Original `conf.c` now supplies ini parsing, lookup and environment export.
The monolithic x86 main/initcode and x86 exec/register code are not mechanically
copied: the ARM64 platform adapter and explicit test launcher remain. This is restored
ownership and reuse of portable modules, not source identity with 386 9vx.

### Debug registers and boot configuration

Original `devproc` exposes the pinned 9front ARM64 ABI: 280-byte `regs`
(R0–R30, SP, PC, PSR, type) and 520-byte `fpregs` (32 SIMD registers, FPCR,
FPSR). Stop the target before writing. The 9vx adapter snapshots VX CPU state
around original `procctl` and restores debugger changes before resuming;
VX does not implement debugger policy. Invalid or misaligned PC/SP writes
fail without changing registers; PSR writes can change NZCV, not privilege bits.
Stock guest `acid` is staged and tested stopping a child, reading R0, changing
R0/PC and resuming it. The guest fixture also checks executed SIMD changes.
This is not complete debugger support: kernel `kregs`, hardware watchpoints,
software-breakpoint delivery and single-step workflows remain unsupported.

Before the executable or `--boot`, the launcher accepts `-f plan9.ini`,
`-r path` / `--root path`, `-u user`, `-i command`, `-im`, and `key=value`.
Later fields override earlier ones. `memsize` / `*memsize` accepts 32–1024 MiB;
the process pool follows original `min(100 + 5*MiB, 2000)` sizing. Ordinary
fields enter the guest environment; `*` fields remain kernel-only. `/dev/config`
exposes the supplied fields. Each ini file is limited to 3008 bytes and the
combined configuration to 100 fields; invalid input fails before boot.

`sdloop0` through `sdloop9` accept `ro 'guest-path'` or `rw 'guest-path'` for
existing images, using original `sdloop`/`#S`. `bootmethod=hjfs|iso` with
`bootdisk=#S/sd00/data`, or `nobootprompt=hjfs!#S/sd00/data`, selects a disk
root; `init` and `initarg` select init behavior. No automatic disk discovery,
formatting or host physical-device passthrough is added. `cpulimit` and ether
configuration fail explicitly rather than being silently ignored. Historical
386 filesystem payloads remain outside the supported ARM64 boot set.

Verification: `make test` passes the HVF probe and 52 tests, including stock
acid, ini overrides/identity/environment, read-only/writable configured disks,
HJFS boot/persistence and ISO boot; `make test-gui` passes rio/Acme/plumber,
resize and shutdown regressions. Logs: `.amp/in/artifacts/debug-config-full.log`
and `.amp/in/artifacts/debug-config-gui.log`.

## System call coverage

The pinned 9front `sys.h` assigns **52 syscall numbers** (0–53 except 48/49).
All 52 now have dispatch paths; this means ABI entry coverage, not support for
every 9front device, segment type, rfork extension or debugger operation.

| Area | Behavior |
| --- | --- |
| Memory | `segattach` for `memory` and `shared`, `segbrk`, `segdetach`, `segfree`, `segflush`, `brk_` |
| Semaphores | `semacquire`, `semrelease`, `tsemacquire`: 32-bit guest words, shared-segment wakeups, timeout and note interruption |
| Time | `_nsec` returns the full 64-bit timestamp in the ARM64 return register, alongside sleep/alarm |
| Process / namespace / files | Existing exec/rfork/exit/wait/notes/rendezvous and file/mount/stat calls remain connected to the native kernel |
| Legacy compatibility | `_errstr`, `_fsession`, `_stat`, `_fstat`, `_mount`, `_read`, `_write`, `oseek`, `_wait`; `sysr1` keeps 9front's eve check |
| Obsolete calls | `_wstat` and `_fwstat` return the same “recompile” errors as 9front; they are not fake successes |
| Invalid numbers | Unassigned 48/49 and unknown numbers return an error and post `sys: bad sys call`; a note handler can recover |

Attached segments survive exec unless marked `SG_CEXEC`; an overlapping new
executable is rejected before replacing the current image. Segments use the
16 KiB HVF page size and the current 1 GiB virtual-address window. Shrinking
a shared segment is rejected. `segfree` clears resident partial pages and
discards complete pages. Normal exec reloads initialized DATA from its Image
after complete pages are discarded; BSS faults back as zero. The explicit
direct-binary debug loader is an exception, not the normal boot path.
Physical/global segment devices are not supplied.

`segflush` invalidates instruction caches and permits execution in the flushed
segment, including writable generated-code segments. Text remains read-only;
ordinary writable memory remains non-executable until flushed. The host is
not a security sandbox, and this intentionally allows guest self-modifying code.

`syscallcheck.c` exercises the new calls through a real ARM64 binary, including
fork isolation/sharing, partial-page boundaries, segment overlap and recycling,
exec retention, multiple semaphore waiters and interruption, generated-code
modification, legacy records, signed seek offsets and invalid-call notes.
`make test` runs it in disposable roots along with the existing regressions;
`sh build-guest.sh` rebuilds all fixtures using the reference compiler.

Known limits: no swap/pager or complete ARM64 breakpoint/stepping support.
Memory exhaustion still panics. GUI IME support is a prototype with approximate
candidate positioning; Plan 9 compose remains unsupported.

### Remaining work by owner

The portable scheduling, device lifecycle, console, timers, segment management
and normal exec paths now reuse the original kernel. This is not identical source
or a promise that every historical startup option works. Remaining differences
should be addressed in their owning layer, not added to VX:

| Remaining capability / difference | Owner and affected use |
| --- | --- |
| Remaining debugger operations | 9vx ARM64 trap/devproc adapter; registers work, but kernel registers, watchpoints and breakpoint/stepping workflows remain unsupported |
| Remaining historical configuration | 9vx hosted startup/devices; conf.c is reused, but cpulimit and ether configuration are explicitly unsupported |
| Compose and IME | Cocoa IME prototype handles preedit/commit; exact guest caret positioning, broader IME validation and original latin1 compose remain open |
| Distribution and root upgrades | Local standalone `.app` is built and tested; notarization, older-macOS compatibility and automatic personal-root migration are not implemented |
| Additional filesystem shutdown | Window-close/Quit safely halts the managed HJFS root and syncs host images; arbitrary user-started filesystem servers need their own shutdown integration |
| Additional historical filesystem boot payloads | ARM64 guest programs/boot dispatch; HJFS and ISO tests do not validate bzfs/kfs/fossil/venti |
| Network protocol extensions | Hosted devip and guest services; not VX or a new full IP stack; TLS/auth remain low priority |
| Resource-exhaustion recovery | Portable kernel/page allocator; default swap was also disabled in original 9vx |

Necessary platform differences remain ARM64 registers/ABI, the HVF exception
bridge and page mapping, and Cocoa instead of Carbon. Host polling/DNS adapters,
the direct-file diagnostic launcher and launch-job bookkeeping remain different
from original 9vx; no claim is made that every platform helper has been eliminated.
Affine-warp draw opcode `w` is not supported;
the tested rio/Acme path does not require it. Ordinary shutdown closes processes
but is not a guest power-management protocol. Trust the binaries and root:
the POSIX device follows host symlinks and is not a chroot.

The stages below record the implementation history; their limitation lists
describe those stages, not the current desktop above.

## Build and run

Requires an Apple Silicon Mac, Xcode Command Line Tools, Python 3.9 or later,
and Pillow for font conversion during root preparation/packaging
(validated with Pillow 13.0.0).
Running a built `hello.arm64` needs no QEMU, root access, or paid signing
identity. A fresh checkout restores guest binaries from the checked-in archive.

Install the pinned Python build dependency in an isolated environment first:

```sh
python3 -m venv .venv
.venv/bin/python -m pip install -r requirements-build.txt
export PATH="$PWD/.venv/bin:$PATH"
```

After host dependencies are installed, application assembly requires no network:

```sh
make app           # build dist/9vx.app without an external VM
make test          # prepare rootfs, run execution probe and kernel tests
./run hello.arm64 alpha beta
./run hello.arm64 isolate 7 --next hello.arm64 isolate 83
./run rootfs/bin/rc -c 'echo rc-started; echo child-two; x=ok; echo $x'
./run rootfs/bin/rc -i
```

`prepare-root.sh` also copies stock `/rc/lib/rcmain` and creates `/env`, `/fd`
and `/tmp` mount points. It uses the checked-in ARM64 archive and ignores
`NINEFRONT_VM`; that variable is only for explicit source rebuilding. Run from this
directory, or pass `--root /absolute/path/to/rootfs` before the program path.
The first program path is a host path; subsequent guest exec paths resolve
inside the guest namespace. Tests use disposable rootfs copies for writes.

The Makefile builds new C code with warnings as errors (legacy imports use
their separate compilation flags) and ad-hoc signs the executable
with `com.apple.security.hypervisor`. The test exits on failure and has a
timeout for each subprocess. The runner itself has no fixed lifetime limit;
use `exit` or Ctrl-D at an empty prompt to end an interactive session.

## Stage 1: execution, exception bridge, and preemption

1. An EL1 `eret` enters EL0. EL0 executes `svc #0x42`.
2. The lower-EL AArch64 synchronous vector branches to an EL1 bridge containing
   `hvc #1; eret`. HVC exits to the macOS host process.
3. The host checks the HVC syndrome, EL1 execution mode, the saved EL0 mode,
   the original SVC syndrome, and the exact EL0 return PC. It checks distinct
   64-bit sentinels in X1–X30 and SP_EL0, then returns 0xbeef in X0.
4. EL0 adds 7 and makes a second SVC. The host requires X0 == 0xbef6 and the
   second return PC, then returns 0xcafe.
5. EL0 enters a loop containing only `add x20, x20, #1; b loop`. A separate
   host thread calls `hv_vcpus_exit` approximately every 20 ms. The main thread
   requires five canceled exits with EL0 mode, a PC inside the loop, increasing
   X20, X0 == 0xcafe, and preserved remaining registers. Zero-progress exits
   caused by requests racing with entry are not counted.
6. The helper thread is joined and the vCPU, VM, and memory are released.

Only the main thread owns and accesses the vCPU registers. The helper uses
the cross-thread exit API. This tests forced exit and resumption, not a full
Plan 9 process scheduler or hard real-time preemption latency.

## Observed result

On luke-mba, macOS 27.0.1 (26A434), ARM64, on 2026-11-04:

- Initial run and 50 consecutive repeat runs passed.
- The 50 repeats covered 100 SVC round trips and 250 progressing loop slices.
- HVC exit syndrome was 0x5a000001; the exposed PC was already after HVC
  (0x40001004). The host resumes at that exact instruction, never advances
  ELR_EL1 past the original SVC return location.
- Example slices ran about 20–25 ms. This includes the requested timer period
  and host scheduling, and is not a measurement of exit-delivery latency.
- Logs: `.amp/in/artifacts/verification.log` and `repeated.log`.

## Stage 1 limitations

The guest image is hand-written position-independent AArch64 assembly, not a
9front executable. SVC immediates distinguish the two test calls; there is no
9front syscall dispatcher or executable loader yet.

Stage-1 MMU is disabled. A single 64 KiB stage-2 mapping is RWX. EL0/EL1 memory
permissions, page faults, multiple address spaces, user-pointer translation,
SIMD/FP state, flags preservation, and untrusted-code isolation have not been
validated. This layout is a mechanism test, not a secure sandbox.

The existing QEMU/HVF 9front environment remains unchanged. The chosen next
direction is adapting old 9vx, with a pinned 9front user space, rather than
creating a hosted platform in current 9front.

## Stage 2: real ARM64 program

`hello.c` is a normal Plan 9 C program linked with the stock libc and startup
code. `build-guest.sh` compiles it with `7c hello.c` and
`7l -o hello.arm64 hello.7` in the existing VM, copies the executable back,
and removes its temporary build directory. Override `NINEFRONT_VM` to point
to a different diskless setup. No guest instruction patching is performed.

```sh
sh build-guest.sh
make test
./run hello.arm64 alpha beta
```

Expected stdout:

```text
hello from 9front arm64
alpha
beta
```

The loader reads the 40-byte big-endian Plan 9 R_MAGIC header, loads text at
0x10000 (including the header), aligns data to 64 KiB, and zero-fills BSS.
It supplies argc/argv and a zeroed Tos area on a 64 KiB stack. The original
libc startup sets R28 (static base) and calls main. System calls use R0 for
the number and eight-byte argument slots beginning at SP+8. Plan 9 int/long
remain 32-bit even though pointers are 64-bit.

Initially implemented calls (Stages 2–3; Stage 5 extends these):

- PWRITE (51), used by libc `write`: only stdout/stderr. The old kernel
  implements offset -1 and nonnegative explicit offsets, and rejects other
  negative offsets. The console device ignores a valid explicit position.
  Invalid descriptors, buffer ranges, and counts return -1. Kernel error text
  is logged; the guest `errstr` syscall is not implemented yet.
- EXITS (8): nil/empty status returns host status 0; a nonempty string returns
  host status 1 and is logged. Unsupported syscalls and loader errors return 2.

Guest stdout goes to host stdout; loader and syscall diagnostics go to stderr.
`test_run.py` checks exact output, argument delivery (including empty, spaced,
and Unicode arguments), nil/empty/failure exits, invalid writes, unsupported
calls, wrong architecture, invalid entry, oversized BSS, and truncated images.
The fixture also checks initialized data and BSS from inside the guest.

The same compiled binary was run in QEMU 9front and this runner, with identical
SHA-256 hashes and byte-for-byte identical stdout for `alpha beta`. Evidence
is in `.amp/in/artifacts/stage2-*`. `make test` also reruns the stage-1 probe.

## Stages 3–4: old kernel integration and multi-process boot

`vx32/` is a checkout of https://github.com/9fans/vx32 at
`9d17e4db4a1718a9a6a50c89cc9ca0af149ccd05`, with local ARM64 changes.
The parent Makefile compiles the portable kernel sources directly as native
ARM64 objects. `9vx/hvf/kernel.c` supplies the platform hooks and supervisor;
`9vx/hvf/label.S` saves native kernel contexts. The former `singleproc.c`,
fake `pexit` and permanent-channel shim have been removed.

The active paths are:

- `procinit0 → newproc → ready → schedinit/sched → _runproc`: original run
  queues and per-process native kernel stacks, not a replacement scheduler.
- `sysexits → pexit → closefgrp/cclose + putseg → sched → mmurelease`:
  actual descriptor closure, wait-record delivery, segment/page reclamation
  and recycling of the Proc slot. The supervisor uses original `pwait` and
  sleep/wakeup. Only after the last process is reaped does control return
  to main for VM teardown; guest exit does not longjmp out of the kernel.
- `fault → fixfault → newpage → putmmu`: original PTE/Page allocation for
  demand-zero data and stack pages. `putseg/freepte/putpage` return them.
- `syspwrite → dowrite → fdtochan → Dev.write`: original descriptor checks,
  offsets, channel refcounts and nested error unwinding, with a host console.

### Address spaces and preemption

The kernel page size is 16 KiB for this target, matching macOS/HVF. A 64 MiB
unlinked backing file supplies physical pages. Each process reserves a separate
64 MiB host alias window; mappings there refer to its kernel-owned physical
pages. On a switch, `mmuswitch` removes the previous stage-2 mappings and
installs the selected process's resident pages at the same guest addresses.
Text is RX; data and stack are RW/NX. Loader copies use writable host aliases.

A fixed stage-1 identity table gives the user window Normal cacheable memory.
This is necessary for 9front libc's exclusive/atomic accesses (the original
MMU-off prototype traps on those accesses). The EL1 exception bridge and
translation table are inaccessible to EL0. Stage 1 uses 32 MiB blocks; actual
per-process residency and permissions are enforced by 16 KiB stage-2 mappings.
Faults retry the original instruction, not PC+4. Invalid accesses terminate
the offending process without killing its siblings.

One host thread owns one vCPU and all kernel state. A helper requests an HVF
exit every approximately 5 ms, without entering the kernel. Canceled exits
and syscall boundaries enter the real scheduler. Context switching saves
X0–X30, PC/PSTATE, SP/exception/thread registers, all 32 SIMD registers and
FPCR/FPSR. This is not a hard real-time scheduling guarantee.

`--next` supplies additional programs to the native supervisor. Up to eight
are resident concurrently; further jobs reuse exited process slots. This is
a boot/test launcher, not a guest implementation of rfork or exec.

The ABI adapter explicitly converts ARM64's eight-byte syscall slots into
the legacy kernel's 32-bit slots. It rejects pointers above 4 GiB instead of
silently truncating them. This is a transition for the low-address loader,
not complete 64-bit kernel ABI support. `syspwrite` uses memcpy to read the
potentially unaligned 64-bit offset. Matching `.ed` generator edits are kept.

### Verification and remaining boot work

Stage 4 verification ran the original mechanism probe and 12 black-box groups:
the existing syscall/loader checks, two CPU-bound jobs with distinct data,
BSS and stack sentinels plus floating-point accumulators, 48 jobs recycling
process/page/error-stack state, and failed jobs alongside healthy siblings.
Protection checks include text writes, execution from data, invalid reads and
EL0 access to the bridge. Malformed executable loading also follows pexit.
Every completed boot asserts all 4096 pages are free, every process is dead,
and all child waits and console-channel closes were accounted for.

Evidence is in `.amp/in/artifacts/scheduler-tests.log` and
`scheduler-demo.{out,log}`. In the recorded two-job run, both 20-million-step
loops completed, with 4 EL0 preemptions, 8 resolved guest faults, 2 waits,
3 process releases and all 4096 pages returned. Counts can vary with timing.
`make clean all test` passed, followed by 30 complete repeated suites (including
1440 jobs in the process-recycling cases). The rebuilt fixture's single-job
`isolate 7` output also matches QEMU byte-for-byte; hashes and output are in
`scheduler-fixture-sha256.log`, `scheduler-qemu.out` and `scheduler-hvf-single.out`.
The executable links only Hypervisor.framework and libSystem, not QEMU/vx32.

## Stage 5: root namespace, rfork/exec, and stock rc

The native supervisor mounts `#Z` followed by the `--root` path (default
`rootfs`) on `#/`, so `..` at `/` stays there. It binds the original environment
device `#e` at `/env` with MCREATE and the descriptor device `#d` at `/fd`.
Each initial process gets stdin/stdout/stderr channels and a copied namespace
and environment. The supplied rc and commands are unchanged ARM64 binaries.

`sysrfork` now clones the guest register state and delegates segments, file
groups, namespace and environment to the old kernel. Invalidating mappings
lets old `fault/fixfault` copy shared pages before use (`conf.copymode=1`,
so copies may happen on reads, not only writes). The ARM64 exec adapter reads
through `namec/Chan`, copies 64-bit argv, validates the image before replacing
segments, closes CCEXEC descriptors and resets notification state. It uses
the shared ARM64 loader, not the old x86 `sysexec`. `brk` grows the old BSS
segment below the bounded stack. Child exit and await use old `pexit/pwait`.

The syscall adapter now handles bind, chdir, close, dup, exec, exits, open,
rfork, create, fd2path, brk, remove, notify registration, seek, errstr, stat,
fstat, await, pread and pwrite. Pointer slots reject addresses above 4 GiB;
integer slots accept signed 32-bit arguments such as `dup(1, -1)`. File
offsets remain 64-bit. This is still a low-address compatibility adapter.

An actual failed create on a non-creatable mount exposed stale channel
owners after the old error-stack nonlocal jump. The native build now keeps
`namec`'s cleanup owners volatile; the guest receives an error and can exit
without crashing the host or closing its root channel. Matching generator
edits are retained.

Stage 5 verification ran the mechanism probe and 18 black-box test groups. New
coverage includes 48 consecutive rc fork/exec/wait cycles, nested rc with
environment inheritance, file creation/read/append/chdir, malformed and
missing exec recovery, non-creatable mount error unwinding, root `..`
traversal, and guest-initiated fork isolation of data/BSS/stack/environment.
Every finished boot still checks all 4096 pages were returned and every
created process was released. A clean build and test passed, followed by
20 complete repeated suites (960 rc loop iterations alone). Evidence:
`.amp/in/artifacts/rc-tests.log`, `rc-repeated.log`, and `rc-demo.{out,log}`.

## Stage 6: pipes and persistent interactive rc

The original `devpipe.c` and `qio.c` implement guest pipes, including queue
backpressure, reader/writer sleep and wakeup, EOF, and errors when the reader
closes. These are kernel channels, not host shell pipelines. rc pipelines,
redirection and command substitution run without QEMU. ARM64 integer syscall
arguments now consume only their low 32 bits: the high half of an eight-byte
argument slot is unspecified. Treating that padding as part of the value
previously rejected valid rc reads and truncated command substitution.

Console input uses a kernel QLock and Rendez. A process awaiting input sleeps
while other guests run. The vCPU owner polls input at guest yield points;
when nothing is runnable, the owner blocks in poll until input is available.
No host input thread enters the kernel, and an idle shell does not spin the
scheduler. The existing 5 ms preemption helper remains active.

Run `./run rootfs/bin/rc -i` in a macOS terminal for the `% ` prompt. Host
canonical editing, erase, echo and EOF handling remain enabled; no terminal
settings are modified. Ctrl-D at an empty line ends a foreground `cat | cat`
and returns to rc; Ctrl-D at the rc prompt exits the runner. `exit` also works.
There is no longer an unconditional ten-second alarm. This is a terminal
adapter, not a full Plan 9 console driver: Ctrl-C still terminates the whole
runner through the host's SIGINT, rather than delivering a guest note.

`make test` runs the mechanism probe and 23 black-box test groups. New cases
check a 65,537-byte binary write through a three-process pipeline (larger
than the 32 KiB pipe queue), early reader closure, multi-command substitution,
and a CPU-bound guest completing while another guest awaits host stdin.
The PTY test idles beyond the old timeout, runs 40 pipeline commands, exercises
erase and foreground EOF, resumes rc, then exits with unchanged terminal
settings and all guest pages returned. Logs: `.amp/in/artifacts/terminal-tests.log`.

A separate PTY session stayed idle for 60 seconds, then completed 200
pipeline/substitution cycles and exited normally: 1002 process releases
(including rc and the supervisor), with all 4096 pages returned. Host CPU
time grew by 0.11 seconds during that idle minute on luke-mba. The raw session
is recorded in `.amp/in/artifacts/terminal-session.log`.

Still missing: shebang exec (use `rc script` instead), notes delivery,
kernel timed sleeps, swap/pager, populated Tos, networking, graphics and a
complete ARM64 syscall ABI. RFNOWAIT is explicitly rejected. Shared-memory
rfork modes have not been validated. Unsupported timer/swap/9P mount paths
fail explicitly; memory exhaustion panics. Background jobs and guest signal
handling are not yet supported. The embedded 386 boot program is not used;
the native supervisor launches the selected ARM64 program instead.

The POSIX device prefixes paths with the selected root and clamps root `..`,
but follows host symlinks: **this is not a chroot or a security sandbox**.
Use a dedicated trusted root without links to sensitive host files, and do
not run untrusted binaries. Runtime execution uses only macOS/HVF, never QEMU.
