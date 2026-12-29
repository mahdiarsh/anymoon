#include "PanelState.h"

namespace panel_ui {

Snapshot model{};
HWND mainWindow = nullptr;
HWND hotButton = nullptr;
ShareTab shareTab = ShareTab::Tailscale;
std::vector<Control> controls(FirstPeer);
int hovered = 0, pressedControl = 0, focused = 0;
int pressedPeerRelay = -1;
int pressedPeerName = -1;
int pressedPeerStar = -1;
int pressedPeerMenu = -1;
int pressedPeerRemove = -1;
static int hoveredPeerName = -1;
static int hoveredPeerStar = -1;
static int hoveredPeerRemove = -1;
bool favoritesOnly = false;
std::vector<RecentEntry> recents;
std::vector<DisplayRow> displayRows;
std::vector<std::wstring> favoriteKeys;
tv::FlatMap<std::wstring, int> recentOnlineState;
std::wstring copiedPeerDns;
bool keyboardFocus = false;
float tabAnim = 0;
HWND tooltipHwnd = nullptr;
HWND wanIdEdit = nullptr;
HWND settingsPinEdit = nullptr;
HWND settingsAliasEdit = nullptr;
HWND settingsUrlEdit = nullptr;
HWND settingsRecDirEdit = nullptr;
HWND recentSearchEdit = nullptr;
bool recentSearchOpen = false;
std::wstring recentSearchQuery;
std::vector<IdSuggestion> idSuggestions;
bool win10CustomRounded = false;
bool settingsOpen = false;
std::string settingsPinModeDraft = "keep";
AppPrefs prefs{};
bool startupShowVddGuide = false, startupManualCheck = false, startupSilentCheck = false;
std::string appliedLanguage;
std::optional<QrCode> directQr;
std::wstring directQrText;
int directAddrIndex = 0;
bool directToggleInFlight = false;
std::optional<bool> desiredDirectEnabled;
float currentCardH = 124.0f, targetCardH = 124.0f;
float toggleAnim = 0.0f;
float wanToggleAnim = 0.0f;
bool userResized = false;
LARGE_INTEGER animLastQpc{}, animQpcFreq{};
bool tsCopied = false, directCopied = false, wanCopied = false, wanPinCopied = false, tsAiCopied = false, dirAiCopied = false;
bool hasFetched = false;
std::optional<bool> pending;
bool discovering = false, stalePeers = false;
std::vector<Peer> peers;
tv::FlatMap<std::wstring, ULONGLONG> connectingPeers;
tv::FlatMap<std::wstring, bool> wakingPeers;
tv::FlatMap<std::wstring, PeerWakeFeedback> peerWakeFeedback;

bool isPeerConnecting(const std::wstring &dns) {
    auto it = connectingPeers.find(dns);
    return it != connectingPeers.end() && GetTickCount64() < it->second;
}
tv::FlatMap<std::wstring, float> cardHoverAnim;
std::wstring connectingCardKey;
ULONGLONG connectingCardStartMs = 0;
ULONGLONG connectingCardUntilMs = 0;
ULONGLONG connectBtnAnimStartMs = 0;
ULONGLONG connectBtnAnimUntilMs = 0;

void startCardAnimTimer() {
    if (window && IsWindow(window)) {
        SetTimer(window, 18, 16, nullptr);
    }
}

void triggerCardConnecting(const std::wstring &key) {
    connectingCardKey = key;
    connectingCardStartMs = GetTickCount64();
    connectingCardUntilMs = connectingCardStartMs + 3500ULL;
    startCardAnimTimer();
    if (window && IsWindow(window)) InvalidateRect(window, nullptr, FALSE);
}

void triggerConnectBtnAnim() {
    connectBtnAnimStartMs = GetTickCount64();
    connectBtnAnimUntilMs = connectBtnAnimStartMs + 3500ULL;
    startCardAnimTimer();
    if (window && IsWindow(window)) InvalidateRect(window, nullptr, FALSE);
}
int scrollY = 0;
int recentsScrollY = 0;
bool busy = false, settingsBusy = false, serviceBusy = false;
int width = 520, height = 434;
std::optional<QrCode> qr;

static std::vector<int> focusOrder() {
    std::vector<int> order{TabTailscale, TabDirect, TabWan, WinMinBtn, WinCloseBtn, Copy, TsOpenConsole,
                           TsCopyAiBtn, DirPortPill, DirToggle, DirCopyAiBtn, DirAddrCombo, DirCopyBtn, DirResetBtn,
                           WanToggle, WanPinBox, WanCopyIdBtn, WanRegenBtn, WanConnectBtn,
                           SuggestBtn0, SuggestBtn1, SuggestBtn2,
                           ConnDiscBtn0, ConnDiscBtn1, ConnDiscBtn2, ConnDiscBtn3,
                           WanServerBtn, FavFilterBtn};
    for (int id = FirstPeer; id < int(controls.size()); ++id) order.push_back(id);
    order.insert(order.end(), {FooterVersion, DisconnectBtn, SettingsBtn, SettingsBackBtn, SetLoginToggle, SetUnlockToggle,
                               SetPinKeepBtn, SetPinCustomBtn, SetPinRotateBtn, SetPinSaveBtn,
                               SetQualityAutoBtn, SetQualityHdBtn, SetQualityEcoBtn,
                               SetAllowControlToggle, SetClipboardToggle, SetAudioToggle, SetTrustedFavToggle,
                               SetThemeSysBtn, SetThemeDarkBtn, SetThemeLightBtn,
                               SetAliasSaveBtn, SetUrlSaveBtn, SetUrlDefaultBtn, SetRecBrowseBtn, SetRecSaveBtn, SetClearRecentsBtn});
    return order;
}

static std::vector<std::wstring> splitLines(const std::wstring &s) {
    std::vector<std::wstring> out;
    size_t pos = 0;
    while (pos <= s.size()) {
        size_t nl = s.find(L'\n', pos);
        std::wstring line = (nl == std::wstring::npos) ? s.substr(pos) : s.substr(pos, nl - pos);
        while (!line.empty() && line.back() == L'\r') line.pop_back();
        if (!line.empty()) out.push_back(std::move(line));
        if (nl == std::wstring::npos) break;
        pos = nl + 1;
    }
    return out;
}

static std::wstring readRegString(const wchar_t *name) {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\AnyMoon", name, RRF_RT_REG_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS || size == 0)
        return {};
    std::wstring buf(size / sizeof(wchar_t), L'\0');
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\AnyMoon", name, RRF_RT_REG_SZ, nullptr, buf.data(), &size) != ERROR_SUCCESS)
        return {};
    buf.resize(wcslen(buf.c_str()));
    return buf;
}

static void writeRegString(const wchar_t *name, const std::wstring &value) {
    RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\AnyMoon", name, REG_SZ, value.c_str(),
                    DWORD((value.size() + 1) * sizeof(wchar_t)));
}

bool isKeyFavorite(const std::wstring &key) {
    return std::find(favoriteKeys.begin(), favoriteKeys.end(), key) != favoriteKeys.end();
}

std::wstring defaultRecordingsDir() {
    PWSTR docs = nullptr;
    std::wstring base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs)) && docs) {
        base = docs;
        CoTaskMemFree(docs);
        if (base.find(L"systemprofile") != std::wstring::npos || base.find(L"\\Public\\") != std::wstring::npos) {
            base.clear();
        }
    }
    if (base.empty()) {
        wchar_t up[MAX_PATH]{};
        if (GetEnvironmentVariableW(L"USERPROFILE", up, ARRAYSIZE(up)) > 0 && up[0]) {
            std::wstring p(up);
            if (p.find(L"systemprofile") == std::wstring::npos) {
                if (p.back() != L'\\' && p.back() != L'/') p.push_back(L'\\');
                base = p + L"Documents";
            }
        }
    }
    if (base.empty()) base = L"C:\\Users\\Public\\Documents";
    if (!base.empty() && base.back() != L'\\' && base.back() != L'/') base.push_back(L'\\');
    return base + L"AnyMoon Recorder";
}

