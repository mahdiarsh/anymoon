#include "PanelState.h"
#include "WanClient.h"
#include <thread>

namespace panel_ui {

void sendWanAction(const std::string &jsonBody) {
    HWND owner = window;
    std::thread([owner, jsonBody] {
        bool ok = panel::postWan(jsonBody);
        auto result = std::make_unique<Snapshot>(panel::fetch(std::nullopt));
        if (!ok && result->wanError.empty()) {
            result->wanError = L"Could not update WAN settings";
        }
        if (PostMessageW(owner, fetched, 0, reinterpret_cast<LPARAM>(result.get()))) {
            result.release();
        }
    }).detach();
}

namespace {

std::wstring readEditText(HWND edit) {
    int len = GetWindowTextLengthW(edit);
    if (len <= 0) return {};
    std::wstring buf(size_t(len) + 1, L'\0');
    GetWindowTextW(edit, buf.data(), len + 1);
    buf.resize(wcslen(buf.c_str()));
    return buf;
}

struct SimpleDlgCtx {
    HWND hwnd = nullptr;
    HWND edit1 = nullptr;
    HWND edit2 = nullptr;
    bool accepted = false;
    bool done = false;
    std::wstring val1;
    std::wstring val2;
    int kind = 0; // 0 = Server settings, 1 = Connect by ID
};

LRESULT CALLBACK wanDlgProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto *ctx = reinterpret_cast<SimpleDlgCtx *>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
        ctx = reinterpret_cast<SimpleDlgCtx *>(cs->lpCreateParams);
        SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ctx));
        return TRUE;
    }
    if (msg == WM_COMMAND && ctx) {
        int id = LOWORD(wp);
        if (id == IDOK) {
            ctx->val1 = readEditText(ctx->edit1);
            if (ctx->edit2) ctx->val2 = readEditText(ctx->edit2);
            ctx->accepted = true;
            ctx->done = true;
            DestroyWindow(w);
            return 0;
        }
        if (id == IDCANCEL) {
            ctx->done = true;
            DestroyWindow(w);
            return 0;
        }
    }
    if (msg == WM_CLOSE && ctx) {
        ctx->done = true;
        DestroyWindow(w);
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

bool runSimpleDialog(SimpleDlgCtx &ctx, const wchar_t *title,
                     const wchar_t *label1, const std::wstring &init1,
                     const wchar_t *label2, const std::wstring &init2,
                     bool mask2, const wchar_t *okText) {
    static bool registered = false;
    static constexpr wchar_t kCls[] = L"AnyMoon.WanDialog";
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = wanDlgProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        wc.lpszClassName = kCls;
        RegisterClassW(&wc);
        registered = true;
    }

    int dlgW = px(380), dlgH = label2 ? px(208) : px(152);
    RECT pr{};
    GetWindowRect(window, &pr);
    int x = pr.left + ((pr.right - pr.left) - dlgW) / 2;
    int y = pr.top + ((pr.bottom - pr.top) - dlgH) / 2;

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, kCls, title,
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        x, y, dlgW, dlgH, window, nullptr, GetModuleHandleW(nullptr), &ctx);
    if (!dlg) return false;
    ctx.hwnd = dlg;

    HFONT font = CreateFontW(
        -MulDiv(12, dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    if (!font) font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    auto mk = [&](const wchar_t *cls, const wchar_t *txt, DWORD style, int cx, int cy, int cw, int ch, HMENU id) {
        HWND h = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style,
                                 px(cx), px(cy), px(cw), px(ch), dlg, id, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        return h;
    };

    mk(L"STATIC", label1, 0, 16, 14, 336, 18, nullptr);
    ctx.edit1 = mk(L"EDIT", init1.c_str(), WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 16, 35, 336, 24, nullptr);
    int btnY = 74;
    if (label2) {
        mk(L"STATIC", label2, 0, 16, 68, 336, 18, nullptr);
        DWORD s2 = WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL | (mask2 ? ES_PASSWORD : 0);
        ctx.edit2 = mk(L"EDIT", init2.c_str(), s2, 16, 89, 336, 24, nullptr);
        btnY = 128;
    }
    mk(L"BUTTON", okText, WS_TABSTOP | BS_DEFPUSHBUTTON, 176, btnY, 84, 28, reinterpret_cast<HMENU>(IDOK));
    mk(L"BUTTON", L"Cancel", WS_TABSTOP, 268, btnY, 84, 28, reinterpret_cast<HMENU>(IDCANCEL));

    SetFocus(ctx.edit1);
    SendMessageW(ctx.edit1, EM_SETSEL, 0, -1);

    EnableWindow(window, FALSE);
    MSG msg{};
    while (!ctx.done && GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(window, TRUE);
    SetForegroundWindow(window);
    return ctx.accepted;
}

} // namespace

static void applyModernDialogTheme(HWND dlg) {
    BOOL dark = theme.darkMode ? TRUE : FALSE;
    DwmSetWindowAttribute(dlg, 20, &dark, sizeof dark);
    DWORD corner = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(dlg, 33, &corner, sizeof corner);
    COLORREF caption = theme.bg;
    DwmSetWindowAttribute(dlg, 35, &caption, sizeof caption);
}

static HBRUSH dlgBgBrush() {
    static HBRUSH s_brush = nullptr;
    static COLORREF s_col = 0xFFFFFFFF;
    if (!s_brush || s_col != theme.bg) {
        if (s_brush) DeleteObject(s_brush);
        s_brush = CreateSolidBrush(theme.bg);
        s_col = theme.bg;
    }
    return s_brush;
}

static HBRUSH dlgEditBrush() {
    static HBRUSH s_brush = nullptr;
    static COLORREF s_col = 0xFFFFFFFF;
    if (!s_brush || s_col != theme.card) {
        if (s_brush) DeleteObject(s_brush);
        s_brush = CreateSolidBrush(theme.card);
        s_col = theme.card;
    }
    return s_brush;
}

static void drawModernDialogButton(const DRAWITEMSTRUCT *dis, bool isPrimary) {
    if (!dis) return;
    HDC hdc = dis->hDC;
    RECT rc = dis->rcItem;
    bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    bool disabled = (dis->itemState & ODS_DISABLED) != 0;

    FillRect(hdc, &rc, dlgBgBrush());
    COLORREF fill = disabled  ? theme.segTrack
                  : isPrimary ? (pressed ? RGB(2, 105, 100) : RGB(3, 130, 124))
                              : (pressed ? theme.tint : theme.card);
    COLORREF edge = isPrimary ? fill : theme.line;
    COLORREF textCol = disabled ? theme.muted : (isPrimary ? RGB(255, 255, 255) : theme.ink);

    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, edge);
    HGDIOBJ oldBr = SelectObject(hdc, br);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    int r = px(10);
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, r, r);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(br);
    DeleteObject(pen);

    wchar_t txt[128]{};
    GetWindowTextW(dis->hwndItem, txt, 128);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, textCol);
    HFONT f = reinterpret_cast<HFONT>(SendMessageW(dis->hwndItem, WM_GETFONT, 0, 0));
    HGDIOBJ oldF = f ? SelectObject(hdc, f) : nullptr;
    DrawTextW(hdc, txt, -1, const_cast<RECT *>(&rc), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (oldF) SelectObject(hdc, oldF);
}

