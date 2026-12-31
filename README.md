# Shatter

A single-user desktop mixer daemon for persistent application and device routing. The Linux release includes PipeWire mixing and PulseAudio playback routing; Shatter detects which server is available and prefers native PipeWire. The Windows release includes WASAPI playback discovery.

Shatter restarts its daemon automatically after a stable audio-server change, including a server restarting. Audio is briefly interrupted during the transition. Saved shows are restored where the selected backend supports them; PulseAudio routing assignments are not persisted. You do not need to select a backend or rebuild Shatter. If no supported server is available, leave the daemon running and it will detect the server when it returns. `shatter status` shows the selected backend.

## Project status

This repository is an early prototype. Shatter groups PipeWire playback streams into per-application channels and provides per-stream and per-channel gain and mute controls. App channels can be sent to named output channels, including the built-in `speakers` output, which follows the default playback sink. You can create additional outputs, route them to multiple playback sinks, and control each output's gain and mute independently. Every available PipeWire capture source automatically gets its own input channel with independent gain, mute, meter, and sends.

## Web portal and API

On Linux, open **6 Settings → A** to enable HTTPS on port 8743. Choose local access or LAN for Android. Set your portal username and password, then copy the one-time API key for the companion or an HTTP integration. Web access starts disabled and requires Python 3.11+, aiohttp and the OpenSSL command line.

See [web management and API reference](docs/web-api.md) for certificate verification, quick links and endpoint examples.

## Architecture and domain

- [`CONTEXT.md`](CONTEXT.md) defines the domain vocabulary.
- [`docs/adr/0001-realtime-mixer-and-failure-fallback.md`](docs/adr/0001-realtime-mixer-and-failure-fallback.md) records the realtime engine direction and the crash-fallback gate.
- [`docs/architecture/module-map.md`](docs/architecture/module-map.md) explains the source layout and module boundaries.
- [`PipeWire Mixer Backend Design Spec.md`](PipeWire%20Mixer%20Backend%20Design%20Spec.md) contains the broader feature and technology design.

## Build

The Linux build requires CMake, a C++20 compiler, pkg-config, and PipeWire, PulseAudio and OpenSSL 3 development headers. On Fedora, install the headers with `sudo dnf install pipewire-devel pulseaudio-libs-devel openssl-devel`.

```sh
cmake -S . -B build
cmake --build build
```

Tests are enabled by default. The Linux integration tests require PipeWire, pipewire-pulse, PulseAudio test tools, and WirePlumber
0.5.0 or newer. Check your version with `wireplumber --version`; upgrade if it is
older, or pass `-DBUILD_TESTING=OFF` to build without tests.

Select the target platform with `SHATTER_PLATFORM` (`AUTO`, `LINUX`, or `WINDOWS`). All of that platform's supported audio backends are compiled into the executable. Windows builds do not require Linux audio libraries.

```powershell
cmake -S . -B build -DBUILD_TESTING=OFF -DSHATTER_PLATFORM=WINDOWS `
  -DCMAKE_INSTALL_PREFIX="$env:LOCALAPPDATA/Programs/Shatter"
