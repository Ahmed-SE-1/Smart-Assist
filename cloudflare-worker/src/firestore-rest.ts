import { ApiError } from "./errors.ts";
import type { Env, PairingSnapshot, PairingStore, PairingTransaction } from "./types.ts";
import { GoogleAdminAuth } from "./google-auth.ts";

type Value = Record<string, unknown>;
interface Ref { collection?: string; id?: string; path?: string; }
interface Write { update?: Value; delete?: string; updateMask?: { fieldPaths: string[] }; currentDocument?: { exists: boolean }; }

function encode(value: unknown): Value {
  if (value === null) return { nullValue: null };
  if (typeof value === "string") return { stringValue: value };
  if (typeof value === "boolean") return { booleanValue: value };
  if (typeof value === "number") return Number.isInteger(value) ? { integerValue: String(value) } : { doubleValue: value };
  if (value instanceof Date) return { timestampValue: value.toISOString() };
  if (Array.isArray(value)) return { arrayValue: { values: value.map(encode) } };
  if (typeof value === "object") return { mapValue: { fields: encodeFields(value as Value) } };
  throw new ApiError("invalid-argument", "Unsupported Firestore value.");
}
function encodeFields(data: Value): Record<string, Value> {
  return Object.fromEntries(Object.entries(data).map(([key, value]) => [key, encode(value)]));
}
function decode(value: Value | undefined): unknown {
  if (!value) return undefined;
  if ("nullValue" in value) return null;
  if ("stringValue" in value) return value.stringValue;
  if ("booleanValue" in value) return value.booleanValue;
  if ("integerValue" in value) return Number(value.integerValue);
  if ("doubleValue" in value) return value.doubleValue;
  if ("timestampValue" in value) return new Date(String(value.timestampValue));
  if ("arrayValue" in value) return (((value.arrayValue as Value).values ?? []) as Value[]).map(decode);
  if ("mapValue" in value) return decodeFields(((value.mapValue as Value).fields ?? {}) as Record<string, Value>);
  return undefined;
}
function decodeFields(fields: Record<string, Value> = {}): Value {
  return Object.fromEntries(Object.entries(fields).map(([key, value]) => [key, decode(value)]));
}
/** Relative document path for a top-level `{collection,id}` or nested `{path}` reference. */
function relativeDocPath(ref: Ref): string {
  if (typeof ref.path === "string") return encodeDocumentPath(ref.path);
  if (!ref.collection || !/^[A-Za-z0-9_-]{1,150}$/.test(ref.collection) || !ref.id || ref.id.includes("/")) throw new ApiError("invalid-argument", "Invalid Firestore document reference.");
  return `${ref.collection}/${encodeURIComponent(ref.id)}`;
}
function encodeDocumentPath(documentPath: string): string {
  const segments = documentPath.split("/");
  if (segments.length < 2 || segments.length % 2 !== 0 ||
    segments.some(segment => !/^[A-Za-z0-9_-]{1,150}$/.test(segment))) {
    throw new ApiError("invalid-argument", "Invalid Firestore document path.");
  }
  return segments.map((segment, index) => index % 2 === 0 ? segment : encodeURIComponent(segment)).join("/");
}
function refName(projectId: string, ref: Ref): string {
  return `projects/${projectId}/databases/(default)/documents/${relativeDocPath(ref)}`;
}

export class FirestoreRestStore implements PairingStore {
  private readonly root: string;
  constructor(private readonly projectId: string, private readonly auth: GoogleAdminAuth, private readonly fetcher: typeof fetch = (input, init) => globalThis.fetch(input, init)) {
    this.root = `https://firestore.googleapis.com/v1/projects/${projectId}/databases/(default)/documents`;
  }
  doc(collection: string, id: string): object { return { collection, id } satisfies Ref; }

