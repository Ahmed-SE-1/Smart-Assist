import assert from "node:assert/strict";
import test from "node:test";
import {
  COMMAND_RESULT_TIMEOUT_MS, completeDeviceCommand, effectiveCommandStatus,
  getDeviceCommandStatus, recordControllerCommandResults, recordControllerNodeStates,
  reserveDeviceCommand, validateControllerReport, validateDeviceCommandAuthorization,
  validateDeviceCommandInput,
} from "../src/device-command.ts";
import type { PairingSnapshot, PairingStore, PairingTransaction } from "../src/types.ts";

/** In-memory Firestore double: `values` holds point reads, `docs` holds transactional docs. */
class Store implements PairingStore {
  readonly docs = new Map<string, Record<string, unknown>>();
  readonly values = new Map<string, Record<string, unknown>>();
  doc(collection: string, id: string): object { return { collection, id }; }
  async get(collection: string, id: string) {
    return this.docs.get(`${collection}/${id}`) ?? this.values.get(`${collection}/${id}`);
  }
  async getPath(path: string) { return this.docs.get(path) ?? this.values.get(path); }
  async query(collection: string, structuredQuery: Record<string, unknown>, parentPath?: string) {
    const prefix = `${parentPath ? `${parentPath}/` : ""}${collection}/`;
    const filters = collectFilters(structuredQuery.where as Record<string, unknown>);
    const rows: Array<{ id: string; data: Record<string, unknown> }> = [];
    for (const [key, data] of [...this.values, ...this.docs]) {
      if (!key.startsWith(prefix) || key.slice(prefix.length).includes("/")) continue;
      if (filters.every(([field, value]) => data[field] === value)) {
        rows.push({ id: key.slice(prefix.length), data });
      }
    }
    return rows;
  }
  async runTransaction<T>(operation: (tx: PairingTransaction) => Promise<T>): Promise<T> {
    const tx: PairingTransaction = {
      get: async (ref) => {
        const key = this.key(ref);
        const data = this.docs.get(key) ?? this.values.get(key);
        return { exists: data !== undefined, data: () => data } satisfies PairingSnapshot;
      },
      create: (ref, data) => { this.docs.set(this.key(ref), data); },
      update: (ref, data) => {
        const key = this.key(ref);
        this.docs.set(key, { ...(this.docs.get(key) ?? this.values.get(key)), ...data });
      },
    };
    return operation(tx);
  }
  private key(ref: object): string {
    const value = ref as { collection?: string; id?: string; path?: string };
    return value.path ?? `${value.collection}/${value.id}`;
  }
}

function collectFilters(where: Record<string, unknown> | undefined): Array<[string, unknown]> {
  if (!where) return [];
  const one = (f: Record<string, any>): [string, unknown] => {
    const v = f.value;
    const value = "stringValue" in v ? v.stringValue : "integerValue" in v ? Number(v.integerValue) : v;
    return [f.field.fieldPath, value];
  };
  if (where.fieldFilter) return [one(where.fieldFilter as Record<string, any>)];
  const composite = where.compositeFilter as { filters: Array<{ fieldFilter: Record<string, any> }> };
  return composite.filters.map(f => one(f.fieldFilter));
}

const input = {
  commandId: "123e4567-e89b-42d3-a456-426614174000",
  houseId: "house_1", controllerId: "CTRL_abcdef123456", roomId: "room_1",
  nodeId: "ROOM1_NODE", deviceId: "light_1", channel: 2, state: "ON" as const,
};
const t0 = new Date("2026-01-01T00:00:00Z");
const at = (ms: number) => new Date(t0.getTime() + ms);

