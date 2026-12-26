import test from 'node:test';
import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import http from 'node:http';
import net from 'node:net';
import { createRendezvousServer } from '../src/server.mjs';

function hmacHex(key, msg) {
  return crypto.createHmac('sha256', key).update(msg).digest('hex');
}

function sha256Hex(s) {
  return crypto.createHash('sha256').update(s).digest('hex');
}

/**
 * Minimal RFC 6455 masked client for testing the Rendezvous server with zero dependencies.
 */
function connectWsClient(port, path = '/ws') {
  return new Promise((resolve, reject) => {
    const socket = net.createConnection({ host: '127.0.0.1', port });
    const key = crypto.randomBytes(16).toString('base64');
    let upgraded = false;
    let buf = Buffer.alloc(0);
    const queue = [];
    const waiters = [];

    const pushMsg = (msg) => {
      if (waiters.length > 0) {
        waiters.shift().resolve(msg);
      } else {
        queue.push(msg);
      }
    };

    const client = {
      socket,
      closed: false,
      closeCode: null,
      sendJson(obj) {
        this.sendFrame(0x1, Buffer.from(JSON.stringify(obj), 'utf8'));
      },
      sendBinary(payload) {
        this.sendFrame(0x2, payload);
      },
      sendFrame(opcode, payload) {
        const mask = crypto.randomBytes(4);
        const len = payload.length;
        let hdr;
        if (len < 126) {
          hdr = Buffer.allocUnsafe(2);
          hdr[0] = 0x80 | opcode;
          hdr[1] = 0x80 | len;
        } else if (len < 65536) {
          hdr = Buffer.allocUnsafe(4);
          hdr[0] = 0x80 | opcode;
          hdr[1] = 0x80 | 126;
          hdr.writeUInt16BE(len, 2);
        } else {
          hdr = Buffer.allocUnsafe(10);
          hdr[0] = 0x80 | opcode;
          hdr[1] = 0x80 | 127;
          hdr.writeBigUInt64BE(BigInt(len), 2);
        }
        const masked = Buffer.allocUnsafe(len);
        for (let i = 0; i < len; i++) masked[i] = payload[i] ^ mask[i & 3];
        socket.write(Buffer.concat([hdr, mask, masked]));
      },
      nextMessage(timeoutMs = 3000) {
        if (queue.length > 0) return Promise.resolve(queue.shift());
        return new Promise((res, rej) => {
          const timer = setTimeout(() => rej(new Error('WS message timeout')), timeoutMs);
          waiters.push({
            resolve: (m) => {
              clearTimeout(timer);
              res(m);
            },
          });
        });
      },
      close() {
        socket.destroy();
      },
    };

    socket.on('connect', () => {
      socket.write(
        [
          `GET ${path} HTTP/1.1`,
          `Host: 127.0.0.1:${port}`,
          'Upgrade: websocket',
          'Connection: Upgrade',
          `Sec-WebSocket-Key: ${key}`,
          'Sec-WebSocket-Version: 13',
          '\r\n',
        ].join('\r\n')
      );
    });

    socket.on('data', (chunk) => {
      buf = Buffer.concat([buf, chunk]);
      if (!upgraded) {
        const idx = buf.indexOf('\r\n\r\n');
        if (idx === -1) return;
        const headStr = buf.subarray(0, idx).toString('utf8');
        buf = buf.subarray(idx + 4);
        if (!headStr.startsWith('HTTP/1.1 101')) {
          reject(new Error(`Upgrade rejected: ${headStr.split('\r\n')[0]}`));
          socket.destroy();
          return;
        }
        upgraded = true;
        resolve(client);
      }
      while (buf.length >= 2) {
        const op = buf[0] & 0x0f;
        let len = buf[1] & 0x7f;
        let off = 2;
        if (len === 126) {
          if (buf.length < 4) return;
          len = buf.readUInt16BE(2);
          off = 4;
        } else if (len === 127) {
          if (buf.length < 10) return;
          len = Number(buf.readBigUInt64BE(2));
          off = 10;
        }
        if (buf.length < off + len) return;
        const payload = buf.subarray(off, off + len);
        buf = buf.subarray(off + len);
        if (op === 0x1) {
          pushMsg(JSON.parse(payload.toString('utf8')));
        } else if (op === 0x8) {
          client.closed = true;
          client.closeCode = payload.length >= 2 ? payload.readUInt16BE(0) : 1000;
        }
      }
    });

    socket.on('error', reject);
  });
}

function httpGetJson(port, path) {
  return new Promise((resolve, reject) => {
    http.get(`http://127.0.0.1:${port}${path}`, (res) => {
      let data = '';
      res.on('data', (c) => (data += c));
      res.on('end', () => resolve({ status: res.statusCode, body: JSON.parse(data) }));
    }).on('error', reject);
  });
}

