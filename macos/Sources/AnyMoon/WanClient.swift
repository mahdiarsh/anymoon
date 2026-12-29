import CoreGraphics
import CryptoKit
import Foundation
import Security

/// Built-in XOR-obfuscated default signaling endpoints (matches shared/AnyDefaultServer.h).
enum AnyDefaultServer {
    private static let xorKey: [UInt8] = [0x5A, 0xA5, 0x3C, 0xC3, 0x96, 0x69, 0x71, 0x17]

    private static func decode(_ encoded: [UInt8]) -> String {
        var bytes = [UInt8](repeating: 0, count: encoded.count)
        for i in 0..<encoded.count {
            let k = xorKey[i % xorKey.count] &+ UInt8(truncatingIfNeeded: i &* 13)
            bytes[i] = encoded[i] ^ k
        }
        return String(decoding: bytes, as: UTF8.self)
    }

    static var rendezvousURL: String {
        decode([
            0x2D, 0xC1, 0x25, 0xDF, 0x8F, 0x85, 0xCB, 0x1B,
            0x4B, 0xE6, 0x4D, 0xBB, 0xF8, 0x33, 0xB8, 0x09,
            0x71, 0x95, 0x57, 0xCF, 0x83, 0x4E, 0xAB, 0x0B,
            0x1F, 0xDD, 0xBE, 0xD7, 0xFC, 0x39, 0xB4, 0x49,
            0x5E, 0x9F
        ])
    }

    static var portalURL: String {
        decode([
            0x32, 0xC6, 0x22, 0x9A, 0xD9, 0x90, 0x90, 0x5D,
            0xB1, 0xE5, 0x4B, 0xAD, 0xCE, 0x59, 0xDC, 0x0B,
            0x49, 0xD0, 0x62, 0xA9, 0xB1, 0x5B, 0xEA, 0x0D,
            0xDD, 0xFA, 0xEA, 0x86, 0xDC, 0x21, 0xDC, 0x7A
        ])
    }
}

struct WanConfig: Equatable, Sendable {
    var enabled: Bool = true
    var customRendezvousURL: String = ""
    var deviceId: String = ""
    var deviceSecret: String = ""
    var accessPin: String = ""
    var pinMode: String = "keep"
    var displayName: String = ""
    var recordingsDir: String = ""

    var effectiveRendezvousURL: String {
        let trimmed = customRendezvousURL.trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? AnyDefaultServer.rendezvousURL : trimmed
    }

    var isCustomServer: Bool {
        let trimmed = customRendezvousURL.trimmingCharacters(in: .whitespacesAndNewlines)
        return !trimmed.isEmpty && trimmed != AnyDefaultServer.rendezvousURL
    }

    var effectivePortalURL: String {
        guard isCustomServer else { return AnyDefaultServer.portalURL }
        let ws = effectiveRendezvousURL
        let httpScheme = ws.hasPrefix("ws://") ? "http://" : "https://"
        let withoutScheme: String
        if ws.hasPrefix("wss://") {
            withoutScheme = String(ws.dropFirst(6))
        } else if ws.hasPrefix("ws://") {
            withoutScheme = String(ws.dropFirst(5))
        } else {
            withoutScheme = ws
        }
        let authority = withoutScheme.split(separator: "/", maxSplits: 1).first.map(String.init) ?? withoutScheme
        return httpScheme + authority
    }

    var effectiveDisplayName: String {
        let trimmed = displayName.trimmingCharacters(in: .whitespacesAndNewlines)
        if !trimmed.isEmpty { return trimmed }
        let user = NSUserName()
        if !user.isEmpty { return user }
        return Host.current().localizedName ?? "Mac"
    }

    var effectiveRecordingsDir: String {
        let trimmed = recordingsDir.trimmingCharacters(in: .whitespacesAndNewlines)
        if !trimmed.isEmpty { return trimmed }
        let docs = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first
            ?? FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Documents")
        return docs.appendingPathComponent("AnyMoon Recorder").path
    }

    static func formatDeviceId(_ raw: String) -> String {
        let digits = raw.filter(\.isNumber)
        guard digits.count == 9 else { return raw }
        let a = digits.prefix(3)
        let b = digits.dropFirst(3).prefix(3)
        let c = digits.dropFirst(6).prefix(3)
        return "\(a)-\(b)-\(c)"
    }

