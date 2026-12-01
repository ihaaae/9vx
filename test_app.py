"""Bundled launch, persistent root, native exit and HJFS shutdown contracts."""
import json
import os
import pathlib
import shutil
import subprocess
import tempfile
import time
import unittest

from test_run import HERE

ART = HERE / ".amp/in/artifacts"


def wait_for(check, timeout=15):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if check():
            return
        time.sleep(.05)
    raise AssertionError("desktop operation timed out")


class DesktopCase(unittest.TestCase):
    bundle = "dist/9vx.app"
    host = "run-ui-test"
    data_name = "9vx ARM64"

    def setUp(self):
        temp = tempfile.TemporaryDirectory(dir=HERE / ".amp/in")
        self.addCleanup(temp.cleanup)
        self.temp = pathlib.Path(temp.name)
        self.app = self.temp / "Moved App.app"
        shutil.copytree(HERE / self.bundle, self.app)
        self.exe = self.app / "Contents/MacOS/9vx"
        shutil.copy2(HERE / self.host, self.exe)
        subprocess.run(["codesign", "--force", "--sign", "-", "--entitlements",
                        str(HERE / "entitlements.plist"), str(self.app)], check=True,
                       capture_output=True)
        self.control = self.temp / "command"
        self.data = self.temp / "data" / self.data_name
        self.root = self.data / "root"
        self.log = self.data / "session.log"
        self.env = dict(os.environ, NINEVX_UI_TEST=str(self.control),
                        NINEVX_APP_DATA=str(self.temp / "data"), NINEVX_UI_SCALE="1")
        self.process = None
        self.addCleanup(self.cleanup_process)

    def cleanup_process(self):
        if self.process and self.process.poll() is None:
            self.process.kill()
            self.process.wait()
        if self.log.exists():
            shutil.copy2(self.log, ART / (self._testMethodName + ".log"))

    def launch(self, finder=False):
        self.control.unlink(missing_ok=True)
        if finder:
            # LaunchServices, the same launch mechanism Finder uses, no shell.
            args = ["open", "-n", "-W", "-g", "--env", "NINEVX_UI_TEST="+str(self.control),
                    "--env", "NINEVX_APP_DATA="+str(self.temp / "data"),
                    "--env", "NINEVX_UI_SCALE=1", str(self.app)]
        else:
            args = [str(self.exe)]
        self.process = subprocess.Popen(args, cwd="/", env=self.env,
                                        stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                        stderr=subprocess.DEVNULL)
        wait_for(lambda: self.root.exists())
        wait_for(lambda: self.command(state=True)["width"] > 0)

    def command(self, **value):
        done = self.control.with_suffix(".done")
        done.unlink(missing_ok=True)
        pending = self.control.with_suffix(".pending")
        pending.write_text(json.dumps(value))
        pending.rename(self.control)
        wait_for(done.exists)
        return json.loads(done.read_text())

    def finish(self, quit=False):
        self.command(**({"quit": True} if quit else {"close": True}))
        self.assertEqual(self.process.wait(timeout=20), 0)
        trace = self.log.read_text()
        self.assertIn("guest shutdown acknowledged; writable images synced", trace)
        self.assertIn("pages 16384/16384 free", trace)
        self.assertNotIn("9vx panic", trace)

    def check_bundled_fonts(self):
        seed = self.app / "Contents/Resources/root"
        self.assertFalse((seed / "lib/font/bit/plan9port").exists())
        fonts = seed / "lib/font/bit/microhei"
        for name in ("wqy-microhei.ttc", "LICENSE_Apache2.txt", "AUTHORS.txt"):
            self.assertEqual((fonts / name).read_bytes(), (HERE / "fonts/microhei" / name).read_bytes())
        for family in ("regular", "mono"):
            small = (fonts / family / "16a/font").read_text().splitlines()[0]
            large = (fonts / family / "32a/font").read_text().splitlines()[0]
            self.assertEqual(tuple(map(int, large.split())), tuple(2*int(v) for v in small.split()))
        inline = self.host == "run-ime-test"
        launcher = "acme-ime-start" if inline else "acme-start"
        profile = seed / "usr/glenda/lib/profile"
        profile.write_text(profile.read_text().replace(
            launcher, launcher+" -c 1 /tmp/default-fonts.txt"))
        (seed / "tmp/default-fonts.txt").write_text(
            "Fresh installation: HiDPI defaults\n"
            "繁體中文：你好，台灣。简体中文：你好，世界。\n"
            "Proportional: Wi iii WWW / accents: café\n")
        subprocess.run(["codesign", "--force", "--sign", "-", "--entitlements",
                        str(HERE / "entitlements.plist"), str(self.app)], check=True,
                       capture_output=True)
        self.data.mkdir(parents=True)
        (self.data / "plan9.ini").write_text("user=glenda\n")
        for scale in (1, 2):
            with self.subTest(scale=scale):
                previous = len(self.log.read_text()) if self.log.exists() else 0
                self.env["NINEVX_UI_SCALE"] = str(scale)
                self.launch()
                wait_for(lambda: f"/microhei/regular/{16*scale}a/005900.bit" in self.log.read_text()[previous:])
                self.assertEqual(self.command(state=True), {"width": 1024*scale, "height": 768*scale})
                time.sleep(.5)
                label = "inline-" if inline else ""
                self.command(capture=str(ART / f"bundled-{label}app-{scale}x.png"))
                self.finish()

