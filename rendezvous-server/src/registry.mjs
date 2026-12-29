import crypto from 'node:crypto';
import { RateLimiter } from './rateLimit.mjs';

const DEVICE_ID_RE = /^\d{9}$/;
const HEX64_RE = /^[0-9a-f]{64}$/i;

export function normalizeDeviceId(raw) {
  return String(raw || '').replace(/[\s-]/g, '');
}

export function formatDeviceId(id) {
  const clean = normalizeDeviceId(id);
  if (!DEVICE_ID_RE.test(clean)) return clean;
  return `${clean.slice(0, 3)}-${clean.slice(3, 6)}-${clean.slice(6, 9)}`;
}

function timingSafeHexEqual(a, b) {
  if (typeof a !== 'string' || typeof b !== 'string' || a.length !== b.length) return false;
  try {
    return crypto.timingSafeEqual(Buffer.from(a, 'hex'), Buffer.from(b, 'hex'));
  } catch {
    return false;
  }
}

function computeHmacSha256Hex(keyStr, msgStr) {
  return crypto.createHmac('sha256', keyStr).update(msgStr).digest('hex');
}

/**
 * Control-plane-only Device Registry & WebRTC Signaling Router.
 * Strictly zero media/data relaying: only routes SDP, ICE candidates, and auth handshakes.
 */
export class RendezvousRegistry {
  constructor({
    stunServers = [
      { urls: 'stun:stun.l.google.com:19302' },
      { urls: 'stun:stun.cloudflare.com:3478' },
    ],
    heartbeatIntervalMs = 15_000,
    staleTimeoutMs = 38_000,
    rateLimits = {
      registerPerMin: 60,
      connectPerMin: 60,
      signalPerMin: 600,
    },
  } = {}) {
    this.stunServers = stunServers;
    this.heartbeatIntervalMs = heartbeatIntervalMs;
    this.staleTimeoutMs = staleTimeoutMs;
    this.rateLimits = rateLimits;
    this.limiter = new RateLimiter();

    /** @type {Map<string, { deviceId: string, secretCommit: string, conn: any, hostMeta: object, natStatus: string, activeSessions: number, lastSeen: number }>} */
    this.hosts = new Map();
    /** @type {Map<string, string>} Persisted deviceId -> secretCommit so offline hosts can reclaim their ID */
    this.deviceCommits = new Map();
    /** @type {Map<string, { sessionId: string, hostId: string, hostConn: any, viewerConn: any, authenticated: boolean, createdAt: number }>} */
    this.sessions = new Map();
    /** @type {Set<any>} */
    this.clients = new Set();

    this._sweepTimer = setInterval(() => this.sweepStale(), Math.min(10_000, this.heartbeatIntervalMs));
    this._sweepTimer.unref?.();
  }

  destroy() {
    clearInterval(this._sweepTimer);
    for (const c of this.clients) {
      try {
        c.conn.close(1001, 'server_shutdown');
      } catch {}
    }
    this.clients.clear();
    this.hosts.clear();
    this.sessions.clear();
  }

  isDeviceOnline(rawId) {
    const clean = normalizeDeviceId(rawId);
    if (!DEVICE_ID_RE.test(clean)) return false;
    const host = this.hosts.get(clean);
    if (!host) return false;
    return Date.now() - host.lastSeen <= this.staleTimeoutMs;
  }

  attachClient(conn) {
    const nonce = crypto.randomBytes(32).toString('hex');
    const state = {
      conn,
      nonce,
      role: null, // 'host' | 'viewer'
      deviceId: null,
      sessionIds: new Set(),
      lastActivityAt: Date.now(),
    };
    this.clients.add(state);

    conn.sendJson({
      type: 'hello',
      protocolVersion: 1,
      nonce,
      heartbeatIntervalMs: this.heartbeatIntervalMs,
      stunServers: this.stunServers,
      ts: Date.now(),
    });

    conn.on('message', (raw) => {
      state.lastActivityAt = Date.now();
      this._handleMessage(state, raw);
    });

    conn.on('pong', () => {
      state.lastActivityAt = Date.now();
    });

    conn.on('close', () => {
      this._handleDisconnect(state);
    });

    return state;
  }