void openWanServerDialog() {
    static bool registered = false;
    static constexpr wchar_t kCls[] = L"AnyMoon.PasswordDialog";
    struct SvcDlgCtx {
        HWND editPin = nullptr;
        HWND rbKeep = nullptr;
        HWND rbCustom = nullptr;
        HWND rbRotate = nullptr;
        bool accepted = false;
        bool done = false;
        std::wstring pin;
        std::string pinMode = "keep";
    } ctx;
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = [](HWND w, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
            auto *c = reinterpret_cast<SvcDlgCtx *>(GetWindowLongPtrW(w, GWLP_USERDATA));
            if (msg == WM_NCCREATE) {
                auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
                c = reinterpret_cast<SvcDlgCtx *>(cs->lpCreateParams);
                SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(c));
                return TRUE;
            }
            if (msg == WM_ERASEBKGND) {
                RECT rc{};
                GetClientRect(w, &rc);
                FillRect(reinterpret_cast<HDC>(wp), &rc, dlgBgBrush());
                return 1;
            }
            if (msg == WM_CTLCOLORSTATIC || msg == WM_CTLCOLORBTN) {
                HDC hdc = reinterpret_cast<HDC>(wp);
                SetTextColor(hdc, theme.ink);
                SetBkColor(hdc, theme.bg);
                return reinterpret_cast<LRESULT>(dlgBgBrush());
            }
            if (msg == WM_CTLCOLOREDIT) {
                HDC hdc = reinterpret_cast<HDC>(wp);
                SetTextColor(hdc, theme.ink);
                SetBkColor(hdc, theme.card);
                return reinterpret_cast<LRESULT>(dlgEditBrush());
            }
            if (msg == WM_DRAWITEM) {
                auto *dis = reinterpret_cast<const DRAWITEMSTRUCT *>(lp);
                drawModernDialogButton(dis, dis->CtlID == IDOK);
                return TRUE;
            }
            if (msg == WM_COMMAND && c) {
                int id = LOWORD(wp);
                if (id == IDOK) {
                    c->pin = readEditText(c->editPin);
                    if (SendMessageW(c->rbCustom, BM_GETCHECK, 0, 0) == BST_CHECKED) c->pinMode = "custom";
                    else if (SendMessageW(c->rbRotate, BM_GETCHECK, 0, 0) == BST_CHECKED) c->pinMode = "rotate";
                    else c->pinMode = "keep";
                    c->accepted = true;
                    c->done = true;
                    DestroyWindow(w);
                    return 0;
                }
                if (id == IDCANCEL) {
                    c->done = true;
                    DestroyWindow(w);
                    return 0;
                }
            }
            if (msg == WM_CLOSE && c) {
                c->done = true;
                DestroyWindow(w);
                return 0;
            }
            return DefWindowProcW(w, msg, wp, lp);
        };
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = dlgBgBrush();
        wc.lpszClassName = kCls;
        RegisterClassW(&wc);
        registered = true;
    }

    int dlgW = px(392), dlgH = px(258);
    RECT pr{};
    GetWindowRect(window, &pr);
    int x = pr.left + ((pr.right - pr.left) - dlgW) / 2;
    int y = pr.top + ((pr.bottom - pr.top) - dlgH) / 2;

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, kCls, L"Password Settings",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        x, y, dlgW, dlgH, window, nullptr, GetModuleHandleW(nullptr), &ctx);
    if (!dlg) return;
    applyModernDialogTheme(dlg);

    HFONT font = CreateFontW(
        -MulDiv(12, dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HFONT fontSemi = CreateFontW(
        -MulDiv(13, dpi, 96), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    if (!font) font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    auto mk = [&](const wchar_t *cls, const wchar_t *txt, DWORD style, int cx, int cy, int cw, int ch, HMENU id, bool bold = false) {
        HWND h = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style,
                                 px(cx), px(cy), px(cw), px(ch), dlg, id, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>((bold && fontSemi) ? fontSemi : font), TRUE);
        return h;
    };

    mk(L"STATIC", L"Access Password (empty = ask Accept on connect)", 0, 20, 18, 340, 20, nullptr, true);
    ctx.editPin = mk(L"EDIT", model.wanAccessPin.c_str(), WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 20, 42, 340, 28, nullptr, true);

    mk(L"STATIC", L"Password behavior", 0, 20, 82, 340, 20, nullptr, true);
    ctx.rbKeep = mk(L"BUTTON", L"Keep current random password", BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, 22, 106, 336, 22, nullptr);
    ctx.rbCustom = mk(L"BUTTON", L"Use my fixed custom password above", BS_AUTORADIOBUTTON | WS_TABSTOP, 22, 130, 336, 22, nullptr);
    ctx.rbRotate = mk(L"BUTTON", L"Change password after each connection", BS_AUTORADIOBUTTON | WS_TABSTOP, 22, 154, 336, 22, nullptr);

    if (model.wanPinMode == "custom") SendMessageW(ctx.rbCustom, BM_SETCHECK, BST_CHECKED, 0);
    else if (model.wanPinMode == "rotate") SendMessageW(ctx.rbRotate, BM_SETCHECK, BST_CHECKED, 0);
    else SendMessageW(ctx.rbKeep, BM_SETCHECK, BST_CHECKED, 0);

    mk(L"BUTTON", L"Save", WS_TABSTOP | BS_OWNERDRAW, 188, 188, 82, 32, reinterpret_cast<HMENU>(IDOK), true);
    mk(L"BUTTON", L"Cancel", WS_TABSTOP | BS_OWNERDRAW, 278, 188, 82, 32, reinterpret_cast<HMENU>(IDCANCEL), true);

    SetFocus(ctx.editPin);
    SendMessageW(ctx.editPin, EM_SETSEL, 0, -1);

    EnableWindow(window, FALSE);
    MSG msg{};
    while (!ctx.done && GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(window, TRUE);
    SetForegroundWindow(window);
    if (font) DeleteObject(font);
    if (fontSemi) DeleteObject(fontSemi);

    if (!ctx.accepted) return;
    auto doc = tv::MutJsonDoc::object();
    doc.root().set("accessPin", utf8(ctx.pin));
    doc.root().set("pinMode", ctx.pinMode);
    sendWanAction(doc.dump());
}

void openSettingsDialog() {
    static bool registered = false;
    static constexpr wchar_t kCls[] = L"AnyMoon.SettingsDialog";
    struct SetDlgCtx {
        HWND chkLogin = nullptr;
        HWND chkUnlock = nullptr;
        bool accepted = false;
        bool done = false;
        bool loginVal = false;
        bool unlockVal = false;
    } ctx;
    ctx.loginVal = model.login;
    ctx.unlockVal = model.remoteUnlock;

    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = [](HWND w, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
            auto *c = reinterpret_cast<SetDlgCtx *>(GetWindowLongPtrW(w, GWLP_USERDATA));
            if (msg == WM_NCCREATE) {
                auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
                c = reinterpret_cast<SetDlgCtx *>(cs->lpCreateParams);
                SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(c));
                return TRUE;
            }
            if (msg == WM_ERASEBKGND) {
                RECT rc{};
                GetClientRect(w, &rc);
                FillRect(reinterpret_cast<HDC>(wp), &rc, dlgBgBrush());
                return 1;
            }
            if (msg == WM_CTLCOLORSTATIC || msg == WM_CTLCOLORBTN) {
                HDC hdc = reinterpret_cast<HDC>(wp);
                SetTextColor(hdc, theme.ink);
                SetBkColor(hdc, theme.bg);
                return reinterpret_cast<LRESULT>(dlgBgBrush());
            }
            if (msg == WM_DRAWITEM) {
                auto *dis = reinterpret_cast<const DRAWITEMSTRUCT *>(lp);
                drawModernDialogButton(dis, dis->CtlID == IDOK);
                return TRUE;
            }
            if (msg == WM_COMMAND && c) {
                int id = LOWORD(wp);
                if (id == IDOK) {
                    c->loginVal = (SendMessageW(c->chkLogin, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    c->unlockVal = (SendMessageW(c->chkUnlock, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    c->accepted = true;
                    c->done = true;
                    DestroyWindow(w);
                    return 0;
                }
                if (id == IDCANCEL) {
                    c->done = true;
                    DestroyWindow(w);
                    return 0;
                }
                if (id == 4001) {
                    c->done = true;
                    DestroyWindow(w);
                    openWanServerDialog();
                    return 0;
                }
            }
            if (msg == WM_CLOSE && c) {
                c->done = true;
                DestroyWindow(w);
                return 0;
            }
            return DefWindowProcW(w, msg, wp, lp);
        };
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = dlgBgBrush();
        wc.lpszClassName = kCls;
        RegisterClassW(&wc);
        registered = true;
    }

    int dlgW = px(356), dlgH = px(216);
    RECT pr{};
    GetWindowRect(window, &pr);
    int x = pr.left + ((pr.right - pr.left) - dlgW) / 2;
    int y = pr.top + ((pr.bottom - pr.top) - dlgH) / 2;

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, kCls, L"AnyMoon Settings",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        x, y, dlgW, dlgH, window, nullptr, GetModuleHandleW(nullptr), &ctx);
    if (!dlg) return;
    applyModernDialogTheme(dlg);

    HFONT font = CreateFontW(
        -MulDiv(12, dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HFONT fontSemi = CreateFontW(
        -MulDiv(12, dpi, 96), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    if (!font) font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    auto mk = [&](const wchar_t *cls, const wchar_t *txt, DWORD style, int cx, int cy, int cw, int ch, HMENU id, bool bold = false) {
        HWND h = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style,
                                 px(cx), px(cy), px(cw), px(ch), dlg, id, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>((bold && fontSemi) ? fontSemi : font), TRUE);
        return h;
    };

    ctx.chkLogin = mk(L"BUTTON", L"Launch at login", BS_AUTOCHECKBOX | WS_TABSTOP, 22, 20, 300, 24, nullptr);
    ctx.chkUnlock = mk(L"BUTTON", L"Remote Unlock (background service)", BS_AUTOCHECKBOX | WS_TABSTOP, 22, 50, 300, 24, nullptr);
    SendMessageW(ctx.chkLogin, BM_SETCHECK, model.login ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(ctx.chkUnlock, BM_SETCHECK, model.remoteUnlock ? BST_CHECKED : BST_UNCHECKED, 0);
    EnableWindow(ctx.chkLogin, model.reachable && !settingsBusy);
    EnableWindow(ctx.chkUnlock, !serviceBusy);

    mk(L"BUTTON", L"Password Settings…", WS_TABSTOP | BS_OWNERDRAW, 22, 90, 168, 32, reinterpret_cast<HMENU>(4001), true);
    mk(L"BUTTON", L"Save", WS_TABSTOP | BS_OWNERDRAW, 150, 140, 82, 32, reinterpret_cast<HMENU>(IDOK), true);
    mk(L"BUTTON", L"Close", WS_TABSTOP | BS_OWNERDRAW, 240, 140, 82, 32, reinterpret_cast<HMENU>(IDCANCEL), true);

    EnableWindow(window, FALSE);
    MSG msg{};
    while (!ctx.done && GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(window, TRUE);
    SetForegroundWindow(window);
    if (font) DeleteObject(font);
    if (fontSemi) DeleteObject(fontSemi);

    if (!ctx.accepted) return;
    if (ctx.loginVal != model.login && model.reachable && !settingsBusy) {
        pending = ctx.loginVal;
        settingsBusy = true;
        render();
        refresh();
    }
    if (ctx.unlockVal != model.remoteUnlock && !serviceBusy) {
        bool enable = ctx.unlockVal;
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
    }
}

void showModernAlert(HWND owner, const std::wstring &title, const std::wstring &body, bool isError) {
    struct AlertData {
        std::wstring title;
        std::wstring body;
        bool isError = false;
        bool isOffline = false;
        bool done = false;
        ComPtr<ID2D1Factory> factory;
        ComPtr<ID2D1DCRenderTarget> rt;
        ComPtr<ID2D1StrokeStyle> roundSt;
    };
    auto containsCI = [](const std::wstring &hay, const wchar_t *needle) {
        std::wstring lh = hay, ln = needle;
        for (auto &c : lh) c = towlower(c);
        for (auto &c : ln) c = towlower(c);
        return lh.find(ln) != std::wstring::npos;
    };
    AlertData data;
    data.title = title;
    data.body = body;
    data.isError = isError;
    data.isOffline = containsCI(title, L"offline") || containsCI(title, L"unreachable");

    static bool registered = false;
    static constexpr wchar_t kCls[] = L"AnyMoon.ModernAlert";
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = [](HWND w, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
            auto *d = reinterpret_cast<AlertData *>(GetWindowLongPtrW(w, GWLP_USERDATA));
            if (msg == WM_NCCREATE) {
                auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
                d = reinterpret_cast<AlertData *>(cs->lpCreateParams);
                SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(d));
                return TRUE;
            }
            if (msg == WM_CREATE && d) {
                D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d->factory.GetAddressOf());
                if (d->factory) {
                    auto props = D2D1::RenderTargetProperties(
                        D2D1_RENDER_TARGET_TYPE_DEFAULT,
                        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
                    d->factory->CreateDCRenderTarget(&props, d->rt.GetAddressOf());
                    if (d->rt) d->rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                    D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
                        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                        D2D1_LINE_JOIN_ROUND);
                    d->factory->CreateStrokeStyle(sp, nullptr, 0, d->roundSt.GetAddressOf());
                }
                return 0;
            }
            if (msg == WM_ERASEBKGND) {
                return 1;
            }
            if (msg == WM_PAINT && d) {
                PAINTSTRUCT ps{};
                HDC hdc = BeginPaint(w, &ps);
                RECT rc{};
                GetClientRect(w, &rc);

                auto toD2d = [](COLORREF c, float a = 1.0f) {
                    return D2D1::ColorF(GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, a);
                };

                bool drewD2d = false;
                if (d->rt && SUCCEEDED(d->rt->BindDC(hdc, &rc))) {
                    auto *rt = d->rt.Get();
                    rt->BeginDraw();
                    rt->Clear(toD2d(theme.card));

                    // Crisp antialiased rounded outer border matching the main AnyMoon panel
                    ComPtr<ID2D1SolidColorBrush> borderBr;
                    rt->CreateSolidColorBrush(toD2d(theme.line), &borderBr);
                    const float outerR = pxf(12.0f);
                    rt->DrawRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(0.75f, 0.75f, float(rc.right) - 0.75f, float(rc.bottom) - 0.75f),
                                          outerR, outerR),
                        borderBr.Get(), 1.25f);

                    // Clean circular vector badge (38x38 dip, antialiased)
                    const bool errStyle = d->isError || d->isOffline;
                    const COLORREF iconCol = errStyle
                        ? (theme.darkMode ? RGB(248, 113, 113) : RGB(220, 38, 38))
                        : (theme.darkMode ? RGB(45, 212, 191) : RGB(3, 130, 124));
                    const COLORREF badgeBg = errStyle
                        ? (theme.darkMode ? RGB(54, 24, 30) : RGB(254, 242, 242))
                        : (theme.darkMode ? RGB(13, 48, 46) : RGB(230, 246, 245));

                    const float cx = pxf(40.0f);
                    const float cy = pxf(44.0f);
                    const float rad = pxf(19.0f);

                    ComPtr<ID2D1SolidColorBrush> bgBr, ringBr, fgBr;
                    rt->CreateSolidColorBrush(toD2d(badgeBg), &bgBr);
                    rt->CreateSolidColorBrush(toD2d(iconCol, theme.darkMode ? 0.35f : 0.24f), &ringBr);
                    rt->CreateSolidColorBrush(toD2d(iconCol), &fgBr);

                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), bgBr.Get());
                    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), ringBr.Get(), 1.25f);

                    const float sw = std::max(1.8f, pxf(2.1f));
                    if (!errStyle) {
                        // Crisp vector Checkmark ✓ (Saved / Default / Success)
                        rt->DrawLine(D2D1::Point2F(cx - pxf(6.2f), cy + pxf(0.4f)),
                                     D2D1::Point2F(cx - pxf(1.6f), cy + pxf(5.0f)),
                                     fgBr.Get(), sw, d->roundSt.Get());
                        rt->DrawLine(D2D1::Point2F(cx - pxf(1.6f), cy + pxf(5.0f)),
                                     D2D1::Point2F(cx + pxf(6.8f), cy - pxf(4.6f)),
                                     fgBr.Get(), sw, d->roundSt.Get());
                    } else if (d->isOffline) {
                        // Crisp vector Monitor-Off icon (rounded screen + stand + clean diagonal slash)
                        const float mw = pxf(15.0f), mh = pxf(10.5f);
                        const float mx = cx - mw * 0.5f, my = cy - pxf(6.2f);
                        rt->DrawRoundedRectangle(
                            D2D1::RoundedRect(D2D1::RectF(mx, my, mx + mw, my + mh), pxf(2.0f), pxf(2.0f)),
                            fgBr.Get(), std::max(1.5f, pxf(1.7f)), d->roundSt.Get());
                        // Stand neck & base
                        rt->DrawLine(D2D1::Point2F(cx, my + mh), D2D1::Point2F(cx, my + mh + pxf(3.2f)),
                                     fgBr.Get(), std::max(1.5f, pxf(1.7f)), d->roundSt.Get());
                        rt->DrawLine(D2D1::Point2F(cx - pxf(4.2f), my + mh + pxf(3.2f)),
                                     D2D1::Point2F(cx + pxf(4.2f), my + mh + pxf(3.2f)),
                                     fgBr.Get(), std::max(1.5f, pxf(1.7f)), d->roundSt.Get());
                        // Diagonal slash across monitor
                        rt->DrawLine(D2D1::Point2F(cx - pxf(7.8f), cy - pxf(7.8f)),
                                     D2D1::Point2F(cx + pxf(7.8f), cy + pxf(7.8f)),
                                     bgBr.Get(), sw + pxf(2.0f), d->roundSt.Get());
                        rt->DrawLine(D2D1::Point2F(cx - pxf(7.5f), cy - pxf(7.5f)),
                                     D2D1::Point2F(cx + pxf(7.5f), cy + pxf(7.5f)),
                                     fgBr.Get(), sw, d->roundSt.Get());
                    } else {
                        // Crisp vector Exclamation (!) inside badge
                        rt->DrawLine(D2D1::Point2F(cx, cy - pxf(6.5f)),
                                     D2D1::Point2F(cx, cy + pxf(1.5f)),
                                     fgBr.Get(), sw + pxf(0.3f), d->roundSt.Get());
                        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + pxf(5.8f)), pxf(1.5f), pxf(1.5f)),
                                        fgBr.Get());
                    }

                    if (SUCCEEDED(rt->EndDraw())) drewD2d = true;
                }

                if (!drewD2d) {
                    FillRect(hdc, &rc, dlgBgBrush());
                }

                SetBkMode(hdc, TRANSPARENT);
                HFONT fTitle = CreateFontW(-px(15), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                           DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
                HFONT fBody = CreateFontW(-px(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                          DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
                HGDIOBJ oldF = SelectObject(hdc, fTitle);
                SetTextColor(hdc, theme.ink);
                RECT tr{px(70), px(28), rc.right - px(24), px(60)};
                DrawTextW(hdc, d->title.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

                SelectObject(hdc, fBody);
                SetTextColor(hdc, theme.muted);
                RECT br{px(22), px(74), rc.right - px(24), rc.bottom - px(58)};
                DrawTextW(hdc, d->body.c_str(), -1, &br, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);

                SelectObject(hdc, oldF);
                DeleteObject(fTitle);
                DeleteObject(fBody);
                EndPaint(w, &ps);
                return 0;
            }
            if (msg == WM_DRAWITEM) {
                drawModernDialogButton(reinterpret_cast<const DRAWITEMSTRUCT *>(lp), true);
                return TRUE;
            }
            if (msg == WM_COMMAND && d && (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL)) {
                d->done = true;
                DestroyWindow(w);
                return 0;
            }
            if (msg == WM_KEYDOWN && d && (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_SPACE)) {
                d->done = true;
                DestroyWindow(w);
                return 0;
            }
            if (msg == WM_CLOSE && d) {
                d->done = true;
                DestroyWindow(w);
                return 0;
            }
            if (msg == WM_DESTROY && d) {
                d->roundSt.Reset();
                d->rt.Reset();
                d->factory.Reset();
                return 0;
            }
            return DefWindowProcW(w, msg, wp, lp);
        };
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = dlgBgBrush();
        wc.lpszClassName = kCls;
        RegisterClassW(&wc);
        registered = true;
    }

    int dlgW = px(356), dlgH = px(180);
    RECT pr{};
    GetWindowRect(owner ? owner : GetDesktopWindow(), &pr);
    int x = pr.left + ((pr.right - pr.left) - dlgW) / 2;
    int y = pr.top + ((pr.bottom - pr.top) - dlgH) / 2;

    HWND dlg = CreateWindowExW(
        WS_EX_TOPMOST, kCls, title.c_str(),
        WS_POPUP | WS_VISIBLE,
        x, y, dlgW, dlgH, nullptr, nullptr, GetModuleHandleW(nullptr), &data);
    if (!dlg) return;
    applyModernDialogTheme(dlg);
    // Crisp rounded corners on Windows 10 as well as Windows 11
    DWORD pref = 2;
    if (FAILED(DwmSetWindowAttribute(dlg, 33, &pref, sizeof(pref)))) {
        int diam = std::max(18, px(24));
        HRGN rgn = CreateRoundRectRgn(0, 0, dlgW + 1, dlgH + 1, diam, diam);
        if (rgn && !SetWindowRgn(dlg, rgn, TRUE)) DeleteObject(rgn);
    }

    HFONT fBtn = CreateFontW(-px(13), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HWND okBtn = CreateWindowExW(0, L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                 dlgW - px(22) - px(88), dlgH - px(20) - px(32), px(88), px(32),
                                 dlg, reinterpret_cast<HMENU>(IDOK), GetModuleHandleW(nullptr), nullptr);
    if (okBtn && fBtn) SendMessageW(okBtn, WM_SETFONT, reinterpret_cast<WPARAM>(fBtn), TRUE);

    SetForegroundWindow(dlg);
    SetFocus(okBtn ? okBtn : dlg);
    MSG msg{};
    while (!data.done && GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (owner && IsWindow(owner)) {
        SetForegroundWindow(owner);
    }
    if (fBtn) DeleteObject(fBtn);
}

static void postModernAlert(HWND owner, const std::wstring &title, const std::wstring &body, bool isError) {
    // Run on UI thread via a quick modal helper thread-safe dispatch
    showModernAlert(owner, title, body, isError);
}

void connectToWanId(const std::wstring &rawId, bool fromConnectBtn) {
    std::wstring digits;
    for (wchar_t ch : rawId) {
        if (ch >= 0x06F0 && ch <= 0x06F9) ch = wchar_t(L'0' + (ch - 0x06F0));
        else if (ch >= 0x0660 && ch <= 0x0669) ch = wchar_t(L'0' + (ch - 0x0660));
        if (ch >= L'0' && ch <= L'9') digits.push_back(ch);
    }
    if (digits.size() != 9) {
        showModernAlert(window, L"Invalid Device ID",
                        L"Please enter a valid 9-digit Device ID (e.g. 482-915-703).", true);
        if (wanIdEdit && IsWindow(wanIdEdit)) SetFocus(wanIdEdit);
        return;
    }
    if (fromConnectBtn) triggerConnectBtnAnim();
    std::wstring formatted = digits.substr(0, 3) + L"-" + digits.substr(3, 3) + L"-" + digits.substr(6, 3);
    std::string idUtf8 = utf8(digits);
    HWND owner = window;
    std::wstring fallbackPortal = model.wanPortalUrl.empty()
        ? tv::i18n::toWide(tv::wanPortalBaseUrl(utf8(model.wanRendezvousUrl)))
        : model.wanPortalUrl;
    std::thread([owner, idUtf8, formatted, fallbackPortal] {
        // 1. Try serverless LAN UDP broadcast first (zero internet, zero central server!)
        std::wstring targetUrl;
        panel::Internet http(WinHttpOpen(L"AnyMoon", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0),
                             WinHttpCloseHandle);
        if (http) {
            WinHttpSetTimeouts(http.get(), 1500, 1500, 1500, 3000);
            panel::Internet conn(WinHttpConnect(http.get(), L"127.0.0.1", panel::apiPort(), 0), WinHttpCloseHandle);
            if (conn) {
                auto reqBody = tv::MutJsonDoc::object();
                reqBody.root().set("deviceId", idUtf8);
                if (auto doc = panel::request(conn.get(), L"/api/lan/resolve", reqBody.dump())) {
                    if (doc.root().boolean("found", false)) {
                        targetUrl = panel::wide(doc.root().str("url"));
                    }
                }
            }
        }
        // 2. If not found on local LAN, check online status on the Rendezvous server BEFORE opening the viewer!
        if (targetUrl.empty()) {
            // Parse host/port/scheme from fallbackPortal (e.g. https://your-server.example:2053)
            std::wstring base = fallbackPortal;
            bool secure = true;
            INTERNET_PORT port = 443;
            if (base.rfind(L"https://", 0) == 0) {
                secure = true;
                port = 443;
                base.erase(0, 8);
            } else if (base.rfind(L"http://", 0) == 0) {
                secure = false;
                port = 80;
                base.erase(0, 7);
            }
            size_t slash = base.find(L'/');
            std::wstring authority = (slash == std::wstring::npos) ? base : base.substr(0, slash);
            std::wstring hostName = authority;
            size_t colon = authority.rfind(L':');
            if (colon != std::wstring::npos) {
                hostName = authority.substr(0, colon);
                unsigned long p = wcstoul(authority.c_str() + colon + 1, nullptr, 10);
                if (p > 0 && p <= 65535) port = static_cast<INTERNET_PORT>(p);
            }

            bool serverReachable = false;
            bool deviceOnline = false;
            bool hasStatusEndpoint = false;
            panel::Internet wanHttp(WinHttpOpen(L"AnyMoon/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0),
                                    WinHttpCloseHandle);
            if (wanHttp && !hostName.empty()) {
                WinHttpSetTimeouts(wanHttp.get(), 3000, 3000, 3000, 4000);
                panel::Internet wanConn(WinHttpConnect(wanHttp.get(), hostName.c_str(), port, 0), WinHttpCloseHandle);
                if (wanConn) {
                    std::wstring path = L"/api/status/" + tv::i18n::toWide(idUtf8);
                    DWORD flags = secure ? WINHTTP_FLAG_SECURE : 0;
                    panel::Internet req(WinHttpOpenRequest(wanConn.get(), L"GET", path.c_str(), nullptr,
                                                           WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags),
                                        WinHttpCloseHandle);
                    if (req && WinHttpSendRequest(req.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) &&
                        WinHttpReceiveResponse(req.get(), nullptr)) {
                        serverReachable = true;
                        DWORD code = 0, sz = sizeof code;
                        WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                            nullptr, &code, &sz, nullptr);
                        if (code == 200) {
                            hasStatusEndpoint = true;
                            std::string body;
                            char buf[1024];
                            DWORD got = 0;
                            while (WinHttpReadData(req.get(), buf, sizeof buf, &got) && got) {
                                body.append(buf, got);
                                if (body.size() > 8192) break;
                            }
                            if (auto doc = tv::JsonDoc::parse(body); doc && doc.root().isObject()) {
                                deviceOnline = doc.root().boolean("online", false);
                            }
                        }
                    }
                }
            }

            if (!serverReachable) {
                showModernAlert(owner, L"Server Unreachable",
                                L"Cannot reach the AnyMoon server. Please check your internet connection and try again.",
                                true);
                return;
            }
            if (!hasStatusEndpoint) {
                showModernAlert(owner, L"Device Offline",
                                L"Cannot verify online status for " + formatted + L" right now. Connection window was not opened.",
                                true);
                return;
            }
            if (!deviceOnline) {
                showModernAlert(owner, L"Device Offline",
                                formatted + L" is currently offline. Make sure AnyMoon is open and connected on that PC.",
                                true);
                return;
            }
            // Use custom Display Name from Settings if set, otherwise auto-detected Windows username (whoami)
            std::wstring callerLabel = prefs.deviceAlias;
            if (callerLabel.empty()) {
                wchar_t uBuf[128]{};
                DWORD uLen = ARRAYSIZE(uBuf);
                if (GetUserNameW(uBuf, &uLen) && uBuf[0]) callerLabel = uBuf;
            }
            if (callerLabel.empty()) {
                wchar_t cBuf[128]{};
                DWORD cLen = ARRAYSIZE(cBuf);
                if (GetComputerNameW(cBuf, &cLen) && cBuf[0]) callerLabel = cBuf;
            }
            if (callerLabel.empty()) callerLabel = L"AnyMoon User";
            std::string callerUtf8 = utf8(callerLabel);
            std::wstring encodedCaller;
            static constexpr wchar_t kHex[] = L"0123456789ABCDEF";
            for (unsigned char ch : callerUtf8) {
                if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
                    ch == '-' || ch == '_' || ch == '.') {
                    encodedCaller.push_back(static_cast<wchar_t>(ch));
                } else {
                    encodedCaller.push_back(L'%');
                    encodedCaller.push_back(kHex[(ch >> 4) & 0xF]);
                    encodedCaller.push_back(kHex[ch & 0xF]);
                }
            }
            targetUrl = fallbackPortal + L"/#id=" + formatted + L"&from=" + encodedCaller;
        }
        if (!openUrl(targetUrl, true)) {
            showModernAlert(owner, L"Viewer Error", L"Could not open the AnyMoon viewer window.", true);
        }
    }).detach();
    std::wstring initMode = (shareTab == ShareTab::Direct) ? L"LAN" : L"WAN";
    recordRecentConnection(L"id:" + digits, formatted, initMode, L"");
    render(true);
}

void openWanConnectDialog() {
    SimpleDlgCtx ctx;
    if (!runSimpleDialog(ctx,
                         L"Connect to Remote Device ID",
                         L"Target 9-digit Device ID (e.g. 482-915-703):",
                         L"",
                         nullptr, L"", false,
                         L"Connect")) {
        return;
    }
    connectToWanId(ctx.val1);
}

} // namespace panel_ui