class DesktopTest(DesktopCase):
    def test_bundled_fonts_at_both_densities(self):
        self.check_bundled_fonts()

    def test_bundle_finder_launch_cancel_quit_and_persistent_root(self):
        self.data.mkdir(parents=True)
        (self.data / "plan9.ini").write_text("user=glenda\n")
        self.launch(finder=True)
        wait_for(lambda: "/lib/font/bit/microhei/regular/16a/font" in self.log.read_text())
        fontdir = self.root / "lib/font/bit/wqy14-vga"
        for name in ("source.pcf", "install.py", "COPYING", "COPYING.FDL", "UPSTREAM-README", "README.md"):
            self.assertEqual((fontdir / name).read_bytes(), (HERE / "fonts/wqy14" / name).read_bytes())
        time.sleep(1)
        self.command(capture=str(ART / "app-desktop.png"))
        second = subprocess.run([str(self.exe)], cwd="/", env=self.env,
                                capture_output=True, timeout=5)
        self.assertEqual(second.returncode, 1)
        self.assertIn(b"Another 9vx session", second.stderr)
        self.command(prompt=True)
        wait_for(lambda: self.command(lifecycle=True)["confirming"])
        self.assertEqual(self.command(lifecycle=True)["buttons"], ["Cancel", "Shut Down"])
        self.command(answer=1000)  # Native Cancel result.
        wait_for(lambda: not self.command(lifecycle=True)["confirming"])
        self.assertFalse(self.command(lifecycle=True)["closing"])
        marker = self.root / "usr/glenda/keep.txt"
        marker.write_text("persistent personal data\n")
        self.finish(quit=True)
        # Replacing/reopening an app must not reset a user's font preference.
        profile = self.root / "usr/glenda/lib/profile"
        previous_profile = profile.read_text()
        local_profile = self.root / "usr/glenda/lib/profile.local"
        font_preference = "font=/lib/font/bit/vga/unicode.font\nfixed=$font\n"
        local_profile.write_text(font_preference)
        previous_log = len(self.log.read_text())
        self.launch()
        wait_for(lambda: "/lib/font/bit/vga/" in self.log.read_text()[previous_log:])
        self.assertNotIn("/lib/font/bit/microhei/", self.log.read_text()[previous_log:])
        self.assertEqual(marker.read_text(), "persistent personal data\n")
        self.assertEqual(profile.read_text(), previous_profile)
        self.assertEqual(local_profile.read_text(), font_preference)
        self.command(prompt=True)
        self.command(answer=1001)  # Native Shut Down button, not a forced exit.
        self.assertEqual(self.process.wait(timeout=20), 0)
        self.assertEqual(self.log.read_text().count("guest shutdown acknowledged"), 2)

    def test_shutdown_failure_keeps_session_alive(self):
        self.data.mkdir(parents=True)
        # Remove just the published control endpoint, not the underlying root.
        (self.data / "plan9.ini").write_text(
            "initarg=rm /srv/power; echo ready >/tmp/ready; sleep 1000\n")
        self.launch()
        wait_for(lambda: (self.root / "tmp/ready").exists())
        self.command(close=True)
        wait_for(lambda: "shutdown failed" in self.command(lifecycle=True)["title"])
        self.assertIsNone(self.process.poll())
        self.assertNotIn("guest shutdown acknowledged", self.log.read_text())
        # The negative case deliberately has no functioning shutdown endpoint.

    def test_hjfs_window_close_flushes_and_reopens_saved_data(self):
        self.data.mkdir(parents=True)
        shutil.copytree(self.app / "Contents/Resources/root", self.root)
        image = self.root / "tmp/boot.img"
        with image.open("wb") as f:
            f.truncate(32*1024*1024)
        directories = ("arm64 arm64/bin rc rc/bin rc/lib lib usr usr/glenda usr/glenda/lib "
                       "tmp mnt mnt/temp adm adm/timezone dev env fd proc srv net root boot").split()
        files = ["arm64/init", "rc/lib/rcmain", "rc/bin/termrc", "lib/namespace",
                 "adm/timezone/local", "usr/glenda/lib/profile"]
        files += ["arm64/bin/"+s for s in ("rc", "echo", "cat", "mount", "test", "sleep")]
        commands = ["hjfs -r -S -m 8 -n bootfs -f /tmp/boot.img",
                    "mount -c /srv/bootfs /mnt/temp"]
        commands += [f"mkdir /mnt/temp/{d}" for d in directories]
        commands += [f"cp /{f} /mnt/temp/{f}" for f in files]
        commands += ["echo halt >>/srv/bootfs.cmd", "while(test -e /srv/bootfs.cmd) sleep 1",
                     "echo image-ready"]
        result = subprocess.run([str(HERE / "run"), "-u", "glenda", "--root", str(self.root),
                                 str(self.root / "bin/rc"), "-c", "; ".join(commands)],
                                capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr)
        ini = self.data / "plan9.ini"
        ini.write_text(f"user=glenda\nbootmethod=hjfs\nbootdisk=#Z{image}\n"
                       "initarg=echo last-write-7381 >/tmp/persist; "
                       f"echo ready >'#Z{self.root}/tmp/ready'; sleep 1000\n")
        self.launch()
        wait_for(lambda: (self.root / "tmp/ready").exists())
        self.finish()
        trace = self.log.read_text()
        self.assertLess(trace.index("hjfs: ending"), trace.index("guest shutdown acknowledged"))
        ini.write_text(f"user=glenda\nbootmethod=hjfs\nbootdisk=#Z{image}\n"
                       f"initarg=cat /tmp/persist >'#Z{self.root}/tmp/readback'; sleep 1000\n")
        self.launch()
        wait_for(lambda: (self.root / "tmp/readback").exists() and
                 (self.root / "tmp/readback").read_text() == "last-write-7381\n")
        self.assertEqual((self.root / "tmp/readback").read_text(), "last-write-7381\n")
        self.assertFalse((self.root / "tmp/persist").exists())
        self.finish(quit=True)


