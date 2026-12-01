"""Opt-in Acme preedit tests on the real guest, draw server and Cocoa view.

Protocol injection by default; --native also exercises Doubao/ABC through IMK.
Observations and editor commands use Acme's public file interface, not internals.
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

from test_gui import HERE, ART, wait_for, native_ime

ORIGINAL = "left 原文 right\nsecond unchanged\nwrap: " + "word " * 20 + "end\n"


def main(native=False):
    ART.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=HERE / ".amp/in") as temp:
        temp = Path(temp)
        root = temp / "root"
        subprocess.run(["sh", str(HERE / "prepare-root.sh"), str(root)],
                       check=True, stdout=subprocess.DEVNULL)
        shutil.copy2(HERE / "acme-ime.arm64", root / "arm64/bin/acme-ime")
        bridge = root / "tmp/acme-ime"
        bridge.mkdir(mode=0o700)
        (bridge / "request").touch(mode=0o600)
        saved = root / "tmp/9vx-acme-check.txt"
        original = "baseline\n" if native else ORIGINAL
        saved.write_text(original)
        (root / "tmp/second.txt").write_text("other window unchanged\n")
        session = root / "arm64/bin/ime-session"
        session.write_text("""#!/bin/rc
window -r 20 20 990 730 acme-ime -I /tmp/acme-ime -c 1 -f /lib/font/bit/wqy14-vga/unicode.font -F /lib/font/bit/wqy14-vga/unicode.font /tmp/9vx-acme-check.txt
""")
        session.chmod(0o755)
        probe = root / "arm64/bin/imeprobe"
        probe.write_text("""#!/bin/rc
