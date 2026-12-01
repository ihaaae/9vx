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
        marked = cmd(ime=True)["marked"]
        assert marked
        assert cmd(flags=0, ime=True)["marked"] == marked  # Release Option.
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
                    # Cocoa binds Ctrl-O and Option-Up to multiple commands,
                    # but the guest must receive each original key only once.
                    for _ in range(2):
                        cmd(key="\x0f", keycode=31, unmodified="o", modifiers=1 << 18)
                    cmd(key="\uf700", keycode=126, modifiers=1 << 19)
                    cmd(key="\uf702", keycode=123)
                    cmd(commit="|")  # Observe all preceding bytes, not just a prefix.
                    keyboard = "\x0f\x0f\uf00e\uf011|".encode()
                    wait_for(lambda: received.read_bytes().endswith(b"|"))
                    assert received.read_bytes() == keyboard, repr(received.read_bytes())
                    cmd(marked="ㄓㄨㄥ", selection=[0, 3])
                    cmd(marked="中文", selection=[0, 2])
                    cmd(cancel=True)
                    cmd(marked="等待確認", selection=[0, 4])
                    assert received.read_bytes() == keyboard
                    cmd(commit="台灣A𠮷🙂")
                    cmd(marked="保留", selection=[0, 2])
                    cmd(unmark=True)
                    cmd(unmark=True)
                    cmd(commit="!")
                    wait_for(lambda: received.read_bytes() == keyboard + "台灣A𠮷🙂保留!".encode())
                    cmd(close=True)
                    p.wait(timeout=10)
                    assert "pages 16384/16384 free" in logpath.read_text()
                    print("PASS raw GUI input: multi-command shortcuts once; no preedit/cancel bytes; Unicode commit and unmark exactly once")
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