class InlineDesktopTest(DesktopCase):
    bundle = "dist/inline/9vx.app"
    host = "run-ime-test"
    data_name = "9vx ARM64 Inline IME"

    def test_bundled_fonts_at_both_densities(self):
        self.check_bundled_fonts()

    def test_inline_bundle_launch_commit_restart_and_cleanup(self):
        seed = self.app / "Contents/Resources/root"
        profile = seed / "usr/glenda/lib/profile"
        self.assertIn("acme-ime-start", profile.read_text())
        # Keep the packaged launcher, fonts and bridge setup. Only provide an
        # editable fixture rather than Acme's initial directory window.
        profile.write_text(profile.read_text().replace(
            "acme-ime-start", "acme-ime-start -c 1 /tmp/inline.txt"))
        (seed / "tmp/inline.txt").write_text("baseline\n")
        subprocess.run(["codesign", "--force", "--sign", "-", "--entitlements",
                        str(HERE / "entitlements.plist"), str(self.app)], check=True,
                       capture_output=True)
        self.data.mkdir(parents=True)
        (self.data / "plan9.ini").write_text("user=glenda\n")
        bridge = self.root / "tmp/acme-ime"
        saved = self.root / "tmp/inline.txt"
        expected = "baseline\n"

        def command(**value):
            state = self.command(**value)
            time.sleep(.2)
            return state

        def click(x, y, middle=False):
            for event in (1, 2):
                command(mouse=event, x=x, y=y, modifiers=(1 << 19) if middle else 0)

        for attempt in range(2):
            if attempt:
                bridge.mkdir()
                (bridge / "request").write_text("stale request\n")
                (bridge / "focus").write_text("stale focus\n")
            self.launch(finder=True)
            wait_for(lambda: "/tmp/acme-ime/request" in self.log.read_text())
            time.sleep(1)
            self.assertEqual((bridge / "request").read_bytes(), b"")
            self.assertEqual(bridge.stat().st_mode & 0o777, 0o700)
            self.assertEqual((bridge / "request").stat().st_mode & 0o777, 0o600)
            self.assertEqual(saved.read_text(), expected)
            click(60, 200)  # Below both lines: append at EOF after each restart.
            state = command(marked="nihao", selection=[0, 5], ime=True)
            self.assertTrue(state["inline"], state)
            self.assertEqual(saved.read_text(), expected)
            command(capture=str(ART / "inline-app-preedit.png"))
            # A rejected second launch must not clear the live bridge.
            requests = (bridge / "request").read_bytes()
            second = subprocess.run([str(self.exe)], cwd="/", env=self.env,
                                    capture_output=True, timeout=5)
            self.assertEqual(second.returncode, 1)
            self.assertIn(b"Another 9vx session", second.stderr)
            self.assertEqual((bridge / "request").read_bytes(), requests)
            command(commit="你好")
            expected += "你好"
            click(155, 31, middle=True)  # Putall.
            wait_for(lambda: saved.read_text() == expected)
            command(capture=str(ART / "inline-app-committed.png"))
            self.finish()
            self.assertFalse(bridge.exists())


if __name__ == "__main__":
    unittest.main(verbosity=2)
