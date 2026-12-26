#!/usr/bin/env bash
set -euo pipefail

# AnyMoon Self-Hosted Rendezvous & Signaling Server Installer
# Zero media relay (control-plane only — all video/audio flows direct P2P over UDP).

if [[ "${EUID}" -ne 0 ]]; then
  echo "Please run as root: sudo bash install.sh"
  exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
INSTALL_DIR="/opt/anymoon-server"
SERVICE_NAME="anymoon-server"

echo "========================================================"
echo "       AnyMoon Rendezvous & Signaling Server Setup      "
echo "========================================================"
echo

# 1. Domain or IP
read -r -p "Enter your domain (e.g. signal.example.com) or press Enter to use server IP: " DOMAIN
DOMAIN="$(echo "${DOMAIN}" | xargs)"

DETECTED_IP="$(curl -fsS --max-time 5 https://api.ipify.org 2>/dev/null || hostname -I | awk '{print $1}')"
if [[ -z "${DOMAIN}" ]]; then
  SERVER_HOST="${DETECTED_IP}"
  USE_NGINX="n"
else
  SERVER_HOST="${DOMAIN}"
  read -r -p "Configure Nginx reverse proxy with SSL (Let's Encrypt) for ${DOMAIN}? [Y/n]: " USE_NGINX
  USE_NGINX="${USE_NGINX:-y}"
fi

# 2. Custom external port
DEFAULT_EXT_PORT="2053"
if [[ "${USE_NGINX,,}" == "y" ]]; then
  echo
  echo "Tip: Avoid 443 or 8443 if another service already uses them."
fi
read -r -p "Enter external port to listen on [${DEFAULT_EXT_PORT}]: " EXT_PORT
EXT_PORT="${EXT_PORT:-${DEFAULT_EXT_PORT}}"
if ! [[ "${EXT_PORT}" =~ ^[0-9]+$ ]] || (( EXT_PORT < 1 || EXT_PORT > 65535 )); then
  echo "Invalid port: ${EXT_PORT}"
  exit 1
fi

# 3. Internal Node.js backend port
DEFAULT_INTERNAL_PORT="17445"
if [[ "${USE_NGINX,,}" == "y" ]]; then
  INTERNAL_PORT="${DEFAULT_INTERNAL_PORT}"
  BIND_HOST="127.0.0.1"
else
  INTERNAL_PORT="${EXT_PORT}"
  BIND_HOST="0.0.0.0"
fi

# 4. Install Node.js 20+ if missing
if ! command -v node >/dev/null 2>&1; then
  echo "[1/5] Installing Node.js 20..."
  apt-get update -qq
  apt-get install -y -qq curl ca-certificates gnupg
  curl -fsSL https://deb.nodesource.com/setup_20.x | bash -
  apt-get install -y -qq nodejs
else
  echo "[1/5] Found Node.js: $(node -v)"
fi

# 5. Copy server files to /opt/anymoon-server
echo "[2/5] Copying server files to ${INSTALL_DIR}..."
mkdir -p "${INSTALL_DIR}" "${INSTALL_DIR}/updates"
cp -rf "${SCRIPT_DIR}/src" "${INSTALL_DIR}/"
cp -rf "${SCRIPT_DIR}/web-portal" "${INSTALL_DIR}/"
if [[ -f "${SCRIPT_DIR}/package.json" ]]; then
  cp -f "${SCRIPT_DIR}/package.json" "${INSTALL_DIR}/"
fi
if [[ -d "${SCRIPT_DIR}/updates" ]]; then
  cp -rf "${SCRIPT_DIR}/updates/"* "${INSTALL_DIR}/updates/" 2>/dev/null || true
fi

# 6. Write environment file (easy port change later!)
cat > "${INSTALL_DIR}/.env" <<EOF
BIND_HOST=${BIND_HOST}
PORT=${INTERNAL_PORT}
EXT_PORT=${EXT_PORT}
SERVER_HOST=${SERVER_HOST}
EOF

# 7. Create systemd service
echo "[3/5] Configuring systemd service (${SERVICE_NAME})..."
cat > "/etc/systemd/system/${SERVICE_NAME}.service" <<EOF
[Unit]
Description=AnyMoon Rendezvous & Signaling Server (Zero-Relay P2P)
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
WorkingDirectory=${INSTALL_DIR}
EnvironmentFile=${INSTALL_DIR}/.env
ExecStart=/usr/bin/node ${INSTALL_DIR}/src/server.mjs
Restart=always
RestartSec=3
LimitNOFILE=65536

[Install]
WantedBy=multi-user.target
EOF

systemctl daemon-reload
systemctl enable --now "${SERVICE_NAME}"

