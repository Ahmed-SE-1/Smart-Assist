import { ApiError } from "./errors.ts";

export function assertMqttHouseAssignment(
  controller: Record<string, unknown> | undefined,
  house: Record<string, unknown> | undefined,
  controllerId: string,
  houseId: string,
  generation: number,
): void {
  if (!controller || !house ||
      controller.controllerId !== controllerId ||
      controller.activeHouseId !== houseId ||
      house.mainControllerId !== controllerId ||
      controller.authCredentialStatus !== "active" ||
      controller.authCredentialGeneration !== generation ||
      controller.pendingUnpairOperationId != null ||
      house.pendingUnpairOperationId != null) {
    throw new ApiError("failed-precondition", "Controller assignment is not active.");
  }
}
