"""Linux Shatter management process. Only typed, allowlisted operations reach IPC."""
import asyncio
import base64
import fcntl
import hashlib
import hmac
import json
import math
import os
from pathlib import Path
import re
import secrets
import shlex
import socket
import ssl
import struct
import subprocess
import sys
import tempfile
import time

from aiohttp import web

ROOT = Path(__file__).parent
CONFIG = Path(os.environ.get("XDG_CONFIG_HOME") or Path.home()/".config") / "shatter/web"
ACCESS = CONFIG / "access.json"
PORT = 8743


def password_hash(password, salt):
    return hashlib.scrypt(password.encode(), salt=bytes.fromhex(salt),
                          n=2**17, r=8, p=1, maxmem=256*1024*1024).hex()


def addresses():
    result = ["127.0.0.1"]
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        try:
            interfaces = socket.if_nameindex()
        except OSError:
            return result
        for _, name in interfaces:
            try:
                # Linux SIOCGIFADDR returns the IPv4 address in ifr_addr.
                info = fcntl.ioctl(sock, 0x8915, struct.pack("256s", name.encode()))
                ip = socket.inet_ntoa(info[20:24])
                if ip not in result:
                    result.append(ip)
            except OSError:
                continue
    return result


def credentials(mode):
    CONFIG.mkdir(parents=True, exist_ok=True, mode=0o700)
    CONFIG.chmod(0o700)
    cert, key = CONFIG/"console.pem", CONFIG/"private.pem"
    if mode in ("resume", "rotate"):
        settings = json.loads(ACCESS.read_text())
        token = ""
    else:
        user, password = sys.stdin.read().split(" ", 1)
        salt = secrets.token_hex(16)
        settings = dict(mode=mode, username=user, salt=salt, password=password_hash(password, salt))
    if mode != "resume":
        if not (cert.exists() and key.exists()):
            subprocess.run(["/usr/bin/openssl", "req", "-x509", "-newkey", "ec",
                            "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes",
                            "-keyout", key, "-out", cert, "-days", "3650",
                            "-subj", "/CN=Shatter", "-addext",
                            "subjectAltName=DNS:localhost" + "".join(",IP:" + ip for ip in addresses())],
                           check=True, capture_output=True)
        der = ssl.PEM_cert_to_DER_cert(cert.read_text())
        pin = base64.urlsafe_b64encode(hashlib.sha256(der).digest()).decode().rstrip("=")
        token = pin + "." + secrets.token_urlsafe(24)
        settings["digest"] = hashlib.sha256(token.encode()).hexdigest()
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(cert, key)
    return settings, token, context, hashlib.sha256(ssl.PEM_cert_to_DER_cert(cert.read_text())).hexdigest()


class Rejected(Exception):
    pass


async def control(command):
    data = command.encode()
    if len(data) > 509 or any(c < 32 or c == 127 for c in data):
        raise ValueError("Invalid command length or character")
    async with asyncio.timeout(4):
        reader, writer = await asyncio.open_unix_connection(
            Path(os.environ["XDG_RUNTIME_DIR"])/"shatter/control.sock")
        try:
            writer.write(data + b"\n")
            await writer.drain()
            reply = bytearray()
            while chunk := await reader.read(8192):
                reply.extend(chunk)
                if len(reply) > 1048576:
                    raise OSError("Response too large")
        finally:
            writer.close()
    if not reply.endswith(b".\n"):
        raise OSError("Incomplete response")
    text = reply[:-2].decode(errors="replace").rstrip("\n")
    if text.startswith("ERR "):
        raise Rejected(text[4:])
    return text.removeprefix("OK ")