cmake --build build --config Release
```

Linux release archives require the client runtime libraries (`libpipewire-0.3` and `libpulse`), OpenSSL libcrypto and a supported running audio server for audio functionality. There is no `SHATTER_AUDIO_BACKEND` build selection.

If CMake reports a missing include directory under a deleted temporary SDK, reconfigure with the same command. Shatter refreshes cached PipeWire and PulseAudio discovery when those paths disappear.

### Build a Windows MSI installer

Use Windows with Visual Studio's C++ build tools, CMake 3.30 or newer, and .NET SDK 9 or newer. Install WiX 4, then build the installer from PowerShell:

```powershell
dotnet tool install --global wix --version 4.0.6 --allow-roll-forward
wix extension add --global WixToolset.UI.wixext/4.0.6
cmake -S . -B build -A x64 -DBUILD_TESTING=OFF
cmake --build build --config Release --target msi
```

The installer is written to `build/shatter-0.1.0-windows-*.msi`. MSI packaging uses CPack's [WiX generator](https://cmake.org/cmake/help/latest/cpack_gen/wix.html). To build the executable with an older CMake, pass `-DSHATTER_BUILD_MSI=OFF`.

Open the MSI to install Shatter for all users; Windows requests administrator permission. Select **Start Shatter when users sign in** if you want automatic startup. It is off by default on a fresh installation. Startup runs in each user's desktop session, so Shatter can access that user's audio devices and settings. Uninstalling removes the startup entry.

The MSI installs under `Program Files/Shatter`, includes the Visual C++ runtime, and adds its `bin` directory to the system PATH. Open a new terminal after installation to run `shatter help`. Stop Shatter with `shatter stop` before upgrading or removing it through Windows Installed apps.

Running an installer again preserves the existing install location and startup choice unless you explicitly change them. A rebuilt installer for the same version replaces the existing installation; a newer version upgrades it. Both keep one installed Shatter entry and one PATH entry. Installing an older version is blocked. Your saved shows and settings are preserved.

For an unattended installation, run `msiexec /i <installer.msi> /qn /norestart` from an administrator terminal. Add `ADDLOCAL=ALL` to enable automatic startup. You can choose a different location with `INSTALL_ROOT="C:\Tools\Shatter"`. To change an existing installation, run `msiexec /i <installer.msi> ADDLOCAL=ShatterAutostart /qn` to enable startup or use `REMOVE=ShatterAutostart` to disable it.

The Windows backend lists active playback sessions and endpoints. App routing and custom mixing remain outside its implemented capabilities.

### Publish a GitHub release

The [release workflow](.github/workflows/build-release.yml) builds and tests two platform releases:

| Platform | Included backends | Release assets |
| --- | --- | --- |
| Linux x64 | PipeWire, PulseAudio | `.tar.gz` |
| Windows x64 | WASAPI discovery | `.zip` and `.msi` |

Push a version tag such as `v0.1.1` to publish a release. The tag supplies the package version. Tags with a suffix such as `v0.1.1-rc.1` create a prerelease. Publication waits for both platforms' builds and tests, including the Windows MSI repeated-install, upgrade, startup, and uninstall checks. Pull requests, pushes to `main`, and manual runs on branches produce downloadable workflow artifacts without publishing a release. To retry a release manually, select its tag when running the workflow.

Extract the Linux archive to your preferred prefix and add its `bin` directory to PATH. Archives do not configure automatic startup during extraction; use the included startup helper described below.

## Install the local command

Run the build-install script to select the platform, build its audio adapters, and install `shatter`:

```sh
sh build-install.sh --platform linux
```

`--platform` accepts `auto`, `linux`, or `windows`. `auto` uses the native platform. The platform must match the native toolchain; this script does not cross-compile.

For a Windows build from a Windows shell with CMake available:

```sh
sh build-install.sh --platform windows
```

The Windows install prefix defaults to `%LOCALAPPDATA%/Programs/Shatter`. Set `SHATTER_INSTALL_PREFIX` to choose a different location. Linux installs to `~/.local` by default.

### Choose automatic startup on Linux

Pass `--startup enable` to configure a systemd user service for your next sign-in:

```sh
sh build-install.sh --platform linux --startup enable
```

Use `--startup disable` to stop and remove that service. The default, `--startup skip`, leaves your startup settings unchanged. Startup configuration requires a running systemd user session. If you call `install.sh` directly, set `SHATTER_STARTUP=enable`, `disable`, or `skip` instead.

After extracting a Linux release archive, configure startup using its helper and the absolute path to the extracted executable:

```sh
sh "$HOME/.local/share/shatter/configure-startup.sh" enable "$HOME/.local/bin/shatter"
```

Replace `enable` with `disable` to remove startup before moving or deleting the extracted files. To start the service immediately, first run `shatter stop`, then `systemctl --user start shatter.service`. See the [systemd startup guide](packaging/systemd/README.md) for service commands.

### Bluetooth playback on Linux

The default per-user Linux installer enables Shatter’s playback policy on WirePlumber 0.5. **This disables HFP/HSP microphones and call audio for all classic Bluetooth headsets in your desktop session**, including when Shatter is stopped. Use a separate microphone for calls. LE Audio and wired devices remain available. To leave Bluetooth settings alone during installation, run `SHATTER_BLUETOOTH=skip sh build-install.sh`.

To enable the policy from a checkout without rebuilding, run the following commands. The restart briefly interrupts audio. Reconnect the headset afterward.

```sh
sh packaging/wireplumber/configure-bluetooth.sh enable
systemctl --user restart wireplumber
```

In the Linux TUI, press **5** for **Settings**, choose **Low latency** or **High quality** with the arrow keys and press **Enter** to save. **R** refreshes the current preference. This uses `wpctl` and requires WirePlumber with `bluetooth.profile-preference`. It applies to all Bluetooth playback devices for this user and persists across reconnects. The checkmark shows the preference, not a measured delay. Changing profiles can briefly interrupt playback. If upgrading the original quality-only hook, restart WirePlumber once after installing the update.

Low latency requests PipeWire’s automatic latency profile. If only individual profiles are available, Shatter favors aptX LL, Opus G or FastStream, then LE Audio and other playback codecs. A headset with only one profile may sound the same in both modes. Neither mode enables classic headset microphones.

On connection, WirePlumber checks the device’s advertised playback profiles before restoring a previously saved profile. High quality is the default and prefers automatic quality selection where supported. For individual profiles it favors LDAC at HQ, then aptX HD or LC3plus, and uses PipeWire priority within each tier. Basic SBC remains available for devices that need it. A fixed LDAC HQ bitrate can cause dropouts on a weak link. This policy does not change the desktop default output or Shatter sends.

To restore normal profile selection, run the same commands with `disable` in place of `enable`. Use `SHATTER_BLUETOOTH=skip` for subsequent installs to keep it disabled. Custom install prefixes and staged CMake installs bundle the helper under `share/shatter/wireplumber/` without applying it automatically. The helper uses the user’s XDG config and data directories and leaves locally edited files alone.

### PulseAudio playback routing prototype

Shatter selects PulseAudio when a PulseAudio-compatible server is reachable and native PipeWire is unavailable. Use `shatter list in` and `shatter list out`, then route active streams with `shatter assign app <application-name-or-binary> <sink-name-or-description>`. `shatter unassign app <application-name-or-binary> <sink>` returns matching active streams to the default sink.

This prototype only routes playback streams. App assignments cover streams created while Shatter is running, but they are not persisted across restarts. Saved shows, capture routing, custom mixer outputs, gain, mute, sends, stream rename, and profiling remain unsupported. The PipeWire backend remains the full-featured Linux implementation.

## Interactive mixer

Run `shatter` in a terminal to open the live mixer. Press **S** to start the engine if it is offline. Closing the interface leaves the engine running. Use `shatter help` for the command list. Running without a command also prints help when input or output is redirected.

| Keys | Action |
| --- | --- |
| 1–6 or Tab | Switch between Mixer, Inputs, Outputs, Devices, Health and Settings. Other platforms have no Devices or Settings tab. |
| L (Linux) | Open Devices from Inputs, or send to a device from Outputs |
| Up / Down or J / K | Select a channel or scroll |
| Page Up / Page Down, Home / End | Move through long lists |
| Left / Right or − / + | Adjust the selected fader by 1 dB |
| M / 0 | Toggle mute / reset gain to 0 dB |
| Enter or R | Open the selected channel’s routes |
| Left / Right or − / + on a checked send | Adjust that send by 1 dB. Press 0 to reset it to 0 dB |
| Space or Enter in a route list | Toggle the selected send or destination immediately |
| Esc | Return to the channel list or cancel a prompt |
| N | Create an output. Tab switches between playback and virtual microphone |
| E | Rename an app or playback stream |
| X | Delete a named output after confirming with Y |
| V | Switch between editable routes and detailed tables on Inputs or Outputs |
| ? | Show or hide shortcuts |
| Q | Close the interface |

To route a browser to Bluetooth headphones, press **N**, name a playback output and press **Enter**. The Outputs view selects it. Press **Enter** again to open its routes. Select the headphones and press **Space**, then select the browser under **Apps** and press **Space**. To hear the browser only on the headphones, open the browser in Inputs and turn off its send to `speakers`.

To turn down a browser in a recording mix while keeping your headphones at the same volume, select the browser in Mixer, press **Enter**, highlight the recording output and press **Left**. Use **Space** to enable the send first if it is unchecked. You can also adjust the same level from the output’s row for that app. App, stream and capture sends are post-fader. Each enabled send’s level is saved with the show. Shatter reads older shows with sends at 0 dB and writes version 7 shows, which older builds cannot read.

A checked row is a direct route. A stream marked `via` also plays through its parent app. Enabling both paths to the same output adds the signal twice. Rows marked `[-]` follow the system default or await reconnection. Use **Esc** to leave the checklist. Changes take effect as you make them.

The peak bar in Mixer and wide `shatter meters` tables has a fixed **−18 dBFS** target. The vertical line stays visible in silence. Filled cells use `%` up to the target and `#` above it. Dots show unused range. The marker is a staging reference, and the numeric peak turns red at 0 dBFS in Mixer. Channel meters show the signal before the per-output send level. Check the output meter for the combined result.

