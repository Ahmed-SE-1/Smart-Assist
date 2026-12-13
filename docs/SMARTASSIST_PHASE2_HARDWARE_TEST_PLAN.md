# SmartAssist Phase 2 Hardware Test Plan

## Scope and safety

Target: classic ESP32 (`IDF_TARGET=esp32`) Main Controller, ESP-IDF 5.1.4. Run this plan first with a development image and a staging House, Worker, and EMQX account. Do not enable Flash Encryption/Secure Boot, burn eFuses, or use production credentials during development tests. The plan is prepared for controlled hardware testing; no physical board or Node test has been performed as part of this Phase 2 work.

Record the board/module marking, silicon revision, firmware git revision, development profile, phone model/OS, Worker environment, broker, and test date before starting. Redact Wi-Fi passwords, setup secrets, pairing tokens, Firebase tokens, MQTT passwords, and API secrets from every capture.

For each case, fill in **Actual result** and replace **NOT TESTED** with PASS or FAIL only after executing the steps on hardware. A software unit test does not change a hardware case's status.

## A. Provisioning

### A1. Start the controller SoftAP

- **Preconditions:** Development image built for classic ESP32; valid unique 32-byte controller setup secret enrolled through the documented factory procedure; protected NVS ready; controller unclaimed; no production eFuse changes.
- **Steps:** Power the controller. Inspect the phone's Wi-Fi list and the serial log with secret redaction.
- **Expected:** Controller advertises its protected `SmartAssist-` setup network only when setup secret and protected storage are available. No secret appears in the SSID or logs.
- **Actual result:** ____________________
- **Status:** NOT TESTED

### A2. Phone connects and authenticates

- **Preconditions:** A1 passed; SmartAssist app installed; owner signed in and approved for the intended staging House; unique setup secret available from the controller label.
- **Steps:** Connect the phone to the setup network, remain connected despite the no-Internet warning, return to the app, start owner-authorized setup, and enter the setup secret.
- **Expected:** App fetches a fresh challenge and sends the versioned HMAC proof. A valid proof creates a short-lived session. The setup secret is not sent as a field, logged, or returned by the controller.
- **Actual result:** ____________________
- **Status:** NOT TESTED

### A3. Reject bad authentication and replay

- **Preconditions:** A1 passed; use a wrong setup secret first, then begin a new setup attempt.
- **Steps:** Submit the wrong secret. Capture the response with secrets redacted. Obtain a new challenge and try to resubmit the old proof; also wait beyond challenge expiry and submit that proof.
- **Expected:** Wrong, expired, and reused challenges are rejected; no usable setup session is created. Rate limiting applies. A fresh challenge can be used for a later attempt.
- **Actual result:** ____________________
- **Status:** NOT TESTED

### A4. Submit home Wi-Fi details

- **Preconditions:** A2 passed; staging 2.4 GHz Wi-Fi available; controller session still valid.
- **Steps:** Enter the staging SSID/password and submit once. Observe app progress and controller status without recording credential values.
- **Expected:** The app sends Wi-Fi configuration with the session header and owner pairing capability, without a client-selected House ID. The controller stores credentials through protected Preferences/NVS and reports Wi-Fi connection progress.
- **Actual result:** ____________________
- **Status:** NOT TESTED

### A5. Restart and recover Wi-Fi

- **Preconditions:** A4 passed.
- **Steps:** Restart the controller and observe its network connection and setup status.
- **Expected:** Stored Wi-Fi credentials survive restart in protected NVS; an already enrolled controller does not reopen unrestricted first-time provisioning.
- **Actual result:** ____________________
- **Status:** NOT TESTED

## B. Backend enrollment

### B1. Authorized enrollment and House assignment

- **Preconditions:** Staging Firebase/Worker configured; owner has an approved account and target House; controller identity is factory-enrolled; Worker secrets configured outside source control.
- **Steps:** Complete A4 and inspect the Worker/Firestore staging records using authorized tools.
- **Expected:** Controller authenticates to the Worker; the Worker assigns the controller to the authenticated owner's House. Flutter verifies the House's `mainControllerId` equals the controller ID reported by the controller. Client input cannot select another House or make a non-main controller the Main Controller.
- **Actual result:** ____________________
- **Status:** NOT TESTED

### B2. Reject unauthorized enrollment

- **Preconditions:** Separate staging controller identity that is unpaired, revoked, or not authorized for the test House.
- **Steps:** Attempt enrollment using the unauthorized identity and then attempt to supply a different House association from a modified client request.
- **Expected:** Worker rejects both attempts; no ownership mapping or credentials are issued.
- **Actual result:** ____________________
- **Status:** NOT TESTED

### B3. Worker MQTT credential issuance

- **Preconditions:** B1 passed; staging EMQX management API reachable and Worker API key/secret plus stable `EMQX_MQTT_CREDENTIAL_SEED` are configured as secrets.
- **Steps:** Complete enrollment and inspect the broker's user/ACL records without exporting passwords.
- **Expected:** Worker creates or idempotently updates a distinct username for this controller/generation and replaces its ACL with House/controller-scoped rules. Password is not returned to Flutter and is stored by firmware only in protected NVS. Failure is surfaced as setup failure, not success.
- **Actual result:** ____________________
- **Status:** NOT TESTED

## C. MQTT

### C1. Controller connection and status publishing

- **Preconditions:** B1 and B3 passed; staging broker password authentication and built-in authorization are configured.
- **Steps:** Observe broker connection and the controller's authorized status topic.
- **Expected:** Main Controller authenticates with its per-controller credential and publishes status only under its assigned House/controller topics.
- **Actual result:** ____________________
- **Status:** NOT TESTED

