#include "PanelState.h"

namespace panel_ui {

void invalidateControl(int id) {
    if (!window || id < 0 || id >= int(controls.size()))
        return;
    InvalidateRect(window, &controls[id].rect, FALSE);
}

static void showIfChanged(int id, bool show) {
    if (controls[id].visible != show) {
        controls[id].visible = show;
        invalidateControl(id);
    }
}

static void enableIfChanged(int id, bool enable) {
    if (controls[id].enabled != enable) {
        controls[id].enabled = enable;
        invalidateControl(id);
    }
}

RECT controlScreenRect(int id) {
    RECT r = controls[id].rect;
    MapWindowPoints(window, nullptr, reinterpret_cast<POINT *>(&r), 2);
    return r;
}

std::string utf8(const std::wstring &w) { return tv::i18n::toUtf8(w); }
std::wstring T(tv::i18n::Key k) { return tv::i18n::tr(model.language, k); }
void colors() { initThemeColors(); }
void readScale() { readTextScale(); }
RECT box(int x, int y, int w, int h) { return {px(x), px(y), px(x + w), px(y + h)}; }

void put(int id, int x, int y, int w, int h) {
    controls[id].rect = box(x, y, w, h);
}
void putScrollable(int id, int x, int y, int w, int h) {
    put(id, x, y, w, h);
    controls[id].scrollable = true;
    OffsetRect(&controls[id].rect, 0, -scrollY);
}
void set(int id, const std::wstring &s) {
    if (controls[id].text != s) {
        controls[id].text = s;
        invalidateControl(id);
    }
}

std::wstring getText(HWND h) {
    int len = GetWindowTextLengthW(h);
    if (len <= 0)
        return {};
    std::wstring s(len + 1, L'\0');
    GetWindowTextW(h, s.data(), len + 1);
    s.resize(wcslen(s.c_str()));
    return s;
}

ShareTab loadShareTab() {
    return ShareTab::Wan;
}

void saveShareTab(ShareTab) {
}


bool isTailscaleHttpsRequired() {
    return model.url.empty() && model.networkError.find(L"login.tailscale.com/admin/dns") != std::wstring::npos;
}

bool isTailscaleUnexpectedError() {
    if (!model.url.empty() || model.networkError.empty() || isTailscaleHttpsRequired())
        return false;
    return model.networkError != L"Install Tailscale for Windows" &&
           model.networkError != L"Connect to Tailscale" &&
           model.networkError != L"Tailscale is reconnecting...";
}

float desiredCardHeight() {
    if (shareTab == ShareTab::Tailscale) {
        if (!model.url.empty())
            return 120.0f;
        return (isTailscaleHttpsRequired() || isTailscaleUnexpectedError()) ? 114.0f : 72.0f;
    }
    if (shareTab == ShareTab::Wan) {
        // Card 1 height: Your Device ID + Password row (clean, compact, no zero-relay text)
        return model.wanError.empty() ? 112.0f : 128.0f;
    }
    if (model.directEnabled)
        return model.directError.empty() ? 182.0f : 224.0f;
    return model.directError.empty() ? 72.0f : 114.0f;
}

void fitWindowHeight() {
    if (!window || IsIconic(window))
        return;
    RECT outer{}, client{};
    GetWindowRect(window, &outer);
    GetClientRect(window, &client);
    int curOuterH = outer.bottom - outer.top;
    int curOuterW = outer.right - outer.left;
    int curClientH = client.bottom - client.top;
    int frameY = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);

    MONITORINFO mi{sizeof mi};
    RECT work{0, 0, 1920, 1080};
    if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &mi))
        work = mi.rcWork;
    int workH = std::max(1, int(work.bottom - work.top));
    int minClientPx = px(kMinH);
    int maxAutoPx = std::min(px(kMaxAutoH), std::max(minClientPx, workH - frameY - px(48)));

    int desiredClientDip = 82 + int(std::round(desiredCardHeight())) +
                           (shareTab == ShareTab::Wan ? (102 + suggestExtraH() + activeCardExtraH()) : 0) +
                           44 + desiredRecentsHeightDip() + 14 + kFooterH;
    int targetClientPx = std::clamp(px(desiredClientDip), minClientPx, maxAutoPx);
    if (userResized && targetClientPx < curClientH)
        return;

    int targetOuterPx = targetClientPx + frameY;
    int newTop = outer.top;
    if (newTop + targetOuterPx > work.bottom)
        newTop = std::max<int>(work.top, work.bottom - targetOuterPx);
    if (std::abs(targetOuterPx - curOuterH) < 2 && newTop == outer.top)
        return;
    UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | (newTop == outer.top ? SWP_NOMOVE : 0);
    SetWindowPos(window, nullptr, outer.left, newTop, curOuterW, targetOuterPx, flags);
}

void startCardAnimation() {
    if (targetCardH != desiredCardHeight()) {
        targetCardH = desiredCardHeight();
        fitWindowHeight();
        layout();
    }
    float targetT = model.directEnabled ? 1.0f : 0.0f;
    float targetWanT = model.wanEnabled ? 1.0f : 0.0f;
    float tabTarget = (shareTab == ShareTab::Tailscale) ? 0.f : 1.f;
    bool needAnim = std::fabs(tabAnim - tabTarget) >= 0.01f ||
                    std::fabs(targetCardH - currentCardH) >= 0.5f ||
                    std::fabs(targetT - toggleAnim) >= 0.01f ||
                    std::fabs(targetWanT - wanToggleAnim) >= 0.01f;
    if (window && needAnim) {
        if (animQpcFreq.QuadPart == 0)
            QueryPerformanceFrequency(&animQpcFreq);
        QueryPerformanceCounter(&animLastQpc);
        SetTimer(window, 7, 8, nullptr);
    } else {
        currentCardH = targetCardH;
        toggleAnim = targetT;
        wanToggleAnim = targetWanT;
        if (window)
            KillTimer(window, 7);
    }
}

