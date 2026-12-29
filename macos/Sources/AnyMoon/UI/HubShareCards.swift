import AppKit
import CoreImage.CIFilterBuiltins
import QuartzCore

// MARK: - QR Code Generator

enum QRCodeImage {
    private static let context = CIContext()

    static func make(from string: String) -> NSImage? {
        let filter = CIFilter.qrCodeGenerator()
        filter.message = string.data(using: .utf8)!
        filter.correctionLevel = "L"
        guard let output = filter.outputImage else { return nil }
        let extent = output.extent.integral
        let n = Int(extent.width)
        guard n >= 21, n == Int(extent.height) else { return nil }

        // Render 1-pixel-per-module bitmap (top-down RGBA8) to read module matrix.
        var pixels = [UInt8](repeating: 255, count: n * n * 4)
        context.render(
            output,
            toBitmap: &pixels,
            rowBytes: n * 4,
            bounds: extent,
            format: .RGBA8,
            colorSpace: CGColorSpaceCreateDeviceRGB()
        )

        // Crop CoreImage's outer quiet zone to the active QR module bounds.
        var minX = n, maxX = -1, minY = n, maxY = -1
        for y in 0..<n {
            for x in 0..<n where pixels[(y * n + x) * 4] < 128 {
                if x < minX { minX = x }
                if x > maxX { maxX = x }
                if y < minY { minY = y }
                if y > maxY { maxY = y }
            }
        }
        let q = maxX - minX + 1
        guard q >= 21, q == (maxY - minY + 1) else { return nil }

        let canvasSize: CGFloat = 352 // 4x of 88pt
        let m = canvasSize / CGFloat(q)
        guard let cgCtx = CGContext(
            data: nil,
            width: Int(canvasSize),
            height: Int(canvasSize),
            bitsPerComponent: 8,
            bytesPerRow: 0,
            space: CGColorSpaceCreateDeviceRGB(),
            bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
        ) else { return nil }

        cgCtx.setAllowsAntialiasing(true)
        cgCtx.setShouldAntialias(true)
        let fg = CGColor(srgbRed: 0.11, green: 0.11, blue: 0.13, alpha: 1.0)
        cgCtx.setFillColor(fg)
        cgCtx.setStrokeColor(fg)

        // CIContext.render writes top-down (y=0 is top row).
        // After cropping to [minX...maxX, minY...maxY], the three 7x7 finder patterns
        // sit at top-left (0,0), top-right (q-7,0), and bottom-left (0,q-7).
        func isFinder(_ x: Int, _ y: Int) -> Bool {
            (x < 7 && y < 7) || (x >= q - 7 && y < 7) || (x < 7 && y >= q - 7)
        }

        // Draw non-finder modules cleanly (CGContext is bottom-up, so flip Y).
        let overlap: CGFloat = 0.25
        for y in 0..<q {
            for x in 0..<q {
                if isFinder(x, y) { continue }
                let sx = minX + x
                let sy = minY + y
                if pixels[(sy * n + sx) * 4] < 128 {
                    let rect = CGRect(
                        x: CGFloat(x) * m - overlap * 0.5,
                        y: CGFloat(q - 1 - y) * m - overlap * 0.5,
                        width: m + overlap,
                        height: m + overlap
                    )
                    cgCtx.fill(rect)
                }
            }
        }

        // Draw the three 7x7 finder patterns with only the outer-facing corner rounded
        // (the other three corners stay sharp so the QR feels crisp and architectural).
        enum OuterCorner { case topLeft, topRight, bottomLeft }
        func oneCornerPath(_ r: CGRect, corner: OuterCorner, radius: CGFloat) -> CGPath {
            let p = CGMutablePath()
            let tl: CGFloat = corner == .topLeft ? radius : 0
            let tr: CGFloat = corner == .topRight ? radius : 0
            let bl: CGFloat = corner == .bottomLeft ? radius : 0
            p.move(to: CGPoint(x: r.minX + tl, y: r.maxY))
            p.addArc(tangent1End: CGPoint(x: r.maxX, y: r.maxY), tangent2End: CGPoint(x: r.maxX, y: r.minY), radius: tr)
            p.addArc(tangent1End: CGPoint(x: r.maxX, y: r.minY), tangent2End: CGPoint(x: r.minX, y: r.minY), radius: 0)
            p.addArc(tangent1End: CGPoint(x: r.minX, y: r.minY), tangent2End: CGPoint(x: r.minX, y: r.maxY), radius: bl)
            p.addArc(tangent1End: CGPoint(x: r.minX, y: r.maxY), tangent2End: CGPoint(x: r.maxX, y: r.maxY), radius: tl)
            p.closeSubpath()
            return p
        }

        let finders: [(Int, Int, OuterCorner)] = [
            (0, 0, .topLeft),
            (q - 7, 0, .topRight),
            (0, q - 7, .bottomLeft),
        ]
        cgCtx.setLineJoin(.miter)
        for (fx, fy, corner) in finders {
            let bx = CGFloat(fx) * m
            let by = CGFloat(q - fy - 7) * m
            let ringRect = CGRect(x: bx + 0.5 * m, y: by + 0.5 * m, width: 6 * m, height: 6 * m)
            cgCtx.setLineWidth(m)
            cgCtx.addPath(oneCornerPath(ringRect, corner: corner, radius: 2.0 * m))
            cgCtx.strokePath()

            let coreRect = CGRect(x: bx + 2 * m, y: by + 2 * m, width: 3 * m, height: 3 * m)
            cgCtx.addPath(oneCornerPath(coreRect, corner: corner, radius: 1.0 * m))
            cgCtx.fillPath()
        }

        guard let cg = cgCtx.makeImage() else { return nil }
        return NSImage(cgImage: cg, size: NSSize(width: canvasSize, height: canvasSize))
    }