test('Rendezvous Server: STUN config, Host registration, PIN challenge-response, SDP/ICE signaling & zero-relay enforcement', async (t) => {
  const { server } = createRendezvousServer({
    rateLimits: { registerPerMin: 50, connectPerMin: 50, signalPerMin: 300 },
  });
  await new Promise((res) => server.listen(0, '127.0.0.1', res));
  const { port } = server.address();
  t.after(() => server.close());

  // 1. Verify /api/stun-config strictly advertises STUN-only and relayAllowed: false
  const stunRes = await httpGetJson(port, '/api/stun-config');
  assert.equal(stunRes.status, 200);
  assert.equal(stunRes.body.relayAllowed, false);
  assert.ok(stunRes.body.iceServers.length >= 1);
  for (const s of stunRes.body.iceServers) {
    assert.ok(s.urls.startsWith('stun:'), 'Only STUN servers allowed, never TURN');
  }

  // 2. Reject secrets passed in query string
  await assert.rejects(() => connectWsClient(port, '/ws?token=leaked'), /Upgrade rejected/);

  // 3. Host registers and obtains persistent 9-digit Device ID
  const hostWs = await connectWsClient(port);
  t.after(() => hostWs.close());

  const hello = await hostWs.nextMessage();
  assert.equal(hello.type, 'hello');
  assert.equal(hello.protocolVersion, 1);

  const hostSecret = 'super-secret-host-key-12345';
  const commit = sha256Hex(hostSecret);
  const proof = hmacHex(commit, hello.nonce);

  hostWs.sendJson({
    type: 'register',
    role: 'host',
    deviceSecretCommit: commit,
    proof,
    hostMeta: { name: 'DevBox', platform: 'windows', version: '2.1.0', codecs: ['H265', 'H264'] },
  });

  const reg = await hostWs.nextMessage();
  assert.equal(reg.type, 'registered');
  assert.match(reg.deviceId, /^\d{9}$/);
  assert.match(reg.formattedId, /^\d{3}-\d{3}-\d{3}$/);

  // 3b. Verify GET /api/status/:deviceId returns online=true for registered host & false for unknown
  const onlineRes = await fetch(`http://127.0.0.1:${port}/api/status/${reg.deviceId}`);
  assert.equal(onlineRes.status, 200);
  assert.equal((await onlineRes.json()).online, true);
  const offlineRes = await fetch(`http://127.0.0.1:${port}/api/status/000000000`);
  assert.equal(offlineRes.status, 200);
  assert.equal((await offlineRes.json()).online, false);

  // 4. Viewer connects via Device ID, completes HMAC-SHA256 PIN auth, exchanges SDP & ICE
  const viewerWs = await connectWsClient(port);
  t.after(() => viewerWs.close());
  const vHello = await viewerWs.nextMessage();
  assert.equal(vHello.type, 'hello');

  viewerWs.sendJson({ type: 'connect_request', targetDeviceId: reg.formattedId });

  const incoming = await hostWs.nextMessage();
  assert.equal(incoming.type, 'incoming_connection');
  const { sessionId } = incoming;

  const pin = '849201';
  const challenge = crypto.randomBytes(32).toString('hex');
  hostWs.sendJson({
    type: 'auth_challenge',
    sessionId,
    challenge,
    pinRequired: true,
    hostName: 'DevBox',
  });

  const vChal = await viewerWs.nextMessage();
  assert.equal(vChal.type, 'auth_challenge');
  assert.equal(vChal.challenge, challenge);

  // Viewer responds with HMAC-SHA256(pin, challenge + ":" + sessionId)
  const viewerHmac = hmacHex(pin, `${challenge}:${sessionId}`);
  viewerWs.sendJson({ type: 'auth_response', sessionId, hmac: viewerHmac });

  const hostAuthResp = await hostWs.nextMessage();
  assert.equal(hostAuthResp.type, 'auth_response');
  assert.equal(hostAuthResp.hmac, viewerHmac);

  hostWs.sendJson({
    type: 'auth_result',
    sessionId,
    ok: true,
    displays: [{ id: 'display-0', name: 'Main', width: 2560, height: 1440, primary: true }],
  });

  const vAuthRes = await viewerWs.nextMessage();
  assert.equal(vAuthRes.type, 'auth_result');
  assert.equal(vAuthRes.ok, true);

  // SDP Offer -> Host -> SDP Answer -> Viewer
  viewerWs.sendJson({ type: 'sdp_offer', sessionId, sdp: 'v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96\r\n' });
  const hOffer = await hostWs.nextMessage();
  assert.equal(hOffer.type, 'sdp_offer');
  assert.ok(hOffer.sdp.includes('m=video'));

  hostWs.sendJson({
    type: 'sdp_answer',
    sessionId,
    sdp: 'v=0\r\na=candidate:1 1 udp 1686052607 203.0.113.42 54321 typ srflx raddr 192.168.1.5 rport 54321\r\n',
    srflx: '203.0.113.42:54321',
  });
  const vAns = await viewerWs.nextMessage();
  assert.equal(vAns.type, 'sdp_answer');
  assert.equal(vAns.srflx, '203.0.113.42:54321');

  // ICE candidate trickle
  viewerWs.sendJson({
    type: 'ice_candidate',
    sessionId,
    candidate: 'candidate:2 1 udp 1686052607 198.51.100.9 50000 typ srflx raddr 10.0.0.2 rport 50000',
    sdpMid: '0',
    sdpMLineIndex: 0,
  });
  const hCand = await hostWs.nextMessage();
  assert.equal(hCand.type, 'ice_candidate');
  assert.ok(hCand.candidate.includes('typ srflx'));

  // 5. Binary media frames MUST be rejected (strict control-plane only)
  const badWs = await connectWsClient(port);
  t.after(() => badWs.close());
  await badWs.nextMessage(); // hello
  badWs.sendBinary(Buffer.from([0xde, 0xad, 0xbe, 0xef]));
  await new Promise((r) => setTimeout(r, 80));
  assert.equal(badWs.closed, true);
  assert.equal(badWs.closeCode, 1003);
});
