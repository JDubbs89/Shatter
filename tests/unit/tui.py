"""Exercise the real terminal loop with deterministic control replies."""
import fcntl
import os
import pty
import select
import struct
import subprocess
import sys
import termios
import time
import tempfile
from pathlib import Path

master, slave = pty.openpty()
original = termios.tcgetattr(slave)


def resize(columns, rows):
    fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", rows, columns, 0, 0))


def expect(fragment, keys=b""):
    if keys:
        os.write(master, keys)
    data = b""
    deadline = time.monotonic() + 3
    while fragment not in data and time.monotonic() < deadline:
        if select.select([master], [], [], 0.1)[0]:
            data += os.read(master, 8192)
    assert fragment in data, (fragment, data[-1000:])


resize(90, 18)
tools = tempfile.TemporaryDirectory()
wpctl = Path(tools.name) / "wpctl"
saved = Path(tools.name) / "mode"
saved.write_text('"quality"')
wpctl.write_text("""#!/bin/sh
set -eu
case "$*" in
    'settings bluetooth.profile-preference')
        test -f "$MODE" || exit 1
        echo '  Default: "quality"'
        echo "  Value: $(cat "$MODE")   [Saved: $(cat "$MODE")]"
        ;;
    'settings --save bluetooth.profile-preference "latency"'|'settings --save bluetooth.profile-preference "quality"')
        test ! -f "$MODE.fail" || exit 1
        echo "$4" > "$MODE"
        ;;
    *) exit 1 ;;
esac
""")
wpctl.chmod(0o755)
env = dict(os.environ, MODE=str(saved), PATH=tools.name + ":" + os.environ["PATH"])
process = subprocess.Popen([sys.argv[1]], stdin=slave, stdout=slave, env=env)
try:
    expect(b"Engine offline")
    expect(b"show-1", b"s")
    expect(b"show-2")
    expect(b"Peak | -18 dBFS")
    expect(b"Routes  /  Browser", b"\r")
    expect(b"Send -1.0 dB", b"-")
    expect(b"Send -2.0 dB", b"\x1b[D")
    expect(b"Send +0.0 dB", b"0")
    expect(b"Select an enabled input send", b"j-")
    expect(b"Peak | -18 dBFS", b"\x1b")
    expect(b"2/2  output", b"\x1b[B")
    expect(b"1/2  output", b"\x1b[C")
    expect(b"MUTE", b"m")
    expect(b"Input channels", b"\t")
    expect(b"Input channels", b"v")
    expect(b"Input channels", b"v")
    expect(b"Routes  /  Browser", b"\r")
    expect(b"[ ] To default", b" ")
    expect(b"[x] To default", b" ")
    expect(b"Input channels", b"\x1b")
    expect(b"Rename", b"e")
    expect(b"Renamed  Quiet", b"Quiet\r")
    expect(b"Gain reset", b"0")
    expect(b"via Quiet (direct off)", b"j\r")
    expect(b"via Quiet + direct", b" ")
    expect(b"via Quiet (direct off)", b" ")
    expect(b"Input channels", b"\x1b")
    expect(b"Playback sinks", b"3")
    expect(b"System default", b"\r")
    expect(b"Follows system default", b" ")
    expect(b"Send -1.0 dB", b"j-")
    expect(b"Playback sinks", b"\x1b")
    expect(b"Routes  /  Desk", b"j\r")
    expect(b"ERR Bluetooth disconnected", b" ")
    expect(b"[x] To device   Headphones", b" ")
    expect(b"[ ] To device   Headphones", b" ")
    expect(b"Playback sinks", b"\x1b")
    expect(b"New playback", b"n")
    expect(b"New virtual mic", b"\t")
    expect(b"Output created", b"Quick Mic\r")
    expect(b"Virtual microphone", b"\r")
    expect(b"ERR test capture error", b"G ")
    expect(b"Playback sinks", b"\x1b")
    expect(b"Delete Quick Mic", b"x")
    expect(b"virtual mic   Quick Mic", b"n")
    expect(b"Output deleted", b"xy")
    expect(b"Playback sinks", b"v")
    expect(b"Playback sinks", b"v")
    expect(b"New playback", b"n")
    expect(b"Playback sinks", b"\x1b")
    expect(b"Xrun counters", b"4")
    expect(b"Keyboard shortcuts", b"?")
    expect(b"Xrun counters", b"?")
    expect(b"[x] High quality", b"5")
    expect(b"> [ ] Low latency", b"\x1b[B")
    assert saved.read_text() == '"quality"'
    expect(b"Saved low latency preference", b"\r")
    expect(b"Xrun counters", b"4")
    expect(b"[x] Low latency", b"5")
    saved.with_suffix(".fail").touch()
    expect(b"Could not save", b"k\r")
    saved.with_suffix(".fail").unlink()
    expect(b"Saved high quality preference", b"k\r")
    saved.unlink()
    expect(b"Preference unavailable", b"r")
    saved.write_text("latency")
    expect(b"[x] Low latency", b"r")
    expect(b"Browser", b"\x1b")
    resize(25, 6)
    expect(b"Resize")
    resize(42, 12)
    expect(b"Browser", b"1")
    expect(b"\x1b[?1049l", b"q")
    assert process.wait(timeout=2) == 0
    assert termios.tcgetattr(slave) == original
finally:
    if process.poll() is None:
        process.kill()
        process.wait()
    os.close(master)
    os.close(slave)
    tools.cleanup()
