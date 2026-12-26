import crypto from 'node:crypto';
import { EventEmitter } from 'node:events';

const WS_MAGIC_GUID = '258EAFA5-E914-47DA-95CA-C5AB0DC85B11';

export const WS_OP = {
  CONTINUATION: 0x0,
  TEXT: 0x1,
  BINARY: 0x2,
  CLOSE: 0x8,
  PING: 0x9,
  PONG: 0xa,
};

export const MAX_CONTROL_FRAME_BYTES = 1536 * 1024; // 1.5 MiB (supports crisp full-HD fallback tunnel frames)

/**
 * Lightweight RFC 6455 WebSocket connection wrapper over a Node.js net.Socket / tls.TLSSocket.
 * Enforces strict control-plane frame size limits and zero-dependency operation.
 */
export class WsConnection extends EventEmitter {
  constructor(socket, { remoteAddress = 'unknown', maxPayloadBytes = MAX_CONTROL_FRAME_BYTES } = {}) {
    super();
    this.socket = socket;
    this.remoteAddress = remoteAddress;
    this.maxPayloadBytes = maxPayloadBytes;
    this.closed = false;
    this.lastActivityAt = Date.now();

    this._buf = Buffer.alloc(0);
    this._fragOpcode = null;
    this._fragChunks = [];
    this._fragSize = 0;

    socket.setNoDelay(true);
    socket.on('data', (chunk) => this._onData(chunk));
    socket.on('error', (err) => {
      if (!this.closed) {
        this.emit('error', err);
        this._finalizeClose(1006, 'socket_error');
      }
    });
    socket.on('close', () => {
      this._finalizeClose(1006, 'socket_closed');
    });
  }

  sendJson(obj) {
    return this.sendText(JSON.stringify(obj));
  }

  sendText(text) {
    if (this.closed || this.socket.destroyed) return false;
    const payload = Buffer.from(String(text), 'utf8');
    return this._sendFrame(WS_OP.TEXT, payload);
  }

  ping(payload = Buffer.alloc(0)) {
    if (this.closed || this.socket.destroyed) return false;
    return this._sendFrame(WS_OP.PING, payload);
  }

  close(code = 1000, reason = '') {
    if (this.closed) return;
    const reasonBuf = Buffer.from(String(reason).slice(0, 120), 'utf8');
    const payload = Buffer.allocUnsafe(2 + reasonBuf.length);
    payload.writeUInt16BE(code, 0);
    reasonBuf.copy(payload, 2);
    this._sendFrame(WS_OP.CLOSE, payload);
    this._finalizeClose(code, reason);
    try {
      this.socket.end();
    } catch {}
  }

  _sendFrame(opcode, payload) {
    const len = payload.length;
    let header;
    if (len < 126) {
      header = Buffer.allocUnsafe(2);
      header[0] = 0x80 | (opcode & 0x0f);
      header[1] = len;
    } else if (len < 65536) {
      header = Buffer.allocUnsafe(4);
      header[0] = 0x80 | (opcode & 0x0f);
      header[1] = 126;
      header.writeUInt16BE(len, 2);
    } else {
      header = Buffer.allocUnsafe(10);
      header[0] = 0x80 | (opcode & 0x0f);
      header[1] = 127;
      header.writeBigUInt64BE(BigInt(len), 2);
    }
    try {
      this.socket.write(Buffer.concat([header, payload]));
      return true;
    } catch {
      return false;
    }
  }

