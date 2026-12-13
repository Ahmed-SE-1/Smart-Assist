import { ApiError } from "./errors.ts";
import type { PairingStore, PairingTransaction } from "./types.ts";

/**
 * Command lifecycle shared by Worker, app and Main Controller.
 *
 * received   request parsed (transient; never persisted on its own)
 * authorized identity, House, controller and mapping verified; ID reserved
 * published  EMQX accepted the publish (NOT a device acknowledgement)
 * accepted   Main Controller validated the command and sent it over ESP-NOW
 * executed   the Node reported the relay state for this command ID
 * failed     controller or Node rejected / could not deliver the command
 * timeout    no controller or Node result within the bounded window
 * unknown    delivery outcome is ambiguous; never resend with a new ID
 */
export const COMMAND_STATUSES = [
  "received", "authorized", "published", "accepted",
  "executed", "failed", "timeout", "unknown",
] as const;
export type CommandStatus = typeof COMMAND_STATUSES[number];

/** Window after publish/accept in which a controller result is expected. */
export const COMMAND_RESULT_TIMEOUT_MS = 20_000;
/** A reservation that never reached publish is ambiguous after this. */
export const COMMAND_DISPATCH_STALE_MS = 30_000;
export const MAX_RESULTS_PER_REPORT = 8;

const UUID_V4 = /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/i;
const SAFE_ID = /^[A-Za-z0-9_-]{1,128}$/;
const NODE_IDS = new Set(["ROOM1_NODE", "ROOM2_NODE"]);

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

export interface DeviceStateStore extends DeviceCommandReadStore {
  query(
    collection: string,
    structuredQuery: Record<string, unknown>,
    parentPath?: string,
  ): Promise<Array<{ id: string; data: Record<string, unknown> }>>;
}

export function isValidCommandId(value: unknown): value is string {
  return typeof value === "string" && UUID_V4.test(value);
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
      !NODE_IDS.has(request.nodeId)) {
    throw new ApiError("invalid-argument", "Device, Room, and Node assignment do not match.");
  }
}

export interface CommandReservation {
  publish: boolean;
  status: CommandStatus;
}

function millis(value: unknown): number | undefined {
  return value instanceof Date ? value.getTime() : undefined;
}

/**
 * Status as observed now. Timeouts are derived on read and never block a late
 * controller result from recording the real outcome.
 */
export function effectiveCommandStatus(
  data: Record<string, unknown>,
  now: Date,
): CommandStatus {
  const stored = typeof data.status === "string" &&
      (COMMAND_STATUSES as readonly string[]).includes(data.status)
    ? data.status as CommandStatus
    : data.status === "dispatching" ? "authorized"
    : data.status === "queued" ? "published"
    : "unknown";
  const nowMs = now.getTime();
  if (stored === "authorized") {
    const since = millis(data.authorizedAt) ?? millis(data.createdAt);
    return since !== undefined && nowMs - since > COMMAND_DISPATCH_STALE_MS ? "unknown" : "authorized";
  }
  if (stored === "published" || stored === "accepted") {
    const since = millis(stored === "accepted" ? data.acceptedAt : data.publishedAt) ??
      millis(data.updatedAt) ?? millis(data.createdAt);
    return since !== undefined && nowMs - since > COMMAND_RESULT_TIMEOUT_MS ? "timeout" : stored;
  }
  return stored;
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
      const existing = current.data() ?? {};
      if (existing.uid !== request.uid || existing.houseId !== request.houseId ||
          existing.controllerId !== request.controllerId ||
          existing.deviceId !== request.deviceId ||
          existing.channel !== request.channel || existing.state !== request.state) {
        throw new ApiError("already-exists", "Command ID was already used for a different request.");
      }
      const status = effectiveCommandStatus(existing, now);
      // A reservation still dispatching in another request is ambiguous to us.
      return { publish: false, status: status === "authorized" ? "unknown" : status };
    }
    tx.create(ref, {
      commandId: request.commandId,
      uid: request.uid,
      houseId: request.houseId,
      controllerId: request.controllerId,
      roomId: request.roomId,
      nodeId: request.nodeId,
      deviceId: request.deviceId,
      channel: request.channel,
      state: request.state,
      status: "authorized",
      source: "remote",
      createdAt: now,
      receivedAt: now,
      authorizedAt: now,
      updatedAt: now,
    });
    return { publish: true, status: "authorized" };
  });
}