bool compact() { return width < 448; }
int suggestExtraH() {
    if (settingsOpen || shareTab != ShareTab::Wan || idSuggestions.empty()) return 0;
    const int n = std::min<int>(3, int(idSuggestions.size()));
    return 10 + 24 + n * 38 + 6;
}
int activeCardExtraH() {
    if (settingsOpen || shareTab != ShareTab::Wan || model.activeSessions.empty()) return 0;
    const int rows = std::min<int>(4, int(model.activeSessions.size()));
    return 14 + 34 + rows * 34 + 6;
}
int deviceTop() {
    int extra = (shareTab == ShareTab::Wan) ? (102 + suggestExtraH() + activeCardExtraH()) : 0;
    return 82 + int(std::round(currentCardH)) + extra + 44;
}
constexpr int kCardGridH = 78;
constexpr int kCardGridGap = 10;
constexpr int kCardGridCols = 3;

static int recentCardWidthDip() {
    const int availW = width - 40;
    return std::max(120, (availW - kCardGridGap * (kCardGridCols - 1)) / kCardGridCols);
}

int recentsTotalHeightDip() {
    if (displayRows.empty())
        return 58;
    const int rows = int((displayRows.size() + size_t(kCardGridCols) - 1) / size_t(kCardGridCols));
    return rows * kCardGridH + (rows - 1) * kCardGridGap;
}

int desiredRecentsHeightDip() {
    if (displayRows.empty())
        return 58;
    // 1 row for 1..3 items; expand to 2 rows when > 3 items, then scroll vertically beyond 2 rows
    const int visRows = (displayRows.size() > size_t(kCardGridCols)) ? 2 : 1;
    return visRows * kCardGridH + (visRows - 1) * kCardGridGap;
}

int devicesCardHeight() {
    if (displayRows.empty())
        return 58;
    if (settingsOpen)
        return desiredRecentsHeightDip();
    // Responsive viewport: takes remaining height between deviceTop() and footer so top cards
    // (including Active Connections) stay pinned and ONLY Recent Connections scrolls vertically.
    const int avail = (height - kFooterH - 14) - deviceTop();
    return std::max(64, std::min(recentsTotalHeightDip(), avail));
}

int maxRecentsScrollY() {
    if (displayRows.empty()) return 0;
    const int totalDip = recentsTotalHeightDip();
    const int viewDip = devicesCardHeight();
    return std::max(0, px(totalDip - viewDip));
}

int totalContentHeight() {
    if (settingsOpen) return 1082 - kHeaderH;
    // Top cards stay pinned; only fall back to page scroll if window is shorter than top cards + min viewport.
    return (deviceTop() + devicesCardHeight() + 14) - kHeaderH;
}
int maxContentScroll() {
    int viewH = std::max(1, height - kHeaderH - kFooterH);
    return std::max(0, px(totalContentHeight()) - px(viewH));
}

