import AppKit
import ServiceManagement

struct HubState: Equatable {
    enum AICopyTarget: Equatable {
        case tailscale, direct, discovery
    }

    let languageCode: String
    let deviceName: String
    let remoteURL: String?
    let networkError: String?
    let displayError: String?
    let screenRecording: Bool
    let accessibility: Bool
    let launchAtLogin: Bool
    let lockScreenAccess: Bool
    let connections: Int
    let peers: [DesktopPeer]
    let incomingPeerIDs: Set<String>
    let connectingPeerIDs: [String]
    let wakingPeerIDs: [String]
    let peerWakeFeedback: [String: HubViewModel.WakeFeedback]
    let copiedPeerID: String?
    let discovering: Bool
    let discoveryError: String?
    let copied: Bool
    let directEnabled: Bool
    let directPort: UInt16
    let directToken: String
    let directInterfaces: [DirectNetworkInterface]
    let selectedDirectAddress: String
    let directError: String?
    let directCopied: Bool
    let wanEnabled: Bool
    let wanState: String
    let wanDeviceId: String
    let wanAccessPin: String
    let wanNatStatus: String
    let wanError: String?
    let wanCopied: Bool
    let wanIsCustomServer: Bool
    let wanCustomServerURL: String
    let wanPortalURL: String
    let wanDisplayName: String
    let wanRecordingsDir: String
    let shareTab: HubViewModel.ShareTab
    let aiCopiedTarget: AICopyTarget?
    let updaterState: AppUpdater.State
    let appVersion: String

    var directShareURL: String? {
        guard directEnabled, !directToken.isEmpty else { return nil }
        let ip = directInterfaces.first(where: { $0.address == selectedDirectAddress })?.address
            ?? directInterfaces.first?.address
        guard let ip else { return nil }
        return DirectNetwork.shareURL(ip: ip, port: directPort, token: directToken)
    }
}

@MainActor
final class HubViewModel {
    private let host: HostController
    let updater: AppUpdater
    private let onSyncTailnet: () async -> Void
    private let onOpenPeer: (DesktopPeer) async -> Void
    private let onPeersUpdated: ([DesktopPeer]) -> Void
    private let readRecent: () -> [String: String]

    var onChange: ((HubState) -> Void)?
    private var batchDepth = 0
    private var pendingChange = false

