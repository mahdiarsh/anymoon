import http from 'node:http';
import https from 'node:https';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { upgradeWebSocket } from './ws.mjs';
import { RendezvousRegistry } from './registry.mjs';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const PORTAL_DIR = path.resolve(__dirname, '..', 'web-portal');
const UPDATES_DIR = path.resolve(__dirname, '..', 'updates');

const MIME_TYPES = {
  '.html': 'text/html; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.mjs': 'text/javascript; charset=utf-8',
  '.svg': 'image/svg+xml',
  '.json': 'application/json; charset=utf-8',
  '.png': 'image/png',
};

function parseStunServers(envVal) {
  if (!envVal) {
    return [
      { urls: 'stun:stun.l.google.com:19302' },
      { urls: 'stun:stun.cloudflare.com:3478' },
    ];
  }
  return envVal
    .split(',')
    .map((s) => s.trim())
    .filter((s) => s.startsWith('stun:')) // Strictly STUN only — never TURN relay
    .map((urls) => ({ urls }));
}

export function createRendezvousServer(options = {}) {
  const stunServers = options.stunServers || parseStunServers(process.env.STUN_SERVERS);
  const registry = new RendezvousRegistry({
    stunServers,
    heartbeatIntervalMs: options.heartbeatIntervalMs || Number(process.env.HEARTBEAT_INTERVAL_MS || 25000),
    staleTimeoutMs: options.staleTimeoutMs || Number(process.env.STALE_TIMEOUT_MS || 65000),
    rateLimits: options.rateLimits,
  });

  const requestHandler = (req, res) => {
    const url = new URL(req.url || '/', `http://${req.headers.host || 'localhost'}`);

    // Security headers
    res.setHeader('X-Content-Type-Options', 'nosniff');
    res.setHeader('X-Frame-Options', 'DENY');
    res.setHeader('Referrer-Policy', 'no-referrer');

    if (req.method === 'GET' && url.pathname === '/api/stun-config') {
      res.writeHead(200, {
        'Content-Type': 'application/json; charset=utf-8',
        'Cache-Control': 'no-store',
        'Access-Control-Allow-Origin': '*',
      });
      res.end(
        JSON.stringify({
          protocolVersion: 1,
          relayAllowed: false,
          iceServers: stunServers,
        })
      );
      return;
    }

    if (req.method === 'GET' && url.pathname === '/healthz') {
      res.writeHead(200, {
        'Content-Type': 'application/json; charset=utf-8',
        'Cache-Control': 'no-store',
      });
      res.end(JSON.stringify({ ok: true, ...registry.getMetrics() }));
      return;
    }

    // Lightweight online status check so clients do not open a viewer window for offline hosts.
    if (req.method === 'GET' && url.pathname.startsWith('/api/status/')) {
      const targetId = url.pathname.slice('/api/status/'.length).replace(/\D/g, '');
      const ip = req.socket.remoteAddress || 'unknown';
      const rl = registry.limiter.consume(`status:${ip}`, 120, 60_000);
      if (!rl.allowed) {
        res.writeHead(429, { 'Content-Type': 'application/json; charset=utf-8' });
        res.end(JSON.stringify({ error: 'RATE_LIMITED' }));
        return;
      }
      const online = registry.isDeviceOnline(targetId);
      res.writeHead(200, {
        'Content-Type': 'application/json; charset=utf-8',
        'Cache-Control': 'no-store',
        'Access-Control-Allow-Origin': '*',
      });
      res.end(JSON.stringify({ deviceId: targetId, online }));
      return;
    }

    // Self-hosted update endpoint: GET /updates/latest.json and GET /updates/<artifact>
    if ((req.method === 'GET' || req.method === 'HEAD') && url.pathname.startsWith('/updates/')) {
      const rel = url.pathname.slice('/updates/'.length);
      if (!rel || rel.includes('..') || rel.includes('\\')) {
        res.writeHead(400);
        res.end('Invalid path');
        return;
      }
      const target = path.resolve(UPDATES_DIR, rel);
      if (!target.startsWith(UPDATES_DIR + path.sep)) {
        res.writeHead(403);
        res.end('Forbidden');
        return;
      }
      if (fs.existsSync(target) && fs.statSync(target).isFile()) {
        const ext = path.extname(target).toLowerCase();
        const isManifest = ext === '.json';
        res.writeHead(200, {
          'Content-Type': isManifest ? 'application/json; charset=utf-8' : 'application/octet-stream',
          'Content-Length': fs.statSync(target).size,
          'Cache-Control': isManifest ? 'no-store' : 'public, max-age=3600',
        });
        if (req.method === 'HEAD') res.end();
        else fs.createReadStream(target).pipe(res);
        return;
      }
      res.writeHead(404, { 'Content-Type': 'application/json; charset=utf-8' });
      res.end(JSON.stringify({ error: 'Update file not found' }));
      return;
    }

    if (req.method === 'GET' || req.method === 'HEAD') {
      const relPath = url.pathname === '/' ? 'index.html' : url.pathname.replace(/^\/+/, '');
      const fullPath = path.resolve(PORTAL_DIR, relPath);
      if (!fullPath.startsWith(PORTAL_DIR + path.sep) && fullPath !== PORTAL_DIR) {
        res.writeHead(403);
        res.end('Forbidden');
        return;
      }
      if (fs.existsSync(fullPath) && fs.statSync(fullPath).isFile()) {
        const ext = path.extname(fullPath).toLowerCase();
        res.writeHead(200, {
          'Content-Type': MIME_TYPES[ext] || 'application/octet-stream',
          'Cache-Control': (ext === '.html' || ext === '.css' || ext === '.js') ? 'no-cache, must-revalidate' : 'public, max-age=3600',
        });
        if (req.method === 'HEAD') {
          res.end();
        } else {
          fs.createReadStream(fullPath).pipe(res);
        }
        return;
      }
    }

    res.writeHead(404, { 'Content-Type': 'application/json; charset=utf-8' });
    res.end(JSON.stringify({ error: 'Not Found' }));
  };

  let server;
  const tlsCert = options.tlsCert || process.env.TLS_CERT_PATH;
  const tlsKey = options.tlsKey || process.env.TLS_KEY_PATH;

  if (tlsCert && tlsKey) {
    server = https.createServer(
      {
        cert: fs.readFileSync(tlsCert),
        key: fs.readFileSync(tlsKey),
        minVersion: 'TLSv1.2',
      },
      requestHandler
    );
  } else {
    server = http.createServer(requestHandler);
  }

  server.on('upgrade', (req, socket, head) => {
    const url = new URL(req.url || '/', `http://${req.headers.host || 'localhost'}`);
    // Never accept secrets in query string
    if (url.searchParams.has('token') || url.searchParams.has('pin') || url.searchParams.has('secret')) {
      socket.write('HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\nSecrets forbidden in query string');
      socket.destroy();
      return;
    }
    if (url.pathname !== '/ws') {
      socket.write('HTTP/1.1 404 Not Found\r\nConnection: close\r\n\r\n');
      socket.destroy();
      return;
    }
    const conn = upgradeWebSocket(req, socket, head);
    if (conn) {
      registry.attachClient(conn);
    }
  });

  server.on('close', () => {
    registry.destroy();
  });

  return { server, registry };
}

// Run directly when executed as main entrypoint
const isMain = process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url);
if (isMain) {
  const host = process.env.BIND_HOST || '0.0.0.0';
  const port = Number(process.env.PORT || 8443);
  const { server } = createRendezvousServer();
  server.listen(port, host, () => {
    const proto = process.env.TLS_CERT_PATH ? 'https/wss' : 'http/ws';
    console.log(`[anymoon-rendezvous] listening on ${proto}://${host}:${port} (control-plane only, zero media relay)`);
  });
}