  _onData(chunk) {
    if (this.closed) return;
    this.lastActivityAt = Date.now();
    this._buf = this._buf.length ? Buffer.concat([this._buf, chunk]) : chunk;

    while (this._buf.length >= 2) {
      const b0 = this._buf[0];
      const b1 = this._buf[1];
      const fin = (b0 & 0x80) !== 0;
      const rsv = b0 & 0x70;
      const opcode = b0 & 0x0f;
      const masked = (b1 & 0x80) !== 0;
      let payloadLen = b1 & 0x7f;
      let offset = 2;

      if (rsv !== 0) {
        this.close(1002, 'rsv_unsupported');
        return;
      }
      // RFC 6455 §5.1: client-to-server frames MUST be masked
      if (!masked) {
        this.close(1002, 'unmasked_client_frame');
        return;
      }

      if (payloadLen === 126) {
        if (this._buf.length < offset + 2) return;
        payloadLen = this._buf.readUInt16BE(offset);
        offset += 2;
      } else if (payloadLen === 127) {
        if (this._buf.length < offset + 8) return;
        const bigLen = this._buf.readBigUInt64BE(offset);
        if (bigLen > BigInt(this.maxPayloadBytes)) {
          this.close(1009, 'payload_too_large');
          return;
        }
        payloadLen = Number(bigLen);
        offset += 8;
      }

      if (payloadLen > this.maxPayloadBytes) {
        this.close(1009, 'payload_too_large');
        return;
      }

      const frameTotal = offset + 4 + payloadLen;
      if (this._buf.length < frameTotal) return;

      const maskKey = this._buf.subarray(offset, offset + 4);
      const rawPayload = this._buf.subarray(offset + 4, frameTotal);
      this._buf = this._buf.subarray(frameTotal);

      const unmasked = Buffer.allocUnsafe(payloadLen);
      for (let i = 0; i < payloadLen; i++) {
        unmasked[i] = rawPayload[i] ^ maskKey[i & 3];
      }

      if (opcode >= 0x8) {
        // Control frames (must not be fragmented, payload <= 125)
        if (!fin || payloadLen > 125) {
          this.close(1002, 'invalid_control_frame');
          return;
        }
        if (opcode === WS_OP.PING) {
          this._sendFrame(WS_OP.PONG, unmasked);
        } else if (opcode === WS_OP.PONG) {
          this.emit('pong', unmasked);
        } else if (opcode === WS_OP.CLOSE) {
          const code = unmasked.length >= 2 ? unmasked.readUInt16BE(0) : 1000;
          const reason = unmasked.length > 2 ? unmasked.subarray(2).toString('utf8') : '';
          this.close(code, reason);
          return;
        }
        continue;
      }

      if (opcode === WS_OP.BINARY) {
        // Strictly control-plane JSON text only; reject binary media attempts
        this.close(1003, 'binary_media_forbidden');
        return;
      }

      if (opcode === WS_OP.TEXT) {
        if (this._fragOpcode !== null) {
          this.close(1002, 'unexpected_text_during_fragment');
          return;
        }
        if (fin) {
          this.emit('message', unmasked.toString('utf8'));
        } else {
          this._fragOpcode = WS_OP.TEXT;
          this._fragChunks = [unmasked];
          this._fragSize = unmasked.length;
        }
      } else if (opcode === WS_OP.CONTINUATION) {
        if (this._fragOpcode === null) {
          this.close(1002, 'unexpected_continuation');
          return;
        }
        this._fragSize += unmasked.length;
        if (this._fragSize > this.maxPayloadBytes) {
          this.close(1009, 'payload_too_large');
          return;
        }
        this._fragChunks.push(unmasked);
        if (fin) {
          const full = Buffer.concat(this._fragChunks, this._fragSize);
          this._fragOpcode = null;
          this._fragChunks = [];
          this._fragSize = 0;
          this.emit('message', full.toString('utf8'));
        }
      } else {
        this.close(1002, 'unsupported_opcode');
        return;
      }
    }
  }

  _finalizeClose(code, reason) {
    if (this.closed) return;
    this.closed = true;
    this.emit('close', code, reason);
  }
}

/**
 * Upgrades an HTTP request to a WsConnection if valid RFC 6455 Upgrade headers are present.
 */
export function upgradeWebSocket(req, socket, head, options = {}) {
  const upgrade = String(req.headers.upgrade || '').toLowerCase();
  const key = req.headers['sec-websocket-key'];
  const version = req.headers['sec-websocket-version'];

  if (upgrade !== 'websocket' || !key || version !== '13') {
    socket.write('HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n');
    socket.destroy();
    return null;
  }

  const accept = crypto
    .createHash('sha1')
    .update(String(key).trim() + WS_MAGIC_GUID)
    .digest('base64');

  const responseHeaders = [
    'HTTP/1.1 101 Switching Protocols',
    'Upgrade: websocket',
    'Connection: Upgrade',
    `Sec-WebSocket-Accept: ${accept}`,
    '\r\n',
  ].join('\r\n');

  socket.write(responseHeaders);

  const remoteAddress =
    String(req.headers['x-forwarded-for'] || '').split(',')[0].trim() ||
    socket.remoteAddress ||
    'unknown';

  const conn = new WsConnection(socket, {
    remoteAddress,
    maxPayloadBytes: options.maxPayloadBytes || MAX_CONTROL_FRAME_BYTES,
  });

  if (head && head.length > 0) {
    conn._onData(head);
  }
  return conn;
}
