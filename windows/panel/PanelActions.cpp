#include "DefaultServer.h"
#include "PanelState.h"
#include "WanClient.h"
#include "WinFs.h"

namespace panel_ui {
namespace {
std::wstring toLowerCopy(std::wstring_view s) {
    std::wstring out(s);
    for (auto &ch : out)
        ch = towlower(ch);
    return out;
}

bool focusExistingPeerWindow(const std::wstring &peerName) {
    if (peerName.empty())
        return false;
    struct FindCtx {
        HWND self;
        std::wstring needle;
        HWND found = nullptr;
    } ctx{window, toLowerCopy(peerName), nullptr};

    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto *c = reinterpret_cast<FindCtx *>(lp);
            if (hwnd == c->self || !IsWindowVisible(hwnd))
                return TRUE;
            int len = GetWindowTextLengthW(hwnd);
            if (len <= 0)
                return TRUE;
            std::wstring title(size_t(len) + 1, L'\0');
            int got = GetWindowTextW(hwnd, title.data(), len + 1);
            if (got <= 0)
                return TRUE;
            title.resize(size_t(got));
            auto lower = toLowerCopy(title);
            const std::wstring prefix = c->needle + L" \u00B7 ";
            const std::wstring tightPrefix = c->needle + L" \u00B7";
            if (lower.find(L"anymoon") != std::wstring::npos &&
                (lower.rfind(prefix, 0) == 0 || lower.rfind(tightPrefix, 0) == 0)) {
                c->found = hwnd;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));

    if (!ctx.found)
        return false;
    if (IsIconic(ctx.found))
        ShowWindow(ctx.found, SW_RESTORE);
    SetForegroundWindow(ctx.found);
    return true;
}
std::wstring findInstalledChrome() {
    static constexpr wchar_t kAppPaths[] =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\chrome.exe";
    const HKEY kRoots[] = {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE};
    for (HKEY root : kRoots) {
        wchar_t buf[MAX_PATH]{};
        DWORD sz = sizeof(buf);
        if (RegGetValueW(root, kAppPaths, nullptr, RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS &&
            buf[0] != L'\0') {
            std::wstring path(buf);
            if (path.size() >= 2 && path.front() == L'"' && path.back() == L'"')
                path = path.substr(1, path.size() - 2);
            if (tv::fs::exists(path))
                return path;
        }
    }
    const KNOWNFOLDERID kFolders[] = {
        FOLDERID_ProgramFiles,
        FOLDERID_ProgramFilesX86,
        FOLDERID_LocalAppData,
    };
    for (const auto &folderId : kFolders) {
        PWSTR folder = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(folderId, 0, nullptr, &folder)) && folder) {
            auto candidate = tv::fs::join(folder, L"Google\\Chrome\\Application\\chrome.exe");
            CoTaskMemFree(folder);
            if (tv::fs::exists(candidate))
                return candidate;
        }
    }
    return {};
}
} // namespace
LRESULT CALLBACK hoverProc(HWND w, UINT msg, WPARAM a, LPARAM b, UINT_PTR subclassId, DWORD_PTR) {
    if (msg == WM_ERASEBKGND)
        return 1;
    if (msg == WM_MOUSEMOVE && hotButton != w) {
        auto old = hotButton;
        hotButton = w;
        if (old)
            InvalidateRect(old, nullptr, FALSE);
        TRACKMOUSEEVENT track{sizeof track, TME_LEAVE, w, 0};
        TrackMouseEvent(&track);
        InvalidateRect(w, nullptr, FALSE);
    }
    if ((msg == WM_MOUSELEAVE || msg == WM_NCDESTROY) && hotButton == w) {
        hotButton = nullptr;
        if (msg == WM_MOUSELEAVE)
            InvalidateRect(w, nullptr, FALSE);
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(w, hoverProc, subclassId);
    }
    return DefSubclassProc(w, msg, a, b);
}

void refresh() {
    if (busy || IsIconic(window))
        return;
    busy = true;
    auto change = pending;
    pending.reset();
    HWND owner = window;
    std::thread([owner, change] {
        auto result = std::make_unique<Snapshot>(fetch(change));
        if (PostMessageW(owner, fetched, change.has_value(), (LPARAM)result.get()))
            result.release();
    }).detach();
}

std::wstring currentDirectShareUrl() {
    if (model.directAddresses.empty())
        return {};
    int idx = std::clamp(directAddrIndex, 0, int(model.directAddresses.size()) - 1);
    const auto &a = model.directAddresses[idx];
    return a.shareUrl.empty() ? a.url : a.shareUrl;
}

void copyTextToClipboard(const std::wstring &text, UINT timerId, UINT durationMs) {
    if (text.empty())
        return;
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    auto mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        if (auto p = GlobalLock(mem)) {
            memcpy(p, text.c_str(), bytes);
            GlobalUnlock(mem);
            if (OpenClipboard(window)) {
                bool ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, mem);
                CloseClipboard();
                if (ok) {
                    if (timerId == 2)
                        tsCopied = true;
                    if (timerId == 4)
                        directCopied = true;
                    if (timerId == 15)
                        wanCopied = true;
                    if (timerId == 16)
                        wanPinCopied = true;
                    if (timerId == 12)
                        tsAiCopied = true;
                    if (timerId == 13)
                        dirAiCopied = true;
                    if (timerId) {
                        SetTimer(window, timerId, durationMs, nullptr);
                        render();
                    }
                    return;
                }
            }
        }
        GlobalFree(mem);
    }
    MessageBoxW(window, T(tv::i18n::Key::ErrClipboardBusy).c_str(), T(tv::i18n::Key::AppTitle).c_str(),
                MB_ICONINFORMATION);
}

