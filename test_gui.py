"""Real rio/Acme integration, using AppKit events in a test-only executable.

No OS-wide input injection or screen-recording permission is needed. The
normal run executable does not include this control channel.
"""
import json
import os
import pathlib
import shutil
import subprocess
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent
ART = HERE / ".amp/in/artifacts"
TEXT = "baseline\nhello from Acme on ARM64\nsecond line: 37 + 5\n"


def wait_for(condition, timeout=10):
    end = time.monotonic() + timeout
    while not condition():
        if time.monotonic() > end:
            raise AssertionError("GUI condition timed out")
        time.sleep(0.05)


def main():
    ART.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=HERE / ".amp/in") as temp:
        temp = pathlib.Path(temp)
        root = temp / "root"
        shutil.copytree(HERE / "rootfs", root)
        saved = root / "tmp/9vx-acme-check.txt"
        saved.write_text("baseline\n")
        output = root / "tmp/command-result"
        output.unlink(missing_ok=True)
        (root / "tmp/plumb-target").write_text("plumber opened this file\nselected line two\n")
        check = root / "arm64/bin/checkplumb"
        check.write_text("#!/bin/rc\nplumb /tmp/plumb-target:2\nsleep 1\n"
                         "cat /mnt/acme/index >/tmp/plumb-index\n"
                         "echo persisted-command >/tmp/command-result\n")
        check.chmod(0o755)
        (root / "usr/glenda/lib/profile").write_text(
            "plumber; exec rio -i 'window -r 20 20 990 730 acme -c 1 /tmp/9vx-acme-check.txt'\n")
        control = temp / "command.json"
        done = temp / "command.json.done"
        env = dict(os.environ, NINEVX_UI_TEST=str(control))
        with (ART / "gui-test.log").open("wb") as log:
            p = subprocess.Popen(
                [str(HERE / "run-ui-test"), "--gui", "-S", "-u", "glenda", "--root", str(root),
                 "--boot"],
                cwd=HERE, env=env, stdout=log, stderr=log,
            )

            def cmd(**data):
                assert p.poll() is None, "GUI exited unexpectedly"
                done.unlink(missing_ok=True)
                pending = control.with_suffix(".pending")
                pending.write_text(json.dumps(data))
                pending.rename(control)
                wait_for(done.exists)
                time.sleep(0.15)
                return json.loads(done.read_text())

            def click(x, y, middle=False):
                for event in (1, 2):
                    cmd(mouse=event, x=x, y=y, modifiers=(1 << 19) if middle else 0)

            def execute(start, end, y=67):
                for event, x in ((1, start), (6, end), (2, end)):
                    cmd(mouse=event, x=x, y=y, modifiers=1 << 19)

            try:
                wait_for(lambda: b"/lib/font/bit/vga/" in (ART / "gui-test.log").read_bytes())
                time.sleep(1)
                cmd(capture=str(ART / "acme-ready.png"))
                click(60, 100)
                cmd(text=TEXT[len("baseline\n"):])
                time.sleep(0.5)
                click(363, 67, middle=True)  # Put in this file's tag.
                wait_for(lambda: saved.read_text() == TEXT)
                cmd(capture=str(ART / "acme-saved.png"))

                # Execute through Acme's selection gesture, not a host shell.
                command = "echo acme-command-ok"
                click(900, 67)
                cmd(text=" " + command)
                execute(416, 416 + len(command)*8)
                time.sleep(0.5)
                cmd(capture=str(ART / "acme-command-result.png"))

                # Execute again after idling, rather than only checking that
                # the host process remains alive.
                time.sleep(15)
                # The command-output window changes the layout; the file tag
                # remains at y=67. Append a second command and check its output
                # independently on disk, including the guest namespace path.
                command2 = "checkplumb"
                click(970, 67)
                cmd(text=" " + command2)
                start = 416 + (len(command)+1)*8
                execute(start, start + len(command2)*8)
                wait_for(lambda: output.exists() and output.read_text() == "persisted-command\n")
                assert "/tmp/plumb-target" in (root / "tmp/plumb-index").read_text()

                assert p.poll() is None
                cmd(capture=str(ART / "acme-session.png"))
                for w, h in ((800, 600), (1200, 800), (1024, 768)) * 4:
                    cmd(resize=[w, h])
                    wait_for(lambda: cmd(state=True) == {"width": w, "height": h})
                    time.sleep(1)
                    cmd(capture=str(ART / f"acme-resize-{w}x{h}.png"))
                # Mouse/keyboard coordinates and draw clients must still work
                # after repeated screen replacement, not just render a frame.
                click(25, 63)  # Expand the original file's collapsed body.
                click(60, 85)
                cmd(text="\x01after resize\n")
                click(155, 31, middle=True)  # Putall in the global tag.
                wait_for(lambda: saved.read_text() == "after resize\n" + TEXT)
                cmd(capture=str(ART / "acme-resize-edited.png"))
                cmd(close=True)
                p.wait(timeout=10)
            except Exception:
                if p.poll() is None:
                    cmd(capture=str(ART / "acme-failure.png"))
                raise
            finally:
                if p.poll() is None:
                    p.kill()
                    p.wait()
        trace = (ART / "gui-test.log").read_text()
        assert "pages 16384/16384 free" in trace, trace
        assert "unsupported Plan 9 syscall" not in trace, trace
        assert "invalid guest" not in trace and "9vx panic" not in trace, trace
        assert saved.read_text() == "after resize\n" + TEXT
        print("PASS rio/Acme: typing, Put, commands, plumber file routing, resize, idle, close, all guest pages reclaimed")


if __name__ == "__main__":
    main()
