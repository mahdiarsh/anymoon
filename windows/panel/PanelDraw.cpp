#include "PanelState.h"

namespace panel_ui {

static void drawGearIcon(float cx, float cy, float r, COLORREF col) {
    auto br = makeBrush(col);
    auto st = roundStroke();
    float sw = std::max(1.35f, pxf(1.45f));
    float toothOuter = r;
    float toothInner = r * 0.72f;
    constexpr float kPi = 3.14159265f;
    for (int i = 0; i < 8; ++i) {
        float ang = float(i) * (kPi / 4.0f);
        float c = std::cos(ang), s = std::sin(ang);
        theme.drawingTarget()->DrawLine(
            D2D1::Point2F(cx + c * toothInner, cy + s * toothInner),
            D2D1::Point2F(cx + c * toothOuter, cy + s * toothOuter),
            br.Get(), std::max(2.0f, pxf(2.2f)), st.Get());
    }
    theme.drawingTarget()->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r * 0.66f, r * 0.66f), br.Get(), sw);
    theme.drawingTarget()->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r * 0.27f, r * 0.27f), br.Get(), sw);
}

static void drawCopyIcon(float cx, float cy, COLORREF col) {
    auto br = makeBrush(col);
    auto st = roundStroke();
    float sw = std::max(1.2f, pxf(1.3f));
    float s = pxf(4.5f);
    // Back rounded square (top-left)
    theme.drawingTarget()->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(cx - s - pxf(1.4f), cy - s - pxf(1.4f), cx + s - pxf(2.4f), cy + s - pxf(2.4f)),
                          pxf(1.5f), pxf(1.5f)),
        br.Get(), sw, st.Get());
    // Front rounded square (bottom-right) filled with bg/card cutout then stroked
    auto cutout = makeBrush(theme.bg);
    D2D1_ROUNDED_RECT front = D2D1::RoundedRect(
        D2D1::RectF(cx - s + pxf(2.2f), cy - s + pxf(2.2f), cx + s + pxf(1.4f), cy + s + pxf(1.4f)),
        pxf(1.5f), pxf(1.5f));
    theme.drawingTarget()->FillRoundedRectangle(front, cutout.Get());
    theme.drawingTarget()->DrawRoundedRectangle(front, br.Get(), sw, st.Get());
}

static void drawStarIcon(float cx, float cy, float outerR, bool filled, COLORREF col) {
    if (!theme.d2dFactory) return;
    ComPtr<ID2D1PathGeometry> geom;
    if (FAILED(theme.d2dFactory->CreatePathGeometry(&geom))) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geom->Open(&sink))) return;
    constexpr float kPi = 3.14159265f;
    float innerR = outerR * 0.45f;
    for (int i = 0; i < 10; ++i) {
        float angle = -kPi * 0.5f + float(i) * (kPi / 5.0f);
        float r = (i % 2 == 0) ? outerR : innerR;
        D2D1_POINT_2F pt = D2D1::Point2F(cx + std::cos(angle) * r, cy + std::sin(angle) * r);
        if (i == 0) sink->BeginFigure(pt, filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
        else sink->AddLine(pt);
    }
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();
    auto br = makeBrush(col, filled ? 1.0f : 0.72f);
    if (filled) {
        theme.drawingTarget()->FillGeometry(geom.Get(), br.Get());
    } else {
        auto st = roundStroke();
        theme.drawingTarget()->DrawGeometry(geom.Get(), br.Get(), std::max(1.1f, pxf(1.15f)), st.Get());
    }
}

