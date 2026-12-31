"""Exercise the real TLS worker and its C++ lifecycle, plus IPC translation."""
import asyncio
import base64
import hashlib
import http.client
import importlib.util
import json
import os
from pathlib import Path
import ssl
import subprocess
import sys
import tempfile

if importlib.util.find_spec("aiohttp") is None:
    sys.exit(77)
sys.path.insert(0, str(Path(__file__).resolve().parents[2]/"web"))
import server

assert server.command("gain",dict(scope="app",id='A "B"',db=-18)) == 'FADER-SET app "A \\"B\\"" -18'
assert server.command("share",dict(name="Desk",source="app:1",access="edit")) == "LINK share Desk app:1 edit"
assert server.command("route",dict(scope="output",id="mix",target="phone",enabled=True)) == 'OUTPUT-DEVICE-ASSIGN "mix" "phone"'
assert server.command("broadcast",dict(name="Phone")) == "LINK send Phone --encrypt"
assert server.command("create", dict(type="capture",name="Music")) == 'OUTPUT-MAKE "Music" capture'
assert server.command("open",dict(id="0123456789abcdef")) == "LINK open 0123456789abcdef"
assert server.command("forget",dict(id="0123456789abcdef")) == "LINK forget 0123456789abcdef"
listed = server.devices('LINKS\nsession Desk send aes code "01234567 def012" ""\n'
                        'saved 0123456789abcdef Music receive plain online "Jo\'s \\"Pixel\\" 9"\n'
                        'offer Den@S0123')
assert listed["sessions"][0]["detail"] == "01234567 def012" and listed["sessions"][0]["encrypted"]
assert listed["saved"] == [dict(id="0123456789abcdef",name="Music",kind="receive",encrypted=False,
                                online=True,device='Jo\'s "Pixel" 9')]
assert listed["offers"] == ["Den@S0123"]
for invalid in ("WEB", "STOP", "raw", "command"):
    try:
        server.command(invalid,{})
        raise AssertionError()
    except ValueError:
        pass
assert server.mixer('MIXER pipewire 1 1 "Demo"\napp "a" "My app" 1 0 0.1 0.1\nLINK 0 "device link"')["channels"][0]["db"] == 0
assert server.routing('ROUTING-LEVELS 1\napp "a" "Music" "app" "" 1 "b" -2')[0]["sends"] == [-2]

with tempfile.TemporaryDirectory() as d:
    env = dict(os.environ,XDG_CONFIG_HOME=d,XDG_RUNTIME_DIR=d)
    config = Path(d)/"shatter/web"
    creds = dict(username="operator",password="long pass phrase")

    def start():
        return subprocess.Popen([sys.argv[1]],stdin=subprocess.PIPE,stdout=subprocess.PIPE,
                                text=True,env=env)

    def send(command):
        p.stdin.write(command + "\n")
        p.stdin.flush()
        return p.stdout.readline().strip()

    def request(path, expected, body=None, **headers):
        conn = http.client.HTTPSConnection("localhost",8743,timeout=4,
            context=ssl.create_default_context(cafile=str(config/"console.pem")))
        headers.update({"Content-Type":"application/json"})
        conn.request("GET" if body is None else "POST",path,
                     None if body is None else json.dumps(body),headers)
        resp = conn.getresponse()
        resp.read()
        assert resp.status == expected,(path,resp.status)
        conn.close()
        return resp

    p = start()
    try:
        assert send("status") == "Off"
        assert send("local operator short").startswith("ERR")
        reply = send("local operator long pass phrase")
        assert reply.startswith("OK Local "), reply
        key = reply.split()[2]
        cert = ssl.PEM_cert_to_DER_cert((config/"console.pem").read_text())
        assert key.split(".")[0] == base64.urlsafe_b64encode(hashlib.sha256(cert).digest()).decode().rstrip("=")
        saved = (config/"access.json").read_text()
        assert key not in saved and creds["password"] not in saved
        assert send("status") == "Local"
        request("/",200)
        request("/app.js",200)
        request("/v1/mixer",401)
        request("/v1/mixer",401,Authorization="Bearer wrong")
        # No daemon in the isolated runtime. An authenticated call reaches IPC.
        request("/v1/mixer",503,Authorization="Bearer "+key)
        request("/v1/stop",400,{"name":"test\nSTOP"},Authorization="Bearer "+key)
        request("/v1/raw",400,{"command":"STOP"},Authorization="Bearer "+key)
        portal = {"X-Shatter":"portal"}
        request("/login",403,creds)
        request("/login",403,creds,Origin="https://other.example",**portal)
        cookie = request("/login",200,creds,**portal).getheader("Set-Cookie")
        assert "HttpOnly" in cookie and "Secure" in cookie and "SameSite=Strict" in cookie
        portal["Cookie"] = cookie.split(";")[0]
        request("/v1/mixer",401,Cookie=portal["Cookie"])
        request("/v1/mixer",503,**portal)
        request("/logout",200,{},**portal)
        request("/v1/mixer",401,**portal)
        new = send("rotate").split()[2]
        assert key != new
        request("/v1/mixer",401,Authorization="Bearer "+key)
        p.stdin.close()
        assert p.wait(timeout=4) == 0
        p = start()
        assert send("status") == "Local"
        request("/v1/mixer",503,Authorization="Bearer "+new)
        request("/login",401,dict(creds,password="incorrect"),**portal)
        assert send("off") == "OK Off"
        assert not (config/"access.json").exists()
    finally:
        p.stdin.close()
        p.wait(timeout=5)

