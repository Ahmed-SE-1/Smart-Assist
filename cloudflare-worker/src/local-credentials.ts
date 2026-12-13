import { ApiError } from "./errors.ts";
import { assertMqttHouseAssignment } from "./mqtt-house-scope.ts";
import type { Env, MqttPublishTransport, PairingStore } from "./types.ts";

export const DEFAULT_LOCAL_GRANT_TTL_SECONDS = 7 * 24 * 60 * 60;
export const LOCAL_DISCOVERY_PORT = 8443;
export const LOCAL_DISCOVERY_SERVICE_TYPE = "_smartassist._tcp";

export interface LocalControlGrant {
  v: 1;
  grantId: string;
  uid: string;
  houseId: string;
  controllerId: string;
  role: "owner" | "member";
  allowedNodeIds: string[];
  allowedRoomIds: string[];
  allowedNodesCsv: string;
  localGeneration: number;
  issuedAt: number;
  expiresAt: number;
}

export interface IssuedControllerLocalCredential {
  houseId: string;
  controllerId: string;
  localCredentialGeneration: number;
  minIssuedAt: number;
  localSecret: string;
}

export interface IssuedUserLocalAccess {
  grant: LocalControlGrant;
  userKey: string;
  discovery: {
    serviceType: string;
    hostname: string;
    port: number;
  };
}

export interface LocalCredentialRotationResult {
  houseId: string;
  controllerId: string;
  localCredentialGeneration: number;
  status: "active" | "revoked";
  minIssuedAt: number;
}

/**
 * Local-control policy reported to the controller on each poll.
 * "revoked" is reported only for an owner disable; a revocation left by a
 * completed unpair is "inactive" so a later re-pairing can enroll again.
 */
export function controllerLocalControlPolicy(
  controller: Record<string, unknown> | undefined,
): { localGeneration: number; status: "active" | "revoked" | "inactive"; minIssuedAt: number } | null {
  const generation = controller?.localCredentialGeneration;
  if (typeof generation !== "number" || !Number.isInteger(generation)) return null;
  const minIssuedAt = typeof controller?.localMinIssuedAt === "number" &&
      Number.isInteger(controller.localMinIssuedAt)
    ? controller.localMinIssuedAt
    : 0;
  const status = controller?.localControlDisabledByOwner === true
    ? "revoked"
    : controller?.localCredentialStatus === "active" ? "active" : "inactive";
  return { localGeneration: generation, status, minIssuedAt };
}

export interface LocalAccessReadStore extends PairingStore {
  get(collection: string, id: string): Promise<Record<string, unknown> | undefined>;
  getPath(documentPath: string): Promise<Record<string, unknown> | undefined>;
}

function toBase64Url(bytes: Uint8Array): string {
  let binary = "";
  for (const byte of bytes) binary += String.fromCharCode(byte);
  return btoa(binary).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
}

function assertNoPipe(value: string, fieldName: string): void {
  if (!value || value.includes("|") || /[\u0000-\u001f]/.test(value)) {
    throw new ApiError("invalid-argument", `${fieldName} is invalid.`);
  }
}

export function localControllerHostname(controllerId: string): string {
  return `smartassist-${controllerId.slice(5).toLowerCase()}`;
}

export async function deriveControllerLocalSecretBytes(
  env: Env,
  controllerId: string,
  houseId: string,
  localGeneration: number,
): Promise<Uint8Array> {
  const seed = env.LOCAL_CONTROL_CREDENTIAL_SEED ?? "";
  if (new TextEncoder().encode(seed).length < 32) {
    throw new ApiError("unavailable", "Local control credential service is not configured.");
  }
  assertNoPipe(controllerId, "controllerId");
  assertNoPipe(houseId, "houseId");
  if (!Number.isInteger(localGeneration) || localGeneration < 1) {
    throw new ApiError("failed-precondition", "Local credential generation is invalid.");
  }
  const key = await crypto.subtle.importKey(
    "raw",
    new TextEncoder().encode(seed),
    { name: "HMAC", hash: "SHA-256" },
    false,
    ["sign"],
  );
  const message = `smartassist-local-ctrl-v1|${controllerId}|${houseId}|${localGeneration}`;
  const sig = await crypto.subtle.sign("HMAC", key, new TextEncoder().encode(message));
  return new Uint8Array(sig);
}