    @MainActor
    static func makeCrispView(image: NSImage? = nil) -> NSView {
        let view = NSView()
        view.wantsLayer = true
        view.translatesAutoresizingMaskIntoConstraints = false
        view.layer?.magnificationFilter = .linear
        view.layer?.minificationFilter = .trilinear
        view.layer?.contentsGravity = .resizeAspect
        setCrispImage(image, on: view)
        return view
    }

    @MainActor
    static func setCrispImage(_ image: NSImage?, on view: NSView) {
        view.layer?.contents = image?.cgImage(forProposedRect: nil, context: nil, hints: nil)
    }
}

@MainActor
private struct QRCodeBadge {
    static let badgeSize: CGFloat = 88

    let view = ThemedView()
    private let qrView = QRCodeImage.makeCrispView()
    private var currentURL: String?

    init() {
        view.pinSize(width: Self.badgeSize, height: Self.badgeSize)
        view.layer?.cornerRadius = 8
        view.layer?.cornerCurve = .continuous
        view.addSubview(qrView)
        qrView.pinCenter(in: view)
        let qrWidth = qrView.widthAnchor.constraint(equalToConstant: Self.badgeSize)
        let qrHeight = qrView.heightAnchor.constraint(equalToConstant: Self.badgeSize)
        NSLayoutConstraint.activate([qrWidth, qrHeight])
        view.onAppearance = { container, dark in
            container.layer?.backgroundColor = dark ? NSColor.white.cgColor : nil
            let size: CGFloat = dark ? (Self.badgeSize - 8) : Self.badgeSize
            qrWidth.constant = size
            qrHeight.constant = size
        }
    }

    mutating func update(url: String?) {
        if let url {
            if url != currentURL {
                currentURL = url
                let image = QRCodeImage.make(from: url)
                QRCodeImage.setCrispImage(image, on: qrView)
                view.isHidden = (image == nil)
            }
        } else {
            currentURL = nil
            QRCodeImage.setCrispImage(nil, on: qrView)
            view.isHidden = true
        }
    }
}

@MainActor
private func configureShareCopyButton(_ button: ModernButton, copied: Bool, lang: AppLanguage) {
    button.variant = copied ? .success : .primary
    button.setStableWidth(
        forTitles: [lang.t("share.copyLink"), lang.t("share.copied")],
        leadingSymbols: ["link", "checkmark"]
    )
    button.configure(
        title: copied ? lang.t("share.copied") : lang.t("share.copyLink"),
        leadingSymbol: copied ? "checkmark" : "link"
    )
}

@MainActor
func configureAICopyButton(_ button: ModernButton, copied: Bool, lang: AppLanguage) {
    button.variant = copied ? .success : .secondary
    button.configure(
        title: copied ? lang.t("ai.copied") : lang.t("ai.copy"),
        leadingSymbol: copied ? "checkmark" : "doc.on.doc"
    )
}

// MARK: - Port Editor Popover

final class PortEditorViewController: NSViewController {
    private let initialPort: UInt16
    private let onApplyPort: (UInt16) async -> String?
    private let onDismiss: () -> Void

    private let titleLabel = HubTheme.makeLabel("", size: 12.5, weight: .semibold)
    private let textField = NSTextField()
    private let applyButton = ModernButton(variant: .primary, compact: true)
    private let footnoteLabel = HubTheme.makeLabel("", size: 11, color: .secondaryLabelColor, singleLine: false)
    private var isApplying = false
    private var applyTask: Task<Void, Never>?

    init(
        initialPort: UInt16,
        onApplyPort: @escaping (UInt16) async -> String?,
        onDismiss: @escaping () -> Void
    ) {
        self.initialPort = initialPort
        self.onApplyPort = onApplyPort
        self.onDismiss = onDismiss
        super.init(nibName: nil, bundle: nil)
    }

    required convenience init?(coder: NSCoder) { fatalError() }

    override func loadView() {
        let lang = AppLanguage.shared
        let container = NSView()
        container.translatesAutoresizingMaskIntoConstraints = false

        titleLabel.stringValue = lang.t("direct.portTitle")

        textField.translatesAutoresizingMaskIntoConstraints = false
        textField.bezelStyle = .roundedBezel
        textField.font = NSFont.monospacedSystemFont(ofSize: 12.5, weight: .regular)
        textField.placeholderString = "7444"
        textField.stringValue = String(initialPort)
        textField.target = self
        textField.action = #selector(submitDraftAction(_:))
        (textField.cell as? NSTextFieldCell)?.sendsActionOnEndEditing = false
        textField.pinSize(width: 96)

        applyButton.configure(title: lang.t("direct.portApply"))
        applyButton.onClick = { [weak self] in self?.submitDraft() }

        let inputRow = HubTheme.makeStack([textField, applyButton], orientation: .horizontal, alignment: .centerY, spacing: 8)
        footnoteLabel.stringValue = lang.t("direct.portHint")
        footnoteLabel.preferredMaxLayoutWidth = 196

        let stack = HubTheme.makeStack([titleLabel, inputRow, footnoteLabel], orientation: .vertical, alignment: .leading, spacing: 10)
        container.addSubview(stack)
        container.pinSize(width: 224)
        stack.pinEdges(to: container, inset: 14)

        self.view = container
    }

