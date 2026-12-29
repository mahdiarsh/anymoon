import CoreMedia
import CMoonRTC
import Foundation
import os
import OSLog
import ScreenCaptureKit
import VideoToolbox

final class MoonRTCBackend: MediaTransportBackend {
    static let supportedCodecs: [String] = {
        if VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC) {
            return ["H265", "H264"]
        }
        return ["H264"]
    }()

    let kind: MediaTransportBackendKind = .moonrtc
    var supportedCodecs: [String] { Self.supportedCodecs }
    private let useSystemAudioCapture: Bool

    init(useSystemAudioCapture: Bool = true) {
        self.useSystemAudioCapture = useSystemAudioCapture
    }

    @MainActor
    func makeSession() throws -> any MediaTransportSession {
        try MoonRTCSession(useSystemAudioCapture: useSystemAudioCapture)
    }
}

final class MoonRTCCallbackBox: @unchecked Sendable {
    private let lock = NSLock()
    private weak var _session: MoonRTCSession?

    init(session: MoonRTCSession) {
        self._session = session
    }

    var session: MoonRTCSession? {
        lock.withLock { _session }
    }

    func detach() {
        lock.withLock { _session = nil }
    }
}

final class MoonRTCSession: MediaTransportSession {
    let useSystemAudioCapture: Bool
    @MainActor var hasAudio: Bool = false

    @MainActor var onConnected: (() -> Void)?
    @MainActor var onDisconnected: (() -> Void)?
    @MainActor var onDataChannelOpen: ((String) -> Void)?
    @MainActor var onDataChannelMessage: ((Data) -> Void)?

    private var _onFrameDropped: (() -> Void)?
    private var _onKeyframeRequest: (() -> Void)?
    private var lastKeyframeRequestCallbackNs: UInt64 = 0

    var onFrameDropped: (() -> Void)? {
        get { keyFrameLock.withLock { _onFrameDropped } }
        set { keyFrameLock.withLock { _onFrameDropped = newValue } }
    }

    var onKeyframeRequest: (() -> Void)? {
        get { keyFrameLock.withLock { _onKeyframeRequest } }
        set { keyFrameLock.withLock { _onKeyframeRequest = newValue } }
    }

    var rtc: OpaquePointer?
    private var callbackBox: MoonRTCCallbackBox?
    private var callbackBoxPtr: Unmanaged<MoonRTCCallbackBox>?

    @MainActor private var closed = false
    @MainActor private var negotiationComplete = false
    @MainActor private var pendingConnectedCallback = false
    @MainActor private var connected = false
    @MainActor private var negotiatedHostIPs: [String] = []
    @MainActor private var livenessTask: Task<Void, Never>?
    @MainActor var systemAudioOutput: MoonRTCSystemAudioOutput?
    @MainActor var systemAudioCaptureTask: Task<SCStream, Error>?

    struct OwnedVTEncoder {
        let session: VTCompressionSession
        let callbackBox: MoonRTCCallbackBox
        let callbackBoxRef: Unmanaged<MoonRTCCallbackBox>
        let isLowLatencyRateControl: Bool

        func invalidateAndRelease() {
            callbackBox.detach()
            VTCompressionSessionInvalidate(session)
            callbackBoxRef.release()
        }
    }

    struct VideoStats {
        var width: Int = 0
        var height: Int = 0
        var framesEncoded: Int = 0
        var totalEncodeNs: UInt64 = 0
        var firstFrameUptimeNs: UInt64 = 0
        var lastFrameUptimeNs: UInt64 = 0
        var encoderDisplayName: String = "VideoToolbox Low Latency"
    }

    private static let logger = Logger(subsystem: "com.reddawn.anymoon", category: "MoonRTC")
    private static let maxPendingInboundDCBytes = 4 * 1024 * 1024
    private static let maxPendingInboundDCItems: Int = 256
    private static let livenessPollIntervalNs: UInt64 = 1_000_000_000
    private static let connectedInactivityTimeoutNs: UInt64 = 7_500_000_000
    private static let handshakeTimeoutNs: UInt64 = 15_000_000_000