static std::wstring redactTokens(const std::wstring &input) {
    std::wstring out;
    out.reserve(input.size());
    auto isWord = [](wchar_t c) {
        return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'_';
    };
    auto isDelim = [](wchar_t c) {
        return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == L'&' || c == L'\'' || c == L'"' ||
               c == L'`' || c == L',' || c == L';' || c == L')' || c == L']';
    };
    const size_t n = input.size();
    for (size_t i = 0; i < n;) {
        bool boundary = (i == 0) || !isWord(input[i - 1]);
        if (boundary && i + 6 <= n &&
            (input[i] == L't' || input[i] == L'T') &&
            (input[i + 1] == L'o' || input[i + 1] == L'O') &&
            (input[i + 2] == L'k' || input[i + 2] == L'K') &&
            (input[i + 3] == L'e' || input[i + 3] == L'E') &&
            (input[i + 4] == L'n' || input[i + 4] == L'N') &&
            input[i + 5] == L'=') {
            out += L"token=<redacted>";
            i += 6;
            while (i < n && !isDelim(input[i])) ++i;
            continue;
        }
        out.push_back(input[i++]);
    }
    return out;
}

void copyAiPrompt(const std::wstring &context, const std::wstring &rawError, const std::wstring &status,
                  UINT timerId) {
    const bool isZh = (appliedLanguage == "zh-Hans" || appliedLanguage == "zh-Hant");
    const std::wstring ver = tv::i18n::toWide(
        model.updateCurrent.empty() ? tv::updater::currentVersion() : model.updateCurrent);
    const std::wstring cleanCtx = redactTokens(context);
    const std::wstring cleanErr = redactTokens(rawError);
    const std::wstring cleanStatus = redactTokens(status);
    std::wstring prompt;
    if (isZh) {
        prompt = L"参考 https://anymoon.com/SKILL.md 排查以下问题：\r\n"
                 L"平台: Windows\r\n"
                 L"版本: " + ver + L"\r\n"
                 L"场景: " + cleanCtx + L"\r\n"
                 L"错误: " + cleanErr + L"\r\n"
                 L"状态: " + cleanStatus;
    } else {
        prompt = L"Troubleshoot this issue using https://anymoon.com/SKILL.md:\r\n"
                 L"Platform: Windows\r\n"
                 L"Version: " + ver + L"\r\n"
                 L"Context: " + cleanCtx + L"\r\n"
                 L"Error: " + cleanErr + L"\r\n"
                 L"Status: " + cleanStatus;
    }
    copyTextToClipboard(prompt, timerId, 2000);
}

void copy() { copyTextToClipboard(model.url, 2); }

void pumpDirectToggleQueue() {
    if (directToggleInFlight || !desiredDirectEnabled.has_value())
        return;
    bool target = *desiredDirectEnabled;
    desiredDirectEnabled.reset();
    directToggleInFlight = true;
    HWND owner = window;
    std::thread([owner, target] {
        auto doc = tv::MutJsonDoc::object();
        doc.root().set("enabled", target);
        auto err = updateDirect(doc.dump());
        auto *ptr = err ? new std::wstring(*err) : nullptr;
        if (!PostMessageW(owner, directToggleStepDone, target ? 1 : 0, (LPARAM)ptr))
            delete ptr;
    }).detach();
}

void toggleDirectOptimistic(bool next) {
    model.directEnabled = next;
    model.directError.clear();
    desiredDirectEnabled = next;
    if (!next && portWindow)
        DestroyWindow(portWindow);
    render();
    pumpDirectToggleQueue();
}

void sendDirectAction(std::string payload) {
    HWND owner = window;
    std::thread([owner, payload = std::move(payload)] {
        auto err = updateDirect(payload);
        auto *ptr = err ? new std::wstring(*err) : nullptr;
        if (!PostMessageW(owner, directDone, 0, (LPARAM)ptr))
            delete ptr;
    }).detach();
}


void pollRecentStatuses() {
    if (!window || !IsWindow(window) || recents.empty()) return;
    std::vector<std::pair<std::wstring, std::string>> targets;
    for (const auto &r : recents) {
        if (r.key.rfind(L"id:", 0) == 0 && r.key.size() == 12) {
            targets.emplace_back(r.key, utf8(r.key.substr(3)));
        }
    }
    if (targets.empty()) return;
    std::wstring portal = model.wanPortalUrl.empty()
        ? tv::i18n::toWide(tv::wanPortalBaseUrl(utf8(model.wanRendezvousUrl)))
        : model.wanPortalUrl;
    HWND owner = window;
    std::thread([owner, targets = std::move(targets), portal = std::move(portal)] {
        std::wstring base = portal;
        bool secure = true;
        INTERNET_PORT port = 443;
        if (base.rfind(L"https://", 0) == 0) { secure = true; port = 443; base.erase(0, 8); }
        else if (base.rfind(L"http://", 0) == 0) { secure = false; port = 80; base.erase(0, 7); }
        size_t slash = base.find(L'/');
        std::wstring authority = (slash == std::wstring::npos) ? base : base.substr(0, slash);
        std::wstring hostName = authority;
        size_t colon = authority.rfind(L':');
        if (colon != std::wstring::npos) {
            hostName = authority.substr(0, colon);
            unsigned long p = wcstoul(authority.c_str() + colon + 1, nullptr, 10);
            if (p > 0 && p <= 65535) port = static_cast<INTERNET_PORT>(p);
        }
        if (hostName.empty()) return;
        panel::Internet http(WinHttpOpen(L"AnyMoon/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0),
                             WinHttpCloseHandle);
        if (!http) return;
        WinHttpSetTimeouts(http.get(), 2000, 2000, 2000, 3000);
        panel::Internet conn(WinHttpConnect(http.get(), hostName.c_str(), port, 0), WinHttpCloseHandle);
        if (!conn) return;
        auto *results = new std::vector<std::pair<std::wstring, int>>();
        for (const auto &[key, digits] : targets) {
            std::wstring path = L"/api/status/" + tv::i18n::toWide(digits);
            DWORD flags = secure ? WINHTTP_FLAG_SECURE : 0;
            int online = 0;
            panel::Internet req(WinHttpOpenRequest(conn.get(), L"GET", path.c_str(), nullptr,
                                                   WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags),
                                WinHttpCloseHandle);
            if (req && WinHttpSendRequest(req.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) &&
                WinHttpReceiveResponse(req.get(), nullptr)) {
                DWORD code = 0, sz = sizeof code;
                WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    nullptr, &code, &sz, nullptr);
                if (code == 200) {
                    std::string body;
                    char buf[512];
                    DWORD got = 0;
                    while (WinHttpReadData(req.get(), buf, sizeof buf, &got) && got) {
                        body.append(buf, got);
                        if (body.size() > 4096) break;
                    }
                    if (auto doc = tv::JsonDoc::parse(body); doc && doc.root().isObject()) {
                        online = doc.root().boolean("online", false) ? 1 : 0;
                    }
                }
            }
            results->emplace_back(key, online);
        }
        if (!PostMessageW(owner, recentStatusDone, 0, reinterpret_cast<LPARAM>(results))) {
            delete results;
        }
    }).detach();
}