def hidpi(inline=False, bundled=False):
    """Exercise bundled defaults or explicitly imported local font caches."""
    ART.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=HERE / ".amp/in") as temporary:
        temp = pathlib.Path(temporary)
        root = temp / "root"
        subprocess.run(["sh", str(HERE / "prepare-root.sh"), str(root)],
                       check=True, stdout=subprocess.DEVNULL)
        if bundled:
            assert not (root / "lib/font/bit/plan9port").exists()
        else:
            subprocess.run([sys.executable, str(HERE / "fonts/import-plan9port.py"), str(root)], check=True)
        saved = root / "tmp/retina.txt"
        original = "I think this is way better than 9front.\n好太多了\nChinese: 台灣中文，僅 單。\n"
        profile = (HERE / "profile").read_text().replace(
            "acme-start", "acme-start " + ("-i -I /tmp/acme-ime " if inline else "") +
            "-c 1 /tmp/retina.txt; /bin/font-check")
        (root / "usr/glenda/lib/profile").write_text(profile)
        (root / "tmp/fresh.txt").write_text("New plain acme: 台灣中文\n")
        # Run from rio's init shell, not Acme's environment: acme-start already
        # exports its font to its own children, which would hide the regression.
        trigger = root / "tmp/new-windows"
        inherited = root / "tmp/inherited-font"
        fontcheck = root / "arm64/bin/font-check"
        fontcheck.write_text(
            "#!/bin/rc\nwhile(! test -e /tmp/new-windows) sleep 1\n"
            "if(~ $uiscale 2){\n"
            " window -r 40 40 1240 940 acme -c 1 /tmp/fresh.txt\n"
            " window -r 1260 40 2000 1460 /bin/font-terminal\n}\n"
            "if not {\n"
            " window -r 20 20 620 470 acme -c 1 /tmp/fresh.txt\n"
            " window -r 630 20 1000 730 /bin/font-terminal\n}\n")
        fontcheck.chmod(0o755)
        terminal = root / "arm64/bin/font-terminal"
        terminal.write_text("#!/bin/rc\necho $font >/tmp/inherited-font\n"
                            "echo $fixed >>/tmp/inherited-font\n"
                            "echo New terminal\necho 台灣中文\nexec rc -i\n")
        terminal.chmod(0o755)
        bridge = root / "tmp/acme-ime"
        if inline:
            shutil.copy2(HERE / "acme-ime.arm64", root / "arm64/bin/acme-ime")
            bridge.mkdir()
            (bridge / "request").touch()
        control, done = temp / "command", temp / "command.done"
        # The second run uses AppKit's real backing scale, not the test override.
        for initial in (1, None):
            saved.write_text(original)
            trigger.unlink(missing_ok=True)
            inherited.unlink(missing_ok=True)
            env = dict(os.environ, NINEVX_UI_TEST=str(control))
            env.pop("NINEVX_UI_SCALE", None)
            if initial:
                env["NINEVX_UI_SCALE"] = str(initial)
            if inline:
                env["NINEVX_ACME_IME"] = str(bridge)
            label = ("bundled-" if bundled else "") + ("inline-" if inline else "") + ("1x" if initial else "retina")
            logpath = ART / f"fonts-{label}.log"
            with logpath.open("w") as log:
                p = subprocess.Popen([str(HERE / ("run-ime-test" if inline else "run-ui-test")),
                                      "--gui", "-S", "-u", "glenda", "--root", str(root), "--boot"],
                                     env=env, stdout=log, stderr=log)

                def cmd(**data):
                    assert p.poll() is None, logpath
                    done.unlink(missing_ok=True)
                    pending = control.with_suffix(".pending")
                    pending.write_text(json.dumps(data))
                    pending.rename(control)
                    wait_for(done.exists)
                    time.sleep(.15)
                    return json.loads(done.read_text())

                def click(x, y, middle=False):
                    for event in (1, 2):
                        cmd(mouse=event, x=x, y=y, modifiers=(1 << 19) if middle else 0)

                try:
                    wait_for(lambda: "/tmp/retina.txt" in logpath.read_text())
                    geometry = cmd(geometry=True)
                    scale = geometry["scale"]
                    assert scale == (initial or 2), "Native Retina test requires a 2x display"
                    wait_for(lambda: cmd(state=True) == {"width": 1024*scale, "height": 768*scale})
                    size = "16a" if scale == 1 else "32a"
                    regular = f"/lib/font/bit/microhei/regular/{size}" if bundled else f"/lib/font/bit/plan9port/PingFangSC-Regular/{size}"
                    fixed = f"/lib/font/bit/microhei/mono/{size}" if bundled else f"/lib/font/bit/plan9port/IoskeleyMonoNF/{size}"
                    wait_for(lambda: regular + ("/005900.bit" if bundled else "/x005900.bit") in logpath.read_text())
                    time.sleep(.5)
                    cmd(capture=str(ART / f"fonts-{label}.png"))
                    click(70, 200 if bundled else 170)  # Below the document: append at EOF.
                    if inline:
                        from PIL import Image
                        caret_image = ART / f"caret-{label}.png"
                        cmd(capture=str(caret_image))
                        image = Image.open(caret_image).convert("RGB")
                        density = image.width // 1024
                        # The blank EOF line isolates the insertion caret from
                        # glyphs. Its stem is one point wide, with 3-point caps,
                        # at both 1x and Retina (as in plan9port's libframe).
                        dark = {(x, y) for y in range(80*density, 220*density)
                                for x in range(20*density, 80*density)
                                if max(image.getpixel((x, y))) < 32}
                        seed = max(dark, key=lambda p: p[1])
                        component, pending = set(), [seed]
                        while pending:
                            x, y = pending.pop()
                            if (x, y) not in dark or (x, y) in component:
                                continue
                            component.add((x, y))
                            pending.extend(((x-1, y), (x+1, y), (x, y-1), (x, y+1)))
                        top = min(y for x, y in component)
                        bottom = max(y for x, y in component)
                        rows = [sum(y == row for x, y in component) for row in range(top, bottom+1)]
                        assert rows[:3*density] == [3*density]*(3*density), rows
                        assert rows[3*density:-3*density] == [density]*(len(rows)-6*density), rows
                        assert rows[-3*density:] == [3*density]*(3*density), rows
                        # Moving across a space must erase the entire old
                        # caret, not just the original unscaled 3-pixel width.
                        cmd(commit=" ")
                        moved = ART / f"caret-{label}-moved.png"
                        cmd(capture=str(moved))
                        after = Image.open(moved).convert("RGB")
                        background = image.getpixel((max(x for x, y in component)+4*density, bottom))
                        assert all(after.getpixel(p) == background for p in component)
                        cmd(text="\b")
                    state = cmd(marked="中文預編輯", selection=[0, 5], ime=True)
                    if inline:
                        assert state["inline"], state
                        # The bridge reports guest pixels; NSTextInputClient must
                        # return points, including a half-point-wide Retina caret.
                        _, ok, x, y, w, h = map(int, (bridge / "reply").read_text().split())
                        assert ok == 1
                        assert state["rect"] == [x/scale, y/scale, w/scale, h/scale], state
                    else:
                        assert not saved.read_text().endswith("中文預編輯")
                    cmd(capture=str(ART / f"fonts-{label}-preedit.png"))
                    cmd(cancel=True)
                    assert saved.read_text() == original
                    cmd(commit="Retina input: 你好，世界！\n")
                    expected = original + "Retina input: 你好，世界！\n"
                    click(135, 31, middle=True)  # Putall, in Cocoa points.
                    wait_for(lambda: saved.read_text() == expected)

                    # Same view size, different backing density; then an odd
                    # point-size resize catches width/height and rounding bugs.
                    for factor in (2, 1, 2):
                        cmd(scale=factor)
                        wait_for(lambda: cmd(state=True) == {"width": 1024*factor, "height": 768*factor})
                    cmd(resize=[813, 607])
                    wait_for(lambda: cmd(state=True) == {"width": 1626, "height": 1214})
                    cmd(resize=[1024, 768])
                    wait_for(lambda: cmd(state=True) == {"width": 2048, "height": 1536})
                    if scale == 2:
                        click(70, 200)
                        cmd(commit="After resize: 中文\n")
                        expected += "After resize: 中文\n"
                        click(135, 31, middle=True)
                        wait_for(lambda: saved.read_text() == expected)
                    cmd(capture=str(ART / f"fonts-{label}-resized.png"))

                    # A later plain acme and a new rc window must inherit the
                    # startup font without going through the Acme launcher.
                    cmd(scale=scale)
                    wait_for(lambda: cmd(state=True) == {"width": 1024*scale, "height": 768*scale})
                    trigger.touch()
                    wait_for(lambda: inherited.exists() and len(inherited.read_text().splitlines()) == 2)
                    assert inherited.read_text().splitlines() == [regular+"/font", fixed+"/font"], repr(inherited.read_text())
                    wait_for(lambda: "/tmp/fresh.txt" in logpath.read_text())
                    time.sleep(1)
                    fresh = ART / f"fonts-{label}-new-windows.png"
                    cmd(capture=str(fresh))
                    from PIL import Image, ImageChops
                    before = Image.open(ART / f"fonts-{label}.png").convert("RGB")
                    after = Image.open(fresh).convert("RGB")
                    density = before.width // 1024
                    # Same top tag at the same point coordinates; a fallback
                    # VGA font or the wrong density changes these pixels.
                    # Exclude rio's border, whose color follows window focus.
                    box = tuple(v*density for v in (30, 26, 220, 38))
                    tag = before.crop(box)
                    assert tag.convert("L").getextrema()[0] < 32
                    assert ImageChops.difference(tag, after.crop(box)).getbbox() is None
                    cmd(close=True)
                    assert p.wait(timeout=15) == 0
                    trace = logpath.read_text()
                    assert "pages 16384/16384 free" in trace
                    assert "9vx panic" not in trace
                    assert saved.read_text() == expected
                finally:
                    if p.poll() is None:
                        cmd(close=True)
                        p.wait(timeout=15)
            print(f"PASS {label}: {'bundled' if bundled else 'cached'} {size}, pixel geometry, mouse/Putall, Unicode, preedit, backing changes, resize, new Acme/rc font inheritance, shutdown")


if __name__ == "__main__":
    if "--hidpi" in sys.argv:
        hidpi(inline="--inline" in sys.argv, bundled="--bundled-fonts" in sys.argv)
        sys.exit(0)
    if "--ime-native" in sys.argv:
        os.environ["NINEVX_UI_NATIVE"] = "1"
    main()
    if not os.environ.get("NINEVX_UI_NATIVE"):
        main(raw=True)