    let encodeLock = NSLock()
    let packetizeLock = NSLock()
    let audioLock = NSLock()
    private let inboundDCLock = NSLock()
    let keyFrameLock = NSLock()
    let bitrateLock = NSLock()
    let statsLock = OSAllocatedUnfairLock(initialState: VideoStats())
    private let livenessLock = OSAllocatedUnfairLock(initialState: UInt64(0))
    private let pacerActive = OSAllocatedUnfairLock(initialState: false)
    var isClosed = false
    var packetizeRTC: OpaquePointer?
    var audioRTC: OpaquePointer?
    var opusEncoder: AudioToolboxOpusEncoder?
    var audioRtpTimestamp: UInt32 = 0
    var lastAudioHostTimeNs: UInt64 = 0
    private var pendingInboundDCBytes: Int = 0
    private var pendingInboundDCItems: Int = 0
    var vtEncoder: OwnedVTEncoder?
    var vtWidth: Int32 = 0
    var vtHeight: Int32 = 0
    var targetFps: Int = 30
    var lastEncodeTimestampNs: Int64 = 0
    var appliedExpectedFps: Int = 30
    var appliedSettleActive: Bool = false
    var isPostStopSettle: Bool = false
    var targetBitrateBps: Int = 4_000_000
    var maxBitrateCapBps: Int = 25_000_000
    var fixedBenchmarkBitrateBps: Int?
    var pendingBitrateBps: Int?
    var isHEVC: Bool = false
    var profileLevel: CFString = kVTProfileLevel_H264_High_5_0
    var pendingKeyFrame = false
    var keyFrameDropCount: Int = 0
    private var cachedRttMs: Double = 0
    var contiguousScratch: [UInt8] = []

    @MainActor
    init(useSystemAudioCapture: Bool = true) throws {
        self.useSystemAudioCapture = useSystemAudioCapture
        var cfg = moonrtc_config_t()
        let box = MoonRTCCallbackBox(session: self)
        let unmanagedBox = Unmanaged.passRetained(box)
        self.callbackBox = box
        self.callbackBoxPtr = unmanagedBox
        cfg.user_data = unmanagedBox.toOpaque()
        cfg.on_connected = { userData in
            guard let userData else { return }
            let box = Unmanaged<MoonRTCCallbackBox>.fromOpaque(userData).takeUnretainedValue()
            guard let session = box.session else { return }
            Task { @MainActor in
                session.handleConnectedFromC()
            }
        }
        cfg.on_disconnected = { userData in
            guard let userData else { return }
            let box = Unmanaged<MoonRTCCallbackBox>.fromOpaque(userData).takeUnretainedValue()
            guard let session = box.session else { return }
            Task { @MainActor in
                session.handleDisconnectedFromC()
            }
        }
        cfg.on_request_keyframe = { userData in
            guard let userData else { return }
            let box = Unmanaged<MoonRTCCallbackBox>.fromOpaque(userData).takeUnretainedValue()
            guard let session = box.session else { return }
            session.handleKeyframeRequestFromC()
        }
        cfg.on_target_bitrate = { userData, bps in
            guard let userData else { return }
            let box = Unmanaged<MoonRTCCallbackBox>.fromOpaque(userData).takeUnretainedValue()
            guard let session = box.session else { return }
            session.refreshCachedRttFromIOThread()
            session.enqueueTargetBitrate(Int(bps))
        }
        cfg.on_datachannel_open = { userData, labelPtr in
            guard let userData else { return }
            let box = Unmanaged<MoonRTCCallbackBox>.fromOpaque(userData).takeUnretainedValue()
            guard let session = box.session else { return }
            let labelBytes = labelPtr.map { strlen($0) } ?? 0
            guard session.reserveInboundDCBudget(bytes: labelBytes) else {
                MoonRTCSession.logger.warning(
                    "Dropping inbound DataChannel open (\(labelBytes) bytes): pending delivery ceiling reached"
                )
                return
            }
            let label = labelPtr.map { String(cString: $0) } ?? ""
            Task { @MainActor in
                defer { session.releaseInboundDCBudget(bytes: labelBytes) }
                session.handleDataChannelOpenFromC(label)
            }
        }
        cfg.on_datachannel_message = { userData, dataPtr, len in
            guard let userData else { return }
            let box = Unmanaged<MoonRTCCallbackBox>.fromOpaque(userData).takeUnretainedValue()
            guard let session = box.session else { return }
            guard session.reserveInboundDCBudget(bytes: len) else {
                MoonRTCSession.logger.warning(
                    "Dropping inbound DataChannel message (\(len) bytes): pending delivery ceiling reached"
                )
                return
            }
            let payload: Data
            if let dataPtr, len > 0 {
                payload = Data(bytes: dataPtr, count: len)
            } else {
                payload = Data()
            }
            Task { @MainActor in
                defer { session.releaseInboundDCBudget(bytes: len) }
                session.handleDataChannelMessageFromC(payload)
            }
        }
        cfg.max_bitrate_bps = 25_000_000
        cfg.min_bitrate_bps = 300_000
        cfg.mtu = 1200

        guard let created = moonrtc_create(&cfg) else {
            box.detach()
            unmanagedBox.release()
            self.callbackBox = nil
            self.callbackBoxPtr = nil
            throw MediaError("Failed to initialize MoonRTC engine.")
        }
        self.rtc = created
        self.packetizeRTC = created
        self.audioRTC = created
        pacerActive.withLock { $0 = true }
        HTTPTransferPacer.shared.sessionStarted()
    }

