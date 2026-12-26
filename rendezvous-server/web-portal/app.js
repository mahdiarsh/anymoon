const TAB_STORAGE_KEY = 'anymoon.portal.tab';
const DEVICE_ID_STORAGE_KEY = 'anymoon.portal.lastDeviceId';
const RECENTS_STORAGE_KEY = 'anymoon.portal.recents';
const FAVORITES_STORAGE_KEY = 'anymoon.portal.favorites';
const FAV_ONLY_STORAGE_KEY = 'anymoon.portal.favOnly';
const ICE_DIRECT_TIMEOUT_MS = 15000;

const $ = (id) => document.getElementById(id);

function loadJson(key, fallback) {
  try {
    const raw = localStorage.getItem(key);
    return raw ? JSON.parse(raw) : fallback;
  } catch {
    return fallback;
  }
}

function saveJson(key, val) {
  try { localStorage.setItem(key, JSON.stringify(val)); } catch {}
}

let recents = loadJson(RECENTS_STORAGE_KEY, []);
let favorites = new Set(loadJson(FAVORITES_STORAGE_KEY, []));
let favOnly = loadJson(FAV_ONLY_STORAGE_KEY, false) === true;

function formatDeviceId(raw) {
  const digits = String(raw || '').replace(/\D/g, '').slice(0, 9);
  const parts = [];
  if (digits.length > 0) parts.push(digits.slice(0, 3));
  if (digits.length > 3) parts.push(digits.slice(3, 6));
  if (digits.length > 6) parts.push(digits.slice(6, 9));
  return parts.join('-');
}

function recordRecent(rawId, mode = 'WAN') {
  const digits = String(rawId || '').replace(/\D/g, '').slice(0, 9);
  if (digits.length !== 9) return;
  recents = recents.filter((r) => r.id !== digits);
  recents.unshift({ id: digits, mode: mode.toUpperCase(), lastAt: Date.now() });
  if (recents.length > 20) recents = recents.slice(0, 20);
  saveJson(RECENTS_STORAGE_KEY, recents);
  renderRecents();
}

function toggleFav(digits) {
  if (favorites.has(digits)) favorites.delete(digits);
  else favorites.add(digits);
  saveJson(FAVORITES_STORAGE_KEY, [...favorites]);
  renderRecents();
}

function renderRecents() {
  const filterBtn = $('favFilterBtn');
  const listEl = $('recentsList');
  const emptyEl = $('recentsEmpty');
  if (!filterBtn || !listEl || !emptyEl) return;

  filterBtn.setAttribute('aria-pressed', String(favOnly));
  filterBtn.querySelector('.favStar').textContent = favOnly ? '★' : '☆';

  const items = favOnly ? recents.filter((r) => favorites.has(r.id)) : recents;
  listEl.innerHTML = '';
  if (!items.length) {
    listEl.hidden = true;
    emptyEl.hidden = false;
    emptyEl.textContent = favOnly
      ? 'No favorite connections yet. Click ☆ on any connection.'
      : 'No recent connections yet. Connect to a Device ID above.';
    return;
  }
  emptyEl.hidden = true;
  listEl.hidden = false;

  for (const item of items) {
    const isFav = favorites.has(item.id);
    const formatted = formatDeviceId(item.id);
    const li = document.createElement('li');
    li.className = 'recentRow';

    const icon = document.createElement('div');
    icon.className = 'recentIcon';
    icon.textContent = item.mode === 'LAN' ? '⌂' : '☾';

    const meta = document.createElement('div');
    meta.className = 'recentMeta';
    const nameEl = document.createElement('div');
    nameEl.className = 'recentName';
    nameEl.textContent = formatted;
    const subEl = document.createElement('div');
    subEl.className = 'recentSub';
    const badge = document.createElement('span');
    badge.className = `modePill ${item.mode === 'LAN' ? 'lan' : 'wan'}`;
    badge.textContent = item.mode || 'WAN';
    subEl.appendChild(badge);
    const timeText = document.createElement('span');
    timeText.textContent = item.mode === 'LAN' ? 'Local Network' : 'Direct P2P';
    subEl.appendChild(timeText);
    meta.appendChild(nameEl);
    meta.appendChild(subEl);

    const starBtn = document.createElement('button');
    starBtn.type = 'button';
    starBtn.className = `starBtn${isFav ? ' starred' : ''}`;
    starBtn.title = isFav ? 'Remove from favorites' : 'Add to favorites';
    starBtn.textContent = isFav ? '★' : '☆';
    starBtn.addEventListener('click', () => toggleFav(item.id));

    const connBtn = document.createElement('button');
    connBtn.type = 'button';
    connBtn.className = 'recentConnectBtn';
    connBtn.textContent = 'Connect';
    connBtn.addEventListener('click', () => {
      deviceIdInput.value = formatted;
      selectTab('wan');
      recordRecent(item.id, item.mode || 'WAN');
      connectToHost(formatted, $('pinInput').value);
    });

    li.appendChild(icon);
    li.appendChild(meta);
    li.appendChild(starBtn);
    li.appendChild(connBtn);
    listEl.appendChild(li);
  }
}