void saveAppPrefs() {
    if (panel::isIsolated()) return;
    writeRegString(L"VideoQuality", tv::i18n::toWide(prefs.videoQuality));
    writeRegString(L"AllowControl", prefs.allowControl ? L"1" : L"0");
    writeRegString(L"ClipboardSync", prefs.clipboardSync ? L"1" : L"0");
    writeRegString(L"AudioEnabled", prefs.audioEnabled ? L"1" : L"0");
    writeRegString(L"TrustedFavorites", prefs.trustedFavorites ? L"1" : L"0");
    writeRegString(L"ThemeMode", tv::i18n::toWide(prefs.themeMode));
    writeRegString(L"ThemeExplicit", prefs.themeExplicit ? L"1" : L"0");
    writeRegString(L"DeviceAlias", prefs.deviceAlias);
    writeRegString(L"RecordingsDir", prefs.recordingsDir);
}

void loadAppPrefs() {
    if (panel::isIsolated()) return;
    auto q = readRegString(L"VideoQuality");
    if (q == L"auto" || q == L"hd60" || q == L"eco30") prefs.videoQuality = utf8(q);
    auto ac = readRegString(L"AllowControl");
    if (!ac.empty()) prefs.allowControl = (ac != L"0");
    auto cb = readRegString(L"ClipboardSync");
    if (!cb.empty()) prefs.clipboardSync = (cb != L"0");
    auto au = readRegString(L"AudioEnabled");
    if (!au.empty()) prefs.audioEnabled = (au != L"0");
    auto tf = readRegString(L"TrustedFavorites");
    if (!tf.empty()) prefs.trustedFavorites = (tf == L"1");
    auto tm = readRegString(L"ThemeMode");
    auto te = readRegString(L"ThemeExplicit");
    prefs.themeExplicit = (te == L"1");
    if (tm == L"dark" || tm == L"light") {
        prefs.themeMode = utf8(tm);
    } else if (tm == L"system" && prefs.themeExplicit) {
        prefs.themeMode = "system";
    } else {
        prefs.themeMode = "light";
    }
    prefs.deviceAlias = readRegString(L"DeviceAlias");
    if (prefs.deviceAlias.empty()) {
        wchar_t uBuf[128]{};
        DWORD uLen = ARRAYSIZE(uBuf);
        if (GetUserNameW(uBuf, &uLen) && uBuf[0]) {
            prefs.deviceAlias = uBuf;
        }
    }
    prefs.recordingsDir = readRegString(L"RecordingsDir");
    if (prefs.recordingsDir.empty()) {
        prefs.recordingsDir = defaultRecordingsDir();
    }
}

void saveRecents() {
    if (panel::isIsolated()) return;
    std::wstring favBuf;
    for (size_t i = 0; i < favoriteKeys.size(); ++i) {
        if (i > 0) favBuf += L'\n';
        favBuf += favoriteKeys[i];
    }
    writeRegString(L"FavoriteIds", favBuf);

    std::wstring recBuf;
    for (size_t i = 0; i < recents.size() && i < 20; ++i) {
        if (i > 0) recBuf += L'\n';
        recBuf += recents[i].mode + L'\t' + recents[i].key + L'\t' + recents[i].name + L'\t' + recents[i].url;
    }
    writeRegString(L"RecentConnections", recBuf);
}

void loadRecents() {
    favoriteKeys.clear();
    recents.clear();
    if (panel::isIsolated()) return;
    for (auto &line : splitLines(readRegString(L"FavoriteIds"))) {
        if (std::find(favoriteKeys.begin(), favoriteKeys.end(), line) == favoriteKeys.end())
            favoriteKeys.push_back(std::move(line));
    }
    for (auto &line : splitLines(readRegString(L"RecentConnections"))) {
        size_t t1 = line.find(L'\t');
        if (t1 == std::wstring::npos) continue;
        size_t t2 = line.find(L'\t', t1 + 1);
        if (t2 == std::wstring::npos) continue;
        size_t t3 = line.find(L'\t', t2 + 1);
        RecentEntry e;
        e.mode = line.substr(0, t1);
        e.key = line.substr(t1 + 1, t2 - t1 - 1);
        if (t3 == std::wstring::npos) {
            e.name = line.substr(t2 + 1);
        } else {
            e.name = line.substr(t2 + 1, t3 - t2 - 1);
            e.url = line.substr(t3 + 1);
        }
        e.favorite = isKeyFavorite(e.key);
        if (!e.key.empty()) recents.push_back(std::move(e));
    }
    rebuildDisplayRows();
}

void recordRecentConnection(const std::wstring &key, const std::wstring &name,
                            const std::wstring &mode, const std::wstring &url) {
    if (key.empty()) return;
    std::erase_if(recents, [&](const RecentEntry &e) { return e.key == key; });
    RecentEntry e;
    e.key = key;
    e.name = name.empty() ? key : name;
    e.mode = mode.empty() ? L"WAN" : mode;
    e.url = url;
    e.favorite = isKeyFavorite(key);
    recents.insert(recents.begin(), std::move(e));
    if (recents.size() > 20) recents.resize(20);
    saveRecents();
    rebuildDisplayRows();
}

void removeRecentConnection(const std::wstring &key) {
    if (key.empty()) return;
    std::erase_if(recents, [&](const RecentEntry &e) { return e.key == key; });
    std::erase_if(favoriteKeys, [&](const std::wstring &k) { return k == key; });
    recentOnlineState.erase(key);
    saveRecents();
    rebuildDisplayRows();
    recentsScrollY = std::clamp(recentsScrollY, 0, maxRecentsScrollY());
}

void toggleFavorite(const std::wstring &key) {
    if (key.empty()) return;
    auto it = std::find(favoriteKeys.begin(), favoriteKeys.end(), key);
    bool nowFav = false;
    if (it != favoriteKeys.end()) {
        favoriteKeys.erase(it);
    } else {
        favoriteKeys.push_back(key);
        nowFav = true;
    }
    for (auto &r : recents) {
        if (r.key == key) r.favorite = nowFav;
    }
    saveRecents();
    rebuildDisplayRows();
}

void renameRecentConnection(const std::wstring &key, const std::wstring &newName) {
    if (key.empty()) return;
    std::wstring trimmed = newName;
    while (!trimmed.empty() && (trimmed.front() == L' ' || trimmed.front() == L'\t')) trimmed.erase(trimmed.begin());
    while (!trimmed.empty() && (trimmed.back() == L' ' || trimmed.back() == L'\t')) trimmed.pop_back();
    if (trimmed.empty()) return;
    for (auto &r : recents) {
        if (r.key == key) {
            r.name = trimmed;
            break;
        }
    }
    saveRecents();
    rebuildDisplayRows();
}