function authorizedStore(): Store {
  const store = new Store();
  store.values.set("users/owner_1", {
    id: "owner_1", houseId: "house_1", role: "owner", isApproved: true,
  });
  store.values.set("users/member_1", {
    id: "member_1", houseId: "house_1", role: "member", isApproved: true,
    assignedRoomIds: ["room_2"],
  });
  store.values.set("users/stranger", {
    id: "stranger", houseId: "house_2", role: "owner", isApproved: true,
  });
  store.values.set("houses/house_1", {
    houseId: "house_1", ownerUid: "owner_1", mainControllerId: "CTRL_abcdef123456",
  });
  store.values.set("controllers/CTRL_abcdef123456", {
    controllerId: "CTRL_abcdef123456", activeHouseId: "house_1",
    authCredentialStatus: "active", pairingReadiness: "cloud_ready",
  });
  store.values.set("houses/house_1/devices/light_1", {
    id: "light_1", roomId: "room_1", type: "light", channel: 2, isOn: false,
  });
  store.values.set("houses/house_1/rooms/room_1", { mqttNodeId: "ROOM1_NODE" });
  return store;
}

const owner = { ...input, uid: "owner_1" };

test("device command input is bound to authenticated UID and validates fields", () => {
  assert.deepEqual(validateDeviceCommandInput(input, "owner_1"), owner);
  for (const bad of [
    { channel: 3 }, { channel: 0 }, { state: "TOGGLE" }, { nodeId: "ROOM3_NODE" },
    { commandId: "not-a-uuid" }, { controllerId: "CTRL_XYZ" }, { houseId: "a/b" },
    { deviceId: "" }, { roomId: 7 },
  ]) {
    assert.throws(() => validateDeviceCommandInput({ ...input, ...bad }, "owner_1"),
      /Device command is invalid/, JSON.stringify(bad));
  }
});

test("approved owner can command only a matching registered relay", async () => {
  const store = authorizedStore();
  await validateDeviceCommandAuthorization(store, owner);
  await assert.rejects(
    validateDeviceCommandAuthorization(store, { ...owner, deviceId: "other" }),
    /Device, Room, and Node assignment do not match/,
  );
  await assert.rejects(
    validateDeviceCommandAuthorization(store, { ...owner, nodeId: "ROOM2_NODE" }),
    /Device, Room, and Node assignment do not match/,
  );
  await assert.rejects(
    validateDeviceCommandAuthorization(store, { ...owner, channel: 1 }),
    /Device, Room, and Node assignment do not match/,
  );
});

test("member outside the Room, foreign House and unready controller are rejected", async () => {
  const store = authorizedStore();
  await assert.rejects(
    validateDeviceCommandAuthorization(store, { ...input, uid: "member_1" }),
    /Approved House access/,
  );
  await assert.rejects(
    validateDeviceCommandAuthorization(store, { ...input, uid: "stranger" }),
    /Approved House access/,
  );
  store.values.set("controllers/CTRL_abcdef123456", {
    controllerId: "CTRL_abcdef123456", activeHouseId: "house_1",
    authCredentialStatus: "revoked", pairingReadiness: "cloud_ready",
  });
  await assert.rejects(validateDeviceCommandAuthorization(store, owner), /not ready for commands/);
  store.values.set("controllers/CTRL_abcdef123456", {
    controllerId: "CTRL_abcdef123456", activeHouseId: "house_1",
    authCredentialStatus: "active", pairingReadiness: "cloud_ready",
    pendingUnpairOperationId: "op",
  });
  await assert.rejects(validateDeviceCommandAuthorization(store, owner), /not ready for commands/);
});

test("command ID reservation prevents replay from publishing twice", async () => {
  const store = authorizedStore();
  const first = await reserveDeviceCommand(store, owner, t0);
  const replay = await reserveDeviceCommand(store, owner, at(1000));
  assert.deepEqual(first, { publish: true, status: "authorized" });
  // Still dispatching in another request: ambiguous to the replaying caller.
  assert.deepEqual(replay, { publish: false, status: "unknown" });
  assert.equal(await completeDeviceCommand(store, owner, "published", at(10)), "published");
  assert.deepEqual(await reserveDeviceCommand(store, owner, at(2000)), { publish: false, status: "published" });
});

test("reusing a command ID for a different request is rejected", async () => {
  const store = authorizedStore();
  await reserveDeviceCommand(store, owner, t0);
  await assert.rejects(reserveDeviceCommand(store, { ...owner, state: "OFF" }, t0), /already used/);
  await assert.rejects(reserveDeviceCommand(store, { ...owner, uid: "member_1" }, t0), /already used/);
});

