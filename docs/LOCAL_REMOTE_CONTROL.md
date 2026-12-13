# SmartAssist Remote and Local Control (Phase 3)

> Status: implemented in code on branch `temporary-mqtt`. **No build, test, or
> hardware run has been executed for Phase 3** (code-only session, no
> toolchains). Everything below is UNVERIFIED until the commands in
> [PHASE3_IMPLEMENTATION_STATUS.md](PHASE3_IMPLEMENTATION_STATUS.md) pass.

## 1. Command lifecycle

One status model is shared by the Worker, the app and the controller:

| Status       | Meaning | Final? |
|--------------|---------|--------|
| `received`   | Request accepted for validation | no |
| `authorized` | Firestore reservation created (user, House, Room, controller, device, node, channel verified) | no |
| `published`  | Worker published to the controller's MQTT command topic | no |
| `accepted`   | Controller validated the command and handed it to ESP-NOW | no |
| `executed`   | **Node acknowledged** the requested relay state | yes |
| `failed`     | Rejected or failed (`errorCode` says why) | yes |
| `timeout`    | No confirmation in time — state not confirmed | yes |
| `unknown`    | Outcome cannot be determined (e.g. publish result lost) | yes |

`executed` is only ever set from a Node acknowledgement (see
[NODE_ESPNOW_PROTOCOL.md](NODE_ESPNOW_PROTOCOL.md)). A successful MQTT publish
or ESP-NOW send never produces `executed`.

Timeouts are derived when the record is read: `published`/`accepted` older than
20 s → `timeout`; `authorized` older than 30 s (publish never completed) →
`unknown`. Legacy `queued`/`dispatching` records are read as
`published`/`authorized`.

## 2. Remote route (Worker)

| Endpoint | Caller | Purpose |
|----------|--------|---------|
| `POST /v1/controller/commands` | app (Firebase ID token) | Validate, reserve (`deviceCommandRequests/{commandId}`), publish `{cmdId,channel,state}` to `smartassist/{house}/{node}/cmd` |
| `GET /v1/controller/commands/{commandId}` | app | Current status; visible only to the requester or the House owner |
| `POST /v1/controller/command-results` | controller (Firebase custom-token identity) | Batched results (≤8) and Node state reports (≤8) |

Idempotency: the command ID (UUIDv4) is reserved before publishing. Re-sending
the same ID returns the stored status with `duplicate:true` and never publishes
again; re-using an ID with different parameters is rejected. If the publish
fails the record becomes `unknown` and the Worker tells the app not to resend
with a new ID.

Controller results are checked against the reservation (controller, House,
node, channel). `executed` requires `confirmedState`; a state that contradicts
the request becomes `failed`/`state-mismatch`. On `executed` the Worker writes
only `isOn` to `houses/{h}/devices/{d}`; the app's Firestore listener shows it.
Node state reports (PIR, local commands) update every device mapped to that
Room node and channel.

## 3. App command service

`lib/services/device_command_service.dart` is the single entry point used by
`DevicesNotifier` (screens, voice, gestures, automations, all-off):

- New UUIDv4 per user action.
- Local route first when enrolled and reachable (below), otherwise the Worker.
- After an ambiguous Worker result (timeout, network error, 5xx, malformed
  reply) it first reads the status; it may retry **once with the same ID**
  (safe because of idempotency). It never switches route after a command may
  have been delivered.
- In-flight commands are followed (`GET` status, 1 s interval, 25 s limit).
  The device shows `ON (pending)`/`OFF (pending)` until `executed`; `failed`,
  `timeout`, `unknown` and `offline` remove the pending marker, keep the last
  confirmed state and show a message (`commandNoticeProvider`).
- Direct app-to-EMQX publish remains debug-only and is used only when the
  Worker is not configured in the build (no request left the app).

## 4. Local route (phone → controller on the home LAN)

### Threat model and rules
- BLE pairing and the provisioning SoftAP are **not** used to carry any
  long-term secret (both remain unauthenticated channels).
- Long-term keys are delivered only over TLS by the Worker to authenticated
  parties.
