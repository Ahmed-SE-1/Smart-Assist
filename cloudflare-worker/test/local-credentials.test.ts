import assert from "node:assert/strict";
import test from "node:test";
import {
  controllerLocalControlPolicy,
  deriveControllerLocalSecretBytes,
  deriveUserLocalKey,
  issueControllerLocalCredential,
  issueUserLocalAccess,
  rotateOrRevokeControllerLocalCredentials,
} from "../src/local-credentials.ts";
import { SlidingWindowRateLimiter } from "../src/rate-limit.ts";
import type { Env, MqttPublishTransport, PairingSnapshot, PairingStore, PairingTransaction } from "../src/types.ts";

class Store implements PairingStore {
  readonly docs = new Map<string, Record<string, unknown>>();
  doc(collection: string, id: string): object { return { collection, id }; }
  async get(collection: string, id: string) { return this.docs.get(`${collection}/${id}`); }
  async getPath(path: string) { return this.docs.get(path); }
  async runTransaction<T>(operation: (tx: PairingTransaction) => Promise<T>): Promise<T> {
    const tx: PairingTransaction = {
      get: async (ref) => {
        const key = this.key(ref);
        const data = this.docs.get(key);
        return { exists: data !== undefined, data: () => data } satisfies PairingSnapshot;
      },
      create: (ref, data) => { this.docs.set(this.key(ref), data); },
      update: (ref, data) => {
        const key = this.key(ref);
        this.docs.set(key, { ...this.docs.get(key), ...data });
      },
    };
    return operation(tx);
  }
  private key(ref: object): string {
    const value = ref as { collection: string; id: string };
    return `${value.collection}/${value.id}`;
  }
}

class FakeMqtt implements MqttPublishTransport {
  readonly published: Array<{ topic: string; payload: string; qos: number; retain: boolean }> = [];
  async publish(topic: string, payload: string, qos: 0 | 1 | 2, retain: boolean) {
    this.published.push({ topic, payload, qos, retain });
  }
}

const env: Env = {
  FIREBASE_PROJECT_ID: "test-project",
  EMQX_MQTT_CREDENTIAL_SEED: "mqtt-seed-at-least-32-bytes-long-0001",
  LOCAL_CONTROL_CREDENTIAL_SEED: "local-seed-at-least-32-bytes-long-9999",
};

function seedReadyHouse(): Store {
  const store = new Store();
  store.docs.set("users/owner_1", {
    id: "owner_1", houseId: "house_1", role: "owner", isApproved: true,
  });
  store.docs.set("users/member_1", {
    id: "member_1", houseId: "house_1", role: "member", isApproved: true,
    assignedRoomIds: ["room_1"],
  });
  store.docs.set("users/pending_1", {
    id: "pending_1", houseId: "house_1", role: "member", isApproved: false,
    assignedRoomIds: ["room_1"],
  });
  store.docs.set("users/outsider_1", {
    id: "outsider_1", houseId: "house_other", role: "owner", isApproved: true,
  });
  store.docs.set("houses/house_1", {
    houseId: "house_1", ownerUid: "owner_1", mainControllerId: "CTRL_abcdef123456",
  });
  store.docs.set("controllers/CTRL_abcdef123456", {
    controllerId: "CTRL_abcdef123456",
    activeHouseId: "house_1",
    authCredentialStatus: "active",
    authCredentialGeneration: 2,
    pairingReadiness: "cloud_ready",
  });
  store.docs.set("houses/house_1/rooms/room_1", { mqttNodeId: "ROOM1_NODE" });
  store.docs.set("houses/house_1/rooms/room_2", { mqttNodeId: "ROOM2_NODE" });
  return store;
}