  _sendError(conn, code, message, extra = {}) {
    conn.sendJson({
      type: 'error',
      code,
      message,
      ts: Date.now(),
      ...extra,
    });
  }

  _allocateDeviceId() {
    for (let attempt = 0; attempt < 64; attempt++) {
      // 100000000 .. 999999999 (always 9 digits, no leading zero)
      const num = crypto.randomInt(100_000_000, 1_000_000_000);
      const id = String(num);
      if (!this.hosts.has(id) && !this.deviceCommits.has(id)) {
        return id;
      }
    }
    throw new Error('Failed to allocate unique Device ID');
  }

  _handleMessage(state, raw) {
    let msg;
    try {
      msg = JSON.parse(raw);
    } catch {
      return this._sendError(state.conn, 'INVALID_MESSAGE', 'Message must be valid JSON.');
    }
    if (!msg || typeof msg !== 'object' || typeof msg.type !== 'string') {
      return this._sendError(state.conn, 'INVALID_MESSAGE', 'Missing message type.');
    }

    switch (msg.type) {
      case 'register':
        return this._onRegister(state, msg);
      case 'heartbeat':
        return this._onHeartbeat(state, msg);
      case 'connect_request':
        return this._onConnectRequest(state, msg);
      case 'auth_challenge':
        return this._onRelayHostToViewer(state, msg, 'auth_challenge');
      case 'auth_response':
        return this._onRelayViewerToHost(state, msg, 'auth_response');
      case 'auth_result':
        return this._onAuthResult(state, msg);
      case 'sdp_offer':
        return this._onRelayViewerToHost(state, msg, 'sdp_offer', true);
      case 'sdp_answer':
        return this._onRelayHostToViewer(state, msg, 'sdp_answer', true);
      case 'ice_candidate':
        return this._onIceCandidate(state, msg);
      case 'tunnel_start':
        return this._onRelayViewerToHost(state, msg, 'tunnel_start', true);
      case 'tunnel_stop':
        return this._onRelayViewerToHost(state, msg, 'tunnel_stop', true);
      case 'tunnel_input':
        return this._onTunnelInput(state, msg);
      case 'tunnel_frame':
        return this._onRelayHostToViewer(state, msg, 'tunnel_frame', true);
      case 'tunnel_clipboard':
        return this._onRelayHostToViewer(state, msg, 'tunnel_clipboard', true);
      case 'peer_disconnected':
        return this._onPeerDisconnected(state, msg);
      default:
        return this._sendError(state.conn, 'INVALID_MESSAGE', `Unsupported message type: ${msg.type}`);
    }
  }