static void drawControl(int id) {
    const auto &control = controls[id];
    if (!control.visible) return;
    const RECT r = control.rect;
    if (control.scrollable && (r.bottom <= px(kHeaderH) || r.top >= px(height - kFooterH))) return;
    auto *rt = theme.hwndRT.Get();
    rt->SetTransform(D2D1::Matrix3x2F::Translation(float(r.left), float(r.top)));
    const int bw = r.right - r.left, bh = r.bottom - r.top;
    bool enabled = control.enabled;
    bool hot = (hovered == id) && enabled;
    bool pressed = (pressedControl == id) && hot;

    if (id == SectionLabel || id == HostLabel || id == HintLabel ||
        id == DirectTitle || id == DirectSubtitle || id == NoInterface ||
        id == WanTitle || id == WanSubtitle || id == WanIdValue || id == WanPinLabel || id == WanNatBadge || id == WanConnectLabel ||
        id == PeersTitle || id == EmptyLabel) {
        IDWriteTextFormat *fmt = (id == HostLabel || id == DirectTitle || id == WanTitle || id == WanConnectLabel) ? fmtHost.Get()
                                 : (id == WanIdValue && fmtId)                             ? fmtId.Get()
                                 : (id == WanPinLabel)                                     ? fmtMedium.Get()
                                 : (id == SectionLabel || id == PeersTitle)                ? fmtMedium.Get()
                                 : (id == DirectSubtitle || id == NoInterface || id == WanSubtitle || id == WanNatBadge) ? fmtSmall.Get()
                                                                                           : fmtRegular.Get();
        bool isErrHint = (id == HintLabel && model.url.empty() && !model.networkError.empty()) ||
                         (id == DirectSubtitle && !model.directError.empty()) ||
                         (id == WanSubtitle && !model.wanError.empty());
        COLORREF col = (id == HostLabel || id == DirectTitle || id == WanTitle || id == WanIdValue || id == WanConnectLabel) ? ink
                       : isErrHint                                                                   ? warnOrange
                                                                                                     : muted;
        DWRITE_TEXT_ALIGNMENT align = (id == WanPinLabel) ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING;
        drawText(controls[id].text, fmt, 0.0f, 0.0f, float(bw), float(bh), col, align);
    } else if (id == TabTailscale || id == TabDirect || id == TabWan) {
        bool isTs = (id == TabTailscale);
        bool isDir = (id == TabDirect);
        bool selected = (isTs && shareTab == ShareTab::Tailscale) ||
                        (isDir && shareTab == ShareTab::Direct) ||
                        (!isTs && !isDir && shareTab == ShareTab::Wan);
        bool active = isTs ? (!model.url.empty() && model.networkError.empty())
                           : (isDir ? (model.directEnabled && model.directError.empty())
                                    : ((model.wanEnabled && model.wanState == "connected" && model.wanError.empty()) ||
                                       (model.directEnabled && model.directError.empty())));
        if (!selected && hot) {
            fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(6.0f), btnHover, line, 0.0f, 0.0f);
        }
        std::wstring label = L"AnyMoon";
        auto *tf = selected ? fmtTabSemiBold.Get() : fmtTabMedium.Get();
        float tw = measureTextWidth(label, tf);
        float iconS = pxf(16.0f);
        float gap = pxf(6.0f);
        float totalW = iconS + gap + tw;
        float startX = std::max(pxf(4.0f), (float(bw) - totalW) * 0.5f);
        drawBrandIcon(startX, (float(bh) - iconS) * 0.5f, iconS, iconS);
        drawText(label, tf, startX + iconS + gap, 0.0f, float(bw) - (startX + iconS + gap), float(bh),
                 selected ? ink : muted);
    } else if (id == SearchToggleBtn) {
        COLORREF fill = recentSearchOpen ? tint : pressed ? tint : hot ? btnHover : segTrack;
        COLORREF edge = recentSearchOpen ? accent : (hot ? muted : line);
        fillRoundRect(0.0f, 0.0f, float(bw), float(bh), float(bh) * 0.5f, fill, edge,
                      recentSearchOpen ? 0.9f : (hot ? 0.8f : 0.45f), 1.0f);
        COLORREF icCol = recentSearchOpen ? accent : (hot ? ink : muted);
        auto br = makeBrush(icCol);
        auto st = roundStroke();
        float cx = float(bw) * 0.46f, cy = float(bh) * 0.46f, r = pxf(4.0f);
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), br.Get(), std::max(1.2f, pxf(1.35f)));
        rt->DrawLine(D2D1::Point2F(cx + r * 0.72f, cy + r * 0.72f),
                     D2D1::Point2F(cx + r * 1.48f, cy + r * 1.48f),
                     br.Get(), std::max(1.2f, pxf(1.45f)), st.Get());
    } else if (id == FavFilterBtn) {
        COLORREF goldCol = darkMode ? RGB(251, 191, 36) : RGB(217, 119, 6);
        COLORREF fill = favoritesOnly ? (darkMode ? RGB(56, 44, 18) : RGB(254, 243, 199))
                        : pressed     ? tint
                        : hot         ? btnHover
                                      : segTrack;
        COLORREF edge = favoritesOnly ? goldCol : (hot ? muted : line);
        fillRoundRect(0.0f, 0.0f, float(bw), float(bh), float(bh) * 0.5f, fill, edge,
                      favoritesOnly ? 0.9f : (hot ? 0.8f : 0.45f), 1.0f);
        drawStarIcon(pxf(13.0f), float(bh) * 0.5f, pxf(5.0f), favoritesOnly, favoritesOnly ? goldCol : muted);
        drawText(controls[id].text, fmtSmall.Get(), pxf(22.0f), 0.0f, float(bw) - pxf(28.0f), float(bh),
                 favoritesOnly ? goldCol : (hot ? ink : muted));
    } else if (id == DirToggle) {
        drawToggleSwitch(0.0f, 0.0f, float(bw), float(bh), toggleAnim, hot, enabled);
    } else if (id == WanToggle) {
        drawToggleSwitch(0.0f, 0.0f, float(bw), float(bh), wanToggleAnim, hot, enabled);
    } else if (id == DirPortPill || id == WanServerBtn) {
        auto text = controls[id].text;
        auto *tf = fmtMono ? fmtMono.Get() : fmtSmall.Get();
        float tw = measureTextWidth(text, tf);
        float pillW = std::min(float(bw), tw + pxf(14.0f));
        float pillH = float(bh) - pxf(1.0f);
        COLORREF fill = pressed ? tint : hot ? btnHover : segTrack;
        fillRoundRect(0.0f, pxf(0.5f), pillW, pillH, pillH * 0.5f, fill, line, hot ? 0.9f : 0.0f, 1.0f);
        drawText(text, tf, 0.0f, 0.0f, pillW, float(bh), hot ? ink : muted, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else if (id == DirAddrCombo) {
        COLORREF fill = !enabled ? bg : pressed ? tint : hot ? btnHover : (darkMode ? RGB(42, 46, 54) : card);
        COLORREF edge = !enabled ? line : hot ? muted : line;
        fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f), fill, edge, 1.0f, 1.0f);
        drawText(controls[DirAddrCombo].text, fmtRegular.Get(), pxf(10.0f), 0.0f, float(bw) - pxf(28.0f), float(bh),
                 enabled ? ink : muted);
        // Subtle downward chevron on right
        auto br = makeBrush(muted);
        auto st = roundStroke();
        float sw = std::max(1.25f, pxf(1.35f));
        float cx = float(bw) - pxf(14.0f), cy = float(bh) * 0.5f;
        rt->DrawLine(D2D1::Point2F(cx - pxf(3.4f), cy - pxf(1.6f)), D2D1::Point2F(cx, cy + pxf(2.0f)), br.Get(),
                        sw, st.Get());
        rt->DrawLine(D2D1::Point2F(cx, cy + pxf(2.0f)), D2D1::Point2F(cx + pxf(3.4f), cy - pxf(1.6f)), br.Get(),
                        sw, st.Get());
    } else if (id == TsOpenConsole) {
        COLORREF fill = pressed ? (darkMode ? RGB(48, 64, 92) : RGB(220, 232, 255))
                        : hot   ? (darkMode ? RGB(44, 58, 82) : RGB(228, 238, 255))
                                : tint;
        COLORREF edge = hot ? accent : (darkMode ? RGB(64, 88, 128) : RGB(196, 218, 252));
        fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(9.0f), fill, edge, 1.0f, 1.0f);
        auto name = controls[TsOpenConsole].text;
        float tw = measureTextWidth(name, fmtSemiBold.Get());
        float gap = pxf(6.0f), arrowW = pxf(10.0f);
        float totalW = tw + gap + arrowW;
        float startX = std::max(pxf(10.0f), (float(bw) - totalW) * 0.5f);
        COLORREF fg = hot ? theme.accentHover : accent;
        drawText(name, fmtSemiBold.Get(), startX, 0.0f, tw + pxf(2.0f), float(bh), fg);
        drawArrowUpRight(startX + tw + gap + arrowW * 0.5f, float(bh) * 0.5f, fg);
    } else if (id == TsCopyAiBtn || id == DirCopyAiBtn) {
        const bool isCopied = (id == TsCopyAiBtn) ? tsAiCopied : dirAiCopied;
        COLORREF fill = isCopied ? goodPill
                        : pressed ? tint
                        : hot     ? btnHover
                                  : card;
        COLORREF edge = isCopied ? good : (hot ? muted : line);
        fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f), fill, edge, 1.0f, 1.0f);
        auto name = controls[id].text;
        float tw = measureTextWidth(name, fmtSemiBold.Get());
        COLORREF fg = isCopied ? goodText : ink;
        if (isCopied) {
            float gap = pxf(6.0f), iconW = pxf(10.0f);
            float totalW = iconW + gap + tw;
            float startX = std::max(pxf(10.0f), (float(bw) - totalW) * 0.5f);
            drawCheckIcon(startX + iconW * 0.5f, float(bh) * 0.5f, fg);
            drawText(name, fmtSemiBold.Get(), startX + iconW + gap, 0.0f, tw + pxf(2.0f), float(bh), fg);
        } else {
            drawText(name, fmtSemiBold.Get(), pxf(8.0f), 0.0f, float(bw) - pxf(16.0f), float(bh), fg,
                     DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    } else if (id == DirResetBtn) {
        COLORREF fill = !enabled ? bg : pressed ? tint : hot ? btnHover : card;
        COLORREF edge = !enabled ? line : hot ? muted : line;
        fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f), fill, edge, 1.0f, 1.0f);
        drawRotateIcon(float(bw) * 0.5f, float(bh) * 0.5f, enabled ? ink : muted);
    } else if (id == StatusLabel) {
        auto text = controls[StatusLabel].text;
        float tw = measureTextWidth(text, fmtSemiBold.Get());
        float pillW = std::min(float(bw), tw + pxf(34.0f));
        float pillL = 0.0f;
        float pillT = pxf(1.0f), pillH = float(bh) - pxf(2.0f);
        bool ok = (!model.url.empty() || model.directEnabled ||
                   (model.wanEnabled && model.wanState == "connected")) && model.displays > 0;
        COLORREF dotCol = ok ? good : muted;
        COLORREF pillBg = highContrast ? bg : ok ? goodPill : tint;
        COLORREF pillFg = highContrast ? ink : ok ? goodText : muted;
        fillRoundRect(pillL, pillT, pillW, pillH, pillH * 0.5f, pillBg, ink, highContrast ? 1.0f : 0.0f,
                      highContrast ? 1.0f : 0.0f);
        float dotR = pxf(3.2f);
        auto dotBr = makeBrush(dotCol);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pillL + pxf(13.5f), float(bh) * 0.5f), dotR, dotR),
                           dotBr.Get());
        drawText(text, fmtSemiBold.Get(), pillL + pxf(22.0f), 0.0f, pillW - pxf(28.0f), float(bh), pillFg);
    } else if (id == WinMinBtn || id == WinCloseBtn) {
        bool isClose = (id == WinCloseBtn);
        if (hot || pressed) {
            COLORREF fill = isClose ? (pressed ? RGB(196, 43, 40) : RGB(224, 62, 58))
                                    : (pressed ? tint : btnHover);
            fillRoundRect(pxf(1.0f), pxf(1.0f), float(bw) - pxf(2.0f), float(bh) - pxf(2.0f), pxf(6.0f), fill, fill,
                          0.0f, 0.0f);
        }
        COLORREF glyphCol = (isClose && (hot || pressed)) ? RGB(255, 255, 255) : (hot ? ink : muted);
        auto br = makeBrush(glyphCol);
        auto st = roundStroke();
        float sw = std::max(1.2f, pxf(1.25f));
        float cx = float(bw) * 0.5f, cy = float(bh) * 0.5f;
        if (isClose) {
            float r = pxf(4.4f);
            rt->DrawLine(D2D1::Point2F(cx - r, cy - r), D2D1::Point2F(cx + r, cy + r), br.Get(), sw, st.Get());
            rt->DrawLine(D2D1::Point2F(cx + r, cy - r), D2D1::Point2F(cx - r, cy + r), br.Get(), sw, st.Get());
        } else {
            float r = pxf(4.8f);
            rt->DrawLine(D2D1::Point2F(cx - r, cy), D2D1::Point2F(cx + r, cy), br.Get(), sw, st.Get());
        }
    } else if (id == SettingsBackBtn) {
        COLORREF fill = pressed ? tint : hot ? btnHover : segTrack;
        fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f), fill, line, hot ? 0.9f : 0.45f, 1.0f);
        drawText(controls[id].text, fmtTabSemiBold.Get(), 0.0f, 0.0f, float(bw), float(bh), hot ? ink : muted,
                 DWRITE_TEXT_ALIGNMENT_CENTER);
    } else if (id == SetLoginToggle) {
        drawToggleSwitch(0.0f, 0.0f, float(bw), float(bh), model.login ? 1.0f : 0.0f, hot, enabled);
    } else if (id == SetUnlockToggle) {
        drawToggleSwitch(0.0f, 0.0f, float(bw), float(bh), model.remoteUnlock ? 1.0f : 0.0f, hot, enabled);
    } else if (id == SetAllowControlToggle) {
        drawToggleSwitch(0.0f, 0.0f, float(bw), float(bh), prefs.allowControl ? 1.0f : 0.0f, hot, enabled);
    } else if (id == SetClipboardToggle) {
        drawToggleSwitch(0.0f, 0.0f, float(bw), float(bh), prefs.clipboardSync ? 1.0f : 0.0f, hot, enabled);
    } else if (id == SetAudioToggle) {
        drawToggleSwitch(0.0f, 0.0f, float(bw), float(bh), prefs.audioEnabled ? 1.0f : 0.0f, hot, enabled);
    } else if (id == SetTrustedFavToggle) {
        drawToggleSwitch(0.0f, 0.0f, float(bw), float(bh), prefs.trustedFavorites ? 1.0f : 0.0f, hot, enabled);
    } else if (id == SetPinKeepBtn || id == SetPinCustomBtn || id == SetPinRotateBtn ||
               id == SetQualityAutoBtn || id == SetQualityHdBtn || id == SetQualityEcoBtn ||
               id == SetThemeSysBtn || id == SetThemeDarkBtn || id == SetThemeLightBtn) {
        bool selected = (id == SetPinKeepBtn && settingsPinModeDraft == "keep") ||
                        (id == SetPinCustomBtn && settingsPinModeDraft == "custom") ||
                        (id == SetPinRotateBtn && settingsPinModeDraft == "rotate") ||
                        (id == SetQualityAutoBtn && prefs.videoQuality == "auto") ||
                        (id == SetQualityHdBtn && prefs.videoQuality == "hd60") ||
                        (id == SetQualityEcoBtn && prefs.videoQuality == "eco30") ||
                        (id == SetThemeSysBtn && prefs.themeMode == "system") ||
                        (id == SetThemeDarkBtn && prefs.themeMode == "dark") ||
                        (id == SetThemeLightBtn && prefs.themeMode == "light");
        COLORREF fill = selected ? tint : pressed ? tint : hot ? btnHover : bg;
        COLORREF edge = selected ? accent : (hot ? muted : line);
        fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f), fill, edge, selected ? 0.95f : 0.7f, 1.0f);
        drawText(controls[id].text, selected ? fmtTabSemiBold.Get() : fmtTabMedium.Get(),
                 0.0f, 0.0f, float(bw), float(bh), selected ? accent : (hot ? ink : muted),
                 DWRITE_TEXT_ALIGNMENT_CENTER);
    } else if (id == SetClearRecentsBtn) {
        COLORREF redFg = darkMode ? RGB(248, 113, 113) : RGB(220, 38, 38);
        COLORREF fill = pressed ? (darkMode ? RGB(68, 28, 34) : RGB(254, 226, 226))
                        : hot   ? (darkMode ? RGB(54, 24, 30) : RGB(254, 242, 242))
                                : bg;
        fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f), fill, redFg, hot ? 0.75f : 0.45f, 1.0f);
        drawText(controls[id].text, fmtTabSemiBold.Get(), 0.0f, 0.0f, float(bw), float(bh), redFg,
                 DWRITE_TEXT_ALIGNMENT_CENTER);
    } else if (id == SetUrlDefaultBtn) {
        fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f),
                      pressed ? tint : hot ? btnHover : bg, line, 1.0f, 1.0f);
        drawText(controls[id].text, fmtTabSemiBold.Get(), 0.0f, 0.0f, float(bw), float(bh),
                 hot ? ink : muted, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else if (id == SetPinSaveBtn || id == SetAliasSaveBtn || id == SetUrlSaveBtn) {
        COLORREF topC = pressed ? RGB(67, 56, 202) : hot ? RGB(109, 108, 246) : RGB(99, 102, 241);
        COLORREF botC = pressed ? RGB(55, 48, 163) : hot ? RGB(92, 92, 232) : RGB(79, 70, 229);
        fillGradientButton(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f), topC, botC, pressed ? 0.08f : 0.16f);
        drawText(controls[id].text, fmtTabSemiBold.Get(), 0.0f, 0.0f, float(bw), float(bh), accentText,
                 DWRITE_TEXT_ALIGNMENT_CENTER);
    } else if (id == SettingsBtn) {
        if (hot || pressed || settingsOpen) {
            fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(7.0f),
                          settingsOpen ? tint : (pressed ? tint : btnHover),
                          settingsOpen ? accent : line, settingsOpen ? 0.85f : (hot ? 0.8f : 0.0f), 1.0f);
        }
        drawGearIcon(float(bw) * 0.5f, float(bh) * 0.5f, pxf(7.5f), settingsOpen ? accent : (hot ? ink : muted));
    } else if (id == FooterVersion) {
        const bool isInFlight = dialogs.updateApplyBusy || model.updateState == "downloading" ||
                                model.updateState == "verifying" || model.updateState == "installing";
        const bool hasAvailable = !isInFlight && (model.updateState == "available" || model.updateState == "error");
        if (isInFlight) {
            bool det = (model.updateState == "downloading");
            drawUpdateProgressRing(pxf(12.0f), float(bh) * 0.5f, pxf(6.5f), det,
                                   static_cast<float>(model.updateProgress), dialogs.updateSpinAngle,
                                   muted, accent);
            std::wstring label = L"Updating…";
            if (model.updateState == "downloading") {
                int pct = std::clamp(int(model.updateProgress * 100.0), 0, 100);
                label = L"Updating " + std::to_wstring(pct) + L"%";
            } else if (model.updateState == "verifying") {
                label = L"Verifying…";
            } else if (model.updateState == "installing") {
                label = L"Installing…";
            }
            drawText(label, fmtSmall.Get(), pxf(24.0f), 0.0f, float(bw) - pxf(26.0f), float(bh), accent);
        } else if (hasAvailable) {
            COLORREF pillCol = (model.updateState == "error") ? warnOrange : accent;
            fillRoundRect(0.0f, pxf(1.0f), float(bw), float(bh) - pxf(2.0f), pxf(11.0f),
                          pillCol, pillCol, pressed ? 0.88f : hot ? 0.96f : 0.90f, 1.0f);
            drawUpdateArrowCircle(pxf(12.0f), float(bh) * 0.5f, pxf(7.0f), accentText, pillCol);
            std::wstring lbl = (model.updateState == "error") ? L"Retry update" : L"Install new version";
            drawText(lbl, fmtSemiBold.Get(), pxf(23.0f), 0.0f, float(bw) - pxf(28.0f), float(bh), accentText);
        } else {
            if (hot || pressed) {
                fillRoundRect(0.0f, pxf(1.0f), float(bw), float(bh) - pxf(2.0f), pxf(6.0f), pressed ? tint : btnHover,
                              line, 0.0f, 0.0f);
            }
            auto *tf = fmtMono ? fmtMono.Get() : fmtSmall.Get();
            drawText(controls[FooterVersion].text, tf, pxf(6.0f), 0.0f, float(bw) - pxf(12.0f), float(bh), hot ? ink : muted);
        }
    } else if (id == Login || id == RemoteUnlock) {
        bool checked = id == Login ? model.login : model.remoteUnlock;
        float cbSize = pxf(15.0f);
        float cbY = (float(bh) - cbSize) * 0.5f;
        drawCheckbox(pxf(2.0f), cbY, cbSize, checked, hot, enabled);
        drawText(controls[id].text, fmtRegular.Get(), cbSize + pxf(8.0f), 0.0f,
                 float(bw) - cbSize - pxf(8.0f), float(bh), enabled ? muted : line);
    } else if (id >= FirstPeer) {
        size_t index = id - FirstPeer;
        if (index >= displayRows.size()) return;
        const auto &row = displayRows[index];
        const bool isPeer = row.isPeer;
        const COLORREF goldCol = darkMode ? RGB(251, 191, 36) : RGB(217, 119, 6);
        const COLORREF greenDot = darkMode ? RGB(52, 211, 153) : RGB(16, 185, 129);
        const COLORREF redDot = darkMode ? RGB(248, 113, 113) : RGB(239, 68, 68);

        // Each Recent Connection is its own sleek rounded Card
        float borderAlpha = highContrast ? 1.0f : darkMode ? 0.78f : 1.0f;
        COLORREF cardBg = pressed ? tint : hot ? rowHover : card;
        COLORREF cardEdge = hot ? accent : line;
        drawNineSliceShadow(cardShadowBmp.Get(), 0.0f, 0.0f, float(bw), float(bh),
                            px(12), std::max(3, px(5)), pxf(1.5f));
        fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(12.0f), cardBg, cardEdge, borderAlpha, 1.0f);

        // Online status dot: Green = active/online on other side, Red = offline/inactive
        bool isOnline = false;
        if (isPeer) {
            isOnline = peers[row.peerIndex].available && !stalePeers;
        } else {
            auto it = recentOnlineState.find(row.key);
            isOnline = (it != recentOnlineState.end() && it->second == 1);
        }
        float dotR = pxf(3.6f);
        float dotCx = float(bw) - pxf(isPeer ? 13.0f : 31.0f);
        float dotCy = pxf(17.0f);
        auto glowBr = makeBrush(isOnline ? greenDot : redDot, 0.22f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), dotR + pxf(2.4f), dotR + pxf(2.4f)), glowBr.Get());
        auto dotBr = makeBrush(isOnline ? greenDot : redDot);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), dotR, dotR), dotBr.Get());

        // Subtle remove (×) icon in top-right corner of each recent card
        if (!isPeer) {
            float rx = float(bw) - pxf(15.0f);
            float ry = pxf(15.0f);
            float xr = pxf(3.4f);
            auto xBr = makeBrush(muted, hot ? 0.85f : 0.45f);
            auto xSt = roundStroke();
            rt->DrawLine(D2D1::Point2F(rx - xr, ry - xr), D2D1::Point2F(rx + xr, ry + xr), xBr.Get(), std::max(1.2f, pxf(1.3f)), xSt.Get());
            rt->DrawLine(D2D1::Point2F(rx + xr, ry - xr), D2D1::Point2F(rx - xr, ry + xr), xBr.Get(), std::max(1.2f, pxf(1.3f)), xSt.Get());
        }

        // Top row: Device ID / Name + Mode badge
        std::wstring titleText = row.title;
        float titleMaxW = std::max(pxf(56.0f), float(bw) - pxf(isPeer ? 30.0f : 44.0f));
        drawText(titleText, fmtTabSemiBold ? fmtTabSemiBold.Get() : fmtPeer.Get(),
                 pxf(10.0f), pxf(8.0f), titleMaxW, pxf(20.0f), ink);

        bool isLan = (row.mode == L"LAN");
        COLORREF badgeFg = isLan ? good : (isPeer ? good : accent);
        COLORREF badgeBg = isLan ? goodPill : tint;
        std::wstring badgeLabel = isPeer ? (isOnline ? L"ONLINE" : L"OFFLINE") : row.mode;
        float badgeW = isPeer ? pxf(46.0f) : pxf(34.0f);
        float badgeH = pxf(15.0f);
        fillRoundRect(pxf(10.0f), pxf(30.0f), badgeW, badgeH, pxf(4.0f), badgeBg, badgeFg, 0.35f, 1.0f);
        drawText(badgeLabel, fmtBadge ? fmtBadge.Get() : fmtSmall.Get(), pxf(10.0f), pxf(29.5f),
                 badgeW, badgeH + pxf(0.5f), badgeFg, DWRITE_TEXT_ALIGNMENT_CENTER);

        std::wstring subText = isOnline ? L"Online" : L"Offline";
        drawText(subText, fmtSmall.Get(), pxf(10.0f) + badgeW + pxf(6.0f), pxf(28.5f),
                 std::max(pxf(30.0f), float(bw) - (pxf(20.0f) + badgeW)), pxf(18.0f),
                 isOnline ? greenDot : redDot);

        // Bottom row: [Connect] [Star] [⋮ Menu]
        float menuW = pxf(20.0f);
        float menuH = pxf(25.0f);
        float menuX = float(bw) - pxf(8.0f) - menuW;
        float menuY = float(bh) - pxf(10.0f) - menuH;
        fillRoundRect(menuX, menuY, menuW, menuH, pxf(7.0f), bg, line, 0.75f, 1.0f);
        {
            auto dotMenuBr = makeBrush(hot ? ink : muted);
            float mcx = menuX + menuW * 0.5f;
            float mcy = menuY + menuH * 0.5f;
            float dr = std::max(1.1f, pxf(1.45f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mcx, mcy - pxf(4.6f)), dr, dr), dotMenuBr.Get());
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mcx, mcy), dr, dr), dotMenuBr.Get());
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mcx, mcy + pxf(4.6f)), dr, dr), dotMenuBr.Get());
        }

        float starW = pxf(24.0f);
        float starH = pxf(25.0f);
        float starX = menuX - pxf(3.0f) - starW;
        float starY = menuY;
        COLORREF starBg = row.favorite ? (darkMode ? RGB(56, 44, 18) : RGB(254, 243, 199)) : bg;
        COLORREF starEdge = row.favorite ? goldCol : line;
        fillRoundRect(starX, starY, starW, starH, pxf(7.0f), starBg, starEdge, row.favorite ? 0.85f : 0.8f, 1.0f);
        drawStarIcon(starX + starW * 0.5f, starY + starH * 0.5f, pxf(5.6f), row.favorite,
                     row.favorite ? goldCol : muted);

        float btnX = pxf(10.0f);
        float btnY = starY;
        float btnW = std::max(pxf(56.0f), starX - pxf(6.0f) - btnX);
        float btnH = pxf(25.0f);
        std::wstring btnText = L"Connect";
        if (isPeer) {
            const auto &peer = peers[row.peerIndex];
            if (!peer.available) btnText = peer.canWake ? peerActionLabel(peer) : L"Offline";
            else btnText = peerActionLabel(peer);
        }
        auto *btnFmt = fmtTabSemiBold ? fmtTabSemiBold.Get() : fmtSemiBold.Get();
        if (isPeer && !peers[row.peerIndex].available && !peers[row.peerIndex].canWake) {
            fillRoundRect(btnX, btnY, btnW, btnH, pxf(7.0f), segTrack, line, 0.6f, 1.0f);
            drawText(btnText, btnFmt, btnX, btnY, btnW, btnH, muted, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else {
            COLORREF topC = pressed ? RGB(67, 56, 202) : hot ? RGB(109, 108, 246) : RGB(99, 102, 241);
            COLORREF botC = pressed ? RGB(55, 48, 163) : hot ? RGB(92, 92, 232) : RGB(79, 70, 229);
            fillGradientButton(btnX, btnY, btnW, btnH, pxf(7.0f), topC, botC, pressed ? 0.08f : 0.16f);
            drawText(btnText, btnFmt, btnX, btnY, btnW, btnH, accentText, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    } else {
        bool primary = (id == Copy || id == DirCopyBtn);
        const QrCode *qrToDraw =
            (id == QR && qr && !compact()) ? &*qr
            : (id == DirQrBtn && directQr)         ? &*directQr
                                                           : nullptr;
        if (qrToDraw) {
            int n = qrToDraw->getSize();
            if (n > 0) {
                if (darkMode) {
                    fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f), RGB(255, 255, 255),
                                  RGB(255, 255, 255), 0.0f, 0.0f);
                }
                const float inset = darkMode ? pxf(4.0f) : 0.0f;
                const float avail = std::max(1.0f, float(std::min<int>(bw, bh)) - inset * 2.0f);
                const float mod = avail / float(n);
                const float qx = (float(bw) - avail) * 0.5f;
                const float qy = (float(bh) - avail) * 0.5f;
                auto blk = makeBrush(RGB(18, 20, 24));
                const bool customFinders = (n >= 21);
                auto isFinder = [n](int x, int y) {
                    return (x < 7 && y < 7) || (x >= n - 7 && y < 7) || (x < 7 && y >= n - 7);
                };
                ComPtr<ID2D1RoundedRectangleGeometry> clipGeom;
                ComPtr<ID2D1Layer> clipLayer;
                bool pushedClip = false;
                if (theme.d2dFactory &&
                    SUCCEEDED(theme.d2dFactory->CreateRoundedRectangleGeometry(
                        D2D1::RoundedRect(D2D1::RectF(qx, qy, qx + avail, qy + avail), 2.5f * mod, 2.5f * mod),
                        &clipGeom)) &&
                    SUCCEEDED(rt->CreateLayer(nullptr, &clipLayer))) {
                    rt->PushLayer(D2D1::LayerParameters(D2D1::RectF(qx, qy, qx + avail, qy + avail), clipGeom.Get()),
                                  clipLayer.Get());
                    pushedClip = true;
                }
                rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                const float pad = 0.2f;
                for (int j = 0; j < n; ++j)
                    for (int i = 0; i < n; ++i) {
                        if (customFinders && isFinder(i, j))
                            continue;
                        if (qrToDraw->getModule(i, j)) {
                            rt->FillRectangle(
                                D2D1::RectF(qx + float(i) * mod - pad, qy + float(j) * mod - pad,
                                            qx + float(i + 1) * mod + pad, qy + float(j + 1) * mod + pad),
                                blk.Get());
                        }
                    }
                if (customFinders && theme.d2dFactory) {
                    enum class OuterCorner { TopLeft, TopRight, BottomLeft };
                    auto makeOneCornerPath = [&](float l, float t, float r, float b, OuterCorner corner,
                                                 float rad) -> ComPtr<ID2D1PathGeometry> {
                        ComPtr<ID2D1PathGeometry> geom;
                        if (FAILED(theme.d2dFactory->CreatePathGeometry(&geom)))
                            return nullptr;
                        ComPtr<ID2D1GeometrySink> sink;
                        if (FAILED(geom->Open(&sink)))
                            return nullptr;
                        D2D1_SIZE_F arcSize = D2D1::SizeF(rad, rad);
                        if (corner == OuterCorner::TopLeft) {
                            sink->BeginFigure(D2D1::Point2F(l + rad, t), D2D1_FIGURE_BEGIN_FILLED);
                            sink->AddLine(D2D1::Point2F(r, t));
                            sink->AddLine(D2D1::Point2F(r, b));
                            sink->AddLine(D2D1::Point2F(l, b));
                            sink->AddLine(D2D1::Point2F(l, t + rad));
                            sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(l + rad, t), arcSize, 0.0f,
                                                          D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                        } else if (corner == OuterCorner::TopRight) {
                            sink->BeginFigure(D2D1::Point2F(l, t), D2D1_FIGURE_BEGIN_FILLED);
                            sink->AddLine(D2D1::Point2F(r - rad, t));
                            sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(r, t + rad), arcSize, 0.0f,
                                                          D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                            sink->AddLine(D2D1::Point2F(r, b));
                            sink->AddLine(D2D1::Point2F(l, b));
                        } else {
                            sink->BeginFigure(D2D1::Point2F(l, t), D2D1_FIGURE_BEGIN_FILLED);
                            sink->AddLine(D2D1::Point2F(r, t));
                            sink->AddLine(D2D1::Point2F(r, b));
                            sink->AddLine(D2D1::Point2F(l + rad, b));
                            sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(l, b - rad), arcSize, 0.0f,
                                                          D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                        }
                        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                        sink->Close();
                        return geom;
                    };
                    ComPtr<ID2D1StrokeStyle> miterStyle;
                    theme.d2dFactory->CreateStrokeStyle(
                        D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT,
                                                    D2D1_LINE_JOIN_MITER, 10.0f),
                        nullptr, 0, &miterStyle);
                    struct FinderSpec {
                        int fx, fy;
                        OuterCorner corner;
                    };
                    const FinderSpec finders[3] = {
                        {0, 0, OuterCorner::TopLeft},
                        {n - 7, 0, OuterCorner::TopRight},
                        {0, n - 7, OuterCorner::BottomLeft},
                    };
                    for (const auto &f : finders) {
                        const float bx = qx + float(f.fx) * mod;
                        const float by = qy + float(f.fy) * mod;
                        if (auto ring = makeOneCornerPath(bx + 0.5f * mod, by + 0.5f * mod, bx + 6.5f * mod,
                                                          by + 6.5f * mod, f.corner, 2.0f * mod)) {
                            rt->DrawGeometry(ring.Get(), blk.Get(), mod, miterStyle.Get());
                        }
                        if (auto core = makeOneCornerPath(bx + 2.0f * mod, by + 2.0f * mod, bx + 5.0f * mod,
                                                          by + 5.0f * mod, f.corner, 1.0f * mod)) {
                            rt->FillGeometry(core.Get(), blk.Get());
                        }
                    }
                }
                if (pushedClip) {
                    rt->PopLayer();
                }
            }
        } else if (id == WanCopyIdBtn) {
            if (hot || pressed) {
                COLORREF fill = wanCopied ? goodPill : pressed ? tint : btnHover;
                fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(6.0f), fill, wanCopied ? good : line,
                              wanCopied ? 0.6f : 0.0f, 1.0f);
            }
            if (wanCopied) {
                drawCheckIcon(float(bw) * 0.5f, float(bh) * 0.5f, good);
            } else {
                drawCopyIcon(float(bw) * 0.5f, float(bh) * 0.5f, hot ? ink : muted);
            }
        } else if (id == WanRegenBtn) {
            COLORREF fill = !enabled ? bg : pressed ? tint : hot ? btnHover : bg;
            COLORREF edge = !enabled ? line : hot ? accent : line;
            fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(9.0f), fill, edge, 1.0f, 1.0f);
            drawRotateIcon(float(bw) * 0.5f, float(bh) * 0.5f, enabled ? (hot ? accent : ink) : muted);
        } else if (id == WanPinBox) {
            COLORREF fill = wanPinCopied ? goodPill : pressed ? tint : hot ? btnHover : bg;
            COLORREF edge = wanPinCopied ? good : hot ? accent : line;
            COLORREF fg = wanPinCopied ? goodText : ink;
            fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(9.0f), fill, edge, 1.0f, 1.0f);
            auto *tf = fmtPin ? fmtPin.Get() : (fmtMono ? fmtMono.Get() : fmtSemiBold.Get());
            drawText(controls[id].text, wanPinCopied ? fmtSmall.Get() : tf, 0.0f, 0.0f, float(bw), float(bh), fg,
                     DWRITE_TEXT_ALIGNMENT_CENTER);
        } else if (id == WanConnectBtn) {
            COLORREF topC = pressed ? RGB(67, 56, 202) : hot ? RGB(109, 108, 246) : RGB(99, 102, 241);
            COLORREF botC = pressed ? RGB(55, 48, 163) : hot ? RGB(92, 92, 232) : RGB(79, 70, 229);
            fillGradientButton(0.0f, 0.0f, float(bw), float(bh), pxf(9.0f), topC, botC, pressed ? 0.08f : 0.16f);
            drawText(controls[id].text, fmtSemiBold.Get(), 0.0f, 0.0f, float(bw), float(bh), accentText,
                     DWRITE_TEXT_ALIGNMENT_CENTER);
        } else {
            auto name = controls[id].text;
            bool copied = (id == Copy && tsCopied) || (id == DirCopyBtn && directCopied);
            COLORREF fg = !enabled ? muted : primary ? accentText : ink;
            if (primary && enabled) {
                ensureShadows();
                drawNineSliceShadow(copied ? greenGlowBmp.Get() : btnGlowBmp.Get(), 0.0f, 0.0f, float(bw), float(bh),
                                    px(9), std::max(3, px(5)), pxf(1.5f));
                COLORREF topC = copied   ? RGB(36, 162, 76)
                              : pressed  ? RGB(67, 56, 202)
                              : hot      ? RGB(109, 108, 246)
                                         : RGB(99, 102, 241);
                COLORREF botC = copied   ? RGB(54, 188, 96)
                              : pressed  ? RGB(55, 48, 163)
                              : hot      ? RGB(92, 92, 232)
                                         : RGB(79, 70, 229);
                fillGradientButton(0.0f, 0.0f, float(bw), float(bh), pxf(9.0f), topC, botC, pressed ? 0.08f : 0.16f);
            } else {
                COLORREF fill = !enabled ? bg : pressed ? tint : hot ? btnHover : card;
                COLORREF edge = !enabled ? line : hot ? muted : line;
                fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(9.0f), fill, edge, 1.0f, 1.0f);
            }
            if (primary) {
                float tw = measureTextWidth(name, fmtSemiBold.Get());
                float iconW = pxf(14.0f), gap = pxf(6.0f);
                float totalW = iconW + gap + tw;
                float startX = std::max(pxf(10.0f), (float(bw) - totalW) * 0.5f);
                if (copied)
                    drawCheckIcon(startX + iconW * 0.5f, float(bh) * 0.5f, fg);
                else
                    drawLinkIcon(startX + iconW * 0.5f, float(bh) * 0.5f, fg);
                drawText(name, fmtSemiBold.Get(), startX + iconW + gap, 0.0f, float(bw) - (startX + iconW + gap) - pxf(6.0f),
                         float(bh), fg);
            } else {
                drawText(name, fmtSemiBold.Get(), 0.0f, 0.0f, float(bw), float(bh), fg,
                         DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
    }

    if (keyboardFocus && id == focused && GetFocus() == window) {
        auto brush = makeBrush(accent);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(1, 1, float(bw)-1, float(bh)-1), px(5), px(5)),
                                 brush.Get(), pxf(2));
    }
}

