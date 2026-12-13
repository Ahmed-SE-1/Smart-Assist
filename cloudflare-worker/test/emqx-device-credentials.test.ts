import assert from "node:assert/strict";
import test from "node:test";
import { issueControllerMqttCredential, revokeControllerMqttCredential } from "../src/emqx-device-credentials.ts";
import { assertMqttHouseAssignment } from "../src/mqtt-house-scope.ts";
import type { Env } from "../src/types.ts";

const env: Env = {
  FIREBASE_PROJECT_ID: "test-project",
  EMQX_MQTT_API_URL: "https://broker.example/api/v5",
  EMQX_MQTT_API_KEY: "deployment-app-id",
  EMQX_MQTT_API_SECRET: "deployment-app-secret",
  EMQX_MQTT_CREDENTIAL_SEED: "a-long-random-worker-only-seed-at-least-32-bytes",
};

test("issues a per-controller password and House-scoped allow rules with a deny-all tail", async () => {
  const originalFetch = globalThis.fetch;
  const requests: Array<{ url: string; method: string; body?: Record<string, unknown> }> = [];
  globalThis.fetch = (async (input: RequestInfo | URL, init?: RequestInit) => {
    const url = String(input);
    const method = init?.method ?? "GET";
    const body = typeof init?.body === "string" ? JSON.parse(init.body) as Record<string, unknown> : undefined;
    requests.push({ url, method, body });
    if (method === "GET") return new Response("{}", { status: 404 });
    return new Response(null, { status: method === "POST" ? 201 : method === "PUT" ? 204 : 200 });
  }) as typeof fetch;

  try {
    const issued = await issueControllerMqttCredential({
      env,
      controllerId: "CTRL_001122aabbcc",
      houseId: "house-123",
      credentialGeneration: 3,
    });
    assert.equal(issued.username, "sa_001122aabbcc_g3");
    assert.equal(issued.password.length, 43);
    assert.equal(issued.credentialGeneration, 3);
    assert.equal(requests[0].method, "GET");
    assert.equal(requests[1].method, "POST");
    assert.equal(requests[1].body?.user_id, issued.username);
    assert.equal(requests[1].body?.is_superuser, false);
    const aclRequest = requests[2];
    assert.equal(aclRequest.method, "PUT");
    const rules = aclRequest.body?.rules as Array<Record<string, unknown>>;
    assert.equal(rules[0].topic, "smartassist/house-123/+/cmd");
    assert.equal(rules[1].topic, "smartassist/house-123/controllers/CTRL_001122aabbcc/control");
    assert.equal(rules.at(-1)?.permission, "deny");
    assert.equal(rules.at(-1)?.topic, "#");
    assert.deepEqual(rules[0].qos, ["0", "1"]);
    assert.equal(rules[0].retain, "false");
    assert.ok(rules.every(rule => rule.topic === "#" || (typeof rule.topic === "string" && rule.topic.startsWith("smartassist/house-123/"))));
    assert.ok(requests.every(request => request.url.startsWith("https://broker.example/api/v5/")));
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("fails closed when the separate EMQX management API is not configured", async () => {
  await assert.rejects(
    issueControllerMqttCredential({
      env: { FIREBASE_PROJECT_ID: "test-project" },
      controllerId: "CTRL_001122aabbcc",
      houseId: "house-123",
      credentialGeneration: 1,
    }),
    /EMQX device credential API is not configured/,
  );
});

test("retries repair partial EMQX writes with a stable password scoped to the House", async () => {
  const originalFetch = globalThis.fetch;
  const users = new Set<string>();
  const passwords: string[] = [];
  let failAclOnce = true;
  const aclBodies: Array<Record<string, unknown>> = [];
  globalThis.fetch = (async (input: RequestInfo | URL, init?: RequestInit) => {
    const url = String(input);
    const method = init?.method ?? "GET";
    if (url.includes("/authentication/")) {
      if (method === "GET") return new Response(null, { status: users.has(url) ? 200 : 404 });
      if (method === "POST") {
        const body = JSON.parse(String(init?.body)) as { user_id: string; password: string };
        users.add(url.replace(/\/$/, "") + "/" + body.user_id);
        passwords.push(body.password);
      } else if (method === "PUT") {
        passwords.push((JSON.parse(String(init?.body)) as { password: string }).password);
      }
      return new Response(null, { status: method === "POST" ? 201 : method === "PUT" ? 200 : 204 });
    }
    if (method === "PUT") {
      aclBodies.push(JSON.parse(String(init?.body)) as Record<string, unknown>);
      if (failAclOnce) {
        failAclOnce = false;
        return new Response(null, { status: 503 });
      }
      return new Response(null, { status: 204 });
    }
    return new Response(null, { status: 204 });
  }) as typeof fetch;
  const args = {
    env,
    controllerId: "CTRL_001122aabbcc",
    houseId: "house-123",
    credentialGeneration: 3,
  };
  try {
    await assert.rejects(issueControllerMqttCredential(args), /EMQX rejected device credential management/);
    const retried = await issueControllerMqttCredential(args);
    assert.equal(users.size, 1);
    assert.equal(retried.password.length, 43);
    assert.ok(passwords.every(password => password === retried.password));
    const rules = aclBodies.at(-1)?.rules as Array<Record<string, unknown>>;
    assert.ok(rules.every(rule => rule.topic === "#" || (typeof rule.topic === "string" && rule.topic.startsWith("smartassist/house-123/"))));
    const anotherHouse = await issueControllerMqttCredential({ ...args, houseId: "house-other" });
    assert.notEqual(anotherHouse.password, retried.password);
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("revokes both the MQTT user and its per-user ACL", async () => {
  const originalFetch = globalThis.fetch;
  const requests: Array<{ url: string; method: string }> = [];
  globalThis.fetch = (async (input: RequestInfo | URL, init?: RequestInit) => {
    requests.push({ url: String(input), method: init?.method ?? "GET" });
    return new Response(null, { status: 204 });
  }) as typeof fetch;
  try {
    await revokeControllerMqttCredential(env, "sa_001122aabbcc_g3");
    assert.deepEqual(requests.map(request => request.method), ["DELETE", "DELETE"]);
    assert.ok(requests.every(request => request.url.endsWith("sa_001122aabbcc_g3")));
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("retries partial revocation safely when one EMQX delete fails", async () => {
  const originalFetch = globalThis.fetch;
  let aclDeleteCount = 0;
  globalThis.fetch = (async (input: RequestInfo | URL, init?: RequestInit) => {
    const url = String(input);
    if (url.includes("/authorization/")) {
      aclDeleteCount++;
      return new Response(null, { status: aclDeleteCount === 1 ? 503 : 204 });
    }
    return new Response(null, { status: aclDeleteCount === 0 ? 204 : 404 });
  }) as typeof fetch;
  try {
    await assert.rejects(revokeControllerMqttCredential(env, "sa_001122aabbcc_g3"));
    await revokeControllerMqttCredential(env, "sa_001122aabbcc_g3");
    assert.equal(aclDeleteCount, 2);
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("rejects MQTT issuance if controller identity or House ownership does not match", () => {
  const controller = {
    controllerId: "CTRL_001122aabbcc",
    activeHouseId: "house-123",
    authCredentialStatus: "active",
    authCredentialGeneration: 3,
    pendingUnpairOperationId: null,
  };
  const house = { mainControllerId: "CTRL_001122aabbcc", pendingUnpairOperationId: null };
  assert.doesNotThrow(() => assertMqttHouseAssignment(controller, house, "CTRL_001122aabbcc", "house-123", 3));
  assert.throws(() => assertMqttHouseAssignment(controller, house, "CTRL_001122aabbcc", "house-other", 3));
  assert.throws(() => assertMqttHouseAssignment(controller, { ...house, mainControllerId: "CTRL_ff1122aabbcc" }, "CTRL_001122aabbcc", "house-123", 3));
  assert.throws(() => assertMqttHouseAssignment(controller, house, "CTRL_001122aabbcc", "house-123", 2));
});