  _onRegister(state, msg) {
    const rl = this.limiter.consume(`reg:${state.conn.remoteAddress}`, this.rateLimits.registerPerMin, 60_000);
    if (!rl.allowed) {
      return this._sendError(state.conn, 'RATE_LIMITED', 'Too many registration attempts.', {
        retryAfterMs: rl.retryAfterMs,
      });
    }

    const commit = String(msg.deviceSecretCommit || '').toLowerCase();
    const proof = String(msg.proof || '').toLowerCase();
    if (!HEX64_RE.test(commit) || !HEX64_RE.test(proof)) {
      return this._sendError(
        state.conn,
        'INVALID_MESSAGE',
        'register requires 64-hex deviceSecretCommit and HMAC-SHA256 proof.'
      );
    }

    // Verify proof-of-possession: HMAC-SHA256(commit, serverNonce)
    const expectedProof = computeHmacSha256Hex(commit, state.nonce);
    if (!timingSafeHexEqual(proof, expectedProof)) {
      return this._sendError(state.conn, 'AUTH_FAILED', 'Invalid device registration proof.');
    }

    const regenerate = Boolean(msg.regenerate);
    let deviceId = normalizeDeviceId(msg.deviceId);

    if (regenerate && state.deviceId) {
      this.hosts.delete(state.deviceId);
      this.deviceCommits.delete(state.deviceId);
      deviceId = '';
    }

    if (deviceId) {
      if (!DEVICE_ID_RE.test(deviceId)) {
        return this._sendError(state.conn, 'INVALID_DEVICE_ID', 'Device ID must be 9 numeric digits.');
      }
      const existingCommit = this.deviceCommits.get(deviceId);
      if (existingCommit && !timingSafeHexEqual(existingCommit, commit)) {
        return this._sendError(
          state.conn,
          'DEVICE_ID_TAKEN',
          'This Device ID belongs to another host secret.'
        );
      }
      // If the same host is reconnecting, evict its stale socket
      const prevHost = this.hosts.get(deviceId);
      if (prevHost && prevHost.conn !== state.conn) {
        try {
          prevHost.conn.close(1000, 'replaced_by_reconnect');
        } catch {}
      }
    } else {
      deviceId = this._allocateDeviceId();
    }

    this.deviceCommits.set(deviceId, commit);
    state.role = 'host';
    state.deviceId = deviceId;

    const hostMeta = msg.hostMeta && typeof msg.hostMeta === 'object' ? msg.hostMeta : {};
    this.hosts.set(deviceId, {
      deviceId,
      secretCommit: commit,
      conn: state.conn,
      hostMeta: {
        name: String(hostMeta.name || 'AnyMoon Host').slice(0, 64),
        platform: String(hostMeta.platform || 'unknown').slice(0, 24),
        version: String(hostMeta.version || '0.0.0').slice(0, 24),
        codecs: Array.isArray(hostMeta.codecs) ? hostMeta.codecs.slice(0, 4).map(String) : ['H264'],
      },
      natStatus: 'unknown',
      activeSessions: 0,
      lastSeen: Date.now(),
    });

    state.conn.sendJson({
      type: 'registered',
      deviceId,
      formattedId: formatDeviceId(deviceId),
      stunServers: this.stunServers,
      heartbeatIntervalMs: this.heartbeatIntervalMs,
      ts: Date.now(),
    });
  }

  _onHeartbeat(state, msg) {
    if (state.role === 'host' && state.deviceId) {
      const h = this.hosts.get(state.deviceId);
      if (h) {
        h.lastSeen = Date.now();
        if (typeof msg.natStatus === 'string') h.natStatus = msg.natStatus.slice(0, 24);
        if (Number.isInteger(msg.activeSessions)) h.activeSessions = Math.max(0, msg.activeSessions);
      }
    }
    state.conn.sendJson({ type: 'heartbeat_ack', ts: Date.now() });
  }

  _onConnectRequest(state, msg) {
    const rl = this.limiter.consume(`conn:${state.conn.remoteAddress}`, this.rateLimits.connectPerMin, 60_000);
    if (!rl.allowed) {
      return this._sendError(state.conn, 'RATE_LIMITED', 'Too many connection attempts. Please wait.', {
        retryAfterMs: rl.retryAfterMs,
      });
    }

    const targetId = normalizeDeviceId(msg.targetDeviceId);
    if (!DEVICE_ID_RE.test(targetId)) {
      return this._sendError(state.conn, 'INVALID_DEVICE_ID', 'Please enter a valid 9-digit Device ID.');
    }

    const cooldown = this.limiter.checkAuthCooldown(targetId);
    if (cooldown.blocked) {
      return this._sendError(
        state.conn,
        'RATE_LIMITED',
        'Too many failed PIN attempts for this device. Try again shortly.',
        { retryAfterMs: cooldown.retryAfterMs }
      );
    }

    const host = this.hosts.get(targetId);
    if (!host || host.conn.closed) {
      return this._sendError(
        state.conn,
        'DEVICE_OFFLINE',
        `Device ${formatDeviceId(targetId)} is not currently online.`
      );
    }

    const sessionId = crypto.randomUUID();
    state.role = 'viewer';
    state.sessionIds.add(sessionId);

    this.sessions.set(sessionId, {
      sessionId,
      hostId: targetId,
      hostConn: host.conn,
      viewerConn: state.conn,
      authenticated: false,
      createdAt: Date.now(),
    });

    const viewerMeta = msg.viewerMeta && typeof msg.viewerMeta === 'object' ? msg.viewerMeta : {};
    host.conn.sendJson({
      type: 'incoming_connection',
      sessionId,
      viewerMeta: {
        name: String(viewerMeta.name || '').slice(0, 80),
        userAgent: String(viewerMeta.userAgent || '').slice(0, 128),
        platform: String(viewerMeta.platform || 'web').slice(0, 32),
      },
      ts: Date.now(),
    });
  }