    deinit {
        endPacerSessionIfNeeded()
        callbackBox?.detach()
        keyFrameLock.withLock {
            _onFrameDropped = nil
            _onKeyframeRequest = nil
        }
        if let rtc {
            moonrtc_destroy(rtc)
        }
        vtEncoder?.invalidateAndRelease()
        if let ptr = callbackBoxPtr {
            ptr.release()
        }
    }

    private func endPacerSessionIfNeeded() {
        let shouldEnd = pacerActive.withLock { active -> Bool in
            guard active else { return false }
            active = false
            return true
        }
        if shouldEnd {
            HTTPTransferPacer.shared.sessionEnded()
        }
    }

    func armKeyFrame() {
        keyFrameLock.withLock { pendingKeyFrame = true }
    }

    func armKeyFrameAfterDrop() {
        keyFrameLock.withLock {
            pendingKeyFrame = true
            keyFrameDropCount += 1
        }
    }

    func clearKeyFrameDropCount() {
        keyFrameLock.withLock { keyFrameDropCount = 0 }
    }

    func notifyFrameDropped() {
        let callback = keyFrameLock.withLock { _onFrameDropped }
        callback?()
    }

    private func updateCachedRttMs(_ rttMs: Double) {
        guard rttMs > 0 else { return }
        keyFrameLock.withLock { cachedRttMs = rttMs }
    }

    private func refreshCachedRttFromIOThread() {
        // Invoked from on_target_bitrate on io_thread.
        let rttMs: Double = packetizeLock.withLock {
            guard let activeRTC = self.packetizeRTC else { return 0.0 }
            var st = moonrtc_stats_t()
            moonrtc_get_stats(activeRTC, &st)
            return st.rtt_ms
        }
        updateCachedRttMs(rttMs)
    }

    func noteInboundActivity() {
        let now = DispatchTime.now().uptimeNanoseconds
        livenessLock.withLock { last in
            if now > last { last = now }
        }
    }

    private func handleKeyframeRequestFromC() {
        let nowNs = DispatchTime.now().uptimeNanoseconds
        // Read cachedRttMs under keyFrameLock.
        let callback: (() -> Void)? = keyFrameLock.withLock {
            let minIntervalNs = max(
                150_000_000,
                min(400_000_000, UInt64(max(0.0, cachedRttMs) * 1.5) * 1_000_000)
            )
            guard lastKeyframeRequestCallbackNs == 0 ||
                  nowNs &- lastKeyframeRequestCallbackNs >= minIntervalNs else { return nil }
            pendingKeyFrame = true
            lastKeyframeRequestCallbackNs = nowNs
            return _onKeyframeRequest
        }
        callback?()
    }

    @MainActor
    private func handleConnectedFromC() {
        guard !closed else { return }
        connected = true
        noteInboundActivity()
        keyFrameLock.withLock {
            pendingKeyFrame = true
        }
        if negotiationComplete {
            onConnected?()
        } else {
            pendingConnectedCallback = true
        }
    }

    @MainActor
    private func handleDisconnectedFromC() {
        guard !closed else { return }
        livenessTask?.cancel()
        livenessTask = nil
        connected = false
        pendingConnectedCallback = false
        onDisconnected?()
    }

