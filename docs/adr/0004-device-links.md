# Sender-initiated LAN device links

The console controls its own mix. A send exposes an explicit output destination and an output channel of the same name that feeds it, so inputs can be routed to the device without a separate mix. The channel outlives the session and reattaches to the next one. An existing output that plays elsewhere is never redirected. A receive reserves a normal playback channel. Peer pairs two consoles under a single invitation and shares nothing until a channel is granted. Show bindings use the channel name and survive address changes. A first connection requires pairing with a code. Pairing leaves both ends a secret that reopens the same channel later.

## Discovery and subscription

The sender or initiating peer advertises a name, direction and random invitation identifier on IPv4 broadcast UDP 46980. Discovery lists offers for two seconds after observation. A subscriber selects an offer and enters the initiator's eight-digit code. Both roles use the announcement's source endpoint for the initial exchange. One subscriber consumes an invitation. Expire unused invitations after two minutes or five distinct failed proofs.

Use platform HMAC-SHA256 implementations for role-specific proofs over the offer and a fresh subscriber nonce. Derive separate keys for each direction. Pin the observed UDP address and port, exchange authenticated heartbeats and discard pre-pair audio. Check each media tag and increasing counter before decoding the named VBAN payload. Accept each counter once within a window of 512. End the session if nothing authentic arrives for six seconds. Linux and Windows additionally pin the OS neighbour table MAC and recheck it at least once per second. A missing entry is not a mismatch, because the kernel removes entries while it checks an address again. A same-host Linux test uses a local interface identity. Android and iOS use the session and endpoint checks alone.

Plain mode assumes a trusted LAN and provides no audio confidentiality. The key agreement prevents a passive observer from guessing the code. An active attacker during the first pairing can still guess it offline, and would then hold the saved secret. The neighbour table is a periodic secondary check, not a hardware identity guarantee. Do not expose the ports on public networks. Mixer control remains local.

## Saved devices

Both ends derive the same 256-bit secret from the pairing keys, and store it with the channel name, direction, mode and the other device's random identifier and name. The secret is static. It takes the place of the code in a new handshake with fresh ephemeral keys, so it never encrypts audio, and learning it later does not reveal recorded sessions. It does allow impersonation. The console stores it in a file with mode 0600, and Android in private preferences excluded from backups. The Windows and iOS companions send no device identifier, so they are not saved and reconnect only within a session.

The end that showed the code hosts every later session. When the other end opens the link, its call only asks the host to start. Simultaneous calls therefore produce one session. Calls are authenticated with the saved secret.

Presence uses a broadcast query with a random nonce and a short tag for each saved channel. Only a device holding the same secret can recognize its tag and reply. Nothing in the query identifies the device across queries, although its address remains visible.

The console answers saved devices whenever the engine runs. Android answers only in the foreground, because it cannot start playback capture without consent. A stop is sent to the other end so that it does not try to reconnect. Losing heartbeats instead starts reconnection for two minutes. Stopping a call that has not connected ignores that device until the call has expired.

Saved shares for a console peer are bound to stable app, capture and output identities. They are granted again only if the name still matches. Stream shares are not saved because stream identities do not outlive the stream.

## Optional encryption

The sender or peer initiator selects the mode when creating an invitation. Plain and encrypted links use distinct offer types with no downgrade path. Both use the SHL3 handshake, which replaces SHL1 and SHL2 and does not interoperate with them. The announcement includes a fresh uncompressed P-256 public key. The subscriber supplies its ephemeral public key with JOIN. HKDF-SHA256 uses the invitation as salt and the ECDH secret as input, binding both public keys and the pairing code in the expansion context. The pairing proof covers the offer and subscriber nonce. In plain mode the agreed keys only authenticate. Separate directional keys authenticate heartbeats and derive independent AES-256-GCM keys for media.

Each encrypted datagram has a 12-byte nonce (SEAL plus the little-endian 64-bit packet counter), encrypted VBAN frame and 16-byte tag. Receivers advance the replay counter only after successful authentication. The sender stops before exceeding 2^32−1 packets under a key. No additional buffering or acknowledgment is required per frame. Crypto runs on link workers outside the mixer callback using OpenSSL 3, Windows CNG, Android JCA or Apple CryptoKit.

Encryption protects media content. Announcements and traffic metadata remain visible. The short PIN and discovery process still assume a trusted local network. This application-specific exchange has no independent security audit.

## Peer channel access

Each console grants the other access to individual apps, streams, captures or outputs, up to eight per peer. A channel is private, listen or edit. Listen covers hearing the channel and routing the local copy. Edit also accepts gain steps and mute for the owner's channel. Nothing else is remotely editable, and routes stay under local control.

The owner sends a manifest of granted channels every 300 ms with a session identifier, revision, access, gain, mute and display name. Local selectors never cross the network. Edit requests name an identifier and revision. The owner checks both against its current grants, so changing or withdrawing access invalidates requests in flight. The interface hides controls it cannot use, but the owner enforces access.

Shared audio is tapped after the channel fader and mute, tagged with the channel identifier and sent over the paired transport. Each imported channel becomes a normal playback channel, starts without sends and is not offered to peers again. Its local identity is derived from the peer and channel names, so a new session reuses the same channel. An importer drops its channels if manifests stop for three seconds.

## Loss, delay and clock drift

PipeWire's VBAN receiver clears its buffer whenever a packet number is missing, which turned a 5 ms loss into about 45 ms of silence. Shatter therefore plays received audio from its own buffer, shared by the console and all companions.

A receiver that sees a gap in the packet counters sends an authenticated `MISS` request with the first missing counter and a mask of the next 64. The sender repeats those datagrams unchanged from the last 256. Later packets wait meanwhile, until just before playback would run out for one-way audio, or 25 ms for shared channels. Without a gap nothing is held back. Older versions ignore `MISS`, so the wire format stays compatible.

The playout buffer records how much audio remained after each read. It holds the lowest value of the last 15 seconds near a margin of 8 to 60 ms by resampling within 0.3%. This covers network jitter, uneven reads and clock drift with one measurement. After it runs dry it keeps as much audio as the interruption lasted, up to 150 ms, and discards older audio. A steady excess above 40 ms is skipped with a crossfade. Lost frames are replaced by the preceding sound reversed and faded.

## Audio graph

Each direction carries 48 kHz stereo signed 16-bit little-endian PCM. The PipeWire send module uses loopback only. The worker handles LAN transport, authentication and forwarding outside mixer callbacks. Received audio goes to a playout buffer that the PipeWire stream or companion player reads directly. The sender never selects an automatic capture device. Stopping a peer removes the stream behind every imported channel, and partial creation is rolled back. Native companions use platform playback and capture APIs with their normal consent and content restrictions. Each companion direction is a separate invitation.

Named outputs start without a target and linger, because WirePlumber otherwise links them to the default speakers or destroys them when a device send disappears. WirePlumber assigns ports only for links it makes, so Shatter configures the ports itself when a device send is the first destination.

Android copies playback for capture before applying the media volume. The Android companion therefore mutes the media stream to keep a sent phone quiet. Public APIs offer no way to divert playback without rendering it.
