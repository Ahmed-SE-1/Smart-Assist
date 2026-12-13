# Main Controller SoftAP provisioning

## Current source protocol

The Main Controller exposes a temporary WPA2 setup AP named `SmartAssist-<MAC suffix>` and HTTP endpoints on `192.168.4.1`:

- `GET /v1/challenge`: returns a random, one-use 192-bit challenge valid for 60 seconds.
- `POST /v1/session`: `{"version":1,"challenge":"<challenge>","proof":"<HMAC-SHA256 hex>"}`; the proof is HMAC-SHA256 of `SmartAssist-Setup-v1:<challenge>` keyed by the per-device setup password. Firmware consumes the challenge after one attempt and returns a random 192-bit, five-minute setup session after successful authentication.
- `GET /v1/status`: returns the firmware phase and Wi-Fi/backend/MQTT booleans. A valid `X-Setup-Session` header also authorizes private status fields.
- `POST /v1/config`: `{"version":1,"ssid":"...","password":"...","pairingToken":"<Worker session token>"}` and `X-Setup-Session`. House ID and controller ID are not accepted from the phone. A new controller's identity is derived by firmware and its House comes from the existing Worker claim result.
- `POST /v1/reset`: authenticated with the live session header; removes only saved Wi-Fi settings. Controller identity and backend credentials remain intact.
- Device-authenticated `POST /v1/controller/mqtt-credentials`: issues/rotates a controller-specific username/password and House-scoped ACL rules. The response is returned only to the controller over verified HTTPS, never to Flutter.

The pairing token remains in RAM and is passed to the existing claim queue only after Wi-Fi connects. Wi-Fi credentials are staged in encrypted Preferences, promoted after connection, and never logged. A failed Wi-Fi attempt clears the candidate and keeps the setup AP available. An interrupted staged attempt is discarded at boot, retaining the last known-good network. After backend readiness and MQTT connection, the AP remains available for 30 seconds so the app can read completion status, then shuts down.

The optional `SMARTASSIST_REPROVISION_GPIO` Kconfig option is disabled by default. A board-verified active-low button held for five seconds opens the temporary AP without erasing saved identity. GPIO selection and any external pull-up must be validated for the exact board before enabling it.

## Setup secret enrollment requirement

Firmware reads `setup_pass` only after production encrypted NVS has initialized and passed its storage checks. The AP fails closed if this key is missing or shorter than 12 characters. It does not derive the password from the MAC and has no default/shared password.

For first enrollment, a trusted manufacturing station must generate a fresh 32-byte cryptographically random value and encode it as 43-character unpadded base64url. Before Wi-Fi has been provisioned, send `FACTORY_SETUP_SECRET:<value>` followed by newline to the controller's USB serial interface at 115200 baud. Firmware accepts this command only once, writes `setup_pass` into the encrypted `smartassist` Preferences namespace, and prints only a generic success/failure message. The factory station must suppress command echo and terminal/session logs, and generate a protected QR/label containing the AP SSID and the value. The setup password is never emitted by firmware. This repository does not include the manufacturing station software or QR printer integration; existing boards without `setup_pass` need this one-time physical enrollment before the AP can start. Factory enrollment requires production encrypted NVS; Development Mode intentionally cannot enroll the setup secret.

## ESP-IDF security configuration and build profiles

The project currently targets `esp32` (classic dual-core Xtensa ESP32) and is pinned to ESP-IDF 5.1.4. This identifies the build target, not the physical module or silicon revision: no board is attached and the repository contains no verified part number/revision. Query and record each production board with `esptool.py chip_id` and `espefuse.py summary` before selecting a Secure Boot scheme or any eFuse policy. ESP32 revisions differ: ESP-IDF 5.1.4 documents Secure Boot V1 for earlier ESP32 revisions and recommends V2 for revision 3 onward.

The checked-in `sdkconfig` is a development and test configuration. `CONFIG_SMARTASSIST_DEVELOPMENT_MODE=y` keeps authentication credentials RAM-only and intentionally disables protected provisioning. Do not use this image to provision or ship devices. `sdkconfig.defaults.development` makes this intent explicit. `sdkconfig.defaults.production` selects Development Mode off, requires encrypted storage, enables release-mode Flash Encryption, and selects a larger production partition layout. Use it only after board-specific approval. Select the profile using a separate SDKCONFIG path and SDKCONFIG_DEFAULTS list, then build. The generated production sdkconfig must remain separate from the checked-in development sdkconfig.

In ESP-IDF 5.1.4, `CONFIG_NVS_ENCRYPTION` depends on `CONFIG_SECURE_FLASH_ENC_ENABLED`. The development partition table reserves `nvs` and an encrypted `nvs_keys` partition. Flash Encryption expands the bootloader; the production profile moves the partition table to `0x10000` and shifts NVS/key partitions in `partitions.production.csv` while preserving the factory app at `0x20000`. First production startup generates NVS keys into the encrypted key partition, initializes secure NVS, and verifies the key partition before allowing protected storage. Config alone does not prove encryption is active; runtime checks must pass.

