import { ApiError } from "./errors.ts";

interface Bucket {
  timestamps: number[];
}

/**
 * Bounded per-isolate sliding-window rate limiter.
 *
 * Note: Cloudflare Workers isolates do not share memory across PoPs, so this
 * provides per-isolate abuse dampening and should be paired with Cloudflare
 * WAF/Rate Limiting rules in production.
 */
export class SlidingWindowRateLimiter {
  private readonly buckets = new Map<string, Bucket>();

  constructor(private readonly maxKeys = 2048) {}

  consume(key: string, limit: number, windowMs: number, nowMs: number): void {
    const cutoff = nowMs - windowMs;
    const existing = this.buckets.get(key);
    const active = existing
      ? existing.timestamps.filter((ts) => ts > cutoff)
      : [];
    if (active.length >= limit) {
      this.buckets.set(key, { timestamps: active });
      throw new ApiError("resource-exhausted", "Too many requests. Wait briefly and retry.", 429);
    }
    active.push(nowMs);
    if (this.buckets.has(key)) {
      this.buckets.delete(key);
    } else if (this.buckets.size >= this.maxKeys) {
      const oldestKey = this.buckets.keys().next().value;
      if (oldestKey !== undefined) this.buckets.delete(oldestKey);
    }
    this.buckets.set(key, { timestamps: active });
  }

  clear(): void {
    this.buckets.clear();
  }
}