async def roundtrip():
    from aiohttp.test_utils import TestClient, TestServer
    from unittest.mock import patch

    # Simulate the engine on a stream socket to check framing and transport.
    replies = {
        'MIXER': 'MIXER pipewire 1 1 "Desk"\napp "app-1" "Music" 0.5 0 0.1 0.02',
        'ROUTING-LEVELS': 'ROUTING-LEVELS 1\napp "app-1" "Music" app "" 1 "out" -3',
        'LINK send Desk --encrypt': 'OK Code 01234567  ID def012  Encrypted',
        'LINK channels Desk': 'PAIRED Desk\nlocal app:app-1 route -6 0 "Music"',
        'LINK edit Desk 1.1 down': 'ERR Peer has not granted editing for this channel',
        'LINK overview': 'LINKS\nsaved 0123456789abcdef Music receive aes offline "Pixel 9"',
        'LINK open 0123456789abcdef': 'OK Calling  Encrypted',
        'LINK forget 0123456789abcdef': 'ERR Unknown saved device',
        'MUTE APP "app-1" on': 'OK muted',
        'FADER-SET app "app-1" -18': 'OK set',
        'OUTPUT-MAKE "My Mix" playback': 'OK created',
    }

    async def engine(reader, writer):
        command = (await reader.readline()).decode().rstrip()
        writer.write((replies.pop(command,"ERR unexpected command")+"\n.\n").encode())
        await writer.drain()
        writer.close()

    async with await asyncio.start_server(engine,"127.0.0.1",0) as listener:
        async def connect(path):
            assert path.name == "control.sock"
            return await asyncio.open_connection(*listener.sockets[0].getsockname())
        settings = {"digest":hashlib.sha256(b"key").hexdigest()}
        with patch("asyncio.open_unix_connection",connect), patch.dict(os.environ, XDG_RUNTIME_DIR="/tmp"):
            async with TestClient(TestServer(server.application(settings))) as client:
                headers = {"Authorization":"Bearer key","Origin":"https://app.example"}
                pre = await client.options("/v1/mixer",headers=headers)
                assert "Authorization" in pre.headers["Access-Control-Allow-Headers"]
                assert "Access-Control-Allow-Credentials" not in pre.headers
                async def call(action, body=None, status=200):
                    response = await client.request("GET" if body is None else "POST",
                                                    "/v1/"+action, json=body, headers=headers)
                    assert response.status == status, await response.text()
                    return await response.json()
                assert (await call("mixer"))["channels"][0]["name"] == "Music"
                assert (await call("routing"))["nodes"][0]["sends"] == [-3]
                assert (await call("broadcast",{"name":"Desk"}))["code"] == "01234567"
                assert (await call("channels",{"name":"Desk"}))["channels"][0]["access"] == "route"
                await call("edit",dict(name="Desk",source="1.1",access="down"),409)
                assert (await call("devices"))["saved"][0]["device"] == "Pixel 9"
                await call("open",dict(id="0123456789abcdef"))
                await call("forget",dict(id="0123456789abcdef"),409)
                await call("open",dict(id="two words"),400)
                await call("mute",dict(scope="app",id="app-1",muted=True))
                await call("gain",dict(scope="app",id="app-1",db=-18))
                await call("create",dict(name="My Mix",type="playback"))
                await call("gain",dict(scope="app",id="app-1",db="NaN"),400)
                assert not replies


asyncio.run(roundtrip())