static bool showSetNameDialog(HWND owner, const std::wstring &current, std::wstring &outName) {
    struct Ctx { std::wstring val; bool ok = false; HWND edit = nullptr; } ctx{current};
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT {
            auto *c = reinterpret_cast<Ctx *>(GetWindowLongPtrW(h, GWLP_USERDATA));
            switch (m) {
            case WM_CREATE: {
                auto *cs = reinterpret_cast<CREATESTRUCTW *>(l);
                c = reinterpret_cast<Ctx *>(cs->lpCreateParams);
                SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(c));
                HFONT f = CreateFontW(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
                HWND lbl = CreateWindowExW(0, L"STATIC", L"Display Name:", WS_CHILD | WS_VISIBLE, 18, 16, 260, 20, h, nullptr, nullptr, nullptr);
                c->edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", c->val.c_str(), WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 18, 40, 274, 28, h, nullptr, nullptr, nullptr);
                HWND okBtn = CreateWindowExW(0, L"BUTTON", L"Save", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 130, 82, 76, 30, h, reinterpret_cast<HMENU>(IDOK), nullptr, nullptr);
                HWND caBtn = CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 216, 82, 76, 30, h, reinterpret_cast<HMENU>(IDCANCEL), nullptr, nullptr);
                for (HWND ch : {lbl, c->edit, okBtn, caBtn}) SendMessageW(ch, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
                SetFocus(c->edit);
                SendMessageW(c->edit, EM_SETSEL, 0, -1);
                return 0;
            }
            case WM_COMMAND:
                if (LOWORD(w) == IDOK && c) {
                    wchar_t buf[128]{};
                    GetWindowTextW(c->edit, buf, ARRAYSIZE(buf));
                    c->val = buf;
                    c->ok = true;
                    DestroyWindow(h);
                } else if (LOWORD(w) == IDCANCEL) {
                    DestroyWindow(h);
                }
                return 0;
            case WM_CLOSE:
                DestroyWindow(h);
                return 0;
            }
            return DefWindowProcW(h, m, w, l);
        };
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        wc.lpszClassName = L"AnyMoon.SetNameDlg";
        RegisterClassExW(&wc);
        reg = true;
    }
    RECT pr{0, 0, 800, 600};
    if (owner) GetWindowRect(owner, &pr);
    int w = 326, h = 160;
    int x = pr.left + ((pr.right - pr.left) - w) / 2;
    int y = pr.top + ((pr.bottom - pr.top) - h) / 2;
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_TOPMOST, L"AnyMoon.SetNameDlg", L"Set Name",
                               WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE, x, y, w, h, owner, nullptr, GetModuleHandleW(nullptr), &ctx);
    if (owner) EnableWindow(owner, FALSE);
    MSG msg{};
    while (IsWindow(dlg) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (owner) { EnableWindow(owner, TRUE); SetForegroundWindow(owner); }
    if (ctx.ok) { outName = ctx.val; return true; }
    return false;
}

static void showCardContextMenu(HWND owner, size_t rowIdx, POINT clientPt) {
    if (rowIdx >= displayRows.size()) return;
    const auto row = displayRows[rowIdx];
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, 1, L"Connect");
    if (!row.isPeer) AppendMenuW(menu, MF_STRING, 2, L"Set Name…");
    if (row.key.rfind(L"id:", 0) == 0) AppendMenuW(menu, MF_STRING, 3, L"Copy ID");
    AppendMenuW(menu, MF_STRING, 4, row.favorite ? L"Remove from Favorites" : L"Add to Favorites");
    if (!row.isPeer) {
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, 5, L"Delete");
    }
    POINT screenPt = clientPt;
    ClientToScreen(owner, &screenPt);
    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, screenPt.x, screenPt.y, 0, owner, nullptr);
    DestroyMenu(menu);
    if (cmd == 1) {
        if (!row.isPeer) {
            if (row.key.rfind(L"id:", 0) == 0) connectToWanId(row.key.substr(3));
        } else if (row.peerIndex < peers.size()) {
            connectPeer(row.peerIndex);
        }
    } else if (cmd == 2 && !row.isPeer) {
        std::wstring newName;
        if (showSetNameDialog(owner, row.title, newName)) {
            renameRecentConnection(row.key, newName);
            render(true);
        }
    } else if (cmd == 3 && row.key.rfind(L"id:", 0) == 0) {
        std::wstring fmtId = row.subtitle.empty() ? row.key.substr(3) : row.subtitle;
        copyTextToClipboard(fmtId, 15);
    } else if (cmd == 4) {
        toggleFavorite(row.key);
        render(true);
    } else if (cmd == 5 && !row.isPeer) {
        removeRecentConnection(row.key);
        render(true);
    }
}

void rebuildDisplayRows() {
    displayRows.clear();
    std::wstring q = recentSearchQuery;
    std::transform(q.begin(), q.end(), q.begin(), [](wchar_t c) { return wchar_t(towlower(c)); });
    auto matchesQuery = [&](const std::wstring &title, const std::wstring &sub, const std::wstring &mode) {
        if (q.empty()) return true;
        auto containsCI = [&](const std::wstring &s) {
            std::wstring l = s;
            std::transform(l.begin(), l.end(), l.begin(), [](wchar_t c) { return wchar_t(towlower(c)); });
            return l.find(q) != std::wstring::npos;
        };
        return containsCI(title) || containsCI(sub) || containsCI(mode);
    };
    std::vector<std::wstring> seen;
    for (size_t i = 0; i < recents.size(); ++i) {
        const auto &r = recents[i];
        bool fav = isKeyFavorite(r.key);
        if (favoritesOnly && !fav) continue;
        std::wstring sub = r.mode;
        if (r.key.rfind(L"id:", 0) == 0 && r.key.size() == 12) {
            std::wstring d = r.key.substr(3);
            sub = d.substr(0, 3) + L"-" + d.substr(3, 3) + L"-" + d.substr(6, 3);
        }
        if (!matchesQuery(r.name, sub, r.mode)) continue;
        DisplayRow row;
        row.isPeer = false;
        row.recentIndex = i;
        row.key = r.key;
        row.title = r.name;
        row.mode = r.mode;
        row.subtitle = sub;
        row.favorite = fav;
        seen.push_back(r.key);
        displayRows.push_back(std::move(row));
    }
    for (size_t i = 0; i < peers.size(); ++i) {
        const auto &p = peers[i];
        std::wstring key = !p.dns.empty() ? (L"dns:" + p.dns) : (L"peer:" + tv::i18n::toWide(p.id));
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;
        bool fav = isKeyFavorite(key);
        if (favoritesOnly && !fav) continue;
        if (!matchesQuery(p.name, p.dns, L"Moonscale")) continue;
        DisplayRow row;
        row.isPeer = true;
        row.peerIndex = i;
        row.key = key;
        row.title = p.name;
        row.mode = L"Moonscale";
        row.favorite = fav;
        displayRows.push_back(std::move(row));
    }
}

static RECT recentsViewportRect() {
    int top = std::max(px(kHeaderH), px(deviceTop()) - scrollY);
    int bot = std::min(px(height - kFooterH), px(deviceTop() + devicesCardHeight()) - scrollY + px(4));
    return {px(16), top, px(width - 16), std::max(top, bot)};
}

static int hitPeerMenu(POINT pt) {
    RECT vp = recentsViewportRect();
    if (!PtInRect(&vp, pt)) return -1;
    for (size_t i = 0; i < displayRows.size(); ++i) {
        RECT rc = peerMenuRect(i);
        if (!IsRectEmpty(&rc) && PtInRect(&rc, pt))
            return int(i);
    }
    return -1;
}

static int hitPeerRemove(POINT pt) {
    RECT vp = recentsViewportRect();
    if (!PtInRect(&vp, pt)) return -1;
    for (size_t i = 0; i < displayRows.size(); ++i) {
        RECT rc = peerRemoveRect(i);
        if (!IsRectEmpty(&rc) && PtInRect(&rc, pt))
            return int(i);
    }
    return -1;
}

static int hitPeerStar(POINT pt) {
    RECT vp = recentsViewportRect();
    if (!PtInRect(&vp, pt)) return -1;
    for (size_t i = 0; i < displayRows.size(); ++i) {
        RECT rc = peerStarRect(i);
        if (!IsRectEmpty(&rc) && PtInRect(&rc, pt))
            return int(i);
    }
    return -1;
}

static int hitPeerRelay(POINT pt) {
    RECT vp = recentsViewportRect();
    if (!PtInRect(&vp, pt)) return -1;
    for (size_t i = 0; i < displayRows.size(); ++i) {
        if (!displayRows[i].isPeer) continue;
        RECT rc = peerRelayLinkRect(i);
        if (!IsRectEmpty(&rc) && PtInRect(&rc, pt))
            return int(i);
    }
    return -1;
}

static int hitPeerName(POINT pt) {
    RECT vp = recentsViewportRect();
    if (!PtInRect(&vp, pt)) return -1;
    for (size_t i = 0; i < displayRows.size(); ++i) {
        if (!displayRows[i].isPeer) continue;
        RECT rc = peerNameRect(i);
        if (!IsRectEmpty(&rc) && PtInRect(&rc, pt))
            return int(i);
    }
    return -1;
}

