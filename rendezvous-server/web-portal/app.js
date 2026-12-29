const TAB_STORAGE_KEY = 'anymoon.portal.tab';
const DEVICE_ID_STORAGE_KEY = 'anymoon.portal.lastDeviceId';
const RECENTS_STORAGE_KEY = 'anymoon.portal.recents';
const FAVORITES_STORAGE_KEY = 'anymoon.portal.favorites';
const FAV_ONLY_STORAGE_KEY = 'anymoon.portal.favOnly';
const SAVED_PINS_STORAGE_KEY = 'anymoon.portal.savedPins';
const ICE_DIRECT_TIMEOUT_MS = 6500;
const MEDIA_WATCH_TIMEOUT_MS = 6000;
const TUNNEL_FIRST_FRAME_TIMEOUT_MS = 8500;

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
let savedPins = loadJson(SAVED_PINS_STORAGE_KEY, {});
if (!savedPins || typeof savedPins !== 'object' || Array.isArray(savedPins)) savedPins = {};

function getSavedPin(rawId) {
  const digits = String(rawId || '').replace(/\D/g, '').slice(0, 9);
  if (digits.length !== 9) return '';
  return typeof savedPins[digits] === 'string' ? savedPins[digits] : '';
}

function setSavedPin(rawId, pin) {
  const digits = String(rawId || '').replace(/\D/g, '').slice(0, 9);
  if (digits.length !== 9) return;
  const clean = String(pin || '').trim();
  if (clean) savedPins[digits] = clean;
  else delete savedPins[digits];
  saveJson(SAVED_PINS_STORAGE_KEY, savedPins);
}

function clearSavedPin(rawId) {
  const digits = String(rawId || '').replace(/\D/g, '').slice(0, 9);
  if (digits.length !== 9 || !(digits in savedPins)) return;
  delete savedPins[digits];
  saveJson(SAVED_PINS_STORAGE_KEY, savedPins);
}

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

function syncSavedPinForCurrentId() {
  const pinEl = $('pinInput');
  const chkEl = $('rememberPinChk');
  if (!pinEl) return '';
  const saved = getSavedPin(deviceIdInput.value);
  if (saved) {
    pinEl.value = saved;
    if (chkEl) chkEl.checked = true;
  } else {
    pinEl.value = '';
    if (chkEl) chkEl.checked = false;
  }
  return saved;
}