  async get(collection: string, id: string): Promise<Value | undefined> {
    const ref = { collection, id };
    const response = await this.request(`${this.root}/${collection}/${encodeURIComponent(id)}`);
    if (response.status === 404) return undefined;
    if (!response.ok) throw await firestoreError(response);
    return decodeFields(((await firestoreJson(response)) as Value).fields as Record<string, Value>);
  }

  async getPath(documentPath: string): Promise<Value | undefined> {
    const response = await this.request(`${this.root}/${encodeDocumentPath(documentPath)}`);
    if (response.status === 404) return undefined;
    if (!response.ok) throw await firestoreError(response);
    return decodeFields(((await firestoreJson(response)) as Value).fields as Record<string, Value>);
  }

  /** Runs a query on a top-level collection, or a subcollection of `parentPath`. */
  async query(collection: string, structuredQuery: Record<string, unknown>, parentPath?: string): Promise<Array<{ id: string; data: Value }>> {
    const parent = parentPath === undefined ? this.root : `${this.root}/${encodeDocumentPath(parentPath)}`;
    const response = await this.request(`${parent}:runQuery`, { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify({ structuredQuery: { ...structuredQuery, from: [{ collectionId: collection }] } }) });
    if (!response.ok) throw await firestoreError(response);
    const rows = await firestoreJson(response) as Array<{ document?: { name: string; fields?: Record<string, Value> } }>;
    return rows.flatMap(row => row.document ? [{ id: row.document.name.split("/").pop()!, data: decodeFields(row.document.fields) }] : []);
  }

  async runTransaction<T>(operation: (transaction: PairingTransaction) => Promise<T>): Promise<T> {
    for (let attempt = 0; attempt < 5; attempt++) {
      const begin = await this.request(`${this.root}:beginTransaction`, { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify({ options: { readWrite: {} } }) });
      if (!begin.ok) throw await firestoreError(begin);
      const transactionId = String(((await firestoreJson(begin) as Value).transaction));
      const writes: Write[] = [];
      const tx: PairingTransaction = {
        get: async raw => {
          const ref = raw as Ref;
          const response = await this.request(`${this.root}/${relativeDocPath(ref)}?transaction=${encodeURIComponent(transactionId)}`);
          if (response.status === 404) return snapshot(false);
          if (!response.ok) throw await firestoreError(response);
          const data = await firestoreJson(response) as { fields?: Record<string, Value> };
          return snapshot(true, decodeFields(data.fields));
        },
        create: (raw, data) => {
          const ref = raw as Ref;
          writes.push({ update: { name: refName(this.projectId, ref), fields: encodeFields(data) }, currentDocument: { exists: false } });
        },
        update: (raw, data) => {
          const ref = raw as Ref;
          writes.push({ update: { name: refName(this.projectId, ref), fields: encodeFields(data) }, updateMask: { fieldPaths: Object.keys(data) } });
        },
      };
      try {
        const result = await operation(tx);
        if (writes.length) {
          const response = await this.request(`${this.root}:commit`, { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify({ transaction: transactionId, writes }) });
          if (!response.ok) {
            if (response.status === 409 || response.status === ABORTED) {
              await this.rollback(transactionId);
              continue;
            }
            throw await firestoreError(response);
          }
        } else {
          await this.request(`${this.root}:rollback`, { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify({ transaction: transactionId }) });
        }
        return result;
      } catch (error) {
        await this.rollback(transactionId);
        if (error instanceof ApiError && error.status === 409 && attempt < 4) continue;
        throw error;
      }
    }
    throw new ApiError("unavailable", "Firestore transaction could not be completed after retries.");
  }

