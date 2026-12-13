# SmartAssist Phase 3 — Implementation Status

Branch: `temporary-mqtt` (uncommitted working tree). Session type: code-only on
a temporary PC with **no Flutter, Dart, Node.js, C++ or ESP-IDF toolchain**.
Nothing below was compiled, tested, deployed or flashed. Every build and test
result is **UNVERIFIED** until the commands in §5 pass on the main PC.

## 1. What was implemented (code)

| Area | Status | Files |
|------|--------|-------|
| Worker command lifecycle (received → authorized → published → accepted → executed/failed/timeout/unknown), idempotent IDs, status endpoint, controller result endpoint, Node state reports, device `isOn` sync | Code complete, tests written | `cloudflare-worker/src/device-command.ts`, `index.ts`, `firestore-rest.ts`, tests |
| Local credential policy: owner disable sticks, unpair resets it, poll reports `active`/`revoked`/`inactive` | Code complete, tests written | `cloudflare-worker/src/local-credentials.ts`, `index.ts`, test |
| Controller command engine: validation, de-dup, ESP-NOW TX result, Node ACK correlation, timeouts, bounded result queue | Code complete, host tests written | `firmware/main_controller/local_control_engine.hpp`, `test/local_control_test.cpp`, `test/CMakeLists.txt` |
| Controller integration: remote MQTT commands through the engine, `ACK:` frames from both Nodes, PIR unchanged (Node 2 only), batched HTTPS result/state reports with backoff, local credential provisioning/rotation/revocation, mDNS, authenticated TCP endpoint with rate limit and lockout, unpair wipe | Code complete, **never compiled** | `firmware/main_controller/MainController.ino` |
| App command service: one entry point, local-first, same-ID retry only, status following, honest pending/failed/timeout/unknown/offline | Code complete, tests written | `lib/services/device_command_service.dart`, `lib/providers/smart_home_provider.dart`, `service_providers.dart`, `main_layout.dart`, `room_detail_screen.dart` |
| App local route: grant fetch + secure storage, mDNS discovery (with Android multicast lock), challenge + AES-256-GCM, encrypted response verification, rotation handling | Code complete, tests written (fake controller) | `lib/services/local_control_service.dart`, `MainActivity.kt`, `AndroidManifest.xml`, `pubspec.yaml` |
| Owner UI: rotate/enable and disable local control | Code complete | `main_controller_pairing_screen.dart`, `main_controller_pairing_service.dart` |
| Node ACK contract | Documented (no Node firmware in repo) | `docs/NODE_ESPNOW_PROTOCOL.md` |
| Docs | Updated | `docs/LOCAL_REMOTE_CONTROL.md`, `docs/LOCAL_OFFLINE_CONTROL.md` |

Not changed: `lib/services/nlp_api_service.dart`.

## 2. Proposal vs. implemented architecture

The FYP proposal placed a local hub (Raspberry Pi service) between the app and
the ESP32 devices. That hub was **not** built and no Raspberry Pi service is
introduced. The implemented system is:

- **App (Flutter)** → **Cloudflare Worker** (auth, authorization, command
  records in Firestore) → **EMQX MQTT** → **ESP32 Main Controller** →
  **ESP-NOW** → **Room Nodes**.
- Local/offline path: **App** → authenticated TCP on the home LAN →
  **ESP32 Main Controller** (the controller replaces the proposed hub for
  local control).
- State back to the app: controller → Worker HTTPS reports → Firestore →
  app listener (no MQTT credentials in production app builds).

Consequences: the cloud is required for first enrollment, grant refresh
(every 7 days), rotation and revocation; local control then works with the
internet down as long as the LAN, controller and grant are available.

## 3. Security properties (by design; verification pending)

- No long-term secret over BLE or the SoftAP.
- Controller key and user keys delivered only over TLS to authenticated
  identities; user keys are HMAC-bound to the full grant.
- Single-use 30 s challenges; AES-256-GCM with the grant in the AAD; encrypted,
  challenge-bound responses.
