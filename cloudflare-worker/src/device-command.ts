import { ApiError } from "./errors.ts";
import type { PairingStore } from "./types.ts";

export interface DeviceCommandRequest {
  commandId: string;
  uid: string;
  houseId: string;
  controllerId: string;
  roomId: string;
  nodeId: string;
  deviceId: string;
  channel: number;
  state: "ON" | "OFF";
}

export interface DeviceCommandReadStore extends PairingStore {
  get(collection: string, id: string): Promise<Record<string, unknown> | undefined>;
  getPath(documentPath: string): Promise<Record<string, unknown> | undefined>;
}

export async function validateDeviceCommandAuthorization(
  store: DeviceCommandReadStore,
  request: DeviceCommandRequest,
): Promise<void> {
  const [user, house, controller, device, room] = await Promise.all([
    store.get("users", request.uid),
    store.get("houses", request.houseId),
    store.get("controllers", request.controllerId),
    store.getPath(`houses/${request.houseId}/devices/${request.deviceId}`),
    store.getPath(`houses/${request.houseId}/rooms/${request.roomId}`),
  ]);
  if (!user || user.id !== request.uid || user.houseId !== request.houseId ||
      user.isApproved !== true ||
      (user.role !== "owner" && user.role !== "member") ||
      (user.role === "owner" && house?.ownerUid !== request.uid) ||
      (user.role === "member" &&
        (!Array.isArray(user.assignedRoomIds) ||
          !user.assignedRoomIds.includes(request.roomId)))) {
    throw new ApiError("permission-denied", "Approved House access to this Room is required.");
  }
  if (!house || house.houseId !== request.houseId ||
      house.mainControllerId !== request.controllerId ||
      house.pendingUnpairOperationId != null || !controller ||
      controller.controllerId !== request.controllerId ||
      controller.activeHouseId !== request.houseId ||
      controller.authCredentialStatus !== "active" ||
      controller.pairingReadiness !== "cloud_ready" ||
      controller.pendingUnpairOperationId != null) {
    throw new ApiError("failed-precondition", "The paired controller is not ready for commands.");
  }
  const expectedType = request.channel === 1 ? "fan" : request.channel === 2 ? "light" : "";
  if (!device || device.roomId !== request.roomId ||
      device.type !== expectedType || device.channel !== request.channel ||
      !room || room.mqttNodeId !== request.nodeId ||
      (request.nodeId !== "ROOM1_NODE" && request.nodeId !== "ROOM2_NODE")) {
    throw new ApiError("invalid-argument", "Device, Room, and Node assignment do not match.");
  }
}

export interface CommandReservation {
  publish: boolean;
  status: "dispatching" | "queued" | "unknown";
}

/** Reserves a command ID before publishing so retries can never publish twice. */
export async function reserveDeviceCommand(
  store: PairingStore,
  request: DeviceCommandRequest,
  now: Date,
): Promise<CommandReservation> {
  return store.runTransaction(async (tx) => {
    const ref = store.doc("deviceCommandRequests", request.commandId);
    const current = await tx.get(ref);
    if (current.exists) {
      const existing = current.data();
      if (existing?.uid !== request.uid || existing?.houseId !== request.houseId ||
          existing?.controllerId !== request.controllerId ||
          existing?.deviceId !== request.deviceId ||
          existing?.channel !== request.channel || existing?.state !== request.state) {
        throw new ApiError("already-exists", "Command ID was already used for a different request.");
      }
      const status = existing.status === "queued" ? "queued" : "unknown";
      return { publish: false, status };
    }
    tx.create(ref, {
      commandId: request.commandId,
      uid: request.uid,
      houseId: request.houseId,
      controllerId: request.controllerId,
      deviceId: request.deviceId,
      channel: request.channel,
      state: request.state,
      status: "dispatching",
      createdAt: now,
    });
    return { publish: true, status: "dispatching" };
  });
}

export async function completeDeviceCommand(
  store: PairingStore,
  request: DeviceCommandRequest,
  status: "queued" | "unknown",
  now: Date,
): Promise<void> {
  await store.runTransaction(async (tx) => {
    const ref = store.doc("deviceCommandRequests", request.commandId);
    const current = await tx.get(ref);
    if (!current.exists || current.data()?.uid !== request.uid ||
        current.data()?.status !== "dispatching") {
      throw new ApiError("failed-precondition", "Command reservation changed before completion.");
    }
    tx.update(ref, { status, updatedAt: now });
  });
}

export function validateDeviceCommandInput(input: Record<string, unknown>, uid: string): DeviceCommandRequest {
  const commandId = input.commandId;
  const houseId = input.houseId;
  const controllerId = input.controllerId;
  const roomId = input.roomId;
  const nodeId = input.nodeId;
  const deviceId = input.deviceId;
  const channel = input.channel;
  const state = input.state;
  if (typeof commandId !== "string" ||
      !/^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/i.test(commandId) ||
      typeof houseId !== "string" || !/^[A-Za-z0-9_-]{1,128}$/.test(houseId) ||
      typeof controllerId !== "string" || !/^CTRL_[a-f0-9]{12}$/.test(controllerId) ||
      typeof roomId !== "string" || !/^[A-Za-z0-9_-]{1,128}$/.test(roomId) ||
      typeof nodeId !== "string" || (nodeId !== "ROOM1_NODE" && nodeId !== "ROOM2_NODE") ||
      typeof deviceId !== "string" || !/^[A-Za-z0-9_-]{1,128}$/.test(deviceId) ||
      (channel !== 1 && channel !== 2) ||
      (state !== "ON" && state !== "OFF")) {
    throw new ApiError("invalid-argument", "Device command is invalid.");
  }
  return { commandId, uid, houseId, controllerId, roomId, nodeId, deviceId, channel, state };
}