    var deviceName = "" {
        didSet { if deviceName != oldValue { notifyChange() } }
    }
    var remoteURL: String? {
        didSet { if remoteURL != oldValue { notifyChange() } }
    }
    var networkError: String? {
        didSet { if networkError != oldValue { notifyChange() } }
    }
    var displayError: String? {
        didSet { if displayError != oldValue { notifyChange() } }
    }
    var screenRecording = false {
        didSet { if screenRecording != oldValue { notifyChange() } }
    }
    var accessibility = false {
        didSet { if accessibility != oldValue { notifyChange() } }
    }
    var launchAtLogin = false {
        didSet { if launchAtLogin != oldValue { notifyChange() } }
    }
    var lockScreenAccess = false {
        didSet { if lockScreenAccess != oldValue { notifyChange() } }
    }
    var connections = 0 {
        didSet { if connections != oldValue { notifyChange() } }
    }
    var peers: [DesktopPeer] = [] {
        didSet { if peers != oldValue { notifyChange() } }
    }
    var connectingPeerIDs: [String] = [] {
        didSet { if connectingPeerIDs != oldValue { notifyChange() } }
    }
    var wakingPeerIDs: [String] = [] {
        didSet { if wakingPeerIDs != oldValue { notifyChange() } }
    }
    struct WakeFeedback: Equatable {
        let message: String
        let isError: Bool
        var detail: String? = nil
    }
    var peerWakeFeedback: [String: WakeFeedback] = [:] {
        didSet { if peerWakeFeedback != oldValue { notifyChange() } }
    }
    var copiedPeerID: String? {
        didSet { if copiedPeerID != oldValue { notifyChange() } }
    }
    var aiCopiedTarget: HubState.AICopyTarget? {
        didSet { if aiCopiedTarget != oldValue { notifyChange() } }
    }
    var discovering = false {
        didSet { if discovering != oldValue { notifyChange() } }
    }
    var discoveryError: String? {
        didSet { if discoveryError != oldValue { notifyChange() } }
    }
    var copied = false {
        didSet { if copied != oldValue { notifyChange() } }
    }
    var directEnabled = false {
        didSet { if directEnabled != oldValue { notifyChange() } }
    }
    var directPort: UInt16 = DirectNetworkConfig.defaultPort {
        didSet { if directPort != oldValue { notifyChange() } }
    }
    var directToken = "" {
        didSet { if directToken != oldValue { notifyChange() } }
    }
    var directInterfaces: [DirectNetworkInterface] = [] {
        didSet { if directInterfaces != oldValue { notifyChange() } }
    }
    var selectedDirectAddress = "" {
        didSet { if selectedDirectAddress != oldValue { notifyChange() } }
    }
    var directError: String? {
        didSet { if directError != oldValue { notifyChange() } }
    }
    var directCopied = false {
        didSet { if directCopied != oldValue { notifyChange() } }
    }
    var wanEnabled = true {
        didSet { if wanEnabled != oldValue { notifyChange() } }
    }
    var wanState = "disconnected" {
        didSet { if wanState != oldValue { notifyChange() } }
    }
    var wanDeviceId = "" {
        didSet { if wanDeviceId != oldValue { notifyChange() } }
    }
    var wanAccessPin = "" {
        didSet { if wanAccessPin != oldValue { notifyChange() } }
    }
    var wanNatStatus = "" {
        didSet { if wanNatStatus != oldValue { notifyChange() } }
    }
    var wanError: String? {
        didSet { if wanError != oldValue { notifyChange() } }
    }
    var wanCopied = false {
        didSet { if wanCopied != oldValue { notifyChange() } }
    }
    var wanIsCustomServer = false {
        didSet { if wanIsCustomServer != oldValue { notifyChange() } }
    }
    var wanCustomServerURL = "" {
        didSet { if wanCustomServerURL != oldValue { notifyChange() } }
    }
    var wanPortalURL = "" {
        didSet { if wanPortalURL != oldValue { notifyChange() } }
    }
    var wanDisplayName = "" {
        didSet { if wanDisplayName != oldValue { notifyChange() } }
    }
    var wanRecordingsDir = "" {
        didSet { if wanRecordingsDir != oldValue { notifyChange() } }
    }
    var shareTab: ShareTab = {
        switch UserDefaults.standard.string(forKey: "ShareTab") {
        case "direct": return .direct
        case "tailscale": return .tailscale
        default: return .wan
        }
    }() {
        didSet {
            let raw = shareTab == .direct ? "direct" : (shareTab == .wan ? "wan" : "tailscale")
            #if !ANYMOON_RELEASE_APP || ANYMOON_UI_TEST
            if !UITestHarness.isEnabled(CommandLine.arguments) {
                UserDefaults.standard.set(raw, forKey: "ShareTab")
            }
            #else
            UserDefaults.standard.set(raw, forKey: "ShareTab")
            #endif
            if shareTab != oldValue { notifyChange() }
        }
    }

    private var directInFlight = false
    private var desiredDirectEnabled: Bool?
    private var copyResetTask: Task<Void, Never>?
    private var directCopyResetTask: Task<Void, Never>?
    private var wanCopyResetTask: Task<Void, Never>?
    private var peerCopyResetTask: Task<Void, Never>?
    private var aiCopyResetTask: Task<Void, Never>?

    enum ShareTab: Equatable {
        case tailscale, direct, wan
    }

    var directShareURL: String? {
        guard directEnabled, !directToken.isEmpty else { return nil }
        let ip = directInterfaces.first(where: { $0.address == selectedDirectAddress })?.address
            ?? directInterfaces.first?.address
        guard let ip else { return nil }
        return DirectNetwork.shareURL(ip: ip, port: directPort, token: directToken)
    }

    init(
        host: HostController,
        updater: AppUpdater? = nil,
        onSyncTailnet: @escaping () async -> Void,
        onOpenPeer: @escaping (DesktopPeer) async -> Void,
        onPeersUpdated: @escaping ([DesktopPeer]) -> Void,
        readRecent: @escaping () -> [String: String]
    ) {
        self.host = host
        self.updater = updater ?? .shared
        self.onSyncTailnet = onSyncTailnet
        self.onOpenPeer = onOpenPeer
        self.onPeersUpdated = onPeersUpdated
        self.readRecent = readRecent
        refreshLocal()
    }