Flash Encryption is disabled in the checked-in development config. Secure Boot is off in both profiles pending exact board revision and signing/update policy. Enabling Flash Encryption or Secure Boot can permanently change eFuses and make ordinary reflashing or recovery impossible. Never invoke `idf.py flash`, `idf.py efuse-*`, or a first-boot encryption flow as part of a routine build. Manufacturing requires per-device key generation and custody, a recorded eFuse summary, approved release settings and signed artifacts, a sacrificial pilot unit, and validation before scale. The production storage profile is a template, not board approval or a provisioning station.

The old `build/` directory is generated state and may contain stale compiler-launcher/cache settings. Build with the installed ESP-IDF Python/CMake/Ninja/toolchain versions from one exported environment; if that tree is locked or corrupted, use a new build directory (`idf.py -B build_verify build`) rather than deleting project inputs. This build command does not flash hardware.

For a fresh production build from an ESP-IDF 5.1.4 shell, select the production defaults and a separate generated sdkconfig path:

```bat
set SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.production
idf.py -B build_prod "-DSDKCONFIG=%CD%\build_prod\sdkconfig" -DCCACHE_ENABLE=0 build
```

This builds only. Do not run the suggested flash command until manufacturing and board security review is complete.

## Transport and platform limits

The local API uses ordinary HTTP, not HTTPS. The Wi-Fi password and pairing token are therefore not end-to-end encrypted by the HTTP transport. Compensating controls are the unique WPA2 AP secret, a five-minute random session, one-use config/reset authorization, rate-limited bad setup-password attempts, and the owner-authorized one-time Worker token. This is intended for a physically proximate commissioning session; it is not equivalent to TLS against an attacker who already knows the AP password and can capture local traffic.

Flutter uses the phone's OS Wi-Fi settings to join the AP because the current dependency set has no cross-platform API to silently join arbitrary networks. The owner must select the labeled setup SSID, accept the OS prompt to remain connected without Internet, then return to SmartAssist. Home SSID entry is manual; scanning nearby networks is not implemented. iOS local-network usage is declared in `ios/Runner/Info.plist`; Android's network security configuration allows cleartext only for `192.168.4.1` and denies it for other hosts.

## Remaining integration limits

- Cloudflare Worker pairing session creation and claim routes are reused. The Worker claim credential remains a Firebase device identity. After claim, the device uses its Firebase ID token to call `/v1/controller/mqtt-credentials`; the Worker checks the active controller identity/generation/House, creates or rotates the EMQX user, installs House-scoped allow rules plus a deny-all rule, and records only username/generation/status in Firestore. The MQTT password is stored only in protected NVS.
- The Worker requires separate `EMQX_MQTT_API_URL`, `EMQX_MQTT_API_KEY`, `EMQX_MQTT_API_SECRET`, and `EMQX_MQTT_CREDENTIAL_SEED` bindings. The credential seed must be an independently generated secret of at least 32 random bytes. It HMAC-derives a stable, high-entropy password from the controller ID, House ID, and credential generation. Retrying after a partial create/ACL failure therefore repairs the same broker identity instead of rotating its password. Do not rotate this seed without rotating/reprovisioning active controller credentials.
- EMQX must have password-based built-in authentication and built-in-database authorization enabled. Use EMQX Dedicated Deployment API `connection.apiEndpoint` ending in `/api/v5`, not the MQTT listener address. Restrict the Deployment App key to user GET/POST/PUT/DELETE and username-rule PUT/DELETE endpoints used by `emqx-device-credentials.ts`; confirm those exact paths and methods are supported by the target deployment before storing the key. Place built-in-database authorization first in the authorization chain, with no earlier authorizer that can allow a topic; the per-username `#` deny rule then blocks all topics outside the four House-scoped allowances. These settings are external and have not been verified against the live broker.
- Controller unpair completion deletes the MQTT user and ACL. Failed deletion is marked `revocation_pending` and retried by the Worker cron trigger.
- The Worker readiness endpoint confirms Firebase identity, encrypted storage, and prior MQTT credential issuance; it does not claim a live broker connection. The local setup API reports the actual MQTT socket state directly from firmware; no remote Firestore MQTT readiness is added.
- The phone verifies that the controller ID reported by the authenticated setup AP matches the `mainControllerId` in the owner's Firestore House before showing success. Android permits cleartext only to the fixed controller AP address; iOS declares local-network access. Both platforms still require the user to join the no-Internet AP through OS Wi-Fi settings.
- No Node 1/Node 2 sketches were found in the workspace. ESP-NOW compatibility is unchanged in this change but has not been tested against node hardware.
- The checked-in NVS encryption setup does not enable Flash Encryption or Secure Boot. Do not claim physical flash extraction resistance.
