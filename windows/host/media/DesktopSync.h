#pragma once
#include <windows.h>
#include <wtsapi32.h>
#include <string>

namespace tv {

inline bool isCurrentSessionDisconnected() {
    LPWSTR buf = nullptr;
    DWORD bytes = 0;
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION,
                                     WTSConnectState, &buf, &bytes) || !buf) {
        return false;
    }
    const bool disconnected = (bytes >= sizeof(WTS_CONNECTSTATE_CLASS)) &&
                              (*reinterpret_cast<const WTS_CONNECTSTATE_CLASS*>(buf) == WTSDisconnected);
    WTSFreeMemory(buf);
    return disconnected;
}

inline void drawRdpDisconnectedBanner(HDC hdc, int w, int h) {
    if (!hdc || w < 64 || h < 64) return;
    RECT full{0, 0, w, h};
    HBRUSH bgBr = CreateSolidBrush(RGB(14, 18, 32));
    FillRect(hdc, &full, bgBr);
    DeleteObject(bgBr);

    const int cardW = (w > 640) ? 560 : (w - 40);
    const int cardH = (h > 280) ? 210 : (h - 40);
    const int cx = (w - cardW) / 2;
    const int cy = (h - cardH) / 2;
    HBRUSH cardBr = CreateSolidBrush(RGB(22, 29, 50));
    HPEN cardPen = CreatePen(PS_SOLID, 2, RGB(99, 102, 241));
    HGDIOBJ oldBr = SelectObject(hdc, cardBr);
    HGDIOBJ oldPen = SelectObject(hdc, cardPen);
    RoundRect(hdc, cx, cy, cx + cardW, cy + cardH, 20, 20);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(cardBr);
    DeleteObject(cardPen);

    SetBkMode(hdc, TRANSPARENT);
    HFONT fTitle = CreateFontW(-24, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HFONT fBody = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HFONT fHint = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(hdc, fTitle);
    SetTextColor(hdc, RGB(248, 250, 252));
    RECT rTitle{cx + 24, cy + 28, cx + cardW - 24, cy + 66};
    DrawTextW(hdc, L"Windows RDP Session Disconnected", -1, &rTitle, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, fBody);
    SetTextColor(hdc, RGB(148, 163, 184));
    RECT rBody{cx + 28, cy + 72, cx + cardW - 28, cy + 124};
    DrawTextW(hdc, L"Windows suspends screen rendering when Remote Desktop (RDP) is closed.", -1,
              &rBody, DT_CENTER | DT_WORDBREAK);

    SelectObject(hdc, fHint);
    SetTextColor(hdc, RGB(129, 140, 248));
    RECT rHint{cx + 28, cy + 132, cx + cardW - 28, cy + cardH - 20};
    DrawTextW(hdc, L"Fix: Open AnyMoon Settings on this PC and turn ON \"Remote Unlock\" to view & unlock without RDP.", -1,
              &rHint, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);

    SelectObject(hdc, oldFont);
    DeleteObject(fTitle);
    DeleteObject(fBody);
    DeleteObject(fHint);
}

struct DesktopSyncState {
    bool changed = false;
    bool attachedToInput = false;
    bool isSecure = false;
    bool mismatch = false;
    DWORD lastError = ERROR_SUCCESS;
};

inline std::wstring desktopObjectName(HDESK desk, DWORD* errOut = nullptr) {
    if (errOut) *errOut = ERROR_SUCCESS;
    if (!desk) {
        if (errOut) *errOut = ERROR_INVALID_HANDLE;
        return {};
    }
    DWORD needed = 0;
    if (!GetUserObjectInformationW(desk, UOI_NAME, nullptr, 0, &needed)) {
        const DWORD err = GetLastError();
        if (err != ERROR_INSUFFICIENT_BUFFER || needed == 0) {
            if (errOut) *errOut = err != ERROR_SUCCESS ? err : ERROR_GEN_FAILURE;
            return {};
        }
    }
    if (!needed) {
        if (errOut) *errOut = ERROR_GEN_FAILURE;
        return {};
    }
    std::wstring name(needed / sizeof(wchar_t), L'\0');
    if (!GetUserObjectInformationW(desk, UOI_NAME, name.data(), needed, &needed)) {
        if (errOut) *errOut = GetLastError();
        return {};
    }
    if (!name.empty() && name.back() == L'\0') name.pop_back();
    if (name.empty() && errOut) *errOut = ERROR_INVALID_DATA;
    return name;
}

// Inspects whether the calling thread is attached to the active input desktop without switching it.
inline DesktopSyncState checkThreadInputDesktop() {
    DesktopSyncState state{};
    HDESK input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!input) {
        state.lastError = GetLastError();
        return state;
    }

    DWORD inputNameErr = ERROR_SUCCESS;
    const std::wstring inputName = desktopObjectName(input, &inputNameErr);
    CloseDesktop(input);

    HDESK current = GetThreadDesktop(GetCurrentThreadId());
    DWORD currentNameErr = ERROR_SUCCESS;
    const std::wstring currentName = desktopObjectName(current, &currentNameErr);
    if (inputName.empty() || currentName.empty()) {
        state.lastError = inputNameErr != ERROR_SUCCESS ? inputNameErr : currentNameErr;
        return state;
    }

    state.isSecure = (_wcsicmp(inputName.c_str(), L"Default") != 0);
    if (_wcsicmp(inputName.c_str(), currentName.c_str()) == 0) {
        state.attachedToInput = true;
    } else {
        state.mismatch = true;
    }
    return state;
}

