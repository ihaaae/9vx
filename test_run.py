"""Black-box checks for the real 9front executable loader and syscall ABI."""
import os
import contextlib
import pathlib
import pty
import pwd
import re
import select
import shutil
import socket
import struct
import subprocess
import tempfile
import termios
import time
import unittest

HERE = pathlib.Path(__file__).resolve().parent


def read_until(fd, marker, timeout=5):
    output = b""
    deadline = time.monotonic() + timeout
    while marker not in output:
        remaining = deadline - time.monotonic()
        if remaining <= 0 or not select.select([fd], [], [], remaining)[0]:
            raise AssertionError(f"waiting for {marker!r}, got {output!r}")
        chunk = os.read(fd, 65536)
        if not chunk:
            raise AssertionError(f"EOF before {marker!r}, got {output!r}")
        output += chunk
    return output


class LoaderTest(unittest.TestCase):
    def run_guest(self, *args, program=None, options=()):
        return subprocess.run(
            [str(HERE / "run"), *options, str(program or HERE / "hello.arm64"), *args],
            capture_output=True, timeout=12, cwd=HERE,
        )

    def test_original_memory_capacity_and_large_address_spaces(self):
        program = str(HERE / "syscallcheck.arm64")
        cases = [(["capacitymem"], [224]),
                 (["capacitymem", "96", "--next", program, "capacitymem", "112"], [96, 112])]
        for args, sizes in cases:
            with self.subTest(sizes=sizes):
                result = subprocess.run([str(HERE / "run"), program, *args],
                                        capture_output=True, timeout=30, cwd=HERE)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertCountEqual(result.stdout.splitlines(), [
                    f"capacity: {size} MiB touched, high addresses and 256 KiB stack verified".encode()
                    for size in sizes])
                self.assertIn(b"pages 16384/16384 free", result.stderr)

    def test_original_process_capacity_and_slot_reuse(self):
        # Supervisor, parent, timer and filesystem kproc occupy four slots.
        result = self.run_guest("capacityproc", "1376", program=HERE / "syscallcheck.arm64")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"capacity: 1376 simultaneous children, round 1\n"
                         b"capacity: 1376 simultaneous children, round 2\n")
        self.assertIn(b"1 waits, 2756 releases", result.stderr)
        self.assertIn(b"pages 16384/16384 free", result.stderr)

    def test_normal_startup_and_arguments(self):
        for args in [[], ["alpha", "beta"], ["", "two words", "台灣"]]:
            with self.subTest(args=args):
                result = self.run_guest(*args)
                self.assertEqual(result.returncode, 0, result.stderr)
                expected = "hello from 9front arm64\n" + "".join(a + "\n" for a in args)
                self.assertEqual(result.stdout, expected.encode())

    def test_exit_status(self):
        result = self.run_guest("fail")
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertEqual(result.stdout, b"")
        self.assertIn(b'requested failure', result.stderr)

    def test_invalid_writes_return_minus_one_to_guest(self):
        for mode in ["badfd", "badptr"]:
            with self.subTest(mode=mode):
                result = self.run_guest(mode, options=["-S"])
                # The guest itself checks write() == -1 before exits(nil).
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout, b"")
                self.assertIn(b"-> -1", result.stderr)

    def test_unsupported_syscall_is_not_silently_successful(self):
        result = self.run_guest("unsupported")
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn(b"sys: bad sys call", result.stderr)
        self.assertEqual(result.stdout, b"")

    def test_kernel_error_unwind_then_success(self):
        result = self.run_guest("recover")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"hello from 9front arm64\nrecover\n")

    def test_kernel_exit_validation(self):
        result = self.run_guest("badexit")
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertEqual(result.stdout, b"")
        self.assertIn(b"invalid exit string", result.stderr)

    def test_64_bit_offset_and_negative_offset(self):
        result = self.run_guest("offsets")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"hello from 9front arm64\n")

    def test_host_device_error_unwinds_kernel_references(self):
        # A read-only stdout makes the host device write fail after fdtochan.
        with open("/dev/null", "rb") as output:
            result = subprocess.run(
                [str(HERE / "run"), str(HERE / "hello.arm64")],
                stdout=output, stderr=subprocess.PIPE, timeout=12,
            )
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn(b'short write', result.stderr)

    def test_preemption_preserves_independent_memory_and_fp(self):
        result = self.run_guest("isolate", "7", "--next", str(HERE / "hello.arm64"), "isolate", "83")
        self.assertEqual(result.returncode, 0, result.stderr)
        lines = result.stdout.splitlines()
        self.assertCountEqual(lines, [b"job 7 start", b"job 83 start", b"job 7 done", b"job 83 done"])
        self.assertLess(lines.index(b"job 7 start"), lines.index(b"job 7 done"))
        self.assertLess(lines.index(b"job 83 start"), lines.index(b"job 83 done"))
        self.assertRegex(result.stderr, rb"[1-9][0-9]* HVF preemptions")
        self.assertRegex(result.stderr, rb"[1-9][0-9]* guest page faults resolved")
        self.assertRegex(result.stderr, rb"2 waits, \d+ releases, 6 channel closes")
        self.assertIn(b"pages 16384/16384 free", result.stderr)

    def test_recycled_processes_pages_and_error_stacks(self):
        args = ["badfd"]
        for _ in range(47):
            args += ["--next", str(HERE / "hello.arm64"), "badfd"]
        result = self.run_guest(*args)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"")
        pids = re.findall(rb"wait pid=(\d+)", result.stderr)
        self.assertEqual(len(pids), 48)
        self.assertEqual(len(set(pids)), 48)
        self.assertRegex(result.stderr, rb"48 waits, \d+ releases, 144 channel closes")
        self.assertIn(b"pages 16384/16384 free", result.stderr)

    def test_failed_process_does_not_kill_sibling(self):
        for mode, status in [("fail", 1), ("unsupported", 1), ("textwrite", 2),
                             ("badload", 2), ("noexec", 2), ("bridge", 2)]:
            with self.subTest(mode=mode):
                result = self.run_guest(mode, "--next", str(HERE / "hello.arm64"))
                self.assertEqual(result.returncode, status, result.stderr)
                self.assertEqual(result.stdout, b"hello from 9front arm64\n")
                self.assertRegex(result.stderr, rb"2 waits, \d+ releases, 6 channel closes")
                self.assertIn(b"pages 16384/16384 free", result.stderr)
                if mode in ["textwrite", "badload", "noexec", "bridge"]:
                    self.assertIn(b"invalid guest memory access", result.stderr)
                if mode == "noexec":
                    self.assertIn(b"invalid guest execute", result.stderr)
                if mode == "bridge":
                    self.assertIn(b"stage-1 access denied", result.stderr)

    def test_bad_executables_are_rejected(self):
        original = (HERE / "hello.arm64").read_bytes()
        wrong_magic = bytearray(original)
        struct.pack_into(">I", wrong_magic, 0, 0x647)  # Plan 9 386, not ARM64.
        bad_entry = bytearray(original)
        struct.pack_into(">Q", bad_entry, 32, 0x10000)  # Header, not text.
        huge_bss = bytearray(original)
        struct.pack_into(">I", huge_bss, 12, 0xffffffff)
        cases = [
            (original[:12], b"truncated executable header"),
            (wrong_magic, b"not a Plan 9 ARM64 executable"),
            (bad_entry, b"invalid entry"),
            (huge_bss, b"unsupported image size"),
            (original[:41], b"truncated text or data"),
        ]
        scratch = HERE / ".amp" / "in"
        scratch.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=scratch) as directory:
            path = pathlib.Path(directory) / "invalid.arm64"
            for contents, diagnostic in cases:
                with self.subTest(diagnostic=diagnostic):
                    path.write_bytes(contents)
                    result = self.run_guest(program=path)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertIn(diagnostic, result.stderr)
                    self.assertEqual(result.stdout, b"")
                    # Load failures also go through pexit, rather than killing the host.
                    sibling = self.run_guest("--next", str(HERE / "hello.arm64"), program=path)
                    self.assertEqual(sibling.returncode, 2, sibling.stderr)
                    self.assertEqual(sibling.stdout, b"hello from 9front arm64\n")
                    self.assertRegex(sibling.stderr, rb"2 waits, \d+ releases, 6 channel closes")

    def test_guest_rfork_isolation_wait_and_failed_exec(self):
        result = self.run_guest("fork")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"fork isolation and failed exec survived\n")
        self.assertIn(b"pages 16384/16384 free", result.stderr)

    def test_shared_memory_and_full_width_rendezvous(self):
        result = self.run_guest("shared")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"shared memory and 64-bit rendezvous survived\n")
        self.assertIn(b"pages 16384/16384 free", result.stderr)

    def test_alarm_interrupts_sleep_and_note_handler_returns(self):
        result = self.run_guest("alarm")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"two alarms returned through noted\n")
        self.assertIn(b"pages 16384/16384 free", result.stderr)

    def test_libthread_processes_channels_and_contended_qlock(self):
        result = self.run_guest(program=HERE / "threadcheck.arm64")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"libthread: 160 cross-process channel messages, total 800\n")
        self.assertIn(b"pages 16384/16384 free", result.stderr)

    def test_waiting_for_stdin_does_not_block_cpu_job(self):
        with tempfile.TemporaryFile() as diagnostics:
            process = subprocess.Popen(
                [str(HERE / "run"), str(HERE / "hello.arm64"), "stdin",
                 "--next", str(HERE / "hello.arm64"), "isolate", "83"],
                stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=diagnostics, cwd=HERE,
            )
            try:
                output = read_until(process.stdout.fileno(), b"job 83 done\n")
                # No input was supplied until the CPU-bound sibling finished.
                tail, _ = process.communicate(b"terminal-input\n", timeout=5)
                output += tail
                diagnostics.seek(0)
                log = diagnostics.read()
                self.assertEqual(process.returncode, 0, log)
                self.assertEqual(output, b"job 83 start\njob 83 done\nterminal-input\n")
                self.assertIn(b"pages 16384/16384 free", log)
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait()
                process.stdout.close()
                process.stdin.close()