$('favFilterBtn')?.addEventListener('click', () => {
  favOnly = !favOnly;
  saveJson(FAV_ONLY_STORAGE_KEY, favOnly);
  renderRecents();
});

// --- Unified AnyMoon View ---
function selectTab() {
  const wanPanel = $('panel-wan');
  if (wanPanel) wanPanel.hidden = false;
}
selectTab();

// Format 9-digit Device ID as XXX-XXX-XXX & update window title + header pill
const deviceIdInput = $('deviceIdInput');
const deviceIdField = $('deviceIdField');
let hasHashTarget = false;
let callerDisplayName = '';
try {
  const fromMatch = (location.hash || '').match(/[&#]from=([^&]+)/);
  if (fromMatch) callerDisplayName = decodeURIComponent(fromMatch[1]).slice(0, 80);
} catch {}

function syncTargetTitle(raw) {
  const formatted = formatDeviceId(raw);
  const pill = $('headerTargetId');
  if (formatted.length === 11) {
    document.title = `AnyMoon — ${formatted}`;
    if (pill) { pill.textContent = formatted; pill.hidden = false; }
  } else {
    document.title = 'AnyMoon';
    if (pill) pill.hidden = true;
  }
}

try {
  const hashMatch = (location.hash || '').match(/id=([\d-]{9,11})/);
  if (hashMatch) {
    hasHashTarget = true;
    deviceIdInput.value = formatDeviceId(hashMatch[1]);
    // Do NOT ask the user for Device ID again when launched from the desktop app!
    if (deviceIdField) deviceIdField.hidden = true;
    syncTargetTitle(deviceIdInput.value);
  } else {
    const saved = localStorage.getItem(DEVICE_ID_STORAGE_KEY);
    if (saved) deviceIdInput.value = formatDeviceId(saved);
    syncTargetTitle(deviceIdInput.value);
    $('connectBtn').textContent = 'Connect';
  }
} catch {}

deviceIdInput.addEventListener('input', () => {
  deviceIdInput.value = formatDeviceId(deviceIdInput.value);
  syncTargetTitle(deviceIdInput.value);
});

// --- WebCrypto HMAC-SHA256 for Zero-Plaintext PIN Challenge-Response ---
async function hmacSha256Hex(keyStr, msgStr) {
  const enc = new TextEncoder();
  const key = await crypto.subtle.importKey(
    'raw',
    enc.encode(keyStr),
    { name: 'HMAC', hash: 'SHA-256' },
    false,
    ['sign']
  );
  const sig = await crypto.subtle.sign('HMAC', key, enc.encode(msgStr));
  return [...new Uint8Array(sig)].map((b) => b.toString(16).padStart(2, '0')).join('');
}

// --- Connection State ---
let ws = null;
let pc = null;
let dc = null;
let sessionId = null;
let iceServers = [{ urls: 'stun:stun.l.google.com:19302' }];
let iceTimer = null;
let statsTimer = null;
let availableDisplays = [];
let selectedDisplayId = null;
let pointerSeq = 1;
let inputBound = false;
let controlEnabled = true;
let clipboardSyncEnabled = true;
let targetFps = 60;
let tunnelActive = false;
let tunnelInputBound = false;
let tunnelFrameCount = 0;

function normalizedTunnelPoint(ev) {
  const img = $('tunnelImg');
  if (!img) return null;
  const rect = img.getBoundingClientRect();
  if (!rect.width || !rect.height) return null;
  const iw = img.naturalWidth || rect.width;
  const ih = img.naturalHeight || rect.height;
  const imgAspect = iw / ih;
  const boxAspect = rect.width / rect.height;
  let drawW = rect.width, drawH = rect.height, offX = 0, offY = 0;
  if (imgAspect > boxAspect) {
    drawH = rect.width / imgAspect;
    offY = (rect.height - drawH) * 0.5;
  } else {
    drawW = rect.height * imgAspect;
    offX = (rect.width - drawW) * 0.5;
  }
  const x = (ev.clientX - rect.left - offX) / drawW;
  const y = (ev.clientY - rect.top - offY) / drawH;
  if (x < 0 || x > 1 || y < 0 || y > 1) return null;
  return { x, y };
}

function sendTunnelInput(obj) {
  if (!tunnelActive || !controlEnabled || !ws || ws.readyState !== WebSocket.OPEN || !sessionId) return;
  try {
    ws.send(JSON.stringify({ type: 'tunnel_input', sessionId, ...obj }));
  } catch {}
}

function bindTunnelInputOnce() {
  if (tunnelInputBound) return;
  const img = $('tunnelImg');
  if (!img) return;
  tunnelInputBound = true;
  let lastMove = 0;
  img.addEventListener('pointermove', (ev) => {
    const now = performance.now();
    if (now - lastMove < 35) return;
    lastMove = now;
    const pt = normalizedTunnelPoint(ev);
    if (pt) sendTunnelInput({ kind: 'pointer', action: 'move', x: pt.x, y: pt.y, button: 0 });
  });
  img.addEventListener('pointerdown', (ev) => {
    img.focus();
    const pt = normalizedTunnelPoint(ev);
    if (pt) sendTunnelInput({ kind: 'pointer', action: 'down', x: pt.x, y: pt.y, button: ev.button });
  });
  img.addEventListener('pointerup', (ev) => {
    const pt = normalizedTunnelPoint(ev);
    if (pt) sendTunnelInput({ kind: 'pointer', action: 'up', x: pt.x, y: pt.y, button: ev.button });
  });
  img.addEventListener('contextmenu', (ev) => ev.preventDefault());
  img.addEventListener('wheel', (ev) => {
    ev.preventDefault();
    sendTunnelInput({ kind: 'wheel', dy: Math.sign(ev.deltaY) });
  }, { passive: false });
  img.addEventListener('keydown', (ev) => {
    if (!tunnelActive || !controlEnabled) return;
    ev.preventDefault();
    sendTunnelInput({ kind: 'key', action: 'down', vk: ev.keyCode || 0 });
  });
  img.addEventListener('keyup', (ev) => {
    if (!tunnelActive || !controlEnabled) return;
    ev.preventDefault();
    sendTunnelInput({ kind: 'key', action: 'up', vk: ev.keyCode || 0 });
  });
}

function activateReverseTunnel(displayId) {
  if (!ws || ws.readyState !== WebSocket.OPEN || !sessionId) return false;
  clearTimeout(iceTimer);
  if (statsTimer) { clearInterval(statsTimer); statsTimer = null; }
  if (dc) { try { dc.close(); } catch {} dc = null; }
  if (pc) { try { pc.close(); } catch {} pc = null; }
  tunnelActive = true;
  tunnelFrameCount = 0;
  selectedDisplayId = displayId || selectedDisplayId || 'display-0';
  setStatus('connecting', 'Connecting…', 'Establishing a secure encrypted connection…');
  $('remoteVideo').hidden = true;
  $('tunnelImg').hidden = false;
  $('viewerStage').hidden = false;
  $('hudPeerInfo').textContent = 'Connected';
  bindTunnelInputOnce();
  ws.send(JSON.stringify({
    type: 'tunnel_start',
    sessionId,
    displayId: selectedDisplayId,
    fps: 12,
  }));
  return true;
}

function sendInput(obj) {
  if (!dc || dc.readyState !== 'open') return;
  if (!controlEnabled && obj && (obj.type === 'pointer' || obj.type === 'wheel' || obj.type === 'key')) return;
  if (!clipboardSyncEnabled && obj && obj.type === 'text') return;
  try { dc.send(JSON.stringify(obj)); } catch {}
}

function sendKeyCombo(codes) {
  if (!controlEnabled) return;
  for (const code of codes) sendInput({ type: 'key', action: 'down', code });
  for (let i = codes.length - 1; i >= 0; --i) sendInput({ type: 'key', action: 'up', code: codes[i] });
}

function normalizedVideoPoint(ev) {
  const video = $('remoteVideo');
  const rect = video.getBoundingClientRect();
  if (!rect.width || !rect.height) return null;
  const vw = video.videoWidth || rect.width;
  const vh = video.videoHeight || rect.height;
  const videoAspect = vw / vh;
  const boxAspect = rect.width / rect.height;
  let drawW = rect.width;
  let drawH = rect.height;
  let offX = 0;
  let offY = 0;
  if (videoAspect > boxAspect) {
    drawH = rect.width / videoAspect;
    offY = (rect.height - drawH) * 0.5;
  } else {
    drawW = rect.height * videoAspect;
    offX = (rect.width - drawW) * 0.5;
  }
  const x = (ev.clientX - rect.left - offX) / drawW;
  const y = (ev.clientY - rect.top - offY) / drawH;
  if (x < 0 || x > 1 || y < 0 || y > 1) return null;
  return { x, y };
}

function bindRemoteInput() {
  if (inputBound) return;
  inputBound = true;
  const video = $('remoteVideo');

  const btnMap = (b) => (b === 1 ? 1 : b === 2 ? 2 : 0);

  video.addEventListener('pointermove', (ev) => {
    const pt = normalizedVideoPoint(ev);
    if (!pt) return;
    sendInput({ type: 'pointer', action: 'move', x: pt.x, y: pt.y, seq: pointerSeq++ });
  });

  video.addEventListener('pointerdown', (ev) => {
    video.focus();
    const pt = normalizedVideoPoint(ev);
    if (!pt) return;
    ev.preventDefault();
    sendInput({ type: 'pointer', action: 'down', button: btnMap(ev.button), x: pt.x, y: pt.y, seq: pointerSeq++ });
  });

  video.addEventListener('pointerup', (ev) => {
    const pt = normalizedVideoPoint(ev);
    if (!pt) return;
    ev.preventDefault();
    sendInput({ type: 'pointer', action: 'up', button: btnMap(ev.button), x: pt.x, y: pt.y, seq: pointerSeq++ });
  });

  video.addEventListener('contextmenu', (ev) => ev.preventDefault());

  video.addEventListener('wheel', (ev) => {
    const pt = normalizedVideoPoint(ev);
    if (!pt) return;
    ev.preventDefault();
    sendInput({ type: 'wheel', x: pt.x, y: pt.y, dx: ev.deltaX, dy: ev.deltaY });
  }, { passive: false });

  window.addEventListener('keydown', (ev) => {
    if ($('viewerStage').hidden) return;
    if (ev.target && (ev.target.tagName === 'INPUT' || ev.target.tagName === 'TEXTAREA')) return;
    ev.preventDefault();
    sendInput({ type: 'key', action: 'down', code: ev.code });
  });

  window.addEventListener('keyup', (ev) => {
    if ($('viewerStage').hidden) return;
    if (ev.target && (ev.target.tagName === 'INPUT' || ev.target.tagName === 'TEXTAREA')) return;
    ev.preventDefault();
    sendInput({ type: 'key', action: 'up', code: ev.code });
  });

  // Clipboard sync: pasting text into the viewer types/pastes it on the remote PC
  window.addEventListener('paste', (ev) => {
    if ($('viewerStage').hidden || !clipboardSyncEnabled) return;
    if (ev.target && (ev.target.tagName === 'INPUT' || ev.target.tagName === 'TEXTAREA')) return;
    const text = ev.clipboardData?.getData('text/plain');
    if (text) {
      ev.preventDefault();
      if (tunnelActive) {
        sendTunnelInput({ kind: 'text', text });
      } else {
        sendInput({ type: 'text', text });
      }
    }
  });
}

function renderDisplaySwitcher(displays, activeId) {
  const box = $('displaySwitcher');
  if (!box) return;
  box.innerHTML = '';
  if (!Array.isArray(displays) || displays.length <= 1) {
    box.hidden = true;
    return;
  }
  box.hidden = false;
  displays.forEach((d, idx) => {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'hud-btn hud-monitor-btn';
    btn.innerHTML = `<svg width="26" height="22" viewBox="0 0 26 22" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><rect x="1.5" y="1.5" width="23" height="15" rx="2.5"/><path d="M8.5 20h9M13 16.5V20"/><text x="13" y="12.6" text-anchor="middle" fill="currentColor" stroke="none" font-size="10.2" font-weight="800" font-family="system-ui,Segoe UI,sans-serif">${idx + 1}</text></svg>`;
    btn.setAttribute('aria-label', `Monitor ${idx + 1}`);
    btn.title = `${d.name || d.id} (${d.width || '?'}x${d.height || '?'})`;
    if (d.id === activeId) btn.classList.add('active');
    btn.addEventListener('click', () => {
      if (d.id === selectedDisplayId) return;
      selectedDisplayId = d.id;
      renderDisplaySwitcher(availableDisplays, selectedDisplayId);
      switchDisplay(d.id);
    });
    box.appendChild(btn);
  });
}

function switchDisplay(displayId) {
  if (!ws || ws.readyState !== WebSocket.OPEN) return;
  if (tunnelActive && sessionId) {
    selectedDisplayId = displayId;
    ws.send(JSON.stringify({
      type: 'tunnel_start',
      sessionId,
      displayId,
      fps: 10,
    }));
    return;
  }
  if (dc) { try { dc.close(); } catch {} dc = null; }
  if (pc) { try { pc.close(); } catch {} pc = null; }
  if (sessionId) {
    // Reuse the already-authenticated sessionId so switching monitors never re-prompts Accept!
    pendingDisplayId = displayId;
    startWebRTC(availableDisplays);
    return;
  }
  const targetId = deviceIdInput.value.replace(/\D/g, '');
  if (!targetId) return;
  pendingDisplayId = displayId;
  sessionId = null;
  ws.send(JSON.stringify({
    type: 'connect_request',
    targetDeviceId: targetId,
    viewerMeta: {
      name: callerDisplayName || 'Web Viewer',
      userAgent: navigator.userAgent.slice(0, 96),
      platform: 'web',
    },
  }));
}
let pendingDisplayId = null;

function setStatus(kind, title, detail = '', diag = '') {
  const box = $('statusBox');
  box.hidden = false;
  box.className = `statusBox${kind ? ` is-${kind}` : ''}`;
  const beacon = $('statusBeacon');
  const spinner = $('statusSpinner');
  const dot = $('statusDot');
  const isConnecting = kind === 'connecting';
  if (beacon) beacon.hidden = !isConnecting;
  if (spinner) spinner.hidden = !isConnecting;
  if (dot) {
    dot.hidden = isConnecting;
    dot.className = `statusDot ${kind}`;
  }
  $('statusTitle').textContent = title;
  $('statusDetail').textContent = detail;
  const diagEl = $('iceDiag');
  if (diag) {
    diagEl.hidden = false;
    diagEl.textContent = diag;
  } else {
    diagEl.hidden = true;
  }
}

function cleanupSession(closeWs = false) {
  clearTimeout(iceTimer);
  clearInterval(statsTimer);
  iceTimer = null;
  statsTimer = null;
  if (dc) {
    try { dc.close(); } catch {}
    dc = null;
  }
  if (pc) {
    try { pc.close(); } catch {}
    pc = null;
  }
  if (tunnelActive && ws && sessionId && ws.readyState === WebSocket.OPEN) {
    try { ws.send(JSON.stringify({ type: 'tunnel_stop', sessionId })); } catch {}
  }
  tunnelActive = false;
  if (ws && sessionId && ws.readyState === WebSocket.OPEN) {
    ws.send(JSON.stringify({ type: 'peer_disconnected', sessionId, reason: 'viewer_closed' }));
  }
  sessionId = null;
  if (closeWs && ws) {
    try { ws.close(); } catch {}
    ws = null;
  }
  $('viewerStage').hidden = true;
  $('remoteVideo').srcObject = null;
  $('remoteVideo').hidden = false;
  if ($('tunnelImg')) { $('tunnelImg').hidden = true; $('tunnelImg').removeAttribute('src'); }
  $('connectBtn').disabled = false;
  $('disconnectBtn').hidden = true;
}

async function inspectP2PStats() {
  if (!pc) return;
  try {
    const stats = await pc.getStats();
    let selectedPair = null;
    let rxBytes = 0;
    let decFrames = 0;
    let frameW = 0;
    let frameH = 0;
    let codecMime = '';
    for (const r of stats.values()) {
      if (r.type === 'candidate-pair' && (r.selected || (r.nominated && r.state === 'succeeded'))) {
        selectedPair = r;
      } else if (r.type === 'inbound-rtp' && (r.kind === 'video' || r.mediaType === 'video')) {
        rxBytes = Number(r.bytesReceived || 0);
        decFrames = Number(r.framesDecoded || 0);
        frameW = Number(r.frameWidth || 0);
        frameH = Number(r.frameHeight || 0);
        if (r.codecId) codecMime = stats.get(r.codecId)?.mimeType || '';
      }
    }
    const kb = (rxBytes / 1024).toFixed(0);
    const resStr = frameW && frameH ? ` ${frameW}x${frameH}` : '';
    const codecStr = codecMime ? ` ${codecMime.replace(/^video\//i, '')}` : '';
    const mediaStr = ` | rx=${kb}KB dec=${decFrames}f${resStr}${codecStr}`;
    if (selectedPair) {
      const rtt = Math.round((selectedPair.currentRoundTripTime || 0) * 1000);
      const compactRes = frameW && frameH ? `${frameW}×${frameH} • ` : '';
      $('hudPeerInfo').textContent = `${compactRes}${rtt}ms`;
      const lc = stats.get(selectedPair.localCandidateId);
      const rc = stats.get(selectedPair.remoteCandidateId);
      $('iceDiag').hidden = false;
      $('iceDiag').textContent = `P2P ${lc?.candidateType || '?'}->${rc?.candidateType || '?'} RTT:${rtt}ms${mediaStr} | Relay: none`;
    } else {
      $('hudPeerInfo').textContent = 'Connecting…';
    }
  } catch {}
}

async function startWebRTC(displays) {
  // Strictly STUN only — zero TURN servers
  const stunOnly = iceServers.filter((s) => String(s.urls || '').startsWith('stun:'));
  pc = new RTCPeerConnection({ iceServers: stunOnly, iceTransportPolicy: 'all' });

  const vtx = pc.addTransceiver('video', { direction: 'recvonly' });
  if (vtx.receiver && 'playoutDelayHint' in vtx.receiver) {
    vtx.receiver.playoutDelayHint = 0;
  }
  if (typeof RTCRtpReceiver !== 'undefined' && RTCRtpReceiver.getCapabilities && vtx.setCodecPreferences) {
    const caps = RTCRtpReceiver.getCapabilities('video')?.codecs || [];
    const h264 = caps.filter((c) => /h264/i.test(c.mimeType));
    const rest = caps.filter((c) => !/h264/i.test(c.mimeType));
    if (h264.length) {
      try { vtx.setCodecPreferences([...h264, ...rest]); } catch {}
    }
  }
  pc.addTransceiver('audio', { direction: 'recvonly' });
  dc = pc.createDataChannel('input', { ordered: true });
  dc.onmessage = (ev) => {
    if (typeof ev.data !== 'string' || ev.data[0] !== '{') return;
    try {
      const msg = JSON.parse(ev.data);
      if (clipboardSyncEnabled && msg.type === 'clipboard' && typeof msg.text === 'string' && navigator.clipboard?.writeText) {
        navigator.clipboard.writeText(msg.text).catch(() => {});
      } else if (msg.type === 'cursorShape' || msg.type === 'cursor-shape' || msg.type === 'cursor') {
        const video = $('remoteVideo');
        if (video && typeof msg.shape === 'string') {
          video.style.cursor = msg.shape || 'default';
        }
      }
    } catch {}
  };
  bindRemoteInput();

  const remoteStream = new MediaStream();
  pc.ontrack = (ev) => {
    const video = $('remoteVideo');
    if (video.srcObject !== remoteStream) {
      video.srcObject = remoteStream;
    }
    if (!remoteStream.getTracks().some((t) => t.id === ev.track.id)) {
      remoteStream.addTrack(ev.track);
    }
    video.play().catch(() => {});
  };

  pc.onicecandidate = (ev) => {
    if (!ws || ws.readyState !== WebSocket.OPEN || !sessionId) return;
    ws.send(JSON.stringify({
      type: 'ice_candidate',
      sessionId,
      candidate: ev.candidate ? ev.candidate.candidate : '',
      sdpMid: ev.candidate ? ev.candidate.sdpMid : '0',
      sdpMLineIndex: ev.candidate ? ev.candidate.sdpMLineIndex : 0,
    }));
  };

  pc.oniceconnectionstatechange = () => {
    if (!pc) return;
    const state = pc.iceConnectionState;
    if (state === 'connected' || state === 'completed') {
      clearTimeout(iceTimer);
      setStatus('connected', 'Direct P2P Connected', 'Media is streaming directly peer-to-peer over UDP.');
      $('viewerStage').hidden = false;
      inspectP2PStats();
      statsTimer = setInterval(inspectP2PStats, 2000);
    } else if (state === 'failed') {
      clearTimeout(iceTimer);
      if (!activateReverseTunnel(selectedDisplayId)) {
        setStatus(
          'error',
          'Direct P2P Connection Failed',
          'Direct P2P connection failed due to Symmetric NAT / UDP blocked on one or both networks.',
          `ICE state: failed | Configured STUN: ${stunOnly.map((s) => s.urls).join(', ')}`
        );
        cleanupSession(false);
      }
    }
  };

  iceTimer = setTimeout(() => {
    if (pc && pc.iceConnectionState !== 'connected' && pc.iceConnectionState !== 'completed') {
      if (!activateReverseTunnel(selectedDisplayId)) {
        setStatus(
          'error',
          'Direct P2P Timed Out',
          'Direct P2P connection failed due to Symmetric NAT / UDP blocked on one or both networks.',
          `ICE state: ${pc.iceConnectionState}`
        );
        cleanupSession(false);
      }
    }
  }, 15000);

  const offer = await pc.createOffer();
  await pc.setLocalDescription(offer);

  // Upgrade H.264 profile-level-id to Level 5.1 (like AnyMoon's native web viewer)
  // so 60fps streams stay at full native resolution (e.g. 1600x900 / 1920x1080) instead of 896x504.
  const upgradedSdp = String(offer.sdp || '').replace(
    /profile-level-id=(?:4200|42e0|4d00|6400)[0-9a-f]{2}/gi,
    (m) => m.slice(0, -2) + '33'
  );

  availableDisplays = Array.isArray(displays) ? displays : [];
  const chosenDisplay =
    (pendingDisplayId && availableDisplays.some((d) => d.id === pendingDisplayId) ? pendingDisplayId : null) ||
    (availableDisplays[0] ? availableDisplays[0].id : 'display-0');
  pendingDisplayId = null;
  selectedDisplayId = chosenDisplay;
  renderDisplaySwitcher(availableDisplays, selectedDisplayId);

  ws.send(JSON.stringify({
    type: 'sdp_offer',
    sessionId,
    sdp: upgradedSdp,
    displayId: chosenDisplay,
    fps: targetFps,
    maxBitrateMbps: targetFps === 60 ? 12 : 5,
    codec: 'auto',
    showCursor: true,
  }));
  setStatus('connecting', 'Negotiating Direct P2P (ICE/STUN)…', 'Exchanging SDP and gathering reflexive UDP candidates…');
}

function closeViewerWindow() {
  cleanupSession(true);
  try { window.close(); } catch {}
}

let authTimer = null;

function clearAuthTimer() {
  if (authTimer) {
    clearTimeout(authTimer);
    authTimer = null;
  }
}

function connectToHost(deviceId, pin) {
  clearAuthTimer();
  cleanupSession(true);
  const formatted = formatDeviceId(deviceId);
  syncTargetTitle(formatted);
  // Keep "Connect with PIN" enabled so if nobody is at the destination PC,
  // the source user can type the PIN and log in immediately!
  $('connectBtn').disabled = false;
  $('connectBtn').textContent = 'Connect with PIN';
  $('disconnectBtn').hidden = false;
  const trimmedPin = String(pin || '').trim();
  if (trimmedPin) {
    setStatus('connecting', 'Connecting…', 'Opening encrypted channel to the destination PC…');
  } else {
    setStatus('connecting', 'Waiting for Accept…', 'A popup was sent to the destination PC. You can also enter the Access PIN below.');
  }

  let authDone = false;
  let hadError = false;
  const wsProto = location.protocol === 'https:' ? 'wss:' : 'ws:';
  ws = new WebSocket(`${wsProto}//${location.host}/ws`);
  const myWs = ws;

  authTimer = setTimeout(() => {
    if (ws !== myWs || authDone || hadError) return;
    hadError = true;
    setStatus('error', 'Authentication Timed Out', 'The destination PC did not respond to the PIN verification request.');
    cleanupSession(true);
  }, 15000);

  ws.onopen = () => {
    $('wsDot').classList.add('online');
  };

  ws.onclose = () => {
    $('wsDot').classList.remove('online');
    clearAuthTimer();
    if (ws === myWs && !authDone && !hadError) {
      hadError = true;
      setStatus('error', 'Connection Closed', 'Signaling connection closed before authentication completed.');
      cleanupSession(true);
    }
  };

  ws.onerror = () => {
    clearAuthTimer();
    hadError = true;
    setStatus('error', 'Rendezvous Server Unreachable', 'Could not open encrypted WebSocket connection to the signaling server.');
    cleanupSession(true);
  };

  ws.onmessage = async (ev) => {
    let msg;
    try { msg = JSON.parse(ev.data); } catch { return; }

    if (msg.type === 'hello') {
      if (Array.isArray(msg.stunServers) && msg.stunServers.length > 0) {
        iceServers = msg.stunServers;
      }
      if (trimmedPin) {
        setStatus('connecting', 'Requesting access…', 'Waiting for authentication challenge from the destination PC…');
      }
      ws.send(JSON.stringify({
        type: 'connect_request',
        targetDeviceId: deviceId.replace(/\D/g, ''),
        viewerMeta: {
          name: callerDisplayName || 'Web Viewer',
          userAgent: navigator.userAgent.slice(0, 96),
          platform: 'web',
        },
      }));
    } else if (msg.type === 'auth_challenge') {
      sessionId = msg.sessionId;
      const pinVal = $('pinInput').value.trim();
      if (msg.pinRequired && !pinVal) {
        clearAuthTimer();
        setStatus('connecting', 'Waiting for Accept…', `A popup was sent to ${msg.hostName || 'the host'}. If nobody is there, enter the Access PIN below.`);
      } else {
        setStatus('connecting', `Authenticating with ${msg.hostName || 'Host'}…`, 'Verifying Access PIN…');
      }
      let hmac = '';
      try {
        hmac = (msg.pinRequired && pinVal) ? await hmacSha256Hex(pinVal, `${msg.challenge}:${sessionId}`) : '';
      } catch (err) {
        clearAuthTimer();
        hadError = true;
        setStatus('error', 'Crypto Error', 'WebCrypto HMAC failed (ensure you are using HTTPS).');
        cleanupSession(true);
        return;
      }
      ws.send(JSON.stringify({ type: 'auth_response', sessionId, hmac }));
    } else if (msg.type === 'auth_result') {
      clearAuthTimer();
      authDone = true;
      if (!msg.ok) {
        hadError = true;
        setStatus('error', 'Authentication Failed', msg.message || 'Invalid Access PIN.');
        cleanupSession(true);
        return;
      }
      await startWebRTC(msg.displays);
    } else if (msg.type === 'sdp_answer' && pc) {
      await pc.setRemoteDescription({ type: 'answer', sdp: msg.sdp });
      if (msg.srflx) {
        $('iceDiag').hidden = false;
        $('iceDiag').textContent = `Host reflexive UDP endpoint: ${msg.srflx} (punching hole…)`;
      }
    } else if (msg.type === 'ice_candidate' && pc) {
      if (msg.candidate) {
        await pc.addIceCandidate({
          candidate: msg.candidate,
          sdpMid: msg.sdpMid || '0',
          sdpMLineIndex: msg.sdpMLineIndex ?? 0,
        }).catch(() => {});
      }
    } else if (msg.type === 'tunnel_frame' && msg.data) {
      if (!tunnelActive) return;
      const img = $('tunnelImg');
      if (img) {
        img.src = `data:image/jpeg;base64,${msg.data}`;
        img.hidden = false;
      }
      $('remoteVideo').hidden = true;
      $('viewerStage').hidden = false;
      tunnelFrameCount++;
      $('hudPeerInfo').textContent = `Connected • ${msg.w || '?'}×${msg.h || '?'}`;
    } else if (msg.type === 'peer_disconnected') {
      setStatus('error', 'Host Disconnected', `Session ended (${msg.reason || 'peer_closed'}).`);
      closeViewerWindow();
    } else if (msg.type === 'error') {
      if (msg.code === 'SESSION_NOT_FOUND' && !sessionId) return;
      setStatus('error', msg.code || 'Connection Error', msg.message || 'Signaling error occurred.');
      cleanupSession(true);
    }
  };
}

$('wanForm').addEventListener('submit', (e) => {
  e.preventDefault();
  const rawId = deviceIdInput.value.replace(/\D/g, '');
  if (rawId.length !== 9) {
    setStatus('error', 'Invalid Device ID', 'Please enter a 9-digit numeric Device ID (e.g. 482-915-703).');
    return;
  }
  try { localStorage.setItem(DEVICE_ID_STORAGE_KEY, deviceIdInput.value); } catch {}
  recordRecent(rawId, 'WAN');
  connectToHost(deviceIdInput.value, $('pinInput').value);
});

// Auto-connect immediately when opened from the desktop app with #id=XXX-XXX-XXX
// so the destination PC gets the Accept/Decline popup right away without asking again!
if (hasHashTarget && deviceIdInput.value.replace(/\D/g, '').length === 9) {
  setTimeout(() => {
    connectToHost(deviceIdInput.value, $('pinInput').value);
  }, 150);
}

renderRecents();

$('disconnectBtn').addEventListener('click', () => {
  closeViewerWindow();
  setStatus('', 'Disconnected', 'Closed session.');
});

$('hudDisconnectBtn').addEventListener('click', () => {
  closeViewerWindow();
  setStatus('', 'Disconnected', 'Closed session.');
});

$('hudUnmuteBtn').addEventListener('click', () => {
  const v = $('remoteVideo');
  v.muted = !v.muted;
  const btn = $('hudUnmuteBtn');
  btn.classList.toggle('active', !v.muted);
  btn.title = v.muted ? 'Unmute Audio' : 'Mute Audio';
  const icon = $('hudAudioIcon');
  if (icon) {
    icon.innerHTML = v.muted
      ? '<path d="M11 5L6 9H2v6h4l5 4V5z"/><line x1="23" y1="9" x2="17" y2="15"/><line x1="17" y1="9" x2="23" y2="15"/>'
      : '<path d="M11 5L6 9H2v6h4l5 4V5z"/><path d="M15.54 8.46a5 5 0 0 1 0 7.07"/><path d="M19.07 4.93a10 10 0 0 1 0 14.14"/>';
  }
});

$('hudFullscreenBtn').addEventListener('click', () => {
  if (document.fullscreenElement) {
    document.exitFullscreen().catch(() => {});
  } else {
    $('viewerStage').requestFullscreen?.().catch(() => {});
  }
});

document.addEventListener('fullscreenchange', () => {
  const icon = $('hudFullIcon');
  if (!icon) return;
  icon.innerHTML = document.fullscreenElement
    ? '<polyline points="4 14 10 14 10 20"/><polyline points="20 10 14 10 14 4"/><line x1="14" y1="10" x2="21" y2="3"/><line x1="3" y1="21" x2="10" y2="14"/>'
    : '<polyline points="15 3 21 3 21 9"/><polyline points="9 21 3 21 3 15"/><line x1="21" y1="3" x2="14" y2="10"/><line x1="3" y1="21" x2="10" y2="14"/>';
});

$('hudCollapseBtn')?.addEventListener('click', () => {
  const content = $('hudContent');
  if (!content) return;
  content.hidden = !content.hidden;
  $('hudCollapseBtn').textContent = content.hidden ? '▸' : '▾';
});

$('hudControlBtn')?.addEventListener('click', () => {
  controlEnabled = !controlEnabled;
  const btn = $('hudControlBtn');
  btn.classList.toggle('active', controlEnabled);
  btn.title = controlEnabled ? 'Mouse & Keyboard Control (ON)' : 'View Only (Control OFF)';
});

$('hudClipboardBtn')?.addEventListener('click', () => {
  clipboardSyncEnabled = !clipboardSyncEnabled;
  const btn = $('hudClipboardBtn');
  btn.classList.toggle('active', clipboardSyncEnabled);
  btn.title = clipboardSyncEnabled ? 'Clipboard Sync (ON)' : 'Clipboard Sync (OFF)';
});

$('hudQualityBtn')?.addEventListener('click', () => {
  targetFps = targetFps === 60 ? 30 : 60;
  const btn = $('hudQualityBtn');
  btn.textContent = String(targetFps);
  btn.title = `Quality: ${targetFps}fps (click to toggle)`;
  if (selectedDisplayId) switchDisplay(selectedDisplayId);
});

$('hudKeysBtn')?.addEventListener('click', (ev) => {
  ev.stopPropagation();
  const menu = $('hudKeysMenu');
  if (menu) menu.hidden = !menu.hidden;
});

document.querySelectorAll('#hudKeysMenu button[data-combo]').forEach((btn) => {
  btn.addEventListener('click', () => {
    const combo = btn.dataset.combo;
    const map = {
      cad: ['ControlLeft', 'AltLeft', 'Delete'],
      alttab: ['AltLeft', 'Tab'],
      taskmgr: ['ControlLeft', 'ShiftLeft', 'Escape'],
      win: ['MetaLeft'],
      lock: ['MetaLeft', 'KeyL'],
    };
    if (map[combo]) sendKeyCombo(map[combo]);
    const menu = $('hudKeysMenu');
    if (menu) menu.hidden = true;
  });
});

document.addEventListener('click', (ev) => {
  const menu = $('hudKeysMenu');
  if (menu && !menu.hidden && !menu.contains(ev.target) && ev.target !== $('hudKeysBtn')) {
    menu.hidden = true;
  }
});

$('hudShotBtn')?.addEventListener('click', () => {
  const video = $('remoteVideo');
  if (!video || !video.videoWidth || !video.videoHeight) return;
  try {
    const canvas = document.createElement('canvas');
    canvas.width = video.videoWidth;
    canvas.height = video.videoHeight;
    canvas.getContext('2d').drawImage(video, 0, 0, canvas.width, canvas.height);
    const a = document.createElement('a');
    a.href = canvas.toDataURL('image/png');
    a.download = `anymoon-${formatDeviceId(deviceIdInput.value) || 'shot'}-${Date.now()}.png`;
    a.click();
  } catch {}
});