    deinit {
        copyResetTask?.cancel()
        directCopyResetTask?.cancel()
        wanCopyResetTask?.cancel()
        peerCopyResetTask?.cancel()
        aiCopyResetTask?.cancel()
        for task in wakeFeedbackTasks.values {
            task.cancel()
        }
    }

    func makeState() -> HubState {
        let incoming = Set(peers.compactMap { host.media.isControlled(by: $0.id) ? $0.id : nil })
        return HubState(
            languageCode: AppLanguage.shared.resolvedCode,
            deviceName: deviceName,
            remoteURL: remoteURL,
            networkError: networkError,
            displayError: displayError,
            screenRecording: screenRecording,
            accessibility: accessibility,
            launchAtLogin: launchAtLogin,
            lockScreenAccess: lockScreenAccess,
            connections: connections,
            peers: peers,
            incomingPeerIDs: incoming,
            connectingPeerIDs: connectingPeerIDs,
            wakingPeerIDs: wakingPeerIDs,
            peerWakeFeedback: peerWakeFeedback,
            copiedPeerID: copiedPeerID,
            discovering: discovering,
            discoveryError: discoveryError,
            copied: copied,
            directEnabled: directEnabled,
            directPort: directPort,
            directToken: directToken,
            directInterfaces: directInterfaces,
            selectedDirectAddress: selectedDirectAddress,
            directError: directError,
            directCopied: directCopied,
            wanEnabled: wanEnabled,
            wanState: wanState,
            wanDeviceId: wanDeviceId,
            wanAccessPin: wanAccessPin,
            wanNatStatus: wanNatStatus,
            wanError: wanError,
            wanCopied: wanCopied,
            wanIsCustomServer: wanIsCustomServer,
            wanCustomServerURL: wanCustomServerURL,
            wanPortalURL: wanPortalURL,
            wanDisplayName: wanDisplayName,
            wanRecordingsDir: wanRecordingsDir,
            shareTab: shareTab,
            aiCopiedTarget: aiCopiedTarget,
            updaterState: updater.state,
            appVersion: updater.currentVersion
        )
    }

    func notifyChange() {
        if batchDepth > 0 {
            pendingChange = true
            return
        }
        onChange?(makeState())
    }

    func performBatch(_ updates: () -> Void) {
        batchDepth += 1
        updates()
        batchDepth -= 1
        if batchDepth == 0 && pendingChange {
            pendingChange = false
            onChange?(makeState())
        }
    }

    func refreshLocal() {
        performBatch {
            let wcfg = host.wan.config
            deviceName = wcfg.effectiveDisplayName
            wanEnabled = wcfg.enabled
            wanState = host.wan.state
            wanDeviceId = WanConfig.formatDeviceId(wcfg.deviceId)
            wanAccessPin = wcfg.accessPin
            wanNatStatus = host.wan.srflx
            wanError = host.wan.lastError
            wanIsCustomServer = wcfg.isCustomServer
            wanCustomServerURL = wcfg.isCustomServer ? wcfg.customRendezvousURL : ""
            wanPortalURL = wcfg.effectivePortalURL
            wanDisplayName = wcfg.effectiveDisplayName
            wanRecordingsDir = wcfg.effectiveRecordingsDir
            remoteURL = host.access?.url.absoluteString
            networkError = host.networkError
            displayError = host.displayError
            let perms = PlatformPermissions.status()
            screenRecording = perms["screen"] ?? false
            accessibility = perms["control"] ?? false
            launchAtLogin = SMAppService.mainApp.status == .enabled
            lockScreenAccess = PrivilegedDaemonService.isEnabled
            let prevConnections = connections
            connections = host.media.sessionCount
            if prevConnections == 0 && connections > 0 {
                updater.checkIfStale()
            }
            if !directInFlight {
                directEnabled = host.directConfig.enabled
            }
            directPort = host.directConfig.port
            directToken = host.directConfig.token
            directError = host.directError
            let ifaces = DirectNetwork.interfaces()
            directInterfaces = ifaces
            if !ifaces.contains(where: { $0.address == selectedDirectAddress }) {
                selectedDirectAddress = ifaces.first?.address ?? ""
            }
        }
    }

    private var viewingEpoch: UInt64 = 0
    private var peerViewingUpdates: [String: (viewing: Bool, epoch: UInt64)] = [:]
    private var refreshInFlight = false