The Mixer reads the latest 100 ms peak and RMS windows from the PipeWire engine. Gain is in dB and levels are in dBFS. Narrow windows hide the level bar and RMS column first. The other views refresh twice per second. The PulseAudio and WASAPI prototypes support inspection through Inputs, Outputs and Health.

## Device links

Open **4 Devices** to connect phones, PCs and other consoles. The tab has three sections:

- **Open** lists current sessions with their pairing code or connection state.
- **Saved devices** lists everything you have paired before, and whether it is online.
- **Nearby, needs a code** lists devices that are sharing now and are new to this console.

Every pairing is saved on both ends. The code is needed once.

- In **Inputs**, select a device link and press **Enter** to edit its sends and levels.
- In **Outputs**, select a device send and press **Enter** to choose the apps, streams and inputs that feed it. Press **Space** to turn each one on or off. The send has its own fader, mute and meter, so it needs no separate mix. To send an existing playback mix as well, open that mix and check the send under its destinations.

The TUI marks incoming playback with cyan `[PLAY]` and outgoing destinations with amber `[SEND]`. Magenta `[P2P IN]` marks a channel shared by a console peer and `[P2P OUT]` marks one you share with it. The Devices tab lists the session itself as `[P2P]`.

The Linux console requires the PipeWire VBAN send module. Give each channel a unique name of 1–15 ASCII letters, digits, underscores or hyphens without a leading hyphen.