- Every request is single-use, encrypted and authenticated; responses are
  encrypted and bound to the same challenge.
- Revocation and rotation invalidate every grant without contacting phones.

### Enrollment (no user action beyond pairing)
1. The controller (already paired, cloud-ready) calls
   `POST /v1/controller/local-credentials` with its Firebase device identity.
   The Worker derives `controllerKey = HMAC(LOCAL_CONTROL_CREDENTIAL_SEED,
   controllerId|houseId|generation)` and returns it with the generation and
   `minIssuedAt`. Development Mode keeps it in RAM only; Production stores it
   in encrypted NVS (`local_key`, `local_gen`, `local_min_iat`, `local_house`).
2. An approved user calls `POST /v1/controller/local-access`. The Worker
   returns a grant `{grantId, uid, houseId, controllerId, role, allowedNodes,
   localGeneration, issuedAt, expiresAt (7 days)}` and
   `userKey = HMAC(controllerKey, canonical grant)`. Members are limited to the
   nodes of their assigned Rooms. The app stores grant + key in Android
   Keystore-backed secure storage (`flutter_secure_storage`).

### Discovery
mDNS hostname `smartassist-<12 hex of controller MAC>` and service
`_smartassist._tcp` (TXT `cid`, `gen`, `v`), TCP port 8443, station interface
only (never on the provisioning SoftAP). The app caches the last address and
re-resolves on failure; no fixed IP is assumed.

### Request
Newline-delimited JSON, one request per TCP connection:

1. `{"v":1,"op":"challenge"}` → `{ok, controllerId, localGeneration,
   challenge (24 random bytes, hex), expiresInSec:30}`.
2. `{"v":1,"op":"enc","challenge","grant",iv,ct,tag}` where `ct` is
   AES-256-GCM of `{"op":"cmd",commandId,houseId,controllerId,nodeId,channel,
   state}` with key `userKey` and AAD
   `smartassist-local-msg-v1|challenge|grantId|uid|houseId|controllerId|role|
   allowedNodes|localGeneration|issuedAt|expiresAt`.
3. The controller consumes the challenge (single use, 30 s), checks House,
   controller, generation, `minIssuedAt`, expiry, role and node scope,
   re-derives `userKey`, verifies the tag, runs the shared `CommandEngine`
   (same validation, de-duplication and Node ACK as remote commands; waits up
   to ~1.6 s for the ACK) and replies encrypted with AAD
   `smartassist-local-resp-v1|challenge`.

### Abuse limits (controller)
120 frames per 60 s; 10 authentication failures → 60 s lockout; 2 KB frame
limit; 2 s read timeout.

### Rotation and revocation
- `POST /v1/controller/local-credentials/rotate` (owner): generation + 1, new
  `minIssuedAt`; every old grant fails with `credential-rotated`.
- `POST /v1/controller/local-credentials/revoke` with `disable:true` (owner):
  generation + 1, `localControlDisabledByOwner=true`. The Worker refuses to
  re-issue controller or user credentials until the owner rotates again, so a
  controller cannot silently re-enable itself.
- Both send `local_control` on the controller's control topic; the controller
  also reconciles on every operations poll (`localControl` policy). Unpair
  wipes the local key on the controller and resets the owner flag for the next
  owner.

### Fallback rules
- Local route unavailable **before** a command frame was sent (no grant, not
  on the LAN, connect refused, challenge rejected) → Worker route.
- Anything after the command frame was sent (no reply, unverifiable reply) →
  `unknown`; the command is **not** re-sent over the Worker.

### Offline limits (honest)
- With the internet down but the LAN up, an enrolled phone with an unexpired
  grant can control relays locally.
- Grant expiry is checked against the controller's NTP time or a persisted UTC
  floor; after a long power cut with no internet the floor may under-estimate
  time, so a grant may stay usable for that gap (bounded by its 7-day life and
  revocable only once the controller is back online).
- A phone that has never fetched a grant, or whose grant expired, cannot
  control locally until it reaches the Worker once.
- Android: mDNS needs Wi-Fi multicast; some routers/APs block it. The cached
  address is then the only path.