cat /mnt/acme/index >/tmp/acme-index
while(){
    if(test -f /tmp/probe-command){
        . /tmp/probe-command
        rm /tmp/probe-command
        echo done >/tmp/probe-done
    }
    sleep 0.02
}
""")
        probe.chmod(0o755)
        terminal = root / "arm64/bin/ime-raw"
        terminal.write_text("#!/bin/rc\n{echo rawon >[1=3]; exec cat >/tmp/terminal-raw} >[3]/dev/consctl\n")
        terminal.chmod(0o755)
        (root / "usr/glenda/lib/profile").write_text("plumber; exec rio -i /bin/ime-session\n")
        control = temp / "command.json"
        done = temp / "command.json.done"
        env = dict(os.environ, NINEVX_UI_TEST=str(control), NINEVX_ACME_IME=str(bridge),
                   NINEVX_UI_SCALE="1")
        if native:
            env["NINEVX_UI_NATIVE"] = "1"
        logpath = ART / ("inline-native.log" if native else "inline-protocol.log")
        with logpath.open("wb") as log:
            process = subprocess.Popen([str(HERE / "run-ime-test"), "--gui", "-S", "-u", "glenda",
                                        "--root", str(root), "--boot"], cwd=HERE, env=env, stdout=log, stderr=log)

            def cmd(**data):
                assert process.poll() is None, "guest exited; see " + str(logpath)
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

            def guest(script):
                ack = root / "tmp/probe-done"
                ack.unlink(missing_ok=True)
                pending = root / "tmp/probe-pending"
                pending.write_text(script + "\n")
                pending.rename(root / "tmp/probe-command")
                wait_for(ack.exists)

            def body(wid):
                guest(f"cat /mnt/acme/{wid}/body >/tmp/body")
                return (root / "tmp/body").read_text()

            def select(wid, q0, q1, y=100):
                guest(f"echo -n '#{q0},#{q1}' >/mnt/acme/{wid}/addr; echo 'dot=addr' >/mnt/acme/{wid}/ctl; echo show >/mnt/acme/{wid}/ctl")
                # A real mouse event acknowledges exactly this input destination.
                cmd(mouse=5, x=60, y=y)

            def dot(wid):
                # Opening addr first resets its shared address; hold it open
                # while copying the selection and reading the result.
                guest(f"{{echo 'addr=dot' >/mnt/acme/{wid}/ctl; cat /fd/3 >/tmp/dot}} <[3]/mnt/acme/{wid}/addr")
                return tuple(map(int, (root / "tmp/dot").read_text().split()))

            def mark(text, selection=None):
                state = cmd(marked=text, selection=selection or [0, len(text)], ime=True)
                assert state["inline"], (state, (bridge / "focus").read_text(), (bridge / "reply").read_text() if (bridge / "reply").exists() else "no reply")
                return state

            def execute(wid, name):
                # Opening event regenerates the tag. Compute positions only
                # after opening it, and dispatch through that same descriptor.
                guest(f"{{echo -n ' {name}' >>/mnt/acme/{wid}/tag; "
                      f"awk '{{print \"Mx \" length($0)-{len(name)} \" \" length($0)}}' "
                      f"/mnt/acme/{wid}/tag >[1=3]}} >[3]/mnt/acme/{wid}/event")

            try:
                wait_for(lambda: "/tmp/acme-ime/request" in logpath.read_text())
                time.sleep(1)
                click(60, 100)
                if native:
                    def native_cmd(**data):
                        if "capture" in data:
                            data["capture"] = str(ART / Path(data["capture"]).name.replace("ime-native", "inline-native"))
                        state = cmd(**data)
                        if data.get("ime") and state.get("marked"):
                            assert state["inline"], state
                        return state
                    native_ime(native_cmd, click, saved)
                else:
                    # Start the observer as an Acme command so it inherits the
                    # editor's private /mnt/acme mount (the /srv file is stderr).
                    cmd(capture=str(ART / "inline-setup-before.png"))
                    click(900, 67)
                    cmd(capture=str(ART / "inline-setup-click.png"))
                    cmd(text=" imeprobe")
                    cmd(capture=str(ART / "inline-setup-text.png"))
                    click(390, 67, middle=True)
                    wait_for(lambda: (root / "tmp/acme-index").exists())
                    wid = int((root / "tmp/acme-index").read_text().split()[0])
                    select(wid, 5, 7)
                    assert dot(wid) == (5, 7)
                    cmd(capture=str(ART / "inline-before.png"))
                    for text in ("ni", "nih", "ni"):
                        mark(text)
                        assert body(wid) == original
                        assert dot(wid) == (5, 7)
                    # Modifier presses/releases without a mouse chord must
                    # preserve the pending text, including dead-key preedit.
                    for flags in (0, 1 << 19, 0, 1 << 17, 0, 1 << 18, 0, 1 << 20, 0):
                        state = cmd(flags=flags, ime=True)
                        assert state["inline"] and state["marked"] == "ni", state
                        assert state["selection"] == [0, 2], state
                    cmd(capture=str(ART / "inline-preedit.png"))
                    guest(f"echo put >/mnt/acme/{wid}/ctl")
                    assert saved.read_text() == original
                    cmd(cancel=True)
                    assert body(wid) == original and dot(wid) == (5, 7)
                    cmd(capture=str(ART / "inline-cancelled.png"))
                    print("PASS preedit updates/backspace/cancel: original text and selection unchanged; Put excludes preedit")

                    mark("empty cancellation")
                    state = cmd(marked="", selection=[0, 0], ime=True)
                    assert not state["inline"] and not state["marked"]
                    cmd(unmark=True)
                    assert body(wid) == original and dot(wid) == (5, 7)
                    mark("nihao")
                    guest(f"echo put >/mnt/acme/{wid}/ctl")
                    assert saved.read_text() == original
                    cmd(commit="你好")
                    expected = "left 你好 right" + original[len("left 原文 right"):]
                    assert body(wid) == expected and dot(wid) == (7, 7)
                    guest(f"echo put >/mnt/acme/{wid}/ctl")
                    assert saved.read_text() == expected
                    cmd(capture=str(ART / "inline-committed.png"))
                    execute(wid, "Undo")
                    assert body(wid) == original
                    execute(wid, "Redo")
                    assert body(wid) == expected
                    print("PASS one commit replaces the selection; one Undo restores it; one Redo restores the commit")

                    select(wid, 0, 4)
                    mark("🙂", [0, 2])  # Cocoa UTF-16 selection, one Acme rune.
                    cmd(commit="甲𠮷🙂乙")
                    assert body(wid) == "甲𠮷🙂乙" + expected[4:]
                    assert dot(wid) == (4, 4)
                    execute(wid, "Undo")
                    assert body(wid) == expected
                    print("PASS empty-mark cancellation and supplementary Unicode replacing an ASCII selection")

                    select(wid, 5, 7)
                    mark("stale")
                    guest(f"echo -n external >>/mnt/acme/{wid}/body")
                    cmd(commit="不得写入")
                    assert body(wid) == expected + "external"
                    execute(wid, "Undo")
                    assert body(wid) == expected
                    select(wid, 5, 7)
                    mark("stale selection")
                    guest(f"echo -n '#0' >/mnt/acme/{wid}/addr; echo 'dot=addr' >/mnt/acme/{wid}/ctl")
                    state = cmd(marked="updated", selection=[0, 7], ime=True)
                    assert not state["marked"] and not state["inline"]
                    assert body(wid) == expected and dot(wid) == (0, 0)
                    print("PASS external edits/selection changes invalidate the old composition without rerouting it")

                    select(wid, len(original)-5, len(original)-5, y=115)
                    state = mark("composition wraps across the right edge " * 3, [12, 10])
                    assert state["rect"][1] > 100, state
                    cmd(capture=str(ART / "inline-wrapped.png"))
                    cmd(resize=[800, 600])
                    assert cmd(ime=True)["marked"] == ""
                    assert body(wid) == expected
                    cmd(capture=str(ART / "inline-resize-cancelled.png"))
                    cmd(resize=[1024, 768])
                    print("PASS wrapped preedit and resize cancellation leave the document unchanged")

                    guest("plumb /tmp/second.txt; sleep 0.2; cat /mnt/acme/index >/tmp/acme-index")
                    lines = (root / "tmp/acme-index").read_text().splitlines()
                    wid2 = int(next(line for line in lines if "/tmp/second.txt" in line).split()[0])
                    select(wid, 5, 7, y=85)
                    mark("not committed")
                    click(60, 500)
                    assert cmd(ime=True)["marked"] == ""
                    assert body(wid) == expected
                    assert body(wid2) == "other window unchanged\n"
                    mark("second window")
                    cmd(cancel=True)
                    assert body(wid2) == "other window unchanged\n"
                    print("PASS switching Acme windows cancels without changing either document")

                    mark("closing window")
                    guest(f"echo delete >/mnt/acme/{wid2}/ctl")
                    cmd(commit="不得写入")
                    assert body(wid) == expected
                    assert (root / "tmp/second.txt").read_text() == "other window unchanged\n"
                    print("PASS closing the composing Acme window rejects its stale commit")

                    guest("window -r 400 250 950 700 ime-raw")
                    received = root / "tmp/terminal-raw"
                    wait_for(received.exists)
                    click(600, 400)  # Overlaps the previous Acme window's bounds.
                    state = cmd(marked="terminal pending", selection=[0, 8], ime=True)
                    assert not state["inline"], state
                    assert received.read_bytes() == b""
                    cmd(capture=str(ART / "inline-terminal-fallback.png"))
                    cmd(cancel=True)
                    assert received.read_bytes() == b""
                    cmd(commit="终端")
                    cmd(key="\x0f", keycode=31, unmodified="o", modifiers=1 << 18)
                    cmd(commit="!")
                    wait_for(lambda: received.read_bytes().endswith(b"!"))
                    assert received.read_bytes() == "终端\x0f!".encode(), repr(received.read_bytes())
                    assert body(wid) == expected
                    print("PASS overlapping rio terminal rejects Acme routing; zero preedit bytes; exact committed UTF-8 and shortcut")
                    cmd(marked="shutdown pending", selection=[0, 8])
                cmd(close=True)
                assert process.wait(timeout=15) == 0
                trace = logpath.read_text()
                assert "pages 16384/16384 free" in trace
                assert "9vx panic" not in trace and "timed out; no replay" not in trace
            except Exception:
                if process.poll() is None:
                    cmd(capture=str(ART / "inline-failure.png"))
                raise
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait()


if __name__ == "__main__":
    main(native="--native" in sys.argv)
