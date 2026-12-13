# Local and Offline Control Status

Phase 3 implements authenticated local control in code. The full design,
security rules, and limits are in
[LOCAL_REMOTE_CONTROL.md](LOCAL_REMOTE_CONTROL.md) §4.

Summary:

- No long-term secret travels over BLE or the provisioning SoftAP. Controller
  and user keys come from the Worker over TLS.
- Each local request uses a fresh single-use controller challenge, AES-256-GCM
  with the user's grant bound into the authenticated data, and an encrypted,
  challenge-bound response.
- Grants are House/Room scoped, expire after 7 days, and are invalidated by
  rotation, owner revocation, or unpairing.
- The app uses the local route only when enrolled and the controller answers
  on the LAN; otherwise it uses the Worker. It never sends the same command
  over both routes.

Verification status: **UNVERIFIED.** No Flutter, Worker, host or firmware
build/test was run in the Phase 3 code-only session, and nothing has run on
ESP32 hardware. Offline control must not be claimed as working until the
hardware checklist in
[PHASE3_IMPLEMENTATION_STATUS.md](PHASE3_IMPLEMENTATION_STATUS.md) passes.
Room Node firmware is not in this repository; until a Node sends the ACK in
[NODE_ESPNOW_PROTOCOL.md](NODE_ESPNOW_PROTOCOL.md), commands end as `timeout`,
not `executed`.