test("controller local credential issuance is idempotent, distinct from MQTT seed, and fails closed", async () => {
  const store = seedReadyHouse();
  const now = new Date("2026-12-09T12:00:00Z");
  const first = await issueControllerLocalCredential({
    env, store, controllerId: "CTRL_abcdef123456", houseId: "house_1", credentialGeneration: 2, now,
  });
  const second = await issueControllerLocalCredential({
    env, store, controllerId: "CTRL_abcdef123456", houseId: "house_1", credentialGeneration: 2, now,
  });
  assert.equal(first.localCredentialGeneration, 1);
  assert.equal(first.localSecret, second.localSecret);
  assert.equal(first.localSecret.length, 43);

  await assert.rejects(
    issueControllerLocalCredential({
      env: { FIREBASE_PROJECT_ID: "test-project" },
      store, controllerId: "CTRL_abcdef123456", houseId: "house_1", credentialGeneration: 2, now,
    }),
    /Local control credential service is not configured/,
  );

  await assert.rejects(
    issueControllerLocalCredential({
      env, store, controllerId: "CTRL_abcdef123456", houseId: "house_other", credentialGeneration: 2, now,
    }),
    /Controller assignment is not active/,
  );
});

test("user local access grant enforces house, approval, room scope, and never exposes controller secret", async () => {
  const store = seedReadyHouse();
  const now = new Date("2026-12-09T12:00:00Z");
  await assert.rejects(
    issueUserLocalAccess({
      env, store, uid: "owner_1", houseId: "house_1", controllerId: "CTRL_abcdef123456", now,
    }),
    /Controller local credentials are not enrolled yet/,
  );

  const ctrlCred = await issueControllerLocalCredential({
    env, store, controllerId: "CTRL_abcdef123456", houseId: "house_1", credentialGeneration: 2, now,
  });

  const ownerAccess = await issueUserLocalAccess({
    env, store, uid: "owner_1", houseId: "house_1", controllerId: "CTRL_abcdef123456", now,
  });
  assert.equal(ownerAccess.grant.role, "owner");
  assert.deepEqual(ownerAccess.grant.allowedNodeIds, ["*"]);
  assert.equal(ownerAccess.grant.localGeneration, 1);
  assert.notEqual(ownerAccess.userKey, ctrlCred.localSecret);
  assert.equal(ownerAccess.discovery.hostname, "smartassist-abcdef123456");

  const ctrlBytes = await deriveControllerLocalSecretBytes(env, "CTRL_abcdef123456", "house_1", 1);
  assert.equal(await deriveUserLocalKey(ctrlBytes, ownerAccess.grant), ownerAccess.userKey);

  const memberAccess = await issueUserLocalAccess({
    env, store, uid: "member_1", houseId: "house_1", controllerId: "CTRL_abcdef123456", now,
  });
  assert.equal(memberAccess.grant.role, "member");
  assert.deepEqual(memberAccess.grant.allowedNodeIds, ["ROOM1_NODE"]);
  assert.equal(memberAccess.grant.allowedNodesCsv, "ROOM1_NODE");

  await assert.rejects(
    issueUserLocalAccess({
      env, store, uid: "pending_1", houseId: "house_1", controllerId: "CTRL_abcdef123456", now,
    }),
    /Approved House membership is required/,
  );
  await assert.rejects(
    issueUserLocalAccess({
      env, store, uid: "outsider_1", houseId: "house_1", controllerId: "CTRL_abcdef123456", now,
    }),
    /Approved House membership is required/,
  );
  await assert.rejects(
    issueUserLocalAccess({
      env, store, uid: "owner_1", houseId: "house_1", controllerId: "CTRL_111122223333", now,
    }),
    /paired controller is not ready/,
  );
});