void layoutDevices() {
    putScrollable(PeersTitle, 22, deviceTop() - 26, width - 290, 20);
    putScrollable(SearchToggleBtn, width - 20 - 86 - 6 - 26, deviceTop() - 28, 26, 22);
    putScrollable(FavFilterBtn, width - 20 - 86, deviceTop() - 28, 86, 22);
    if (recentSearchEdit && IsWindow(recentSearchEdit)) {
        const int seTop = px(deviceTop() - 28) - scrollY;
        const bool clipped = (seTop < px(kHeaderH + 2)) || (seTop + px(22) > px(height - kFooterH - 2));
        if (!settingsOpen && recentSearchOpen && !clipped) {
            const int seW = 132;
            const int seX = width - 20 - 86 - 6 - 26 - 6 - seW;
            SetWindowPos(recentSearchEdit, nullptr, px(seX), seTop, px(seW), px(22),
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        } else {
            ShowWindow(recentSearchEdit, SW_HIDE);
        }
    }
    recentsScrollY = std::clamp(recentsScrollY, 0, maxRecentsScrollY());
    const int cardW = recentCardWidthDip();
    for (size_t i = 0; i < displayRows.size(); ++i) {
        int col = int(i) % kCardGridCols;
        int row = int(i) / kCardGridCols;
        int x = 20 + col * (cardW + kCardGridGap);
        int y = deviceTop() + row * (kCardGridH + kCardGridGap);
        putScrollable(FirstPeer + int(i), x, y, cardW, kCardGridH);
        OffsetRect(&controls[FirstPeer + int(i)].rect, 0, -recentsScrollY);
    }
    putScrollable(EmptyLabel, 36, deviceTop() + 13, width - 72, 32);
}

void layout() {
    RECT r{};
    GetClientRect(window, &r);
    width = std::max(360, MulDiv(r.right, 9600, dpi * textScale));
    height = std::max(380, MulDiv(r.bottom, 9600, dpi * textScale));
    scrollY = std::clamp(scrollY, 0, maxContentScroll());

    // Fixed header: Far-left [AnyMoon] | Right minimize & close (Ready pill moved to footer next to version)
    constexpr int kBrandW = 104, kBrandH = 26;
    constexpr int brandX = 16;
    put(TabTailscale, 0, 0, 0, 0);
    put(TabDirect, 0, 0, 0, 0);
    if (settingsOpen) {
        put(SettingsBackBtn, 16, 11, 78, 26);
        put(TabWan, 102, 11, 104, 26);
    } else {
        put(SettingsBackBtn, 0, 0, 0, 0);
        put(TabWan, brandX, 11, kBrandW, kBrandH);
    }

    put(WinMinBtn, width - 82, 8, 36, 32);
    put(WinCloseBtn, width - 44, 8, 36, 32);

    // Scrollable middle content (Share This PC + My Devices)
    putScrollable(SectionLabel, 22, 54, width - 44, 20);

    // Tailscale card controls (card x = 20..width-20, h = 120; QR = 88x88 with exact 16dip top/bottom/right)
    int cardTop = 82;
    int textWidth = width - ((!model.url.empty() && !compact()) ? 226 : 124);
    putScrollable(HostLabel, 88, cardTop + 14, textWidth, 21);
    putScrollable(HintLabel, 88, cardTop + 36, textWidth, 18);
    putScrollable(Copy, 36, cardTop + 69, 116, 34);
    putScrollable(QR, width - 36 - 88, cardTop + 16, 88, 88);
    {
        float scaleF = float(dpi * textScale) / 9600.0f;
        int consoleW = std::clamp(
            int(std::ceil(measureTextWidth(controls[TsOpenConsole].text, fmtSemiBold.Get()) / scaleF)) + 36, 116,
            std::max(116, width - 72));
        putScrollable(TsOpenConsole, 36, cardTop + 68, consoleW, 32);
        int tsAiW = std::clamp(
            int(std::ceil(measureTextWidth(controls[TsCopyAiBtn].text, fmtSemiBold.Get()) / scaleF)) + 36, 116,
            std::max(116, width - 72));
        putScrollable(TsCopyAiBtn, 36, cardTop + 68, tsAiW, 32);
    }

    // Direct Network inline card controls (top-right toggle pinned at cardTop + 22)
    float dirTitleW = std::min(float(width - 190), measureTextWidth(controls[DirectTitle].text, fmtHost.Get()) /
                                                       (float(dpi * textScale) / 9600.0f) + 6.0f);
    int dirTitleDip = std::max(40, int(std::ceil(dirTitleW)));
    const int dirErrShift = model.directError.empty() ? 0 : 42;
    putScrollable(DirectTitle, 36, cardTop + 14, dirTitleDip, 21);
    putScrollable(DirPortPill, 36 + dirTitleDip + 6, cardTop + 14, 58, 20);
    putScrollable(DirToggle, width - 36 - 38, cardTop + 22, 38, 22);
    putScrollable(DirectSubtitle, 36, cardTop + 37, width - 122, 18);
    {
        float scaleF = float(dpi * textScale) / 9600.0f;
        int dirAiW = std::clamp(
            int(std::ceil(measureTextWidth(controls[DirCopyAiBtn].text, fmtSemiBold.Get()) / scaleF)) + 36, 116,
            std::max(116, width - 72));
        putScrollable(DirCopyAiBtn, 36, cardTop + 68, dirAiW, 30);
    }
    putScrollable(DirAddrCombo, 36, cardTop + 88 + dirErrShift, std::min(220, width - 170), 28);
    putScrollable(NoInterface, 36, cardTop + 92 + dirErrShift, std::min(260, width - 160), 20);
    putScrollable(DirCopyBtn, 36, cardTop + 127 + dirErrShift, 116, 30);
    putScrollable(DirResetBtn, 160, cardTop + 127 + dirErrShift, 34, 30);
    putScrollable(DirQrBtn, width - 36 - 88, cardTop + 78 + dirErrShift, 88, 88);

    // Card 1: Your Device ID + Password box row
    putScrollable(WanTitle, 36, cardTop + 13, width - 190, 21);
    putScrollable(WanServerBtn, width - 36 - 38 - 66, cardTop + 13, 58, 22);
    putScrollable(WanToggle, width - 36 - 38, cardTop + 18, 38, 22);
    putScrollable(WanSubtitle, 36, cardTop + 34, width - 150, 18);

    const int pinBoxW = 84;
    const int pinBoxX = width - 36 - pinBoxW;
    const int pinLblW = 62;
    const int pinLblX = pinBoxX - 6 - pinLblW;
    const int regenW = 36;
    const int regenX = pinLblX - 14 - regenW;
    const int idBoxW = std::max(140, regenX - 6 - 36);
    putScrollable(WanIdValue, 36 + 12, cardTop + 60, idBoxW - 44, 36);
    putScrollable(WanCopyIdBtn, 36 + idBoxW - 34, cardTop + 63, 28, 30);
    putScrollable(WanRegenBtn, regenX, cardTop + 60, regenW, 36);
    putScrollable(WanPinLabel, pinLblX, cardTop + 60, pinLblW, 36);
    putScrollable(WanPinBox, pinBoxX, cardTop + 60, pinBoxW, 36);
    putScrollable(WanNatBadge, 0, 0, 0, 0);

    // Card 2 (separate card underneath Your Device ID): Connect to Remote PC
    const int connectCardTop = cardTop + int(std::round(currentCardH)) + 14;
    putScrollable(WanConnectLabel, 36, connectCardTop + 14, width - 72, 18);
    const int connectBtnW = 104;
    const int editW = std::max(140, (width - 72) - connectBtnW - 10);
    putScrollable(WanConnectBtn, 36 + editW + 10, connectCardTop + 40, connectBtnW, 34);
    if (wanIdEdit && IsWindow(wanIdEdit)) {
        const bool showEdit = (shareTab == ShareTab::Wan) && !settingsOpen;
        const int editTop = px(connectCardTop + 40) - scrollY + px(4);
        const bool clipped = (editTop < px(kHeaderH)) || (editTop + px(26) > px(height - kFooterH));
        if (showEdit && !clipped) {
            SetWindowPos(wanIdEdit, nullptr, px(36 + 10), editTop, px(editW - 20), px(26),
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        } else {
            ShowWindow(wanIdEdit, SW_HIDE);
        }
    }

    // Live autocomplete suggestion dropdown rows inside Card 2 underneath wanIdEdit
    {
        const bool showSugg = (shareTab == ShareTab::Wan) && !settingsOpen && !idSuggestions.empty();
        const int suggCount = showSugg ? std::min<int>(3, int(idSuggestions.size())) : 0;
        const int suggIds[3] = {SuggestBtn0, SuggestBtn1, SuggestBtn2};
        const int dropTop = connectCardTop + 82;
        for (int i = 0; i < 3; ++i) {
            if (i < suggCount) {
                putScrollable(suggIds[i], 40, dropTop + 26 + i * 38, width - 80, 34);
                const auto &s = idSuggestions[size_t(i)];
                set(suggIds[i], s.name.empty() ? s.idFormatted : (s.idFormatted + L" — " + s.name));
                showIfChanged(suggIds[i], true);
                enableIfChanged(suggIds[i], true);
            } else {
                putScrollable(suggIds[i], 0, 0, 0, 0);
                showIfChanged(suggIds[i], false);
                enableIfChanged(suggIds[i], false);
            }
        }
    }

    // Active Connections card underneath Card 2 (per-user rows with individual Disconnect buttons)
    {
        const bool showAct = (shareTab == ShareTab::Wan) && !settingsOpen && !model.activeSessions.empty();
        const int actCount = showAct ? std::min<int>(4, int(model.activeSessions.size())) : 0;
        const int actCardTop = connectCardTop + 88 + suggestExtraH() + 14;
        const int discIds[4] = {ConnDiscBtn0, ConnDiscBtn1, ConnDiscBtn2, ConnDiscBtn3};
        for (int i = 0; i < 4; ++i) {
            if (i < actCount) {
                putScrollable(discIds[i], width - 36 - 84, actCardTop + 34 + i * 34 + 4, 84, 24);
                set(discIds[i], L"Disconnect");
                showIfChanged(discIds[i], true);
                enableIfChanged(discIds[i], model.reachable);
            } else {
                putScrollable(discIds[i], 0, 0, 0, 0);
                showIfChanged(discIds[i], false);
                enableIfChanged(discIds[i], false);
            }
        }
    }

    // In-window scrollable Settings page controls (all 8 settings, zero popups!)
    put(SettingsBackBtn, settingsOpen ? 16 : 0, settingsOpen ? 11 : 0, settingsOpen ? 76 : 0, settingsOpen ? 26 : 0);

    const int availW = width - 72;
    const int triW = (availW - 12) / 3;
    const int saveBtnW = 90;
    const int editBoxW = std::max(140, availW - saveBtnW - 10);

    // Card 1 (y = 78, h = 186): Launch at login, Remote Unlock, Display Name
    putScrollable(SetLoginToggle, width - 36 - 38, 96, 38, 22);
    putScrollable(SetUnlockToggle, width - 36 - 38, 142, 38, 22);
    putScrollable(SetAliasSaveBtn, 36 + editBoxW + 10, 220, saveBtnW, 32);
    if (settingsAliasEdit && IsWindow(settingsAliasEdit)) {
        const int aeTop = px(220) - scrollY + px(4);
        const bool clipped = (aeTop < px(kHeaderH + 4)) || (aeTop + px(26) > px(height - kFooterH - 4));
        if (settingsOpen && !clipped) {
            SetWindowPos(settingsAliasEdit, nullptr, px(36 + 10), aeTop, px(editBoxW - 20), px(24),
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        } else {
            ShowWindow(settingsAliasEdit, SW_HIDE);
        }
    }

    // Card 2 (y = 302, h = 152): Password + mode pills + Trusted Favorites
    putScrollable(SetPinSaveBtn, 36 + editBoxW + 10, 316, saveBtnW, 32);
    putScrollable(SetPinKeepBtn, 36, 358, triW, 28);
    putScrollable(SetPinCustomBtn, 36 + triW + 6, 358, triW, 28);
    putScrollable(SetPinRotateBtn, 36 + (triW + 6) * 2, 358, triW, 28);
    putScrollable(SetTrustedFavToggle, width - 36 - 38, 410, 38, 22);
    if (settingsPinEdit && IsWindow(settingsPinEdit)) {
        const int peTop = px(316) - scrollY + px(4);
        const bool clipped = (peTop < px(kHeaderH + 4)) || (peTop + px(26) > px(height - kFooterH - 4));
        if (settingsOpen && !clipped) {
            SetWindowPos(settingsPinEdit, nullptr, px(36 + 10), peTop, px(editBoxW - 20), px(24),
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        } else {
            ShowWindow(settingsPinEdit, SW_HIDE);
        }
    }

    // Card 3 (y = 492, h = 186): Video Quality + Full Control + Clipboard Sync + Remote Audio
    putScrollable(SetQualityAutoBtn, 36, 526, triW, 28);
    putScrollable(SetQualityHdBtn, 36 + triW + 6, 526, triW, 28);
    putScrollable(SetQualityEcoBtn, 36 + (triW + 6) * 2, 526, triW, 28);
    putScrollable(SetAllowControlToggle, width - 36 - 38, 574, 38, 22);
    putScrollable(SetClipboardToggle, width - 36 - 38, 612, 38, 22);
    putScrollable(SetAudioToggle, width - 36 - 38, 650, 38, 22);

    // Card 4 (y = 716, h = 104): Theme + Clear Recent Connections
    putScrollable(SetThemeSysBtn, 36, 744, triW, 28);
    putScrollable(SetThemeDarkBtn, 36 + triW + 6, 744, triW, 28);
    putScrollable(SetThemeLightBtn, 36 + (triW + 6) * 2, 744, triW, 28);
    putScrollable(SetClearRecentsBtn, 36, 782, width - 72, 28);

    // Card 5 (y = 856, h = 88): Custom Rendezvous Server URL + Default button
    const int defBtnW = 68;
    const int urlEditW = std::max(120, availW - saveBtnW - defBtnW - 16);
    putScrollable(SetUrlDefaultBtn, 36 + urlEditW + 8, 898, defBtnW, 32);
    putScrollable(SetUrlSaveBtn, 36 + urlEditW + 8 + defBtnW + 8, 898, saveBtnW, 32);
    if (settingsUrlEdit && IsWindow(settingsUrlEdit)) {
        const int ueTop = px(898) - scrollY + px(4);
        const bool clipped = (ueTop < px(kHeaderH + 4)) || (ueTop + px(26) > px(height - kFooterH - 4));
        if (settingsOpen && !clipped) {
            SetWindowPos(settingsUrlEdit, nullptr, px(36 + 10), ueTop, px(urlEditW - 20), px(24),
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        } else {
            ShowWindow(settingsUrlEdit, SW_HIDE);
        }
    }

    // Card 6 (y = 974, h = 88): Recordings & Screenshots Folder + Browse + Save
    putScrollable(SetRecBrowseBtn, 36 + urlEditW + 8, 1016, defBtnW, 32);
    putScrollable(SetRecSaveBtn, 36 + urlEditW + 8 + defBtnW + 8, 1016, saveBtnW, 32);
    if (settingsRecDirEdit && IsWindow(settingsRecDirEdit)) {
        const int reTop = px(1016) - scrollY + px(4);
        const bool clipped = (reTop < px(kHeaderH + 4)) || (reTop + px(26) > px(height - kFooterH - 4));
        if (settingsOpen && !clipped) {
            SetWindowPos(settingsRecDirEdit, nullptr, px(36 + 10), reTop, px(urlEditW - 20), px(24),
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        } else {
            ShowWindow(settingsRecDirEdit, SW_HIDE);
        }
    }

    layoutDevices();

    // Fixed footer: Version + [Ready/Offline] pill on left, Settings gear icon on right
    float scaleF = float(dpi * textScale) / 9600.0f;
    const bool isInFlight = dialogs.updateApplyBusy || model.updateState == "downloading" ||
                            model.updateState == "verifying" || model.updateState == "installing";
    const bool hasAvailable = !isInFlight && (model.updateState == "available" || model.updateState == "error");
    int verW = isInFlight
        ? 108
        : hasAvailable
            ? 148
            : std::clamp(int(std::ceil(measureTextWidth(controls[FooterVersion].text, fmtMono ? fmtMono.Get() : fmtSmall.Get()) / scaleF)) + 16,
                         48, 120);
    put(FooterVersion, 20, height - 35, verW, 24);
    float stateTw = measureTextWidth(controls[StatusLabel].text, fmtSemiBold.Get()) / scaleF;
    int statePillW = std::clamp(int(std::ceil(stateTw)) + 34, 68, 128);
    put(StatusLabel, 20 + verW + 8, height - 35, statePillW, 24);
    put(DisconnectBtn, 0, 0, 0, 0);
    showIfChanged(DisconnectBtn, false);
    enableIfChanged(DisconnectBtn, false);
    put(SettingsBtn, width - 20 - 30, height - 37, 30, 28);
    put(RemoteUnlock, 0, 0, 0, 0);
    put(Login, 0, 0, 0, 0);

    for (int id : {SettingsBtn, DirPortPill, DirResetBtn, FooterVersion}) {
        TOOLINFOW tool{sizeof tool};
        tool.hwnd = window;
        tool.uId = id;
        if (controls[id].visible) {
            tool.rect = controls[id].rect;
            if (controls[id].scrollable) {
                RECT middle{0, px(kHeaderH), r.right, px(height - kFooterH)};
                IntersectRect(&tool.rect, &controls[id].rect, &middle);
            }
        }
        SendMessageW(tooltipHwnd, TTM_NEWTOOLRECTW, 0, LPARAM(&tool));
    }
    InvalidateRect(window, nullptr, FALSE);
}

void fonts() {
    initThemeFonts();
}

namespace {
struct RenderCache {
    bool initialized = false;
    std::string language;
    std::wstring tailscaleQrUrl;
    ShareTab shareTab = ShareTab::Tailscale;
    bool tsActive = false;
    bool dirActive = false;
    bool wanActive = false;
    bool directError = false;
    bool directEnabled = false;
    bool wanEnabled = false;
    bool wanError = false;
    bool errHint = false;
    bool httpsReq = false;
    bool tsUnexpected = false;
    bool footerIcon = false;
    std::string updateState;
    double updateProgress = 0.0;
    std::wstring footerTooltip;
    bool login = false;
    bool remoteUnlock = false;
    bool fastPoll = false;
    size_t peerCount = 0;
    bool favoritesOnly = false;
    bool tsAiCopied = false;
    bool dirAiCopied = false;
};
RenderCache renderCache{};
} // namespace

void resetRenderCache() {
    renderCache = {};
}

void updateTooltipText(int target, const std::wstring &tipText) {
    if (!tooltipHwnd || !window || !target)
        return;
    std::wstring copy = tipText;
    TOOLINFOW ti{sizeof ti};
    ti.hwnd = window;
    ti.uId = (UINT_PTR)target;
    ti.lpszText = copy.data();
    SendMessageW(tooltipHwnd, TTM_UPDATETIPTEXTW, 0, (LPARAM)&ti);
}

void render(bool forceLayout) {
    if (!window || !IsWindow(window))
        return;

    auto &c = renderCache;
    bool needLayout = forceLayout || !c.initialized;
    bool needHeaderRedraw = false;

    if (!c.initialized || c.language != model.language) {
        c.language = model.language;
        appliedLanguage = model.language;
        fonts();
        set(SectionLabel, T(tv::i18n::Key::SectionShareThisPc));
        set(TsOpenConsole, T(tv::i18n::Key::TailscaleOpenConsole));
        set(PeersTitle, L"Recent Connections");
        set(FavFilterBtn, L"Favorites");
        set(RemoteUnlock, T(tv::i18n::Key::RemoteUnlockLabel));
        set(Login, T(tv::i18n::Key::LaunchAtLoginLabel));
        set(NoInterface, T(tv::i18n::Key::DirectStatusNoInterface));
        updateTooltipText(RemoteUnlock, T(tv::i18n::Key::RemoteUnlockTooltip));
        updateTooltipText(DirPortPill, T(tv::i18n::Key::DirectPortTooltip));
        updateTooltipText(DirResetBtn, T(tv::i18n::Key::DirectRotateTooltip));
        needLayout = true;
    }

    const bool urlChanged = !c.initialized || c.tailscaleQrUrl != model.url;
    if (urlChanged) {
        if (c.initialized && tsCopied) {
            tsCopied = false;
            KillTimer(window, 2);
        }
        c.tailscaleQrUrl = model.url;
        qr.reset();
        if (!model.url.empty())
            qr = QrCode::encodeText(utf8(model.url).c_str());
        invalidateControl(QR);
        needLayout = true;
    }

    set(HostLabel, model.name.empty() ? T(tv::i18n::Key::ThisPc) : model.name);
    std::wstring hintText;
    if (!hasFetched)
        hintText = T(tv::i18n::Key::HintStartingHost);
    else if (!model.reachable)
        hintText = T(tv::i18n::Key::HintWaitingHost);
    else if (!model.url.empty() && !model.displays)
        hintText = T(tv::i18n::Key::HintConnectDisplay);
    else if (!model.url.empty())
        hintText = T(tv::i18n::Key::HintScanOrCopy);
    else if (isTailscaleHttpsRequired())
        hintText = T(tv::i18n::Key::TailscaleHttpsRequired);
    else if (isTailscaleUnexpectedError())
        hintText = T(tv::i18n::Key::AiTailscaleFailed);
    else if (!model.networkError.empty())
        hintText = model.networkError;
    else
        hintText = T(tv::i18n::Key::HintConnectingTailscale);
    set(HintLabel, hintText);

    const bool nextErrHint = model.url.empty() && !model.networkError.empty();
    if (nextErrHint != c.errHint) {
        c.errHint = nextErrHint;
        invalidateControl(HintLabel);
    }

    set(Copy, T(tsCopied ? tv::i18n::Key::BtnCopied : tv::i18n::Key::BtnCopyLink));
    set(TsCopyAiBtn, T(tsAiCopied ? tv::i18n::Key::AiCopiedBtn : tv::i18n::Key::AiCopyBtn));
    if (tsAiCopied != c.tsAiCopied) {
        c.tsAiCopied = tsAiCopied;
        needLayout = true;
    }

    const bool showTs = (shareTab == ShareTab::Tailscale);
    const bool httpsReq = isTailscaleHttpsRequired();
    const bool tsUnexpected = isTailscaleUnexpectedError();
    if (httpsReq != c.httpsReq || tsUnexpected != c.tsUnexpected) {
        c.httpsReq = httpsReq;
        c.tsUnexpected = tsUnexpected;
        needLayout = true;
    }
    showIfChanged(HostLabel, showTs);
    showIfChanged(HintLabel, showTs);
    showIfChanged(Copy, showTs && !model.url.empty());
    showIfChanged(QR, showTs && !model.url.empty() && !compact() && qr.has_value());
    enableIfChanged(Copy, !model.url.empty());
    enableIfChanged(QR, !model.url.empty());
    showIfChanged(TsOpenConsole, showTs && httpsReq);
    enableIfChanged(TsOpenConsole, showTs && httpsReq);
    showIfChanged(TsCopyAiBtn, showTs && tsUnexpected);
    enableIfChanged(TsCopyAiBtn, showTs && tsUnexpected);

    const bool showDirect = (shareTab == ShareTab::Direct);
    const bool showExpanded = showDirect && model.directEnabled;
    const bool hasDirectErr = !model.directError.empty();
    set(DirectTitle, T(tv::i18n::Key::DirectCardTitle));
    set(DirPortPill, L":" + std::to_wstring(model.directPort));
    std::wstring activePin = !model.directToken.empty() ? model.directToken : model.wanAccessPin;
    std::wstring sub = hasDirectErr        ? T(tv::i18n::Key::AiDirectFailed)
                     : model.directEnabled ? (activePin.empty()
                                                ? T(tv::i18n::Key::DirectSubtitleActive)
                                                : (L"Password: " + activePin + L"  •  " + T(tv::i18n::Key::DirectSubtitleActive)))
                                           : T(tv::i18n::Key::DirectSubtitleInactive);
    set(DirectSubtitle, sub);
    set(DirCopyAiBtn, T(dirAiCopied ? tv::i18n::Key::AiCopiedBtn : tv::i18n::Key::AiCopyBtn));
    set(DirCopyBtn, T(directCopied ? tv::i18n::Key::BtnCopied : tv::i18n::Key::BtnCopyLink));
    if (dirAiCopied != c.dirAiCopied) {
        c.dirAiCopied = dirAiCopied;
        needLayout = true;
    }
    if (hasDirectErr != c.directError) {
        c.directError = hasDirectErr;
        invalidateControl(DirectSubtitle);
        needLayout = true;
    }

    if (!model.directAddresses.empty()) {
        directAddrIndex = std::clamp(directAddrIndex, 0, int(model.directAddresses.size()) - 1);
        set(DirAddrCombo, model.directAddresses[directAddrIndex].label);
    } else {
        set(DirAddrCombo, L"");
    }

    auto share = model.directEnabled ? currentDirectShareUrl() : L"";
    if (directQrText != share) {
        directQrText = share;
        directQr.reset();
        if (!share.empty())
            directQr = QrCode::encodeText(utf8(share).c_str());
        invalidateControl(DirQrBtn);
    }

    showIfChanged(DirectTitle, showDirect);
    showIfChanged(DirectSubtitle, showDirect);
    showIfChanged(DirToggle, showDirect);
    showIfChanged(DirCopyAiBtn, showDirect && hasDirectErr);
    showIfChanged(DirPortPill, showExpanded);
    showIfChanged(DirAddrCombo, showExpanded && !model.directAddresses.empty());
    showIfChanged(NoInterface, showExpanded && model.directAddresses.empty());
    showIfChanged(DirCopyBtn, showExpanded);
    showIfChanged(DirResetBtn, showExpanded);
    showIfChanged(DirQrBtn, showExpanded && directQr.has_value());

    enableIfChanged(DirToggle, model.reachable);
    enableIfChanged(DirCopyAiBtn, showDirect && hasDirectErr);
    enableIfChanged(DirPortPill, model.reachable);
    enableIfChanged(DirCopyBtn, showExpanded && !share.empty());
    enableIfChanged(DirResetBtn, showExpanded && model.reachable);
    enableIfChanged(DirQrBtn, showExpanded && directQr.has_value());

    if (model.directEnabled != c.directEnabled) {
        c.directEnabled = model.directEnabled;
        invalidateControl(DirToggle);
    }

    const bool showWan = (shareTab == ShareTab::Wan) && !settingsOpen;
    const bool hasWanErr = !model.wanError.empty();
    const bool wanOnline = model.wanEnabled && model.wanState == "connected" && !hasWanErr;
    const bool lanReady = model.directEnabled && model.directError.empty();
    set(WanTitle, L"Your Device ID");
    set(WanServerBtn, L"Service");
    std::wstring wanSub = hasWanErr ? model.wanError
                        : wanOnline ? L"WAN Online — Direct P2P ready"
                        : model.wanEnabled ? (model.wanState == "connecting" ? L"Connecting to Rendezvous server..." : L"WAN disconnected")
                        : lanReady ? L"LAN ID ready — no internet or server needed"
                        : L"Enable LAN / VPN or WAN to receive";
    set(WanSubtitle, wanSub);
    set(WanIdValue, model.wanDeviceId.empty() ? L"--- --- ---" : model.wanDeviceId);
    std::wstring wanPin = !model.wanAccessPin.empty() ? model.wanAccessPin : model.directToken;
    set(WanPinLabel, L"Password");
    set(WanPinBox, wanPinCopied ? L"Copied!" : (wanPin.empty() ? L"----" : wanPin));
    set(WanNatBadge, L"");
    set(WanCopyIdBtn, L"");
    set(WanRegenBtn, L"");
    set(WanConnectLabel, L"Connect to Remote PC");
    set(WanConnectBtn, L"Connect");
    if (hasWanErr != c.wanError) {
        c.wanError = hasWanErr;
        invalidateControl(WanSubtitle);
        needLayout = true;
    }
    showIfChanged(WanTitle, showWan);
    showIfChanged(WanSubtitle, showWan);
    showIfChanged(WanToggle, showWan);
    showIfChanged(WanServerBtn, showWan);
    showIfChanged(WanIdValue, showWan);
    showIfChanged(WanPinLabel, showWan);
    showIfChanged(WanPinBox, showWan);
    showIfChanged(WanNatBadge, false);
    showIfChanged(WanCopyIdBtn, showWan);
    showIfChanged(WanRegenBtn, showWan);
    showIfChanged(WanConnectLabel, showWan);
    showIfChanged(WanConnectBtn, showWan);
    showIfChanged(TabTailscale, false);
    showIfChanged(TabDirect, false);

    enableIfChanged(WanToggle, model.reachable);
    enableIfChanged(WanServerBtn, model.reachable);
    enableIfChanged(WanPinBox, showWan && !wanPin.empty());
    enableIfChanged(WanCopyIdBtn, showWan && !model.wanDeviceId.empty());
    enableIfChanged(WanRegenBtn, showWan && model.reachable);
    enableIfChanged(WanConnectBtn, showWan);
    if (wanIdEdit && IsWindow(wanIdEdit) && !showWan) {
        ShowWindow(wanIdEdit, SW_HIDE);
    }

    if (model.wanEnabled != c.wanEnabled) {
        c.wanEnabled = model.wanEnabled;
        invalidateControl(WanToggle);
    }

    const bool tsActive = !model.url.empty() && model.networkError.empty();
    const bool dirActive = model.directEnabled && model.directError.empty();
    const bool wanActive = (model.wanEnabled && model.wanState == "connected" && model.wanError.empty()) ||
                           (model.directEnabled && model.directError.empty());
    if (!c.initialized || shareTab != c.shareTab || tsActive != c.tsActive)
        invalidateControl(TabTailscale);
    if (!c.initialized || shareTab != c.shareTab || dirActive != c.dirActive)
        invalidateControl(TabDirect);
    if (!c.initialized || shareTab != c.shareTab || wanActive != c.wanActive)
        invalidateControl(TabWan);
    if (shareTab != c.shareTab)
        needLayout = true;
    c.shareTab = shareTab;
    c.tsActive = tsActive;
    c.dirActive = dirActive;
    c.wanActive = wanActive;

    const bool online = tsActive || dirActive || wanActive;
    const std::wstring nextState = !hasFetched         ? T(tv::i18n::Key::StatusStarting)
                                   : !online           ? T(tv::i18n::Key::StatusOffline)
                                   : !model.displays   ? T(tv::i18n::Key::StatusNoDisplay)
                                                       : T(tv::i18n::Key::StatusReady);
    if (controls[StatusLabel].text != nextState) {
        set(StatusLabel, nextState);
        needLayout = true;
        needHeaderRedraw = true;
    }
    static std::vector<panel::ActiveSessionInfo> prevActiveSessions;
    if (prevActiveSessions != model.activeSessions) {
        prevActiveSessions = model.activeSessions;
        fitWindowHeight();
        needLayout = true;
    }

    rebuildDisplayRows();
    showIfChanged(SettingsBackBtn, settingsOpen);
    enableIfChanged(SettingsBackBtn, settingsOpen);
    showIfChanged(SetLoginToggle, settingsOpen);
    enableIfChanged(SetLoginToggle, settingsOpen && model.reachable && !settingsBusy);
    showIfChanged(SetUnlockToggle, settingsOpen);
    enableIfChanged(SetUnlockToggle, settingsOpen && !serviceBusy);
    showIfChanged(SetPinKeepBtn, settingsOpen);
    enableIfChanged(SetPinKeepBtn, settingsOpen);
    showIfChanged(SetPinCustomBtn, settingsOpen);
    enableIfChanged(SetPinCustomBtn, settingsOpen);
    showIfChanged(SetPinRotateBtn, settingsOpen);
    enableIfChanged(SetPinRotateBtn, settingsOpen);
    showIfChanged(SetPinSaveBtn, settingsOpen);
    enableIfChanged(SetPinSaveBtn, settingsOpen && model.reachable);
    set(SettingsBackBtn, L"\u2190 Back");
    set(SetPinKeepBtn, L"Keep random");
    set(SetPinCustomBtn, L"Custom fixed");
    set(SetPinRotateBtn, L"Rotate each");
    set(SetPinSaveBtn, L"Save");
    set(SetAliasSaveBtn, L"Save");
    set(SetUrlSaveBtn, L"Save");
    set(SetUrlDefaultBtn, L"Default");
    set(SetRecBrowseBtn, L"Browse");
    set(SetRecSaveBtn, L"Save");
    set(SetQualityAutoBtn, L"Auto");
    set(SetQualityHdBtn, L"60fps HD");
    set(SetQualityEcoBtn, L"30fps Eco");
    set(SetThemeSysBtn, L"System");
    set(SetThemeDarkBtn, L"Dark");
    set(SetThemeLightBtn, L"Light");
    set(SetClearRecentsBtn, L"Clear Recent Connections");
    for (int id : {SetQualityAutoBtn, SetQualityHdBtn, SetQualityEcoBtn,
                   SetAllowControlToggle, SetClipboardToggle, SetAudioToggle, SetTrustedFavToggle,
                   SetThemeSysBtn, SetThemeDarkBtn, SetThemeLightBtn,
                   SetClearRecentsBtn, SetAliasSaveBtn, SetUrlSaveBtn, SetUrlDefaultBtn,
                   SetRecBrowseBtn, SetRecSaveBtn}) {
        showIfChanged(id, settingsOpen);
        enableIfChanged(id, settingsOpen);
    }
    showIfChanged(FavFilterBtn, !settingsOpen);
    enableIfChanged(FavFilterBtn, !settingsOpen);
    showIfChanged(SearchToggleBtn, !settingsOpen);
    enableIfChanged(SearchToggleBtn, !settingsOpen);
    showIfChanged(PeersTitle, !settingsOpen);
    if (settingsOpen) {
        showIfChanged(EmptyLabel, false);
        for (int id = FirstPeer; id < int(controls.size()); ++id) showIfChanged(id, false);
    } else {
        for (int id = FirstPeer; id < int(controls.size()); ++id) showIfChanged(id, true);
    }
    if (controls.size() != FirstPeer + displayRows.size())
        controls.resize(FirstPeer + displayRows.size());
    const bool emptyVisible = !settingsOpen && displayRows.empty();
    const std::wstring emptyText = favoritesOnly
        ? L"No favorite connections yet. Click \u2605 on any connection."
        : ((!hasFetched && discovering)
            ? T(tv::i18n::Key::DevicesLooking)
            : (stalePeers ? T(tv::i18n::Key::DevicesLoadFailed) : L"No recent connections yet. Connect to a LAN or WAN ID."));
    if (controls[EmptyLabel].visible != emptyVisible) {
        controls[EmptyLabel].visible = emptyVisible;
        needLayout = true;
    }
    set(EmptyLabel, emptyText);
    if (c.peerCount != displayRows.size() || c.favoritesOnly != favoritesOnly) {
        c.peerCount = displayRows.size();
        c.favoritesOnly = favoritesOnly;
        invalidateControl(FavFilterBtn);
        fitWindowHeight();
        needLayout = true;
    }

    set(FooterVersion, L"v" + tv::i18n::toWide(tv::updater::currentVersion()));
    const bool nextFooterIcon = dialogs.updateApplyBusy || model.updateState != "idle";
    if (!c.initialized || nextFooterIcon != c.footerIcon) {
        c.footerIcon = nextFooterIcon;
        c.updateState = model.updateState;
        c.updateProgress = model.updateProgress;
        needLayout = true;
    } else if (model.updateState != c.updateState || std::fabs(model.updateProgress - c.updateProgress) >= 0.005) {
        c.updateState = model.updateState;
        c.updateProgress = model.updateProgress;
        invalidateControl(FooterVersion);
    }

    if (model.updateState == "verifying" || model.updateState == "installing") {
        SetTimer(window, 8, 30, nullptr);
    } else {
        KillTimer(window, 8);
    }

    std::wstring footerTip;
    if (model.updateState == "available" || model.updateState == "error") {
        std::wstring ver = tv::i18n::toWide(model.updateAvailable.empty() && dialogs.activeUpdateInfo
                                                ? dialogs.activeUpdateInfo->version
                                                : model.updateAvailable);
        footerTip = T(tv::i18n::Key::UpdateAvailableTitle);
        if (!ver.empty()) footerTip += L" (v" + ver + L")";
    } else if (model.updateState == "downloading") {
        footerTip = T(tv::i18n::Key::UpdateDownloading);
    } else if (model.updateState == "verifying") {
        footerTip = T(tv::i18n::Key::UpdateVerifying);
    } else if (model.updateState == "installing") {
        footerTip = T(tv::i18n::Key::UpdateInstalling);
    } else {
        footerTip = T(tv::i18n::Key::UpdateCheckMenu);
    }
    if (!c.initialized || footerTip != c.footerTooltip) {
        c.footerTooltip = footerTip;
        updateTooltipText(FooterVersion, footerTip);
    }

    showIfChanged(SettingsBtn, true);
    enableIfChanged(SettingsBtn, true);
    showIfChanged(Login, false);
    showIfChanged(RemoteUnlock, false);
    enableIfChanged(Login, model.reachable && !settingsBusy);
    enableIfChanged(RemoteUnlock, !serviceBusy);
    if (!c.initialized || model.login != c.login) {
        c.login = model.login;
        invalidateControl(Login);
    }
    if (!c.initialized || model.remoteUnlock != c.remoteUnlock) {
        c.remoteUnlock = model.remoteUnlock;
        invalidateControl(RemoteUnlock);
    }

    const bool wantFastPoll = model.reachable && model.url.empty() && model.networkError.empty();
    if (wantFastPoll != c.fastPoll) {
        c.fastPoll = wantFastPoll;
        SetTimer(window, 1, c.fastPoll ? 300 : 2000, nullptr);
    }

    c.initialized = true;
    startCardAnimation();
    if (needLayout)
        layout();
    if (needHeaderRedraw) {
        RECT ftr{0, px(height - kFooterH), px(width), px(height)};
        RedrawWindow(window, &ftr, nullptr, RDW_INVALIDATE);
    }
}

void apply(Snapshot next) {
    if (directToggleInFlight || desiredDirectEnabled.has_value()) {
        next.directEnabled = desiredDirectEnabled.value_or(model.directEnabled);
    }
    const bool tsWentOffline = !model.url.empty() && next.url.empty();
    const bool tsCameOnline = model.url.empty() && !next.url.empty();
    if (next.reachable) {
        if (next.updateState == "idle" && !dialogs.updateApplyBusy) {
            dialogs.activeUpdateInfo.reset();
        }
        if (dialogs.updateApplyBusy && next.updateState == "idle") {
            next.updateState = model.updateState;
            next.updateProgress = model.updateProgress;
            next.updateAvailable = model.updateAvailable;
            next.updateCurrent = model.updateCurrent;
        }
        if (!next.updateAvailable.empty()) {
            dialogs.activeUpdateCurrentVer = next.updateCurrent.empty() ? tv::updater::currentVersion() : next.updateCurrent;
        }
    } else if (dialogs.activeUpdateInfo && next.updateState == "idle" && !dialogs.updateApplyBusy) {
        next.updateState = "available";
        next.updateAvailable = dialogs.activeUpdateInfo->version;
        next.updateCurrent = dialogs.activeUpdateCurrentVer;
    }
    hasFetched = true;
    model = std::move(next);
    render();
    if (tsWentOffline || tsCameOnline)
        beginDiscovery();
    if (model.writeFailed)
        MessageBoxW(window, T(tv::i18n::Key::ErrUpdateLogin).c_str(), T(tv::i18n::Key::AppTitle).c_str(),
                    MB_ICONWARNING);
}

} // namespace panel_ui
