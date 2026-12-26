# Security Policy

## Security Model

AnyMoon is designed around peer-to-peer, end-to-end encrypted remote access:

- **Tailscale mode (default)**: All signaling and media run directly over your private Tailscale WireGuard tailnet via Tailscale Serve HTTPS (`7443`) and WebRTC DTLS/SRTP, with no third-party relay servers and no AnyMoon account.
- **LAN / VPN mode**: Uses a host-generated access token with per-IP rate limiting, HttpOnly/SameSite session cookies, and optional TLS. Do not expose the LAN / VPN port directly to the public internet.
- **Privileged input (Remote Unlock)**: Uses a minimal local-only helper (`SMAppService` LaunchDaemon on macOS, Windows Service on Windows) that accepts input only from the authenticated local host process.

## Release Integrity & Privacy

- Official published releases on `github.com/LewisOrton/anymoon/releases` are built directly from public source on GitHub-hosted Actions runners and ship with SHA-256 checksums (`SHA256SUMS.txt`), GitHub build provenance attestations, and OS code signatures (Apple Developer ID signing and notarization on macOS; Authenticode EV on Windows when signing is configured; unsigned CI or fork builds are for testing only).
- AnyMoon collects zero telemetry, analytics, or user data. All video, audio, and input stays peer-to-peer on your own network.

## Supported Versions

Security fixes are released for the latest version of AnyMoon.

| Version | Supported |
| :--- | :--- |
| Latest release | Yes |
| Older releases | No (please update to the latest release) |

## Reporting a Vulnerability

**Please do not report security vulnerabilities through public GitHub issues.**

Instead, use **[GitHub Private Vulnerability Reporting (Security Advisories)](https://github.com/LewisOrton/anymoon/security/advisories/new)** to send a private report directly to Lewis Orton.

Please include:
- A clear description of the vulnerability and potential impact
- Steps to reproduce or a minimal proof of concept
- Affected platform (macOS, Windows, Linux / Omarchy, or Web viewer) and AnyMoon version

I aim to acknowledge reports within 48 hours and coordinate a fix before public disclosure.
