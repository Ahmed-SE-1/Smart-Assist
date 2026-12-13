# SmartAssist Local and Remote Controller Control

## Implemented remote command flow

Relay commands use the authenticated Worker endpoint
`POST /v1/controller/commands`. The Worker verifies the Firebase user, approved
House membership, member room assignment, paired controller readiness, and the
stored device/room/node/channel mapping before publishing to the controller's
existing House-scoped MQTT command topic. Worker-issued per-controller MQTT
credentials and the existing House topic ACL remain the controller's broker
boundary.

The app creates a UUID command ID and sends it unchanged through the Worker.
The Worker reserves that ID in Firestore before publishing; a retry of the same
ID will not publish a second time. The ESP32 also keeps a bounded in-memory
duplicate cache before forwarding accepted command payloads over ESP-NOW. The
Worker returns `queued` to mean broker publish completed. The app displays this
as pending and does not change confirmed device state. Neither Worker publish
nor ESP-NOW send proves that a relay changed state.

Direct app-to-EMQX publish remains available only through the existing
explicitly enabled debug configuration when the Worker URL is absent. The app
does not fall back to this route after a request may have reached the Worker or
after a timeout/unknown outcome.

## Local/offline control status: blocked

Phone-to-controller local control is not enabled. The current BLE GATT pairing
characteristic is writable without link encryption, authenticated bonding, or
an authenticated out-of-band confirmation. It cannot safely carry a durable
controller control credential. The current provisioning SoftAP challenge is
scoped to provisioning and must not be reused as a control credential.

No local credential enrollment, rotation, revocation, discovery, or command
endpoint is shipped. The unsafe attempted BLE key handoff and HTTP endpoint
were removed. Enabling local control requires a secure enrollment ceremony
that binds an app credential to the controller and House, protected controller
storage, revocation tied to unpairing, authenticated local transport, replay
protection, and dedicated app/controller tests.

## Acknowledgement and hardware limits

The repository has Main Controller firmware but no ESP32 Node firmware. The
Main Controller forwards relay commands over ESP-NOW; the available Node event
path handles PIR events and has no correlated relay acknowledgement or
confirmed relay-state report. Therefore:

- `queued` means the Worker completed broker publishing.
- ESP-NOW send success means only that the frame was accepted by the local
  radio stack.
- Neither result means physical actuation succeeded.
- Confirmed state must remain unchanged until a reliable state report exists.

This change has not been tested against ESP32 hardware. Do not treat it as
hardware readiness or offline control.

## Verification

The Worker command authorization, invalid mapping, and duplicate reservation
tests are in `cloudflare-worker/test/device-command.test.ts`. Flutter tests
cover command submission to Worker and pre-dispatch rejection of an unassigned
member. Local path tests are intentionally absent because no safe local path is
implemented.