export async function completeDeviceCommand(
  store: PairingStore,
  request: DeviceCommandRequest,
  status: "published" | "unknown",
  now: Date,
): Promise<CommandStatus> {
  return store.runTransaction(async (tx) => {
    const ref = store.doc("deviceCommandRequests", request.commandId);
    const current = await tx.get(ref);
    const data = current.data();
    if (!current.exists || data?.uid !== request.uid) {
      throw new ApiError("failed-precondition", "Command reservation changed before completion.");
    }
    // A very fast controller result may already have advanced the record.
    if (data.status !== "authorized" && data.status !== "dispatching") {
      return effectiveCommandStatus(data, now);
    }
    tx.update(ref, {
      status,
      updatedAt: now,
      ...(status === "published" ? { publishedAt: now } : {}),
    });
    return status;
  });
}

export function validateDeviceCommandInput(input: Record<string, unknown>, uid: string): DeviceCommandRequest {
  const { commandId, houseId, controllerId, roomId, nodeId, deviceId, channel, state } = input;
  if (!isValidCommandId(commandId) ||
      typeof houseId !== "string" || !SAFE_ID.test(houseId) ||
      typeof controllerId !== "string" || !/^CTRL_[a-f0-9]{12}$/.test(controllerId) ||
      typeof roomId !== "string" || !SAFE_ID.test(roomId) ||
      typeof nodeId !== "string" || !NODE_IDS.has(nodeId) ||
      typeof deviceId !== "string" || !SAFE_ID.test(deviceId) ||
      (channel !== 1 && channel !== 2) ||
      (state !== "ON" && state !== "OFF")) {
    throw new ApiError("invalid-argument", "Device command is invalid.");
  }
  return { commandId, uid, houseId, controllerId, roomId, nodeId, deviceId, channel, state };
}

export interface PublicCommandStatus {
  commandId: string;
  status: CommandStatus;
  deviceId: string;
  roomId: string;
  nodeId: string;
  channel: number;
  requestedState: string;
  confirmedState?: "ON" | "OFF";
  errorCode?: string;
  updatedAt?: string;
}

function publicStatus(data: Record<string, unknown>, now: Date): PublicCommandStatus {
  const result: PublicCommandStatus = {
    commandId: String(data.commandId ?? ""),
    status: effectiveCommandStatus(data, now),
    deviceId: String(data.deviceId ?? ""),
    roomId: String(data.roomId ?? ""),
    nodeId: String(data.nodeId ?? ""),
    channel: Number(data.channel ?? -1),
    requestedState: String(data.state ?? ""),
  };
  if (data.confirmedState === "ON" || data.confirmedState === "OFF") {
    result.confirmedState = data.confirmedState;
  }
  if (typeof data.errorCode === "string" && /^[a-z0-9-]{1,48}$/.test(data.errorCode)) {
    result.errorCode = data.errorCode;
  }
  const updated = data.updatedAt;
  if (updated instanceof Date) result.updatedAt = updated.toISOString();
  return result;
}

/** Lets the requester (or the House owner) reconcile a command before retrying. */
export async function getDeviceCommandStatus(
  store: DeviceCommandReadStore,
  uid: string,
  commandId: unknown,
  now: Date,
): Promise<PublicCommandStatus> {
  if (!isValidCommandId(commandId)) {
    throw new ApiError("invalid-argument", "Command ID is invalid.");
  }
  const data = await store.get("deviceCommandRequests", commandId);
  if (!data) throw new ApiError("not-found", "Command was not found.");
  if (data.uid !== uid) {
    const houseId = typeof data.houseId === "string" ? data.houseId : "";
    const [user, house] = await Promise.all([
      store.get("users", uid),
      houseId ? store.get("houses", houseId) : Promise.resolve(undefined),
    ]);
    if (!user || user.id !== uid || user.role !== "owner" || user.isApproved !== true ||
        user.houseId !== houseId || !house || house.ownerUid !== uid) {
      // Same response as a missing ID so command IDs cannot be probed.
      throw new ApiError("not-found", "Command was not found.");
    }
  }
  return publicStatus(data, now);
}