function focusPinInput(selectAll = false) {
  const pinEl = $('pinInput');
  if (!pinEl || $('viewerStage')?.hidden === false) return;
  try {
    pinEl.focus();
    if (selectAll && pinEl.value) pinEl.select();
  } catch {}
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

syncSavedPinForCurrentId();
setTimeout(() => focusPinInput(false), 60);

deviceIdInput.addEventListener('input', () => {
  deviceIdInput.value = formatDeviceId(deviceIdInput.value);
  syncTargetTitle(deviceIdInput.value);
  if (deviceIdInput.value.replace(/\D/g, '').length === 9) {
    syncSavedPinForCurrentId();
  }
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
let mediaWatchTimer = null;
let tunnelWatchTimer = null;
let statsTimer = null;
let hasDecodedVideoFrame = false;
let sessionReconnectTimer = null;
let sessionReconnectDeadline = 0;
let lastConnectedDeviceId = '';
let lastConnectedPin = '';
let intentionalClose = false;

function clearSessionReconnect() {
  if (sessionReconnectTimer) {
    clearTimeout(sessionReconnectTimer);
    sessionReconnectTimer = null;
  }
  sessionReconnectDeadline = 0;
}

function showStageLoader(title = 'Connecting to remote screen…', sub = 'Preparing encrypted video stream…') {
  const el = $('stageLoader');
  if (!el) return;
  const t = $('stageLoaderTitle');
  const s = $('stageLoaderSub');
  if (t) t.textContent = title;
  if (s) s.textContent = sub;
  el.classList.remove('is-hidden');
}

function hideStageLoader() {
  const el = $('stageLoader');
  if (el) el.classList.add('is-hidden');
}
let availableDisplays = [];
let selectedDisplayId = null;
let pointerSeq = 1;
let inputBound = false;
let controlEnabled = true;
let clipboardSyncEnabled = true;
let pendingRemoteClipboard = null;

function fallbackExecCopy(text) {
  try {
    const ta = document.createElement('textarea');
    ta.value = text;
    ta.setAttribute('readonly', '');
    ta.style.position = 'fixed';
    ta.style.left = '-9999px';
    ta.style.top = '0';
    ta.style.opacity = '0';
    document.body.appendChild(ta);
    ta.focus();
    ta.select();
    const ok = document.execCommand('copy');
    document.body.removeChild(ta);
    return ok;
  } catch {
    return false;
  }
}

function writeLocalClipboard(text) {
  if (!clipboardSyncEnabled || typeof text !== 'string' || !text.length) return;
  pendingRemoteClipboard = text;
  if (navigator.clipboard?.writeText) {
    navigator.clipboard.writeText(text).then(() => {
      if (pendingRemoteClipboard === text) pendingRemoteClipboard = null;
    }).catch(() => {
      if (fallbackExecCopy(text) && pendingRemoteClipboard === text) {
        pendingRemoteClipboard = null;
      }
    });
  } else if (fallbackExecCopy(text)) {
    pendingRemoteClipboard = null;
  }
}

function flushPendingLocalClipboard() {
  if (!pendingRemoteClipboard || !clipboardSyncEnabled) return;
  const text = pendingRemoteClipboard;
  writeLocalClipboard(text);
}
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
    if (now - lastMove < 16) return;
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
  clearTimeout(mediaWatchTimer);
  clearTimeout(tunnelWatchTimer);
  iceTimer = null;
  mediaWatchTimer = null;
  tunnelWatchTimer = null;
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
  showStageLoader('Connecting to remote screen…', 'Establishing secure encrypted stream…');
  $('hudPeerInfo').textContent = 'Connecting…';
  bindTunnelInputOnce();
  ws.send(JSON.stringify({
    type: 'tunnel_start',
    sessionId,
    displayId: selectedDisplayId,
    fps: 20,
  }));
  const expectedSession = sessionId;
  tunnelWatchTimer = setTimeout(() => {
    if (!tunnelActive || tunnelFrameCount > 0 || sessionId !== expectedSession) return;
    setStatus('error', 'Connection Timed Out', 'The destination PC did not send video frames. Please click Connect to try again.');
    cleanupSession(true);
  }, TUNNEL_FIRST_FRAME_TIMEOUT_MS);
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
  if (tunnelActive) {
    const vkMap = {
      ControlLeft: 0x11,
      AltLeft: 0x12,
      ShiftLeft: 0x10,
      Delete: 0x2E,
      Tab: 0x09,
      Escape: 0x1B,
      MetaLeft: 0x5B,
      KeyL: 0x4C,
    };
    const vks = codes.map((c) => vkMap[c]).filter(Boolean);
    for (const vk of vks) sendTunnelInput({ kind: 'key', action: 'down', vk });
    for (let i = vks.length - 1; i >= 0; --i) sendTunnelInput({ kind: 'key', action: 'up', vk: vks[i] });
    return;
  }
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

  window.addEventListener('pointerup', () => {
    flushPendingLocalClipboard();
  });

  window.addEventListener('keydown', (ev) => {
    if ($('viewerStage').hidden) return;
    if (ev.target && (ev.target.tagName === 'INPUT' || ev.target.tagName === 'TEXTAREA')) return;
    // Bidirectional Paste (Source -> Destination): read source clipboard inside the Ctrl+V user gesture
    if (clipboardSyncEnabled && (ev.ctrlKey || ev.metaKey) && ev.code === 'KeyV') {
      ev.preventDefault();
      const sendFallbackCtrlV = () => {
        if (tunnelActive) {
          sendTunnelInput({ kind: 'key', action: 'down', vk: 0x56 });
          sendTunnelInput({ kind: 'key', action: 'up', vk: 0x56 });
        } else {
          sendInput({ type: 'key', action: 'down', code: 'KeyV' });
          sendInput({ type: 'key', action: 'up', code: 'KeyV' });
        }
      };
      if (navigator.clipboard?.readText) {
        navigator.clipboard.readText().then((text) => {
          if (text && text.length > 0) {
            if (tunnelActive) {
              sendTunnelInput({ kind: 'clipboard', text });
            } else {
              sendInput({ type: 'clipboard', text });
            }
          } else {
            sendFallbackCtrlV();
          }
        }).catch(() => {
          sendFallbackCtrlV();
        });
      } else {
        sendFallbackCtrlV();
      }
      return;
    }
    ev.preventDefault();
    sendInput({ type: 'key', action: 'down', code: ev.code });
  });

  window.addEventListener('keyup', (ev) => {
    flushPendingLocalClipboard();
    if ($('viewerStage').hidden) return;
    if (ev.target && (ev.target.tagName === 'INPUT' || ev.target.tagName === 'TEXTAREA')) return;
    if (clipboardSyncEnabled && (ev.ctrlKey || ev.metaKey) && ev.code === 'KeyV') {
      ev.preventDefault();
      return;
    }
    ev.preventDefault();
    sendInput({ type: 'key', action: 'up', code: ev.code });
  });

  // Clipboard sync: pasting text into the viewer writes directly to the remote Windows clipboard and pastes via Ctrl+V!
  window.addEventListener('paste', (ev) => {
    if ($('viewerStage').hidden || !clipboardSyncEnabled) return;
    if (ev.target && (ev.target.tagName === 'INPUT' || ev.target.tagName === 'TEXTAREA')) return;
    const text = ev.clipboardData?.getData('text/plain');
    if (text) {
      ev.preventDefault();
      if (tunnelActive) {
        sendTunnelInput({ kind: 'clipboard', text });
      } else {
        sendInput({ type: 'clipboard', text });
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
  showStageLoader('Switching display…', 'Loading selected monitor…');
  if (tunnelActive && sessionId) {
    selectedDisplayId = displayId;
    tunnelFrameCount = 0;
    ws.send(JSON.stringify({
      type: 'tunnel_start',
      sessionId,
      displayId,
      fps: 20,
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

function cleanupSession(closeWs = false, keepStage = false) {
  clearTimeout(iceTimer);
  clearTimeout(mediaWatchTimer);
  clearTimeout(tunnelWatchTimer);
  clearInterval(statsTimer);
  iceTimer = null;
  mediaWatchTimer = null;
  tunnelWatchTimer = null;
  statsTimer = null;
  hasDecodedVideoFrame = false;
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
  if (!keepStage) {
    disableMicrophone(true);
    $('viewerStage').hidden = true;
    $('connectBtn').disabled = false;
    $('disconnectBtn').hidden = true;
  }
  $('remoteVideo').srcObject = null;
  $('remoteVideo').hidden = false;
  if ($('tunnelImg')) { $('tunnelImg').hidden = true; $('tunnelImg').removeAttribute('src'); }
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
    if (decFrames > 0 || (frameW > 0 && frameH > 0)) {
      hasDecodedVideoFrame = true;
      clearTimeout(mediaWatchTimer);
      mediaWatchTimer = null;
      hideStageLoader();
    }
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
  if (vtx.receiver) {
    if ('playoutDelayHint' in vtx.receiver) vtx.receiver.playoutDelayHint = 0;
    if ('jitterBufferTarget' in vtx.receiver) vtx.receiver.jitterBufferTarget = 0;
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
      if (clipboardSyncEnabled && msg.type === 'clipboard' && typeof msg.text === 'string') {
        writeLocalClipboard(msg.text);
      } else if (msg.type === 'peer_disconnected' && msg.reason === 'host_disconnect') {
        intentionalClose = true;
        clearSessionReconnect();
        setStatus('error', 'Host Disconnected', 'The remote user ended this session.');
        closeViewerWindow();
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
  hasDecodedVideoFrame = false;
  $('viewerStage').hidden = false;
  showStageLoader('Connecting to remote screen…', 'Negotiating video stream…');
  pc.ontrack = (ev) => {
    const video = $('remoteVideo');
    if (video.srcObject !== remoteStream) {
      video.srcObject = remoteStream;
    }
    if (!remoteStream.getTracks().some((t) => t.id === ev.track.id)) {
      remoteStream.addTrack(ev.track);
    }
    const onVideoReady = () => {
      if (video.videoWidth > 0) {
        hasDecodedVideoFrame = true;
        clearTimeout(mediaWatchTimer);
        mediaWatchTimer = null;
        hideStageLoader();
      }
    };
    video.onloadeddata = onVideoReady;
    video.onplaying = onVideoReady;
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

  const triggerP2PFallback = (reasonState) => {
    clearTimeout(iceTimer);
    clearTimeout(mediaWatchTimer);
    iceTimer = null;
    mediaWatchTimer = null;
    if (!activateReverseTunnel(selectedDisplayId)) {
      setStatus(
        'error',
        'Direct P2P Connection Failed',
        'Direct P2P connection failed due to Symmetric NAT / UDP blocked on one or both networks.',
        `ICE state: ${reasonState} | Configured STUN: ${stunOnly.map((s) => s.urls).join(', ')}`
      );
      cleanupSession(false);
    }
  };

  pc.onconnectionstatechange = () => {
    if (!pc) return;
    if (pc.connectionState === 'failed') {
      triggerP2PFallback('dtls-failed');
    }
  };

  pc.oniceconnectionstatechange = () => {
    if (!pc) return;
    const state = pc.iceConnectionState;
    if (state === 'connected' || state === 'completed') {
      clearTimeout(iceTimer);
      iceTimer = null;
      setStatus('connected', 'Direct P2P Connected', 'Media is streaming directly peer-to-peer over UDP.');
      $('viewerStage').hidden = false;
      inspectP2PStats();
      if (!statsTimer) statsTimer = setInterval(inspectP2PStats, 2000);
      if (!hasDecodedVideoFrame) {
        showStageLoader('Loading remote desktop…', 'Waiting for first video frame…');
      }
      // Watchdog: if ICE connected but DTLS/video never delivers frames within 6s, auto-switch to Reverse Tunnel
      if (!hasDecodedVideoFrame && !mediaWatchTimer) {
        mediaWatchTimer = setTimeout(() => {
          const v = $('remoteVideo');
          if (!pc || tunnelActive) return;
          if (!hasDecodedVideoFrame && (!v || v.videoWidth === 0)) {
            triggerP2PFallback('no-media-frames');
          }
        }, MEDIA_WATCH_TIMEOUT_MS);
      }
    } else if (state === 'failed') {
      triggerP2PFallback('failed');
    }
  };

  iceTimer = setTimeout(() => {
    if (pc && pc.iceConnectionState !== 'connected' && pc.iceConnectionState !== 'completed') {
      triggerP2PFallback(pc.iceConnectionState);
    }
  }, ICE_DIRECT_TIMEOUT_MS);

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
  intentionalClose = true;
  clearSessionReconnect();
  if (isRecordingActive()) {
    stopRecording(true);
    cleanupSession(true, false);
    setTimeout(() => { try { window.close(); } catch {} }, 600);
    return;
  }
  cleanupSession(true, false);
  try { window.close(); } catch {}
}

function scheduleSessionSwitchReconnect() {
  if (intentionalClose || !lastConnectedDeviceId) return false;
  const now = Date.now();
  if (!sessionReconnectDeadline) {
    sessionReconnectDeadline = now + 25000;
  }
  if (now >= sessionReconnectDeadline) {
    clearSessionReconnect();
    return false;
  }
  clearAuthTimer();
  cleanupSession(true, true);
  $('viewerStage').hidden = false;
  showStageLoader('Switching Windows session…', 'Reconnecting automatically to unlocked desktop…');
  $('hudPeerInfo').textContent = 'Reconnecting…';
  if (sessionReconnectTimer) clearTimeout(sessionReconnectTimer);
  sessionReconnectTimer = setTimeout(() => {
    sessionReconnectTimer = null;
    if (intentionalClose || Date.now() >= sessionReconnectDeadline) {
      clearSessionReconnect();
      setStatus('error', 'Host Disconnected', 'The destination PC did not come back online.');
      cleanupSession(true, false);
      return;
    }
    connectToHost(lastConnectedDeviceId, lastConnectedPin, 0, true);
  }, 1000);
  return true;
}

let authTimer = null;

function clearAuthTimer() {
  if (authTimer) {
    clearTimeout(authTimer);
    authTimer = null;
  }
}

function connectToHost(deviceId, pin, retryAttempt = 0, isSessionReconnect = false, usedSavedPin = false) {
  if (!isSessionReconnect) {
    intentionalClose = false;
    clearSessionReconnect();
  }
  clearAuthTimer();
  cleanupSession(true, isSessionReconnect);
  const formatted = formatDeviceId(deviceId);
  syncTargetTitle(formatted);
  // Keep "Connect with Password" enabled so if nobody is at the destination PC,
  // the source user can type the password and log in immediately!
  $('connectBtn').disabled = false;
  $('connectBtn').textContent = 'Connect with Password';
  $('disconnectBtn').hidden = false;
  const trimmedPin = String(pin || '').trim();
  if (isSessionReconnect) {
    $('viewerStage').hidden = false;
    showStageLoader('Switching Windows session…', 'Reconnecting automatically to unlocked desktop…');
  } else if (trimmedPin) {
    setStatus('connecting', retryAttempt > 0 ? 'Retrying connection…' : 'Connecting…', usedSavedPin ? 'Signing in with saved password…' : 'Opening encrypted channel to the destination PC…');
  } else {
    setStatus('connecting', retryAttempt > 0 ? 'Retrying…' : 'Waiting for Accept…', 'A popup was sent to the destination PC. You can also type the password below.');
    focusPinInput(false);
  }

  let authDone = false;
  let hadError = false;
  const wsProto = location.protocol === 'https:' ? 'wss:' : 'ws:';
  ws = new WebSocket(`${wsProto}//${location.host}/ws`);
  const myWs = ws;

  authTimer = setTimeout(() => {
    if (ws !== myWs || authDone || hadError) return;
    if (isSessionReconnect && scheduleSessionSwitchReconnect()) {
      hadError = true;
      return;
    }
    if (retryAttempt < 1) {
      // Transient stale-socket blip on host: retry automatically once before showing timeout
      hadError = true;
      setStatus('connecting', 'Reconnecting…', 'Destination PC did not respond yet — retrying automatically…');
      cleanupSession(true);
      setTimeout(() => {
        connectToHost(deviceId, $('pinInput').value, retryAttempt + 1, false, usedSavedPin);
      }, 1200);
      return;
    }
    hadError = true;
    setStatus('error', 'Connection Timed Out', 'The destination PC did not respond. Please ensure AnyMoon is online on the remote PC and click Connect again.');
    cleanupSession(true);
  }, isSessionReconnect ? 5000 : 7500);

  ws.onopen = () => {
    $('wsDot').classList.add('online');
  };

  ws.onclose = () => {
    $('wsDot').classList.remove('online');
    clearAuthTimer();
    if (ws === myWs && !authDone && !hadError) {
      hadError = true;
      if (isSessionReconnect && scheduleSessionSwitchReconnect()) return;
      setStatus('error', 'Connection Closed', 'Signaling connection closed before authentication completed.');
      cleanupSession(true);
    }
  };

  ws.onerror = () => {
    clearAuthTimer();
    hadError = true;
    if (isSessionReconnect && scheduleSessionSwitchReconnect()) return;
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
      const pinVal = (isSessionReconnect && lastConnectedPin) ? lastConnectedPin : $('pinInput').value.trim();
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
      const usedPin = (isSessionReconnect && lastConnectedPin) ? lastConnectedPin : $('pinInput').value.trim();
      if (!msg.ok) {
        clearSessionReconnect();
        hadError = true;
        if (usedPin) {
          // Saved or typed password was rejected (e.g. password changed on destination PC):
          // forget the stale saved password and prompt cleanly with focus in the password box.
          clearSavedPin(deviceId);
          $('pinInput').value = '';
          setStatus(
            'error',
            usedSavedPin ? 'Password Changed' : 'Invalid Password',
            usedSavedPin
              ? 'The saved password for this PC is no longer valid. Please enter the new password below.'
              : (msg.message || 'Invalid password. Please enter the correct password below.')
          );
        } else {
          setStatus('error', 'Authentication Failed', msg.message || 'Connection declined by host.');
        }
        cleanupSession(true);
        focusPinInput(false);
        return;
      }
      clearSessionReconnect();
      lastConnectedDeviceId = deviceId;
      lastConnectedPin = usedPin;
      if (!isSessionReconnect) {
        if ($('rememberPinChk')?.checked && usedPin) {
          setSavedPin(deviceId, usedPin);
        } else if (!$('rememberPinChk')?.checked) {
          clearSavedPin(deviceId);
        }
      }
      try {
        await startWebRTC(msg.displays);
      } catch (err) {
        if (!activateReverseTunnel(selectedDisplayId)) {
          hadError = true;
          setStatus('error', 'Connection Error', err?.message || 'Failed to initialize video connection.');
          cleanupSession(true);
        }
      }
    } else if (msg.type === 'sdp_answer' && pc) {
      try {
        await pc.setRemoteDescription({ type: 'answer', sdp: msg.sdp });
      } catch (err) {
        if (!activateReverseTunnel(selectedDisplayId)) {
          setStatus('error', 'Negotiation Error', 'Failed to apply remote SDP answer.');
          cleanupSession(false);
        }
        return;
      }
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
    } else if (msg.type === 'tunnel_clipboard' && typeof msg.text === 'string') {
      writeLocalClipboard(msg.text);
    } else if (msg.type === 'tunnel_frame' && msg.data) {
      if (!tunnelActive) return;
      clearTimeout(tunnelWatchTimer);
      tunnelWatchTimer = null;
      const img = $('tunnelImg');
      if (img) {
        img.src = `data:image/jpeg;base64,${msg.data}`;
        img.hidden = false;
      }
      $('remoteVideo').hidden = true;
      $('viewerStage').hidden = false;
      hideStageLoader();
      tunnelFrameCount++;
      $('hudPeerInfo').textContent = `Connected • ${msg.w || '?'}×${msg.h || '?'}`;
    } else if (msg.type === 'peer_disconnected') {
      // During Windows Lock Screen unlock / session transfer (Session 1 -> Session 2),
      // the Windows Service briefly restarts the host in the newly unlocked session ("host_offline").
      // Keep the viewer open with a loading overlay and reconnect seamlessly instead of closing!
      if (msg.reason === 'host_offline' && authDone && !intentionalClose && scheduleSessionSwitchReconnect()) {
        hadError = true;
        return;
      }
      clearSessionReconnect();
      setStatus('error', 'Host Disconnected', `Session ended (${msg.reason || 'peer_closed'}).`);
      closeViewerWindow();
    } else if (msg.type === 'error') {
      if (msg.code === 'SESSION_NOT_FOUND' && !sessionId) return;
      if (isSessionReconnect && msg.code === 'DEVICE_OFFLINE' && scheduleSessionSwitchReconnect()) {
        hadError = true;
        return;
      }
      clearSessionReconnect();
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
// Uses saved password automatically if remembered; otherwise sends Accept popup while focusing Password input.
if (hasHashTarget && deviceIdInput.value.replace(/\D/g, '').length === 9) {
  setTimeout(() => {
    const saved = getSavedPin(deviceIdInput.value);
    if (saved) {
      $('pinInput').value = saved;
      if ($('rememberPinChk')) $('rememberPinChk').checked = true;
      connectToHost(deviceIdInput.value, saved, 0, false, true);
    } else {
      focusPinInput(false);
      connectToHost(deviceIdInput.value, '', 0, false, false);
    }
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

document.addEventListener('visibilitychange', () => {
  if (!document.hidden && !$('viewerStage')?.hidden && !tunnelActive) {
    const v = $('remoteVideo');
    if (v && v.srcObject) v.play().catch(() => {});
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
  const hud = $('viewerHud');
  const btn = $('hudCollapseBtn');
  if (!content || !btn) return;
  content.hidden = !content.hidden;
  const pinned = !content.hidden;
  btn.classList.toggle('active', pinned);
  btn.setAttribute('aria-pressed', String(pinned));
  btn.title = pinned ? 'Pinned (click to hide toolbar)' : 'Show & pin toolbar';
  if (hud) hud.classList.toggle('is-collapsed', !pinned);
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
    if (combo === 'cad') {
      if (tunnelActive) sendTunnelInput({ kind: 'sas' });
      else sendInput({ type: 'sas' });
    } else {
      const map = {
        alttab: ['AltLeft', 'Tab'],
        taskmgr: ['ControlLeft', 'ShiftLeft', 'Escape'],
        win: ['MetaLeft'],
        lock: ['MetaLeft', 'KeyL'],
      };
      if (map[combo]) sendKeyCombo(map[combo]);
    }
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

let hudToastTimer = null;
let lastSavedPath = '';
function showHudToast(text, durationMs = 6500, savedPath = '') {
  const el = $('hudToast');
  const txt = $('hudToastText');
  const openBtn = $('hudToastOpenBtn');
  if (!el) return;
  if (txt) txt.textContent = text;
  else el.textContent = text;
  lastSavedPath = savedPath || '';
  if (openBtn) openBtn.hidden = !lastSavedPath;
  el.hidden = false;
  clearTimeout(hudToastTimer);
  hudToastTimer = setTimeout(() => { el.hidden = true; }, durationMs);
}

$('hudToastOpenBtn')?.addEventListener('click', () => {
  fetch('http://127.0.0.1:17581/api/recordings/open', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ path: lastSavedPath }),
  }).catch(() => {});
});

function makeMediaTimestamp() {
  const d = new Date();
  const p = (n) => String(n).padStart(2, '0');
  return `${d.getFullYear()}${p(d.getMonth() + 1)}${p(d.getDate())}-${p(d.getHours())}${p(d.getMinutes())}${p(d.getSeconds())}`;
}

async function saveMediaBlob(blob, filename) {
  if (!blob || !blob.size) return;
  // 1) Try saving directly into the user's configured Recordings Folder via local AnyMoon Host API
  try {
    const resp = await fetch('http://127.0.0.1:17581/api/recordings/save', {
      method: 'POST',
      headers: {
        'Content-Type': blob.type || 'application/octet-stream',
        'X-Recording-Filename': filename,
      },
      body: blob,
    });
    if (resp.ok) {
      const data = await resp.json().catch(() => null);
      if (data && data.ok && data.path) {
        showHudToast(`✓ Saved: ${data.path}`, 7500, data.path);
        return;
      }
    }
  } catch {}
  // 2) Fallback to browser download when local AnyMoon host is unavailable
  try {
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = filename;
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 10000);
    showHudToast(`✓ Downloaded: ${filename}`, 6000, '');
  } catch {}
}

let mediaRecorder = null;
let recChunks = [];
let recCanvas = null;
let recCtx = null;
let recRafId = 0;
let recClockTimer = null;
let recStartedAt = 0;
let recCanvasStream = null;
let recAudioCtx = null;
let recAudioDest = null;
let recMicSource = null;

// --- Live Microphone (OFF by default; sends voice to destination PC + mixes into recordings) ---
let micEnabled = false;
let micStream = null;
let micAudioCtx = null;
let micSourceNode = null;
let micProcNode = null;

function bytesToBase64(bytes) {
  let bin = '';
  const chunk = 0x8000;
  for (let i = 0; i < bytes.length; i += chunk) {
    bin += String.fromCharCode(...bytes.subarray(i, i + chunk));
  }
  return btoa(bin);
}

function sendMicPcm16(samplesInt16, sampleRate) {
  if (!micEnabled || !samplesInt16 || !samplesInt16.length) return;
  const bytes = new Uint8Array(samplesInt16.buffer, samplesInt16.byteOffset, samplesInt16.byteLength);
  const b64 = bytesToBase64(bytes);
  if (tunnelActive) {
    if (ws && ws.readyState === WebSocket.OPEN && sessionId) {
      try {
        ws.send(JSON.stringify({ type: 'tunnel_input', sessionId, kind: 'mic_audio', rate: sampleRate, pcm: b64 }));
      } catch {}
    }
  } else if (dc && dc.readyState === 'open') {
    // Avoid saturating the DataChannel if network is briefly congested
    if (dc.bufferedAmount < 65536) {
      try {
        dc.send(JSON.stringify({ type: 'mic_audio', rate: sampleRate, pcm: b64 }));
      } catch {}
    }
  }
}

function updateMicUi(on) {
  const btn = $('hudMicBtn');
  const icon = $('hudMicIcon');
  if (btn) {
    btn.classList.toggle('active', on);
    btn.setAttribute('aria-pressed', String(on));
    btn.title = on ? 'Microphone (ON — click to mute)' : 'Microphone (OFF — click to speak & record mic)';
  }
  if (icon) {
    icon.innerHTML = on
      ? '<path d="M12 1a3 3 0 0 0-3 3v8a3 3 0 0 0 6 0V4a3 3 0 0 0-3-3z"/><path d="M19 10v2a7 7 0 0 1-14 0v-2"/><line x1="12" y1="19" x2="12" y2="23"/><line x1="8" y1="23" x2="16" y2="23"/>'
      : '<line x1="1" y1="1" x2="23" y2="23"/><path d="M9 9v3a3 3 0 0 0 5.12 2.12M15 9.34V4a3 3 0 0 0-5.94-.6"/><path d="M17 16.95A7 7 0 0 1 5 12v-2m14 0v2a7 7 0 0 1-.11 1.23"/><line x1="12" y1="19" x2="12" y2="23"/><line x1="8" y1="23" x2="16" y2="23"/>';
  }
}

function attachMicToRecordingMixer() {
  if (!recAudioCtx || !recAudioDest || !micStream) return;
  try {
    if (recAudioCtx.state === 'suspended') {
      recAudioCtx.resume().catch(() => {});
    }
    if (recMicSource) { recMicSource.disconnect(); recMicSource = null; }
    recMicSource = recAudioCtx.createMediaStreamSource(micStream);
    recMicSource.connect(recAudioDest);
  } catch {}
}

function detachMicFromRecordingMixer() {
  if (recMicSource) {
    try { recMicSource.disconnect(); } catch {}
    recMicSource = null;
  }
}

function disableMicrophone(silent = false) {
  const wasOn = micEnabled;
  micEnabled = false;
  detachMicFromRecordingMixer();
  if (micProcNode) { try { micProcNode.disconnect(); } catch {} micProcNode = null; }
  if (micSourceNode) { try { micSourceNode.disconnect(); } catch {} micSourceNode = null; }
  if (micAudioCtx) { try { micAudioCtx.close(); } catch {} micAudioCtx = null; }
  if (micStream) {
    for (const t of micStream.getTracks()) {
      t.onended = null;
      try { t.stop(); } catch {}
    }
    micStream = null;
  }
  updateMicUi(false);
  if (wasOn && !silent) showHudToast('Microphone muted', 2200, '');
}

async function acquireMicStream() {
  // Avoid strict channelCount: 1 which triggers OverconstrainedError on stereo Realtek/USB mics
  const attempts = [
    { audio: { echoCancellation: true, noiseSuppression: true, autoGainControl: true }, video: false },
    { audio: true, video: false },
  ];
  let lastErr = null;
  for (const constraints of attempts) {
    try {
      return await navigator.mediaDevices.getUserMedia(constraints);
    } catch (err) {
      lastErr = err;
      const name = err?.name || '';
      if (name === 'NotAllowedError' || name === 'PermissionDeniedError' || name === 'SecurityError') {
        throw err;
      }
    }
  }
  if (typeof navigator.mediaDevices.enumerateDevices === 'function') {
    const devs = await navigator.mediaDevices.enumerateDevices().catch(() => []);
    const inputs = devs.filter((d) => d.kind === 'audioinput' && d.deviceId);
    for (const dev of inputs) {
      try {
        return await navigator.mediaDevices.getUserMedia({
          audio: { deviceId: { ideal: dev.deviceId } },
          video: false,
        });
      } catch (err) {
        lastErr = err;
      }
    }
  }
  throw lastErr || new Error('Microphone unavailable');
}

async function enableMicrophone() {
  if (micEnabled) return;
  if (!navigator.mediaDevices?.getUserMedia) {
    showHudToast('Microphone requires HTTPS or a supported browser.', 4500, '');
    return;
  }
  // If browser is still in 'prompt' state while fullscreen, exit fullscreen so the permission bubble is visible
  try {
    if (navigator.permissions?.query && document.fullscreenElement) {
      const st = await navigator.permissions.query({ name: 'microphone' });
      if (st && st.state === 'prompt') {
        await document.exitFullscreen().catch(() => {});
      }
    }
  } catch {}

  try {
    micStream = await acquireMicStream();
  } catch (err) {
    console.warn('[AnyMoon Mic]', err);
    const name = err?.name || '';
    const msg = String(err?.message || '');
    if (name === 'NotAllowedError' || name === 'PermissionDeniedError' || name === 'SecurityError') {
      if (msg.toLowerCase().includes('system')) {
        showHudToast('Windows blocked microphone access — allow Microphone in Windows Privacy Settings.', 6500, '');
      } else {
        showHudToast('Microphone blocked — click ⋮ (top-right) → Open in Chrome / Site settings → Allow Microphone.', 7000, '');
      }
    } else if (name === 'NotFoundError' || name === 'DevicesNotFoundError') {
      showHudToast('No active microphone found on this PC (check Windows Sound input).', 5500, '');
    } else if (name === 'NotReadableError' || name === 'TrackStartError') {
      showHudToast('Microphone is busy or blocked by another app / driver (NotReadableError).', 5500, '');
    } else {
      showHudToast(`Microphone error (${name || 'Error'}): ${msg || 'unable to access mic'}`, 5500, '');
    }
    return;
  }

  for (const t of micStream.getTracks()) {
    t.onended = () => { if (micEnabled) disableMicrophone(false); };
  }

  micEnabled = true;
  updateMicUi(true);
  attachMicToRecordingMixer();

  // Stream compact 16 kHz mono PCM16 to the remote PC speakers
  try {
    const AudioCtx = window.AudioContext || window.webkitAudioContext;
    micAudioCtx = new AudioCtx();
    if (micAudioCtx.state === 'suspended') {
      await micAudioCtx.resume().catch(() => {});
    }
    const srcRate = micAudioCtx.sampleRate || 48000;
    const targetRate = 16000;
    const ratio = srcRate / targetRate;
    micSourceNode = micAudioCtx.createMediaStreamSource(micStream);
    micProcNode = micAudioCtx.createScriptProcessor(2048, 1, 1);
    const silentGain = micAudioCtx.createGain();
    silentGain.gain.value = 0;
    micProcNode.onaudioprocess = (ev) => {
      if (!micEnabled) return;
      const input = ev.inputBuffer.getChannelData(0);
      const outLen = Math.max(1, Math.floor(input.length / ratio));
      const pcm16 = new Int16Array(outLen);
      for (let i = 0; i < outLen; ++i) {
        const s = Math.max(-1, Math.min(1, input[Math.min(input.length - 1, Math.floor(i * ratio))]));
        pcm16[i] = s < 0 ? Math.round(s * 0x8000) : Math.round(s * 0x7FFF);
      }
      sendMicPcm16(pcm16, targetRate);
    };
    micSourceNode.connect(micProcNode);
    micProcNode.connect(silentGain);
    silentGain.connect(micAudioCtx.destination);
  } catch {}
  showHudToast('Microphone ON (live voice + recording)', 2500, '');
}

$('hudMicBtn')?.addEventListener('click', () => {
  if (micEnabled) disableMicrophone(false);
  else enableMicrophone();
});

function isRecordingActive() {
  return Boolean(mediaRecorder && mediaRecorder.state === 'recording');
}

function updateRecUi(recording) {
  const btn = $('hudRecordBtn');
  const timeEl = $('hudRecTime');
  if (btn) {
    btn.classList.toggle('is-recording', recording);
    btn.title = recording ? 'Stop recording & save' : 'Record screen';
  }
  if (timeEl) {
    timeEl.hidden = !recording;
    if (!recording) timeEl.textContent = '00:00';
  }
}

function startRecording() {
  if (isRecordingActive()) return;
  if (typeof MediaRecorder === 'undefined') {
    showHudToast('Screen recording is not supported in this browser.');
    return;
  }
  const video = $('remoteVideo');
  const img = $('tunnelImg');
  const srcW = (!tunnelActive && video && video.videoWidth) ? video.videoWidth
             : (img && img.naturalWidth) ? img.naturalWidth : 1280;
  const srcH = (!tunnelActive && video && video.videoHeight) ? video.videoHeight
             : (img && img.naturalHeight) ? img.naturalHeight : 720;

  recCanvas = document.createElement('canvas');
  recCanvas.width = srcW;
  recCanvas.height = srcH;
  recCtx = recCanvas.getContext('2d');
  if (!recCtx) return;

  const drawFrame = () => {
    if (!recCtx || !recCanvas) return;
    const v = $('remoteVideo');
    const im = $('tunnelImg');
    if (!tunnelActive && v && !v.hidden && v.videoWidth > 0 && v.videoHeight > 0) {
      if (recCanvas.width !== v.videoWidth || recCanvas.height !== v.videoHeight) {
        recCanvas.width = v.videoWidth;
        recCanvas.height = v.videoHeight;
      }
      recCtx.drawImage(v, 0, 0, recCanvas.width, recCanvas.height);
    } else if (im && !im.hidden && im.naturalWidth > 0 && im.naturalHeight > 0) {
      if (recCanvas.width !== im.naturalWidth || recCanvas.height !== im.naturalHeight) {
        recCanvas.width = im.naturalWidth;
        recCanvas.height = im.naturalHeight;
      }
      recCtx.drawImage(im, 0, 0, recCanvas.width, recCanvas.height);
    }
  };
  drawFrame();
  const loopDraw = () => {
    drawFrame();
    recRafId = requestAnimationFrame(loopDraw);
  };
  recRafId = requestAnimationFrame(loopDraw);

  recCanvasStream = recCanvas.captureStream(60);
  const tracks = [...recCanvasStream.getVideoTracks()];

  // Mix remote system audio + live microphone (if enabled now or toggled ON mid-recording!)
  try {
    const AudioCtx = window.AudioContext || window.webkitAudioContext;
    recAudioCtx = new AudioCtx();
    recAudioDest = recAudioCtx.createMediaStreamDestination();
    if (video && video.srcObject && typeof video.srcObject.getAudioTracks === 'function') {
      const remoteAudioTracks = video.srcObject.getAudioTracks().filter((t) => t.readyState === 'live');
      if (remoteAudioTracks.length) {
        const remSrc = recAudioCtx.createMediaStreamSource(new MediaStream(remoteAudioTracks));
        remSrc.connect(recAudioDest);
      }
    }
    if (micEnabled && micStream) {
      attachMicToRecordingMixer();
    }
    const mixedAudio = recAudioDest.stream.getAudioTracks()[0];
    if (mixedAudio) tracks.push(mixedAudio);
  } catch {}

  const combined = new MediaStream(tracks);
  const mimeCandidates = [
    'video/webm;codecs=vp9,opus',
    'video/webm;codecs=vp8,opus',
    'video/webm;codecs=vp9',
    'video/webm;codecs=vp8',
    'video/webm',
  ];
  const chosenMime = mimeCandidates.find((m) => MediaRecorder.isTypeSupported(m)) || '';
  recChunks = [];
  try {
    mediaRecorder = chosenMime
      ? new MediaRecorder(combined, { mimeType: chosenMime, videoBitsPerSecond: 6_000_000 })
      : new MediaRecorder(combined);
  } catch {
    if (recRafId) { cancelAnimationFrame(recRafId); recRafId = 0; }
    showHudToast('Could not start recording.');
    return;
  }

  const targetLabel = formatDeviceId(deviceIdInput.value) || 'remote';
  mediaRecorder.ondataavailable = (ev) => {
    if (ev.data && ev.data.size > 0) recChunks.push(ev.data);
  };
  mediaRecorder.onstop = () => {
    if (recRafId) { cancelAnimationFrame(recRafId); recRafId = 0; }
    if (recClockTimer) { clearInterval(recClockTimer); recClockTimer = null; }
    detachMicFromRecordingMixer();
    if (recAudioCtx) { try { recAudioCtx.close(); } catch {} recAudioCtx = null; recAudioDest = null; }
    if (recCanvasStream) {
      for (const t of recCanvasStream.getTracks()) { try { t.stop(); } catch {} }
      recCanvasStream = null;
    }
    const blob = new Blob(recChunks, { type: chosenMime || 'video/webm' });
    recChunks = [];
    mediaRecorder = null;
    updateRecUi(false);
    const filename = `anymoon-${targetLabel}-${makeMediaTimestamp()}.webm`;
    saveMediaBlob(blob, filename);
  };

  mediaRecorder.start(500);
  recStartedAt = Date.now();
  updateRecUi(true);
  showHudToast('Recording started…', 2200);
  recClockTimer = setInterval(() => {
    const sec = Math.floor((Date.now() - recStartedAt) / 1000);
    const mm = String(Math.floor(sec / 60)).padStart(2, '0');
    const ss = String(sec % 60).padStart(2, '0');
    const timeEl = $('hudRecTime');
    if (timeEl) timeEl.textContent = `${mm}:${ss}`;
  }, 500);
}

function stopRecording(silent = false) {
  if (!isRecordingActive()) return;
  if (!silent) showHudToast('Saving recording…', 2500);
  try { mediaRecorder.stop(); } catch {}
}

$('hudRecordBtn')?.addEventListener('click', () => {
  if (isRecordingActive()) stopRecording(false);
  else startRecording();
});

$('hudShotBtn')?.addEventListener('click', () => {
  const video = $('remoteVideo');
  const img = $('tunnelImg');
  let w = 0, h = 0, src = null;
  if (!tunnelActive && video && !video.hidden && video.videoWidth > 0 && video.videoHeight > 0) {
    w = video.videoWidth; h = video.videoHeight; src = video;
  } else if (img && !img.hidden && img.naturalWidth > 0 && img.naturalHeight > 0) {
    w = img.naturalWidth; h = img.naturalHeight; src = img;
  }
  if (!src) return;
  try {
    const canvas = document.createElement('canvas');
    canvas.width = w;
    canvas.height = h;
    canvas.getContext('2d').drawImage(src, 0, 0, w, h);
    const filename = `anymoon-${formatDeviceId(deviceIdInput.value) || 'shot'}-${makeMediaTimestamp()}.png`;
    canvas.toBlob((blob) => {
      if (blob) saveMediaBlob(blob, filename);
    }, 'image/png');
  } catch {}
});