# 8. Optional Nginx + SSL setup
SCHEME_WS="ws"
SCHEME_HTTP="http"
if [[ "${USE_NGINX,,}" == "y" ]]; then
  echo "[4/5] Configuring Nginx + SSL on port ${EXT_PORT} for ${DOMAIN}..."
  apt-get install -y -qq nginx certbot
  if [[ ! -f "/etc/letsencrypt/live/${DOMAIN}/fullchain.pem" ]]; then
    echo "Obtaining TLS certificate via certbot standalone (requires port 80 free momentarily)..."
    systemctl stop nginx 2>/dev/null || true
    certbot certonly --standalone -d "${DOMAIN}" --non-interactive --agree-tos --register-unsafely-without-email || {
      echo "WARNING: Certbot failed. You can run certbot manually later."
    }
  fi

  if [[ -f "/etc/letsencrypt/live/${DOMAIN}/fullchain.pem" ]]; then
    SCHEME_WS="wss"
    SCHEME_HTTP="https"
    cat > "/etc/nginx/sites-available/anymoon-server.conf" <<EOF
server {
    listen ${EXT_PORT} ssl http2;
    listen [::]:${EXT_PORT} ssl http2;
    server_name ${DOMAIN};

    ssl_certificate /etc/letsencrypt/live/${DOMAIN}/fullchain.pem;
    ssl_certificate_key /etc/letsencrypt/live/${DOMAIN}/privkey.pem;

    client_max_body_size 20M;

    location /ws {
        proxy_pass http://127.0.0.1:${INTERNAL_PORT};
        proxy_http_version 1.1;
        proxy_set_header Upgrade \$http_upgrade;
        proxy_set_header Connection "upgrade";
        proxy_set_header Host \$host;
        proxy_set_header X-Real-IP \$remote_addr;
        proxy_set_header X-Forwarded-For \$proxy_add_x_forwarded_for;
        proxy_read_timeout 86400s;
        proxy_send_timeout 86400s;
    }

    location / {
        proxy_pass http://127.0.0.1:${INTERNAL_PORT};
        proxy_set_header Host \$host;
        proxy_set_header X-Real-IP \$remote_addr;
        proxy_set_header X-Forwarded-For \$proxy_add_x_forwarded_for;
        proxy_set_header X-Forwarded-Proto https;
    }
}
EOF
    ln -sf "/etc/nginx/sites-available/anymoon-server.conf" "/etc/nginx/sites-enabled/anymoon-server.conf"
    nginx -t && systemctl restart nginx
  else
    echo "Falling back to direct HTTP/WS because TLS certificate was not found."
    sed -i "s/^BIND_HOST=.*/BIND_HOST=0.0.0.0/" "${INSTALL_DIR}/.env"
    sed -i "s/^PORT=.*/PORT=${EXT_PORT}/" "${INSTALL_DIR}/.env"
    systemctl restart "${SERVICE_NAME}"
  fi
else
  echo "[4/5] Skipping Nginx (direct HTTP/WS mode)."
fi

# 9. Firewall (UFW)
if command -v ufw >/dev/null 2>&1 && ufw status | grep -q "Status: active"; then
  ufw allow "${EXT_PORT}/tcp" >/dev/null 2>&1 || true
fi

# 10. Health check
echo "[5/5] Verifying server health..."
sleep 1
if curl -fsS "http://127.0.0.1:${INTERNAL_PORT}/health" >/dev/null 2>&1 || \
   curl -fsS "http://127.0.0.1:${EXT_PORT}/health" >/dev/null 2>&1; then
  STATUS="ONLINE"
else
  STATUS="CHECK LOGS (journalctl -u ${SERVICE_NAME} -n 30)"
fi

SERVER_WSS_URL="${SCHEME_WS}://${SERVER_HOST}:${EXT_PORT}/ws"
PORTAL_URL="${SCHEME_HTTP}://${SERVER_HOST}:${EXT_PORT}/"

echo
echo "========================================================"
echo "  AnyMoon Server Installation Complete! [${STATUS}]"
echo "========================================================"
echo
echo "  Paste this URL into AnyMoon -> Settings -> Server URL:"
echo "    ${SERVER_WSS_URL}"
echo
echo "  Web Viewer Portal:"
echo "    ${PORTAL_URL}"
echo
echo "  Change Port Anytime:"
echo "    1) Edit ${INSTALL_DIR}/.env (and /etc/nginx/sites-available/anymoon-server.conf if using Nginx)"
echo "    2) Run: sudo systemctl restart ${SERVICE_NAME} nginx"
echo
echo "  Useful Commands:"
echo "    Status : sudo systemctl status ${SERVICE_NAME}"
echo "    Logs   : sudo journalctl -u ${SERVICE_NAME} -f"
echo "    Update : Re-run sudo bash install.sh"
echo "========================================================"