export interface ControllerCommandResult {
  commandId: string;
  status: "accepted" | "executed" | "failed" | "timeout";
  nodeId: string;
  channel: number;
  confirmedState?: "ON" | "OFF";
  errorCode?: string;
}

export interface ControllerNodeState {
  nodeId: string;
  channel: 1 | 2;
  state: "ON" | "OFF";
  cause: "pir" | "local" | "node";
}

export function validateControllerReport(input: Record<string, unknown>): {
  results: ControllerCommandResult[];
  states: ControllerNodeState[];
} {
  const rawResults = input.results ?? [];
  const rawStates = input.states ?? [];
  if (!Array.isArray(rawResults) || !Array.isArray(rawStates) ||
      rawResults.length + rawStates.length === 0 ||
      rawResults.length > MAX_RESULTS_PER_REPORT || rawStates.length > MAX_RESULTS_PER_REPORT) {
    throw new ApiError("invalid-argument", "Controller report is invalid.");
  }
  const results = rawResults.map((raw): ControllerCommandResult => {
    const r = (raw && typeof raw === "object" ? raw : {}) as Record<string, unknown>;
    const status = r.status;
    const confirmed = r.confirmedState;
    if (!isValidCommandId(r.commandId) ||
        (status !== "accepted" && status !== "executed" && status !== "failed" && status !== "timeout") ||
        typeof r.nodeId !== "string" || !NODE_IDS.has(r.nodeId) ||
        (r.channel !== 0 && r.channel !== 1 && r.channel !== 2) ||
        (confirmed !== undefined && confirmed !== "ON" && confirmed !== "OFF") ||
        (status === "executed" && confirmed === undefined) ||
        (r.errorCode !== undefined &&
          (typeof r.errorCode !== "string" || !/^[a-z0-9-]{1,48}$/.test(r.errorCode)))) {
      throw new ApiError("invalid-argument", "Controller command result is invalid.");
    }
    return {
      commandId: r.commandId,
      status,
      nodeId: r.nodeId,
      channel: r.channel,
      ...(confirmed ? { confirmedState: confirmed } : {}),
      ...(typeof r.errorCode === "string" ? { errorCode: r.errorCode } : {}),
    };
  });
  const states = rawStates.map((raw): ControllerNodeState => {
    const s = (raw && typeof raw === "object" ? raw : {}) as Record<string, unknown>;
    if (typeof s.nodeId !== "string" || !NODE_IDS.has(s.nodeId) ||
        (s.channel !== 1 && s.channel !== 2) ||
        (s.state !== "ON" && s.state !== "OFF") ||
        (s.cause !== "pir" && s.cause !== "local" && s.cause !== "node")) {
      throw new ApiError("invalid-argument", "Controller state report is invalid.");
    }
    return { nodeId: s.nodeId, channel: s.channel, state: s.state, cause: s.cause };
  });
  return { results, states };
}

const TERMINAL = new Set<string>(["executed", "failed"]);

function transitionAllowed(current: string, next: ControllerCommandResult["status"]): boolean {
  if (TERMINAL.has(current)) return false;
  if (next === "accepted") {
    return current === "authorized" || current === "dispatching" ||
      current === "published" || current === "queued" || current === "unknown";
  }
  if (next === "timeout") return current !== "timeout";
  return true;  // executed / failed may follow any non-terminal state, incl. timeout
}

function devicePath(houseId: string, deviceId: string): object | undefined {
  if (!SAFE_ID.test(houseId) || !SAFE_ID.test(deviceId)) return undefined;
  return { path: `houses/${houseId}/devices/${deviceId}` };
}