test("rotation and revocation increment generation, notify controller control topic, and reject non-owners", async () => {
  const store = seedReadyHouse();
  const mqtt = new FakeMqtt();
  const t1 = new Date("2026-12-09T12:00:00Z");
  await issueControllerLocalCredential({
    env, store, controllerId: "CTRL_abcdef123456", houseId: "house_1", credentialGeneration: 2, now: t1,
  });

  await assert.rejects(
    rotateOrRevokeControllerLocalCredentials({
      store, mqtt, uid: "member_1", houseId: "house_1", controllerId: "CTRL_abcdef123456", disable: false, now: t1,
    }),
    /Approved House owner access is required/,
  );

  const t2 = new Date("2026-12-09T12:05:00Z");
  const rotated = await rotateOrRevokeControllerLocalCredentials({
    store, mqtt, uid: "owner_1", houseId: "house_1", controllerId: "CTRL_abcdef123456", disable: false, now: t2,
  });
  assert.equal(rotated.localCredentialGeneration, 2);
  assert.equal(rotated.status, "active");
  assert.equal(mqtt.published.length, 1);
  assert.equal(mqtt.published[0].topic, "smartassist/house_1/controllers/CTRL_abcdef123456/control");
  const rotateMsg = JSON.parse(mqtt.published[0].payload) as Record<string, unknown>;
  assert.equal(rotateMsg.type, "local_control");
  assert.equal(rotateMsg.action, "rotate");
  assert.equal(rotateMsg.localGeneration, 2);

  const refreshedCtrl = await issueControllerLocalCredential({
    env, store, controllerId: "CTRL_abcdef123456", houseId: "house_1", credentialGeneration: 2, now: t2,
  });
  assert.equal(refreshedCtrl.localCredentialGeneration, 2);

  const t3 = new Date("2026-12-09T12:10:00Z");
  const revoked = await rotateOrRevokeControllerLocalCredentials({
    store, mqtt, uid: "owner_1", houseId: "house_1", controllerId: "CTRL_abcdef123456", disable: true, now: t3,
  });
  assert.equal(revoked.localCredentialGeneration, 3);
  assert.equal(revoked.status, "revoked");
  await assert.rejects(
    issueUserLocalAccess({
      env, store, uid: "owner_1", houseId: "house_1", controllerId: "CTRL_abcdef123456", now: t3,
    }),
    /Local control is disabled by the House owner/,
  );
});

test("owner disable sticks for the controller until the owner rotates again", async () => {
  const store = seedReadyHouse();
  const t1 = new Date("2026-12-09T12:00:00Z");
  await issueControllerLocalCredential({
    env, store, controllerId: "CTRL_abcdef123456", houseId: "house_1", credentialGeneration: 2, now: t1,
  });
  await rotateOrRevokeControllerLocalCredentials({
    store, uid: "owner_1", houseId: "house_1", controllerId: "CTRL_abcdef123456", disable: true, now: t1,
  });
  // The controller cannot silently re-enable local control by fetching again.
  await assert.rejects(
    issueControllerLocalCredential({
      env, store, controllerId: "CTRL_abcdef123456", houseId: "house_1", credentialGeneration: 2, now: t1,
    }),
    /disabled by the House owner/,
  );
  assert.equal(controllerLocalControlPolicy(store.docs.get("controllers/CTRL_abcdef123456"))?.status, "revoked");

  const rotated = await rotateOrRevokeControllerLocalCredentials({
    store, uid: "owner_1", houseId: "house_1", controllerId: "CTRL_abcdef123456", disable: false, now: t1,
  });
  assert.equal(rotated.status, "active");
  const policy = controllerLocalControlPolicy(store.docs.get("controllers/CTRL_abcdef123456"));
  assert.equal(policy?.status, "active");
  assert.equal(policy?.localGeneration, rotated.localCredentialGeneration);
  const reissued = await issueControllerLocalCredential({
    env, store, controllerId: "CTRL_abcdef123456", houseId: "house_1", credentialGeneration: 2, now: t1,
  });
  assert.equal(reissued.localCredentialGeneration, rotated.localCredentialGeneration);
});

test("an unpair revocation is reported as inactive so a re-paired controller can enroll", () => {
  assert.equal(controllerLocalControlPolicy(undefined), null);
  assert.equal(controllerLocalControlPolicy({ localCredentialGeneration: "x" }), null);
  assert.deepEqual(controllerLocalControlPolicy({
    localCredentialGeneration: 4, localCredentialStatus: "revoked", localMinIssuedAt: 99,
    localControlDisabledByOwner: false,
  }), { localGeneration: 4, status: "inactive", minIssuedAt: 99 });
});

test("sliding window rate limiter enforces per-key limits and expires old events", () => {
  const limiter = new SlidingWindowRateLimiter(16);
  limiter.consume("user:1", 2, 1000, 100);
  limiter.consume("user:1", 2, 1000, 200);
  assert.throws(() => limiter.consume("user:1", 2, 1000, 500), /Too many requests/);
  limiter.consume("user:1", 2, 1000, 1200);
});