    @MainActor
    private func handleDataChannelOpenFromC(_ label: String) {
        guard !closed else { return }
        noteInboundActivity()
        onDataChannelOpen?(label)
    }

    @MainActor
    private func handleDataChannelMessageFromC(_ data: Data) {
        guard !closed else { return }
        noteInboundActivity()
        onDataChannelMessage?(data)
    }

    @MainActor
    private func startLivenessWatchdog() {
        livenessTask?.cancel()
        let startedNs = DispatchTime.now().uptimeNanoseconds
        noteInboundActivity()
        var lastRtcpRR: UInt64 = 0
        var lastFeedback: UInt64 = 0
        var sawPeerRTCP = false

        livenessTask = Task { @MainActor [weak self] in
            while !Task.isCancelled {
                try? await Task.sleep(nanoseconds: Self.livenessPollIntervalNs)
                guard !Task.isCancelled, let self, !self.closed, let activeRTC = self.rtc else {
                    return
                }
                var st = moonrtc_stats_t()
                moonrtc_get_stats(activeRTC, &st)
                let nowNs = DispatchTime.now().uptimeNanoseconds

                if st.connected == 0 {
                    if !self.connected && nowNs >= startedNs && (nowNs - startedNs) >= Self.handshakeTimeoutNs {
                        self.handleDisconnectedFromC()
                        return
                    }
                    continue
                }

                let feedback = st.pli_count &+ st.fir_count &+ st.nack_count
                if st.rtcp_rr_received != lastRtcpRR || feedback != lastFeedback {
                    if st.rtcp_rr_received > 0 {
                        sawPeerRTCP = true
                    }
                    lastRtcpRR = st.rtcp_rr_received
                    lastFeedback = feedback
                    self.noteInboundActivity()
                    continue
                }

                let lastActivityNs = self.livenessLock.withLock { $0 }
                guard nowNs >= lastActivityNs else { continue }
                let silentNs = nowNs - lastActivityNs
                if sawPeerRTCP && silentNs >= Self.connectedInactivityTimeoutNs {
                    self.handleDisconnectedFromC()
                    return
                }
            }
        }
    }

    private func reserveInboundDCBudget(bytes: Int) -> Bool {
        inboundDCLock.withLock {
            let cost = max(bytes, 1)
            if pendingInboundDCItems + 1 > Self.maxPendingInboundDCItems ||
                pendingInboundDCBytes + cost > Self.maxPendingInboundDCBytes {
                return false
            }
            pendingInboundDCItems += 1
            pendingInboundDCBytes += cost
            return true
        }
    }

    private func releaseInboundDCBudget(bytes: Int) {
        inboundDCLock.withLock {
            let cost = max(bytes, 1)
            pendingInboundDCItems = max(0, pendingInboundDCItems - 1)
            pendingInboundDCBytes = max(0, pendingInboundDCBytes - cost)
        }
    }

    private static func callOfferAPI(
        offerSDP: String,
        hostIPs: [String],
        _ body: (UnsafePointer<CChar>, UnsafePointer<UnsafePointer<CChar>?>?, Int, UnsafeMutablePointer<CChar>, Int) -> Int32
    ) -> (rc: Int32, answerSDP: String) {
        var answerBuf = [CChar](repeating: 0, count: 16_384)
        let cStrings: [UnsafeMutablePointer<CChar>] = hostIPs.compactMap { strdup($0) }
        defer {
            for ptr in cStrings { free(ptr) }
        }
        let cConstPtrs: [UnsafePointer<CChar>?] = cStrings.map { UnsafePointer($0) }
        let rc: Int32 = offerSDP.withCString { offerPtr in
            cConstPtrs.withUnsafeBufferPointer { ipsBuf in
                body(offerPtr, ipsBuf.baseAddress, ipsBuf.count, &answerBuf, answerBuf.count)
            }
        }
        return (rc, rc == 0 ? String(cString: answerBuf) : "")
    }