    override func viewWillDisappear() {
        super.viewWillDisappear()
        applyTask?.cancel()
        applyTask = nil
    }

    func setError(_ message: String?) {
        if let message {
            footnoteLabel.stringValue = message
            footnoteLabel.textColor = .systemOrange
        } else {
            footnoteLabel.stringValue = AppLanguage.shared.t("direct.portHint")
            footnoteLabel.textColor = .secondaryLabelColor
        }
    }

    @objc private func submitDraftAction(_ sender: Any?) {
        submitDraft()
    }

    private func submitDraft() {
        guard !isApplying else { return }
        let lang = AppLanguage.shared
        let trimmed = textField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
        guard let num = Int(trimmed), (1024...65535).contains(num),
              num != Int(TSAccess.localPort), num != TSAccess.remotePort else {
            setError(lang.t("direct.portInvalid"))
            return
        }
        isApplying = true
        applyButton.isEnabled = false
        applyTask?.cancel()
        applyTask = Task { @MainActor [weak self] in
            guard let self else { return }
            defer {
                self.isApplying = false
                self.applyButton.isEnabled = true
                self.applyTask = nil
            }
            let err = await self.onApplyPort(UInt16(num))
            guard !Task.isCancelled, self.isViewLoaded, self.view.window != nil else { return }
            if let err {
                self.setError(err)
            } else {
                self.setError(nil)
                self.onDismiss()
            }
        }
    }
}

// MARK: - Tailscale Share Card

@MainActor
final class TailscaleShareCard {
    let view = NSView()
    var onCopyLink: (() -> Void)? {
        get { copyButton.onClick }
        set { copyButton.onClick = newValue }
    }
    var onCopyErrorForAI: (() -> Void)? {
        get { aiCopyButton.onClick }
        set { aiCopyButton.onClick = newValue }
    }

    private let deviceNameLabel = HubTheme.makeLabel("", size: 15, weight: .semibold)
    private let subtitleLabel = HubTheme.makeLabel("", size: 12.5, color: .secondaryLabelColor)
    private let consoleButton = ModernButton(variant: .secondary, compact: true, title: AppLanguage.shared.t("tailscale.openConsole"))
    private let aiCopyButton = ModernButton(variant: .secondary, compact: true, title: AppLanguage.shared.t("ai.copy"))
    private let copyButton = ModernButton(variant: .primary, compact: false)
    private var qrBadge = QRCodeBadge()

    init() {
        let iconBadge = IconBadge(
            size: 40,
            cornerRadius: 11,
            symbol: HostController.localDeviceType == "desktop" ? "desktopcomputer" : "laptopcomputer",
            symbolSize: 18,
            symbolWeight: .medium,
            tone: .accent
        )
        view.translatesAutoresizingMaskIntoConstraints = false
        deviceNameLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        subtitleLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)

        let titleStack = HubTheme.makeStack([deviceNameLabel, subtitleLabel], orientation: .vertical, alignment: .leading, spacing: 2)
        let headerRow = HubTheme.makeStack([iconBadge.view, titleStack], orientation: .horizontal, alignment: .centerY, spacing: 12)

        consoleButton.onClick = {
            if let url = URL(string: "https://login.tailscale.com/admin/dns") {
                NSWorkspace.shared.open(url)
            }
        }
        aiCopyButton.isHidden = true

        let leftStack = HubTheme.makeStack([headerRow, consoleButton, aiCopyButton, copyButton], orientation: .vertical, alignment: .leading, spacing: 12)
        let spacer = HubTheme.makeSpacer(minWidth: 8, priority: .init(1))
        let mainRow = HubTheme.makeStack([leftStack, spacer, qrBadge.view], orientation: .horizontal, alignment: .centerY, spacing: 14)
        view.addSubview(mainRow)
        mainRow.pinEdges(to: view)
    }

    func update(state: HubState, lang: AppLanguage) {
        let httpsRequired = state.networkError?.contains("login.tailscale.com/admin/dns") == true
        let showAI = state.networkError.map { !AITroubleshoot.isSimpleTailscalePrerequisite($0) } ?? false

        deviceNameLabel.stringValue = state.deviceName
        if let error = state.networkError {
            subtitleLabel.stringValue = httpsRequired
                ? lang.t("tailscale.httpsRequired")
                : (showAI ? lang.t("ai.tailscaleFailed") : error)
            subtitleLabel.textColor = .systemOrange
        } else if state.remoteURL != nil {
            subtitleLabel.stringValue = lang.t("share.scanOrCopy")
            subtitleLabel.textColor = .secondaryLabelColor
        } else {
            subtitleLabel.stringValue = lang.t("share.connecting")
            subtitleLabel.textColor = .secondaryLabelColor
        }

        consoleButton.isHidden = !httpsRequired
        if httpsRequired {
            consoleButton.configure(title: lang.t("tailscale.openConsole"), leadingSymbol: "arrow.up.right")
        }

        aiCopyButton.isHidden = !showAI
        if showAI {
            configureAICopyButton(aiCopyButton, copied: state.aiCopiedTarget == .tailscale, lang: lang)
        }

        let hasURL = state.remoteURL != nil
        copyButton.isHidden = !hasURL
        if hasURL {
            configureShareCopyButton(copyButton, copied: state.copied, lang: lang)
        }
        qrBadge.update(url: state.remoteURL)
    }
}