    static func normalizeDeviceId(_ raw: String) -> String? {
        let digits = raw.filter(\.isNumber)
        return digits.count == 9 ? digits : nil
    }

    static func generateRandomHex(bytes count: Int) -> String {
        var buf = [UInt8](repeating: 0, count: count)
        _ = SecRandomCopyBytes(kSecRandomDefault, count, &buf)
        return buf.map { String(format: "%02x", $0) }.joined()
    }

    static func generateRandomPin() -> String {
        var buf = [UInt8](repeating: 0, count: 2)
        _ = SecRandomCopyBytes(kSecRandomDefault, 2, &buf)
        let num = 1000 + ((Int(buf[0]) << 8 | Int(buf[1])) % 9000)
        return String(format: "%04d", num)
    }

    static func load() -> WanConfig {
        let d = UserDefaults.standard
        var cfg = WanConfig()
        if d.object(forKey: "WanEnabled") != nil {
            cfg.enabled = d.bool(forKey: "WanEnabled")
        }
        cfg.customRendezvousURL = d.string(forKey: "WanCustomRendezvousURL") ?? ""
        cfg.deviceId = d.string(forKey: "WanDeviceId") ?? ""
        cfg.deviceSecret = d.string(forKey: "WanDeviceSecret") ?? ""
        cfg.accessPin = d.string(forKey: "WanAccessPin") ?? ""
        cfg.pinMode = d.string(forKey: "WanPinMode") ?? "keep"
        cfg.displayName = d.string(forKey: "WanDisplayName") ?? ""
        cfg.recordingsDir = d.string(forKey: "WanRecordingsDir") ?? ""

        var dirty = false
        if cfg.deviceSecret.isEmpty {
            cfg.deviceSecret = generateRandomHex(bytes: 32)
            dirty = true
        }
        if cfg.accessPin.isEmpty && cfg.pinMode != "custom" {
            cfg.accessPin = generateRandomPin()
            dirty = true
        }
        if dirty { cfg.save() }
        return cfg
    }

    func save() {
        let d = UserDefaults.standard
        d.set(enabled, forKey: "WanEnabled")
        d.set(customRendezvousURL, forKey: "WanCustomRendezvousURL")
        d.set(deviceId, forKey: "WanDeviceId")
        d.set(deviceSecret, forKey: "WanDeviceSecret")
        d.set(accessPin, forKey: "WanAccessPin")
        d.set(pinMode, forKey: "WanPinMode")
        d.set(displayName, forKey: "WanDisplayName")
        d.set(recordingsDir, forKey: "WanRecordingsDir")
    }
}

@MainActor
final class WanClient {
    private struct PendingSession {
        var challenge: String
        var authenticated: Bool = false
        var mediaSessionID: String?
    }

    private weak var host: HostController?
    private(set) var config: WanConfig = WanConfig.load()
    private(set) var state: String = "disconnected"
    private(set) var srflx: String = ""
    private(set) var lastError: String?

    var onStateChanged: (() -> Void)?

    private var wsTask: URLSessionWebSocketTask?
    private var urlSession: URLSession?
    private var runTask: Task<Void, Never>?
    private var heartbeatTask: Task<Void, Never>?
    private var heartbeatIntervalSec: TimeInterval = 15
    private var stunServers: [(host: String, port: UInt16)] = [("stun.l.google.com", 19302)]
    private var pendingSessions: [String: PendingSession] = [:]
    private var shouldRegenerateNext = false
    private var running = false

    init(host: HostController) {
        self.host = host
    }

    func start() {
        guard !running else { return }
        running = true
        launchLoop()
    }

    func stop() {
        running = false
        heartbeatTask?.cancel()
        heartbeatTask = nil
        runTask?.cancel()
        runTask = nil
        wsTask?.cancel(with: .goingAway, reason: nil)
        wsTask = nil
        urlSession?.invalidateAndCancel()
        urlSession = nil
        state = "disconnected"
        onStateChanged?()
    }