export async function deriveUserLocalKey(
  controllerSecretBytes: Uint8Array,
  grant: LocalControlGrant,
): Promise<string> {
  assertNoPipe(grant.grantId, "grantId");
  assertNoPipe(grant.uid, "uid");
  assertNoPipe(grant.houseId, "houseId");
  assertNoPipe(grant.controllerId, "controllerId");
  if (grant.allowedNodesCsv.includes("|")) {
    throw new ApiError("invalid-argument", "Allowed node scope is invalid.");
  }
  const key = await crypto.subtle.importKey(
    "raw",
    controllerSecretBytes as BufferSource,
    { name: "HMAC", hash: "SHA-256" },
    false,
    ["sign"],
  );
  const canonical =
    `smartassist-local-grant-v1|${grant.grantId}|${grant.uid}|${grant.houseId}|` +
    `${grant.controllerId}|${grant.role}|${grant.allowedNodesCsv}|` +
    `${grant.localGeneration}|${grant.issuedAt}|${grant.expiresAt}`;
  const sig = await crypto.subtle.sign("HMAC", key, new TextEncoder().encode(canonical));
  return toBase64Url(new Uint8Array(sig));
}

export async function issueControllerLocalCredential(args: {
  env: Env;
  store: PairingStore;
  controllerId: string;
  houseId: string;
  credentialGeneration: number;
  now: Date;
}): Promise<IssuedControllerLocalCredential> {
  const result = await args.store.runTransaction(async (tx) => {
    const controllerRef = args.store.doc("controllers", args.controllerId);
    const houseRef = args.store.doc("houses", args.houseId);
    const [controllerSnapshot, houseSnapshot] = await Promise.all([
      tx.get(controllerRef),
      tx.get(houseRef),
    ]);
    const controller = controllerSnapshot.data();
    const house = houseSnapshot.data();
    assertMqttHouseAssignment(
      controllerSnapshot.exists ? controller : undefined,
      houseSnapshot.exists ? house : undefined,
      args.controllerId,
      args.houseId,
      args.credentialGeneration,
    );
    if (controller?.localControlDisabledByOwner === true) {
      throw new ApiError("failed-precondition", "Local control is disabled by the House owner.");
    }
    const existingGen = Number(controller?.localCredentialGeneration);
    const isActive =
      controller?.localCredentialStatus === "active" &&
      Number.isInteger(existingGen) &&
      existingGen >= 1;
    const nextGen = isActive
      ? existingGen
      : (Number.isInteger(existingGen) && existingGen >= 0 ? existingGen : 0) + 1;
    const minIssuedAt =
      typeof controller?.localMinIssuedAt === "number" &&
      Number.isInteger(controller.localMinIssuedAt)
        ? controller.localMinIssuedAt
        : 0;
    tx.update(controllerRef, {
      localCredentialGeneration: nextGen,
      localCredentialStatus: "active",
      localCredentialIssuedAt: args.now,
      localMinIssuedAt: minIssuedAt,
    });
    return { localGeneration: nextGen, minIssuedAt };
  });

  const secretBytes = await deriveControllerLocalSecretBytes(
    args.env,
    args.controllerId,
    args.houseId,
    result.localGeneration,
  );
  return {
    houseId: args.houseId,
    controllerId: args.controllerId,
    localCredentialGeneration: result.localGeneration,
    minIssuedAt: result.minIssuedAt,
    localSecret: toBase64Url(secretBytes),
  };
}