### C2. Authorized command and acknowledgement

- **Preconditions:** C1 passed; test command source has an explicitly authorized staging identity.
- **Steps:** Send an authorized Light or Fan command, then observe controller acknowledgement and status update.
- **Expected:** Main Controller receives the allowed command, routes it to the correct Node, and acknowledges the state through the existing MQTT routing.
- **Actual result:** ____________________
- **Status:** NOT TESTED

### C3. Cross-House denial

- **Preconditions:** Two isolated staging Houses/controllers with distinct MQTT credentials.
- **Steps:** Using House A's controller credential, attempt to publish to and subscribe to House B topics; repeat in reverse.
- **Expected:** EMQX denies cross-House publish and subscribe. Authorization uses per-user ACLs and default deny; topic naming alone is not considered enforcement.
- **Actual result:** ____________________
- **Status:** NOT TESTED

### C4. Credential revocation

- **Preconditions:** C1 passed; staging owner can unpair the test controller.
- **Steps:** Complete the authenticated unpair workflow; inspect user and ACL state, then attempt reconnect with the revoked credential.
- **Expected:** Worker removes both ACL and MQTT user. Failed partial revocation stays retryable. The revoked identity cannot reconnect or obtain new credentials while inactive.
- **Actual result:** ____________________
- **Status:** NOT TESTED

## D. Device communication

### D1. Light and Fan relay commands

- **Preconditions:** C2 passed; Main Controller and Nodes powered; relays connected to safe test loads.
- **Steps:** Send Light ON/OFF and Fan ON/OFF commands through the staging command path.
- **Expected:** Main Controller routes each command to the intended Node via existing ESP-NOW; correct relay changes state and status is acknowledged.
- **Actual result:** ____________________
- **Status:** NOT TESTED

### D2. ESP-NOW acknowledgement and MQTT status

- **Preconditions:** D1 passed; serial capture redacts identity/secrets.
- **Steps:** Observe each command, ESP-NOW response, and MQTT status update.
- **Expected:** Acknowledgement comes from the addressed Node and the corresponding state is reported under the assigned House topic.
- **Actual result:** ____________________
- **Status:** NOT TESTED

## E. PIR

### E1. PIR event routing

- **Preconditions:** Main Controller and the supported PIR Node are powered; C1 passed; PIR test area is clear.
- **Steps:** Trigger the sensor and observe the Node-to-controller ESP-NOW path and controller MQTT event.
- **Expected:** Main Controller receives the supported PIR event and publishes it to the House-scoped event topic. Flutter event display is only expected if the installed app contains the relevant event subscription/UI.
- **Actual result:** ____________________
- **Status:** NOT TESTED

## F. Recovery

### F1. Controller and Node restart

- **Preconditions:** D1 passed; staging system at known state.
- **Steps:** Restart the Main Controller, then restart a Node independently.
- **Expected:** Main Controller restores protected configuration, reenrolls/reconnects as needed, and retries MQTT credential recovery without duplicating identities. Node rejoins the existing ESP-NOW routing; state is reported after recovery.
- **Actual result:** ____________________
- **Status:** NOT TESTED

### F2. Home Wi-Fi and Internet interruption

- **Preconditions:** F1 passed; controlled access to the staging router; do not disrupt unrelated networks.
- **Steps:** Disconnect/reconnect home Wi-Fi, then separately remove Internet access while keeping the LAN available; restore Internet.
- **Expected:** Controller retries Wi-Fi/backend/MQTT recovery. ESP-NOW local controller-to-Node behavior is checked separately from cloud MQTT. After Internet restoration, authenticated enrollment/credential recovery and MQTT reconnect complete without manual credential disclosure.
- **Actual result:** ____________________
- **Status:** NOT TESTED

## Required EMQX deployment configuration

Before staging tests, verify in the actual broker dashboard:

1. Enable password authentication using the user database managed by the Worker; reject anonymous access.
2. Enable the built-in authorization source and ensure it is evaluated before any permissive/default source.
3. Confirm username-specific ACL lookup matches the Worker-created username and the correct `smartassist/<house>/<controller>/...` topic layout.
4. Keep explicit deny rules for other Houses and a final default-deny result. Remove or reorder any earlier allow-all rule.
5. Give the Worker management API key only these operations (confirm EMQX Cloud supports the intended path scoping): `GET` and `DELETE /api/v5/authentication/password_based:built_in_database/users/{username}`, `POST /api/v5/authentication/password_based:built_in_database/users`, `PUT /api/v5/authentication/password_based:built_in_database/users/{username}`, and `PUT`/`DELETE /api/v5/authorization/sources/built_in_database/rules/users/{username}`. Do not grant dashboard administration or unrelated broker APIs.
6. Configure `EMQX_API_URL` as a non-secret Worker variable and `EMQX_API_KEY`, `EMQX_API_SECRET`, and `EMQX_MQTT_CREDENTIAL_SEED` as encrypted Worker secrets. Preserve the credential seed across retries; rotate it only with an explicit credential migration plan.
7. Confirm the runtime Worker bindings and broker authorization chain from the dashboard. Repository code and local tests do not prove live settings.

## Local/offline control boundary

Controller-to-Node ESP-NOW is a local radio path and can potentially continue without Internet, subject to hardware testing. The Flutter app's command path is cloud MQTT; the repository documents that direct app MQTT credentials fail closed, and no app-to-controller local Wi-Fi command transport is implemented here. Therefore offline Flutter appliance control is **not supported or verified**. The minimum next implementation step is a separately scoped local authenticated command transport from the app to the Main Controller, with local discovery/session security, House authorization, command acknowledgements, and tests; do not expose the controller's MQTT credentials to the app.