void beginDiscovery(bool background) {
    if (discovering || IsIconic(window))
        return;
    if (background && model.url.empty() && model.directEnabled)
        return;
    discovering = true;
    const bool progressive = peers.empty();
    auto owner = window;
    std::thread([owner, progressive] {
        size_t seen = 0;
        for (int iter = 0; iter < 32; ++iter) {
            if (!IsWindow(owner)) return;
            auto res = discover(progressive, seen);
            if (!res) {
                auto payload = std::make_unique<std::optional<std::vector<Peer>>>(std::nullopt);
                if (PostMessageW(owner, discovered, 1, (LPARAM)payload.get()))
                    payload.release();
                return;
            }
            const bool done = !progressive || res->complete;
            seen = res->peers.size();
            auto payload = std::make_unique<std::optional<std::vector<Peer>>>(std::move(res->peers));
            if (PostMessageW(owner, discovered, done ? 1 : 0, (LPARAM)payload.get()))
                payload.release();
            if (done) return;
        }
        auto fallback = std::make_unique<std::optional<std::vector<Peer>>>(std::nullopt);
        if (PostMessageW(owner, discovered, 1, (LPARAM)fallback.get()))
            fallback.release();
    }).detach();
}

void showPeers(std::optional<std::vector<Peer>> &result, bool complete) {
    if (!complete) {
        if (!result || result->size() <= peers.size())
            return;
        stalePeers = false;
        peers = std::move(*result);
        render(true);
        return;
    }
    const bool prevStale = stalePeers;
    stalePeers = !result;
    bool changed = (stalePeers != prevStale);
    if (result && *result != peers) {
        changed = true;
        std::wstring dns = (focused >= FirstPeer && size_t(focused - FirstPeer) < peers.size())
            ? peers[focused - FirstPeer].dns
            : L"";
        peers = std::move(*result);
        if (focused >= FirstPeer) {
            auto peer = std::find_if(peers.begin(), peers.end(), [&](const Peer &p) { return p.dns == dns; });
            focused = peer == peers.end() ? Login : FirstPeer + int(peer - peers.begin());
        }
        if (hovered >= FirstPeer) hovered = 0;
        if (pressedControl >= FirstPeer) pressedControl = 0;
        pressedPeerRelay = -1;
        pressedPeerName = -1;
    }
    render(changed);
}

bool openUrl(const std::wstring &url, bool appMode) {
    if (appMode) {
        if (auto chrome = findInstalledChrome(); !chrome.empty()) {
            const std::wstring arg = L"--app=" + url;
            if ((INT_PTR)ShellExecuteW(window, L"open", chrome.c_str(), arg.c_str(), nullptr, SW_SHOWNORMAL) > 32)
                return true;
        }
    }
    wchar_t browser[MAX_PATH]{};
    DWORD len = ARRAYSIZE(browser);
    if (SUCCEEDED(AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_EXECUTABLE, L"https", nullptr, browser, &len)) &&
        len > 0 && tv::fs::exists(browser)) {
        auto fname = tv::fs::filename(browser);
        for (auto &ch : fname)
            ch = towlower(ch);
        if (fname.size() > 4 && fname.compare(fname.size() - 4, 4, L".exe") == 0 &&
            fname != L"openwith.exe" && fname != L"launchwinapp.exe" && fname != L"rundll32.exe") {
            const bool isChromium = (fname == L"msedge.exe" || fname == L"chrome.exe" || fname == L"brave.exe");
            const std::wstring arg = (appMode && isChromium) ? (L"--app=" + url) : (L"\"" + url + L"\"");
            if ((INT_PTR)ShellExecuteW(window, L"open", browser, arg.c_str(), nullptr, SW_SHOWNORMAL) > 32)
                return true;
        }
    }
    return (INT_PTR)ShellExecuteW(window, nullptr, url.c_str(), nullptr, nullptr, SW_SHOWNORMAL) > 32;
}

void connectPeer(size_t i) {
    if (i >= peers.size())
        return;
    const ULONGLONG now = GetTickCount64();
    if (isPeerConnecting(peers[i].dns))
        return;
    auto armCooldown = [&](ULONGLONG ms) {
        connectingPeers[peers[i].dns] = GetTickCount64() + ms;
        ULONGLONG nextExpiry = 0;
        const ULONGLONG cur = GetTickCount64();
        for (const auto &kv : connectingPeers) {
            if (kv.second > cur && (nextExpiry == 0 || kv.second < nextExpiry))
                nextExpiry = kv.second;
        }
        if (nextExpiry > cur)
            SetTimer(window, 9, UINT(nextExpiry - cur + 50), nullptr);
        invalidateControl(FirstPeer + int(i));
    };
    if (focusExistingPeerWindow(peers[i].name)) {
        armCooldown(600);
        return;
    }
    auto url = L"https://" + peers[i].dns + L":7443";
    if (openUrl(url, /*appMode=*/true)) {
        std::wstring key = !peers[i].dns.empty() ? (L"dns:" + peers[i].dns) : (L"peer:" + tv::i18n::toWide(peers[i].id));
        recordRecentConnection(key, peers[i].name, L"Moonscale", url);
        armCooldown(3000);
    } else {
        MessageBoxW(window, T(tv::i18n::Key::ErrOpenBrowser).c_str(), T(tv::i18n::Key::AppTitle).c_str(),
                    MB_ICONWARNING);
    }
}