static void syncPeerNameTooltip(int idx) {
    if (!tooltipHwnd)
        return;
    if (idx == hoveredPeerName && idx < 0)
        return;
    hoveredPeerName = idx;
    TOOLINFOW tool{sizeof tool};
    tool.hwnd = window;
    tool.uId = kPeerNameTooltipId;
    if (idx >= 0 && size_t(idx) < displayRows.size() && displayRows[idx].isPeer &&
        !peers[displayRows[idx].peerIndex].url.empty()) {
        tool.rect = peerNameRect(size_t(idx));
        SendMessageW(tooltipHwnd, TTM_NEWTOOLRECTW, 0, LPARAM(&tool));
        updateTooltipText(int(kPeerNameTooltipId), peers[displayRows[idx].peerIndex].url);
    } else {
        SendMessageW(tooltipHwnd, TTM_NEWTOOLRECTW, 0, LPARAM(&tool));
        updateTooltipText(int(kPeerNameTooltipId), L"");
    }
}

void openTroubleshootingDocs() {
    const wchar_t *path = L"/docs#troubleshooting";
    if (model.language == "zh-Hans") path = L"/zh/docs#troubleshooting";
    else if (model.language == "zh-Hant") path = L"/zh-tw/docs#troubleshooting";
    else if (model.language == "ja") path = L"/ja/docs#troubleshooting";
    else if (model.language == "ko") path = L"/ko/docs#troubleshooting";
    else if (model.language == "de") path = L"/de/docs#troubleshooting";
    else if (model.language == "fr") path = L"/fr/docs#troubleshooting";
    else if (model.language == "es") path = L"/es/docs#troubleshooting";
    else if (model.language == "pt") path = L"/pt/docs#troubleshooting";
    std::wstring url = std::wstring(L"https://anymoon.com") + path;
    openUrl(url);
}

static int hitControl(POINT pt) {
    for (int id = QR; id < int(controls.size()); ++id) {
        if (id == QR || id == DirQrBtn || (id >= StatusLabel && id < FirstPeer)) continue;
        const auto &c = controls[id];
        if (!c.visible || !PtInRect(&c.rect, pt)) continue;
        if (c.scrollable && (pt.y < px(kHeaderH) || pt.y >= px(height - kFooterH))) continue;
        if (id >= FirstPeer) {
            RECT vp = recentsViewportRect();
            if (!PtInRect(&vp, pt)) continue;
        }
        if (c.scrollable && id < FirstPeer && id != WanConnectBtn && id != FavFilterBtn &&
            id != SearchToggleBtn &&
            !(id >= SettingsBackBtn && id <= SetUrlDefaultBtn) &&
            !(id >= ConnDiscBtn0 && id <= SetRecSaveBtn) &&
            pt.y >= pxf(82 + currentCardH) - scrollY) continue;
        return id;
    }
    return 0;
}

static wchar_t normalizeDigitChar(wchar_t ch) {
    if (ch >= 0x06F0 && ch <= 0x06F9) return wchar_t(L'0' + (ch - 0x06F0)); // Persian digits ۰-۹
    if (ch >= 0x0660 && ch <= 0x0669) return wchar_t(L'0' + (ch - 0x0660)); // Arabic-Indic digits ٠-٩
    return ch;
}

static bool readClipboardTextW(HWND owner, std::wstring &out) {
    out.clear();
    if (!OpenClipboard(owner)) return false;
    if (HANDLE hData = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto *p = static_cast<const wchar_t *>(GlobalLock(hData))) {
            out.assign(p);
            GlobalUnlock(hData);
            CloseClipboard();
            return true;
        }
    }
    if (HANDLE hAnsi = GetClipboardData(CF_TEXT)) {
        if (const auto *p = static_cast<const char *>(GlobalLock(hAnsi))) {
            int n = MultiByteToWideChar(CP_UTF8, 0, p, -1, nullptr, 0);
            UINT cp = CP_UTF8;
            if (n <= 0) {
                cp = CP_ACP;
                n = MultiByteToWideChar(cp, 0, p, -1, nullptr, 0);
            }
            if (n > 1) {
                out.resize(size_t(n - 1));
                MultiByteToWideChar(cp, 0, p, -1, out.data(), n);
            }
            GlobalUnlock(hAnsi);
            CloseClipboard();
            return !out.empty();
        }
    }
    CloseClipboard();
    return false;
}

static std::wstring sanitizeSingleLinePaste(const std::wstring &raw, bool extractDeviceId) {
    std::wstring clean;
    clean.reserve(raw.size());
    for (wchar_t ch : raw) {
        ch = normalizeDigitChar(ch);
        // Drop invisible directional / zero-width / BOM marks
        if ((ch >= 0x200B && ch <= 0x200F) || (ch >= 0x202A && ch <= 0x202E) || ch == 0xFEFF)
            continue;
        if (ch == L'\r' || ch == L'\n' || ch == L'\t' || ch == 0x00A0) {
            if (!clean.empty() && clean.back() != L' ') clean.push_back(L' ');
            continue;
        }
        clean.push_back(ch);
    }
    while (!clean.empty() && clean.front() == L' ') clean.erase(clean.begin());
    while (!clean.empty() && clean.back() == L' ') clean.pop_back();

    if (extractDeviceId) {
        // Extract digits; if clipboard has a 9-digit AnyMoon ID (plain, hyphenated, spaced, or in a URL), format XXX-XXX-XXX
        std::wstring digits;
        for (wchar_t ch : clean) {
            if (ch >= L'0' && ch <= L'9') digits.push_back(ch);
        }
        if (digits.size() == 9) {
            return digits.substr(0, 3) + L"-" + digits.substr(3, 3) + L"-" + digits.substr(6, 3);
        }
        // Also support pasting a portal URL like https://.../?target=144-427-933 or "... 144-427-933 ..."
        size_t pos = clean.find(L"target=");
        if (pos != std::wstring::npos) {
            std::wstring td;
            for (size_t i = pos + 7; i < clean.size() && clean[i] != L'&' && td.size() < 9; ++i) {
                if (clean[i] >= L'0' && clean[i] <= L'9') td.push_back(clean[i]);
            }
            if (td.size() == 9) {
                return td.substr(0, 3) + L"-" + td.substr(3, 3) + L"-" + td.substr(6, 3);
            }
        }
        // Look for a contiguous 9-digit (or 3-3-3 grouped) token anywhere inside pasted text
        for (size_t i = 0; i < clean.size(); ++i) {
            if (clean[i] < L'0' || clean[i] > L'9') continue;
            std::wstring run;
            size_t j = i;
            while (j < clean.size() && run.size() < 10) {
                wchar_t c = clean[j];
                if (c >= L'0' && c <= L'9') {
                    run.push_back(c);
                } else if (c == L'-' || c == L' ' || c == 0x2013 || c == 0x2014) {
                    // allowed separator inside ID
                } else {
                    break;
                }
                ++j;
            }
            if (run.size() == 9) {
                return run.substr(0, 3) + L"-" + run.substr(3, 3) + L"-" + run.substr(6, 3);
            }
            while (i + 1 < clean.size() && clean[i + 1] >= L'0' && clean[i + 1] <= L'9') ++i;
        }
    }
    return clean;
}

static bool handleEditShortcutKey(HWND h, UINT msg, WPARAM wp) {
    // Handle Ctrl+A/C/V/X/Z via physical virtual-key codes so shortcuts work on
    // Persian (fa-IR) and other non-Latin Windows keyboard layouts where TranslateMessage
    // does not emit WM_CHAR 0x16 (^V) for Win32 EDIT controls.
    if (msg == WM_KEYDOWN) {
        const bool ctrl = (GetKeyState(VK_CONTROL) < 0) && (GetKeyState(VK_MENU) >= 0);
        const bool shift = (GetKeyState(VK_SHIFT) < 0);
        if (ctrl && !shift) {
            if (wp == 'A') { SendMessageW(h, EM_SETSEL, 0, -1); return true; }
            if (wp == 'V') { SendMessageW(h, WM_PASTE, 0, 0); return true; }
            if (wp == 'C') { SendMessageW(h, WM_COPY, 0, 0); return true; }
            if (wp == 'X') { SendMessageW(h, WM_CUT, 0, 0); return true; }
            if (wp == 'Z') { SendMessageW(h, WM_UNDO, 0, 0); return true; }
        }
        if (shift && !ctrl && wp == VK_INSERT) {
            SendMessageW(h, WM_PASTE, 0, 0);
            return true;
        }
    }
    // Suppress control-char WM_CHAR generated on Latin layouts for the shortcuts handled above
    if (msg == WM_CHAR && (wp == 0x01 || wp == 0x03 || wp == 0x16 || wp == 0x18 || wp == 0x1A)) {
        return true;
    }
    return false;
}