export async function issueUserLocalAccess(args: {
  env: Env;
  store: LocalAccessReadStore;
  uid: string;
  houseId: string;
  controllerId: string;
  now: Date;
  ttlSeconds?: number;
  randomBytes?: (length: number) => Uint8Array;
}): Promise<IssuedUserLocalAccess> {
  assertNoPipe(args.uid, "uid");
  assertNoPipe(args.houseId, "houseId");
  assertNoPipe(args.controllerId, "controllerId");

  const [user, house, controller] = await Promise.all([
    args.store.get("users", args.uid),
    args.store.get("houses", args.houseId),
    args.store.get("controllers", args.controllerId),
  ]);
  if (
    !user ||
    user.id !== args.uid ||
    user.houseId !== args.houseId ||
    user.isApproved !== true ||
    (user.role !== "owner" && user.role !== "member") ||
    (user.role === "owner" && house?.ownerUid !== args.uid)
  ) {
    throw new ApiError("permission-denied", "Approved House membership is required.");
  }

  let allowedRoomIds: string[];
  let allowedNodeIds: string[];
  if (user.role === "owner") {
    allowedRoomIds = ["*"];
    allowedNodeIds = ["*"];
  } else {
    if (!Array.isArray(user.assignedRoomIds) || user.assignedRoomIds.length === 0) {
      throw new ApiError("permission-denied", "At least one assigned Room is required for local access.");
    }
    const rawRoomIds = user.assignedRoomIds.filter(
      (id): id is string => typeof id === "string" && /^[A-Za-z0-9_-]{1,128}$/.test(id),
    );
    if (rawRoomIds.length === 0) {
      throw new ApiError("permission-denied", "At least one assigned Room is required for local access.");
    }
    allowedRoomIds = [...new Set(rawRoomIds)].sort();
    const roomDocs = await Promise.all(
      allowedRoomIds.map((roomId) => args.store.getPath(`houses/${args.houseId}/rooms/${roomId}`)),
    );
    const nodes = new Set<string>();
    for (const room of roomDocs) {
      const nodeId = room?.mqttNodeId;
      if (nodeId === "ROOM1_NODE" || nodeId === "ROOM2_NODE") {
        nodes.add(nodeId);
      }
    }
    allowedNodeIds = [...nodes].sort();
  }

  if (
    !house ||
    house.houseId !== args.houseId ||
    house.mainControllerId !== args.controllerId ||
    house.pendingUnpairOperationId != null ||
    !controller ||
    controller.controllerId !== args.controllerId ||
    controller.activeHouseId !== args.houseId ||
    controller.authCredentialStatus !== "active" ||
    controller.pairingReadiness !== "cloud_ready" ||
    controller.pendingUnpairOperationId != null
  ) {
    throw new ApiError("failed-precondition", "The paired controller is not ready for local access.");
  }

  if (controller.localControlDisabledByOwner === true) {
    throw new ApiError("failed-precondition", "Local control is disabled by the House owner.");
  }
  const localGeneration = Number(controller.localCredentialGeneration);
  if (
    controller.localCredentialStatus !== "active" ||
    !Number.isInteger(localGeneration) ||
    localGeneration < 1
  ) {
    throw new ApiError(
      "failed-precondition",
      "Controller local credentials are not enrolled yet. Keep the controller online briefly and retry.",
    );
  }

  const minIssuedAt =
    typeof controller.localMinIssuedAt === "number" && Number.isInteger(controller.localMinIssuedAt)
      ? controller.localMinIssuedAt
      : 0;
  const nowSeconds = Math.floor(args.now.getTime() / 1000);
  const issuedAt = Math.max(nowSeconds, minIssuedAt);
  const ttl = args.ttlSeconds ?? DEFAULT_LOCAL_GRANT_TTL_SECONDS;
  const expiresAt = issuedAt + ttl;
  const rand = args.randomBytes ?? ((len: number) => crypto.getRandomValues(new Uint8Array(len)));
  const grantId = toBase64Url(rand(16));
  const grant: LocalControlGrant = {
    v: 1,
    grantId,
    uid: args.uid,
    houseId: args.houseId,
    controllerId: args.controllerId,
    role: user.role,
    allowedNodeIds,
    allowedRoomIds,
    allowedNodesCsv: allowedNodeIds.join(","),
    localGeneration,
    issuedAt,
    expiresAt,
  };

  const controllerSecretBytes = await deriveControllerLocalSecretBytes(
    args.env,
    args.controllerId,
    args.houseId,
    localGeneration,
  );
  const userKey = await deriveUserLocalKey(controllerSecretBytes, grant);
  return {
    grant,
    userKey,
    discovery: {
      serviceType: LOCAL_DISCOVERY_SERVICE_TYPE,
      hostname: localControllerHostname(args.controllerId),
      port: LOCAL_DISCOVERY_PORT,
    },
  };
}