// MARK: - Direct Share Card

@MainActor
final class DirectShareCard: NSObject {
    let view = NSView()
    var onToggleEnabled: ((Bool) -> Void)?
    var onSelectAddress: ((String) -> Void)?
    var onCopyLink: (() -> Void)?
    var onRotateToken: (() -> Void)?
    var onSetPort: ((UInt16) async -> String?)?
    var onCopyErrorForAI: (() -> Void)? {
        get { aiCopyButton.onClick }
        set { aiCopyButton.onClick = newValue }
    }

    private let iconBadge = IconBadge(
        size: 40,
        cornerRadius: 11,
        symbol: "network",
        symbolSize: 18,
        symbolWeight: .medium,
        tone: .accent
    )
    private let titleLabel = HubTheme.makeLabel("", size: 15, weight: .semibold)
    let portPill = HubActionControl()
    private let portLabel = HubTheme.makeLabel("", size: 11, weight: .medium, monospaced: true, color: .secondaryLabelColor)
    private let subtitleLabel = HubTheme.makeLabel("", size: 12.5, color: .secondaryLabelColor)
    private let enableSwitch = NSSwitch()

    private let expandedStack = HubTheme.makeStack(orientation: .vertical, alignment: .width, spacing: 16)
    private let noInterfaceLabel = HubTheme.makeLabel("", size: 12, color: .secondaryLabelColor)
    private let interfacePicker = HubActionControl()
    private let interfaceLabel = HubTheme.makeLabel("", size: 12.5, weight: .medium, monospaced: true)
    private let interfaceChevron = HubTheme.makeSymbolView("chevron.up.down", size: 10, weight: .semibold, tint: .secondaryLabelColor)
    private let copyButton = ModernButton(variant: .primary, compact: false)
    private let rotateButton = ModernButton(variant: .icon, compact: false, leadingSymbol: "arrow.clockwise")
    private let aiCopyButton = ModernButton(variant: .secondary, compact: true, title: AppLanguage.shared.t("ai.copy"))
    private let aiRow = HubTheme.makeStack(orientation: .horizontal, alignment: .centerY, spacing: 8)
    private var qrBadge = QRCodeBadge()

    private var currentInterfaces: [DirectNetworkInterface] = []
    private var selectedInterfaceAddress: String?
    private var currentPort: UInt16 = DirectNetworkConfig.defaultPort
    private var portPopover: NSPopover?

    override init() {
        super.init()
        view.translatesAutoresizingMaskIntoConstraints = false

        portPill.wantsLayer = true
        portPill.translatesAutoresizingMaskIntoConstraints = false
        portPill.isPill = true
        portPill.tracksHover = true
        portPill.customAccessibilityLabel = AppLanguage.shared.t("direct.portTitle")
        portLabel.setContentCompressionResistancePriority(.required, for: .horizontal)
        portPill.addSubview(portLabel)
        portLabel.pinEdges(to: portPill, horizontal: 7, vertical: 2)
        portPill.hoverLabel = portLabel
        portPill.hoverFill = (.labelColor, 0.06, 0.11)
        portPill.onClick = { [weak self] in self?.togglePortPopover() }

        let titleRow = HubTheme.makeStack([titleLabel, portPill], orientation: .horizontal, alignment: .centerY, spacing: 6)
        subtitleLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)

        let headerTextStack = HubTheme.makeStack([titleRow, subtitleLabel], orientation: .vertical, alignment: .leading, spacing: 2)

        enableSwitch.controlSize = .small
        enableSwitch.translatesAutoresizingMaskIntoConstraints = false
        enableSwitch.target = self
        enableSwitch.action = #selector(switchToggled(_:))

        let topRow = HubTheme.makeStack([iconBadge.view, headerTextStack, HubTheme.makeSpacer(minWidth: 8), enableSwitch], orientation: .horizontal, alignment: .centerY, spacing: 12)

        interfacePicker.wantsLayer = true
        interfacePicker.translatesAutoresizingMaskIntoConstraints = false
        interfacePicker.tracksHover = true
        interfacePicker.customAccessibilityRole = .popUpButton
        interfacePicker.layer?.cornerRadius = 8
        interfacePicker.layer?.cornerCurve = .continuous
        interfacePicker.layer?.borderWidth = 1
        interfacePicker.focusRingCornerRadius = 8
        interfaceLabel.font = NSFont.monospacedDigitSystemFont(ofSize: 12.5, weight: .medium)
        interfaceLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        interfaceChevron.setContentHuggingPriority(.required, for: .horizontal)
        let pickerStack = HubTheme.makeStack(
            [interfaceLabel, HubTheme.makeSpacer(minWidth: 8, priority: .init(1)), interfaceChevron],
            orientation: .horizontal,
            alignment: .centerY,
            spacing: 6
        )
        interfacePicker.addSubview(pickerStack)
        pickerStack.pinEdges(to: interfacePicker, horizontal: 10, vertical: 0)
        interfacePicker.heightAnchor.constraint(equalToConstant: 34).isActive = true
        interfacePicker.widthAnchor.constraint(lessThanOrEqualToConstant: 230).isActive = true
        interfacePicker.onAppearance = { ctrl, dark, hovering in
            guard let layer = ctrl.layer else { return }
            if dark {
                layer.backgroundColor = NSColor.white.withAlphaComponent(hovering ? 0.11 : 0.07).cgColor
                layer.borderColor = NSColor.white.withAlphaComponent(hovering ? 0.22 : 0.14).cgColor
            } else {
                let base = NSColor.controlBackgroundColor
                let bg = hovering ? (base.blended(withFraction: 0.05, of: .labelColor) ?? base) : base
                layer.backgroundColor = bg.cgColor
                layer.borderColor = NSColor.labelColor.withAlphaComponent(hovering ? 0.18 : 0.11).cgColor
            }
            layer.shadowColor = NSColor.black.withAlphaComponent(0.04).cgColor
            layer.shadowRadius = 2
            layer.shadowOffset = CGSize(width: 0, height: -1)
            layer.shadowOpacity = 1
        }
        interfacePicker.onClick = { [weak self] in self?.showInterfaceMenu() }