    func refreshPeers(skipSync: Bool = false, background: Bool = false) async {
        if background && host.access == nil && directEnabled {
            return
        }
        updater.checkIfStale()
        guard !refreshInFlight else { return }
        refreshInFlight = true
        let silentRetry = background && discoveryError != nil && peers.isEmpty
        let startEpoch = viewingEpoch
        if !silentRetry {
            performBatch {
                discovering = true
                discoveryError = nil
            }
        }
        defer {
            refreshInFlight = false
            discovering = false
        }
        if !skipSync {
            await onSyncTailnet()
        }
        guard let access = host.access else {
            performBatch {
                peers = []
                discoveryError = host.networkError
            }
            onPeersUpdated([])
            return
        }
        let onPartial: (@Sendable ([DesktopPeer]) -> Void)?
        if peers.isEmpty {
            onPartial = { [weak self] partial in
                _ = Task { @MainActor [weak self] in
                    guard let self, self.refreshInFlight, partial.count > self.peers.count else { return }
                    let merged = self.reconcileViewing(partial, since: startEpoch)
                    self.performBatch {
                        self.discoveryError = nil
                        self.peers = merged
                    }
                    self.onPeersUpdated(merged)
                }
            }
        } else {
            onPartial = nil
        }
        do {
            let found = try await PeerDiscovery.discover(
                recent: readRecent(),
                nodes: access.peers,
                onPartial: onPartial
            )
            let merged = reconcileViewing(found, since: startEpoch)
            performBatch {
                discoveryError = nil
                peers = merged
            }
            onPeersUpdated(merged)
        } catch {
            discoveryError = error.localizedDescription
        }
    }

    private func reconcileViewing(_ found: [DesktopPeer], since startEpoch: UInt64) -> [DesktopPeer] {
        guard viewingEpoch > startEpoch else { return found }
        return found.map { p in
            guard let recent = peerViewingUpdates[p.id], recent.epoch > startEpoch, recent.viewing != p.viewing else {
                return p
            }
            return DesktopPeer(
                id: p.id, name: p.name, available: p.available,
                latencyMs: p.latencyMs, networkPath: p.networkPath,
                viewing: recent.viewing, deviceType: p.deviceType, url: p.url,
                lan: p.lan, lastSeen: p.lastSeen
            )
        }
    }

    func copyURL() {
        guard let remoteURL else { return }
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(remoteURL, forType: .string)
        copied = true
        copyResetTask?.cancel()
        copyResetTask = Task { @MainActor [weak self] in
            try? await Task.sleep(for: .seconds(1.6))
            guard !Task.isCancelled, let self else { return }
            self.copied = false
        }
    }

    func setDirectEnabled(_ enabled: Bool) {
        directEnabled = enabled
        desiredDirectEnabled = enabled
        guard !directInFlight else { return }
        directInFlight = true
        Task { [weak self] in
            guard let self else { return }
            defer {
                self.directInFlight = false
                self.refreshLocal()
            }
            while let target = self.desiredDirectEnabled {
                self.desiredDirectEnabled = nil
                do {
                    _ = try await self.host.updateDirect(enabled: target)
                    self.performBatch {
                        self.directPort = self.host.directConfig.port
                        self.directToken = self.host.directConfig.token
                        self.directError = self.host.directError
                    }
                } catch {
                    NSLog("AnyMoon Direct Network: %@", error.localizedDescription)
                    self.directError = error.localizedDescription
                }
            }
        }
    }

    func rotateDirectToken() {
        Task { [weak self] in
            guard let self else { return }
            do {
                _ = try await self.host.updateDirect(rotateToken: true)
            } catch {
                NSLog("AnyMoon Direct Network: %@", error.localizedDescription)
            }
            self.refreshLocal()
        }
    }

    func setDirectPort(_ port: UInt16) async -> String? {
        do {
            _ = try await host.updateDirect(port: port)
            refreshLocal()
            return nil
        } catch {
            refreshLocal()
            return error.localizedDescription
        }
    }

    func copyDirectURL() {
        guard let directShareURL else { return }
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(directShareURL, forType: .string)
        directCopied = true
        directCopyResetTask?.cancel()
        directCopyResetTask = Task { @MainActor [weak self] in
            try? await Task.sleep(for: .seconds(1.6))
            guard !Task.isCancelled, let self else { return }
            self.directCopied = false
        }
    }

    func setWanEnabled(_ enabled: Bool) {
        host.wan.update(enabled: enabled)
        refreshLocal()
    }