- House/Room scope enforced by Worker (issuance) and controller (per request).
- Rotation (generation), `minIssuedAt`, owner disable, unpair wipe.
- Controller: STA-only endpoint, 2 KB frames, 120 frames/min, 10 auth failures →
  60 s lockout. Development Mode keeps keys in RAM only.
- Remote: idempotent command IDs, no route switch after an ambiguous result,
  `executed` only from a Node ACK.

## 4. Remaining work

### Needs the main PC (software verification)
1. Run every command in §5 and fix any compile/analyzer/test failure.
2. `flutter pub get` will add `pointycastle`, `multicast_dns`,
   `flutter_secure_storage` (not yet in `pubspec.lock`).

### Needs hardware / infrastructure
3. **Room Node firmware** implementing `docs/NODE_ESPNOW_PROTOCOL.md` (not in
   this repository). Without it commands end as `timeout`.
4. Worker secret `LOCAL_CONTROL_CREDENTIAL_SEED` (≥32 bytes) in the Worker
   environment, then deploy (requires your permission).
5. Flash the new controller build (requires your permission; no eFuse,
   Flash Encryption or Secure Boot changes).

### Known limitations (documented, not bugs)
- Offline grant expiry uses a persisted UTC floor after power loss without NTP.
- mDNS may be blocked by some routers; the cached address is then used.
- Debug-only MQTT clients receive `relay_state` events, but the app's debug
  MQTT bridge does not parse them (production uses Firestore).
- iOS local-network permission/Bonjour keys are not configured (Android is the
  target platform).

## 5. Verification commands (main PC)

Flutter (repository root):

```powershell
flutter pub get
```
```powershell
flutter analyze
```
```powershell
flutter test
```

Worker:

```powershell
npm --prefix cloudflare-worker run typecheck
```
```powershell
npm --prefix cloudflare-worker test
```

Controller firmware — new build directory, the Phase 2C build is untouched:

```powershell
cmd /c '"C:\Users\LAPTOPS LOUNGE\esp\esp-idf-v5.1.4\export.bat" && idf.py -C firmware\main_controller\idf_project -B .tmp\phase3_idf_build build'
```

Controller host tests (host GCC + CMake + Ninja; mbedTLS from ESP-IDF):

```powershell
cmd /c '"C:\Users\LAPTOPS LOUNGE\esp\esp-idf-v5.1.4\export.bat" && cmake -G Ninja -S firmware\main_controller\test -B .tmp\phase3_host_tests -DIDF_PATH=%IDF_PATH% && cmake --build .tmp\phase3_host_tests && ctest --test-dir .tmp\phase3_host_tests --output-on-failure'
```

## 6. Hardware checklist

Run after the builds pass and you have approved deploy and flash.

1. Pair the controller (existing flow); serial log shows
   `Local control credential generation N is active.`
2. Serial log shows `Local control advertised as smartassist-<mac>.local:8443`.
3. Remote command with a Node that implements the ACK: app shows
   `ON (pending)`, then confirmed ON; Firestore `deviceCommandRequests/{id}`
   ends `executed` with `confirmedState`.
4. Remote command with the Node powered off: ends `failed`
   (`node-unreachable`), UI returns to the previous confirmed state.
5. Node that receives but never ACKs (current Node firmware): ends `timeout`
   (`node-ack-timeout`), never `executed`.
6. Re-send the same command ID (e.g. via a REST client): `duplicate:true`, no
   second ESP-NOW frame on the controller serial log.
7. PIR on Node 2: light state updates in the app via Firestore (no MQTT in app).
8. Disconnect the router's WAN: app on the same Wi-Fi controls the relay
   locally and the app shows the confirmed state; no new
   `deviceCommandRequests` document is created for that command.
9. Replay a captured local frame: `replay-detected`.
10. Owner taps **Disable** (local control): next local request fails and the
    app uses the cloud; controller does not re-enable itself after reboot.
11. Owner taps **Rotate / enable**: phones fetch a new grant automatically and
    local control resumes.
12. Member assigned to Room 1 cannot control Room 2 locally or remotely.
13. Unpair: controller wipes the local key; old phone grants fail.
14. Reboot without internet: local control still works within grant life.