  private async request(url: string, init: RequestInit = {}): Promise<Response> {
    let accessToken: string;
    try {
      accessToken = await this.auth.accessToken();
    } catch (error) {
      console.error("firestore_request_failed", { category: "oauth_token_acquisition", errorName: error instanceof Error ? error.name : "unknown" });
      throw error;
    }
    let response: Response;
    try {
      response = await this.fetcher(url, { ...init, headers: { ...(init.headers ?? {}), Authorization: `Bearer ${accessToken}` }, signal: init.signal ?? AbortSignal.timeout(10_000) });
    } catch (error) {
      console.error("firestore_request_failed", { category: error instanceof Error && error.name === "AbortError" ? "timeout" : error instanceof TypeError ? "network" : "fetch_error" });
      throw new ApiError("unavailable", "Firestore is temporarily unavailable.");
    }
    return response;
  }
  private async rollback(transactionId: string): Promise<void> {
    try {
      await this.request(`${this.root}:rollback`, { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify({ transaction: transactionId }) });
    } catch { /* original operation or commit error is authoritative */ }
  }
}
function snapshot(exists: boolean, data?: Value): PairingSnapshot { return { exists, data: () => data }; }
const ABORTED = 409;
async function firestoreError(response: Response): Promise<ApiError> {
  const status = response.status;
  const body = await response.clone().json().catch(() => undefined) as GoogleErrorBody | undefined;
  const upstream = body?.error;
  const messageCategory = classifyGoogleMessage(upstream?.message);
  const statusCategory = status === 401 ? "unauthorized" : status === 403 ? "permission_denied" : status === 404 ? "not_found" : status === 429 ? "rate_limited" : status >= 500 ? "upstream_server" : "http_error";
  const details = Array.isArray(upstream?.details) ? upstream.details : [];
  const errorInfo = details.filter(isRecord).map(detail => ({
    ...(safeDiagnosticCode(detail.reason) ? { reason: safeDiagnosticCode(detail.reason) } : {}),
    ...(safeDiagnosticDomain(detail.domain) ? { domain: safeDiagnosticDomain(detail.domain) } : {}),
  })).filter(detail => detail.reason || detail.domain).slice(0, 3);
  console.error("firestore_http_failed", {
    status,
    category: statusCategory,
    ...(safeDiagnosticCode(upstream?.status) ? { googleStatus: safeDiagnosticCode(upstream?.status) } : {}),
    ...(typeof upstream?.code === "number" && Number.isInteger(upstream.code) ? { googleCode: upstream.code } : {}),
    ...(messageCategory ? { messageCategory } : {}),
    ...(errorInfo.length ? { errorInfo } : {}),
    ...(!body ? { errorBodyCategory: "invalid_or_unavailable_json" } : {}),
  });
  // Never forward raw upstream response bodies; they can contain request details.
  return new ApiError(status === 404 ? "not-found" : status === 403 ? "permission-denied" : status === 409 ? "unavailable" : status >= 500 ? "unavailable" : "internal", "Firestore request failed.");
}

interface GoogleErrorBody { error?: { code?: unknown; message?: unknown; status?: unknown; details?: unknown }; }
function isRecord(value: unknown): value is Record<string, unknown> { return value !== null && typeof value === "object" && !Array.isArray(value); }
function safeDiagnosticCode(value: unknown): string | undefined {
  return typeof value === "string" && /^[A-Z][A-Z0-9_]{0,63}$/.test(value) ? value : undefined;
}
function safeDiagnosticDomain(value: unknown): string | undefined {
  return typeof value === "string" && /^[a-z0-9.-]{1,100}$/i.test(value) ? value : undefined;
}
function classifyGoogleMessage(value: unknown): string | undefined {
  if (typeof value !== "string") return undefined;
  const message = value.toLowerCase();
  if (message.includes("permission") || message.includes("denied")) return "permission_denied";
  if (message.includes("unauthenticated") || message.includes("credential") || message.includes("token")) return "authentication";
  if (message.includes("quota") || message.includes("rate limit")) return "quota_or_rate_limit";
  if (message.includes("not found")) return "not_found";
  if (message.includes("invalid") || message.includes("malformed")) return "invalid_request";
  return "other";
}

async function firestoreJson(response: Response): Promise<unknown> {
  try { return await response.json(); }
  catch {
    console.error("firestore_response_invalid", { category: "invalid_json", status: response.status });
    throw new ApiError("unavailable", "Firestore is temporarily unavailable.");
  }
}
