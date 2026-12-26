# AnyMoon WAN Rendezvous & Signaling Protocol Specification (`v1`)

## 1. Overview & Strict Zero-Relay Guarantee

The AnyMoon WAN Rendezvous Protocol is a **control-plane-only** JSON-over-WSS (`wss://`) signaling protocol designed to pair a **Host** (macOS, Windows, or Linux) with a **Viewer** (browser or native client) using a unique 9-digit **Device ID** (formatted `XXX-XXX-XXX`, e.g., `482-915-703`).

**Strict Direct P2P (Zero-Relay) Invariant:**
- The Rendezvous Server **ONLY** handles device registration, presence heartbeats, short-lived authentication challenges, STUN server discovery, and WebRTC signaling (`sdp_offer`, `sdp_answer`, `ice_candidate`).
- **Zero media or DataChannel traffic** ever traverses the Rendezvous Server.
- No TURN server credentials are issued. If UDP hole punching fails (e.g., both peers are behind Symmetric NAT or UDP is blocked by firewall), ICE fails cleanly and the Viewer surfaces an actionable diagnostic message rather than falling back to a server relay.

---

## 2. Transport & Security Requirements

1. **TLS Required in Production:** All connections MUST use `wss://` (TLS 1.2/1.3). Plaintext `ws://` is permitted only for local loopback development (`127.0.0.1` / `localhost`).
2. **No Secrets in URL Query Strings:** Static tokens, PINs, or device secrets MUST NEVER be placed in URL query strings (`?token=...`). All credentials are exchanged inside WebSocket frames over TLS using short-lived challenge-response HMACs.
3. **Host Identity Persistence:**
   - On first registration, the Host generates a random 32-byte `deviceSecret` (persisted locally in OS settings/keychain) and requests a new 9-digit `deviceId` (or reclaims an existing one).
   - Subsequent registrations prove ownership of `deviceId` by computing `HMAC-SHA256(deviceSecret, nonce)` over a server-issued single-use `nonce`.
4. **Viewer Authorization (Zero-Plaintext PIN):**
   - The Host holds a short-lived or user-configured `accessPin` (e.g., 6-digit numeric or alphanumeric code).
   - When a Viewer requests to connect to `deviceId`, the Host issues a random `challenge` nonce (`auth_challenge`).
   - The Viewer responds with `HMAC-SHA256(accessPin, challenge + ":" + sessionId)` (`auth_response`).
   - The Rendezvous Server never sees or stores the Host's `accessPin`.
5. **Rate Limiting:**
   - Per-IP sliding-window rate limits on `connect_request` (default: 10 attempts / minute) and `register` (default: 20 / minute).
   - Per-DeviceID failed-auth backoff (after 5 consecutive `AUTH_FAILED` responses, temporary 60-second cooldown).

---

## 3. Envelope Format

Every WebSocket text frame MUST be a UTF-8 JSON object with a `type` field and an optional `ts` (Unix epoch milliseconds). Maximum frame payload size is **64 KiB** (sufficient for SDP offers/answers and ICE candidates; rejects oversized payloads).

```json
{
  "type": "<message_type>",
  "ts": 1734350000000
}
```

---

## 4. Connection Lifecycle & Message Schemas

### 4.1 Server Greeting & Challenge (`hello`)
Sent immediately by the server upon WebSocket upgrade.

```json
{
  "type": "hello",
  "protocolVersion": 1,
  "nonce": "a3f9c1...64-hex-chars",
  "heartbeatIntervalMs": 25000,
  "stunServers": [
    { "urls": "stun:stun.l.google.com:19302" },
    { "urls": "stun:stun.cloudflare.com:3478" }
  ],
  "ts": 1734350000000
}
```

---

### 4.2 Host Registration (`register` -> `registered`)