    func update(
        enabled: Bool? = nil,
        rendezvousURL: String? = nil,
        resetServer: Bool = false,
        accessPin: String? = nil,
        pinMode: String? = nil,
        displayName: String? = nil,
        recordingsDir: String? = nil,
        regenerateId: Bool = false
    ) {
        var needsReconnect = false
        if let enabled, config.enabled != enabled {
            config.enabled = enabled
            needsReconnect = true
        }
        if resetServer {
            if !config.customRendezvousURL.isEmpty {
                config.customRendezvousURL = ""
                needsReconnect = true
            }
        } else if let rendezvousURL {
            let trimmed = rendezvousURL.trimmingCharacters(in: .whitespacesAndNewlines)
            let nextCustom = (trimmed == AnyDefaultServer.rendezvousURL) ? "" : trimmed
            if config.customRendezvousURL != nextCustom {
                config.customRendezvousURL = nextCustom
                needsReconnect = true
            }
        }
        if let accessPin {
            config.accessPin = accessPin
        }
        if let pinMode, !pinMode.isEmpty {
            config.pinMode = pinMode
        }
        if let displayName {
            let trimmed = displayName.trimmingCharacters(in: .whitespacesAndNewlines)
            if config.displayName != trimmed {
                config.displayName = trimmed
                needsReconnect = true
            }
        }
        if let recordingsDir {
            config.recordingsDir = recordingsDir.trimmingCharacters(in: .whitespacesAndNewlines)
        }
        if regenerateId {
            config.deviceId = ""
            shouldRegenerateNext = true
            if state == "connected" {
                sendRegister(regenerate: true)
            } else {
                needsReconnect = true
            }
        }
        config.save()
        onStateChanged?()
        if needsReconnect && running {
            reconnectNow()
        }
    }

    func statusPayload() -> [String: Any] {
        var out: [String: Any] = [
            "enabled": config.enabled,
            "state": state,
            "deviceId": config.deviceId,
            "formattedId": WanConfig.formatDeviceId(config.deviceId),
            "accessPin": config.accessPin,
            "pinMode": config.pinMode,
            "isCustomServer": config.isCustomServer,
            "portalUrl": config.effectivePortalURL,
            "displayName": config.effectiveDisplayName,
            "recordingsDir": config.effectiveRecordingsDir
        ]
        if config.isCustomServer {
            out["rendezvousUrl"] = config.customRendezvousURL
        }
        if !srflx.isEmpty { out["srflx"] = srflx }
        if let lastError, !lastError.isEmpty { out["error"] = lastError }
        return out
    }

    private func reconnectNow() {
        heartbeatTask?.cancel()
        heartbeatTask = nil
        wsTask?.cancel(with: .normalClosure, reason: nil)
        wsTask = nil
        runTask?.cancel()
        launchLoop()
    }

    private func launchLoop() {
        runTask = Task { @MainActor [weak self] in
            var backoffSec: Double = 1.0
            while let self, self.running, !Task.isCancelled {
                if !self.config.enabled {
                    self.setState("disconnected", error: nil)
                    try? await Task.sleep(for: .seconds(1))
                    continue
                }
                guard let url = URL(string: self.config.effectiveRendezvousURL) else {
                    self.setState("error", error: "Invalid server URL")
                    try? await Task.sleep(for: .seconds(5))
                    continue
                }

                self.setState("connecting", error: nil)
                let sessionCfg = URLSessionConfiguration.default
                sessionCfg.waitsForConnectivity = false
                let session = URLSession(configuration: sessionCfg)
                self.urlSession = session
                let task = session.webSocketTask(with: url)
                self.wsTask = task
                task.resume()

                let regen = self.shouldRegenerateNext
                self.shouldRegenerateNext = false
                self.sendRegister(regenerate: regen)
                self.startHeartbeat()

                var receivedAny = false
                while self.running && !Task.isCancelled {
                    do {
                        let msg = try await task.receive()
                        receivedAny = true
                        backoffSec = 1.0
                        if case .string(let text) = msg {
                            await self.handleMessage(text)
                        } else if case .data(let data) = msg, let text = String(data: data, encoding: .utf8) {
                            await self.handleMessage(text)
                        }
                    } catch {
                        if !Task.isCancelled && self.running && self.config.enabled {
                            self.setState("error", error: receivedAny ? "Connection lost, reconnecting..." : error.localizedDescription)
                        }
                        break
                    }
                }

                self.heartbeatTask?.cancel()
                self.heartbeatTask = nil
                task.cancel(with: .normalClosure, reason: nil)
                session.invalidateAndCancel()
                self.wsTask = nil
                self.urlSession = nil

                if !self.running || Task.isCancelled { break }
                try? await Task.sleep(for: .seconds(backoffSec))
                backoffSec = min(backoffSec * 2.0, 15.0)
            }
        }
    }

