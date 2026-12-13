# Main Controller ↔ Room Node ESP-NOW Contract (Phase 3)

This repository contains the Main Controller firmware only. **No Room Node
firmware exists here.** This document is the contract a Node must implement so
the controller can report a command as `executed`. Until a Node implements the
acknowledgement below, every remote or local relay command will end as
`timeout` (`node-ack-timeout`) — never as `executed`.

## Peers

| Node index | Node ID      | MAC constant in `MainController.ino` | Relay channels |
|------------|--------------|--------------------------------------|----------------|
| 1          | `ROOM1_NODE` | `NODE1_MAC`                          | 1 = fan, 2 = light |
| 2          | `ROOM2_NODE` | `NODE2_MAC`                          | 1 = fan, 2 = light |

Frames from any other MAC are dropped. Channel `0` means "all channels".

## Controller → Node: relay command (unchanged from Phase 2)

Bare JSON, at most 250 bytes, no prefix:

```json
{"cmdId":"123e4567-e89b-42d3-a456-426614174000","channel":2,"state":"ON"}
```

- `cmdId`: 32–64 safe characters (`[A-Za-z0-9_-]`); UUIDv4 for remote commands.
- `channel`: `0`, `1` or `2`.
- `state`: `"ON"` or `"OFF"`.

The controller de-duplicates by `cmdId` (last 32 IDs) and never re-sends a
command ID it already forwarded. A Node should still ignore a repeated `cmdId`
it already executed and re-send its acknowledgement.

## Node → Controller: relay acknowledgement (new)

Prefix `ACK:` followed by JSON, total at most 250 bytes:

```
ACK:{"cmdId":"123e4567-e89b-42d3-a456-426614174000","channel":2,"state":"ON","ok":true}
```

| Field     | Meaning |
|-----------|---------|
| `cmdId`   | The command ID being acknowledged (must match exactly). |
| `channel` | The channel the Node acted on (must match the command). |
| `state`   | The relay state **read back after switching** (`"ON"`/`"OFF"`). |
| `ok`      | `true` if the Node applied the command; `false` if it refused. Missing = `true`. |

Rules enforced by the controller (`CommandEngine::onNodeAckJson`):

- The ACK must come from the same Node MAC the command was sent to and carry
  the same channel; otherwise it is ignored.
- `ok:true` and `state` equal to the requested state → `executed`.
- `ok:false` → `failed` / `node-rejected`.
- `ok:true` with a different `state` → `failed` / `state-mismatch`.
- The ACK should arrive within **1.5 s** of the command. If the MAC-layer send
  succeeded but no ACK arrived, the command is reported `timeout` /
  `node-ack-timeout`. If the MAC-layer send failed, it is `failed` /
  `node-unreachable`.
- A late ACK (after the timeout was reported) is still forwarded to the Worker,
  which records `executed` and updates the device state.
- A duplicate ACK for a finished command is ignored.

## Node → Controller: PIR event (unchanged)

`PIR_EVENT:{json}` is accepted **only from Node 2**, exactly as in Phase 2. The
controller still publishes it to `smartassist/{houseId}/ROOM2_NODE/events` and
now also reports the resulting light state to the Worker
(`POST /v1/controller/command-results`, cause `pir`) so the app's Firestore view
stays correct without MQTT credentials in the app.

## What the controller does with results

- Remote (Worker) commands: result reported to
  `POST /v1/controller/command-results` (batched, retried with backoff).
- Local commands: the encrypted local response carries the result; an
  `executed` local command is also reported as a Node state (cause `local`).
- Every ACK is also published as a `relay_state` event on the Node's existing
  `events` topic for debug MQTT clients.

## Minimal Node implementation checklist

1. Register the Main Controller MAC as an ESP-NOW peer (same Wi-Fi channel).
2. In the receive callback, parse the bare JSON command; validate fields.
3. Switch the relay(s) for `channel` (0 = both), then read the GPIO back.
4. Send `ACK:{...}` with the read-back state and `ok`.
5. Keep a short list of recent `cmdId`s; on a repeat, do not toggle again, just
   re-send the ACK.