export async function rotateOrRevokeControllerLocalCredentials(args: {
  store: LocalAccessReadStore;
  mqtt?: MqttPublishTransport;
  uid: string;
  houseId: string;
  controllerId: string;
  disable: boolean;
  now: Date;
}): Promise<LocalCredentialRotationResult> {
  const minIssuedAt = Math.floor(args.now.getTime() / 1000);
  const status: "active" | "revoked" = args.disable ? "revoked" : "active";

  const [user] = await Promise.all([args.store.get("users", args.uid)]);
  if (
    !user ||
    user.id !== args.uid ||
    user.role !== "owner" ||
    user.houseId !== args.houseId ||
    user.isApproved !== true
  ) {
    throw new ApiError("permission-denied", "Approved House owner access is required.");
  }

  const nextGeneration = await args.store.runTransaction(async (tx) => {
    const houseRef = args.store.doc("houses", args.houseId);
    const controllerRef = args.store.doc("controllers", args.controllerId);
    const [houseSnap, controllerSnap] = await Promise.all([
      tx.get(houseRef),
      tx.get(controllerRef),
    ]);
    const house = houseSnap.data();
    const controller = controllerSnap.data();
    if (!houseSnap.exists || house?.houseId !== args.houseId || house?.ownerUid !== args.uid) {
      throw new ApiError("permission-denied", "Approved House owner access is required.");
    }
    if (
      !controllerSnap.exists ||
      house.mainControllerId !== args.controllerId ||
      controller?.controllerId !== args.controllerId ||
      controller.activeHouseId !== args.houseId ||
      controller.authCredentialStatus !== "active" ||
      house.pendingUnpairOperationId != null ||
      controller.pendingUnpairOperationId != null
    ) {
      throw new ApiError("failed-precondition", "Controller assignment is not active.");
    }
    const prev = Number(controller.localCredentialGeneration);
    const next = (Number.isInteger(prev) && prev >= 0 ? prev : 0) + 1;
    tx.update(controllerRef, {
      localCredentialGeneration: next,
      localCredentialStatus: status,
      localMinIssuedAt: minIssuedAt,
      // Owner disable persists until the owner explicitly rotates again.
      localControlDisabledByOwner: args.disable,
      ...(args.disable
        ? { localCredentialRevokedAt: args.now }
        : { localCredentialRotatedAt: args.now }),
    });
    return next;
  });

  if (args.mqtt) {
    const topic = `smartassist/${args.houseId}/controllers/${args.controllerId}/control`;
    try {
      await args.mqtt.publish(
        topic,
        JSON.stringify({
          v: 1,
          type: "local_control",
          action: args.disable ? "revoke" : "rotate",
          houseId: args.houseId,
          controllerId: args.controllerId,
          localGeneration: nextGeneration,
          minIssuedAt,
        }),
        1,
        false,
      );
    } catch {
      // Controller also reconciles localGeneration via /v1/controller/operations/poll.
    }
  }

  return {
    houseId: args.houseId,
    controllerId: args.controllerId,
    localCredentialGeneration: nextGeneration,
    status,
    minIssuedAt,
  };
}