    private func setState(_ next: String, error: String?) {
        state = next
        lastError = error
        onStateChanged?()
    }

    private func sendJSON(_ obj: [String: Any]) {
        guard let wsTask,
              let data = try? JSONSerialization.data(withJSONObject: obj),
              let text = String(data: data, encoding: .utf8) else { return }
        wsTask.send(.string(text)) { _ in }
    }

    private func sendRegister(regenerate: Bool) {
        let digest = SHA256.hash(data: Data(config.deviceSecret.utf8))
        let commit = digest.map { String(format: "%02x", $0) }.joined()
        let version = Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "2.0.45"
        var msg: [String: Any] = [
            "type": "register",
            "deviceSecretCommit": commit,
            "hostName": config.effectiveDisplayName,
            "platform": "macos",
            "version": version
        ]
        if !config.deviceId.isEmpty && !regenerate {
            msg["deviceId"] = config.deviceId
        }
        if regenerate {
            msg["regenerate"] = true
        }
        sendJSON(msg)
    }

    private func startHeartbeat() {
        heartbeatTask?.cancel()
        heartbeatTask = Task { @MainActor [weak self] in
            while let self, self.running, !Task.isCancelled {
                let interval = max(10.0, self.heartbeatIntervalSec)
                try? await Task.sleep(for: .seconds(interval))
                guard !Task.isCancelled, self.running, self.state == "connected" else { continue }
                self.sendJSON([
                    "type": "heartbeat",
                    "natStatus": self.srflx.isEmpty ? "host" : "srflx",
                    "activeSessions": self.host?.media.sessionCount ?? 0
                ])
            }
        }
    }

    private func parseStunServers(_ list: [Any]) -> [(host: String, port: UInt16)] {
        var out: [(host: String, port: UInt16)] = []
        for item in list {
            guard var s = item as? String, s.hasPrefix("stun:") else { continue }
            s = String(s.dropFirst(5))
            if s.hasPrefix("//") { s = String(s.dropFirst(2)) }
            if let colon = s.lastIndex(of: ":") {
                let h = String(s[..<colon])
                let p = UInt16(s[s.index(after: colon)...]) ?? 3478
                if !h.isEmpty { out.append((h, p)) }
            } else if !s.isEmpty {
                out.append((s, 3478))
            }
        }
        return out
    }

    private func verifyPinHMAC(sessionId: String, challenge: String, receivedHex: String) -> Bool {
        let key = SymmetricKey(data: Data(config.accessPin.utf8))
        let msg = Data("\(sessionId):\(challenge)".utf8)
        let mac = HMAC<SHA256>.authenticationCode(for: msg, using: key)
        let expected = mac.map { String(format: "%02x", $0) }.joined()
        return DirectNetworkConfig.constantTimeEqual(expected.lowercased(), receivedHex.lowercased())
    }

