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
    expect(b"No device links", b"6")
    expect(b"Link another console", b"p")
    expect(b"Encryption ON", b"\t")
    expect(b"Code 01234567", b"Studio\r")
    expect(b"Channels appear here after pairing")
    expect(b"Private to this console")
    expect(b"Peer can listen and route", b" ")
    expect(b"\x1b[95m[P2P OUT]\x1b[39m Browser")
    expect(b"Peer can also change gain and mute", b" ")
    expect(b"No longer shared", b" ")
    expect(b"Adjust your channels in Mixer", b"-")
    expect(b"You can route this and change its gain and mute", b"k")
    expect(b"-1 dB", b"-")
    expect(b"You can listen to and route this", b"k")
    expect(b"The peer allows listening only", b"-")
    expect(b"Route this channel from Inputs", b" ")
    expect(b"\x1b[1;7m> \x1b[95m[P2P]\x1b[39m Studio", b"\x1b")
    expect(b"Sharing with Studio", b"\r")
    expect(b"\x1b[95m[P2P IN]\x1b[39m   Studio / Guitar  ->  Speakers", b"2")
    expect(b"\x1b[95m[P2P IN]\x1b[39m Alias", b"1")
    expect(b"Sharing with Studio", b"6\r")
    expect(b"Stop device link", b"x")
    expect(b"No device links", b"\r")
    expect(b"L receive", b"2")
    expect(b"\x1b[93m[SEND]\x1b[39m Phone", b"l")
    expect(b"Input channels", b"\x1b")
    expect(b"\x1b[93m[SEND]\x1b[39m Phone", b"l")
    expect(b"8-digit code", b"\r")
    expect(b"listening", b"01234567\r")
    expect(b"\x1b[96m[PLAY]\x1b[39m   Phone")
    expect(b"Routes  /  [PLAY] Phone", b"\r")
    expect(b"Send -2.0 dB")
    expect(b"L send", b"3")
    expect(b"Send to device", b"l")
    expect(b"\x1b[93m[SEND]\x1b[39m   Return  <-  No playback mix", b"Return\r")
    expect(b"[ ] From playback   Desk", b"\r")
    expect(b"[x] From playback   Desk", b" ")
    expect(b"Return  <-  Desk", b"\x1b")
    expect(b"[x] To \x1b[93m[SEND]\x1b[39m   Return", b"gj\r")
    expect(b"[ ] To \x1b[93m[SEND]\x1b[39m   Return", b"j ")
    expect(b"Return  <-  No playback mix", b"\x1b")
    expect(b"Link another console", b"p")
    expect(b"L send", b"\x1b")
    resize(25, 6)
    expect(b"Resize")
    resize(42, 12)
    expect(b"\x1b[96m[PLAY]\x1b[39m Alias", b"1")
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