// Switches the current thread to the active input desktop and retains the assigned HDESK.
// When ownedOut is provided, transfers handle ownership to the caller (to close after thread exit).
inline DesktopSyncState syncThreadInputDesktopDetailed(HDESK* ownedOut = nullptr) {
    struct Holder {
        HDESK owned = nullptr;
        ~Holder() {
            if (owned) CloseDesktop(owned);
        }
    };

    DesktopSyncState state{};
    HDESK input = OpenInputDesktop(0, FALSE, GENERIC_ALL);
    if (!input) {
        input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_SWITCHDESKTOP);
    }
    if (!input) {
        state.lastError = GetLastError();
        return state;
    }

    DWORD inputNameErr = ERROR_SUCCESS;
    const std::wstring inputName = desktopObjectName(input, &inputNameErr);
    HDESK current = GetThreadDesktop(GetCurrentThreadId());
    const std::wstring currentName = desktopObjectName(current);

    if (!inputName.empty() && !currentName.empty() &&
        _wcsicmp(inputName.c_str(), currentName.c_str()) == 0) {
        CloseDesktop(input);
        state.attachedToInput = true;
        state.isSecure = (_wcsicmp(inputName.c_str(), L"Default") != 0);
        return state;
    }

    if (!SetThreadDesktop(input)) {
        state.lastError = GetLastError();
        state.mismatch = !inputName.empty() && !currentName.empty();
        state.isSecure = !inputName.empty() && (_wcsicmp(inputName.c_str(), L"Default") != 0);
        CloseDesktop(input);
        return state;
    }

    if (ownedOut) {
        if (*ownedOut && *ownedOut != input) {
            CloseDesktop(*ownedOut);
        }
        *ownedOut = input;
    } else {
        thread_local Holder holder;
        if (holder.owned && holder.owned != input) {
            CloseDesktop(holder.owned);
        }
        holder.owned = input;
    }
    state.changed = true;
    state.attachedToInput = true;
    state.isSecure = !inputName.empty() && (_wcsicmp(inputName.c_str(), L"Default") != 0);
    if (inputName.empty() && inputNameErr != ERROR_SUCCESS) {
        state.lastError = inputNameErr;
    }
    return state;
}

inline bool syncThreadInputDesktop() {
    return syncThreadInputDesktopDetailed().changed;
}

} // namespace tv
