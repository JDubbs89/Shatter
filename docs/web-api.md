# Shatter web management

The Linux daemon starts an optional HTTPS server as a separate process. It uses the existing private control socket. Audio processing stays in the mixer. The selected backend determines which commands are available. PipeWire provides the full mixer and device links.

## Set up access

Install Python 3.11 or later with aiohttp available to `/usr/bin/python3 -I`, plus the OpenSSL command line. On Fedora the packages are `python3-aiohttp` and `openssl`. CMake copies the portal to the build directory and installs it in `share/shatter/web`.

1. Start the updated daemon. In the TUI open **6 Settings → A**.
2. Press **L** for loopback only or **N** for all IPv4 interfaces. Choose LAN for the companion. Restrict TCP 8743 to trusted devices using your firewall. Keep this service off the public internet.
3. Set a username and confirm a password of 12–128 printable ASCII characters. The username accepts up to 48 characters without spaces.
4. Save the API key when it appears. **C** asks a compatible terminal to copy it using OSC 52. You can also select it manually. Remove line breaks if the key wraps. **Esc** hides the key.
5. Reopen **A** to see the URLs and certificate fingerprint. Open [the local portal](https://localhost:8743) or a listed LAN URL. The generated certificate is self-signed. Verify the SHA-256 fingerprint against the console before trusting it. Sign in with the username and password.

**K** rotates the key and keeps the password. **D** stops the server and revokes both credentials. Repeating **L** or **N** replaces both. Reconfiguration and daemon restarts end all portal sessions. Sessions expire after eight hours. One installation has one active API key with full mixer privileges. Anyone with the key can control audio and create or stop links.

Settings are separate from shows. The directory `$XDG_CONFIG_HOME/shatter/web` (default `~/.config/shatter/web`) holds a salted scrypt password hash, API key digest, certificate and private TLS key. Never distribute `private.pem`. The certificate covers localhost and IPv4 addresses found at creation. If those change, use a name or address covered by the certificate or install a replacement certificate and key while the daemon is stopped, then rotate the API key to update its certificate pin.

## Android

Use **Manage console** with the console hostname or IPv4 address and API key. The app checks the certificate against the pin in the key. The connection stays in memory. Reconnect after the app process exits. Disconnecting management leaves audio sessions running.

- **Send phone audio** starts an encrypted broadcast after Android grants capture permission. Shatter receives the exact invitation and code through the management connection.
- **Listen to** opens an encrypted console send and routes the selected named playback mix to it, replacing the mix selected before. Create a mix and route an app into it first. Speakers follows the desktop default.
- Quick links reuse one name per phone and direction, so the console keeps the channel's level and routes. Pairing them also creates a [saved device](../README.md#saved-devices) on both ends.
- **Saved on console** lists the console's saved devices. Connect one without a code, or forget it.
- Use **Refresh** to update channels and links. **Routes** changes sends and playback destinations. Stop the console link when done. Stopping phone playback alone can leave a console send open.

The phone and console still need LAN discovery and audio connectivity. Management credentials never replace the device-link pairing handshake.

## HTTP clients and MCP adapters

Use `Authorization: Bearer <key>` for every request. A client can trust a verified copy of `console.pem`. The key is reusable until rotation or revocation. Keep it out of URLs, source code and logs. An MCP adapter can call this JSON API. The server does not speak MCP directly.

For example, with the key supplied by a secret manager in `SHATTER_API_KEY`, this Python client lists channels and creates a mix.

```python
import json, os, ssl, urllib.request
from pathlib import Path

config = Path(os.environ.get("XDG_CONFIG_HOME") or Path.home()/".config")
ctx = ssl.create_default_context(cafile=str(config/"shatter/web/console.pem"))

def shatter(action, data=None):
    req = urllib.request.Request("https://localhost:8743/v1/" + action,
        data=None if data is None else json.dumps(data).encode(),
        headers={"Authorization": "Bearer " + os.environ["SHATTER_API_KEY"],
                 "Content-Type": "application/json"})
    with urllib.request.urlopen(req, context=ctx, timeout=6) as response:
        return json.load(response)

print(shatter("mixer")["channels"])
print(shatter("create", {"name":"Phone monitor", "type":"playback"}))
```

Cross-origin browser clients can use a bearer key with credentials omitted. The included portal uses a same-origin, HTTP-only secure session cookie. The login and logout endpoints require the portal header. No web endpoint issues credentials or accepts raw engine commands.

### Reads

All paths start with `/v1/`. Use GET without a body.

| Path | Response |
| --- | --- |
| `mixer` | Backend, ready state, show and channels with scope, id, name, db, muted, peak, rms and optional link kind. Zero gain has null db. Peak and RMS are linear amplitudes. |
| `routing` | Nodes with scope, id, name, kind, parent and target IDs. Input sends are dB values in the same order as targets. |
| `links`, `browse` | Message and lines. Discovery may need another read after a second. |
| `devices` | Sessions with name, kind, encrypted, phase, detail and device. Saved devices with id, name, kind, encrypted, online and device. Offers are open invitations for `receive`. |
| `health`, `status`, `inputs`, `outputs`, `faders`, `meters` | Console text as message and lines. |

### Changes

POST JSON objects up to 4096 bytes. Use IDs from the snapshots. Scope is one of `app`, `stream`, `capture` or `output`. App, playback stream and hardware input channels appear automatically. User-created channels are playback mixes, virtual microphones and link inputs.

| Path | JSON fields |
| --- | --- |
| `gain`, `adjust` | scope, id, db (absolute or relative respectively) |
| `mute` | scope, id, muted (boolean) |
| `rename` | scope (app or stream), id, name |
| `create`, `delete` | Create with name and type (playback or capture). Delete with id. |
| `route` | scope, id, target, enabled (boolean). Input to output, or named playback output to device. |
| `send`, `reset-send` | scope, id, target. For send include a relative db adjustment. |
| `capture`, `capture-gain`, `capture-send` | Selected source id, db or enabled respectively |
| `broadcast`, `peer` | name and optional encrypted (defaults to true). Open invitations return an eight-digit code string and ID suffix. |
| `receive` | offer from browse, code string including leading zeros |
| `open`, `forget` | id of a saved device from `devices`. Open connects without a code. Forget removes its key and ends its session. |
| `stop` | name of link to stop |
| `channels` | name of peer. Returns status and channels with side, source, name, access, db and muted. |
| `share` | name, local source, access (off, route or edit) |
| `edit` | name, remote source including revision, access (up, down, mute or unmute). The owner enforces the current grant. |
| `load`, `save` | name of show |
| `profile-start`, `profile-stop` | Empty object |

Successful commands return a message. Errors include invalid requests (400), failed authentication (401), rejected engine operations (409), and unavailable engine (503). Avoid retrying a relative change automatically after a timeout. Read the current state first.
