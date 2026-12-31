# Sender-initiated LAN device links

The console controls its own mix. A send exposes an explicit output destination. A receive reserves a normal playback channel. Peer pairs two consoles under a single invitation and shares nothing until a channel is granted. Show bindings use the channel name and survive address changes. Subscription state stays in memory and ends when the link stops. New connections always require pairing.

## Discovery and subscription

The sender or initiating peer advertises a name, direction and random invitation identifier on IPv4 broadcast UDP 46980. Discovery lists offers for two seconds after observation. A subscriber selects an offer and enters the initiator's eight-digit code. Both roles use the announcement's source endpoint for the initial exchange. One subscriber consumes an invitation. Expire unused invitations after two minutes or five distinct failed proofs.

Use platform HMAC-SHA256 implementations for role-specific proofs over the offer and a fresh subscriber nonce. Derive separate keys for each direction. Pin the observed UDP address and port, exchange authenticated heartbeats and discard pre-pair audio. Check each media tag and increasing counter before decoding the named VBAN payload. Drop late packets. Stop forwarding if heartbeats lapse for six seconds. Linux and Windows additionally pin the OS neighbour table MAC and recheck it at least once per second. A same-host Linux test uses a local interface identity. Android and iOS use the session and endpoint checks alone.

Plain mode assumes a trusted LAN and provides no audio confidentiality. Its short code allows offline guessing from captured proofs. The neighbour table is a periodic secondary check, not a hardware identity guarantee. Do not expose the ports on public networks. Mixer control remains local.

## Optional encryption

The sender or peer initiator selects the mode when creating an invitation. Plain links preserve SHL1 framing. Encrypted links use SHL2 with distinct offer types and no downgrade path. The announcement includes a fresh uncompressed P-256 public key. The subscriber supplies its ephemeral public key with JOIN. HKDF-SHA256 uses the invitation as salt and the ECDH secret as input, binding both public keys and the pairing code in the expansion context. The pairing proof covers the offer and subscriber nonce. Separate directional keys authenticate heartbeats and derive independent AES-256-GCM keys for media.

Each encrypted datagram has a 12-byte nonce (SEAL plus the little-endian 64-bit packet counter), encrypted VBAN frame and 16-byte tag. Receivers advance the replay counter only after successful authentication. The sender stops before exceeding 2^32−1 packets under a key. No additional buffering or acknowledgment is required per frame. Crypto runs on link workers outside the mixer callback using OpenSSL 3, Windows CNG, Android JCA or Apple CryptoKit.

Encryption protects media content. Announcements and traffic metadata remain visible. The short PIN and discovery process still assume a trusted local network. This application-specific exchange has no independent security audit.

## Peer channel access

Each console grants the other access to individual apps, streams, captures or outputs, up to eight per peer. A channel is private, listen or edit. Listen covers hearing the channel and routing the local copy. Edit also accepts gain steps and mute for the owner's channel. Nothing else is remotely editable, and routes stay under local control.

The owner sends a manifest of granted channels every 300 ms with a session identifier, revision, access, gain, mute and display name. Local selectors never cross the network. Edit requests name an identifier and revision. The owner checks both against its current grants, so changing or withdrawing access invalidates requests in flight. The interface hides controls it cannot use, but the owner enforces access.

Shared audio is tapped after the channel fader and mute, tagged with the channel identifier and sent over the paired transport. Each imported channel becomes a normal playback channel, starts without sends and is not offered to peers again. Its local identity is derived from the peer and channel names, so a new session reuses the same channel. An importer drops its channels if manifests stop for three seconds.

## Audio graph

Each direction carries 48 kHz stereo signed 16-bit little-endian PCM. PipeWire modules use loopback only. The worker handles LAN transport, authentication and forwarding outside mixer callbacks. PipeWire handles jitter buffering and rate matching. The sender never selects an automatic capture device. Stopping a peer removes the module behind every imported channel, and partial creation is rolled back. Native companions use platform playback and capture APIs with their normal consent and content restrictions. Each companion direction is a separate invitation.