#### Host -> Server: `register`
- `deviceId`: Optional. If omitted or `""`, the server allocates a fresh unique 9-digit numeric ID. If provided, the server verifies `proof` against the registered `deviceSecretHash` (or binds it if unused/reclaimed).
- `deviceKeyHash`: `SHA-256(deviceSecret)` hex string (used on initial binding so the server never stores raw `deviceSecret` if using proof-of-possession, or `deviceSecret` commitment). Specifically, for stateless HMAC verification on reconnect, the host sends `devicePubKey` / `authProof`:
  - First-time registration: sends `deviceSecretCommit = SHA-256(deviceSecret)` and `proof = HMAC-SHA256(SHA-256(deviceSecret), nonce)`.
  - Reconnect: sends `deviceId` and `proof = HMAC-SHA256(SHA-256(deviceSecret), nonce)`. The server verifies `proof` using the stored `deviceSecretCommit` for that `deviceId`.
- `regenerate`: Optional boolean (`true` forces issuing a brand-new `deviceId` and releasing the old one).

```json
{
  "type": "register",
  "role": "host",
  "deviceId": "482915703",
  "deviceSecretCommit": "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08",
  "proof": "4b227777d4dd1fc61c6f884f48641d02b4d121d3fd328cb08b5531fcacdabf8a",
  "regenerate": false,
  "hostMeta": {
    "name": "Workstation-Win11",
    "platform": "windows",
    "version": "2.1.0",
    "codecs": ["H265", "H264"]
  }
}
```

#### Server -> Host: `registered`
```json
{
  "type": "registered",
  "deviceId": "482915703",
  "formattedId": "482-915-703",
  "stunServers": [
    { "urls": "stun:stun.l.google.com:19302" },
    { "urls": "stun:stun.cloudflare.com:3478" }
  ],
  "heartbeatIntervalMs": 25000,
  "ts": 1734350000100
}
```

---

### 4.3 Presence Heartbeat (`heartbeat` / `heartbeat_ack`)

Hosts and active Viewers send `heartbeat` every `heartbeatIntervalMs` (default 25s). The server also sends WebSocket-level `PING` frames. Sessions without activity for `2.5 * heartbeatIntervalMs` (62.5s) are automatically evicted.

#### Client -> Server: `heartbeat`
```json
{
  "type": "heartbeat",
  "natStatus": "srflx",
  "activeSessions": 1,
  "ts": 1734350025000
}
```

#### Server -> Client: `heartbeat_ack`
```json
{
  "type": "heartbeat_ack",
  "ts": 1734350025010
}
```

---

### 4.4 Viewer Connection Request & Authentication (`connect_request` -> `auth_challenge` -> `auth_response`)

#### Viewer -> Server: `connect_request`
```json
{
  "type": "connect_request",
  "targetDeviceId": "482915703",
  "viewerMeta": {
    "userAgent": "Chrome/131",
    "platform": "web"
  }
}
```

#### Server -> Host: `incoming_connection`
The server assigns a unique `sessionId` (UUIDv4) and forwards the connection request to the online Host.
```json
{
  "type": "incoming_connection",
  "sessionId": "550e8400-e29b-41d4-a716-446655440000",
  "viewerMeta": {
    "userAgent": "Chrome/131",
    "platform": "web"
  },
  "ts": 1734350030000
}
```

#### Host -> Server -> Viewer: `auth_challenge`
The Host generates a 32-byte random `challenge` hex string and indicates whether a PIN is required (`pinRequired: true/false`).
```json
{
  "type": "auth_challenge",
  "sessionId": "550e8400-e29b-41d4-a716-446655440000",
  "challenge": "7c4a8d09ca3762af61e59520943dc26494f8941b000000000000000000000000",
  "pinRequired": true,
  "hostName": "Workstation-Win11",
  "codecs": ["H265", "H264"]
}
```

#### Viewer -> Server -> Host: `auth_response`
The Viewer computes `hmac = HMAC-SHA256(accessPin, challenge + ":" + sessionId)` (hex-encoded lowercase). If `pinRequired` is `false`, `hmac` may be `""`.
```json
{
  "type": "auth_response",
  "sessionId": "550e8400-e29b-41d4-a716-446655440000",
  "hmac": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
}
```

#### Host -> Server -> Viewer: `auth_result`
```json
{
  "type": "auth_result",
  "sessionId": "550e8400-e29b-41d4-a716-446655440000",
  "ok": true,
  "displays": [
    { "id": "display-0", "name": "Primary Monitor", "width": 2560, "height": 1440, "primary": true }
  ]
}
```
If authentication fails, `ok: false` and `code: "AUTH_FAILED"` is returned and the server closes/clears the session slot.

