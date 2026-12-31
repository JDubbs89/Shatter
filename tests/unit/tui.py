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
    expect(b"2/2  output", b"\x1b[C")
    expect(b"MUTE", b"m")
    expect(b"Input channels", b"\t")
    expect(b"Input channels", b"v")
    expect(b"Input channels", b"v")
    expect(b"Routes  /  Browser", b"\r")
    expect(b"[ ] Speakers", b" ")
    expect(b"[x] Speakers", b" ")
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
    expect(b"[x] Headphones", b" ")
    expect(b"[ ] Headphones", b" ")
    expect(b"Playback sinks", b"\x1b")
    expect(b"New playback", b"n")
    expect(b"New virtual mic", b"\t")
    expect(b"Output created", b"Quick Mic\r")
    expect(b"Virtual microphone", b"\r")
    expect(b"ERR test capture error", b"G ")
    expect(b"Playback sinks", b"\x1b")
    expect(b"Delete Quick Mic", b"x")
    expect(b"Virtual microphones", b"n")
    expect(b"Output deleted", b"xy")
    expect(b"Playback sinks", b"v")
    expect(b"Playback sinks", b"v")
    expect(b"New playback", b"n")
    expect(b"Playback sinks", b"\x1b")
    expect(b"Xrun counters", b"5")
    expect(b"Keyboard shortcuts", b"?")
    expect(b"Xrun counters", b"?")
    expect(b"[x] High quality", b"6")
    expect(b"Web access", b"a")
    expect(b"Username", b"l")
    expect(b"Password (12+", b"operator\r")
    expect(b"Repeat password", b"long password\r")
    expect(b"Passwords differ", b"wrong\r")
    expect(b"test-token", b"long password\r")
    expect(b"52;c;dGVzdC10b2tlbg==", b"c")
    expect(b"Bluetooth playback", b"\x1b")
    expect(b"> [ ] Low latency", b"\x1b[B")
    assert saved.read_text() == '"quality"'
    expect(b"Saved low latency preference", b"\r")
    expect(b"Xrun counters", b"5")
    expect(b"[x] Low latency", b"6")
    saved.with_suffix(".fail").touch()
    expect(b"Could not save", b"k\r")
    saved.with_suffix(".fail").unlink()
    expect(b"Saved high quality preference", b"k\r")
    saved.unlink()
    expect(b"Preference unavailable", b"r")
    saved.write_text("latency")
    expect(b"[x] Low latency", b"r")
    expect(b"Browser", b"\x1b")
    expect(b"Saved devices", b"4")
    expect(b"Nearby, needs a code")
    expect(b"\x1b[90m  \x1b[93m[SEND]\x1b[39m Car")
    expect(b"Encryption ON", b"p\t")
    expect(b"Code 0123 4567", b"Studio\r")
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
    expect(b"Other devices", b"\x1b")
    expect(b"Enter to choose shared channels", b"g")
    expect(b"Sharing with Studio", b"\r")
    expect(b"\x1b[95m[P2P IN]\x1b[39m Studio / Guitar  ->  Speakers", b"2")
    expect(b"\x1b[95m[P2P IN]\x1b[39m Alias", b"1")
    expect(b"Sharing with Studio", b"4g\r")
    expect(b"Stopped Studio", b"x")
    # Saved devices open without a code. Forgetting one asks first.
    expect(b"Enter to connect", b"g")
    expect(b"or Enter to call it", b"j")
    expect(b"Calling Old phone", b"\r")
    expect(b"Waiting for the other device", b"g")
    expect(b"Stopped Car", b"gx")
    expect(b"or Enter to call it", b"gj")
    expect(b"Forget Old phone / Car?", b"x")
    expect(b"or Enter to call it", b"n")
    expect(b"Y forget   N cancel", b"x")
    expect(b"Forgot Old phone / Car", b"y")
    # Inputs leads here. An invitation needs its code once.
    expect(b"L add device", b"2")
    expect(b"Choose a saved device or a nearby one", b"l")
    expect(b"8-digit code for Phone", b"G\r")
    expect(b"> **** *_", b"01234")
    expect(b"Enter to choose where it plays", b"567\r")
    expect(b"Routes  /  [PLAY] Phone", b"\r")
    expect(b"Send -2.0 dB")
    # A send started in Outputs shows its code until the device joins.
    expect(b"L send to device", b"3")
    expect(b"Send to device", b"l")
    expect(b"Enter 0123 4567 on the other device   ID c0ffee", b"Return\r")
    expect(b"Enter to choose what to send")
    expect(b"Routes  /  [SEND] Return", b"\r")
    expect(b"[x] Quiet", b" ")
    expect(b"\x1b[93m[SEND]\x1b[39m Return  <-  Quiet", b"\x1b")
    expect(b"[ ] \x1b[93m[SEND]\x1b[39m Return", b"gj\r")
    expect(b"[x] \x1b[93m[SEND]\x1b[39m Return", b"j ")
    expect(b"[ ] \x1b[93m[SEND]\x1b[39m Return", b" ")
    expect(b"\x1b[93m[SEND]\x1b[39m Return  <-  Quiet", b"\x1b")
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
