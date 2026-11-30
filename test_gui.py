"""Real rio/Acme integration, using AppKit events in a test-only executable.

No OS-wide input injection or screen-recording permission is needed. The
normal run executable does not include this control channel.
"""
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent
ART = HERE / ".amp/in/artifacts"
CHORD0, CHORD1 = 84, 200  # "resize" starts at column 6 of the body (x 33 + 8*6)
TEXT = "baseline\nhello from Acme on ARM64\nsecond line: 37 + 5\n"


def wait_for(condition, timeout=10):
    end = time.monotonic() + timeout
    while not condition():
        if time.monotonic() > end:
            raise AssertionError("GUI condition timed out")
        time.sleep(0.05)


def native_ime(cmd, click, saved):
    """Opt-in smoke for the installed Doubao IME and Apple's ABC dead keys."""
    state = cmd(ime=True)
    assert state["active"] and state["keyWindow"] and state["contextActive"], (
        "Native IME smoke requires an unlocked foreground desktop", state)
    source = state["source"]
    pinyin = "com.bytedance.inputmethod.doubaoime.pinyin"
    assert pinyin in state["sources"], "Enable Doubao Pinyin before this smoke test"
    try:
        # The visible window's rio inset differs from the offscreen fixture;
        # click below baseline's 17px row to place the caret at EOF.
        click(60, 125)
        # Exercise input-source activation even if the saved source is Pinyin.
        cmd(inputSource="com.apple.keylayout.ABC")
        wait_for(lambda: cmd(ime=True)["source"] == "com.apple.keylayout.ABC")
        cmd(inputSource=pinyin)
        wait_for(lambda: cmd(ime=True)["source"] == pinyin)
        cmd(key="n", keycode=45)
        cmd(key="i", keycode=34)
        state = cmd(ime=True)
        assert state["marked"] == "ni", state
        cmd(key="\x1b", keycode=53)
        assert cmd(ime=True)["marked"] == ""
        for _ in range(2):
            cmd(key="n", keycode=45)
            cmd(key="i", keycode=34)
            assert cmd(ime=True)["marked"] == "ni"
            cmd(capture=str(ART / "ime-native-preedit.png"))
            cmd(key=" ", keycode=49)
            assert cmd(ime=True)["marked"] == ""
        cmd(inputSource="com.apple.keylayout.ABC")
        cmd(key="", keycode=14, modifiers=1 << 19)  # Option-E
        assert cmd(ime=True)["marked"]
        cmd(key="e", keycode=14)
        click(155, 31, middle=True)
        wait_for(lambda: saved.read_bytes() == "baseline\n你你é".encode())
        cmd(capture=str(ART / "ime-native-committed.png"))
        print("PASS native input sources: Doubao ni/Escape, ni/Space twice; ABC Option-E/e; exact saved UTF-8")
    finally:
        cmd(inputSource=source)