def command(action, body):
    def field(k, choices=None):
        s = body.get(k)
        if not isinstance(s, str) or not s.strip() or (choices and s not in choices):
            raise ValueError("Invalid " + k)
        return s

    def quoted(k):
        return json.dumps(field(k), ensure_ascii=False)

    def word(k):
        s = field(k)
        if re.search(r"\s", s):
            raise ValueError("Expected one " + k)
        return s

    def flag(k):
        if type(body.get(k)) is not bool:
            raise ValueError("Expected boolean " + k)
        return body[k]

    def db():
        n = body.get("db")
        if type(n) not in (float, int) or not -200 <= n <= 200:
            raise ValueError("Invalid dB")
        return str(n)

    if action in ("gain", "adjust", "mute", "rename", "route", "send", "reset-send"):
        scope = field("scope", ("app", "stream", "capture", "output"))
        target = quoted("id")
        if action in ("gain", "adjust"):
            op = "FADER-SET" if action == "gain" else "FADER-INC"
            return f"{op} {scope} {target} {db()}"
        if action == "mute":
            return f"MUTE {scope.upper()} {target} " + ("on" if flag("muted") else "off")
        if action == "rename":
            return f"RENAME {scope.upper()} {target} " + quoted("name")
        dest = quoted("target")
        if action == "route":
            op = "ASSIGN" if flag("enabled") else "UNASSIGN"
            prefix = {"app":"APP-OUTPUT", "output":"OUTPUT-DEVICE"}.get(scope, "INPUT-OUTPUT")
            source = scope + " " if prefix == "INPUT-OUTPUT" else ""
            return f"{prefix}-{op} {source}{target} {dest}"
        args = f"{scope} {target} {dest}"
        return "SEND-RESET " + args if action == "reset-send" else f"SEND-INC {args} {db()}"
    if action == "create":
        return "OUTPUT-MAKE " + quoted("name") + " " + field("type", ("playback", "capture"))
    if action == "delete":
        return "OUTPUT-DELETE " + quoted("id")
    if action in ("load", "save"):
        return "CONFIG-" + action.upper() + " " + quoted("name")
    if action in ("profile-start", "profile-stop"):
        return action.upper()
    if action == "capture-gain":
        return "CAPTURE-GAIN " + db()
    if action == "capture-send":
        return "CAPTURE-SEND " + ("on" if flag("enabled") else "off")
    if action == "capture":
        return "CAPTURE-SOURCE " + field("id")
    if action == "receive":
        return "LINK receive " + word("offer") + " " + word("code")
    if action in ("open", "forget"):
        return "LINK " + action + " " + word("id")
    if action in ("stop", "channels", "peer", "broadcast", "share", "edit"):
        op = "send" if action == "broadcast" else action
        result = "LINK " + op + " " + word("name")
        if action in ("peer", "broadcast"):
            if "encrypted" not in body or flag("encrypted"):
                result += " --encrypt"
        if action in ("share", "edit"):
            result += " " + word("source") + " " + word("access")
        return result
    raise ValueError("Unknown action")


def mixer(text):
    lines = text.splitlines()
    _, backend, ready, count, show = shlex.split(lines[0])
    rows = []
    for line in lines[1:1+int(count)]:
        scope, uid, name, gain, mute, peak, rms = shlex.split(line)
        db = 20 * math.log10(float(gain)) if float(gain) > 0 else None
        rows.append(dict(scope=scope, id=uid, name=name, db=db, muted=mute=="1",
                         peak=float(peak), rms=float(rms)))
    for line in lines[1+int(count):]:
        _, index, kind = shlex.split(line)
        rows[int(index)]["link"] = kind
    return dict(backend=backend, ready=ready=="1", show=show, channels=rows)


def routing(text):
    rows = []
    for line in text.splitlines()[1:]:
        scope, uid, name, kind, parent, count, *edges = shlex.split(line)
        rows.append(dict(scope=scope, id=uid, name=name, kind=kind, parent=parent,
                         targets=edges[:int(count)], sends=list(map(float, edges[int(count):]))))
    return rows


def devices(text):
    header, *lines = text.splitlines()
    if header != "LINKS":
        raise ValueError("Unexpected devices reply")
    result = dict(sessions=[], saved=[], offers=[])
    for line in lines:
        row, *fields = shlex.split(line)
        if row == "session":
            name, kind, mode, phase, detail, device = fields
            result["sessions"].append(dict(name=name, kind=kind, encrypted=mode=="aes",
                                           phase=phase, detail=detail, device=device))
        elif row == "saved":
            uid, name, kind, mode, presence, device = fields
            result["saved"].append(dict(id=uid, name=name, kind=kind, encrypted=mode=="aes",
                                        online=presence=="online", device=device))
        elif row == "offer":
            result["offers"].append(fields[0])
    return result


async def api(request):
    action = request.match_info["action"]
    if request.method == "GET":
        if action == "mixer":
            return mixer(await control("MIXER"))
        if action == "routing":
            return dict(nodes=routing(await control("ROUTING-LEVELS")))
        if action == "devices":
            return devices(await control("LINK overview"))
        queries = {"inputs":"LIST-IN", "outputs":"LIST-OUT", "faders":"FADER-STATUS",
                   "meters":"METERS", "health":"HEALTH", "status":"STATUS", "links":"LINK list", "browse":"LINK browse"}
        if action not in queries:
            raise ValueError("Unknown query")
        text = await control(queries[action])
        return dict(message=text, lines=text.splitlines())
    if request.content_type != "application/json":
        raise ValueError("Expected application/json")
    body = json.loads(await request.read())
    if not isinstance(body, dict):
        raise ValueError("Expected JSON object")
    reply = await control(command(action, body))
    result = dict(message=reply)
    if action in ("broadcast", "peer"):
        match = re.search(r"Code (\d{8})  ID ([a-f0-9]{6})", reply)
        if match:
            result.update(code=match[1], suffix=match[2])
    if action == "channels":
        header, *lines = reply.splitlines()
        result.update(status=header, channels=[])
        for line in lines:
            side, source, access, db, mute, name = shlex.split(line)
            result["channels"].append(dict(side=side, source=source, access=access,
                                           db=int(db), muted=mute=="1", name=name))
    return result


