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

static void drawHistoryIcon(float cx, float cy, float r, COLORREF col) {
    auto br = makeBrush(col);
    auto st = roundStroke();
    float sw = std::max(1.2f, pxf(1.3f));
    theme.drawingTarget()->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), br.Get(), sw);
    theme.drawingTarget()->DrawLine(D2D1::Point2F(cx, cy - r * 0.55f), D2D1::Point2F(cx, cy), br.Get(), sw, st.Get());
    theme.drawingTarget()->DrawLine(D2D1::Point2F(cx, cy), D2D1::Point2F(cx + r * 0.48f, cy + r * 0.25f), br.Get(), sw, st.Get());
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
        COLORREF fill = pressed ? (darkMode ? RGB(15, 58, 56) : RGB(204, 240, 238))
                        : hot   ? (darkMode ? RGB(14, 52, 50) : RGB(218, 244, 242))
                                : tint;
        COLORREF edge = hot ? accent : (darkMode ? RGB(20, 110, 105) : RGB(153, 218, 214));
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
    } else if (id == SetClearRecentsBtn || id == DisconnectBtn ||
               id == ConnDiscBtn0 || id == ConnDiscBtn1 || id == ConnDiscBtn2 || id == ConnDiscBtn3) {
        COLORREF redFg = darkMode ? RGB(248, 113, 113) : RGB(220, 38, 38);
        COLORREF fill = pressed ? (darkMode ? RGB(68, 28, 34) : RGB(254, 226, 226))
                        : hot   ? (darkMode ? RGB(54, 24, 30) : RGB(254, 242, 242))
                                : bg;
        fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f), fill, redFg, hot ? 0.75f : 0.45f, 1.0f);
        drawText(controls[id].text, fmtTabSemiBold.Get(), 0.0f, 0.0f, float(bw), float(bh), redFg,
                 DWRITE_TEXT_ALIGNMENT_CENTER);
    } else if (id == SuggestBtn0 || id == SuggestBtn1 || id == SuggestBtn2) {
        size_t sIdx = size_t(id - SuggestBtn0);
        if (sIdx < idSuggestions.size()) {
            const auto &s = idSuggestions[sIdx];
            const COLORREF greenDot = darkMode ? RGB(52, 211, 153) : RGB(16, 185, 129);
            const COLORREF redDot = darkMode ? RGB(248, 113, 113) : RGB(239, 68, 68);
            const COLORREF goldCol = darkMode ? RGB(251, 191, 36) : RGB(217, 119, 6);
            auto it = recentOnlineState.find(s.key);
            bool isOnline = (it != recentOnlineState.end() && it->second == 1);

            if (hot || pressed) {
                fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f),
                              pressed ? tint : (darkMode ? RGB(15, 52, 50) : RGB(230, 246, 245)),
                              accent, hot ? 0.65f : 0.45f, 1.0f);
            }

            // Online / Offline status dot with subtle halo
            float dotR = pxf(3.6f);
            float dotCx = pxf(14.0f);
            float dotCy = float(bh) * 0.5f;
            auto glowBr = makeBrush(isOnline ? greenDot : redDot, 0.22f);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), dotR + pxf(2.4f), dotR + pxf(2.4f)), glowBr.Get());
            auto dotBr = makeBrush(isOnline ? greenDot : redDot);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), dotR, dotR), dotBr.Get());

            // Bold formatted 9-digit Device ID
            float curX = pxf(26.0f);
            float idW = measureTextWidth(s.idFormatted, fmtTabSemiBold ? fmtTabSemiBold.Get() : fmtSemiBold.Get()) + pxf(4.0f);
            drawText(s.idFormatted, fmtTabSemiBold ? fmtTabSemiBold.Get() : fmtSemiBold.Get(),
                     curX, 0.0f, idW, float(bh), hot ? accent : ink);
            curX += idW + pxf(6.0f);

            // Right-side "Select" action pill
            float pillW = pxf(68.0f);
            float pillH = pxf(22.0f);
            float pillX = float(bw) - pxf(8.0f) - pillW;
            float pillY = (float(bh) - pillH) * 0.5f;
            fillRoundRect(pillX, pillY, pillW, pillH, pxf(6.0f),
                          hot ? accent : tint, accent, hot ? 1.0f : 0.35f, 1.0f);
            drawText(hot ? L"Select \u21B5" : L"Select", fmtSmall.Get(),
                     pillX, pillY, pillW, pillH, hot ? accentText : accent, DWRITE_TEXT_ALIGNMENT_CENTER);

            // Mode badge pill ("WAN" / "LAN") just left of Select pill
            float badgeW = pxf(34.0f);
            float badgeH = pxf(16.0f);
            float badgeX = pillX - pxf(8.0f) - badgeW;
            float badgeY = (float(bh) - badgeH) * 0.5f;
            bool isLan = (s.mode == L"LAN");
            COLORREF badgeFg = isLan ? good : accent;
            COLORREF badgeBg = isLan ? goodPill : tint;
            fillRoundRect(badgeX, badgeY, badgeW, badgeH, pxf(4.0f), badgeBg, badgeFg, 0.30f, 1.0f);
            drawText(s.mode, fmtBadge ? fmtBadge.Get() : fmtSmall.Get(),
                     badgeX, badgeY, badgeW, badgeH, badgeFg, DWRITE_TEXT_ALIGNMENT_CENTER);

            // Favorite star + saved PC name (or Online/Offline label) in the middle space
            float midRight = badgeX - pxf(6.0f);
            if (s.favorite && curX + pxf(14.0f) < midRight) {
                drawStarIcon(curX + pxf(5.0f), float(bh) * 0.5f, pxf(4.6f), true, goldCol);
                curX += pxf(14.0f);
            }
            if (curX + pxf(24.0f) < midRight) {
                std::wstring meta = !s.name.empty() ? s.name : (isOnline ? L"Online" : L"Previously connected");
                drawText(meta, fmtSmall.Get(), curX, 0.0f, midRight - curX, float(bh),
                         !s.name.empty() ? muted : (isOnline ? greenDot : muted));
            }
        }
    } else if (id == SetUrlDefaultBtn || id == SetRecBrowseBtn) {
        fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f),
                      pressed ? tint : hot ? btnHover : bg, line, 1.0f, 1.0f);
        drawText(controls[id].text, fmtTabSemiBold.Get(), 0.0f, 0.0f, float(bw), float(bh),
                 hot ? ink : muted, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else if (id == SetPinSaveBtn || id == SetAliasSaveBtn || id == SetUrlSaveBtn || id == SetRecSaveBtn) {
        COLORREF topC = pressed ? RGB(2, 112, 107) : hot ? RGB(6, 162, 154) : RGB(4, 146, 139);
        COLORREF botC = pressed ? RGB(2, 96, 92) : hot ? RGB(3, 142, 136) : RGB(3, 130, 124);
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
        const ULONGLONG nowMs = GetTickCount64();
        const bool isConn = !connectingCardKey.empty() && connectingCardKey == row.key && nowMs < connectingCardUntilMs;

        // Smooth hover scale-up animation (~+2.6dip expansion on all sides)
        float hoverT = 0.0f;
        if (auto it = cardHoverAnim.find(row.key); it != cardHoverAnim.end()) hoverT = it->second;
        if (isConn && hoverT < 0.7f) hoverT = 0.7f;
        const float expand = pxf(2.6f) * hoverT;
        const float x0 = -expand;
        const float y0 = -expand;
        const float cw = float(bw) + expand * 2.0f;
        const float ch = float(bh) + expand * 2.0f;
        const float rad = pxf(12.0f);

        // Online status
        bool isOnline = false;
        if (isPeer) {
            isOnline = peers[row.peerIndex].available && !stalePeers;
        } else {
            auto it = recentOnlineState.find(row.key);
            isOnline = (it != recentOnlineState.end() && it->second == 1);
        }

        // Card shadow + clean elevated card surface (clicking anywhere on the card connects)
        float borderAlpha = highContrast ? 1.0f : (hot || isConn) ? 0.95f : (darkMode ? 0.78f : 1.0f);
        COLORREF cardBg = isConn ? (darkMode ? RGB(14, 42, 42) : RGB(242, 251, 250))
                        : pressed ? tint
                        : hot     ? (darkMode ? RGB(26, 36, 56) : RGB(250, 253, 253))
                                  : card;
        COLORREF cardEdge = (hot || isConn) ? accent : line;
        drawNineSliceShadow(cardShadowBmp.Get(), x0, y0, cw, ch,
                            px(12), std::max(3, px(hot || isConn ? 7 : 5)), pxf(hot || isConn ? 2.6f : 1.4f));
        fillRoundRect(x0, y0, cw, ch, rad, cardBg, isConn ? cardBg : cardEdge, isConn ? 0.0f : borderAlpha,
                      hot ? 1.35f : 1.0f);

        // Animated sweeping teal border glow while connecting
        if (isConn) {
            const float phase = float((nowMs - connectingCardStartMs) % 1050ULL) / 1050.0f;
            const float ang = phase * 6.2831853f;
            const float pulse = 0.30f + 0.22f * (0.5f + 0.5f * std::sin(ang * 2.0f));
            // Subtle pulsing outer halo
            auto haloBr = makeBrush(accent, pulse);
            rt->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(x0 - pxf(1.0f), y0 - pxf(1.0f), x0 + cw + pxf(1.0f), y0 + ch + pxf(1.0f)),
                                  rad + pxf(1.0f), rad + pxf(1.0f)),
                haloBr.Get(), pxf(2.6f));
            // Rotating 3-stop gradient border traveling smoothly around the rounded perimeter
            const float cx = x0 + cw * 0.5f;
            const float cy = y0 + ch * 0.5f;
            const float rr = std::max(cw, ch) * 0.58f;
            const float dx = std::cos(ang) * rr;
            const float dy = std::sin(ang) * rr;
            D2D1_GRADIENT_STOP stops[3] = {
                {0.0f, d2dColor(accent, 0.14f)},
                {0.58f, d2dColor(accent, 0.92f)},
                {1.0f, d2dColor(RGB(45, 212, 191), 1.0f)},
            };
            ComPtr<ID2D1GradientStopCollection> coll;
            if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 3, &coll))) {
                ComPtr<ID2D1LinearGradientBrush> grad;
                auto props = D2D1::LinearGradientBrushProperties(
                    D2D1::Point2F(cx - dx, cy - dy), D2D1::Point2F(cx + dx, cy + dy));
                if (SUCCEEDED(rt->CreateLinearGradientBrush(props, coll.Get(), &grad))) {
                    rt->DrawRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(x0 + 0.75f, y0 + 0.75f, x0 + cw - 0.75f, y0 + ch - 0.75f), rad, rad),
                        grad.Get(), pxf(2.2f));
                }
            }
        }

        // Row 1 (Top): [Live Dot + Mode Badge] on left, [★ Star] [⋮ Menu] on right
        const float padX = pxf(11.0f) - expand * 0.25f;
        const float topY = pxf(9.0f) - expand * 0.35f;
        const float dotR = pxf(3.6f);
        const float dotCx = padX + dotR + pxf(1.0f);
        const float dotCy = topY + pxf(8.5f);
        const COLORREF dotCol = isConn ? accent : (isOnline ? greenDot : redDot);
        auto glowBr = makeBrush(dotCol, isConn ? 0.34f : 0.20f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), dotR + pxf(2.5f), dotR + pxf(2.5f)), glowBr.Get());
        auto dotBr = makeBrush(dotCol);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), dotR, dotR), dotBr.Get());

        bool isLan = (row.mode == L"LAN");
        COLORREF badgeFg = isLan ? good : (isPeer ? good : accent);
        COLORREF badgeBg = isLan ? goodPill : tint;
        std::wstring badgeLabel = isPeer ? (isOnline ? L"ONLINE" : L"OFFLINE") : row.mode;
        float badgeW = isPeer ? pxf(46.0f) : pxf(34.0f);
        float badgeH = pxf(16.0f);
        float badgeX = dotCx + dotR + pxf(6.5f);
        float badgeY = topY + pxf(0.5f);
        fillRoundRect(badgeX, badgeY, badgeW, badgeH, pxf(5.0f), badgeBg, badgeFg, 0.28f, 1.0f);
        drawText(badgeLabel, fmtBadge ? fmtBadge.Get() : fmtSmall.Get(), badgeX, badgeY,
                 badgeW, badgeH, badgeFg, DWRITE_TEXT_ALIGNMENT_CENTER);

        // Top-right minimal icon actions: [★] [⋮]
        float menuW = pxf(20.0f);
        float menuH = pxf(22.0f);
        float menuX = float(bw) - pxf(6.0f) - menuW + expand * 0.25f;
        float menuY = pxf(7.0f) - expand * 0.35f;
        if (hot) {
            fillRoundRect(menuX, menuY, menuW, menuH, pxf(6.0f), bg, line, 0.55f, 1.0f);
        }
        {
            auto dotMenuBr = makeBrush(hot ? ink : muted, hot ? 0.90f : 0.65f);
            float mcx = menuX + menuW * 0.5f;
            float mcy = menuY + menuH * 0.5f;
            float dr = std::max(1.05f, pxf(1.35f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mcx, mcy - pxf(4.2f)), dr, dr), dotMenuBr.Get());
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mcx, mcy), dr, dr), dotMenuBr.Get());
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mcx, mcy + pxf(4.2f)), dr, dr), dotMenuBr.Get());
        }

        float starW = pxf(22.0f);
        float starH = pxf(22.0f);
        float starX = menuX - pxf(2.0f) - starW;
        float starY = menuY;
        if (row.favorite || hot) {
            COLORREF starBg = row.favorite ? (darkMode ? RGB(56, 44, 18) : RGB(254, 243, 199)) : bg;
            COLORREF starEdge = row.favorite ? goldCol : line;
            fillRoundRect(starX, starY, starW, starH, pxf(6.0f), starBg, starEdge, row.favorite ? 0.75f : 0.55f, 1.0f);
        }
        drawStarIcon(starX + starW * 0.5f, starY + starH * 0.5f, pxf(5.2f), row.favorite,
                     row.favorite ? goldCol : (hot ? ink : muted));

        // Row 2 (Middle Focal Point): Bold PC Name or Formatted Device ID
        float midY = pxf(32.0f);
        float contentW = std::max(pxf(64.0f), float(bw) - pxf(22.0f) + expand * 0.5f);
        drawText(row.title, fmtHost ? fmtHost.Get() : fmtPeer.Get(),
                 padX, midY, contentW, pxf(21.0f), (hot || isConn) ? accent : ink);

        // Row 3 (Bottom Metadata): Connecting status / ID subtitle / Online-Offline + hover arrow
        float botRowY = pxf(53.0f) + expand * 0.2f;
        std::wstring subText;
        COLORREF subCol = muted;
        if (isConn) {
            subText = L"Connecting\u2026";
            subCol = accent;
        } else if (!row.subtitle.empty() && row.subtitle != row.title && row.subtitle != row.mode) {
            subText = row.subtitle;
            subCol = muted;
        } else {
            subText = isOnline ? L"Online" : L"Offline";
            subCol = isOnline ? greenDot : muted;
        }
        float arrowReserve = (hot && !isConn) ? pxf(16.0f) : 0.0f;
        drawText(subText, isConn ? fmtTabSemiBold.Get() : fmtSmall.Get(),
                 padX, botRowY, std::max(pxf(40.0f), contentW - arrowReserve), pxf(17.0f), subCol);
        if (hot && !isConn) {
            drawArrowUpRight(float(bw) - pxf(14.0f) + expand * 0.25f, botRowY + pxf(8.5f), accent);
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
            const ULONGLONG nowMs = GetTickCount64();
            const bool isBtnConn = (connectBtnAnimUntilMs > 0 && nowMs < connectBtnAnimUntilMs);
            COLORREF topC = isBtnConn ? RGB(3, 126, 120)
                          : pressed   ? RGB(2, 112, 107)
                          : hot       ? RGB(6, 162, 154)
                                      : RGB(4, 146, 139);
            COLORREF botC = isBtnConn ? RGB(2, 104, 99)
                          : pressed   ? RGB(2, 96, 92)
                          : hot       ? RGB(3, 142, 136)
                                      : RGB(3, 130, 124);
            const float rad = pxf(9.0f);
            fillGradientButton(0.0f, 0.0f, float(bw), float(bh), rad, topC, botC, pressed ? 0.08f : 0.16f);
            if (isBtnConn) {
                const float phase = float((nowMs - connectBtnAnimStartMs) % 1050ULL) / 1050.0f;
                const float ang = phase * 6.2831853f;
                const float pulse = 0.34f + 0.24f * (0.5f + 0.5f * std::sin(ang * 2.0f));
                auto haloBr = makeBrush(accent, pulse);
                rt->DrawRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(-pxf(1.5f), -pxf(1.5f), float(bw) + pxf(1.5f), float(bh) + pxf(1.5f)),
                                      rad + pxf(1.5f), rad + pxf(1.5f)),
                    haloBr.Get(), pxf(2.8f));
                const float cx = float(bw) * 0.5f;
                const float cy = float(bh) * 0.5f;
                const float rr = std::max(float(bw), float(bh)) * 0.58f;
                const float dx = std::cos(ang) * rr;
                const float dy = std::sin(ang) * rr;
                D2D1_GRADIENT_STOP stops[3] = {
                    {0.0f, d2dColor(accent, 0.18f)},
                    {0.58f, d2dColor(RGB(45, 212, 191), 0.95f)},
                    {1.0f, d2dColor(RGB(204, 251, 241), 1.0f)},
                };
                ComPtr<ID2D1GradientStopCollection> coll;
                if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 3, &coll))) {
                    ComPtr<ID2D1LinearGradientBrush> grad;
                    auto props = D2D1::LinearGradientBrushProperties(
                        D2D1::Point2F(cx - dx, cy - dy), D2D1::Point2F(cx + dx, cy + dy));
                    if (SUCCEEDED(rt->CreateLinearGradientBrush(props, coll.Get(), &grad))) {
                        rt->DrawRoundedRectangle(
                            D2D1::RoundedRect(D2D1::RectF(0.75f, 0.75f, float(bw) - 0.75f, float(bh) - 0.75f), rad, rad),
                            grad.Get(), pxf(2.3f));
                    }
                }
            }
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
                              : pressed  ? RGB(2, 112, 107)
                              : hot      ? RGB(6, 162, 154)
                                         : RGB(4, 146, 139);
                COLORREF botC = copied   ? RGB(54, 188, 96)
                              : pressed  ? RGB(2, 96, 92)
                              : hot      ? RGB(3, 142, 136)
                                         : RGB(3, 130, 124);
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

            // Card 1: Startup & Access (y = 78, h = 186)
            drawText(L"Startup & Access", fmtMedium.Get(), pxf(22.0f), pxf(54.0f), pxf(cw), pxf(20.0f), muted);
            drawNineSliceShadow(cardShadowBmp.Get(), pxf(20.0f), pxf(78.0f), pxf(cw), pxf(186.0f),
                                px(14), std::max(4, px(7)), pxf(2.0f));
            fillRoundRect(pxf(20.0f), pxf(78.0f), pxf(cw), pxf(186.0f), pxf(14.0f), card, line, borderAlpha);
            drawText(L"Launch at login", fmtHost.Get(), pxf(36.0f), pxf(86.0f), pxf(300.0f), pxf(20.0f), ink);
            drawText(L"Start AnyMoon automatically with Windows", fmtSmall.Get(), pxf(36.0f), pxf(106.0f), pxf(340.0f), pxf(18.0f), muted);
            rt->DrawLine(D2D1::Point2F(pxf(36.0f), pxf(129.0f)), D2D1::Point2F(pxf(float(width - 36)), pxf(129.0f)), divBr.Get(), 1.0f);
            drawText(L"Remote Unlock", fmtHost.Get(), pxf(36.0f), pxf(133.0f), pxf(220.0f), pxf(20.0f), ink);
            drawText(L"Lock screen & UAC access", fmtSmall.Get(), pxf(36.0f), pxf(152.0f), pxf(240.0f), pxf(16.0f), muted);
            rt->DrawLine(D2D1::Point2F(pxf(36.0f), pxf(175.0f)), D2D1::Point2F(pxf(float(width - 36)), pxf(175.0f)), divBr.Get(), 1.0f);
            drawText(L"Display Name", fmtHost.Get(), pxf(36.0f), pxf(181.0f), pxf(300.0f), pxf(18.0f), ink);
            drawText(L"Shown to remote PCs when you connect (default: Windows username)", fmtSmall.Get(), pxf(36.0f), pxf(199.0f), pxf(float(width - 72)), pxf(16.0f), muted);
            fillRoundRect(pxf(36.0f), pxf(220.0f), pxf(editBoxW), pxf(32.0f), pxf(8.0f), bg, line, 1.0f, 1.0f);

            // Card 2: Security & Password (y = 302, h = 152)
            drawText(L"Security & Password", fmtMedium.Get(), pxf(22.0f), pxf(278.0f), pxf(cw), pxf(20.0f), muted);
            drawNineSliceShadow(cardShadowBmp.Get(), pxf(20.0f), pxf(302.0f), pxf(cw), pxf(152.0f),
                                px(14), std::max(4, px(7)), pxf(2.0f));
            fillRoundRect(pxf(20.0f), pxf(302.0f), pxf(cw), pxf(152.0f), pxf(14.0f), card, line, borderAlpha);
            fillRoundRect(pxf(36.0f), pxf(316.0f), pxf(editBoxW), pxf(32.0f), pxf(8.0f), bg, line, 1.0f, 1.0f);
            rt->DrawLine(D2D1::Point2F(pxf(36.0f), pxf(397.0f)), D2D1::Point2F(pxf(float(width - 36)), pxf(397.0f)), divBr.Get(), 1.0f);
            drawText(L"Trusted Favorites", fmtHost.Get(), pxf(36.0f), pxf(404.0f), pxf(300.0f), pxf(20.0f), ink);
            drawText(L"Allow starred devices without Accept popup", fmtSmall.Get(), pxf(36.0f), pxf(424.0f), pxf(340.0f), pxf(18.0f), muted);

            // Card 3: Performance & Controls (y = 492, h = 186)
            drawText(L"Performance & Controls", fmtMedium.Get(), pxf(22.0f), pxf(468.0f), pxf(cw), pxf(20.0f), muted);
            drawNineSliceShadow(cardShadowBmp.Get(), pxf(20.0f), pxf(492.0f), pxf(cw), pxf(186.0f),
                                px(14), std::max(4, px(7)), pxf(2.0f));
            fillRoundRect(pxf(20.0f), pxf(492.0f), pxf(cw), pxf(186.0f), pxf(14.0f), card, line, borderAlpha);
            drawText(L"Default Video Quality", fmtHost.Get(), pxf(36.0f), pxf(502.0f), pxf(300.0f), pxf(20.0f), ink);
            rt->DrawLine(D2D1::Point2F(pxf(36.0f), pxf(564.0f)), D2D1::Point2F(pxf(float(width - 36)), pxf(564.0f)), divBr.Get(), 1.0f);
            drawText(L"Full Control (Mouse & Keyboard)", fmtRegular.Get(), pxf(36.0f), pxf(574.0f), pxf(320.0f), pxf(22.0f), ink);
            drawText(L"Clipboard Sync", fmtRegular.Get(), pxf(36.0f), pxf(612.0f), pxf(320.0f), pxf(22.0f), ink);
            drawText(L"Remote Audio", fmtRegular.Get(), pxf(36.0f), pxf(650.0f), pxf(320.0f), pxf(22.0f), ink);

            // Card 4: Appearance & Data (y = 716, h = 104)
            drawText(L"Appearance & Data", fmtMedium.Get(), pxf(22.0f), pxf(692.0f), pxf(cw), pxf(20.0f), muted);
            drawNineSliceShadow(cardShadowBmp.Get(), pxf(20.0f), pxf(716.0f), pxf(cw), pxf(104.0f),
                                px(14), std::max(4, px(7)), pxf(2.0f));
            fillRoundRect(pxf(20.0f), pxf(716.0f), pxf(cw), pxf(104.0f), pxf(14.0f), card, line, borderAlpha);
            drawText(L"Theme", fmtHost.Get(), pxf(36.0f), pxf(722.0f), pxf(300.0f), pxf(20.0f), ink);

            // Card 5: Self-Hosted Server (y = 856, h = 88)
            const float urlEditW = std::max(120.0f, float(width - 72) - 90.0f - 68.0f - 16.0f);
            drawText(L"Self-Hosted Server", fmtMedium.Get(), pxf(22.0f), pxf(832.0f), pxf(cw), pxf(20.0f), muted);
            drawNineSliceShadow(cardShadowBmp.Get(), pxf(20.0f), pxf(856.0f), pxf(cw), pxf(88.0f),
                                px(14), std::max(4, px(7)), pxf(2.0f));
            fillRoundRect(pxf(20.0f), pxf(856.0f), pxf(cw), pxf(88.0f), pxf(14.0f), card, line, borderAlpha);
            drawText(L"Server URL (WSS)", fmtHost.Get(), pxf(36.0f), pxf(864.0f), pxf(300.0f), pxf(18.0f), ink);
            drawText(L"Using built-in default unless you enter your own server", fmtSmall.Get(), pxf(36.0f), pxf(881.0f), pxf(340.0f), pxf(14.0f), muted);
            fillRoundRect(pxf(36.0f), pxf(898.0f), pxf(urlEditW), pxf(32.0f), pxf(8.0f), bg, line, 1.0f, 1.0f);

            // Card 6: Recordings & Screenshots (y = 974, h = 88)
            drawText(L"Recordings & Screenshots", fmtMedium.Get(), pxf(22.0f), pxf(950.0f), pxf(cw), pxf(20.0f), muted);
            drawNineSliceShadow(cardShadowBmp.Get(), pxf(20.0f), pxf(974.0f), pxf(cw), pxf(88.0f),
                                px(14), std::max(4, px(7)), pxf(2.0f));
            fillRoundRect(pxf(20.0f), pxf(974.0f), pxf(cw), pxf(88.0f), pxf(14.0f), card, line, borderAlpha);
            drawText(L"Save Folder", fmtHost.Get(), pxf(36.0f), pxf(982.0f), pxf(300.0f), pxf(18.0f), ink);
            drawText(L"Default: Documents\\AnyMoon Recorder", fmtSmall.Get(), pxf(36.0f), pxf(999.0f), pxf(340.0f), pxf(14.0f), muted);
            fillRoundRect(pxf(36.0f), pxf(1016.0f), pxf(urlEditW), pxf(32.0f), pxf(8.0f), bg, line, 1.0f, 1.0f);

            rt->SetTransform(D2D1::Matrix3x2F::Identity());
            for (int id : {SetLoginToggle, SetUnlockToggle, SetAliasSaveBtn,
                           SetPinKeepBtn, SetPinCustomBtn, SetPinRotateBtn, SetPinSaveBtn, SetTrustedFavToggle,
                           SetQualityAutoBtn, SetQualityHdBtn, SetQualityEcoBtn,
                           SetAllowControlToggle, SetClipboardToggle, SetAudioToggle,
                           SetThemeSysBtn, SetThemeDarkBtn, SetThemeLightBtn, SetClearRecentsBtn,
                           SetUrlDefaultBtn, SetUrlSaveBtn, SetRecBrowseBtn, SetRecSaveBtn})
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
            const float connectCardH = 88.0f + float(suggestExtraH());
            drawNineSliceShadow(cardShadowBmp.Get(), pxf(20.0f), pxf(connectCardTopF), pxf(float(width - 40)),
                                pxf(connectCardH), px(14), std::max(4, px(7)), pxf(2.0f));
            fillRoundRect(pxf(20.0f), pxf(connectCardTopF), pxf(float(width - 40)), pxf(connectCardH), pxf(14.0f),
                          card, line, borderAlpha);
            // Rounded input frame around the inline wanIdEdit box inside Card 2
            const float connectBtnW = 104.0f;
            const float editW = std::max(140.0f, float(width - 72) - connectBtnW - 10.0f);
            fillRoundRect(pxf(36.0f), pxf(connectCardTopF + 40.0f), pxf(editW), pxf(34.0f), pxf(9.0f),
                          bg, !idSuggestions.empty() ? accent : line, 1.0f, 1.0f);

            // Elevated dropdown container for previously connected ID suggestions
            if (!idSuggestions.empty()) {
                const int sc = std::min<int>(3, int(idSuggestions.size()));
                const float dropTopF = connectCardTopF + 82.0f;
                const float dropH = 24.0f + float(sc) * 38.0f + 4.0f;
                fillRoundRect(pxf(36.0f), pxf(dropTopF), pxf(float(width - 72)), pxf(dropH), pxf(10.0f),
                              bg, accent, darkMode ? 0.55f : 0.45f, 1.0f);
                // Subtle tinted header strip inside the dropdown
                fillRoundRect(pxf(37.0f), pxf(dropTopF + 1.0f), pxf(float(width - 74)), pxf(22.0f), pxf(8.0f),
                              tint, tint, 0.0f, 0.0f);
                drawHistoryIcon(pxf(49.0f), pxf(dropTopF + 12.0f), pxf(5.0f), accent);
                drawText(L"Recent PCs — click to fill ID", fmtSmall.Get(),
                         pxf(59.0f), pxf(dropTopF + 1.5f), pxf(float(width - 170)), pxf(21.0f), accent);
                std::wstring cntLbl = std::to_wstring(sc) + (sc == 1 ? L" match" : L" matches");
                drawText(cntLbl, fmtSmall.Get(),
                         pxf(float(width - 110)), pxf(dropTopF + 2.0f), pxf(66.0f), pxf(20.0f),
                         muted, DWRITE_TEXT_ALIGNMENT_TRAILING);
                auto dbr = makeBrush(dividerLine);
                rt->DrawLine(D2D1::Point2F(pxf(40.0f), pxf(dropTopF + 24.0f)),
                             D2D1::Point2F(pxf(float(width - 40)), pxf(dropTopF + 24.0f)), dbr.Get(), 1.0f);
                for (int i = 1; i < sc; ++i) {
                    float ly = dropTopF + 25.0f + float(i) * 38.0f;
                    rt->DrawLine(D2D1::Point2F(pxf(46.0f), pxf(ly)),
                                 D2D1::Point2F(pxf(float(width - 46)), pxf(ly)), dbr.Get(), 1.0f);
                }
            }

            // Active Connections card (shows EVERY connected user with individual Disconnect button!)
            if (!model.activeSessions.empty()) {
                const int actCount = std::min<int>(4, int(model.activeSessions.size()));
                const float actTopF = connectCardTopF + connectCardH + 14.0f;
                const float actH = 34.0f + float(actCount) * 34.0f + 6.0f;
                drawNineSliceShadow(cardShadowBmp.Get(), pxf(20.0f), pxf(actTopF), pxf(float(width - 40)),
                                    pxf(actH), px(14), std::max(4, px(7)), pxf(2.0f));
                fillRoundRect(pxf(20.0f), pxf(actTopF), pxf(float(width - 40)), pxf(actH), pxf(14.0f),
                              card, good, darkMode ? 0.55f : 0.70f, 1.2f);
                std::wstring hdr = L"Active Connections (" + std::to_wstring(model.activeSessions.size()) + L")";
                drawText(hdr, fmtTabSemiBold.Get(), pxf(36.0f), pxf(actTopF + 10.0f), pxf(260.0f), pxf(18.0f), good);
                for (int i = 0; i < actCount; ++i) {
                    const float ry = actTopF + 34.0f + float(i) * 34.0f;
                    if (i > 0) {
                        auto dbr = makeBrush(dividerLine);
                        rt->DrawLine(D2D1::Point2F(pxf(36.0f), pxf(ry)),
                                     D2D1::Point2F(pxf(float(width - 36)), pxf(ry)), dbr.Get(), 1.0f);
                    }
                    auto dotBr = makeBrush(good);
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pxf(42.0f), pxf(ry + 16.0f)), pxf(4.0f), pxf(4.0f)), dotBr.Get());
                    const std::wstring& who = model.activeSessions[size_t(i)].caller;
                    drawText(who.empty() ? L"Remote User" : who, fmtHost.Get(),
                             pxf(54.0f), pxf(ry + 6.0f), pxf(float(width - 186)), pxf(20.0f), ink);
                }
            }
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
        for (int id : {SuggestBtn0, SuggestBtn1, SuggestBtn2,
                       ConnDiscBtn0, ConnDiscBtn1, ConnDiscBtn2, ConnDiscBtn3})
            drawControl(id);
        drawControl(PeersTitle);
        drawControl(SearchToggleBtn);
        drawControl(FavFilterBtn);
        drawControl(EmptyLabel);
        {
            // Clip vertical Recent Connections grid cleanly to its responsive viewport (with room for hover scale-up)
            rt->SetTransform(D2D1::Matrix3x2F::Identity());
            const float vpTopPx = pxf(float(deviceTop())) - float(scrollY) - pxf(6.0f);
            const float vpBotPx = std::min(
                botY - pxf(1.0f),
                pxf(float(deviceTop() + devicesCardHeight())) - float(scrollY) + pxf(8.0f));
            rt->PushAxisAlignedClip(D2D1::RectF(pxf(10.0f), vpTopPx, pxf(float(width - 10)), vpBotPx),
                                    D2D1_ANTIALIAS_MODE_ALIASED);
            const ULONGLONG nowDraw = GetTickCount64();
            std::vector<int> topCards;
            for (int id = FirstPeer; id < int(controls.size()); ++id) {
                const RECT &cr = controls[id].rect;
                if (float(cr.bottom) < vpTopPx - pxf(8.0f) || float(cr.top) > vpBotPx + pxf(8.0f)) continue;
                size_t ridx = size_t(id - FirstPeer);
                bool elevated = (id == hovered);
                if (!elevated && ridx < displayRows.size()) {
                    const auto &rk = displayRows[ridx].key;
                    if (!connectingCardKey.empty() && connectingCardKey == rk && nowDraw < connectingCardUntilMs) {
                        elevated = true;
                    } else if (auto it = cardHoverAnim.find(rk); it != cardHoverAnim.end() && it->second > 0.02f) {
                        elevated = true;
                    }
                }
                if (elevated) topCards.push_back(id);
                else drawControl(id);
            }
            // Draw hovered / connecting cards last so their scaled-up borders & shadows stay on top
            for (int id : topCards) drawControl(id);
            rt->PopAxisAlignedClip();

            // Thin vertical overlay pill scrollbar on right margin of Recent Connections when > viewport
            int maxRy = maxRecentsScrollY();
            if (maxRy > 0) {
                float trackTop = pxf(float(deviceTop() + 2)) - float(scrollY);
                float trackH = std::max(pxf(24.0f), std::min(botY - pxf(6.0f) - trackTop, pxf(float(devicesCardHeight() - 4))));
                float totalH = trackH + float(maxRy);
                float thumbH = std::max(pxf(26.0f), trackH * (trackH / totalH));
                float thumbTop = trackTop + (float(recentsScrollY) / float(maxRy)) * (trackH - thumbH);
                float barW = pxf(4.5f);
                float barX = pxf(float(width)) - pxf(11.0f);
                auto sbr = makeBrush(muted, 0.42f);
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(barX, thumbTop, barX + barW, thumbTop + thumbH), barW * 0.5f, barW * 0.5f),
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

        for (int id : {SettingsBackBtn, TabWan, WinMinBtn, WinCloseBtn, FooterVersion, StatusLabel, DisconnectBtn, SettingsBtn})
            drawControl(id);

        // On Windows 10 custom rounded-region windows, draw a crisp 1px antialiased rounded outer border
        if (win10CustomRounded) {
            rt->SetTransform(D2D1::Matrix3x2F::Identity());
            auto borderBr = makeBrush(darkMode ? RGB(54, 66, 102) : RGB(203, 213, 225), 0.95f);
            float rad = std::max(9.0f, pxf(12.0f));
            rt->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, float(client.right) - 0.5f, float(client.bottom) - 0.5f), rad, rad),
                borderBr.Get(), 1.0f);
        }

        if (rt->EndDraw() == D2DERR_RECREATE_TARGET) {
            discardPanelTarget();
            InvalidateRect(window, nullptr, FALSE);
        }
    }
    theme.drawingPanel = false;
    EndPaint(window, &ps);
}

} // namespace panel_ui