test("publish never reports executed; timeout and stale dispatch are derived on read", () => {
  assert.equal(effectiveCommandStatus({ status: "published", publishedAt: t0 }, at(1000)), "published");
  assert.equal(effectiveCommandStatus({ status: "published", publishedAt: t0 },
    at(COMMAND_RESULT_TIMEOUT_MS + 1)), "timeout");
  assert.equal(effectiveCommandStatus({ status: "accepted", acceptedAt: t0 },
    at(COMMAND_RESULT_TIMEOUT_MS + 1)), "timeout");
  assert.equal(effectiveCommandStatus({ status: "authorized", authorizedAt: t0 }, at(31_000)), "unknown");
  assert.equal(effectiveCommandStatus({ status: "executed", executedAt: t0 }, at(999_999)), "executed");
  // Legacy records written before this lifecycle.
  assert.equal(effectiveCommandStatus({ status: "queued", updatedAt: t0 }, at(1)), "published");
  assert.equal(effectiveCommandStatus({ status: "dispatching", createdAt: t0 }, at(1)), "authorized");
});

test("controller results advance the lifecycle and sync confirmed device state", async () => {
  const store = authorizedStore();
  await reserveDeviceCommand(store, owner, t0);
  await completeDeviceCommand(store, owner, "published", at(5));
  const accepted = await recordControllerCommandResults(store, input.controllerId, "house_1", [
    { commandId: input.commandId, status: "accepted", nodeId: "ROOM1_NODE", channel: 2 },
  ], at(100));
  assert.deepEqual(accepted, [{ commandId: input.commandId, applied: true, status: "accepted" }]);
  assert.equal(store.docs.get("houses/house_1/devices/light_1"), undefined, "accepted must not change state");

  const executed = await recordControllerCommandResults(store, input.controllerId, "house_1", [
    { commandId: input.commandId, status: "executed", nodeId: "ROOM1_NODE", channel: 2, confirmedState: "ON" },
  ], at(200));
  assert.equal(executed[0].status, "executed");
  assert.equal(store.docs.get("houses/house_1/devices/light_1")?.isOn, true);
  // Executed is terminal: a later failure cannot rewrite it.
  const late = await recordControllerCommandResults(store, input.controllerId, "house_1", [
    { commandId: input.commandId, status: "failed", nodeId: "ROOM1_NODE", channel: 2, errorCode: "node-rejected" },
  ], at(300));
  assert.deepEqual(late, [{ commandId: input.commandId, applied: false, status: "executed" }]);
});

test("a late Node acknowledgement after timeout still records execution", async () => {
  const store = authorizedStore();
  await reserveDeviceCommand(store, owner, t0);
  await completeDeviceCommand(store, owner, "published", t0);
  await recordControllerCommandResults(store, input.controllerId, "house_1", [
    { commandId: input.commandId, status: "timeout", nodeId: "ROOM1_NODE", channel: 2, errorCode: "node-ack-timeout" },
  ], at(2000));
  const after = await recordControllerCommandResults(store, input.controllerId, "house_1", [
    { commandId: input.commandId, status: "executed", nodeId: "ROOM1_NODE", channel: 2, confirmedState: "ON" },
  ], at(3000));
  assert.equal(after[0].status, "executed");
});

test("executed with a contradicting confirmed state is recorded as failed", async () => {
  const store = authorizedStore();
  await reserveDeviceCommand(store, owner, t0);
  await completeDeviceCommand(store, owner, "published", t0);
  const result = await recordControllerCommandResults(store, input.controllerId, "house_1", [
    { commandId: input.commandId, status: "executed", nodeId: "ROOM1_NODE", channel: 2, confirmedState: "OFF" },
  ], at(100));
  assert.equal(result[0].status, "failed");
  assert.equal(store.docs.get(`deviceCommandRequests/${input.commandId}`)?.errorCode, "state-mismatch");
});