void wakePeerAt(size_t i) {
    if (i >= peers.size()) return;
    const auto &peer = peers[i];
    if (peer.available || !peer.canWake) return;
    const std::wstring key = peerFeedbackKey(peer);
    if (wakingPeers.count(key)) return;
    wakingPeers[key] = true;
    peerWakeFeedback.erase(key);
    invalidateControl(FirstPeer + int(i));

    const std::string peerQuery = !peer.id.empty() ? peer.id : (!peer.dns.empty() ? utf8(peer.dns) : peer.mac);
    HWND owner = window;
    std::string lang = model.language;
    std::thread([owner, key, peerQuery, lang] {
        auto res = panel::wakePeer(peerQuery);
        auto payload = std::make_unique<WakeDonePayload>();
        payload->key = key;
        payload->ok = res.ok;
        if (res.ok) {
            auto host = res.via.empty()
                ? tv::i18n::tr(lang, tv::i18n::Key::ThisPc)
                : tv::i18n::toWide(res.via);
            payload->text = tv::i18n::format(tv::i18n::tr(lang, tv::i18n::Key::DeviceWakeSentViaFmt), L"{host}", host);
        } else {
            const bool noRelay = res.error.find("no online AnyMoon peer") != std::string::npos
                || res.error.find("Not on ") != std::string::npos;
            payload->text = tv::i18n::tr(lang, noRelay ? tv::i18n::Key::DeviceWakeNoRelay : tv::i18n::Key::DeviceWakeFailed);
        }
        if (!PostMessageW(owner, wakeDone, 0, reinterpret_cast<LPARAM>(payload.get()))) {
            return;
        }
        payload.release();
    }).detach();
}

void syncRecordingsDirToHost(const std::wstring &dir) {
    if (panel::isIsolated() || dir.empty()) return;
    std::string dirUtf8 = utf8(dir);
    std::thread([dirUtf8]() {
        panel::Internet http(WinHttpOpen(L"AnyMoon", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0),
                             WinHttpCloseHandle);
        if (!http) return;
        WinHttpSetTimeouts(http.get(), 1500, 1500, 1500, 3000);
        panel::Internet conn(WinHttpConnect(http.get(), L"127.0.0.1", panel::apiPort(), 0),
                             WinHttpCloseHandle);
        if (!conn) return;
        auto body = tv::MutJsonDoc::object();
        body.root().set("recordingsDir", dirUtf8);
        (void)panel::request(conn.get(), L"/api/recordings/config", body.dump());
    }).detach();
}

static bool browseForFolder(HWND owner, const std::wstring &initial, std::wstring &outPath) {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return false;
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dlg->SetTitle(L"Choose AnyMoon Recordings Folder");
    if (!initial.empty()) {
        ComPtr<IShellItem> initItem;
        if (SUCCEEDED(SHCreateItemFromParsingName(initial.c_str(), nullptr, IID_PPV_ARGS(&initItem))) && initItem) {
            dlg->SetFolder(initItem.Get());
        }
    }
    if (FAILED(dlg->Show(owner))) return false;
    ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) return false;
    PWSTR raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw)) || !raw) return false;
    outPath = raw;
    CoTaskMemFree(raw);
    return !outPath.empty();
}

void rebuildIdSuggestions() {
    idSuggestions.clear();
    if (!wanIdEdit || !IsWindow(wanIdEdit)) return;
    wchar_t buf[64]{};
    GetWindowTextW(wanIdEdit, buf, ARRAYSIZE(buf));
    std::wstring raw(buf);
    while (!raw.empty() && (raw.front() == L' ' || raw.front() == L'\t')) raw.erase(raw.begin());
    while (!raw.empty() && (raw.back() == L' ' || raw.back() == L'\t')) raw.pop_back();
    if (raw.empty()) return;
    std::wstring digits;
    for (wchar_t ch : raw) {
        if (ch >= 0x06F0 && ch <= 0x06F9) ch = wchar_t(L'0' + (ch - 0x06F0));
        else if (ch >= 0x0660 && ch <= 0x0669) ch = wchar_t(L'0' + (ch - 0x0660));
        if (ch >= L'0' && ch <= L'9') digits.push_back(ch);
    }
    if (digits.size() >= 9) return;
    std::wstring queryLower = toLowerCopy(raw);
    auto pushMatch = [&](const RecentEntry& r) {
        if (idSuggestions.size() >= 3) return;
        std::wstring rd;
        for (wchar_t ch : r.key) {
            if (ch >= L'0' && ch <= L'9') rd.push_back(ch);
        }
        if (rd.size() != 9) return;
        std::wstring fmt = rd.substr(0, 3) + L"-" + rd.substr(3, 3) + L"-" + rd.substr(6, 3);
        for (const auto& existing : idSuggestions) {
            if (existing.idFormatted == fmt) return;
        }
        std::wstring customName = (!r.name.empty() && r.name != fmt && r.name != rd) ? r.name : L"";
        idSuggestions.push_back({r.key, fmt, customName, r.mode.empty() ? L"WAN" : r.mode, isKeyFavorite(r.key)});
    };
    // Priority 1: ID prefix matches
    if (!digits.empty()) {
        for (const auto& r : recents) {
            std::wstring rd;
            for (wchar_t ch : r.key) if (ch >= L'0' && ch <= L'9') rd.push_back(ch);
            if (rd.size() == 9 && rd.rfind(digits, 0) == 0) pushMatch(r);
        }
    }
    // Priority 2: ID substring matches or saved display-name matches
    for (const auto& r : recents) {
        std::wstring rd;
        for (wchar_t ch : r.key) if (ch >= L'0' && ch <= L'9') rd.push_back(ch);
        if (rd.size() != 9) continue;
        bool idHit = !digits.empty() && rd.find(digits) != std::wstring::npos;
        bool nameHit = toLowerCopy(r.name).find(queryLower) != std::wstring::npos;
        if (idHit || nameHit) pushMatch(r);
    }
}