    func copyWanDeviceId() {
        guard !wanDeviceId.isEmpty else { return }
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(wanDeviceId, forType: .string)
        wanCopied = true
        wanCopyResetTask?.cancel()
        wanCopyResetTask = Task { @MainActor [weak self] in
            try? await Task.sleep(for: .seconds(1.6))
            guard !Task.isCancelled, let self else { return }
            self.wanCopied = false
        }
    }

    func regenerateWanDeviceId() {
        host.wan.update(regenerateId: true)
        refreshLocal()
    }

    func setWanAccessPin(_ pin: String) {
        let trimmed = pin.trimmingCharacters(in: .whitespacesAndNewlines)
        host.wan.update(accessPin: trimmed, pinMode: trimmed.isEmpty ? "custom" : "custom")
        refreshLocal()
    }

    func setWanDisplayName(_ name: String) {
        host.wan.update(displayName: name)
        refreshLocal()
    }

    func setWanServerURL(_ url: String) {
        host.wan.update(rendezvousURL: url)
        refreshLocal()
    }

    func resetWanServerURL() {
        host.wan.update(resetServer: true)
        refreshLocal()
    }

    func openRecordingsFolder() {
        let dirURL = URL(fileURLWithPath: host.wan.config.effectiveRecordingsDir, isDirectory: true)
        try? FileManager.default.createDirectory(at: dirURL, withIntermediateDirectories: true)
        NSWorkspace.shared.open(dirURL)
    }

    func connectToWanDevice(_ rawInput: String) -> Bool {
        let normalized = Self.convertLocalizedDigits(rawInput).filter(\.isNumber)
        guard normalized.count == 9 else { return false }
        let base = host.wan.config.effectivePortalURL.trimmingCharacters(in: CharacterSet(charactersIn: "/"))
        guard let url = URL(string: "\(base)/?id=\(normalized)") else { return false }
        NSWorkspace.shared.open(url)
        return true
    }

    private static func convertLocalizedDigits(_ input: String) -> String {
        var out = ""
        out.reserveCapacity(input.count)
        for scalar in input.unicodeScalars {
            let v = scalar.value
            if v >= 0x06F0 && v <= 0x06F9 {
                out.append(Character(UnicodeScalar(0x30 + (v - 0x06F0))!))
            } else if v >= 0x0660 && v <= 0x0669 {
                out.append(Character(UnicodeScalar(0x30 + (v - 0x0660))!))
            } else {
                out.unicodeScalars.append(scalar)
            }
        }
        return out
    }

    func copyPeerURL(_ peer: DesktopPeer) {
        guard let url = peer.url else { return }
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(url.absoluteString, forType: .string)
        copiedPeerID = peer.id
        peerCopyResetTask?.cancel()
        peerCopyResetTask = Task { @MainActor [weak self] in
            try? await Task.sleep(nanoseconds: 1_500_000_000)
            guard !Task.isCancelled, let self else { return }
            self.copiedPeerID = nil
        }
    }

    func copyTroubleshootingForAI(_ target: HubState.AICopyTarget) {
        switch target {
        case .tailscale:
            guard let err = networkError else { return }
            let status = "tailscaleURL=\(remoteURL ?? "none"), directEnabled=\(directEnabled), directPort=\(directPort)"
            AITroubleshoot.copyPrompt(context: "Tailscale host setup", error: err, status: status)
        case .direct:
            guard let err = directError else { return }
            let status = "enabled=\(directEnabled), port=\(directPort), interfaces=\(directInterfaces.count)"
            AITroubleshoot.copyPrompt(context: "Direct Network (port \(directPort))", error: err, status: status)
        case .discovery:
            guard let err = discoveryError else { return }
            let status = "tailscaleURL=\(remoteURL ?? "none"), directEnabled=\(directEnabled)"
            AITroubleshoot.copyPrompt(context: "Tailscale peer discovery", error: err, status: status)
        }
        aiCopiedTarget = target
        aiCopyResetTask?.cancel()
        aiCopyResetTask = Task { @MainActor [weak self] in
            try? await Task.sleep(nanoseconds: 2_000_000_000)
            guard !Task.isCancelled, let self else { return }
            if self.aiCopiedTarget == target {
                self.aiCopiedTarget = nil
            }
        }
    }

    func requestPermission(_ kind: String) {
        _ = PlatformPermissions.request(kind)
        refreshLocal()
    }