| Key in Devices | Action |
| --- | --- |
| **Enter** | Connect a saved device, pair a nearby one with its eight digits, or open the routes or shared channels of a connected one. |
| **S** | Send audio to a device. The channel appears in Outputs and its code is shown until the device joins. |
| **P** | Pair with another console. Only the initiating console generates the code. |
| **X** | Stop the selected session, or forget the selected saved device after confirming with Y. |

### Saved devices

Pairing gives both ends a shared key for that channel. Select a saved device and press **Enter** to connect again without a code, from either end. The console answers calls from saved devices whenever its engine is running. The Android app answers while it is open on screen and idle. A call ends after two minutes without an answer.

A reopened channel keeps its name, direction and encryption mode, so its routes, levels and mutes apply again. Channels you shared with a console peer are shared again with the same access.

If the network drops for more than six seconds, both ends try to reconnect for two minutes. Stopping either end ends the session on both. If you stop a session before it connects, calls from that device are ignored for about two minutes so that it does not reopen at once.

Forgetting a device removes its key from this end only, which is enough to prevent it from connecting. The console keeps up to 32 saved channels in `~/.config/shatter/saved-devices`, readable only by your user. **Anyone who can read that file can connect as your device**, so keep it out of shared backups.

**Optional encryption** is off by default. When starting a send or peer link, press **Tab** in the channel name prompt to toggle encryption. The sender or initiating peer sets the mode for the whole session. Receivers see **AES** in the browser and **Encrypted link** before entering the code. An encrypted peer uses separate keys in each direction. Changing modes requires a new invitation and code.

A broadcast closes after one subscriber pairs, two minutes pass or five distinct invalid requests arrive. The sender displays a code while the invitation is open. Check that both devices show **Connected**. A receiver gets a playback channel in Mixer and Inputs.