        copyButton.onClick = { [weak self] in self?.onCopyLink?() }
        copyButton.setContentHuggingPriority(.defaultLow, for: .horizontal)
        rotateButton.customAccessibilityLabel = AppLanguage.shared.t("direct.rotateHelp")
        rotateButton.setContentHuggingPriority(.required, for: .horizontal)
        rotateButton.onClick = { [weak self] in self?.onRotateToken?() }

        let buttonRow = HubTheme.makeStack([copyButton, rotateButton], orientation: .horizontal, alignment: .centerY, spacing: 8)
        let leftControls = HubTheme.makeStack([noInterfaceLabel, interfacePicker, buttonRow], orientation: .vertical, alignment: .width, spacing: 12)
        leftControls.setContentHuggingPriority(.defaultHigh, for: .horizontal)
        let bodyRow = HubTheme.makeStack([leftControls, HubTheme.makeSpacer(minWidth: 8, priority: .init(1)), qrBadge.view], orientation: .horizontal, alignment: .centerY, spacing: 14)

        expandedStack.addArrangedSubview(HubTheme.makeDivider(alpha: 0.45))
        expandedStack.addArrangedSubview(bodyRow)

        aiRow.addArrangedSubview(aiCopyButton)
        aiRow.addArrangedSubview(HubTheme.makeSpacer(priority: .init(1)))
        aiRow.isHidden = true

        let rootStack = HubTheme.makeStack([topRow, aiRow, expandedStack], orientation: .vertical, alignment: .width, spacing: 12)
        view.addSubview(rootStack)
        rootStack.pinEdges(to: view)
    }

    func update(state: HubState, lang: AppLanguage) {
        titleLabel.stringValue = lang.t("direct.title")
        currentPort = state.directPort
        portLabel.stringValue = ":\(state.directPort)"
        portPill.customAccessibilityLabel = "\(lang.t("direct.portTitle")) :\(state.directPort)"
        portPill.toolTip = lang.t("direct.portTooltip")
        portPill.isHidden = !state.directEnabled
        iconBadge.configure(symbol: "network", tone: state.directEnabled ? .accent : .muted)

        if state.directError != nil {
            subtitleLabel.stringValue = lang.t("ai.directFailed")
            subtitleLabel.textColor = .systemOrange
            aiRow.isHidden = false
            configureAICopyButton(aiCopyButton, copied: state.aiCopiedTarget == .direct, lang: lang)
        } else {
            aiRow.isHidden = true
            if state.directEnabled {
                subtitleLabel.stringValue = lang.t("direct.active")
                subtitleLabel.textColor = .secondaryLabelColor
            } else {
                subtitleLabel.stringValue = lang.t("direct.inactive")
                subtitleLabel.textColor = .secondaryLabelColor
            }
        }

        enableSwitch.state = state.directEnabled ? .on : .off
        expandedStack.isHidden = !state.directEnabled

        if !state.directEnabled {
            portPopover?.close()
            return
        }

        currentInterfaces = state.directInterfaces
        if state.directInterfaces.isEmpty {
            noInterfaceLabel.stringValue = lang.t("direct.noInterface")
            noInterfaceLabel.isHidden = false
            interfacePicker.isHidden = true
            selectedInterfaceAddress = nil
        } else {
            noInterfaceLabel.isHidden = true
            interfacePicker.isHidden = false
            let selected = state.directInterfaces.first(where: { $0.address == state.selectedDirectAddress })
                ?? state.directInterfaces[0]
            selectedInterfaceAddress = selected.address
            interfaceLabel.stringValue = selected.label
            interfacePicker.customAccessibilityLabel = selected.label
            interfaceChevron.isHidden = state.directInterfaces.count <= 1
        }

        let shareURL = state.directShareURL
        configureShareCopyButton(copyButton, copied: state.directCopied, lang: lang)
        copyButton.isEnabled = (shareURL != nil)
        let rotateHelp = lang.t("direct.rotateHelp")
        rotateButton.toolTip = rotateHelp
        rotateButton.customAccessibilityLabel = rotateHelp
        qrBadge.update(url: shareURL)
    }

    @objc private func switchToggled(_ sender: NSSwitch) {
        onToggleEnabled?(sender.state == .on)
    }

    private func showInterfaceMenu() {
        guard !currentInterfaces.isEmpty else { return }
        let menu = NSMenu()
        for iface in currentInterfaces {
            let item = NSMenuItem(title: iface.label, action: #selector(interfaceSelected(_:)), keyEquivalent: "")
            item.target = self
            item.representedObject = iface.address
            item.state = (iface.address == selectedInterfaceAddress) ? .on : .off
            menu.addItem(item)
        }
        menu.popUp(positioning: nil, at: NSPoint(x: 0, y: interfacePicker.bounds.maxY + 4), in: interfacePicker)
    }

    @objc private func interfaceSelected(_ sender: NSMenuItem) {
        guard let address = sender.representedObject as? String else { return }
        onSelectAddress?(address)
    }

    func togglePortPopover() {
        if let popover = portPopover, popover.isShown {
            popover.close()
            return
        }
        let popover = NSPopover()
        popover.behavior = .transient
        popover.contentViewController = PortEditorViewController(
            initialPort: currentPort,
            onApplyPort: { [weak self] port in
                guard let self, let handler = self.onSetPort else { return nil }
                return await handler(port)
            },
            onDismiss: { [weak popover] in popover?.close() }
        )
        popover.show(relativeTo: portPill.bounds, of: portPill, preferredEdge: .maxY)
        portPopover = popover
    }
}