    func setLaunchAtLogin(_ enabled: Bool) {
        Task { [weak self] in
            guard let self else { return }
            do {
                if enabled { try SMAppService.mainApp.register() }
                else { try await SMAppService.mainApp.unregister() }
            } catch {
                NSLog("AnyMoon login item: %@", error.localizedDescription)
            }
            self.refreshLocal()
        }
    }

    func setLockScreenAccess(_ enabled: Bool) {
        Task { [weak self] in
            guard let self else { return }
            do {
                try PrivilegedDaemonService.setEnabled(enabled)
            } catch {
                NSLog("AnyMoon daemon: %@", error.localizedDescription)
            }
            self.refreshLocal()
        }
    }

    func setPeerViewing(id: String, viewing: Bool) {
        viewingEpoch &+= 1
        peerViewingUpdates[id] = (viewing, viewingEpoch)
        guard let idx = peers.firstIndex(where: { $0.id == id }), peers[idx].viewing != viewing else { return }
        let p = peers[idx]
        peers[idx] = DesktopPeer(
            id: p.id, name: p.name, available: p.available,
            latencyMs: p.latencyMs, networkPath: p.networkPath,
            viewing: viewing, deviceType: p.deviceType, url: p.url,
            lan: p.lan, lastSeen: p.lastSeen
        )
        onPeersUpdated(peers)
    }

    func refreshViewingPeers() {
        let targets = peers.compactMap { peer -> (String, URL)? in
            guard peer.available, peer.viewing, let url = peer.url else { return nil }
            return (peer.id, url)
        }
        guard !targets.isEmpty else { return }
        Task { [weak self] in
            await withTaskGroup(of: (String, Bool?).self) { group in
                for (id, url) in targets {
                    group.addTask { (id, await PeerDiscovery.probeViewing(url: url)) }
                }
                for await (id, viewing) in group {
                    guard let self, let viewing else { continue }
                    if !self.connectingPeerIDs.contains(id) {
                        self.setPeerViewing(id: id, viewing: viewing)
                    }
                }
            }
        }
    }

    func isControlled(by peerID: String) -> Bool {
        host.media.isControlled(by: peerID)
    }

    func connect(to peer: DesktopPeer) {
        guard !connectingPeerIDs.contains(peer.id) else { return }
        Task { [weak self] in
            await self?.onOpenPeer(peer)
        }
    }

    private var wakeFeedbackTasks: [String: Task<Void, Never>] = [:]

    func wake(peer: DesktopPeer) {
        guard !peer.available, !peer.lan.isEmpty, !wakingPeerIDs.contains(peer.id) else { return }
        let peerID = peer.id
        let targetLANs = peer.lan
        let onlineSnapshot = peers
        let localName = deviceName
        wakingPeerIDs.append(peerID)
        peerWakeFeedback[peerID] = nil
        wakeFeedbackTasks[peerID]?.cancel()
        Task { [weak self] in
            guard let self else { return }
            defer { self.wakingPeerIDs.removeAll { $0 == peerID } }
            do {
                let result = try await WakeOnLAN.wakeInterfaces(
                    targetLANs,
                    onlinePeers: onlineSnapshot,
                    localDeviceName: localName
                )
                let msg = AppLanguage.shared.t("devices.wakeSentVia", ["host": result.via])
                self.peerWakeFeedback[peerID] = WakeFeedback(message: msg, isError: false)
                self.wakeFeedbackTasks[peerID] = Task { [weak self] in
                    try? await Task.sleep(for: .seconds(4))
                    guard !Task.isCancelled, let self else { return }
                    self.peerWakeFeedback[peerID] = nil
                    await self.refreshPeers(skipSync: false, background: true)
                }
            } catch {
                let raw = error.localizedDescription
                let key = (raw.contains("no online AnyMoon peer") || raw.contains("Not on "))
                    ? "devices.wakeNoRelay"
                    : "devices.wakeFailed"
                let msg = AppLanguage.shared.t(key)
                self.peerWakeFeedback[peerID] = WakeFeedback(
                    message: msg,
                    isError: true,
                    detail: raw.isEmpty ? nil : raw
                )
                self.wakeFeedbackTasks[peerID] = Task { [weak self] in
                    try? await Task.sleep(for: .seconds(5))
                    guard !Task.isCancelled, let self else { return }
                    self.peerWakeFeedback[peerID] = nil
                }
            }
        }
    }
}