void discardPanelTarget() {
    cardShadowBmp.Reset();
    btnGlowBmp.Reset();
    greenGlowBmp.Reset();
    compactGlowBmp.Reset();
    theme.hwndRT.Reset();
}

void paint() {
    PAINTSTRUCT ps{};
    BeginPaint(window, &ps);
    RECT client{};
    GetClientRect(window, &client);
    if (!theme.hwndRT && theme.d2dFactory && client.right && client.bottom) {
        auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96, 96);
        auto hwndProps = D2D1::HwndRenderTargetProperties(window, D2D1::SizeU(client.right, client.bottom));
        theme.d2dFactory->CreateHwndRenderTarget(props, hwndProps, &theme.hwndRT);
        theme.drawingPanel = true;
        applyTextRenderingParams();
    }
    if (auto *rt = theme.hwndRT.Get()) {
        theme.drawingPanel = true;
        rt->BeginDraw();
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->Clear(d2dColor(bg));
        float topY = float(px(kHeaderH)), botY = float(px(height - kFooterH));
        rt->PushAxisAlignedClip(D2D1::RectF(0, topY, float(client.right), botY), D2D1_ANTIALIAS_MODE_ALIASED);
        rt->SetTransform(D2D1::Matrix3x2F::Translation(0, float(-scrollY)));
        ensureShadows();

        if (settingsOpen) {
            float borderAlpha = highContrast ? 1.0f : darkMode ? 0.72f : 1.0f;
            auto divBr = makeBrush(dividerLine);
            const float cw = float(width - 40);
            const float availW = float(width - 72);
            const float saveBtnW = 90.0f;
            const float editBoxW = std::max(140.0f, availW - saveBtnW - 10.0f);

            // Card 1: Startup & Access (y = 78, h = 148)
            drawText(L"Startup & Access", fmtMedium.Get(), pxf(22.0f), pxf(54.0f), pxf(cw), pxf(20.0f), muted);
            drawNineSliceShadow(cardShadowBmp.Get(), pxf(20.0f), pxf(78.0f), pxf(cw), pxf(148.0f),
                                px(14), std::max(4, px(7)), pxf(2.0f));
            fillRoundRect(pxf(20.0f), pxf(78.0f), pxf(cw), pxf(148.0f), pxf(14.0f), card, line, borderAlpha);
            drawText(L"Launch at login", fmtHost.Get(), pxf(36.0f), pxf(86.0f), pxf(300.0f), pxf(20.0f), ink);
            drawText(L"Start AnyMoon automatically with Windows", fmtSmall.Get(), pxf(36.0f), pxf(106.0f), pxf(340.0f), pxf(18.0f), muted);
            rt->DrawLine(D2D1::Point2F(pxf(36.0f), pxf(129.0f)), D2D1::Point2F(pxf(float(width - 36)), pxf(129.0f)), divBr.Get(), 1.0f);
            drawText(L"Remote Unlock", fmtHost.Get(), pxf(36.0f), pxf(133.0f), pxf(220.0f), pxf(20.0f), ink);
            drawText(L"Lock screen & UAC access", fmtSmall.Get(), pxf(36.0f), pxf(152.0f), pxf(240.0f), pxf(16.0f), muted);
            fillRoundRect(pxf(36.0f), pxf(180.0f), pxf(editBoxW), pxf(32.0f), pxf(8.0f), bg, line, 1.0f, 1.0f);

            // Card 2: Security & Password (y = 264, h = 152)
            drawText(L"Security & Password", fmtMedium.Get(), pxf(22.0f), pxf(240.0f), pxf(cw), pxf(20.0f), muted);
            drawNineSliceShadow(cardShadowBmp.Get(), pxf(20.0f), pxf(264.0f), pxf(cw), pxf(152.0f),
                                px(14), std::max(4, px(7)), pxf(2.0f));
            fillRoundRect(pxf(20.0f), pxf(264.0f), pxf(cw), pxf(152.0f), pxf(14.0f), card, line, borderAlpha);
            fillRoundRect(pxf(36.0f), pxf(278.0f), pxf(editBoxW), pxf(32.0f), pxf(8.0f), bg, line, 1.0f, 1.0f);
            rt->DrawLine(D2D1::Point2F(pxf(36.0f), pxf(359.0f)), D2D1::Point2F(pxf(float(width - 36)), pxf(359.0f)), divBr.Get(), 1.0f);
            drawText(L"Trusted Favorites", fmtHost.Get(), pxf(36.0f), pxf(366.0f), pxf(300.0f), pxf(20.0f), ink);
            drawText(L"Allow starred devices without Accept popup", fmtSmall.Get(), pxf(36.0f), pxf(386.0f), pxf(340.0f), pxf(18.0f), muted);

            // Card 3: Performance & Controls (y = 454, h = 186)
            drawText(L"Performance & Controls", fmtMedium.Get(), pxf(22.0f), pxf(430.0f), pxf(cw), pxf(20.0f), muted);
            drawNineSliceShadow(cardShadowBmp.Get(), pxf(20.0f), pxf(454.0f), pxf(cw), pxf(186.0f),
                                px(14), std::max(4, px(7)), pxf(2.0f));
            fillRoundRect(pxf(20.0f), pxf(454.0f), pxf(cw), pxf(186.0f), pxf(14.0f), card, line, borderAlpha);
            drawText(L"Default Video Quality", fmtHost.Get(), pxf(36.0f), pxf(464.0f), pxf(300.0f), pxf(20.0f), ink);
            rt->DrawLine(D2D1::Point2F(pxf(36.0f), pxf(526.0f)), D2D1::Point2F(pxf(float(width - 36)), pxf(526.0f)), divBr.Get(), 1.0f);
            drawText(L"Full Control (Mouse & Keyboard)", fmtRegular.Get(), pxf(36.0f), pxf(536.0f), pxf(320.0f), pxf(22.0f), ink);
            drawText(L"Clipboard Sync", fmtRegular.Get(), pxf(36.0f), pxf(574.0f), pxf(320.0f), pxf(22.0f), ink);
            drawText(L"Remote Audio", fmtRegular.Get(), pxf(36.0f), pxf(612.0f), pxf(320.0f), pxf(22.0f), ink);

            // Card 4: Appearance & Data (y = 678, h = 104)
            drawText(L"Appearance & Data", fmtMedium.Get(), pxf(22.0f), pxf(654.0f), pxf(cw), pxf(20.0f), muted);
            drawNineSliceShadow(cardShadowBmp.Get(), pxf(20.0f), pxf(678.0f), pxf(cw), pxf(104.0f),
                                px(14), std::max(4, px(7)), pxf(2.0f));
            fillRoundRect(pxf(20.0f), pxf(678.0f), pxf(cw), pxf(104.0f), pxf(14.0f), card, line, borderAlpha);
            drawText(L"Theme", fmtHost.Get(), pxf(36.0f), pxf(684.0f), pxf(300.0f), pxf(20.0f), ink);

            // Card 5: Self-Hosted Server (y = 818, h = 88)
            const float urlEditW = std::max(120.0f, float(width - 72) - 90.0f - 68.0f - 16.0f);
            drawText(L"Self-Hosted Server", fmtMedium.Get(), pxf(22.0f), pxf(794.0f), pxf(cw), pxf(20.0f), muted);
            drawNineSliceShadow(cardShadowBmp.Get(), pxf(20.0f), pxf(818.0f), pxf(cw), pxf(88.0f),
                                px(14), std::max(4, px(7)), pxf(2.0f));
            fillRoundRect(pxf(20.0f), pxf(818.0f), pxf(cw), pxf(88.0f), pxf(14.0f), card, line, borderAlpha);
            drawText(L"Server URL (WSS)", fmtHost.Get(), pxf(36.0f), pxf(826.0f), pxf(300.0f), pxf(18.0f), ink);
            drawText(L"Using built-in default unless you enter your own server", fmtSmall.Get(), pxf(36.0f), pxf(843.0f), pxf(340.0f), pxf(14.0f), muted);
            fillRoundRect(pxf(36.0f), pxf(860.0f), pxf(urlEditW), pxf(32.0f), pxf(8.0f), bg, line, 1.0f, 1.0f);

            rt->SetTransform(D2D1::Matrix3x2F::Identity());
            for (int id : {SetLoginToggle, SetUnlockToggle, SetAliasSaveBtn,
                           SetPinKeepBtn, SetPinCustomBtn, SetPinRotateBtn, SetPinSaveBtn, SetTrustedFavToggle,
                           SetQualityAutoBtn, SetQualityHdBtn, SetQualityEcoBtn,
                           SetAllowControlToggle, SetClipboardToggle, SetAudioToggle,
                           SetThemeSysBtn, SetThemeDarkBtn, SetThemeLightBtn, SetClearRecentsBtn, SetUrlDefaultBtn, SetUrlSaveBtn})
                drawControl(id);

            // Thin vertical overlay scrollbar for Settings page (reset transform from last drawControl!)
            rt->SetTransform(D2D1::Matrix3x2F::Identity());
            int maxSc = maxContentScroll();
            if (maxSc > 0) {
                float viewH = botY - topY;
                float totalH = pxf(float(totalContentHeight()));
                float trackPad = pxf(6.0f);
                float trackH = std::max(pxf(18.0f), viewH - trackPad * 2.0f);
                float thumbH = std::max(pxf(26.0f), trackH * (viewH / totalH));
                float thumbTop = topY + trackPad + (float(scrollY) / float(maxSc)) * (trackH - thumbH);
                float barW = pxf(4.5f);
                float barX = pxf(float(width)) - pxf(9.0f);
                auto sbr = makeBrush(muted, 0.36f);
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(barX, thumbTop, barX + barW, thumbTop + thumbH), barW * 0.5f, barW * 0.5f),
                    sbr.Get());
            }
            rt->PopAxisAlignedClip();
        } else {
        // Share This PC card with smooth animated height & Gaussian soft shadow
        float cardTopF = 82.0f;
        float cardH = currentCardH;
        float borderAlpha = highContrast ? 1.0f : darkMode ? 0.72f : 1.0f;
        drawNineSliceShadow(cardShadowBmp.Get(), pxf(20.0f), pxf(cardTopF), pxf(float(width - 40)), pxf(cardH),
                            px(14), std::max(4, px(7)), pxf(2.0f));
        fillRoundRect(pxf(20.0f), pxf(cardTopF), pxf(float(width - 40)), pxf(cardH), pxf(14.0f), card, line,
                      borderAlpha);
        if (shareTab == ShareTab::Tailscale) {
            drawLaptopTile(pxf(36.0f), pxf(cardTopF + 15.0f), pxf(40.0f), pxf(40.0f), pxf(10.0f), false,
                           model.deviceType == "desktop");
        } else if (shareTab == ShareTab::Direct && model.directEnabled && cardH >= 120.0f) {
            auto divBr = makeBrush(dividerLine);
            const float divY = cardTopF + (model.directError.empty() ? 61.0f : 103.0f);
            rt->DrawLine(D2D1::Point2F(pxf(36.0f), pxf(divY)),
                            D2D1::Point2F(pxf(float(width - 36)), pxf(divY)), divBr.Get(), 1.0f);
        } else if (shareTab == ShareTab::Wan && cardH >= 96.0f) {
            // Rounded inset box holding Device ID + embedded copy icon inside Card 1
            const int pinBoxW = 84;
            const int pinBoxX = width - 36 - pinBoxW;
            const int pinLblW = 62;
            const int pinLblX = pinBoxX - 6 - pinLblW;
            const int regenW = 36;
            const int regenX = pinLblX - 14 - regenW;
            const int idBoxW = std::max(140, regenX - 6 - 36);
            fillRoundRect(pxf(36.0f), pxf(cardTopF + 60.0f), pxf(float(idBoxW)), pxf(36.0f), pxf(9.0f),
                          bg, wanCopied ? good : line, 1.0f, 1.0f);

            // Separate Card 2 underneath Your Device ID: Connect to Remote PC
            const float connectCardTopF = cardTopF + cardH + 14.0f;
            const float connectCardH = 88.0f;
            drawNineSliceShadow(cardShadowBmp.Get(), pxf(20.0f), pxf(connectCardTopF), pxf(float(width - 40)),
                                pxf(connectCardH), px(14), std::max(4, px(7)), pxf(2.0f));
            fillRoundRect(pxf(20.0f), pxf(connectCardTopF), pxf(float(width - 40)), pxf(connectCardH), pxf(14.0f),
                          card, line, borderAlpha);
            // Rounded input frame around the inline wanIdEdit box inside Card 2
            const float connectBtnW = 104.0f;
            const float editW = std::max(140.0f, float(width - 72) - connectBtnW - 10.0f);
            fillRoundRect(pxf(36.0f), pxf(connectCardTopF + 40.0f), pxf(editW), pxf(34.0f), pxf(9.0f),
                          bg, line, 1.0f, 1.0f);
        }

        // Recent Connections empty-state container (only when empty; otherwise each item is its own card!)
        if (displayRows.empty()) {
            drawNineSliceShadow(cardShadowBmp.Get(), pxf(20.0f), pxf(float(deviceTop())), pxf(float(width - 40)),
                                pxf(float(devicesCardHeight())), px(14), std::max(4, px(7)), pxf(2.0f));
            fillRoundRect(pxf(20.0f), pxf(float(deviceTop())), pxf(float(width - 40)),
                          pxf(float(devicesCardHeight())), pxf(14.0f), card, line, borderAlpha);
        }

        drawControl(SectionLabel);
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->PushAxisAlignedClip(D2D1::RectF(0, float(px(82)-scrollY), float(client.right),
                                            pxf(82 + cardH)-scrollY), D2D1_ANTIALIAS_MODE_ALIASED);
        for (int id : {HostLabel, HintLabel, Copy, QR, TsOpenConsole, TsCopyAiBtn, DirectTitle, DirToggle,
                       DirectSubtitle, DirCopyAiBtn, DirPortPill, DirAddrCombo, NoInterface, DirCopyBtn, DirResetBtn,
                       DirQrBtn, WanTitle, WanServerBtn, WanToggle, WanSubtitle, WanIdValue,
                       WanCopyIdBtn, WanPinLabel, WanPinBox, WanRegenBtn})
            drawControl(id);
        rt->PopAxisAlignedClip();
        drawControl(WanConnectLabel);
        drawControl(WanConnectBtn);
        drawControl(PeersTitle);
        drawControl(SearchToggleBtn);
        drawControl(FavFilterBtn);
        drawControl(EmptyLabel);
        {
            // Clip horizontal Recent Connections carousel cleanly to card area (x = 18..width-18)
            rt->SetTransform(D2D1::Matrix3x2F::Identity());
            const float rowTopPx = pxf(float(deviceTop())) - float(scrollY) - pxf(4.0f);
            const float rowBotPx = rowTopPx + pxf(float(devicesCardHeight())) + pxf(14.0f);
            rt->PushAxisAlignedClip(D2D1::RectF(pxf(18.0f), rowTopPx, pxf(float(width - 18)), rowBotPx),
                                    D2D1_ANTIALIAS_MODE_ALIASED);
            for (int id = FirstPeer; id < int(controls.size()); ++id) drawControl(id);
            rt->PopAxisAlignedClip();

            // Thin horizontal overlay pill scrollbar under the cards when > 3 cards
            int maxRx = maxRecentsScrollX();
            if (maxRx > 0) {
                float trackL = pxf(24.0f);
                float trackW = pxf(float(width - 48));
                float totalW = trackW + float(maxRx);
                float thumbW = std::max(pxf(36.0f), trackW * (trackW / totalW));
                float thumbL = trackL + (float(recentsScrollX) / float(maxRx)) * (trackW - thumbW);
                float barY = pxf(float(deviceTop() + devicesCardHeight() + 6)) - float(scrollY);
                float barH = pxf(4.0f);
                auto sbr = makeBrush(muted, 0.36f);
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(thumbL, barY, thumbL + thumbW, barY + barH), barH * 0.5f, barH * 0.5f),
                    sbr.Get());
            }
        }
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        // Thin Direct2D overlay pill scrollbar on right edge when middle content overflows
        int maxSc = maxContentScroll();
        if (maxSc > 0) {
            float viewH = botY - topY;
            float totalH = pxf(float(totalContentHeight()));
            float trackPad = pxf(6.0f);
            float trackH = std::max(pxf(18.0f), viewH - trackPad * 2.0f);
            float thumbH = std::max(pxf(26.0f), trackH * (viewH / totalH));
            float thumbTop = topY + trackPad + (float(scrollY) / float(maxSc)) * (trackH - thumbH);
            float barW = pxf(4.5f);
            float barX = pxf(float(width)) - pxf(9.0f);
            auto sbr = makeBrush(muted, 0.36f);
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(barX, thumbTop, barX + barW, thumbTop + thumbH), barW * 0.5f, barW * 0.5f),
                sbr.Get());
        }
        rt->PopAxisAlignedClip();
        } // end !settingsOpen

        // Fixed header far-left unified [AnyMoon] brand pill (or [<- Back] + [AnyMoon] in Settings)
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        {
            const float bx = settingsOpen ? 102.0f : 16.0f;
            constexpr float kBrandW = 104.0f, kBrandH = 26.0f;
            fillRoundRect(pxf(bx), pxf(11.0f), pxf(kBrandW), pxf(kBrandH), pxf(8.0f), segSelected, line,
                          highContrast ? 1.0f : darkMode ? 0.85f : 0.45f, 1.0f);
        }

        // Fixed footer divider
        {
            auto dbr = makeBrush(line);
            float fy = botY + 0.5f;
            rt->DrawLine(D2D1::Point2F(0.0f, fy), D2D1::Point2F(pxf(float(width)), fy), dbr.Get(), 1.0f);
        }

        for (int id : {SettingsBackBtn, TabWan, WinMinBtn, WinCloseBtn, FooterVersion, StatusLabel, SettingsBtn})
            drawControl(id);
        if (rt->EndDraw() == D2DERR_RECREATE_TARGET) {
            discardPanelTarget();
            InvalidateRect(window, nullptr, FALSE);
        }
    }
    theme.drawingPanel = false;
    EndPaint(window, &ps);
}

} // namespace panel_ui