// MARK: - WAN Settings Popover

@MainActor
final class WanSettingsPopoverController: NSViewController {
    private let initialDisplayName: String
    private let initialServerURL: String
    private let initialPin: String
    private let recordingsDir: String
    private let onSaveDisplayName: (String) -> Void
    private let onSavePin: (String) -> Void
    private let onSaveServer: (String) -> Void
    private let onResetServer: () -> Void
    private let onOpenRecordings: () -> Void

    private let displayNameField = NSTextField()
    private let pinField = NSTextField()
    private let serverField = NSTextField()
    private let themeControl = NSSegmentedControl(labels: ["Light", "Dark", "System"], trackingMode: .selectOne, target: nil, action: nil)
    private let feedbackLabel = HubTheme.makeLabel("", size: 11.5, color: .systemGreen, singleLine: false)

    init(
        displayName: String,
        serverURL: String,
        pin: String,
        recordingsDir: String,
        onSaveDisplayName: @escaping (String) -> Void,
        onSavePin: @escaping (String) -> Void,
        onSaveServer: @escaping (String) -> Void,
        onResetServer: @escaping () -> Void,
        onOpenRecordings: @escaping () -> Void
    ) {
        self.initialDisplayName = displayName
        self.initialServerURL = serverURL
        self.initialPin = pin
        self.recordingsDir = recordingsDir
        self.onSaveDisplayName = onSaveDisplayName
        self.onSavePin = onSavePin
        self.onSaveServer = onSaveServer
        self.onResetServer = onResetServer
        self.onOpenRecordings = onOpenRecordings
        super.init(nibName: nil, bundle: nil)
    }

    required convenience init?(coder: NSCoder) { fatalError() }

    override func loadView() {
        let container = NSView()
        container.translatesAutoresizingMaskIntoConstraints = false

        let nameTitle = HubTheme.makeLabel("Display Name (shown to remote viewers)", size: 11.5, weight: .semibold)
        displayNameField.translatesAutoresizingMaskIntoConstraints = false
        displayNameField.bezelStyle = .roundedBezel
        displayNameField.stringValue = initialDisplayName
        let saveNameBtn = ModernButton(variant: .primary, compact: true, title: "Save")
        saveNameBtn.onClick = { [weak self] in
            guard let self else { return }
            let val = self.displayNameField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
            self.onSaveDisplayName(val)
            let shown = val.isEmpty ? NSUserName() : val
            self.showFeedback("Saved display name: \(shown)")
        }
        let nameRow = HubTheme.makeStack([displayNameField, saveNameBtn], orientation: .horizontal, alignment: .centerY, spacing: 6)

        let pinTitle = HubTheme.makeLabel("Access Password / PIN", size: 11.5, weight: .semibold)
        pinField.translatesAutoresizingMaskIntoConstraints = false
        pinField.bezelStyle = .roundedBezel
        pinField.font = NSFont.monospacedSystemFont(ofSize: 12, weight: .medium)
        pinField.stringValue = initialPin
        pinField.placeholderString = "4-digit PIN or custom password"
        let savePinBtn = ModernButton(variant: .primary, compact: true, title: "Save")
        savePinBtn.onClick = { [weak self] in
            guard let self else { return }
            self.onSavePin(self.pinField.stringValue)
            self.showFeedback("Access password saved.")
        }
        let pinRow = HubTheme.makeStack([pinField, savePinBtn], orientation: .horizontal, alignment: .centerY, spacing: 6)

        let serverTitle = HubTheme.makeLabel("Self-Hosted Server (optional — leave blank for default)", size: 11.5, weight: .semibold)
        serverField.translatesAutoresizingMaskIntoConstraints = false
        serverField.bezelStyle = .roundedBezel
        serverField.stringValue = initialServerURL
        serverField.placeholderString = "Using default server (hidden)"
        let defaultServerBtn = ModernButton(variant: .secondary, compact: true, title: "Default")
        defaultServerBtn.onClick = { [weak self] in
            guard let self else { return }
            self.serverField.stringValue = ""
            self.onResetServer()
            self.showFeedback("Server reset to built-in default.")
        }
        let saveServerBtn = ModernButton(variant: .primary, compact: true, title: "Save")
        saveServerBtn.onClick = { [weak self] in
            guard let self else { return }
            let val = self.serverField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
            if val.isEmpty {
                self.onResetServer()
                self.showFeedback("Server reset to built-in default.")
            } else {
                self.onSaveServer(val)
                self.showFeedback("Custom server URL saved.")
            }
        }
        let serverBtnRow = HubTheme.makeStack([defaultServerBtn, saveServerBtn], orientation: .horizontal, alignment: .centerY, spacing: 6)

        let recTitle = HubTheme.makeLabel("Recordings Folder", size: 11.5, weight: .semibold)
        let recPathLbl = HubTheme.makeLabel(recordingsDir, size: 11, color: .secondaryLabelColor, singleLine: true)
        let openRecBtn = ModernButton(variant: .secondary, compact: true, title: "Open Folder")
        openRecBtn.onClick = { [weak self] in self?.onOpenRecordings() }
        let recRow = HubTheme.makeStack([recPathLbl, openRecBtn], orientation: .horizontal, alignment: .centerY, spacing: 6)

        let themeTitle = HubTheme.makeLabel("Appearance", size: 11.5, weight: .semibold)
        themeControl.translatesAutoresizingMaskIntoConstraints = false
        let curTheme = UserDefaults.standard.string(forKey: "AppTheme") ?? "light"
        themeControl.selectedSegment = curTheme == "dark" ? 1 : (curTheme == "system" ? 2 : 0)
        themeControl.target = self
        themeControl.action = #selector(themeChanged(_:))

        feedbackLabel.isHidden = true
        feedbackLabel.preferredMaxLayoutWidth = 300

        let stack = HubTheme.makeStack([
            nameTitle, nameRow,
            HubTheme.makeDivider(alpha: 0.35),
            pinTitle, pinRow,
            HubTheme.makeDivider(alpha: 0.35),
            serverTitle, serverField, serverBtnRow,
            HubTheme.makeDivider(alpha: 0.35),
            recTitle, recRow,
            HubTheme.makeDivider(alpha: 0.35),
            themeTitle, themeControl,
            feedbackLabel
        ], orientation: .vertical, alignment: .width, spacing: 7)

        container.addSubview(stack)
        container.pinSize(width: 332)
        stack.pinEdges(to: container, inset: 14)
        self.view = container
    }