### Share channels with another console

Pairing two consoles shares nothing by itself. The sharing screen opens after you start or join a peer link and shows the code until the other console pairs. Reopen it from **4 Devices** with **Enter**. Each console chooses its own shared channels, up to eight per peer, from its apps, playback streams, capture devices and outputs.

Select one of your channels and press **Space** to step through its access:

| Access | What the peer can do |
| --- | --- |
| **Private** | Nothing. The channel name is not sent. This is the default. |
| **Listen** | Hear the channel and route it on its own console. |
| **Edit** | Also change the gain and mute of your channel, for everyone who hears it. |

Channels the peer shares are listed first, marked `[P2P IN]`. They also appear in Mixer and Inputs as `Peer / Channel`, unrouted until you send them somewhere. On a channel with **Edit** access, use **+/−** and **M** in the sharing screen to change the owner's gain and mute. The fader in your own Mixer only affects what you hear. Access can be changed or withdrawn at any time. Access to apps, capture devices and outputs is restored when the saved peer reconnects. Access to a single playback stream ends with the session.

Imported channels are never offered back to a peer directly. **Keep them out of an output you share with that peer** to avoid feedback.

### Console commands

On the initiator, run `shatter link peer Bridge` to pair two consoles or `shatter link send Bridge` for one-way audio. Append `--encrypt` to either command for encrypted audio, for example `shatter link peer Bridge --encrypt`. On the receiving console run `shatter link browse`, then `shatter link receive <offer>` using the full `Name@…` identifier from the list. The identifier uses `@E` for an encrypted send, `@R` for an encrypted peer, `@S` for a plain send and `@Q` for a plain peer. Check the mode and the last six characters of the ID against the sender before entering the code. Use the TUI for masked code entry.

Once two consoles are paired, list the channels on either one and share by the source shown in the second column. The peer's channels have a token instead, which `link edit` accepts if access is `edit`.

```sh
shatter link channels Bridge
shatter link share Bridge app:app-85c201796cb49530 edit
shatter link edit Bridge 3.4 down
```

For a one-way send, check `shatter link list` on the sending console for **Destination ready** and **Paired**. To send a browser to Bridge, replace Browser with the app name from `shatter list in`.

```sh
shatter assign app Browser Bridge
```

To send an existing playback mix instead, run `shatter assign output <mix> vban.Bridge`. The output named after the send stays when the link stops and reconnects to the next session with that name. If another output with that name already plays elsewhere, Shatter leaves it alone and you assign a mix yourself.

Stop with `shatter link stop Bridge`. Shows retain levels and assignments by channel name. Check these before reusing a name. A console supports 16 open links.

`shatter link saved` lists saved devices and whether they are online. Connect with `shatter link open <device>` and remove one with `shatter link forget <device>`, using the device name, channel name or listed ID. For example, run `shatter link open "Pixel 9"`.

### Delay and lost packets

A receiver asks again for packets that do not arrive and puts late ones back in order. If a packet cannot be recovered in time, a short blend hides the gap. Playback speed is adjusted by at most 0.3% to match the sending device's clock, so the two do not drift apart.

The buffer adjusts itself. On a steady network it adds about 10 to 20 ms. After an interruption it grows enough to cover another one like it, and shrinks again after about 15 seconds without one. The Devices tab shows the current buffer for incoming audio next to **Connected**. `shatter link list` also shows how many packets were recovered and lost.

If the buffer stays large, the network is delivering audio in bursts. Use 5 GHz Wi-Fi, move closer to the access point or connect the computer by cable. On Android 14 and later, the system only prevents Wi-Fi power saving while Shatter Link is on screen. Bluetooth headphones add their own delay, often more than 100 ms. **6 Settings** offers a low latency mode for them.

Update both ends for the best result. Version 0.4 of the Android app still connects but cannot resend lost packets.

### Network and privacy

Discovery uses IPv4 broadcast UDP 46980. Pairing and media use dynamic unicast UDP ports. Both devices need local network access on the same broadcast domain with client isolation disabled. No mixer control service is exposed. Announcements and presence queries are broadcast. Raw VBAN clients cannot subscribe.