  _onRelayHostToViewer(state, msg, type, requireAuth = false) {
    const sessionId = String(msg.sessionId || '');
    const sess = this.sessions.get(sessionId);
    if (!sess || sess.hostConn !== state.conn) {
      // Harmless late frame/candidate after disconnect — drop silently instead of poisoning host state!
      if (type === 'tunnel_frame' || type === 'tunnel_clipboard' || type === 'ice_candidate') return;
      return this._sendError(state.conn, 'SESSION_NOT_FOUND', 'Unknown or expired signaling session.', {
        sessionId,
      });
    }
    if (requireAuth && !sess.authenticated) {
      return this._sendError(state.conn, 'AUTH_FAILED', 'Session is not authenticated.', { sessionId });
    }
    sess.viewerConn.sendJson({ ...msg, type, sessionId, ts: Date.now() });
  }

  _onTunnelInput(state, msg) {
    const sessionId = String(msg.sessionId || '');
    const sess = this.sessions.get(sessionId);
    if (!sess || sess.viewerConn !== state.conn || !sess.authenticated) return;
    sess.hostConn.sendJson({ ...msg, type: 'tunnel_input', sessionId, ts: Date.now() });
  }

  _onRelayViewerToHost(state, msg, type, requireAuth = false) {
    const rl = this.limiter.consume(`sig:${state.conn.remoteAddress}`, this.rateLimits.signalPerMin, 60_000);
    if (!rl.allowed) {
      return this._sendError(state.conn, 'RATE_LIMITED', 'Signaling rate limit exceeded.', {
        retryAfterMs: rl.retryAfterMs,
      });
    }
    const sessionId = String(msg.sessionId || '');
    const sess = this.sessions.get(sessionId);
    if (!sess || sess.viewerConn !== state.conn) {
      if (type === 'tunnel_stop' || type === 'ice_candidate') return;
      return this._sendError(state.conn, 'SESSION_NOT_FOUND', 'Unknown or expired signaling session.', {
        sessionId,
      });
    }
    if (requireAuth && !sess.authenticated) {
      return this._sendError(state.conn, 'AUTH_FAILED', 'Session is not authenticated.', { sessionId });
    }
    sess.hostConn.sendJson({ ...msg, type, sessionId, ts: Date.now() });
  }

  _onAuthResult(state, msg) {
    const sessionId = String(msg.sessionId || '');
    const sess = this.sessions.get(sessionId);
    if (!sess || sess.hostConn !== state.conn) {
      return this._sendError(state.conn, 'SESSION_NOT_FOUND', 'Unknown or expired signaling session.', {
        sessionId,
      });
    }
    const ok = Boolean(msg.ok);
    if (ok) {
      sess.authenticated = true;
      this.limiter.clearAuthFailures(sess.hostId);
    } else {
      this.limiter.recordAuthFailure(sess.hostId);
    }
    sess.viewerConn.sendJson({
      type: 'auth_result',
      sessionId,
      ok,
      code: ok ? undefined : String(msg.code || 'AUTH_FAILED'),
      message: ok ? undefined : String(msg.message || 'Invalid access PIN.'),
      displays: ok && Array.isArray(msg.displays) ? msg.displays : undefined,
      ts: Date.now(),
    });
    if (!ok) {
      this.sessions.delete(sessionId);
    }
  }