def main(raw=False):
    ART.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=HERE / ".amp/in") as temp:
        temp = pathlib.Path(temp)
        root = temp / "root"
        # Exercise the same clean seed as packaging, not locally installed fonts.
        subprocess.run(["sh", str(HERE / "prepare-root.sh"), str(root)],
                       check=True, stdout=subprocess.DEVNULL)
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
        profile = "plumber; exec rio -i 'window -r 20 20 990 730 acme-wqy14 -c 1 /tmp/9vx-acme-check.txt'\n"
        if raw:
            # Hold consctl open while cat reads the uneditable byte stream.
            profile = "exec rc -c '{echo rawon >[1=3]; exec cat >/tmp/ime-raw} >[3]/dev/consctl'\n"
        (root / "usr/glenda/lib/profile").write_text(profile)
        control = temp / "command.json"
        done = temp / "command.json.done"
        # Legacy bitmap fixture uses one guest pixel per point. HiDPI/cached
        # fonts are exercised separately, without changing these hit targets.
        env = dict(os.environ, NINEVX_UI_TEST=str(control), NINEVX_UI_SCALE="1")
        logpath = ART / ("gui-raw-test.log" if raw else "gui-test.log")
        if os.environ.get("NINEVX_UI_NATIVE"):
            logpath = ART / "gui-native-test.log"
        with logpath.open("wb") as log:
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
                if raw:
                    received = root / "tmp/ime-raw"
                    wait_for(received.exists)
                    cmd(marked="ㄓㄨㄥ", selection=[0, 3])
                    cmd(marked="中文", selection=[0, 2])
                    cmd(cancel=True)
                    cmd(marked="等待確認", selection=[0, 4])
                    assert received.read_bytes() == b""
                    cmd(commit="台灣A𠮷🙂")
                    cmd(marked="保留", selection=[0, 2])
                    cmd(unmark=True)
                    cmd(unmark=True)
                    cmd(commit="!")
                    wait_for(lambda: received.read_bytes() == "台灣A𠮷🙂保留!".encode())
                    cmd(close=True)
                    p.wait(timeout=10)
                    assert "pages 16384/16384 free" in logpath.read_text()
                    print("PASS raw GUI input: no preedit/cancel bytes; Unicode commit and unmark exactly once")
                    return
                wait_for(lambda: b"/lib/font/bit/wqy14-vga/unicode.font" in logpath.read_bytes())
                if os.environ.get("NINEVX_UI_NATIVE"):
                    # Leave visible-window sizing to the window manager. The
                    # ordinary offscreen suite owns its dimensions explicitly.
                    time.sleep(1)
                    native_ime(cmd, click, saved)
                    cmd(close=True)
                    p.wait(timeout=10)
                    assert "pages 16384/16384 free" in logpath.read_text()
                    return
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

                # Chord with emulated buttons: hold button 1 over "resize",
                # then tap Option (cut, 1+2), as with a real middle button.
                cmd(mouse=1, x=CHORD0, y=85)
                cmd(mouse=6, x=CHORD1, y=85)
                cmd(flags=1 << 19)
                cmd(flags=0)
                cmd(mouse=2, x=CHORD1, y=85)
                cmd(capture=str(ART / "acme-chord-cut.png"))
                click(155, 31, middle=True)
                wait_for(lambda: saved.read_text() == "after \n" + TEXT)

                # Preedit is a host overlay, not temporary edits in Acme.
                click(60, 85)
                cmd(text="\x01")
                cmd(marked="甲🙂乙", selection=[1, 2])
                state = cmd(marked="中文", replacement=[1, 2], selection=[0, 2], ime=True)
                assert state["marked"] == "甲中文乙" and state["selection"] == [1, 2]
                cmd(capture=str(ART / "ime-preedit-selection.png"))
                cmd(cancel=True)
                cmd(marked="點擊取消", selection=[0, 4])
                click(60, 85)
                assert cmd(ime=True)["marked"] == ""
                cmd(marked="失焦取消", selection=[0, 4])
                cmd(blur=True)
                click(155, 31, middle=True)
                assert saved.read_text() == "after \n" + TEXT

                click(60, 85)
                cmd(text="\x01")
                cmd(marked="等待確認", selection=[0, 4])
                committed = "你，你好 / 台灣中文\n仅 单 ， / English 123\n𠮷 (unsupported glyph)\n"
                cmd(commit=committed)
                expected = committed + "after \n" + TEXT
                click(155, 31, middle=True)
                wait_for(lambda: saved.read_bytes() == expected.encode())
                # Expand the file and scroll to the start so the Chinese lines
                # remain visible rather than scrolling above the short body.
                click(25, 63, middle=True)
                click(25, 77, middle=True)
                for page in ("4e00", "4f00", "5300", "ff00"):
                    assert f"/lib/font/bit/wqy14-vga/{page}.14" in logpath.read_text()
                cmd(capture=str(ART / "ime-acme-committed.png"))

                # Composition stays inside a small view even when the last
                # click was near the original bottom-right corner.
                click(980, 740)
                cmd(marked="這是一段尚未確認的中文輸入文字，縮小視窗後應該換行而不是超出邊界", selection=[3, 4])
                cmd(capture=str(ART / "ime-edge.png"))
                cmd(resize=[320, 240])
                wait_for(lambda: cmd(state=True) == {"width": 320, "height": 240})
                x, y, w, h = cmd(ime=True)["rect"]
                assert 0 <= x < x+w <= 320 and 0 <= y < y+h <= 240
                cmd(capture=str(ART / "ime-narrow.png"))
                cmd(cancel=True)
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
        trace = logpath.read_text()
        assert "pages 16384/16384 free" in trace, trace
        assert "unsupported Plan 9 syscall" not in trace, trace
        assert "invalid guest" not in trace and "9vx panic" not in trace, trace
        assert saved.read_bytes() == expected.encode()
        print("PASS rio/Acme: typing, Put, commands, emulated-button chords, plumber file routing, resize, IME preedit/cancel/commit, idle, close, all guest pages reclaimed")




if __name__ == "__main__":
    if "--ime-native" in sys.argv:
        os.environ["NINEVX_UI_NATIVE"] = "1"
    main()
    if not os.environ.get("NINEVX_UI_NATIVE"):
        main(raw=True)