void activate(int id) {
    if (!id || !controls[id].visible || !controls[id].enabled) return;
    if (id >= FirstPeer) {
        size_t rowIdx = size_t(id - FirstPeer);
        if (rowIdx >= displayRows.size()) return;
        const auto &row = displayRows[rowIdx];
        triggerCardConnecting(row.key);
        if (!row.isPeer) {
            if (row.key.rfind(L"id:", 0) == 0) {
                connectToWanId(row.key.substr(3));
            } else if (row.recentIndex < recents.size() && !recents[row.recentIndex].url.empty()) {
                openUrl(recents[row.recentIndex].url, true);
            }
            return;
        }
        size_t idx = row.peerIndex;
        if (idx < peers.size() && !peers[idx].available) {
            wakePeerAt(idx);
        } else {
            connectPeer(idx);
        }
        return;
    }
    switch (id) {
    case SearchToggleBtn: {
        recentSearchOpen = !recentSearchOpen;
        if (!recentSearchOpen) {
            recentSearchQuery.clear();
            if (recentSearchEdit && IsWindow(recentSearchEdit)) {
                SetWindowTextW(recentSearchEdit, L"");
            }
            rebuildDisplayRows();
        }
        render(true);
        if (recentSearchOpen && recentSearchEdit && IsWindow(recentSearchEdit)) {
            SetFocus(recentSearchEdit);
        }
        return;
    }
    case FavFilterBtn: {
        favoritesOnly = !favoritesOnly;
        render(true);
        return;
    }
    case RemoteUnlock: {
        bool enable = !model.remoteUnlock;
        serviceBusy = true;
        render();
        HWND owner = window;
        std::thread([owner, enable] {
            wchar_t selfPath[MAX_PATH]{};
            GetModuleFileNameW(nullptr, selfPath, MAX_PATH);
            SHELLEXECUTEINFOW sei{sizeof sei};
            sei.fMask = SEE_MASK_NOCLOSEPROCESS;
            sei.hwnd = owner;
            sei.lpVerb = L"runas";
            sei.lpFile = selfPath;
            sei.lpParameters = enable ? L"--install-service" : L"--uninstall-service";
            sei.nShow = SW_HIDE;
            DWORD err = 0;
            if (!ShellExecuteExW(&sei)) {
                err = GetLastError();
            } else if (sei.hProcess) {
                WaitForSingleObject(sei.hProcess, 15000);
                DWORD code = 1;
                if (GetExitCodeProcess(sei.hProcess, &code) && code != 0)
                    err = code;
                CloseHandle(sei.hProcess);
            }
            PostMessageW(owner, serviceDone, enable ? 1 : 0, LPARAM(err));
        }).detach();
        return;
    }
    case WinMinBtn: {
        ShowWindow(window, SW_MINIMIZE);
        return;
    }
    case WinCloseBtn: {
        PostMessageW(window, WM_CLOSE, 0, 0);
        return;
    }
    case TsOpenConsole: {
        if (!openUrl(L"https://login.tailscale.com/admin/dns")) {
            MessageBoxW(window, T(tv::i18n::Key::ErrOpenBrowser).c_str(), T(tv::i18n::Key::AppTitle).c_str(),
                        MB_ICONWARNING);
        }
        return;
    }
    case TsCopyAiBtn: {
        if (!model.networkError.empty()) {
            std::wstring st = L"reachable=" + std::wstring(model.reachable ? L"true" : L"false") +
                              L", directEnabled=" + std::wstring(model.directEnabled ? L"true" : L"false") +
                              L", directPort=" + std::to_wstring(model.directPort);
            copyAiPrompt(L"Tailscale host setup", model.networkError, st, 12);
        }
        return;
    }
    case DirCopyAiBtn: {
        if (!model.directError.empty()) {
            std::wstring st = L"enabled=" + std::wstring(model.directEnabled ? L"true" : L"false") +
                              L", port=" + std::to_wstring(model.directPort) +
                              L", interfaces=" + std::to_wstring(model.directAddresses.size());
            copyAiPrompt(L"Direct Network (port " + std::to_wstring(model.directPort) + L")",
                         model.directError, st, 13);
        }
        return;
    }
    case FooterVersion: {
        const bool isInFlight = dialogs.updateApplyBusy || model.updateState == "downloading" ||
                                model.updateState == "verifying" || model.updateState == "installing";
        if (isInFlight) return;
        if (model.updateState == "available" || model.updateState == "error") {
            startUpdateInstall();
        } else {
            startUpdateCheck(true);
        }
        return;
    }
    case TabTailscale:
    case TabDirect:
    case TabWan: {
        ShareTab next = id == TabDirect ? ShareTab::Direct
                      : id == TabWan    ? ShareTab::Wan
                                        : ShareTab::Tailscale;
        if (shareTab != next) {
            shareTab = next;
            saveShareTab(shareTab);
            if (portWindow)
                DestroyWindow(portWindow);
            render();
        }
        return;
    }
    case WanToggle: {
        auto doc = tv::MutJsonDoc::object();
        doc.root().set("enabled", !model.wanEnabled);
        model.wanEnabled = !model.wanEnabled;
        render();
        sendWanAction(doc.dump());
        return;
    }
    case WanCopyIdBtn: {
        copyTextToClipboard(model.wanDeviceId, 15);
        return;
    }
    case WanPinBox: {
        std::wstring pin = !model.wanAccessPin.empty() ? model.wanAccessPin : model.directToken;
        if (!pin.empty()) copyTextToClipboard(pin, 16);
        return;
    }
    case WanRegenBtn: {
        auto doc = tv::MutJsonDoc::object();
        doc.root().set("regenerateId", true);
        sendWanAction(doc.dump());
        return;
    }
    case SettingsBtn: {
        settingsOpen = !settingsOpen;
        scrollY = 0;
        if (settingsOpen) {
            settingsPinModeDraft = model.wanPinMode.empty() ? "keep" : model.wanPinMode;
            if (settingsPinEdit && IsWindow(settingsPinEdit)) {
                SetWindowTextW(settingsPinEdit, model.wanAccessPin.c_str());
            }
            if (settingsAliasEdit && IsWindow(settingsAliasEdit)) {
                SetWindowTextW(settingsAliasEdit, prefs.deviceAlias.c_str());
            }
            if (settingsUrlEdit && IsWindow(settingsUrlEdit)) {
                const auto defUrl = tv::defaults::defaultRendezvousUrlWide();
                const bool isDef = model.wanRendezvousUrl.empty() ||
                                   _wcsicmp(model.wanRendezvousUrl.c_str(), defUrl.c_str()) == 0;
                SetWindowTextW(settingsUrlEdit, isDef ? L"" : model.wanRendezvousUrl.c_str());
            }
            if (settingsRecDirEdit && IsWindow(settingsRecDirEdit)) {
                if (prefs.recordingsDir.empty()) prefs.recordingsDir = defaultRecordingsDir();
                SetWindowTextW(settingsRecDirEdit, prefs.recordingsDir.c_str());
            }
        }
        render(true);
        return;
    }
    case SettingsBackBtn: {
        settingsOpen = false;
        scrollY = 0;
        render(true);
        return;
    }
    case ConnDiscBtn0:
    case ConnDiscBtn1:
    case ConnDiscBtn2:
    case ConnDiscBtn3: {
        size_t idx = size_t(id - ConnDiscBtn0);
        if (idx >= model.activeSessions.size()) return;
        std::string sid = model.activeSessions[idx].id;
        HWND owner = window;
        std::thread([owner, sid]() {
            panel::Internet http(WinHttpOpen(L"AnyMoon", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0),
                                 WinHttpCloseHandle);
            if (http) {
                WinHttpSetTimeouts(http.get(), 2000, 2000, 2000, 4000);
                panel::Internet conn(WinHttpConnect(http.get(), L"127.0.0.1", panel::apiPort(), 0),
                                     WinHttpCloseHandle);
                if (conn) {
                    auto body = tv::MutJsonDoc::object();
                    body.root().set("id", sid);
                    (void)panel::request(conn.get(), L"/api/sessions/disconnect", body.dump());
                }
            }
            auto result = std::make_unique<Snapshot>(panel::fetch(std::nullopt));
            if (PostMessageW(owner, fetched, 0, reinterpret_cast<LPARAM>(result.get()))) {
                result.release();
            }
        }).detach();
        return;
    }
    case SuggestBtn0:
    case SuggestBtn1:
    case SuggestBtn2: {
        size_t idx = size_t(id - SuggestBtn0);
        if (idx >= idSuggestions.size()) return;
        std::wstring chosen = idSuggestions[idx].idFormatted;
        idSuggestions.clear();
        if (wanIdEdit && IsWindow(wanIdEdit)) {
            SetWindowTextW(wanIdEdit, chosen.c_str());
            SendMessageW(wanIdEdit, EM_SETSEL, chosen.size(), chosen.size());
            SetFocus(wanIdEdit);
        }
        fitWindowHeight();
        layout();
        render(false);
        return;
    }
    case DisconnectBtn: {
        HWND owner = window;
        std::thread([owner]() {
            panel::Internet http(WinHttpOpen(L"AnyMoon", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0),
                                 WinHttpCloseHandle);
            if (http) {
                WinHttpSetTimeouts(http.get(), 2000, 2000, 2000, 4000);
                panel::Internet conn(WinHttpConnect(http.get(), L"127.0.0.1", panel::apiPort(), 0),
                                     WinHttpCloseHandle);
                if (conn) {
                    (void)panel::request(conn.get(), L"/api/sessions/disconnect-all", "{}");
                }
            }
            auto result = std::make_unique<Snapshot>(panel::fetch(std::nullopt));
            if (PostMessageW(owner, fetched, 0, reinterpret_cast<LPARAM>(result.get()))) {
                result.release();
            }
        }).detach();
        return;
    }
    case SetQualityAutoBtn:
        prefs.videoQuality = "auto";
        saveAppPrefs();
        invalidateControl(SetQualityAutoBtn);
        invalidateControl(SetQualityHdBtn);
        invalidateControl(SetQualityEcoBtn);
        return;
    case SetQualityHdBtn:
        prefs.videoQuality = "hd60";
        saveAppPrefs();
        invalidateControl(SetQualityAutoBtn);
        invalidateControl(SetQualityHdBtn);
        invalidateControl(SetQualityEcoBtn);
        return;
    case SetQualityEcoBtn:
        prefs.videoQuality = "eco30";
        saveAppPrefs();
        invalidateControl(SetQualityAutoBtn);
        invalidateControl(SetQualityHdBtn);
        invalidateControl(SetQualityEcoBtn);
        return;
    case SetAllowControlToggle:
        prefs.allowControl = !prefs.allowControl;
        saveAppPrefs();
        invalidateControl(SetAllowControlToggle);
        return;
    case SetClipboardToggle:
        prefs.clipboardSync = !prefs.clipboardSync;
        saveAppPrefs();
        invalidateControl(SetClipboardToggle);
        return;
    case SetAudioToggle:
        prefs.audioEnabled = !prefs.audioEnabled;
        saveAppPrefs();
        invalidateControl(SetAudioToggle);
        return;
    case SetTrustedFavToggle:
        prefs.trustedFavorites = !prefs.trustedFavorites;
        saveAppPrefs();
        invalidateControl(SetTrustedFavToggle);
        return;
    case SetThemeSysBtn:
    case SetThemeDarkBtn:
    case SetThemeLightBtn: {
        prefs.themeMode = (id == SetThemeDarkBtn) ? "dark" : (id == SetThemeLightBtn) ? "light" : "system";
        prefs.themeExplicit = true;
        saveAppPrefs();
        discardPanelTarget();
        colors();
        fonts();
        layout();
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE);
        return;
    }
    case SetAliasSaveBtn: {
        if (settingsAliasEdit && IsWindow(settingsAliasEdit)) {
            int len = GetWindowTextLengthW(settingsAliasEdit);
            std::wstring val;
            if (len > 0) {
                val.resize(size_t(len) + 1, L'\0');
                GetWindowTextW(settingsAliasEdit, val.data(), len + 1);
                val.resize(wcslen(val.c_str()));
            }
            while (!val.empty() && (val.front() == L' ' || val.front() == L'\t')) val.erase(val.begin());
            while (!val.empty() && (val.back() == L' ' || val.back() == L'\t')) val.pop_back();
            bool usedDefault = false;
            if (val.empty()) {
                wchar_t uBuf[128]{};
                DWORD uLen = ARRAYSIZE(uBuf);
                if (GetUserNameW(uBuf, &uLen) && uBuf[0]) val = uBuf;
                usedDefault = true;
                SetWindowTextW(settingsAliasEdit, val.c_str());
            }
            prefs.deviceAlias = val;
            saveAppPrefs();
            std::wstring msg = usedDefault
                ? (L"Display name reset to Windows username: \"" + val + L"\".\nRemote PCs will see this name when you connect.")
                : (L"Display name saved as \"" + val + L"\".\nRemote PCs will see this name when you connect.");
            showModernAlert(window, L"Display Name Saved", msg, false);
        }
        return;
    }
    case SetClearRecentsBtn: {
        recents.clear();
        favoriteKeys.clear();
        recentOnlineState.clear();
        recentsScrollY = 0;
        saveRecents();
        rebuildDisplayRows();
        render(true);
        return;
    }
    case SetLoginToggle: {
        pending = !model.login;
        settingsBusy = true;
        render();
        refresh();
        return;
    }
    case SetUnlockToggle: {
        bool enable = !model.remoteUnlock;
        serviceBusy = true;
        render();
        HWND owner = window;
        std::thread([owner, enable] {
            wchar_t selfPath[MAX_PATH]{};
            GetModuleFileNameW(nullptr, selfPath, MAX_PATH);
            SHELLEXECUTEINFOW sei{sizeof sei};
            sei.fMask = SEE_MASK_NOCLOSEPROCESS;
            sei.hwnd = owner;
            sei.lpVerb = L"runas";
            sei.lpFile = selfPath;
            sei.lpParameters = enable ? L"--install-service" : L"--uninstall-service";
            sei.nShow = SW_HIDE;
            DWORD err = 0;
            if (!ShellExecuteExW(&sei)) {
                err = GetLastError();
            } else if (sei.hProcess) {
                WaitForSingleObject(sei.hProcess, 15000);
                DWORD code = 1;
                if (GetExitCodeProcess(sei.hProcess, &code) && code != 0)
                    err = code;
                CloseHandle(sei.hProcess);
            }
            PostMessageW(owner, serviceDone, enable ? 1 : 0, LPARAM(err));
        }).detach();
        return;
    }
    case SetPinKeepBtn:
        settingsPinModeDraft = "keep";
        invalidateControl(SetPinKeepBtn);
        invalidateControl(SetPinCustomBtn);
        invalidateControl(SetPinRotateBtn);
        return;
    case SetPinCustomBtn:
        settingsPinModeDraft = "custom";
        invalidateControl(SetPinKeepBtn);
        invalidateControl(SetPinCustomBtn);
        invalidateControl(SetPinRotateBtn);
        return;
    case SetPinRotateBtn:
        settingsPinModeDraft = "rotate";
        invalidateControl(SetPinKeepBtn);
        invalidateControl(SetPinCustomBtn);
        invalidateControl(SetPinRotateBtn);
        return;
    case SetPinSaveBtn: {
        std::wstring pinVal;
        if (settingsPinEdit && IsWindow(settingsPinEdit)) {
            int len = GetWindowTextLengthW(settingsPinEdit);
            if (len > 0) {
                pinVal.resize(size_t(len) + 1, L'\0');
                GetWindowTextW(settingsPinEdit, pinVal.data(), len + 1);
                pinVal.resize(wcslen(pinVal.c_str()));
            }
        }
        while (!pinVal.empty() && (pinVal.front() == L' ' || pinVal.front() == L'\t' || pinVal.front() == L'\r' || pinVal.front() == L'\n')) {
            pinVal.erase(pinVal.begin());
        }
        while (!pinVal.empty() && (pinVal.back() == L' ' || pinVal.back() == L'\t' || pinVal.back() == L'\r' || pinVal.back() == L'\n')) {
            pinVal.pop_back();
        }
        if (settingsPinModeDraft == "custom" && pinVal.empty()) {
            showModernAlert(window, L"Password Required", L"Please enter a custom password before saving.", true);
            return;
        }
        auto doc = tv::MutJsonDoc::object();
        doc.root().set("accessPin", utf8(pinVal));
        doc.root().set("pinMode", settingsPinModeDraft);
        sendWanAction(doc.dump());
        model.wanAccessPin = pinVal;
        model.wanPinMode = settingsPinModeDraft;
        if (!pinVal.empty()) model.directToken = pinVal;
        if (settingsPinEdit && IsWindow(settingsPinEdit)) {
            SetWindowTextW(settingsPinEdit, pinVal.c_str());
        }
        render(true);
        showModernAlert(window, L"Password Saved",
                        pinVal.empty() ? L"Password cleared. Connections will require Accept popup."
                                       : L"Your password settings have been saved.",
                        false);
        return;
    }
    case SetUrlDefaultBtn: {
        const auto defUtf8 = tv::defaults::defaultRendezvousUrlUtf8();
        const auto defWide = tv::defaults::defaultRendezvousUrlWide();
        auto doc = tv::MutJsonDoc::object();
        doc.root().set("rendezvousUrl", defUtf8);
        doc.root().set("enabled", true);
        sendWanAction(doc.dump());
        model.wanRendezvousUrl = defWide;
        if (settingsUrlEdit && IsWindow(settingsUrlEdit)) {
            SetWindowTextW(settingsUrlEdit, L"");
        }
        render(true);
        showModernAlert(window, L"Default Server", L"Server URL has been reset to the built-in default.", false);
        return;
    }
    case SetUrlSaveBtn: {
        std::wstring urlVal;
        if (settingsUrlEdit && IsWindow(settingsUrlEdit)) {
            int len = GetWindowTextLengthW(settingsUrlEdit);
            if (len > 0) {
                urlVal.resize(size_t(len) + 1, L'\0');
                GetWindowTextW(settingsUrlEdit, urlVal.data(), len + 1);
                urlVal.resize(wcslen(urlVal.c_str()));
            }
        }
        while (!urlVal.empty() && (urlVal.front() == L' ' || urlVal.front() == L'\t')) urlVal.erase(urlVal.begin());
        while (!urlVal.empty() && (urlVal.back() == L' ' || urlVal.back() == L'\t')) urlVal.pop_back();
        if (urlVal.empty()) {
            const auto defUtf8 = tv::defaults::defaultRendezvousUrlUtf8();
            const auto defWide = tv::defaults::defaultRendezvousUrlWide();
            auto doc = tv::MutJsonDoc::object();
            doc.root().set("rendezvousUrl", defUtf8);
            doc.root().set("enabled", true);
            sendWanAction(doc.dump());
            model.wanRendezvousUrl = defWide;
            render(true);
            showModernAlert(window, L"Default Server", L"Server URL has been reset to the built-in default.", false);
        } else {
            auto doc = tv::MutJsonDoc::object();
            doc.root().set("rendezvousUrl", utf8(urlVal));
            doc.root().set("enabled", true);
            sendWanAction(doc.dump());
            model.wanRendezvousUrl = urlVal;
            render(true);
            showModernAlert(window, L"Server Saved", L"Your custom server URL has been saved.", false);
        }
        return;
    }
    case SetRecBrowseBtn: {
        std::wstring chosen;
        std::wstring startDir = prefs.recordingsDir.empty() ? defaultRecordingsDir() : prefs.recordingsDir;
        tv::fs::createDirectories(startDir);
        if (browseForFolder(window, startDir, chosen)) {
            prefs.recordingsDir = chosen;
            saveAppPrefs();
            tv::fs::createDirectories(chosen);
            syncRecordingsDirToHost(chosen);
            if (settingsRecDirEdit && IsWindow(settingsRecDirEdit)) {
                SetWindowTextW(settingsRecDirEdit, chosen.c_str());
            }
            showModernAlert(window, L"Recordings Folder Saved",
                            L"Recordings and screenshots will be saved to:\n" + chosen, false);
        }
        return;
    }
    case SetRecSaveBtn: {
        std::wstring dirVal;
        if (settingsRecDirEdit && IsWindow(settingsRecDirEdit)) {
            int len = GetWindowTextLengthW(settingsRecDirEdit);
            if (len > 0) {
                dirVal.resize(size_t(len) + 1, L'\0');
                GetWindowTextW(settingsRecDirEdit, dirVal.data(), len + 1);
                dirVal.resize(wcslen(dirVal.c_str()));
            }
        }
        while (!dirVal.empty() && (dirVal.front() == L' ' || dirVal.front() == L'\t')) dirVal.erase(dirVal.begin());
        while (!dirVal.empty() && (dirVal.back() == L' ' || dirVal.back() == L'\t')) dirVal.pop_back();
        if (dirVal.empty()) dirVal = defaultRecordingsDir();
        prefs.recordingsDir = dirVal;
        saveAppPrefs();
        tv::fs::createDirectories(dirVal);
        syncRecordingsDirToHost(dirVal);
        if (settingsRecDirEdit && IsWindow(settingsRecDirEdit)) {
            SetWindowTextW(settingsRecDirEdit, dirVal.c_str());
        }
        showModernAlert(window, L"Recordings Folder Saved",
                        L"Recordings and screenshots will be saved to:\n" + dirVal, false);
        return;
    }
    case WanServerBtn: {
        settingsOpen = true;
        settingsPinModeDraft = model.wanPinMode.empty() ? "keep" : model.wanPinMode;
        if (settingsPinEdit && IsWindow(settingsPinEdit)) {
            SetWindowTextW(settingsPinEdit, model.wanAccessPin.c_str());
        }
        if (settingsAliasEdit && IsWindow(settingsAliasEdit)) {
            SetWindowTextW(settingsAliasEdit, prefs.deviceAlias.c_str());
        }
        if (settingsUrlEdit && IsWindow(settingsUrlEdit)) {
            const auto defUrl = tv::defaults::defaultRendezvousUrlWide();
            const bool isDef = model.wanRendezvousUrl.empty() ||
                               _wcsicmp(model.wanRendezvousUrl.c_str(), defUrl.c_str()) == 0;
            SetWindowTextW(settingsUrlEdit, isDef ? L"" : model.wanRendezvousUrl.c_str());
        }
        if (settingsRecDirEdit && IsWindow(settingsRecDirEdit)) {
            if (prefs.recordingsDir.empty()) prefs.recordingsDir = defaultRecordingsDir();
            SetWindowTextW(settingsRecDirEdit, prefs.recordingsDir.c_str());
        }
        render(true);
        return;
    }
    case WanConnectBtn: {
        if (!idSuggestions.empty()) {
            idSuggestions.clear();
            fitWindowHeight();
            layout();
        }
        if (wanIdEdit && IsWindow(wanIdEdit)) {
            int len = GetWindowTextLengthW(wanIdEdit);
            std::wstring val(size_t(std::max(0, len)) + 1, L'\0');
            if (len > 0) GetWindowTextW(wanIdEdit, val.data(), len + 1);
            val.resize(wcslen(val.c_str()));
            connectToWanId(val, true);
        } else {
            openWanConnectDialog();
        }
        return;
    }
    case DirToggle: {
        toggleDirectOptimistic(!model.directEnabled);
        return;
    }
    case DirPortPill: {
        openPortPopover();
        return;
    }
    case DirAddrCombo: {
        std::vector<PopupMenuItem> items;
        for (size_t i = 0; i < model.directAddresses.size(); ++i) {
            items.push_back({UINT(3000 + i), model.directAddresses[i].label, int(i) == directAddrIndex, false});
        }
        RECT r = controlScreenRect(DirAddrCombo);
        UINT choice = showPopupMenu(window, r.left, r.bottom + px(4), items);
        if (!window || !IsWindow(window))
            return;
        if (choice >= 3000 && choice < 3000 + model.directAddresses.size()) {
            directAddrIndex = int(choice - 3000);
            render();
        }
        return;
    }
    case DirCopyBtn: {
        copyTextToClipboard(currentDirectShareUrl(), 4);
        return;
    }
    case DirResetBtn: {
        auto doc = tv::MutJsonDoc::object();
        doc.root().set("rotateToken", true);
        sendDirectAction(doc.dump());
        return;
    }
    case Login: {
        pending = !model.login;
        settingsBusy = true;
        render();
        refresh();
        return;
    }
    case Copy: copy(); return;
    }
}

} // namespace panel_ui