def application(settings):
    sessions = {}
    next_attempt = 0

    def browser(request):
        return (request.headers.get("X-Shatter") == "portal" and
                request.headers.get("Origin", "https://" + request.host) == "https://" + request.host)

    async def login(request):
        nonlocal next_attempt
        if not browser(request) or request.content_type != "application/json":
            raise web.HTTPForbidden()
        try:
            data = json.loads(await request.read())
            if not isinstance(data, dict) or type(data.get("password")) is not str:
                raise ValueError()
            now = time.monotonic()
            if now < next_attempt:
                return web.json_response({"error":"Wait a moment and retry"}, status=429)
            next_attempt = now + 1
            value = await asyncio.to_thread(password_hash, data["password"], settings["salt"])
        except (ValueError, RecursionError):
            raise web.HTTPBadRequest()
        if not hmac.compare_digest(value, settings["password"]) or data.get("username") != settings["username"]:
            return web.json_response({"error":"Invalid credentials"}, status=401)
        if len(sessions) >= 32:
            del sessions[next(iter(sessions))]
        sid = secrets.token_urlsafe(32)
        sessions[sid] = now + 8*3600
        response = web.json_response({"ok":True})
        response.set_cookie("__Host-shatter", sid, secure=True, httponly=True, samesite="Strict", path="/")
        return response

    async def logout(request):
        if not browser(request):
            raise web.HTTPForbidden()
        sessions.pop(request.cookies.get("__Host-shatter"), None)
        response = web.json_response({"ok":True})
        response.set_cookie("__Host-shatter", "", secure=True, httponly=True, path="/", max_age=0)
        return response

    async def asset(request):
        return web.FileResponse(ROOT/(request.path[1:] or "index.html"))

    async def handle(request):
        auth = request.headers.get("Authorization", "")
        valid_session = browser(request) and sessions.get(request.cookies.get("__Host-shatter"), 0) > time.monotonic()
        if not valid_session and (not auth.startswith("Bearer ") or not hmac.compare_digest(
                hashlib.sha256(auth[7:].encode()).hexdigest(), settings["digest"])):
            return web.json_response({"error":"Invalid API key"}, status=401)
        try:
            return web.json_response(await api(request))
        except Rejected as e:
            return web.json_response({"error":str(e)}, status=409)
        except (ValueError, RecursionError, IndexError):
            return web.json_response({"error":"Invalid request or response"}, status=400)
        except OSError:
            return web.json_response({"error":"Console unavailable"}, status=503)

    async def preflight(request):
        return web.Response(status=204)

    async def headers(request, response):
        # Cross-origin apps must supply their own key. Never allow credentialed
        # cross-origin reads, portal headers or cross-origin login/logout.
        if request.path.startswith("/v1/") and (request.method == "OPTIONS" or "Authorization" in request.headers):
            response.headers.update({"Access-Control-Allow-Origin":"*",
                "Access-Control-Allow-Methods":"GET, POST", "Access-Control-Allow-Headers":"Authorization, Content-Type"})

        response.headers.update({"Cache-Control":"no-store", "X-Content-Type-Options":"nosniff",
            "Content-Security-Policy":"default-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'"})

    app = web.Application(client_max_size=4096)
    app.on_response_prepare.append(headers)
    for path in ("/", "/app.js", "/style.css"):
        app.router.add_get(path, asset)
    app.router.add_post("/login", login)
    app.router.add_post("/logout", logout)
    app.router.add_options("/v1/{action}", preflight)
    for method in ("GET", "POST"):
        app.router.add_route(method, "/v1/{action}", handle)
    return app


async def serve(mode, parent):
    os.umask(0o077)
    settings, token, context, fingerprint = credentials(mode)
    runner = web.AppRunner(application(settings), access_log=None)
    await runner.setup()
    lan = settings["mode"] == "lan"
    site = web.TCPSite(runner, "0.0.0.0" if lan else "127.0.0.1", PORT, ssl_context=context)
    await site.start()
    if token:
        with tempfile.NamedTemporaryFile(dir=CONFIG, delete=False, mode="w") as tmp:
            json.dump(settings, tmp)
        os.replace(tmp.name, ACCESS)
    hosts = addresses()[1:5] if lan else []
    print("OK", "LAN" if lan else "Local", token or "-", fingerprint, *hosts, flush=True)
    sys.stdout.close()
    while os.getppid() == parent:
        await asyncio.sleep(1)
    await runner.cleanup()


if __name__ == "__main__":
    try:
        asyncio.run(serve(sys.argv[1], os.getppid()))
    except Exception:
        if not sys.stdout.closed:
            print("ERR Cannot start HTTPS on 8743. Check port and TLS files.", flush=True)
        raise