    private func showFeedback(_ msg: String) {
        feedbackLabel.stringValue = msg
        feedbackLabel.isHidden = false
    }

    @objc private func themeChanged(_ sender: NSSegmentedControl) {
        let mode = sender.selectedSegment == 1 ? "dark" : (sender.selectedSegment == 2 ? "system" : "light")
        UserDefaults.standard.set(mode, forKey: "AppTheme")
        AppDelegate.applySavedAppearance()
    }
}

// MARK: - WAN Direct P2P Share Card

@MainActor
final class WanShareCard: NSObject {
    let view = NSView()
    var onToggleEnabled: ((Bool) -> Void)?
    var onCopyDeviceId: (() -> Void)?
    var onRegenerateId: (() -> Void)?
    var onConnectRemote: ((String) -> Bool)?
    var onSaveDisplayName: ((String) -> Void)?
    var onSavePin: ((String) -> Void)?
    var onSaveServer: ((String) -> Void)?
    var onResetServer: (() -> Void)?
    var onOpenRecordings: (() -> Void)?

    private let iconBadge = IconBadge(
        size: 40,
        cornerRadius: 11,
        symbol: "globe",
        symbolSize: 18,
        symbolWeight: .medium,
        tone: .accent
    )
    private let titleLabel = HubTheme.makeLabel("Your Device ID", size: 15, weight: .semibold)
    private let subtitleLabel = HubTheme.makeLabel("", size: 12.5, color: .secondaryLabelColor)
    private let settingsButton = ModernButton(variant: .icon, compact: true, leadingSymbol: "gearshape")
    private let enableSwitch = NSSwitch()

    private let expandedStack = HubTheme.makeStack(orientation: .vertical, alignment: .width, spacing: 12)
    private let deviceIdLabel = HubTheme.makeLabel("--- --- ---", size: 22, weight: .bold, monospaced: true)
    private let pinBadge = ThemedView(style: .fill(.labelColor, alpha: 0.06))
    private let pinLabel = HubTheme.makeLabel("", size: 12.5, weight: .semibold, monospaced: true)
    private let copyIdButton = ModernButton(variant: .primary, compact: false)
    private let regenButton = ModernButton(variant: .icon, compact: false, leadingSymbol: "arrow.clockwise")

    private let remoteTitleLabel = HubTheme.makeLabel("Connect to Remote PC", size: 12, weight: .semibold, color: .secondaryLabelColor)
    private let remoteIdField = NSTextField()
    private let connectButton = ModernButton(variant: .primary, compact: false, title: "Connect")
    private let remoteErrorLabel = HubTheme.makeLabel("", size: 11.5, color: .systemOrange)

    private var lastState: HubState?
    private var settingsPopover: NSPopover?

    override init() {
        super.init()
        view.translatesAutoresizingMaskIntoConstraints = false
        subtitleLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)

        let headerText = HubTheme.makeStack([titleLabel, subtitleLabel], orientation: .vertical, alignment: .leading, spacing: 2)
        settingsButton.toolTip = "WAN & App Settings"
        settingsButton.onClick = { [weak self] in self?.toggleSettingsPopover() }

        enableSwitch.controlSize = .small
        enableSwitch.translatesAutoresizingMaskIntoConstraints = false
        enableSwitch.target = self
        enableSwitch.action = #selector(switchToggled(_:))

        let topRow = HubTheme.makeStack(
            [iconBadge.view, headerText, HubTheme.makeSpacer(minWidth: 8), settingsButton, enableSwitch],
            orientation: .horizontal,
            alignment: .centerY,
            spacing: 10
        )