Use a trusted private network. Plain mode authenticates audio without hiding it. Both modes use ephemeral P-256 key agreement for every session, and encrypted mode adds AES-256-GCM for each audio packet. A passive listener cannot recover the code or the saved key. An active attacker on the network during the first pairing could guess the short code and obtain the saved key, so pair on a network you trust. It never falls back to plain mode. **Both ends need this version.** Older consoles and companion apps cannot connect to it. Channel names, device names, mode, timing and device addresses remain visible on the network, also in encrypted mode. Presence queries carry one-time tags that only a saved device can recognize. The pairing protocol has not been independently audited. Receivers check the registered address, port, packet authentication tag and counter. Linux and Windows also check the observed LAN MAC at pairing and periodically during playback. Mobile companions use endpoint and session checks without the hardware address. A changed address or lost heartbeat starts a new session, using the saved key.

### Phone or PC companion

Start sharing on the device whose playback you want. Browse on the receiving device and enter the displayed code. On Android or iOS, enable **Encrypt outgoing audio** before sharing to encrypt the outgoing stream. Save the channel settings on iOS before starting ReplayKit. For simultaneous phone audio and a return mix, pair two separate channels, one initiated on each device.

- **Android 10+** — Run `sh companions/android/build-debug.sh` with Linux, JDK 17+, Android SDK platform 35 or 36, build tools 36.0.0 and NDK 27.1.12297006. The script uses `ANDROID_HOME` or `~/Android/Sdk` and builds `build/android/ShatterLink-debug.apk` for arm64 and x86_64. **Saved** lists paired devices and whether they are online. Tap a channel to connect without a code, or **Share and listen** for both directions. Android still asks for permission to capture each time you send. To pair a new device, choose **Send**, **Listen**, or **Both**. In Listen or Both, tap **Scan local network**, select a channel by its name and short ID, and enter the sender’s eight digits. In Send or Both, name your outgoing channel and tap the start button. The session view displays the code for the receiving console. Approve playback capture through Android's projection prompt. Only eligible playback is captured. The session view shows a peak meter for each direction. **Mute this phone while sending** is on by default in Send. It silences the phone's media volume and Shatter still receives full level. The volume keys unmute it, and stopping restores the volume. If a phone also silences the captured audio, the app unmutes it and says so. The option is unavailable in Both because it would silence the incoming mix. The companion excludes its own playback and never selects a microphone. Stop from the app or foreground notification.
- **Windows** — Build Shatter on Windows 10 or later. Run `shatter link send Phone` to share default WASAPI playback. To listen, use `shatter link browse` and `shatter link receive <offer>`. Stop with **Ctrl+C**. Loopback includes playback on the default device. The Windows companion does not save devices, so each new session needs a code.
- **iOS** — Run `xcodegen generate` in `companions/ios` on a Mac. Set a unique project-wide `SHATTER_ID` and sign both targets with the same team, App Group `group.$(SHATTER_ID)` and Apple multicast networking entitlement. Save the channel name and grant local network access. Use the system broadcast picker for ReplayKit app audio. Return to the app to view the code. For playback, browse broadcasts, select a sender, type its code and tap Listen. Video and microphone buffers are ignored. Apps may restrict capture. The iOS companion does not save devices, so each new session needs a code.

For a local check on a broadcast-capable LAN, run `ctest --test-dir build -R device_link_loopback --output-on-failure` from a testing build. `device_link_quality` in the same build plays a tone over a deliberately poor link and measures dropouts and delay. The loopback test shares synthetic playback with a paired test console, checks the meter of the channel it shares back, and checks that gain requests only apply once editing is allowed. It requires permission to bind local sockets.

## Commands and routing

Shatter checks the terminal width each time you run a command. PipeWire listings, meters and faders use compact tables or labeled rows in narrow windows. Redirected output keeps the single-line format for scripts. Set `SHATTER_COLUMNS=80` to choose a width explicitly, for example `SHATTER_COLUMNS=80 watch -n 1 shatter meters`. Use `SHATTER_COLUMNS=0` to disable wrapping.