class RcTest(unittest.TestCase):
    def setUp(self):
        scratch = HERE / ".amp" / "in"
        scratch.mkdir(parents=True, exist_ok=True)
        temporary = tempfile.TemporaryDirectory(dir=scratch)
        self.addCleanup(temporary.cleanup)
        self.root = pathlib.Path(temporary.name) / "root"
        shutil.copytree(HERE / "rootfs", self.root)
        shutil.copy2(HERE / "hello.arm64", self.root / "bin/hello")
        shutil.copy2(HERE / "netcheck.arm64", self.root / "bin/netcheck")
        shutil.copy2(HERE / "syscallcheck.arm64", self.root / "bin/syscallcheck")
        shutil.copy2(HERE / "os.arm64", self.root / "bin/os")

    def rc(self, command, options=()):
        result = subprocess.run(
            [str(HERE / "run"), *options, "--root", str(self.root),
             str(self.root / "bin" / "rc"), "-c", command],
            capture_output=True, timeout=12, cwd=HERE,
        )
        self.assertIn(result.returncode, [0, 1], result.stderr)
        self.assertIn(b"pages 16384/16384 free", result.stderr)
        return result

    def test_stock_acid_stops_edits_registers_and_resumes(self):
        result = self.rc(
            "syscallcheck debugtarget & p=$apid; sleep 1; "
            "echo 'stop(pid); print(*R0); *R0=0x7654321; "
            "*PC=debugresume; start(pid);' | acid $p /bin/syscallcheck; wait")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(b"0x0000000000012345", result.stdout)
        self.assertIn(b"debug target resumed: 7654321", result.stdout)

    def test_host_commands_through_devcmd(self):
        host = (self.root / "tmp").resolve()
        result = self.rc(
            "echo 'a b' | os tr a-z A-Z; "
            f"os -n -d {host} sh -c 'pwd; echo to-stderr >&2; exit 4'; echo status $status; "
            f"os -n -d {host} sh -c 'echo $$ >pid; exec sleep 30' & sleep 1; "
            "echo kill >/proc/$apid/note; wait; echo killed")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertRegex(result.stdout, re.escape(f"A B\n{host}\n".encode()) +
                         rb"status os \d+: exit: 4\nkilled\n$")
        self.assertIn(b"to-stderr\n", result.stderr)
        pid = int((host / "pid").read_text())
        with self.assertRaises(ProcessLookupError):
            os.kill(pid, 0)

    def test_original_console_devices_and_safe_controls(self):
        result = self.rc(
            "echo console-marker >/dev/cons; cat /dev/kmesg >/tmp/kmesg; "
            "cat /dev/sysstat >/tmp/sysstat; cat /dev/drivers >/tmp/drivers; "
            "echo changed-name >/dev/sysname; cat /dev/sysname; "
            "echo panic >/dev/reboot; echo start >/dev/swap; "
            "echo new-owner >/dev/hostowner; cat /dev/hostowner; echo survived")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(b"console-marker\n", result.stdout)
        self.assertIn(b"changed-name", result.stdout)
        self.assertIn(b"new-owner", result.stdout)
        self.assertIn(b"survived\n", result.stdout)
        self.assertIn(b"guest panic control disabled", result.stderr)
        self.assertIn(b"swap disabled", result.stderr)
        self.assertIn(b"console-marker\n", (self.root / "tmp/kmesg").read_bytes())
        stats = (self.root / "tmp/sysstat").read_text().splitlines()
        self.assertTrue(stats)
        for line in stats:
            self.assertEqual(len(line.split()), 10)
            list(map(int, line.split()))
        self.assertIn(b"cons", (self.root / "tmp/drivers").read_bytes())

    @contextlib.contextmanager
    def network_guest(self, command):
        with tempfile.TemporaryFile() as diagnostics:
            p = subprocess.Popen(
                [str(HERE / "run"), "--root", str(self.root),
                 str(self.root / "bin/rc"), "-c", command],
                stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                stderr=diagnostics, cwd=HERE)
            try:
                yield p
                p.wait(timeout=5)
                diagnostics.seek(0)
                trace = diagnostics.read()
                self.assertEqual(p.returncode, 0, trace)
                self.assertIn(b"pages 16384/16384 free", trace)
                self.assertNotIn(b"unsupported Plan 9 syscall", trace)
            finally:
                if p.poll() is None:
                    p.kill()
                    p.wait()
                p.stdout.close()

    def test_host_fifo_open_does_not_block_other_guests(self):
        for count in (1, 8):
            with self.subTest(blocked=count):
                fifos = [self.root / f"tmp/blocked-{count}-{i}" for i in range(count)]
                for fifo in fifos:
                    os.mkfifo(fifo)
                command = " ".join(f"echo released-{i} </tmp/{fifo.name} &"
                                   for i, fifo in enumerate(fifos))
                with self.network_guest(command + " sleep 1; echo alive; wait") as p:
                    self.assertEqual(read_until(p.stdout.fileno(), b"alive\n"), b"alive\n")
                    # Every open must already be pending, not serialized behind
                    # one blocked worker. Release in reverse order as a control.
                    for fifo in reversed(fifos):
                        fd = os.open(fifo, os.O_WRONLY | os.O_NONBLOCK)
                        os.close(fd)
                    output, _ = p.communicate(timeout=5)
                    self.assertCountEqual(output.splitlines(),
                                          [f"released-{i}".encode() for i in range(count)])

    def test_storage_ram_and_loop_partitions(self):
        image = self.root / "tmp/a-long-storage-image-name.img"
        image.write_bytes(bytes(1024*1024))
        result = self.rc("syscallcheck storage")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(b"storage: RAM holes", result.stdout)
        expected = bytearray(1024*1024)
        expected[509:1022] = bytes((i*37+19) % 256 for i in range(513))
        expected[1043:1066] = bytes((i*37+19) % 256 for i in range(23))
        self.assertEqual(image.read_bytes(), expected)

    def test_full_boot_init_namespace_profile_and_remount(self):
        # The user defaults to the host login; a missing home is copied from /usr/glenda.
        user = pwd.getpwuid(os.getuid()).pw_name
        if user != "glenda":
            shutil.rmtree(self.root / "usr" / user, ignore_errors=True)
        (self.root / "rc/bin/termrc.local").write_text("echo termrc-ran\n")
        (self.root / "usr/glenda/lib/profile").write_text(
            "echo profile-ran $cputype $objtype $service $user\n"
            "mount -C /srv/boot /mnt/temp\n"
            "cat /mnt/temp/tmp/persistent\n/boot/boot -h\n")
        (self.root / "tmp/persistent").write_text("root-remounted\n")
        result = subprocess.run([str(HERE / "run"), "--root", str(self.root), "--boot"],
                                capture_output=True, timeout=12, cwd=HERE)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, f"termrc-ran\nprofile-ran arm64 arm64 terminal {user}\n"
                         "root-remounted\n".encode())
        self.assertTrue((self.root / "usr" / user / "lib/plumbing").is_file())
        self.assertIn(b"starting /arm64/init", result.stderr)
        self.assertIn(b"pages 16384/16384 free", result.stderr)

    def test_ini_boot_identity_environment_and_override(self):
        (self.root / "usr/alice").mkdir()
        ini = self.root.parent / "plan9.ini"
        ini.write_bytes(("# original ini parsing, including CRLF\r\n"
                         f"localroot={self.root}\r\nmemsize=64\r\nuser=alice\r\n"
                         "sysname=from-file\r\ngreeting=two   words\r\n"
                         "*privateflag=hidden\r\n"
                         "initarg=echo $user $cputype $sysname $greeting; "
                         "cat /dev/user; echo; cat /dev/sysname; echo; "
                         "cat /dev/config >/tmp/config; "
                         "if(test -e '/env/*privateflag') echo leaked; /boot/boot -h\r\n").encode())
        result = subprocess.run([str(HERE / "run"), "-f", str(ini),
                                 "sysname=from-cli", "*memsize=80"],
                                capture_output=True, timeout=12, cwd=HERE)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"alice arm64 from-cli two words\nalice\nfrom-cli\n")
        self.assertIn(b"80 MiB physical, 500 process slots", result.stderr)
        self.assertIn(b"pages 5120/5120 free", result.stderr)
        config = (self.root / "tmp/config").read_text()
        self.assertIn("*privateflag=hidden\n", config)
        self.assertIn("sysname=from-cli\n", config)

    def test_configured_loop_devices_readonly_and_writable(self):
        image = bytes((i*31+7) % 251 for i in range(1024))
        (self.root / "tmp/read only.img").write_bytes(image)
        writable = self.root / "tmp/write.img"
        writable.write_bytes(image)
        result = subprocess.run(
            [str(HERE / "run"), "-r", str(self.root),
             f"sdloop0=ro '#Z{self.root}/tmp/read only.img'",
             f"sdloop1=rw '#Z{self.root}/tmp/write.img'",
             str(self.root / "bin/rc"), "-c",
             "cat /dev/sd00/data; echo ok >/dev/sd10/data; "
             "rc -c 'echo bad >/dev/sd00/data'; echo done"],
            capture_output=True, timeout=12, cwd=HERE)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, image+b"done\n")
        self.assertEqual((self.root / "tmp/read only.img").read_bytes(), image)
        self.assertEqual(writable.read_bytes(), b"ok\n"+image[3:])

    def test_guest_backed_writable_loop_does_not_block_halt(self):
        # The image lives on a guest 9P server, not a host file; halt must still proceed.
        result = self.rc("ramfs -m /mnt/temp; cat /arm64/bin/echo >/mnt/temp/disk.img; "
                         "echo 'loop rw /mnt/temp/disk.img' >/dev/sdctl; "
                         "echo payload >'#S/sd00/data'; sed 1q /mnt/temp/disk.img; "
                         "echo halt >/dev/reboot; echo not-reached")
        self.assertEqual(result.stdout, b"payload\n")
        self.assertNotIn(b"cannot sync", result.stderr)

    def test_invalid_ini_options_fail_before_boot(self):
        for field in ("memsize=31", "memsize=1025", "memsize=64garbage",
                      "cputype=386", "ether0=type=tap", "cpulimit=50"):
            with self.subTest(field=field):
                result = subprocess.run([str(HERE / "run"), field], capture_output=True, timeout=5, cwd=HERE)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertIn(b"9vx configuration:", result.stderr)
                self.assertNotIn(b"booting legacy scheduler", result.stderr)
        ini = self.root.parent / "bad.ini"
        for data in (b"x="+b"a"*3100, b"x=y\n"*101):
            ini.write_bytes(data)
            result = subprocess.run([str(HERE / "run"), "-f", str(ini)],
                                    capture_output=True, timeout=5, cwd=HERE)
            self.assertEqual(result.returncode, 2, result.stderr)

    def test_hjfs_disk_boot_and_persistence_across_restart(self):
        image = self.root / "tmp/boot.img"
        with image.open("wb") as f:
            f.truncate(32*1024*1024)
        directories = ("arm64 arm64/bin rc rc/bin rc/lib lib usr usr/glenda usr/glenda/lib "
                       "tmp mnt mnt/temp adm adm/timezone dev env fd proc srv net root boot").split()
        files = ["arm64/init", "rc/lib/rcmain", "rc/bin/termrc", "lib/namespace",
                 "adm/timezone/local", "usr/glenda/lib/profile"]
        files += ["arm64/bin/" + name for name in ("rc", "echo", "cat", "mount", "test", "sleep")]
        commands = ["hjfs -r -S -m 8 -n bootfs -f /tmp/boot.img",
                    "mount -c /srv/bootfs /mnt/temp"]
        commands += [f"mkdir /mnt/temp/{d}" for d in directories]
        commands += [f"cp /{f} /mnt/temp/{f}" for f in files]
        commands += ["echo halt >>/srv/bootfs.cmd",
                     "while(test -e /srv/bootfs.cmd) sleep 1", "echo image-ready"]
        result = self.rc("; ".join(commands), options=["-u", "glenda"])
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(b"image-ready\n", result.stdout)
        self.assertIn(b"hjfs: ending", result.stderr)
        for attempt, (command, output) in enumerate([
            ("echo image-persisted >/tmp/probe; cat /tmp/probe; /boot/boot -h", b"image-persisted\n"),
            ("cat /tmp/probe; /boot/boot -h", b"image-persisted\n"),
        ]):
            ini = self.root.parent / "disk.ini"
            ini.write_text(f"localroot={self.root}\nuser=glenda\nbootmethod=hjfs\n"
                           f"sdloop0=rw '#Z{image}'\nbootdisk=#S/sd00/data\n"
                           f"initarg={command}\n")
            options = (["-f", str(ini)] if attempt == 0 else
                       ["--root", str(self.root), "-u", "glenda", "--boot", "-m", "hjfs",
                        "-d", f"#Z{image}", "-i", command])
            result = subprocess.run(
                [str(HERE / "run"), *options],
                capture_output=True, timeout=20, cwd=HERE)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout, output)
            self.assertIn(b"boot: hjfs root published", result.stderr)
            self.assertIn(b"hjfs: ending", result.stderr)
            self.assertIn(b"pages 16384/16384 free", result.stderr)
        self.assertFalse((self.root / "tmp/probe").exists(), "write escaped disk root")

    def test_iso_boot_is_read_only(self):
        source = self.root / "tmp/iso-root"
        for directory in ("arm64/bin", "rc/lib", "lib", "tmp", "mnt", "usr/glenda", "adm/timezone"):
            (source / directory).mkdir(parents=True, exist_ok=True)
        for name in ("arm64/init", "arm64/bin/rc", "arm64/bin/echo", "arm64/bin/cat",
                     "rc/lib/rcmain", "lib/namespace", "adm/timezone/local"):
            shutil.copy2(self.root / name, source / name)
        (source / "tmp/probe").write_text("iso-root\n")
        (self.root / "tmp/proto").write_text("+\n")
        result = self.rc("disk/mk9660 -9 -s /tmp/iso-root -p /tmp/proto /tmp/boot.iso")
        self.assertEqual(result.returncode, 0, result.stderr)
        image = self.root / "tmp/boot.iso"
        before = image.read_bytes()
        result = subprocess.run(
            [str(HERE / "run"), "--root", str(self.root),
             f"nobootprompt=iso!#Z{image}", "--boot", "-i",
             "cat /tmp/probe; rc -c 'echo forbidden >/tmp/probe'; cat /tmp/probe; /boot/boot -h"],
            capture_output=True, timeout=20, cwd=HERE)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"iso-root\niso-root\n")
        self.assertIn(b"boot: iso root published", result.stderr)
        self.assertIn(b"pages 16384/16384 free", result.stderr)
        self.assertEqual(image.read_bytes(), before)

    def test_host_socket_read_and_write_do_not_block_other_guests(self):
        payload = bytes((i*37+19) % 256 for i in range(2*1024*1024))
        (self.root / "tmp/payload").write_bytes(payload)
        # Use a short socket path: Darwin sockaddr_un allows only 104 bytes.
        with tempfile.TemporaryDirectory(prefix="9vx-", dir="/tmp") as directory:
            path = str(pathlib.Path(directory) / "sock")
            (self.root / "tmp/socket").symlink_to(path)
            with socket.socket(socket.AF_UNIX) as server:
                server.bind(path)
                server.listen()
                server.settimeout(5)
                for sending in (False, True):
                    with self.subTest(sending=sending):
                        command = ("cat /tmp/payload >/tmp/socket" if sending else
                                   "cat /tmp/socket >/tmp/received")
                        with self.network_guest(command + " & sleep 1; echo alive; wait") as p:
                            with server.accept()[0] as connection:
                                connection.settimeout(5)
                                self.assertEqual(read_until(p.stdout.fileno(), b"alive\n"), b"alive\n")
                                if sending:
                                    data = bytearray()
                                    while chunk := connection.recv(65536):
                                        data.extend(chunk)
                                    self.assertEqual(data, payload)
                                else:
                                    connection.sendall(payload)
                                    connection.shutdown(socket.SHUT_WR)
                        if not sending:
                            self.assertEqual((self.root / "tmp/received").read_bytes(), payload)

        # Do not drain stdout until an independent guest has written a file.
        # This also catches a synchronous console write blocking the owner.
        progress = self.root / "tmp/progress"
        with self.network_guest("cat /tmp/payload & sleep 1; echo alive >/tmp/progress; wait") as p:
            deadline = time.monotonic() + 5
            while not progress.exists() or progress.read_bytes() != b"alive\n":
                self.assertLess(time.monotonic(), deadline, "stdout blocked the scheduler")
                time.sleep(0.01)
            output, _ = p.communicate(timeout=5)
            self.assertEqual(output, payload)

    def test_host_io_waits_are_note_interruptible(self):
        os.mkfifo(self.root / "tmp/blocked")
        result = self.rc("syscallcheck hostio open /tmp/blocked")
        self.assertEqual(result.returncode, 0, result.stderr)
        expected = b"hostio: three interrupted calls, process recovered\n"
        self.assertEqual(result.stdout, expected)
        with tempfile.TemporaryDirectory(prefix="9vx-", dir="/tmp") as directory:
            path = str(pathlib.Path(directory) / "sock")
            (self.root / "tmp/socket").symlink_to(path)
            with socket.socket(socket.AF_UNIX) as server:
                server.bind(path)
                server.listen()
                server.settimeout(5)
                with self.network_guest("syscallcheck hostio read /tmp/socket") as p:
                    with server.accept()[0]:
                        self.assertEqual(read_until(p.stdout.fileno(), expected), expected)

    def test_segment_semaphore_and_legacy_syscalls(self):
        expected = {
            "segments": b"segments: zero fill, free, grow, shrink, fork, detach\n",
            "semaphores": b"semaphores: width, blocking, timeout, notes, cross-process wakeup\n",
            "flush": b"segflush: generated and modified ARM64 instructions executed\n",
            "compat": b"compat: legacy IO/stat/wait, nsec, deprecated calls, bad-syscall notes\n",
            "exec": b"exec: attached segment retained, CEXEC segment removed\n",
            "reload": b"exec: initialized data reloaded from Image after segfree\n",
            "debug": b"debug: stop, ARM64 regs, SIMD, guarded writes, PC redirect, resume\n",
            "random": b"random: full reads up to 1 MiB, during notes and from 8 processes\n",
        }
        for mode, output in expected.items():
            with self.subTest(mode=mode):
                result = self.rc(f"syscallcheck {mode}")
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout, output)

    def test_network_name_service_and_rejected_queries(self):
        result = self.rc("ndb/csquery /net/cs tcp!localhost!http udp!127.0.0.1!domain; "
                         "echo localhost ip | ndb/dnsquery; "
                         "if(ndb/csquery /net/cs bogus!localhost!80) echo wrong; "
                         "if not echo rejected")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"/net/tcp/clone 127.0.0.1!80\n\n"
                         b"/net/udp/clone 127.0.0.1!53\n\nlocalhost ip\t127.0.0.1\nrejected\n")

    def test_network_tcp_receive_does_not_block_other_guests(self):
        payload = bytes((i*37+19) % 256 for i in range(65537))
        for family, host in ((socket.AF_INET, "localhost"), (socket.AF_INET6, "::1")):
            with self.subTest(host=host), socket.socket(family) as server:
                server.bind(("127.0.0.1" if family == socket.AF_INET else host, 0))
                server.listen()
                server.settimeout(5)
                address = f"tcp!{host}!{server.getsockname()[1]}"
                with self.network_guest(f"netcheck client {address} & hello isolate 83; wait") as p:
                    conn, _ = server.accept()
                    with conn:
                        conn.settimeout(5)
                        request = b""
                        while len(request) < 16:
                            request += conn.recv(16-len(request))
                        self.assertEqual(request, b"network request\n")
                        # Peer sends nothing until the competing CPU job ends.
                        self.assertEqual(read_until(p.stdout.fileno(), b"job 83 done\n"),
                                         b"job 83 start\njob 83 done\n")
                        conn.sendall(payload)
                    self.assertEqual(p.communicate(timeout=5)[0], payload)

    def test_network_udp_preserves_empty_datagrams(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server:
            server.bind(("127.0.0.1", 0))
            server.settimeout(5)
            with self.network_guest(f"netcheck udp udp!127.0.0.1!{server.getsockname()[1]}") as p:
                request, peer = server.recvfrom(8192)
                self.assertEqual(request, b"network request\n")
                for _ in range(4):
                    server.sendto(b"", peer)
                payload = b"UDP\x00\xff asymmetric reply"
                server.sendto(payload, peer)
                self.assertEqual(p.communicate(timeout=5)[0], payload)

    def test_network_send_backpressure_does_not_block_other_guests(self):
        payload = bytes((i*29+7) % 256 for i in range(4096)) * 4096
        (self.root / "tmp/payload").write_bytes(payload)
        with socket.socket() as server:
            server.bind(("127.0.0.1", 0))
            server.listen()
            server.settimeout(5)
            address = f"tcp!127.0.0.1!{server.getsockname()[1]}"
            with self.network_guest(f"netcheck send {address} </tmp/payload & hello isolate 83; wait") as p:
                conn, _ = server.accept()
                with conn:
                    conn.settimeout(5)
                    self.assertEqual(read_until(p.stdout.fileno(), b"job 83 done\n"),
                                     b"job 83 start\njob 83 done\n")
                    received = bytearray()
                    while chunk := conn.recv(65536):
                        received.extend(chunk)
                    self.assertEqual(received, payload)
                self.assertEqual(p.communicate(timeout=5)[0], b"")

    def test_network_announce_binds_requested_address_and_accepts(self):
        for family, host in ((socket.AF_INET, "127.0.0.1"), (socket.AF_INET6, "::1")):
            with self.subTest(host=host), self.network_guest(f"netcheck listen tcp!{host}!*") as p:
                local = read_until(p.stdout.fileno(), b"\n").decode().strip()
                addr, port = local.rsplit("!", 1)
                self.assertEqual(addr, host)  # Old code silently bound wildcard.
                self.assertGreater(int(port), 0)
                with socket.socket(family) as client:
                    client.settimeout(5)
                    client.connect((host, int(port)))
                    payload = b"accepted\x00\xff connection\n"
                    client.sendall(payload)
                    client.shutdown(socket.SHUT_WR)
                    result = b""
                    while chunk := client.recv(8192):
                        result += chunk
                    self.assertEqual(result, payload)
                self.assertEqual(p.communicate(timeout=5)[0], b"")

    def test_network_wait_is_note_interruptible(self):
        for listening in (False, True):
            with self.subTest(wait="receive" if listening else "connect"), socket.socket() as server:
                server.bind(("127.0.0.1", 0))
                if listening:
                    server.listen()
                server.settimeout(5)
                command = (f"netcheck client tcp!127.0.0.1!{server.getsockname()[1]} & "
                           "reader=$apid; sleep 1; echo kill >/proc/$reader/note; wait; echo survived")
                with self.network_guest(command) as p:
                    if listening:
                        conn, _ = server.accept()
                        with conn:
                            self.assertEqual(p.communicate(timeout=5)[0], b"survived\n")
                    else:
                        self.assertEqual(p.communicate(timeout=5)[0], b"survived\n")

    def test_network_connection_refusal_recycles_conversations(self):
        with socket.socket() as closed:
            closed.bind(("127.0.0.1", 0))
            address = f"tcp!127.0.0.1!{closed.getsockname()[1]}"
        # macOS may queue connects to a bound-but-not-listening socket.
        result = self.rc("for(i in (" + " ".join(map(str, range(40))) + ")) { "
                         f"if(netcheck client {address}) echo wrong; if not echo refused "
                         "}; echo alive", options=["-S"])
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"refused\n"*40 + b"alive\n")
        self.assertNotIn(b"no free devices", result.stderr)

    def test_external_commands_environment_and_process_recycling(self):
        # Repeated forks, each execs an unchanged stock binary.
        values = [f"child-{i}" for i in range(48)]
        result = self.rc("x=parent; for(i in (" + " ".join(values) + ")) echo $i; echo $x")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, ("\n".join(values) + "\nparent\n").encode())

    def test_files_redirection_seek_chdir_and_environment_inheritance(self):
        result = self.rc("echo first > /tmp/data; echo second >> /tmp/data; "
                         "cd /tmp; cat data; x=inherited; rc -c 'echo $x'; echo parent")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"first\nsecond\ninherited\nparent\n")
        self.assertEqual((self.root / "tmp" / "data").read_bytes(), b"first\nsecond\n")

    def test_large_executable_load_and_exec(self):
        original = (HERE / "hello.arm64").read_bytes()
        text, data = struct.unpack_from(">II", original, 4)
        image = bytearray(original[:40+text+data])
        padding = 40*1024*1024
        image.extend(b"\0"*padding)
        struct.pack_into(">I", image, 8, data+padding)
        path = self.root / "bin/large"
        path.write_bytes(image)
        path.chmod(0o755)
        direct = subprocess.run([str(HERE / "run"), "--root", str(self.root), str(path)],
                                capture_output=True, timeout=30, cwd=HERE)
        self.assertEqual(direct.returncode, 0, direct.stderr)
        self.assertEqual(direct.stdout, b"hello from 9front arm64\n")
        self.assertIn(b"pages 16384/16384 free", direct.stderr)
        result = self.rc("exec /bin/large")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"hello from 9front arm64\n")

    def test_failed_exec_does_not_destroy_shell(self):
        malformed = self.root / "bin" / "bad"
        malformed.write_bytes(b"\x00" * 40)
        malformed.chmod(0o755)
        for command in ["/bin/missing", "/bin/bad"]:
            with self.subTest(command=command):
                result = self.rc(f"if({command}) echo wrong; if not echo recovered; echo alive")
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout, b"recovered\nalive\n")

    def test_script_exec_preserves_arguments_and_file_metadata(self):
        script = self.root / "bin" / "script"
        script.write_text("#!/bin/rc\necho $0 $*\n")
        script.chmod(0o755)
        result = self.rc("script alpha 'two words'; echo data >/tmp/a; "
                         "mv /tmp/a /tmp/b; chmod 600 /tmp/b; cat /tmp/b")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"/bin/script alpha two words\ndata\n")
        self.assertFalse((self.root / "tmp/a").exists())
        self.assertEqual((self.root / "tmp/b").stat().st_mode & 0o777, 0o600)

    def test_real_9p_server_mount_and_service_publication(self):
        result = self.rc("ramfs -S check; mount -c /srv/check /mnt; "
                         "hello burst >/mnt/data; cat /mnt/data; unmount /mnt; rm /srv/check")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, bytes((i * 17 + 3) % 251 for i in range(65537)))
        self.assertNotIn(b"unsupported Plan 9 syscall", result.stderr)
        # This must be server data, not a successful fallback to the host root.
        self.assertFalse((self.root / "mnt/data").exists())

    def test_failed_create_on_noncreatable_mount_unwinds(self):
        result = self.rc("bind '#e' /tmp; echo denied >/tmp/new")
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn(b"mounted directory forbids creation", result.stderr)
        self.assertFalse((self.root / "tmp" / "new").exists())

    def test_plumber_routes_file_addresses_and_rejects_unmatched_messages(self):
        (self.root / "tmp/target").write_text("first\nsecond\n")
        result = self.rc(
            "plumber; cat /mnt/plumb/edit >/tmp/messages & reader=$apid; "
            "sleep 1; plumb -s check -w /tmp target:2; "
            "if(plumb /tmp/missing-file) echo wrong; if not echo rejected; "
            "sleep 1; echo kill >/proc/$reader/note; wait; cat /tmp/messages")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout,
                         b"rejected\ncheck\nedit\n/tmp\ntext\naddr=2\n11\n/tmp/target")
        self.assertNotIn(b"unsupported Plan 9 syscall", result.stderr)
        self.assertFalse((self.root / "mnt/plumb/edit").exists())

    def test_parent_traversal_stays_at_guest_root(self):
        result = self.rc("cd /../../..; cat /../../../rc/lib/rcmain")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, (self.root / "rc" / "lib" / "rcmain").read_bytes())

    def test_pipeline_backpressure_binary_data_and_eof(self):
        # One write exceeds the 32 KiB queue limit: the writer must sleep and resume.
        result = self.rc("hello burst | cat | cat >/tmp/stream; cat /tmp/stream")
        self.assertEqual(result.returncode, 0, result.stderr)
        expected = bytes((i * 17 + 3) % 251 for i in range(65537))
        self.assertEqual(result.stdout, expected)
        self.assertEqual((self.root / "tmp" / "stream").read_bytes(), expected)

    def test_command_substitution_reads_all_output(self):
        result = self.rc("x=`{echo one; echo two}; echo $x; echo after", options=["-S"])
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"one two\nafter\n")
        self.assertNotIn(b"bad arg in system call", result.stderr)

    def test_early_pipe_reader_exit_does_not_hang_writer(self):
        result = self.rc("hello burst | echo stopped; echo alive", options=["-S"])
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"stopped\nalive\n")
        self.assertIn(b"i/o on hungup channel", result.stderr)

    def test_interactive_pty_idle_commands_and_ctrl_d(self):
        master, slave = pty.openpty()
        original = termios.tcgetattr(slave)
        process = subprocess.Popen(
            [str(HERE / "run"), "--root", str(self.root), str(self.root / "bin/rc"), "-i"],
            stdin=slave, stdout=slave, stderr=slave, start_new_session=True, cwd=HERE,
        )
        try:
            read_until(master, b"% ")
            # Regression for the former unconditional ten-second alarm.
            with self.assertRaises(subprocess.TimeoutExpired):
                process.wait(timeout=11)
            for i in range(40):
                os.write(master, f"echo terminal-{i} | cat\n".encode())
                output = read_until(master, b"% ")
                self.assertIn(f"\r\nterminal-{i}\r\n".encode(), output)
            # Host canonical line editing: erase the X before sending the line.
            erase = original[6][termios.VERASE]
            os.write(master, b"echo editX" + erase + b"ed\n")
            self.assertIn(b"\r\nedited\r\n", read_until(master, b"% "))
            # EOF ends a foreground pipeline without permanently closing the TTY.
            os.write(master, b"cat | cat\nforeground-input\n")
            output = read_until(master, b"foreground-input\r\n")
            os.write(master, original[6][termios.VEOF])
            output += read_until(master, b"% ")
            self.assertEqual(output.count(b"foreground-input\r\n"), 2)  # echo + cat
            os.write(master, b"echo resumed\n")
            self.assertIn(b"\r\nresumed\r\n", read_until(master, b"% "))
            os.write(master, original[6][termios.VEOF])
            output = read_until(master, b"pages 16384/16384 free")
            self.assertEqual(process.wait(timeout=5), 0, output)
            self.assertEqual(termios.tcgetattr(slave), original)
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
            os.close(master)
            os.close(slave)


if __name__ == "__main__":
    unittest.main(verbosity=2)