export interface RecordedResult {
  commandId: string;
  applied: boolean;
  status: CommandStatus | "rejected";
}

/**
 * Records controller-reported outcomes. Only the controller bound to the
 * command's House may report, and only for the node/channel it was sent to.
 * Confirmed relay state is written to the House device only on `executed`.
 */
export async function recordControllerCommandResults(
  store: PairingStore,
  controllerId: string,
  houseId: string,
  results: ControllerCommandResult[],
  now: Date,
): Promise<RecordedResult[]> {
  const recorded: RecordedResult[] = [];
  for (const result of results) {
    const outcome = await store.runTransaction(async (tx: PairingTransaction): Promise<RecordedResult> => {
      const ref = store.doc("deviceCommandRequests", result.commandId);
      const snapshot = await tx.get(ref);
      const data = snapshot.data();
      if (!snapshot.exists || !data || data.controllerId !== controllerId ||
          data.houseId !== houseId || data.nodeId !== result.nodeId ||
          data.channel !== result.channel) {
        return { commandId: result.commandId, applied: false, status: "rejected" };
      }
      const current = String(data.status ?? "unknown");
      if (!transitionAllowed(current, result.status)) {
        return { commandId: result.commandId, applied: false, status: effectiveCommandStatus(data, now) };
      }
      const confirmedMatches = result.status !== "executed" || result.confirmedState === data.state;
      const status: CommandStatus = confirmedMatches ? result.status : "failed";
      tx.update(ref, {
        status,
        updatedAt: now,
        [`${status}At`]: now,
        ...(result.confirmedState ? { confirmedState: result.confirmedState } : {}),
        ...(result.errorCode ? { errorCode: result.errorCode }
          : !confirmedMatches ? { errorCode: "state-mismatch" } : {}),
      });
      if (result.confirmedState && result.status === "executed" && typeof data.deviceId === "string") {
        const deviceRef = devicePath(houseId, data.deviceId);
        if (deviceRef) {
          // Only `isOn` is written so owner configuration rules stay satisfied.
          const deviceSnap = await tx.get(deviceRef);
          if (deviceSnap.exists && deviceSnap.data()?.channel === result.channel) {
            tx.update(deviceRef, { isOn: result.confirmedState === "ON" });
          }
        }
      }
      return { commandId: result.commandId, applied: true, status };
    });
    recorded.push(outcome);
  }
  return recorded;
}

/**
 * Applies relay states the controller observed without an app command (PIR
 * automation, local control, Node reboot). The device set is resolved from the
 * House's own Room → Node mapping; the controller cannot name devices.
 */
export async function recordControllerNodeStates(
  store: DeviceStateStore,
  houseId: string,
  states: ControllerNodeState[],
): Promise<number> {
  if (!SAFE_ID.test(houseId)) throw new ApiError("invalid-argument", "House is invalid.");
  let updated = 0;
  for (const report of states) {
    const rooms = await store.query("rooms", {
      where: { fieldFilter: { field: { fieldPath: "mqttNodeId" }, op: "EQUAL", value: { stringValue: report.nodeId } } },
      limit: 4,
    }, `houses/${houseId}`);
    for (const room of rooms) {
      if (!SAFE_ID.test(room.id)) continue;
      const devices = await store.query("devices", {
        where: {
          compositeFilter: {
            op: "AND",
            filters: [
              { fieldFilter: { field: { fieldPath: "roomId" }, op: "EQUAL", value: { stringValue: room.id } } },
              { fieldFilter: { field: { fieldPath: "channel" }, op: "EQUAL", value: { integerValue: String(report.channel) } } },
            ],
          },
        },
        limit: 8,
      }, `houses/${houseId}`);
      for (const device of devices) {
        const ref = devicePath(houseId, device.id);
        if (!ref) continue;
        await store.runTransaction(async tx => {
          const snap = await tx.get(ref);
          const data = snap.data();
          if (snap.exists && data?.roomId === room.id && data.channel === report.channel) {
            tx.update(ref, { isOn: report.state === "ON" });
          }
        });
        updated++;
      }
    }
  }
  return updated;
}