---

### 4.5 WebRTC Signaling (`sdp_offer`, `sdp_answer`, `ice_candidate`)

Once `auth_result.ok === true`, the Viewer creates an `RTCPeerConnection` configured **only** with `stun:` `iceServers` (no `turn:` servers), creates a video/audio/datachannel SDP Offer, and sends `sdp_offer`.

#### Viewer -> Server -> Host: `sdp_offer`
```json
{
  "type": "sdp_offer",
  "sessionId": "550e8400-e29b-41d4-a716-446655440000",
  "sdp": "v=0\r\no=- ...\r\n",
  "displayId": "display-0",
  "fps": 60,
  "maxBitrateMbps": 25,
  "codec": "auto",
  "showCursor": true
}
```

#### Host -> Server -> Viewer: `sdp_answer`
The Host gathers its `srflx` candidate via STUN on the `MoonRTC` UDP socket, calls `moonrtc_handle_offer(...)` (which includes both `host` and `srflx` candidates), and returns the SDP Answer.
```json
{
  "type": "sdp_answer",
  "sessionId": "550e8400-e29b-41d4-a716-446655440000",
  "sdp": "v=0\r\no=- ...\r\n",
  "srflx": "203.0.113.42:54321"
}
```

#### Bidirectional (Viewer <-> Server <-> Host): `ice_candidate`
Used for Trickle ICE so `srflx` and `host` candidates discovered asynchronously are immediately injected into the remote peer's ICE agent.
```json
{
  "type": "ice_candidate",
  "sessionId": "550e8400-e29b-41d4-a716-446655440000",
  "candidate": "candidate:2 1 udp 1686052607 198.51.100.14 49152 typ srflx raddr 192.168.1.25 rport 49152 generation 0",
  "sdpMid": "0",
  "sdpMLineIndex": 0
}
```
An empty `candidate: ""` signals end-of-candidates.

---

### 4.6 Teardown (`peer_disconnected`)

Sent when either peer closes the signaling session, explicitly disconnects, or drops its WebSocket before P2P ICE completes. Note: once P2P WebRTC is established, media continues flowing directly even if the signaling session is closed.

```json
{
  "type": "peer_disconnected",
  "sessionId": "550e8400-e29b-41d4-a716-446655440000",
  "reason": "peer_closed"
}
```

---

### 4.7 HTTP STUN Configuration Endpoint (`GET /api/stun-config`)

Allows Hosts and Viewers to fetch the current STUN server list before opening a WebSocket:

```json
{
  "protocolVersion": 1,
  "relayAllowed": false,
  "iceServers": [
    { "urls": "stun:stun.l.google.com:19302" },
    { "urls": "stun:stun.cloudflare.com:3478" }
  ]
}
```

---

## 5. Error Codes

All error frames follow:
```json
{
  "type": "error",
  "code": "DEVICE_OFFLINE",
  "message": "Device 482-915-703 is not currently online.",
  "sessionId": "optional-session-id",
  "retryAfterMs": 0
}
```

| Code | Meaning | Actionable Handling |
|---|---|---|
| `INVALID_MESSAGE` | Malformed JSON, unknown `type`, or payload > 64 KiB | Client bug or protocol mismatch |
| `INVALID_DEVICE_ID` | Device ID format is not 9 numeric digits | Prompt user to check ID |
| `DEVICE_OFFLINE` | Target Device ID is not registered / online | Verify Host WAN tab is connected |
| `DEVICE_ID_TAKEN` | Proof-of-possession failed for an already-bound Device ID | Regenerate ID or restore saved secret |
| `AUTH_FAILED` | Viewer PIN HMAC did not match Host's access PIN | Prompt user to re-enter PIN |
| `RATE_LIMITED` | Too many lookup/auth/register requests from IP or for Device ID | Wait `retryAfterMs` before retrying |
| `SESSION_NOT_FOUND` | `sessionId` does not exist or has expired | Restart connection flow |
| `HOST_BUSY` | Host rejected session (e.g., max concurrent sessions reached) | Retry later |
| `ICE_FAILED_DIRECT_ONLY` | Direct P2P UDP hole punching failed (Symmetric NAT / UDP blocked) | Inform user that direct P2P failed and relay is disabled |
