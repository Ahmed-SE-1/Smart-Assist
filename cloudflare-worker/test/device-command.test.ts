import assert from "node:assert/strict";
import test from "node:test";
import {
  reserveDeviceCommand, validateDeviceCommandAuthorization,
  validateDeviceCommandInput,
} from "../src/device-command.ts";
import type { PairingSnapshot, PairingStore, PairingTransaction } from "../src/types.ts";

class Store implements PairingStore {
  readonly docs = new Map<string, Record<string, unknown>>();
  readonly values = new Map<string, Record<string, unknown>>();
  doc(collection: string, id: string): object { return { collection, id }; }
  async get(collection: string, id: string) { return this.values.get(`${collection}/${id}`); }
  async getPath(path: string) { return this.values.get(path); }
  async runTransaction<T>(operation: (tx: PairingTransaction) => Promise<T>): Promise<T> {
    const tx: PairingTransaction = {
      get: async (ref) => {
        const key = this.key(ref);
        const data = this.docs.get(key);
        return { exists: data !== undefined, data: () => data } satisfies PairingSnapshot;
      },
      create: (ref, data) => { this.docs.set(this.key(ref), data); },
      update: (ref, data) => { this.docs.set(this.key(ref), { ...this.docs.get(this.key(ref)), ...data }); },
    };
    return operation(tx);
  }
  private key(ref: object): string {
    const value = ref as { collection: string; id: string };
    return `${value.collection}/${value.id}`;
  }
}

const input = {
  commandId: "123e4567-e89b-42d3-a456-426614174000",
  houseId: "house_1", controllerId: "CTRL_abcdef123456", roomId: "room_1",
  nodeId: "ROOM1_NODE", deviceId: "light_1", channel: 2, state: "ON" as const,
};

function authorizedStore(): Store {
  const store = new Store();
  store.values.set("users/owner_1", {
    id: "owner_1", houseId: "house_1", role: "owner", isApproved: true,
  });
  store.values.set("houses/house_1", {
    houseId: "house_1", ownerUid: "owner_1", mainControllerId: "CTRL_abcdef123456",
  });
  store.values.set("controllers/CTRL_abcdef123456", {
    controllerId: "CTRL_abcdef123456", activeHouseId: "house_1",
    authCredentialStatus: "active", pairingReadiness: "cloud_ready",
  });
  store.values.set("houses/house_1/devices/light_1", {
    roomId: "room_1", type: "light", channel: 2,
  });
  store.values.set("houses/house_1/rooms/room_1", { mqttNodeId: "ROOM1_NODE" });
  return store;
}

test("device command input is bound to authenticated UID and validates fields", () => {
  assert.deepEqual(validateDeviceCommandInput(input, "owner_1"), {
    ...input, uid: "owner_1",
  });
  assert.throws(() => validateDeviceCommandInput({ ...input, channel: 3 }, "owner_1"),
    /Device command is invalid/);
});

test("approved owner can command only a matching registered relay", async () => {
  const store = authorizedStore();
  await validateDeviceCommandAuthorization(store, { ...input, uid: "owner_1" });
  await assert.rejects(
    validateDeviceCommandAuthorization(store, { ...input, uid: "owner_1", deviceId: "other" }),
    /Device, Room, and Node assignment do not match/,
  );
});

test("command ID reservation prevents replay from publishing twice", async () => {
  const store = authorizedStore();
  const command = { ...input, uid: "owner_1" };
  const first = await reserveDeviceCommand(store, command, new Date("2026-01-01T00:00:00Z"));
  const replay = await reserveDeviceCommand(store, command, new Date("2026-01-01T00:00:01Z"));
  assert.deepEqual(first, { publish: true, status: "dispatching" });
  assert.deepEqual(replay, { publish: false, status: "unknown" });
});