static LRESULT CALLBACK editShortcutsProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR subId, DWORD_PTR) {
    if (handleEditShortcutKey(h, msg, wp)) return 0;
    if (msg == WM_PASTE) {
        std::wstring clip;
        if (readClipboardTextW(h, clip)) {
            std::wstring cleaned = sanitizeSingleLinePaste(clip, false);
            SendMessageW(h, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(cleaned.c_str()));
            return 0;
        }
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(h, editShortcutsProc, subId);
    }
    return DefSubclassProc(h, msg, wp, lp);
}

static LRESULT CALLBACK wanIdEditProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR subId, DWORD_PTR) {
    if (handleEditShortcutKey(h, msg, wp)) return 0;
    if (msg == WM_PASTE) {
        std::wstring clip;
        if (readClipboardTextW(h, clip)) {
            std::wstring cleaned = sanitizeSingleLinePaste(clip, true);
            std::wstring digits;
            for (wchar_t ch : cleaned) if (ch >= L'0' && ch <= L'9') digits.push_back(ch);
            if (digits.size() == 9 && cleaned.size() == 11 && cleaned[3] == L'-' && cleaned[7] == L'-') {
                SetWindowTextW(h, cleaned.c_str());
                SendMessageW(h, EM_SETSEL, cleaned.size(), cleaned.size());
            } else {
                SendMessageW(h, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(cleaned.c_str()));
            }
            return 0;
        }
    }
    if (msg == WM_KEYDOWN && wp == VK_ESCAPE) {
        if (!idSuggestions.empty()) {
            idSuggestions.clear();
            fitWindowHeight();
            layout();
            render(false);
            return 0;
        }
    }
    if (msg == WM_KEYDOWN && wp == VK_RETURN) {
        int len = GetWindowTextLengthW(h);
        std::wstring val(size_t(std::max(0, len)) + 1, L'\0');
        if (len > 0) GetWindowTextW(h, val.data(), len + 1);
        val.resize(wcslen(val.c_str()));
        std::wstring digits;
        for (wchar_t ch : val) {
            wchar_t d = normalizeDigitChar(ch);
            if (d >= L'0' && d <= L'9') digits.push_back(d);
        }
        if (digits.size() < 9 && !idSuggestions.empty()) {
            std::wstring chosen = idSuggestions[0].idFormatted;
            idSuggestions.clear();
            SetWindowTextW(h, chosen.c_str());
            SendMessageW(h, EM_SETSEL, chosen.size(), chosen.size());
            fitWindowHeight();
            layout();
            render(false);
            return 0;
        }
        idSuggestions.clear();
        connectToWanId(val, true);
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(h, wanIdEditProc, subId);
    }
    return DefSubclassProc(h, msg, wp, lp);
}

static RECT wanIdFrameRect() {
    RECT rc{};
    if (!wanIdEdit || !IsWindow(wanIdEdit) || !IsWindowVisible(wanIdEdit)) return rc;
    if (GetWindowRect(wanIdEdit, &rc) && window) {
        MapWindowPoints(nullptr, window, reinterpret_cast<POINT *>(&rc), 2);
        InflateRect(&rc, px(10), px(9));
    }
    return rc;
}

static void applyRoundedCorners(HWND w) {
    if (!w) return;
    // Windows 11 native hardware-rounded corners + shadow
    DWORD pref = 2; // DWMWCP_ROUND
    HRESULT hr = DwmSetWindowAttribute(w, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &pref, sizeof(pref));
    if (SUCCEEDED(hr)) {
        win10CustomRounded = false;
        MARGINS margins{0, 0, 1, 0};
        DwmExtendFrameIntoClientArea(w, &margins);
        COLORREF borderCol = theme.highContrast ? DWMWA_COLOR_DEFAULT : theme.line;
        DwmSetWindowAttribute(w, 34 /*DWMWA_BORDER_COLOR*/, &borderCol, sizeof(borderCol));
        return;
    }
    // Windows 10 fallback: clip strictly to the client rect so the invisible 8px
    // WS_OVERLAPPEDWINDOW resize frame never shows up as a dark/grey shadow halo.
    win10CustomRounded = true;
    MARGINS zeroMargins{0, 0, 0, 0};
    DwmExtendFrameIntoClientArea(w, &zeroMargins);
    RECT wr{}, cr{};
    if (GetWindowRect(w, &wr) && GetClientRect(w, &cr) && cr.right > cr.left && cr.bottom > cr.top) {
        POINT tl{cr.left, cr.top};
        ClientToScreen(w, &tl);
        int rx0 = tl.x - wr.left;
        int ry0 = tl.y - wr.top;
        int cw = cr.right - cr.left;
        int ch = cr.bottom - cr.top;
        int diam = std::max(18, px(24));
        // CreateRoundRectRgn needs +1 on right/bottom to cover exact [rx0..rx0+cw-1] x [ry0..ry0+ch-1]
        HRGN rgn = CreateRoundRectRgn(rx0, ry0, rx0 + cw + 1, ry0 + ch + 1, diam, diam);
        if (rgn && !SetWindowRgn(w, rgn, TRUE)) {
            DeleteObject(rgn);
        }
    }
}

