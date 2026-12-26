/**
 * Sliding-window rate limiter for per-IP request throttling and per-DeviceID auth backoff.
 */
export class RateLimiter {
  constructor() {
    this._buckets = new Map();
    this._authFailures = new Map();
  }

  /**
   * Returns { allowed: true } or { allowed: false, retryAfterMs }.
   */
  consume(key, limit, windowMs) {
    const now = Date.now();
    const cutoff = now - windowMs;
    let timestamps = this._buckets.get(key);
    if (!timestamps) {
      timestamps = [];
      this._buckets.set(key, timestamps);
    }
    while (timestamps.length > 0 && timestamps[0] <= cutoff) {
      timestamps.shift();
    }
    if (timestamps.length >= limit) {
      const retryAfterMs = Math.max(250, timestamps[0] + windowMs - now);
      return { allowed: false, retryAfterMs };
    }
    timestamps.push(now);
    return { allowed: true, retryAfterMs: 0 };
  }

  /**
   * Checks if a Device ID is currently under brute-force auth cooldown.
   */
  checkAuthCooldown(deviceId) {
    const rec = this._authFailures.get(deviceId);
    if (!rec) return { blocked: false, retryAfterMs: 0 };
    const now = Date.now();
    if (rec.blockedUntil > now) {
      return { blocked: true, retryAfterMs: rec.blockedUntil - now };
    }
    return { blocked: false, retryAfterMs: 0 };
  }

  recordAuthFailure(deviceId, maxFailures = 5, cooldownMs = 60_000) {
    const now = Date.now();
    let rec = this._authFailures.get(deviceId);
    if (!rec || now - rec.lastFailAt > cooldownMs * 2) {
      rec = { count: 0, lastFailAt: now, blockedUntil: 0 };
    }
    rec.count += 1;
    rec.lastFailAt = now;
    if (rec.count >= maxFailures) {
      rec.blockedUntil = now + cooldownMs;
      rec.count = 0;
    }
    this._authFailures.set(deviceId, rec);
  }

  clearAuthFailures(deviceId) {
    this._authFailures.delete(deviceId);
  }

  prune(maxAgeMs = 120_000) {
    const now = Date.now();
    for (const [k, arr] of this._buckets.entries()) {
      if (arr.length === 0 || now - arr[arr.length - 1] > maxAgeMs) {
        this._buckets.delete(k);
      }
    }
    for (const [k, rec] of this._authFailures.entries()) {
      if (rec.blockedUntil <= now && now - rec.lastFailAt > maxAgeMs) {
        this._authFailures.delete(k);
      }
    }
  }
}