    private func handleMessage(_ text: String) async {
        guard let data = text.data(using: .utf8),
              let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let type = json["type"] as? String else { return }

        switch type {
        case "registered":
            if let devId = json["deviceId"] as? String, !devId.isEmpty {
                if config.deviceId != devId {
                    config.deviceId = devId
                    config.save()
                }
            }
            if let hbMs = json["heartbeatIntervalMs"] as? Double, hbMs >= 5000 {
                heartbeatIntervalSec = hbMs / 1000.0
            } else if let hbMs = json["heartbeatIntervalMs"] as? Int, hbMs >= 5000 {
                heartbeatIntervalSec = Double(hbMs) / 1000.0
            }
            if let stuns = json["stunServers"] as? [Any] {
                let parsed = parseStunServers(stuns)
                if !parsed.isEmpty { stunServers = parsed }
            }
            setState("connected", error: nil)

        case "incoming_connection":
            guard let sid = json["sessionId"] as? String, !sid.isEmpty else { return }
            let challenge = WanConfig.generateRandomHex(bytes: 16)
            pendingSessions[sid] = PendingSession(challenge: challenge, authenticated: false, mediaSessionID: nil)
            sendJSON([
                "type": "auth_challenge",
                "sessionId": sid,
                "challenge": challenge,
                "pinRequired": !config.accessPin.isEmpty
            ])

        case "auth_response":
            guard let sid = json["sessionId"] as? String,
                  var pending = pendingSessions[sid] else { return }
            let pinRequired = !config.accessPin.isEmpty
            let hmacHex = (json["hmac"] as? String) ?? ""
            let ok = !pinRequired || verifyPinHMAC(sessionId: sid, challenge: pending.challenge, receivedHex: hmacHex)
            guard ok else {
                sendJSON([
                    "type": "auth_result",
                    "sessionId": sid,
                    "ok": false,
                    "code": "invalid_pin",
                    "message": "Incorrect password"
                ])
                return
            }
            pending.authenticated = true
            pendingSessions[sid] = pending
            let displays = host?.displays.list() ?? []
            sendJSON([
                "type": "auth_result",
                "sessionId": sid,
                "ok": true,
                "displays": displays
            ])

        case "sdp_offer":
            guard let sid = json["sessionId"] as? String,
                  var pending = pendingSessions[sid],
                  pending.authenticated,
                  let sdp = json["sdp"] as? String,
                  let host else {
                if let sid = json["sessionId"] as? String {
                    sendJSON(["type": "peer_disconnected", "sessionId": sid, "reason": "not_authenticated"])
                }
                return
            }
            PlatformPower.wakeDisplay()
            let reqDisplay = (json["displayId"] as? String) ?? (json["displayID"] as? String) ?? ""
            let displayID = (!reqDisplay.isEmpty ? host.displays.resolve(reqDisplay) : nil) ?? CGMainDisplayID()
            let rawFps = (json["fps"] as? Int) ?? 60
            let fps = (rawFps == 30 || rawFps == 60) ? rawFps : 60
            let maxMbps = (json["maxBitrateMbps"] as? Int) ?? 12
            let showCursor = (json["showCursor"] as? Bool) ?? true
            let localIPs = DirectNetwork.interfaces().map(\.address)

            do {
                let ans = try await host.media.answerWAN(
                    sdp: sdp,
                    displayID: displayID,
                    fps: fps,
                    maxBitrateMbps: maxMbps,
                    showCursor: showCursor,
                    audio: true,
                    hostIPs: localIPs.isEmpty ? ["127.0.0.1"] : localIPs,
                    stunServers: stunServers
                )
                pending.mediaSessionID = ans.sessionID
                pendingSessions[sid] = pending
                if let s = ans.srflx, !s.isEmpty {
                    self.srflx = s
                    self.onStateChanged?()
                }
                var resp: [String: Any] = [
                    "type": "sdp_answer",
                    "sessionId": sid,
                    "sdp": ans.sdp
                ]
                if let s = ans.srflx, !s.isEmpty {
                    resp["srflx"] = s
                }
                sendJSON(resp)
            } catch {
                sendJSON([
                    "type": "peer_disconnected",
                    "sessionId": sid,
                    "reason": error.localizedDescription
                ])
            }

        case "ice_candidate":
            guard let sid = json["sessionId"] as? String,
                  let mediaID = pendingSessions[sid]?.mediaSessionID,
                  let cand = json["candidate"] as? String, !cand.isEmpty else { return }
            host?.media.addRemoteCandidate(sessionID: mediaID, candidate: cand)

        case "peer_disconnected":
            guard let sid = json["sessionId"] as? String else { return }
            if let mediaID = pendingSessions.removeValue(forKey: sid)?.mediaSessionID {
                host?.media.close(sessionID: mediaID)
            }

        case "error":
            let msg = (json["message"] as? String) ?? "Server error"
            setState("error", error: msg)

        default:
            break
        }
    }
}