    @MainActor
    func negotiateOffer(
        _ options: MediaTransportOfferOptions,
        onNegotiated: ((CaptureLimits) async throws -> Void)?
    ) async throws -> MediaTransportAnswerResult {
        guard !closed, let rtc else { throw MediaError("Session closed.") }
        guard !options.hostIPs.isEmpty else {
            throw MediaError("No host IP available for MoonRTC negotiation.")
        }

        let capMbps = min(max(options.maxBitrateMbps ?? 25, 1), 50)
        let capBps = capMbps * 1_000_000
        let fixedBps = options.fixedBenchmarkBitrateBps
        let initialBitrateBps = fixedBps ?? min(capBps, 4_000_000)

        let requestedRaw = (options.codec ?? "auto").trimmingCharacters(in: .whitespacesAndNewlines).uppercased()
        let preferredRaw = (options.preferredCodec ?? "H264").trimmingCharacters(in: .whitespacesAndNewlines).uppercased()
        let wantHEVC: Bool
        if requestedRaw == "H265" || requestedRaw == "HEVC" {
            wantHEVC = VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC)
        } else if requestedRaw == "AUTO" && (preferredRaw == "H265" || preferredRaw == "HEVC") {
            wantHEVC = VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC)
        } else {
            wantHEVC = false
        }

        moonrtc_set_preferred_codec(rtc, wantHEVC ? "H265" : "H264")
        moonrtc_set_tailscale_only(rtc, options.direct ? 0 : 1)
        if let fixedBps {
            moonrtc_set_bitrate_limits(rtc, UInt32(fixedBps), UInt32(fixedBps))
        } else {
            moonrtc_set_bitrate_limits(rtc, 300_000, UInt32(capBps))
        }

        var discoveredSrflx: String?
        if !options.stunServers.isEmpty {
            for stun in options.stunServers {
                var ipBuf = [CChar](repeating: 0, count: 64)
                var srflxPort: UInt16 = 0
                let stunRC = stun.host.withCString { hostPtr in
                    moonrtc_gather_srflx(rtc, hostPtr, stun.port, 1200, &ipBuf, ipBuf.count, &srflxPort)
                }
                if stunRC == 0, srflxPort > 0 {
                    let ipStr = String(cString: ipBuf)
                    if !ipStr.isEmpty {
                        discoveredSrflx = "\(ipStr):\(srflxPort)"
                        break
                    }
                }
            }
        }

        let (rc, answerSDP) = Self.callOfferAPI(offerSDP: options.sdp, hostIPs: options.hostIPs) { offerPtr, ips, count, buf, cap in
            moonrtc_handle_offer(rtc, offerPtr, ips, count, buf, cap)
        }
        guard rc == 0 else {
            throw MediaError("MoonRTC failed to negotiate SDP offer (rc=\(rc)).")
        }

        var stats = moonrtc_stats_t()
        moonrtc_get_stats(rtc, &stats)

        let negotiatedHEVC = (stats.negotiated_codec == MOONRTC_CODEC_H265)
        let resolvedProfile: CFString
        let limits: CaptureLimits
        let encName: String

        if negotiatedHEVC {
            resolvedProfile = kVTProfileLevel_HEVC_Main_AutoLevel
            encName = "VideoToolbox HEVC"
            let fmtpStr = withUnsafePointer(to: &stats.negotiated_fmtp) { ptr -> String in
                ptr.withMemoryRebound(to: CChar.self, capacity: 128) { cstr in
                    String(cString: cstr)
                }
            }
            limits = Self.resolveHEVCLimits(fmtp: fmtpStr, verifiedClientLevel: options.hevcLevel)
        } else {
            let profileID = withUnsafePointer(to: &stats.negotiated_profile_level_id) { ptr -> String in
                ptr.withMemoryRebound(to: CChar.self, capacity: 16) { cstr in
                    String(cString: cstr).lowercased()
                }
            }
            (resolvedProfile, limits) = Self.resolveH264ProfileAndLimits(profileID)
            encName = "VideoToolbox Low Latency"
        }

        bitrateLock.withLock {
            self.maxBitrateCapBps = capBps
            self.fixedBenchmarkBitrateBps = fixedBps
            self.targetBitrateBps = initialBitrateBps
            self.pendingBitrateBps = nil
        }
        encodeLock.withLock {
            self.isHEVC = negotiatedHEVC
            self.targetFps = max(1, options.fps)
            self.profileLevel = resolvedProfile
        }
        statsLock.withLock { stats in
            stats.encoderDisplayName = encName
        }
        keyFrameLock.withLock {
            self.pendingKeyFrame = true
        }

        try await onNegotiated?(limits)
        guard !closed else { throw MediaError("Session closed.") }

        negotiatedHostIPs = options.hostIPs
        if stats.audio_enabled != 0 {
            enableAudioPipeline()
        }

        negotiationComplete = true
        startLivenessWatchdog()
        let fireConnected = pendingConnectedCallback && connected
        pendingConnectedCallback = false
        if fireConnected {
            onConnected?()
        }

        return MediaTransportAnswerResult(sdp: answerSDP, captureLimits: limits, srflx: discoveredSrflx)
    }

    @MainActor
    func addRemoteCandidate(_ candidateSDP: String) -> Bool {
        guard !closed, let rtc, !candidateSDP.isEmpty else { return false }
        return candidateSDP.withCString { moonrtc_add_remote_candidate_sdp(rtc, $0) == 0 }
    }

    @MainActor
    func renegotiateAudio(offerSDP: String) async throws -> String? {
        guard !closed, negotiationComplete, let activeRTC = rtc, !negotiatedHostIPs.isEmpty else {
            return nil
        }

        let (rc, answerSDP) = Self.callOfferAPI(offerSDP: offerSDP, hostIPs: negotiatedHostIPs) { offerPtr, ips, count, buf, cap in
            moonrtc_renegotiate_offer(activeRTC, offerPtr, ips, count, buf, cap)
        }
        guard rc == 0 else {
            throw MediaError("MoonRTC failed to renegotiate audio offer (rc=\(rc)).")
        }

        var stats = moonrtc_stats_t()
        moonrtc_get_stats(activeRTC, &stats)
        if stats.audio_enabled != 0 {
            enableAudioPipeline()
        } else {
            disableAudioPipeline()
        }

        return answerSDP
    }

    @MainActor
    func updateStream(maxBitrateMbps: Int?, updateBitrate: Bool, fps: Int?) -> Bool {
        guard !closed, negotiationComplete else { return false }
        let activeRTC = rtc
        if let fps, fps > 0 {
            encodeLock.withLock {
                targetFps = fps
            }
        }
        var shouldUpdateLimits = false
        var newCapBps = 0
        bitrateLock.withLock {
            if updateBitrate {
                let capMbps = min(max(maxBitrateMbps ?? 25, 1), 50)
                newCapBps = capMbps * 1_000_000
                maxBitrateCapBps = newCapBps
                let currentEffectiveBps = pendingBitrateBps ?? targetBitrateBps
                if currentEffectiveBps > newCapBps {
                    targetBitrateBps = newCapBps
                    pendingBitrateBps = newCapBps
                } else if targetBitrateBps > newCapBps {
                    targetBitrateBps = newCapBps
                }
                if fixedBenchmarkBitrateBps == nil {
                    shouldUpdateLimits = true
                }
            }
        }
        if shouldUpdateLimits, let activeRTC {
            moonrtc_set_bitrate_limits(activeRTC, 300_000, UInt32(newCapBps))
        }
        return true
    }

    @MainActor
    @discardableResult
    func sendDataChannelText(_ text: String) -> Bool {
        guard !closed, let activeRTC = rtc else { return false }
        let utf8 = Array(text.utf8)
        if utf8.isEmpty {
            return moonrtc_send_datachannel(activeRTC, "", 0) == 0
        }
        return utf8.withUnsafeBufferPointer { buf in
            buf.baseAddress!.withMemoryRebound(to: CChar.self, capacity: buf.count) { cptr in
                moonrtc_send_datachannel(activeRTC, cptr, buf.count) == 0
            }
        }
    }

    private func encoderSnapshot() -> (width: Int, height: Int, frames: Int, fps: Double, totalEncodeSec: Double, avgEncodeMs: Double, name: String) {
        statsLock.withLock { st in
            let elapsedSec = st.lastFrameUptimeNs > st.firstFrameUptimeNs
                ? Double(st.lastFrameUptimeNs - st.firstFrameUptimeNs) / 1_000_000_000.0
                : 0.0
            let avgFps = elapsedSec > 0.05 ? Double(st.framesEncoded) / elapsedSec : 0.0
            let totalEncodeSec = Double(st.totalEncodeNs) / 1_000_000_000.0
            let avgEncodeMs = st.framesEncoded > 0
                ? (Double(st.totalEncodeNs) / 1_000_000.0) / Double(st.framesEncoded)
                : 0.0
            return (st.width, st.height, st.framesEncoded, avgFps, totalEncodeSec, avgEncodeMs, st.encoderDisplayName)
        }
    }

    @MainActor
    func snapshot() async -> MediaTransportSessionSnapshot {
        guard !closed, let rtc else {
            return MediaTransportSessionSnapshot(
                connectionState: "closed",
                iceState: "closed",
                encoder: nil,
                width: nil,
                height: nil,
                framesEncoded: nil,
                fps: nil
            )
        }
        var st = moonrtc_stats_t()
        moonrtc_get_stats(rtc, &st)
        updateCachedRttMs(st.rtt_ms)
        let encSnap = encoderSnapshot()
        return MediaTransportSessionSnapshot(
            connectionState: st.connected != 0 ? "connected" : "connecting",
            iceState: st.ice_connected != 0 ? "connected" : "checking",
            encoder: encSnap.name,
            width: encSnap.width > 0 ? encSnap.width : nil,
            height: encSnap.height > 0 ? encSnap.height : nil,
            framesEncoded: encSnap.frames,
            fps: encSnap.fps
        )
    }

    @MainActor
    func stats(includeExtended: Bool) async -> [String: Any] {
        guard !closed, let rtc else { return [:] }
        var st = moonrtc_stats_t()
        moonrtc_get_stats(rtc, &st)
        updateCachedRttMs(st.rtt_ms)
        let encSnap = encoderSnapshot()
        let currentTargetBps = bitrateLock.withLock { targetBitrateBps }

        var result: [String: Any] = [
            "encoderImplementation": encSnap.name,
            "powerEfficientEncoder": true,
            "framesPerSecond": encSnap.fps,
            "frameWidth": encSnap.width,
            "frameHeight": encSnap.height,
            "framesEncoded": encSnap.frames,
            "totalEncodeTime": encSnap.totalEncodeSec,
            "avgEncodeMs": encSnap.avgEncodeMs,
            "qualityLimitationReason": "none"
        ]
        if includeExtended {
            result["framesSent"] = Int(st.frames_sent)
            result["keyFramesEncoded"] = Int(st.keyframes_sent)
            result["packetsSent"] = Int(st.packets_sent)
            result["bytesSent"] = Int(st.bytes_sent)
            result["pliCount"] = Int(st.pli_count)
            result["nackCount"] = Int(st.nack_count)
            result["retransmittedPacketsSent"] = Int(st.retransmitted_packets_sent)
            result["retransmittedBytesSent"] = Int(st.retransmitted_bytes_sent)
            result["currentRoundTripTime"] = st.rtt_ms / 1000.0
            result["availableOutgoingBitrate"] = Double(st.available_outgoing_bitrate_bps)
            result["targetBitrate"] = Int(st.target_bitrate_bps > 0 ? st.target_bitrate_bps : UInt32(currentTargetBps))
            if st.audio_enabled != 0 || st.audio_packets_sent > 0 {
                result["audioPacketsSent"] = Int(st.audio_packets_sent)
                result["audioBytesSent"] = Int(st.audio_bytes_sent)
            }
        }
        return result
    }

    @MainActor
    func close() {
        guard !closed else { return }
        closed = true
        livenessTask?.cancel()
        livenessTask = nil
        endPacerSessionIfNeeded()
        connected = false
        pendingConnectedCallback = false
        disableAudioPipeline()

        audioLock.withLock {
            audioRTC = nil
        }
        let encoderToInvalidate: OwnedVTEncoder? = encodeLock.withLock {
            isClosed = true
            let enc = vtEncoder
            vtEncoder = nil
            return enc
        }
        encoderToInvalidate?.invalidateAndRelease()
        packetizeLock.withLock {
            packetizeRTC = nil
        }
        let activeRTC = rtc
        rtc = nil
        callbackBox?.detach()
        keyFrameLock.withLock {
            _onFrameDropped = nil
            _onKeyframeRequest = nil
        }
        if let activeRTC {
            moonrtc_destroy(activeRTC)
        }
        if let ptr = callbackBoxPtr {
            callbackBoxPtr = nil
            callbackBox = nil
            ptr.release()
        }
    }
}