test("another controller, House, node or channel cannot report a command", async () => {
  const store = authorizedStore();
  await reserveDeviceCommand(store, owner, t0);
  for (const [controllerId, houseId, nodeId, channel] of [
    ["CTRL_000000000000", "house_1", "ROOM1_NODE", 2],
    [input.controllerId, "house_2", "ROOM1_NODE", 2],
    [input.controllerId, "house_1", "ROOM2_NODE", 2],
    [input.controllerId, "house_1", "ROOM1_NODE", 1],
  ] as const) {
    const result = await recordControllerCommandResults(store, controllerId, houseId, [
      { commandId: input.commandId, status: "executed", nodeId, channel, confirmedState: "ON" },
    ], at(100));
    assert.deepEqual(result, [{ commandId: input.commandId, applied: false, status: "rejected" }]);
  }
  assert.equal(store.docs.get("houses/house_1/devices/light_1"), undefined);
});

test("unknown command IDs reported by a controller are rejected", async () => {
  const store = authorizedStore();
  const result = await recordControllerCommandResults(store, input.controllerId, "house_1", [
    { commandId: "223e4567-e89b-42d3-a456-426614174000", status: "accepted", nodeId: "ROOM1_NODE", channel: 2 },
  ], t0);
  assert.equal(result[0].status, "rejected");
});

test("controller report validation rejects malformed input", () => {
  const ok = { commandId: input.commandId, status: "accepted", nodeId: "ROOM1_NODE", channel: 2 };
  assert.equal(validateControllerReport({ results: [ok] }).results.length, 1);
  for (const bad of [
    {}, { results: [] }, { results: "x" },
    { results: [{ ...ok, status: "published" }] },
    { results: [{ ...ok, status: "executed" }] },  // executed requires confirmedState
    { results: [{ ...ok, nodeId: "ROOM9_NODE" }] },
    { results: [{ ...ok, errorCode: "Has Spaces" }] },
    { results: Array.from({ length: 9 }, () => ok) },
    { states: [{ nodeId: "ROOM1_NODE", channel: 2, state: "ON", cause: "magic" }] },
  ]) {
    assert.throws(() => validateControllerReport(bad as Record<string, unknown>), /invalid/, JSON.stringify(bad));
  }
});

test("unsolicited node state reports update only devices mapped to that node and channel", async () => {
  const store = authorizedStore();
  store.values.set("houses/house_1/rooms/room_2", { mqttNodeId: "ROOM2_NODE" });
  store.values.set("houses/house_1/devices/fan_1", { id: "fan_1", roomId: "room_1", type: "fan", channel: 1 });
  store.values.set("houses/house_1/devices/light_2", { id: "light_2", roomId: "room_2", type: "light", channel: 2 });
  const updated = await recordControllerNodeStates(store, "house_1", [
    { nodeId: "ROOM1_NODE", channel: 2, state: "ON", cause: "pir" },
  ]);
  assert.equal(updated, 1);
  assert.equal(store.docs.get("houses/house_1/devices/light_1")?.isOn, true);
  assert.equal(store.docs.get("houses/house_1/devices/fan_1"), undefined);
  assert.equal(store.docs.get("houses/house_1/devices/light_2"), undefined);
});

test("command status is visible to the requester and House owner only", async () => {
  const store = authorizedStore();
  store.values.set("users/member_1", {
    id: "member_1", houseId: "house_1", role: "member", isApproved: true, assignedRoomIds: ["room_1"],
  });
  const memberCommand = { ...input, uid: "member_1" };
  await reserveDeviceCommand(store, memberCommand, t0);
  await completeDeviceCommand(store, memberCommand, "published", t0);
  const mine = await getDeviceCommandStatus(store, "member_1", input.commandId, at(10));
  assert.equal(mine.status, "published");
  assert.equal(mine.requestedState, "ON");
  assert.equal((await getDeviceCommandStatus(store, "owner_1", input.commandId, at(10))).status, "published");
  await assert.rejects(getDeviceCommandStatus(store, "stranger", input.commandId, at(10)), /not found/);
  await assert.rejects(getDeviceCommandStatus(store, "owner_1", "nope", at(10)), /invalid/);
  assert.equal((await getDeviceCommandStatus(store, "member_1", input.commandId,
    at(COMMAND_RESULT_TIMEOUT_MS + 5))).status, "timeout");
});