static LRESULT onCreate(HWND w) {
    window = w;
    dpi = GetDpiForWindow(w);
    ensureD2D();
    colors();
    shareTab = loadShareTab();
    loadAppPrefs();
    colors();
    loadRecents();
    currentCardH = (shareTab == ShareTab::Tailscale) ? 120.0f : 112.0f;
    targetCardH = currentCardH;
    toggleAnim = model.directEnabled ? 1.0f : 0.0f;
    wanToggleAnim = model.wanEnabled ? 1.0f : 0.0f;

    tabAnim = (shareTab == ShareTab::Tailscale) ? 0.f : 1.f;
    wanIdEdit = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
        0, 0, 100, 24, w, reinterpret_cast<HMENU>(7003), GetModuleHandleW(nullptr), nullptr);
    auto makeUnifiedEditFont = [&]() -> HFONT {
        // Direct2D text sizes are in DIPs (px at 96dpi), NOT Win32 points (72dpi).
        // Using -px(13) matches Direct2D fmtRegular/fmtMedium 1:1 with crisp spacing.
        HFONT f = CreateFontW(
            -px(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        return f ? f : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    };
    if (wanIdEdit) {
        SendMessageW(wanIdEdit, WM_SETFONT, reinterpret_cast<WPARAM>(makeUnifiedEditFont()), TRUE);
        SendMessageW(wanIdEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Enter 9-digit ID or saved PC name"));
        SendMessageW(wanIdEdit, EM_LIMITTEXT, 64, 0);
        SetWindowSubclass(wanIdEdit, wanIdEditProc, 42, 0);
    }
    settingsPinEdit = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
        0, 0, 100, 24, w, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (settingsPinEdit) {
        SendMessageW(settingsPinEdit, WM_SETFONT, reinterpret_cast<WPARAM>(makeUnifiedEditFont()), TRUE);
        SendMessageW(settingsPinEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"4-digit PIN (empty = ask Accept)"));
        SendMessageW(settingsPinEdit, EM_LIMITTEXT, 32, 0);
        SetWindowSubclass(settingsPinEdit, editShortcutsProc, 43, 0);
    }
    settingsAliasEdit = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
        0, 0, 100, 24, w, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (settingsAliasEdit) {
        SendMessageW(settingsAliasEdit, WM_SETFONT, reinterpret_cast<WPARAM>(makeUnifiedEditFont()), TRUE);
        SendMessageW(settingsAliasEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Display name (default: Windows username)"));
        SendMessageW(settingsAliasEdit, EM_LIMITTEXT, 40, 0);
        SetWindowSubclass(settingsAliasEdit, editShortcutsProc, 44, 0);
    }
    settingsUrlEdit = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
        0, 0, 100, 24, w, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (settingsUrlEdit) {
        SendMessageW(settingsUrlEdit, WM_SETFONT, reinterpret_cast<WPARAM>(makeUnifiedEditFont()), TRUE);
        SendMessageW(settingsUrlEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Using default server (custom wss://...)"));
        SendMessageW(settingsUrlEdit, EM_LIMITTEXT, 200, 0);
        SetWindowSubclass(settingsUrlEdit, editShortcutsProc, 45, 0);
    }
    settingsRecDirEdit = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
        0, 0, 100, 24, w, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (settingsRecDirEdit) {
        SendMessageW(settingsRecDirEdit, WM_SETFONT, reinterpret_cast<WPARAM>(makeUnifiedEditFont()), TRUE);
        SendMessageW(settingsRecDirEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Documents\\AnyMoon Recorder"));
        SendMessageW(settingsRecDirEdit, EM_LIMITTEXT, 260, 0);
        SetWindowSubclass(settingsRecDirEdit, editShortcutsProc, 46, 0);
    }
    recentSearchEdit = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
        0, 0, 120, 22, w, reinterpret_cast<HMENU>(7002), GetModuleHandleW(nullptr), nullptr);
    if (recentSearchEdit) {
        SendMessageW(recentSearchEdit, WM_SETFONT, reinterpret_cast<WPARAM>(makeUnifiedEditFont()), TRUE);
        SendMessageW(recentSearchEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Search ID or name…"));
        SendMessageW(recentSearchEdit, EM_LIMITTEXT, 64, 0);
        SetWindowSubclass(recentSearchEdit, editShortcutsProc, 47, 0);
    }
    applyRoundedCorners(w);
    tooltipHwnd = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP,
                                  0, 0, 0, 0, w, nullptr, GetModuleHandleW(nullptr), nullptr);
    for (int id : {int(SettingsBtn), int(DirPortPill), int(DirResetBtn), int(FooterVersion), int(kPeerNameTooltipId)}) {
        TOOLINFOW tool{sizeof tool};
        tool.uFlags = TTF_SUBCLASS;
        tool.hwnd = w;
        tool.uId = id;
        SendMessageW(tooltipHwnd, TTM_ADDTOOLW, 0, LPARAM(&tool));
    }
    resetRenderCache();
    hasFetched = false;
    fonts();
    model.remoteUnlock = serviceInstalled();
    render(true);
    SetTimer(w, 1, 2000, nullptr);
    SetTimer(w, 3, 8000, nullptr);
    SetTimer(w, 5, (startupManualCheck || startupSilentCheck || startupShowVddGuide) ? 600 : 5000, nullptr);
    SetTimer(w, 6, 3u * 60u * 1000u, nullptr);
    SetTimer(w, 17, 15000, nullptr);
    refresh();
    beginDiscovery();
    pollRecentStatuses();
    syncRecordingsDirToHost(prefs.recordingsDir);
    return 0;
}

static LRESULT onLeftButtonDown(HWND w, LPARAM b) {
    POINT pt{GET_X_LPARAM(b), GET_Y_LPARAM(b)};
    if (RECT idFrame = wanIdFrameRect(); !IsRectEmpty(&idFrame) && PtInRect(&idFrame, pt)) {
        SetFocus(wanIdEdit);
        int len = GetWindowTextLengthW(wanIdEdit);
        SendMessageW(wanIdEdit, EM_SETSEL, len, len);
        return 0;
    }
    if (int rmIdx = hitPeerRemove(pt); rmIdx >= 0) {
        SetFocus(w);
        pressedPeerRemove = rmIdx;
        pressedPeerStar = -1;
        pressedPeerRelay = -1;
        pressedPeerName = -1;
        pressedControl = 0;
        keyboardFocus = false;
        SetCapture(w);
        return 0;
    }
    if (int menuIdx = hitPeerMenu(pt); menuIdx >= 0) {
        SetFocus(w);
        pressedPeerMenu = menuIdx;
        pressedPeerStar = -1;
        pressedPeerRelay = -1;
        pressedPeerName = -1;
        pressedControl = 0;
        keyboardFocus = false;
        SetCapture(w);
        return 0;
    }
    if (int starIdx = hitPeerStar(pt); starIdx >= 0) {
        SetFocus(w);
        pressedPeerStar = starIdx;
        pressedPeerRelay = -1;
        pressedPeerName = -1;
        pressedControl = 0;
        keyboardFocus = false;
        SetCapture(w);
        return 0;
    }
    if (int relayIdx = hitPeerRelay(pt); relayIdx >= 0) {
        SetFocus(w);
        pressedPeerRelay = relayIdx;
        pressedPeerName = -1;
        pressedPeerStar = -1;
        pressedControl = 0;
        keyboardFocus = false;
        SetCapture(w);
        return 0;
    }
    if (int nameIdx = hitPeerName(pt); nameIdx >= 0) {
        SetFocus(w);
        pressedPeerName = nameIdx;
        pressedPeerRelay = -1;
        pressedPeerStar = -1;
        pressedControl = 0;
        keyboardFocus = false;
        SetCapture(w);
        return 0;
    }
    int id = hitControl(pt);
    if (id && controls[id].enabled) {
        SetFocus(w);
        focused = hovered = pressedControl = id;
        pressedPeerRelay = -1;
        pressedPeerName = -1;
        pressedPeerStar = -1;
        keyboardFocus = false;
        SetCapture(w);
        InvalidateRect(w, nullptr, FALSE);
    }
    return 0;
}

static LRESULT onLeftButtonUp(HWND w, LPARAM b) {
    POINT pt{GET_X_LPARAM(b), GET_Y_LPARAM(b)};
    int rmIdx = pressedPeerRemove;
    pressedPeerRemove = -1;
    int menuIdx = pressedPeerMenu;
    pressedPeerMenu = -1;
    int starIdx = pressedPeerStar;
    pressedPeerStar = -1;
    int relayIdx = pressedPeerRelay;
    pressedPeerRelay = -1;
    int nameIdx = pressedPeerName;
    pressedPeerName = -1;
    int id = pressedControl;
    pressedControl = 0;
    if (GetCapture() == w) ReleaseCapture();
    hovered = hitControl(pt);
    InvalidateRect(w, nullptr, FALSE);
    if (rmIdx >= 0) {
        if (rmIdx == hitPeerRemove(pt) && size_t(rmIdx) < displayRows.size()) {
            removeRecentConnection(displayRows[rmIdx].key);
            render(true);
        }
        return 0;
    }
    if (menuIdx >= 0) {
        if (menuIdx == hitPeerMenu(pt) && size_t(menuIdx) < displayRows.size()) {
            showCardContextMenu(w, size_t(menuIdx), pt);
        }
        return 0;
    }
    if (starIdx >= 0) {
        if (starIdx == hitPeerStar(pt) && size_t(starIdx) < displayRows.size()) {
            toggleFavorite(displayRows[starIdx].key);
            render(true);
        }
        return 0;
    }
    if (relayIdx >= 0) {
        if (relayIdx == hitPeerRelay(pt)) openTroubleshootingDocs();
        return 0;
    }
    if (nameIdx >= 0) {
        if (nameIdx == hitPeerName(pt) && size_t(nameIdx) < displayRows.size() && displayRows[nameIdx].isPeer) {
            const auto &p = peers[displayRows[nameIdx].peerIndex];
            if (!p.url.empty()) {
                copyTextToClipboard(p.url);
                copiedPeerDns = p.dns;
                SetTimer(w, 11, 1500, nullptr);
                invalidateControl(FirstPeer + nameIdx);
            }
        }
        return 0;
    }
    if (id == hovered) activate(id);
    return 0;
}

static LRESULT onHitTest(HWND w, WPARAM a, LPARAM b) {
    POINT pt{GET_X_LPARAM(b), GET_Y_LPARAM(b)};
    RECT cr{};
    GetClientRect(w, &cr);
    POINT tl{cr.left, cr.top}, br{cr.right, cr.bottom};
    ClientToScreen(w, &tl);
    ClientToScreen(w, &br);
    int border = px(5);
    if (pt.y >= tl.y && pt.y < tl.y + border)
        return HTTOP;
    if (pt.y <= br.y && pt.y > br.y - border)
        return HTBOTTOM;
    LRESULT hit = DefWindowProcW(w, WM_NCHITTEST, a, b);
    if (hit == HTCLIENT) {
        ScreenToClient(w, &pt);
        if (RECT idFrame = wanIdFrameRect(); !IsRectEmpty(&idFrame) && PtInRect(&idFrame, pt))
            return HTCLIENT;
        return hitControl(pt) ? HTCLIENT : HTCAPTION;
    }
    if (hit == HTLEFT || hit == HTRIGHT)
        return HTBORDER;
    if (hit == HTTOPLEFT || hit == HTTOPRIGHT)
        return HTTOP;
    if (hit == HTBOTTOMLEFT || hit == HTBOTTOMRIGHT)
        return HTBOTTOM;
    return hit;
}

LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM a, LPARAM b) {
    switch (msg) {
    case WM_CREATE:
        return onCreate(w);
    case WM_PAINT:
        paint();
        return 0;
    case WM_GETOBJECT:
        return handlePanelGetObject(w, a, b);
    case WM_ERASEBKGND:
        return 1;
    case WM_CTLCOLOREDIT: {
        if (reinterpret_cast<HWND>(b) == wanIdEdit ||
            reinterpret_cast<HWND>(b) == settingsPinEdit ||
            reinterpret_cast<HWND>(b) == settingsAliasEdit ||
            reinterpret_cast<HWND>(b) == settingsUrlEdit ||
            reinterpret_cast<HWND>(b) == settingsRecDirEdit ||
            reinterpret_cast<HWND>(b) == recentSearchEdit) {
            HDC hdc = reinterpret_cast<HDC>(a);
            SetTextColor(hdc, ink);
            SetBkColor(hdc, bg);
            static HBRUSH s_bgBrush = nullptr;
            static COLORREF s_lastBg = 0xFFFFFFFF;
            if (!s_bgBrush || s_lastBg != bg) {
                if (s_bgBrush) DeleteObject(s_bgBrush);
                s_bgBrush = CreateSolidBrush(bg);
                s_lastBg = bg;
            }
            return reinterpret_cast<LRESULT>(s_bgBrush);
        }
        break;
    }
    case WM_COMMAND: {
        if (LOWORD(a) == 7002 && HIWORD(a) == EN_CHANGE && recentSearchEdit && IsWindow(recentSearchEdit)) {
            wchar_t buf[128]{};
            GetWindowTextW(recentSearchEdit, buf, ARRAYSIZE(buf));
            recentSearchQuery = buf;
            rebuildDisplayRows();
            recentsScrollY = 0;
            render(true);
            return 0;
        }
        if (LOWORD(a) == 7003 && HIWORD(a) == EN_CHANGE && wanIdEdit && IsWindow(wanIdEdit)) {
            rebuildIdSuggestions();
            fitWindowHeight();
            layout();
            render(false);
            return 0;
        }
        break;
    }
    case WM_MOUSEMOVE: {
        POINT pt{GET_X_LPARAM(b), GET_Y_LPARAM(b)};
        int id = hitControl(pt);
        if (hovered != id) {
            int prev = hovered;
            hovered = id;
            if (prev >= FirstPeer || id >= FirstPeer) {
                startCardAnimTimer();
                InvalidateRect(w, nullptr, FALSE);
            } else {
                if (prev) invalidateControl(prev);
                if (id) invalidateControl(id);
            }
        }
        syncPeerNameTooltip(hitPeerName(pt));
        int newStar = hitPeerStar(pt);
        if (hoveredPeerStar != newStar) {
            int prevStar = hoveredPeerStar;
            hoveredPeerStar = newStar;
            if (prevStar >= 0) invalidateControl(FirstPeer + prevStar);
            if (newStar >= 0) invalidateControl(FirstPeer + newStar);
        }
        int newRm = hitPeerRemove(pt);
        if (hoveredPeerRemove != newRm) {
            int prevRm = hoveredPeerRemove;
            hoveredPeerRemove = newRm;
            if (prevRm >= 0) invalidateControl(FirstPeer + prevRm);
            if (newRm >= 0) invalidateControl(FirstPeer + newRm);
        }
        TRACKMOUSEEVENT track{sizeof track, TME_LEAVE, w};
        TrackMouseEvent(&track);
        return 0;
    }
    case WM_NCPAINT:
        if (win10CustomRounded) return 0;
        break;
    case WM_NCACTIVATE:
        if (win10CustomRounded) return TRUE;
        break;
    case WM_SETCURSOR: {
        if (LOWORD(b) == HTCLIENT) {
            POINT pt{};
            if (GetCursorPos(&pt) && ScreenToClient(w, &pt)) {
                int cid = hitControl(pt);
                if (cid >= FirstPeer || hitPeerMenu(pt) >= 0 || hitPeerRemove(pt) >= 0 || hitPeerStar(pt) >= 0 ||
                    hitPeerRelay(pt) >= 0 || hitPeerName(pt) >= 0 ||
                    (cid >= ConnDiscBtn0 && cid <= SuggestBtn2)) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
            }
        }
        break;
    }
    case WM_MOUSELEAVE: {
        bool hadCardHover = (hovered >= FirstPeer);
        hovered = 0;
        hoveredPeerStar = -1;
        hoveredPeerRemove = -1;
        syncPeerNameTooltip(-1);
        if (hadCardHover) startCardAnimTimer();
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONDOWN:
        return onLeftButtonDown(w, b);
    case WM_LBUTTONUP:
        return onLeftButtonUp(w, b);
    case WM_CAPTURECHANGED:
        pressedControl = 0;
        pressedPeerRelay = -1;
        pressedPeerName = -1;
        pressedPeerStar = -1;
        pressedPeerRemove = -1;
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_KEYDOWN:
        if (a == 'V' && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0 &&
            shareTab == ShareTab::Wan && !settingsOpen && wanIdEdit && IsWindowVisible(wanIdEdit)) {
            SetFocus(wanIdEdit);
            SendMessageW(wanIdEdit, WM_PASTE, 0, 0);
            return 0;
        }
        if (a == VK_TAB) {
            auto order = focusOrder();
            std::erase_if(order, [](int id) { return !controls[id].visible || !controls[id].enabled; });
            if (order.empty()) return 0;
            auto it = std::find(order.begin(), order.end(), focused);
            if (GetKeyState(VK_SHIFT) < 0) focused = *(it == order.begin() || it == order.end() ? order.end()-1 : it-1);
            else focused = it == order.end() || it+1 == order.end() ? order.front() : *(it+1);
            keyboardFocus = true;
            const auto &c = controls[focused];
            if (c.scrollable) {
                scrollY += std::min(0L, c.rect.top - px(kHeaderH)) +
                           std::max(0L, c.rect.bottom - px(height - kFooterH));
            }
            layout();
            return 0;
        }
        if (a == VK_SPACE || a == VK_RETURN) {
            if (!(b & (1L << 30))) activate(focused);
            return 0;
        }
        break;
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
    case WM_THEMECHANGED:
        if (window) {
            discardPanelTarget();
            colors();
            fonts();
            layout();
            RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE);
        }
        break;
    case WM_SIZE:
        if (a != SIZE_MINIMIZED && LOWORD(b) > 0 && HIWORD(b) > 0) {
            applyRoundedCorners(w);
            if (theme.hwndRT && FAILED(theme.hwndRT->Resize(D2D1::SizeU(LOWORD(b), HIWORD(b)))))
                discardPanelTarget();
            layout();
            if (IsWindowVisible(w))
                RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        }
        return 0;
    case WM_MOUSEWHEEL: {
        int maxRy = maxRecentsScrollY();
        int maxVy = maxContentScroll();
        int delta = MulDiv(GET_WHEEL_DELTA_WPARAM(a), px(56), WHEEL_DELTA);
        if (!settingsOpen && maxRy > 0) {
            recentsScrollY = std::clamp(recentsScrollY - delta, 0, maxRy);
            layoutDevices();
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        }
        scrollY = std::clamp(scrollY - MulDiv(GET_WHEEL_DELTA_WPARAM(a), px(48), WHEEL_DELTA), 0, maxVy);
        layout();
        return 0;
    }
    case WM_NCCALCSIZE: {
        if (a == TRUE) {
            auto *params = reinterpret_cast<NCCALCSIZE_PARAMS *>(b);
            int curDpi = GetDpiForWindow(w);
            int frameX = GetSystemMetricsForDpi(SM_CXFRAME, curDpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, curDpi);
            int frameY = GetSystemMetricsForDpi(SM_CYFRAME, curDpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, curDpi);
            params->rgrc[0].left += frameX;
            params->rgrc[0].right -= frameX;
            params->rgrc[0].bottom -= frameY;
            return 0;
        }
        return 0;
    }
    case WM_NCHITTEST:
        return onHitTest(w, a, b);
    case WM_ENTERSIZEMOVE:
        userResized = true;
        return 0;
    case WM_SIZING: {
        auto *rc = reinterpret_cast<RECT *>(b);
        int frameX = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        int frameY = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        int fixedW = px(kDefaultW) + frameX * 2;
        int minH = px(kMinH) + frameY;
        int maxH = px(kMaxH) + frameY;
        rc->right = rc->left + fixedW;
        int curH = rc->bottom - rc->top;
        if (curH < minH) {
            if (a == WMSZ_TOP || a == WMSZ_TOPLEFT || a == WMSZ_TOPRIGHT)
                rc->top = rc->bottom - minH;
            else
                rc->bottom = rc->top + minH;
        } else if (curH > maxH) {
            if (a == WMSZ_TOP || a == WMSZ_TOPLEFT || a == WMSZ_TOPRIGHT)
                rc->top = rc->bottom - maxH;
            else
                rc->bottom = rc->top + maxH;
        }
        return TRUE;
    }
    case WM_GETMINMAXINFO: {
        auto limits = (MINMAXINFO *)b;
        int frameX = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        int frameY = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        limits->ptMinTrackSize = {MulDiv(400, dpi, 96) + frameX * 2, MulDiv(315, dpi, 96) + frameY};
        return 0;
    }
    case WM_DPICHANGED: {
        discardPanelTarget();
        if (HIWORD(a) >= 96)
            dpi = HIWORD(a);
        fonts();
        if (auto r = reinterpret_cast<const RECT *>(b)) {
            SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER);
        } else {
            fitWindowHeight();
        }
        layout();
        RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE);
        return 0;
    }
    case WM_DISPLAYCHANGE: {
        if (window) {
            discardPanelTarget();
            UINT newDpi = GetDpiForWindow(w);
            if (newDpi >= 96)
                dpi = newDpi;
            fonts();
            fitWindowHeight();
            layout();
            RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE);
        }
        return 0;
    }
    case WM_TIMER:
        return handlePanelTimer(w, a);
    case WM_DESTROY:
        for (UINT_PTR tid : {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 11u, 12u, 13u, 14u, 15u, 16u, 17u, 18u})
            KillTimer(w, tid);
        if (portWindow && IsWindow(portWindow))
            DestroyWindow(portWindow);
        if (vddWindow && IsWindow(vddWindow))
            DestroyWindow(vddWindow);
        if (tooltipHwnd && IsWindow(tooltipHwnd))
            DestroyWindow(tooltipHwnd);
        tooltipHwnd = nullptr;
        discardPanelTarget();
        detachPanelUia(w);
        window = nullptr;
        resetRenderCache();
        PostQuitMessage(0);
        return 0;
    }
    if (msg >= WM_APP)
        return handlePanelAppMessage(w, msg, a, b);
    return DefWindowProcW(w, msg, a, b);
}
} // namespace panel_ui