        pinBadge.layer?.cornerRadius = 7
        pinBadge.layer?.cornerCurve = .continuous
        pinBadge.addSubview(pinLabel)
        pinLabel.pinEdges(to: pinBadge, horizontal: 9, vertical: 4)

        let idRow = HubTheme.makeStack(
            [deviceIdLabel, HubTheme.makeSpacer(minWidth: 8), pinBadge],
            orientation: .horizontal,
            alignment: .centerY,
            spacing: 8
        )

        copyIdButton.onClick = { [weak self] in self?.onCopyDeviceId?() }
        regenButton.toolTip = "Generate a new Device ID"
        regenButton.onClick = { [weak self] in self?.onRegenerateId?() }
        let actionRow = HubTheme.makeStack([copyIdButton, regenButton, HubTheme.makeSpacer()], orientation: .horizontal, alignment: .centerY, spacing: 8)

        remoteIdField.translatesAutoresizingMaskIntoConstraints = false
        remoteIdField.bezelStyle = .roundedBezel
        remoteIdField.font = NSFont.monospacedSystemFont(ofSize: 13, weight: .medium)
        remoteIdField.placeholderString = "Enter 9-digit ID (e.g. 482-915-703)"
        remoteIdField.target = self
        remoteIdField.action = #selector(connectSubmitted(_:))
        (remoteIdField.cell as? NSTextFieldCell)?.sendsActionOnEndEditing = false

        connectButton.onClick = { [weak self] in self?.submitConnect() }
        let connectRow = HubTheme.makeStack([remoteIdField, connectButton], orientation: .horizontal, alignment: .centerY, spacing: 8)
        remoteErrorLabel.isHidden = true

        expandedStack.addArrangedSubview(HubTheme.makeDivider(alpha: 0.45))
        expandedStack.addArrangedSubview(idRow)
        expandedStack.addArrangedSubview(actionRow)
        expandedStack.addArrangedSubview(HubTheme.makeDivider(alpha: 0.35))
        expandedStack.addArrangedSubview(remoteTitleLabel)
        expandedStack.addArrangedSubview(connectRow)
        expandedStack.addArrangedSubview(remoteErrorLabel)

        let root = HubTheme.makeStack([topRow, expandedStack], orientation: .vertical, alignment: .width, spacing: 12)
        view.addSubview(root)
        root.pinEdges(to: view)
    }

    func update(state: HubState, lang: AppLanguage) {
        lastState = state
        iconBadge.configure(symbol: "globe", tone: state.wanEnabled ? .accent : .muted)
        enableSwitch.state = state.wanEnabled ? .on : .off
        expandedStack.isHidden = !state.wanEnabled

        if !state.wanEnabled {
            subtitleLabel.stringValue = "Enable WAN to connect from anywhere"
            subtitleLabel.textColor = .secondaryLabelColor
            return
        }

        if let err = state.wanError, !err.isEmpty {
            subtitleLabel.stringValue = err
            subtitleLabel.textColor = .systemOrange
        } else if state.wanState == "connected" {
            subtitleLabel.stringValue = "WAN Online — Direct P2P ready"
            subtitleLabel.textColor = .systemGreen
        } else {
            subtitleLabel.stringValue = "Connecting to signaling server..."
            subtitleLabel.textColor = .secondaryLabelColor
        }

        deviceIdLabel.stringValue = state.wanDeviceId.isEmpty ? "--- --- ---" : state.wanDeviceId
        if state.wanAccessPin.isEmpty {
            pinBadge.isHidden = true
        } else {
            pinBadge.isHidden = false
            pinLabel.stringValue = "PIN: \(state.wanAccessPin)"
        }

        copyIdButton.variant = state.wanCopied ? .success : .primary
        copyIdButton.configure(
            title: state.wanCopied ? "Copied!" : "Copy ID",
            leadingSymbol: state.wanCopied ? "checkmark" : "doc.on.doc"
        )
        copyIdButton.isEnabled = !state.wanDeviceId.isEmpty
    }

    @objc private func switchToggled(_ sender: NSSwitch) {
        onToggleEnabled?(sender.state == .on)
    }

    @objc private func connectSubmitted(_ sender: Any?) {
        submitConnect()
    }

    private func submitConnect() {
        let ok = onConnectRemote?(remoteIdField.stringValue) ?? false
        if ok {
            remoteErrorLabel.isHidden = true
        } else {
            remoteErrorLabel.stringValue = "Please enter a valid 9-digit Device ID."
            remoteErrorLabel.isHidden = false
        }
    }

    private func toggleSettingsPopover() {
        if let pop = settingsPopover, pop.isShown {
            pop.close()
            return
        }
        guard let st = lastState else { return }
        let pop = NSPopover()
        pop.behavior = .transient
        pop.contentViewController = WanSettingsPopoverController(
            displayName: st.wanDisplayName,
            serverURL: st.wanCustomServerURL,
            pin: st.wanAccessPin,
            recordingsDir: st.wanRecordingsDir,
            onSaveDisplayName: { [weak self] in self?.onSaveDisplayName?($0) },
            onSavePin: { [weak self] in self?.onSavePin?($0) },
            onSaveServer: { [weak self] in self?.onSaveServer?($0) },
            onResetServer: { [weak self] in self?.onResetServer?() },
            onOpenRecordings: { [weak self] in self?.onOpenRecordings?() }
        )
        pop.show(relativeTo: settingsButton.bounds, of: settingsButton, preferredEdge: .maxY)
        settingsPopover = pop
    }
}
