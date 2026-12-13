import { ApiError } from "./errors.ts";
import type { Env } from "./types.ts";

export interface IssuedMqttCredential {
  username: string;
  password: string;
  credentialGeneration: number;
}

async function derivePassword(env: Env, controllerId: string, houseId: string, generation: number): Promise<string> {
  const seed = env.EMQX_MQTT_CREDENTIAL_SEED ?? "";
  if (new TextEncoder().encode(seed).length < 32) {
    throw new ApiError("unavailable", "EMQX device credential API is not configured.");
  }
  const key = await crypto.subtle.importKey(
    "raw", new TextEncoder().encode(seed), { name: "HMAC", hash: "SHA-256" }, false, ["sign"],
  );
  const message = `smartassist-mqtt-v1\0${controllerId}\0${houseId}\0${generation}`;
  const signature = await crypto.subtle.sign("HMAC", key, new TextEncoder().encode(message));
  return BufferLikeBase64Url(new Uint8Array(signature));
}

function apiBase(env: Env): string {
  const raw = env.EMQX_MQTT_API_URL?.trim() ?? "";
  let parsed: URL;
  try { parsed = new URL(raw); } catch {
    throw new ApiError("unavailable", "EMQX device credential API is not configured.");
  }
  if (parsed.protocol !== "https:" || parsed.username || parsed.password ||
      parsed.search || parsed.hash || !parsed.pathname.replace(/\/$/, "").endsWith("/api/v5")) {
    throw new ApiError("unavailable", "EMQX device credential API is not configured.");
  }
  if (!env.EMQX_MQTT_API_KEY?.trim() || !env.EMQX_MQTT_API_SECRET) {
    throw new ApiError("unavailable", "EMQX device credential API is not configured.");
  }
  return parsed.toString().replace(/\/$/, "");
}

async function emqxRequest(
  env: Env,
  path: string,
  method: string,
  body?: unknown,
): Promise<Response> {
  let base: string;
  try { base = apiBase(env); } catch (error) { throw error; }
  const key = env.EMQX_MQTT_API_KEY!.trim();
  const secret = env.EMQX_MQTT_API_SECRET!;
  let response: Response;
  try {
    response = await fetch(`${base}${path}`, {
      method,
      headers: {
        Authorization: `Basic ${btoa(`${key}:${secret}`)}`,
        Accept: "application/json",
        ...(body === undefined ? {} : { "Content-Type": "application/json" }),
      },
      body: body === undefined ? undefined : JSON.stringify(body),
      signal: AbortSignal.timeout(10000),
    });
  } catch {
    throw new ApiError("unavailable", "EMQX credential service could not be reached.");
  }
  return response;
}

async function expectSuccess(response: Response, allowed: number[]): Promise<void> {
  if (allowed.includes(response.status)) return;
  // Do not expose the broker response body, which may contain deployment details.
  throw new ApiError("unavailable", "EMQX rejected device credential management.");
}

export async function issueControllerMqttCredential(args: {
  env: Env;
  controllerId: string;
  houseId: string;
  credentialGeneration: number;
}): Promise<IssuedMqttCredential> {
  const username = `sa_${args.controllerId.slice(5)}_g${args.credentialGeneration}`;
  // Stable per controller/House/generation: retries repair partial EMQX writes
  // without rotating credentials out from under a concurrent controller.
  const password = await derivePassword(args.env, args.controllerId, args.houseId, args.credentialGeneration);
  const userPath = `/authentication/password_based:built_in_database/users/${encodeURIComponent(username)}`;
  const existing = await emqxRequest(args.env, userPath, "GET");
  if (existing.status === 404) {
    const created = await emqxRequest(args.env, "/authentication/password_based:built_in_database/users", "POST", {
      user_id: username,
      password,
      is_superuser: false,
    });
    await expectSuccess(created, [200, 201]);
  } else {
    await expectSuccess(existing, [200]);
    const updated = await emqxRequest(args.env, userPath, "PUT", { password, is_superuser: false });
    await expectSuccess(updated, [200]);
  }

  const rules = [
    { topic: `smartassist/${args.houseId}/+/cmd`, action: "subscribe", permission: "allow", qos: ["0", "1"], retain: "false" },
    { topic: `smartassist/${args.houseId}/controllers/${args.controllerId}/control`, action: "subscribe", permission: "allow", qos: ["0", "1"], retain: "false" },
    { topic: `smartassist/${args.houseId}/ROOM1_NODE/events`, action: "publish", permission: "allow", qos: ["0", "1"], retain: "false" },
    { topic: `smartassist/${args.houseId}/ROOM2_NODE/events`, action: "publish", permission: "allow", qos: ["0", "1"], retain: "false" },
    { topic: `smartassist/${args.houseId}/MAIN_01/status`, action: "publish", permission: "allow", qos: ["0", "1"], retain: "false" },
    { topic: "#", action: "all", permission: "deny", qos: ["0", "1", "2"], retain: "all" },
  ];
  const aclPath = `/authorization/sources/built_in_database/rules/users/${encodeURIComponent(username)}`;
  const acl = await emqxRequest(args.env, aclPath, "PUT", { username, rules });
  await expectSuccess(acl, [200, 201, 204]);
  return { username, password, credentialGeneration: args.credentialGeneration };
}

export async function revokeControllerMqttCredential(env: Env, username: string): Promise<void> {
  if (!/^sa_[a-f0-9]{12}_g[1-9][0-9]*$/.test(username)) {
    throw new ApiError("invalid-argument", "Stored MQTT identity is invalid.");
  }
  const encoded = encodeURIComponent(username);
  const user = await emqxRequest(
    env,
    `/authentication/password_based:built_in_database/users/${encoded}`,
    "DELETE",
  );
  await expectSuccess(user, [200, 204, 404]);
  const acl = await emqxRequest(
    env,
    `/authorization/sources/built_in_database/rules/users/${encoded}`,
    "DELETE",
  );
  await expectSuccess(acl, [200, 204, 404]);
}

function BufferLikeBase64Url(bytes: Uint8Array): string {
  let binary = "";
  for (const byte of bytes) binary += String.fromCharCode(byte);
  return btoa(binary).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
}