using namespace panel_ui;

namespace tv {
int runPanel(HINSTANCE instance, std::wstring_view argStr, int show) {
    if (argStr.find(L"--check-updates-silent") != std::wstring_view::npos)
        startupSilentCheck = true;
    else if (argStr.find(L"--check-updates") != std::wstring_view::npos)
        startupManualCheck = true;
    else if (argStr.find(L"--show-vdd-guide") != std::wstring_view::npos)
        startupShowVddGuide = true;

    std::wstring mutexName = panel::isIsolated()
        ? (L"Local\\AnyMoon.NativePanel." + std::to_wstring(panel::apiPort()))
        : L"Local\\AnyMoon.NativePanel";
    HANDLE mutex = CreateMutexW(nullptr, FALSE, mutexName.c_str());
    if (!mutex)
        return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (!panel::isIsolated()) {
            if (auto existing = FindWindowW(mainClass, nullptr)) {
                ShowWindow(existing, IsIconic(existing) ? SW_RESTORE : SW_SHOW);
                SetForegroundWindow(existing);
                if (startupManualCheck)
                    PostMessageW(existing, triggerManualUpdateCheck, 0, 0);
                else if (startupSilentCheck)
                    PostMessageW(existing, triggerSilentUpdateCheck, 0, 0);
            }
        }
        CloseHandle(mutex);
        return 0;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX cc{sizeof cc, ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&cc);
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = instance;
    wc.lpszClassName = mainClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    RegisterClassW(&wc);
    wc.lpfnWndProc = portProc;
    wc.lpszClassName = portClass;
    RegisterClassW(&wc);
    wc.lpfnWndProc = vddProc;
    wc.lpszClassName = vddClass;
    RegisterClassW(&wc);
    dpi = GetDpiForSystem();
    readScale();
    int frameX = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
    int frameY = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
    int initW = px(kDefaultW) + frameX * 2;
    int initH = px(kMinH) + frameY;
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    auto w = CreateWindowExW(
        0, mainClass, L"AnyMoon",
        (WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX) | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, std::min<int>(initW, work.right - work.left),
        std::min<int>(initH, work.bottom - work.top), nullptr, nullptr, instance, nullptr);
    if (!w) {
        CoUninitialize();
        CloseHandle(mutex);
        return 1;
    }
    int actualDpi = GetDpiForWindow(w);
    if (actualDpi && actualDpi != dpi) {
        dpi = actualDpi;
        int fx = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        int fy = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        MONITORINFO mi{sizeof mi};
        if (GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi))
            work = mi.rcWork;
        int correctedW = std::min<int>(px(kDefaultW) + fx * 2, work.right - work.left);
        int correctedH = std::min<int>(px(kMinH) + fy, work.bottom - work.top);
        SetWindowPos(w, nullptr, 0, 0, correctedW, correctedH, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOZORDER);
        fonts();
    } else {
        SetWindowPos(w, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
    }
    fitWindowHeight();
    applyRoundedCorners(w);
    layout();
    ShowWindow(w, show);
    UpdateWindow(w);
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (portWindow && (msg.hwnd == portWindow || IsChild(portWindow, msg.hwnd))) {
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
                DestroyWindow(portWindow);
                continue;
            }
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {
                applyPortFromPopover();
                continue;
            }
        }
        if (vddWindow && (msg.hwnd == vddWindow || IsChild(vddWindow, msg.hwnd)) &&
            msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE && !vddBusy) {
            DestroyWindow(vddWindow);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_F5) {
            refresh();
            beginDiscovery();
            continue;
        }
        if (!(portWindow && IsDialogMessageW(portWindow, &msg)) &&
            !(vddWindow && IsDialogMessageW(vddWindow, &msg))) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    releaseRenderResources();
    CoUninitialize();
    CloseHandle(mutex);
    return 0;
}
} // namespace tv