With the Linux PipeWire backend, the background engine discovers application playback streams and assigns each stream to a per-application channel. Use `shatter list in` to find app names, channel IDs, and stream IDs. Gain and mute accept either the current user-facing name or the corresponding ID. Rename an app channel or stream to set a display alias; this does not change app grouping or audio processing. Names must match exactly; if a name is ambiguous, use the listed Shatter ID. Stream selectors identify currently active streams and can change after a restart. Quote names that contain spaces.

```sh
shatter start
shatter restart
shatter status
shatter stop
shatter list in
shatter list out
shatter list all
shatter set gain app Brave 0
shatter set gain stream Brave-1 0
shatter set gain output Headphones -3
shatter set fader app Brave -6
shatter inc fader app Brave +6
shatter set fader app Brave -inf
shatter fader status
shatter set mute app Brave on
shatter set mute capture "USB Microphone" on
shatter set mute output Headphones off
shatter rename app Brave Browser
shatter rename stream Brave-1 "Browser music"
shatter list in # capture devices appear as input channels with names and IDs
shatter set fader capture "USB Microphone" -6
shatter assign capture "USB Microphone" speakers
shatter make out Headphones
shatter make out "Virtual Microphone" capture
shatter assign output Headphones "Studio Headphones"
shatter assign app Brave Headphones
shatter unassign app Brave speakers
shatter assign capture "USB Microphone" "Virtual Microphone"
shatter list out
shatter start profile
# use audio normally
shatter stop profile
```

The older dash-prefixed command forms remain accepted as compatibility aliases.

While the engine is running, `shatter status` shows audio availability, the current show, the default show for the next start, and the show saved automatically on stop. Loading a show changes the current show; the autosave target remains the show selected at startup. If startup show loading fails, status reports the error and autosave is disabled.

Changing the system playback device in your desktop quick menu moves the built-in `speakers` output to the effective PipeWire default. Application sends and named output bindings stay in place. The built-in output is reserved for this purpose. To pin a mix to a particular device, create a named output and assign that output to the device.

`shatter list out` shows Shatter outputs and available playback devices. Routing accepts a displayed device name or the stable ID shown in the listing; if names are ambiguous, use the ID. User-created playback outputs remain disconnected until you assign one to a playback device. Create a capture-type output with `shatter make out <name> capture`; it appears to applications as a virtual microphone source, which each application can select in its input settings. Every physical capture source appears as an input channel in `shatter list in`, so `shatter assign capture "USB Microphone" "Virtual Microphone"` routes it directly without selecting it first. `shatter assign output Headphones "Studio Headphones"` routes a playback output to a device. Use `shatter unassign <type> <source> <destination>` to remove a route, and `shatter delete out <output>` to remove an output channel.

On PipeWire, Shatter schedules its mixer endpoints on a shared driver and leaves device clock resampling to PipeWire. Bluetooth playback nodes named `bluez_output.<address>.<profile>` use the address for routing, so a profile change can retain the same assignment. A saved older binding can migrate when its original identity is still available. Bluetooth codec and hardware latency can still cause an audible offset between devices.

Each route can buffer one input block plus one output period before Shatter trims older frames. A full ring that has rejected audio resets on the next output callback. These discarded frames count toward the input overrun total in `shatter health`. This bounds the backlog after a stall without adding a fixed startup delay.

Profiling requires the engine's PipeWire output to be ready. The stop command prints callback timing percentiles, callback budget overruns, process CPU time, dropped and unfilled ring-buffer frames, Shatter input ring occupancy, and PipeWire's reported device delay and queued audio. Unfilled ring frames can include idle or silent streams. Callback timing measures Shatter's processing work; ring occupancy, PipeWire delay, and queued audio are separate parts of the audio path, and this summary is not an end-to-end loopback latency measurement.

Gain controls range from -60 dB to +12 dB and are smoothed during playback. Each capture channel's sends start off. The engine creates one virtual PipeWire ingress sink for each playback stream and returns streams to ordinary PipeWire routing when stopped. On Linux, the control socket lives in `$XDG_RUNTIME_DIR/shatter/control.sock` and is accessible only to the current user. Windows uses a current-user named pipe.