  _onIceCandidate(state, msg) {
    const rl = this.limiter.consume(`sig:${state.conn.remoteAddress}`, this.rateLimits.signalPerMin, 60_000);
    if (!rl.allowed) return;
    const sessionId = String(msg.sessionId || '');
    const sess = this.sessions.get(sessionId);
    if (!sess || !sess.authenticated) return;

    const payload = {
      type: 'ice_candidate',
      sessionId,
      candidate: typeof msg.candidate === 'string' ? msg.candidate.slice(0, 1024) : '',
      sdpMid: typeof msg.sdpMid === 'string' ? msg.sdpMid.slice(0, 64) : '0',
      sdpMLineIndex: Number.isInteger(msg.sdpMLineIndex) ? msg.sdpMLineIndex : 0,
      ts: Date.now(),
    };
    if (sess.hostConn === state.conn) {
      sess.viewerConn.sendJson(payload);
    } else if (sess.viewerConn === state.conn) {
      sess.hostConn.sendJson(payload);
    }
  }

  _onPeerDisconnected(state, msg) {
    const sessionId = String(msg.sessionId || '');
    const sess = this.sessions.get(sessionId);
    if (!sess) return;
    const reason = String(msg.reason || 'peer_closed').slice(0, 64);
    if (sess.hostConn === state.conn) {
      sess.viewerConn.sendJson({ type: 'peer_disconnected', sessionId, reason, ts: Date.now() });
      this.sessions.delete(sessionId);
    } else if (sess.viewerConn === state.conn) {
      sess.hostConn.sendJson({ type: 'peer_disconnected', sessionId, reason, ts: Date.now() });
      this.sessions.delete(sessionId);
    }
  }

  _handleDisconnect(state) {
    this.clients.delete(state);

    if (state.role === 'host' && state.deviceId) {
      const h = this.hosts.get(state.deviceId);
      if (h && h.conn === state.conn) {
        this.hosts.delete(state.deviceId);
      }
      for (const [sid, sess] of this.sessions.entries()) {
        if (sess.hostConn === state.conn) {
          sess.viewerConn.sendJson({
            type: 'peer_disconnected',
            sessionId: sid,
            reason: 'host_offline',
            ts: Date.now(),
          });
          this.sessions.delete(sid);
        }
      }
    } else if (state.role === 'viewer') {
      for (const sid of state.sessionIds) {
        const sess = this.sessions.get(sid);
        if (sess && sess.viewerConn === state.conn) {
          sess.hostConn.sendJson({
            type: 'peer_disconnected',
            sessionId: sid,
            reason: 'viewer_disconnected',
            ts: Date.now(),
          });
          this.sessions.delete(sid);
        }
      }
    }
  }

  sweepStale() {
    const now = Date.now();
    for (const state of this.clients) {
      const idleMs = now - state.lastActivityAt;
      if (idleMs > this.staleTimeoutMs) {
        state.conn.close(1001, 'heartbeat_timeout');
      } else if (idleMs > this.heartbeatIntervalMs) {
        state.conn.ping();
      }
    }
    // Prune unauthenticated signaling sessions older than 2 minutes
    for (const [sid, sess] of this.sessions.entries()) {
      if (!sess.authenticated && now - sess.createdAt > 120_000) {
        this.sessions.delete(sid);
      }
    }
    this.limiter.prune();
  }

  getMetrics() {
    return {
      onlineHosts: this.hosts.size,
      activeSignalingSessions: this.sessions.size,
      connectedSockets: this.clients.size,
      relayAllowed: false,
    };
  }
}
