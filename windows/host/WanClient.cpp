#include "WanClient.h"
#include "DirectNetwork.h"
#include "I18n.h"
#include "LanIdDiscovery.h"
#include "Service.h"
#include "media/DesktopSync.h"
#include "rtc/MicPlayer.h"
#include "SettingsStore.h"
#include "AnyRendezvous.h"
#include <windows.h>
#include <dwmapi.h>
#include <objbase.h>
#include <winhttp.h>
#include <wincodec.h>
#include <bcrypt.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace tv {
namespace {

std::string base64Encode(const uint8_t* data, size_t len) {
    static constexpr char kTab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = uint32_t(data[i]) << 16;
        if (i + 1 < len) v |= uint32_t(data[i + 1]) << 8;
        if (i + 2 < len) v |= uint32_t(data[i + 2]);
        out.push_back(kTab[(v >> 18) & 0x3F]);
        out.push_back(kTab[(v >> 12) & 0x3F]);
        out.push_back((i + 1 < len) ? kTab[(v >> 6) & 0x3F] : '=');
        out.push_back((i + 2 < len) ? kTab[v & 0x3F] : '=');
    }
    return out;
}

RECT resolveMonitorRectById(const std::string& displayId, const WanCallbacks* cb = nullptr) {
    // Prefer the exact DXGI display bounds reported by availableDisplays() so
    // monitor indices always match WebRTC and the Monitor 1/2 switcher badges.
    if (cb && cb->availableDisplays) {
        std::vector<Display> displays = cb->availableDisplays();
        for (const auto& d : displays) {
            if (d.id == displayId && d.bounds.right > d.bounds.left && d.bounds.bottom > d.bounds.top) {
                return d.bounds;
            }
        }
        if (!displays.empty() && displayId.size() > 8 && displayId.rfind("display-", 0) == 0) {
            size_t idx = static_cast<size_t>(std::max(0, std::atoi(displayId.c_str() + 8)));
            if (idx < displays.size() &&
                displays[idx].bounds.right > displays[idx].bounds.left &&
                displays[idx].bounds.bottom > displays[idx].bounds.top) {
                return displays[idx].bounds;
            }
        }
        if (!displays.empty() &&
            displays[0].bounds.right > displays[0].bounds.left &&
            displays[0].bounds.bottom > displays[0].bounds.top) {
            return displays[0].bounds;
        }
    }
    struct EnumCtx {
        int wantIdx = 0;
        int curIdx = 0;
        bool found = false;
        RECT rect{};
    } ctx;
    if (displayId.size() > 8 && displayId.rfind("display-", 0) == 0) {
        ctx.wantIdx = std::max(0, std::atoi(displayId.c_str() + 8));
    }
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hm, HDC, LPRECT, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<EnumCtx*>(lp);
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(hm, &mi)) {
            if (c->curIdx == c->wantIdx) {
                c->rect = mi.rcMonitor;
                c->found = true;
                return FALSE;
            }
            if (c->curIdx == 0) {
                c->rect = mi.rcMonitor;
                c->found = true;
            }
            c->curIdx++;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    if (!ctx.found) {
        ctx.rect = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }
    return ctx.rect;
}

bool captureMonitorJpegBase64(const RECT& monRect, int maxW, int& outW, int& outH, std::string& outB64, bool hasPrevFrame = false) {
    syncThreadInputDesktop();
    int srcW = monRect.right - monRect.left;
    int srcH = monRect.bottom - monRect.top;
    if (srcW <= 0 || srcH <= 0) return false;
    int dstW = srcW, dstH = srcH;
    if (dstW > maxW) {
        dstH = std::max(1, (dstH * maxW) / dstW);
        dstW = maxW;
    }
    HDC hdcScreen = GetDC(nullptr);
    if (!hdcScreen) return false;
    HDC hdcMem = CreateCompatibleDC(hdcScreen);
    if (!hdcMem) { ReleaseDC(nullptr, hdcScreen); return false; }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = dstW;
    bmi.bmiHeader.biHeight = -dstH;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP hbm = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hbm || !bits) {
        if (hbm) DeleteObject(hbm);
        DeleteDC(hdcMem);
        ReleaseDC(nullptr, hdcScreen);
        return false;
    }
    HGDIOBJ oldObj = SelectObject(hdcMem, hbm);
    const bool rdpDisconnected = isCurrentSessionDisconnected();
    if (rdpDisconnected) {
        drawRdpDisconnectedBanner(hdcMem, dstW, dstH);
    } else {
        if (dstW == srcW && dstH == srcH) {
            BitBlt(hdcMem, 0, 0, dstW, dstH, hdcScreen, monRect.left, monRect.top, SRCCOPY | CAPTUREBLT);
        } else {
            SetStretchBltMode(hdcMem, HALFTONE);
            StretchBlt(hdcMem, 0, 0, dstW, dstH, hdcScreen, monRect.left, monRect.top, srcW, srcH, SRCCOPY | CAPTUREBLT);
        }
        // Draw live mouse cursor onto the tunnel frame so the viewer always sees it
        CURSORINFO ci{sizeof(ci)};
        if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING) && ci.hCursor) {
            ICONINFO ii{};
            if (GetIconInfo(ci.hCursor, &ii)) {
                int cx = ((ci.ptScreenPos.x - monRect.left - int(ii.xHotspot)) * dstW) / srcW;
                int cy = ((ci.ptScreenPos.y - monRect.top - int(ii.yHotspot)) * dstH) / srcH;
                DrawIconEx(hdcMem, cx, cy, ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
                if (ii.hbmMask) DeleteObject(ii.hbmMask);
                if (ii.hbmColor) DeleteObject(ii.hbmColor);
            }
        }
    }
    GdiFlush();
    SelectObject(hdcMem, oldObj);
    DeleteDC(hdcMem);
    ReleaseDC(nullptr, hdcScreen);

    // Convert 32bpp BGRA buffer to 24bpp BGR (Windows WIC JPEG encoder does not accept 32bppBGRA;
    // passing 32bpp bytes into a negotiated 24bppBGR frame caused vertical stripes & color loss).
    const UINT stride24 = (static_cast<UINT>(dstW) * 3u + 3u) & ~3u;
    std::vector<uint8_t> bgr24(static_cast<size_t>(stride24) * static_cast<size_t>(dstH));
    const uint8_t* srcBase = reinterpret_cast<const uint8_t*>(bits);
    bool anyNonBlack = rdpDisconnected;
    for (int y = 0; y < dstH; ++y) {
        const uint8_t* srcRow = srcBase + static_cast<size_t>(y) * static_cast<size_t>(dstW) * 4u;
        uint8_t* dstRow = bgr24.data() + static_cast<size_t>(y) * stride24;
        for (int x = 0; x < dstW; ++x) {
            const uint8_t b = srcRow[x * 4 + 0];
            const uint8_t g = srcRow[x * 4 + 1];
            const uint8_t r = srcRow[x * 4 + 2];
            if (b | g | r) anyNonBlack = true;
            dstRow[x * 3 + 0] = b;
            dstRow[x * 3 + 1] = g;
            dstRow[x * 3 + 2] = r;
        }
    }
    if (!anyNonBlack && hasPrevFrame && GetSystemMetrics(SM_REMOTESESSION) != 0) {
        DeleteObject(hbm);
        return false;
    }

    // Encode 24bpp BGR buffer to JPEG via WIC
    IWICImagingFactory* fac = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&fac))) || !fac) {
        DeleteObject(hbm);
        return false;
    }
    bool ok = false;
    IStream* stream = nullptr;
    IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    IPropertyBag2* props = nullptr;
    if (SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) &&
        SUCCEEDED(fac->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &enc)) &&
        SUCCEEDED(enc->Initialize(stream, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(enc->CreateNewFrame(&frame, &props))) {
        if (props) {
            PROPBAG2 opt{};
            opt.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
            VARIANT var{};
            var.vt = VT_R4;
            var.fltVal = 0.74f;
            props->Write(1, &opt, &var);
        }
        WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
        const bool frameInitOk = SUCCEEDED(frame->Initialize(props));
        if (props) { props->Release(); props = nullptr; }
        const bool writeOk = frameInitOk &&
            SUCCEEDED(frame->SetSize(UINT(dstW), UINT(dstH))) &&
            SUCCEEDED(frame->SetPixelFormat(&fmt)) &&
            (IsEqualGUID(fmt, GUID_WICPixelFormat24bppBGR)
                ? SUCCEEDED(frame->WritePixels(UINT(dstH), stride24, static_cast<UINT>(bgr24.size()), bgr24.data()))
                : SUCCEEDED(frame->WritePixels(UINT(dstH), UINT(dstW * 4), UINT(dstW * dstH * 4), reinterpret_cast<BYTE*>(bits))));
        if (writeOk &&
            SUCCEEDED(frame->Commit()) &&
            SUCCEEDED(enc->Commit())) {
            STATSTG st{};
            LARGE_INTEGER zero{};
            if (SUCCEEDED(stream->Seek(zero, STREAM_SEEK_SET, nullptr)) &&
                SUCCEEDED(stream->Stat(&st, STATFLAG_NONAME)) &&
                st.cbSize.QuadPart > 0 && st.cbSize.QuadPart <= 950 * 1024) {
                std::vector<uint8_t> jpeg(static_cast<size_t>(st.cbSize.QuadPart));
                ULONG readBytes = 0;
                if (SUCCEEDED(stream->Read(jpeg.data(), static_cast<ULONG>(jpeg.size()), &readBytes)) && readBytes > 0) {
                    outW = dstW;
                    outH = dstH;
                    outB64 = base64Encode(jpeg.data(), readBytes);
                    ok = true;
                }
            }
        }
    }
    if (frame) frame->Release();
    if (enc) enc->Release();
    if (stream) stream->Release();
    fac->Release();
    DeleteObject(hbm);
    return ok;
}

std::atomic<DWORD> gLastTunnelWriteClipSeq{0};

std::string readTunnelClipboardUtf8() {
    if (!OpenClipboard(nullptr)) return {};
    std::string out;
    HANDLE hData = GetClipboardData(CF_UNICODETEXT);
    if (hData) {
        const wchar_t* wstr = static_cast<const wchar_t*>(GlobalLock(hData));
        if (wstr) {
            int wlen = static_cast<int>(wcsnlen(wstr, 16384));
            if (wlen > 0) {
                int ulen = WideCharToMultiByte(CP_UTF8, 0, wstr, wlen, nullptr, 0, nullptr, nullptr);
                if (ulen > 0 && ulen <= 49152) {
                    out.resize(static_cast<size_t>(ulen));
                    WideCharToMultiByte(CP_UTF8, 0, wstr, wlen, out.data(), ulen, nullptr, nullptr);
                }
            }
            GlobalUnlock(hData);
        }
    }
    CloseClipboard();
    return out;
}

void injectTunnelInput(const RECT& monRect, const char* rawJson) {
    if (!rawJson) return;
    syncThreadInputDesktop();
    auto doc = JsonDoc::parse(rawJson);
    if (!doc || !doc.root().isObject()) return;
    const auto r = doc.root();
    const std::string kind = r.str("kind");
    const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    if (kind == "pointer" && vw > 1 && vh > 1) {
        double nx = std::clamp(r.num("x", 0.0), 0.0, 1.0);
        double ny = std::clamp(r.num("y", 0.0), 0.0, 1.0);
        int sx = monRect.left + int(nx * double(monRect.right - monRect.left - 1));
        int sy = monRect.top + int(ny * double(monRect.bottom - monRect.top - 1));
        LONG ax = LONG((double(sx - vx) * 65535.0) / double(vw - 1));
        LONG ay = LONG((double(sy - vy) * 65535.0) / double(vh - 1));
        std::string action = r.str("action");
        int btn = int(r.num("button", 0));
        DWORD flags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
        if (action == "down") flags |= (btn == 2 ? MOUSEEVENTF_RIGHTDOWN : btn == 1 ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_LEFTDOWN);
        else if (action == "up") flags |= (btn == 2 ? MOUSEEVENTF_RIGHTUP : btn == 1 ? MOUSEEVENTF_MIDDLEUP : MOUSEEVENTF_LEFTUP);
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dx = ax;
        in.mi.dy = ay;
        in.mi.dwFlags = flags;
        SendInput(1, &in, sizeof(in));
    } else if (kind == "wheel") {
        double dy = r.num("dy", 0.0);
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_WHEEL;
        in.mi.mouseData = static_cast<DWORD>(static_cast<LONG>(-dy * 120.0));
        SendInput(1, &in, sizeof(in));
    } else if (kind == "sas") {
        triggerRemoteSas();
    } else if (kind == "mic_audio") {
        const std::string pcm = r.str("pcm");
        const uint32_t rate = static_cast<uint32_t>(std::max(8000.0, r.num("rate", 16000.0)));
        if (!pcm.empty()) {
            sharedMicPlayer().playBase64Pcm16(pcm, rate);
        }
    } else if (kind == "key") {
        std::string action = r.str("action");
        WORD vk = static_cast<WORD>(r.num("vk", 0));
        if (vk > 0 && vk < 256) {
            INPUT in{};
            in.type = INPUT_KEYBOARD;
            in.ki.wVk = vk;
            in.ki.dwFlags = (action == "up") ? KEYEVENTF_KEYUP : 0;
            SendInput(1, &in, sizeof(in));
        }
    } else if (kind == "clipboard") {
        const std::string text = r.str("text");
        if (!text.empty() && text.size() <= 65536) {
            int wlen = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
            if (wlen > 0 && OpenClipboard(nullptr)) {
                EmptyClipboard();
                HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, (static_cast<size_t>(wlen) + 1) * sizeof(wchar_t));
                if (hMem) {
                    wchar_t* dst = static_cast<wchar_t*>(GlobalLock(hMem));
                    if (dst) {
                        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), dst, wlen);
                        dst[wlen] = L'\0';
                        GlobalUnlock(hMem);
                        SetClipboardData(CF_UNICODETEXT, hMem);
                    } else {
                        GlobalFree(hMem);
                    }
                }
                CloseClipboard();
                gLastTunnelWriteClipSeq.store(GetClipboardSequenceNumber(), std::memory_order_release);
                // Trigger native Ctrl+V so any app pastes immediately
                INPUT keys[4]{};
                keys[0].type = INPUT_KEYBOARD; keys[0].ki.wVk = VK_CONTROL;
                keys[1].type = INPUT_KEYBOARD; keys[1].ki.wVk = 'V';
                keys[2].type = INPUT_KEYBOARD; keys[2].ki.wVk = 'V'; keys[2].ki.dwFlags = KEYEVENTF_KEYUP;
                keys[3].type = INPUT_KEYBOARD; keys[3].ki.wVk = VK_CONTROL; keys[3].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(4, keys, sizeof(INPUT));
            }
        }
    } else if (kind == "text") {
        const std::string text = r.str("text");
        if (!text.empty() && text.size() <= 16384) {
            int wlen = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
            if (wlen > 0) {
                std::wstring wstr(static_cast<size_t>(wlen), L'\0');
                MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wstr.data(), wlen);
                std::vector<INPUT> inputs;
                inputs.reserve(static_cast<size_t>(wlen) * 2);
                for (wchar_t ch : wstr) {
                    if (ch == L'\r') continue;
                    INPUT down{};
                    down.type = INPUT_KEYBOARD;
                    down.ki.wScan = ch;
                    down.ki.dwFlags = KEYEVENTF_UNICODE;
                    INPUT up = down;
                    up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
                    inputs.push_back(down);
                    inputs.push_back(up);
                }
                if (!inputs.empty()) {
                    SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
                }
            }
        }
    }
}

std::string bytesToHexLower(const uint8_t* data, size_t len) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.resize(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out[i * 2] = kHex[(data[i] >> 4) & 0x0Fu];
        out[i * 2 + 1] = kHex[data[i] & 0x0Fu];
    }
    return out;
}

bool randomBytes(uint8_t* out, size_t len) {
    return BCryptGenRandom(nullptr, out, static_cast<ULONG>(len), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
}

bool sha256Hex(const uint8_t* data, size_t len, char outHex[65]) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return false;
    BCRYPT_HASH_HANDLE hash = nullptr;
    uint8_t digest[32]{};
    bool ok = false;
    if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
        if (BCryptHashData(hash, const_cast<PUCHAR>(data), static_cast<ULONG>(len), 0) == 0 &&
            BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0) {
            ok = true;
        }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) return false;
    std::string hex = bytesToHexLower(digest, sizeof(digest));
    std::memcpy(outHex, hex.c_str(), 65);
    return true;
}

int hmacSha256HexC(const char* key, const char* msg, char outHex[65]) {
    if (!key || !msg || !outHex) return -1;
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG) != 0) {
        return -1;
    }
    BCRYPT_HASH_HANDLE hash = nullptr;
    uint8_t digest[32]{};
    bool ok = false;
    const size_t keyLen = std::strlen(key);
    const size_t msgLen = std::strlen(msg);
    if (BCryptCreateHash(alg, &hash, nullptr, 0,
                         reinterpret_cast<PUCHAR>(const_cast<char*>(key)),
                         static_cast<ULONG>(keyLen), 0) == 0) {
        if (BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(msg)),
                           static_cast<ULONG>(msgLen), 0) == 0 &&
            BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0) {
            ok = true;
        }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) return -1;
    std::string hex = bytesToHexLower(digest, sizeof(digest));
    std::memcpy(outHex, hex.c_str(), 65);
    return 0;
}

std::string generateSecretCommit() {
    uint8_t raw[32]{};
    if (!randomBytes(raw, sizeof(raw))) return {};
    char out[65]{};
    if (!sha256Hex(raw, sizeof(raw), out)) return {};
    return std::string(out);
}

std::string generateChallengeHex() {
    uint8_t raw[32]{};
    if (!randomBytes(raw, sizeof(raw))) return {};
    return bytesToHexLower(raw, sizeof(raw));
}

struct ParsedWsUrl {
    bool secure = true;
    std::wstring host;
    INTERNET_PORT port = 443;
    std::wstring path = L"/ws";
    bool valid = false;
};

ParsedWsUrl parseWsUrl(const std::string& rawUrl) {
    ParsedWsUrl out;
    std::string s = rawUrl;
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.erase(s.begin());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back();

    if (s.rfind("wss://", 0) == 0) {
        out.secure = true;
        out.port = 443;
        s.erase(0, 6);
    } else if (s.rfind("ws://", 0) == 0) {
        out.secure = false;
        out.port = 80;
        s.erase(0, 5);
    } else {
        return out;
    }

    size_t slash = s.find('/');
    std::string authority = (slash == std::string::npos) ? s : s.substr(0, slash);
    std::string path = (slash == std::string::npos) ? "/ws" : s.substr(slash);
    if (path.empty()) path = "/ws";

    // Reject secrets in query string
    if (path.find('?') != std::string::npos) return out;

    std::string host;
    if (!authority.empty() && authority.front() == '[') {
        size_t close = authority.find(']');
        if (close == std::string::npos) return out;
        host = authority.substr(1, close - 1);
        if (close + 1 < authority.size() && authority[close + 1] == ':') {
            unsigned long p = std::strtoul(authority.c_str() + close + 2, nullptr, 10);
            if (p == 0 || p > 65535) return out;
            out.port = static_cast<INTERNET_PORT>(p);
        }
    } else {
        size_t colon = authority.rfind(':');
        if (colon != std::string::npos) {
            host = authority.substr(0, colon);
            unsigned long p = std::strtoul(authority.c_str() + colon + 1, nullptr, 10);
            if (p == 0 || p > 65535) return out;
            out.port = static_cast<INTERNET_PORT>(p);
        } else {
            host = authority;
        }
    }
    if (host.empty()) return out;

    auto toWide = [](const std::string& str) -> std::wstring {
        if (str.empty()) return {};
        int n = MultiByteToWideChar(CP_UTF8, 0, str.data(), static_cast<int>(str.size()), nullptr, 0);
        std::wstring w(n, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, str.data(), static_cast<int>(str.size()), w.data(), n);
        return w;
    };
    out.host = toWide(host);
    out.path = toWide(path);
    out.valid = !out.host.empty();
    return out;
}

static std::mutex gIncomingDlgMu;
std::vector<HWND> gActiveIncomingDlgs;

void dismissAllIncomingPopups() {
    std::vector<HWND> toClose;
    {
        std::lock_guard lk(gIncomingDlgMu);
        toClose = gActiveIncomingDlgs;
    }
    for (HWND h : toClose) {
        if (h && IsWindow(h)) {
            PostMessageW(h, WM_CLOSE, 0, 0);
        }
    }
}

bool showIncomingConnectionDialog(const std::wstring& callerName) {
    struct IncomingCtx {
        std::wstring caller;
        bool accepted = false;
        bool done = false;
    } ctx{callerName.empty() ? L"Remote User" : callerName, false, false};

    static bool registered = false;
    static constexpr wchar_t kCls[] = L"AnyMoon.IncomingDialog";
    static HBRUSH s_bgBr = CreateSolidBrush(RGB(14, 18, 32));
    static HBRUSH s_cardBr = CreateSolidBrush(RGB(21, 27, 46));
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = [](HWND w, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
            auto* c = reinterpret_cast<IncomingCtx*>(GetWindowLongPtrW(w, GWLP_USERDATA));
            if (msg == WM_NCCREATE) {
                auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
                c = reinterpret_cast<IncomingCtx*>(cs->lpCreateParams);
                SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(c));
                return TRUE;
            }
            if (msg == WM_ERASEBKGND) {
                RECT rc{};
                GetClientRect(w, &rc);
                FillRect(reinterpret_cast<HDC>(wp), &rc, s_bgBr);
                return 1;
            }
            if (msg == WM_PAINT && c) {
                PAINTSTRUCT ps{};
                HDC hdc = BeginPaint(w, &ps);
                RECT rc{};
                GetClientRect(w, &rc);
                FillRect(hdc, &rc, s_bgBr);

                // Rounded card surface
                HPEN cardPen = CreatePen(PS_SOLID, 1, RGB(36, 46, 74));
                HGDIOBJ oldBr = SelectObject(hdc, s_cardBr);
                HGDIOBJ oldPen = SelectObject(hdc, cardPen);
                RoundRect(hdc, 14, 14, rc.right - 14, rc.bottom - 14, 18, 18);
                SelectObject(hdc, oldBr);
                SelectObject(hdc, oldPen);
                DeleteObject(cardPen);

                // Accent icon badge circle
                HBRUSH glowBr = CreateSolidBrush(RGB(28, 38, 72));
                HBRUSH dotBr = CreateSolidBrush(RGB(99, 102, 241));
                HPEN noPen = CreatePen(PS_NULL, 0, 0);
                oldPen = SelectObject(hdc, noPen);
                oldBr = SelectObject(hdc, glowBr);
                Ellipse(hdc, 32, 34, 62, 64);
                SelectObject(hdc, dotBr);
                Ellipse(hdc, 41, 43, 53, 55);
                SelectObject(hdc, oldBr);
                SelectObject(hdc, oldPen);
                DeleteObject(glowBr);
                DeleteObject(dotBr);
                DeleteObject(noPen);

                SetBkMode(hdc, TRANSPARENT);
                HFONT fTitle = CreateFontW(-17, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                           CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
                HFONT fSub = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                         CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
                HFONT fCaller = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

                HGDIOBJ oldF = SelectObject(hdc, fTitle);
                SetTextColor(hdc, RGB(241, 245, 249));
                RECT tr{72, 31, rc.right - 28, 54};
                DrawTextW(hdc, L"Incoming Connection", -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

                SelectObject(hdc, fSub);
                SetTextColor(hdc, RGB(148, 163, 184));
                RECT sr{72, 52, rc.right - 28, 70};
                DrawTextW(hdc, L"Someone wants to connect to this PC", -1, &sr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

                // Caller info inset pill box
                HBRUSH boxBr = CreateSolidBrush(RGB(14, 18, 32));
                HPEN boxPen = CreatePen(PS_SOLID, 1, RGB(46, 58, 92));
                oldBr = SelectObject(hdc, boxBr);
                oldPen = SelectObject(hdc, boxPen);
                RoundRect(hdc, 30, 84, rc.right - 30, 128, 12, 12);
                SelectObject(hdc, oldBr);
                SelectObject(hdc, oldPen);
                DeleteObject(boxBr);
                DeleteObject(boxPen);

                SelectObject(hdc, fSub);
                SetTextColor(hdc, RGB(148, 163, 184));
                RECT lblR{44, 90, rc.right - 44, 106};
                DrawTextW(hdc, L"Windows User / Device", -1, &lblR, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

                SelectObject(hdc, fCaller);
                SetTextColor(hdc, RGB(241, 245, 249));
                RECT nameR{44, 104, rc.right - 44, 124};
                DrawTextW(hdc, c->caller.c_str(), -1, &nameR, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                SelectObject(hdc, oldF);
                DeleteObject(fTitle);
                DeleteObject(fSub);
                DeleteObject(fCaller);
                EndPaint(w, &ps);
                return 0;
            }
            if (msg == WM_DRAWITEM) {
                auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
                if (!dis) return TRUE;
                bool isAccept = (dis->CtlID == IDYES);
                bool pressed = (dis->itemState & ODS_SELECTED) != 0;
                COLORREF fill = isAccept ? (pressed ? RGB(5, 150, 105) : RGB(16, 185, 129))
                                         : (pressed ? RGB(185, 28, 28) : RGB(239, 68, 68));
                FillRect(dis->hDC, &dis->rcItem, s_cardBr);
                HBRUSH br = CreateSolidBrush(fill);
                HPEN pen = CreatePen(PS_NULL, 0, fill);
                HGDIOBJ ob = SelectObject(dis->hDC, br);
                HGDIOBJ op = SelectObject(dis->hDC, pen);
                RoundRect(dis->hDC, dis->rcItem.left, dis->rcItem.top, dis->rcItem.right, dis->rcItem.bottom, 12, 12);
                SelectObject(dis->hDC, ob);
                SelectObject(dis->hDC, op);
                DeleteObject(br);
                DeleteObject(pen);
                SetBkMode(dis->hDC, TRANSPARENT);
                SetTextColor(dis->hDC, RGB(255, 255, 255));
                HFONT fBtn = CreateFontW(-14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                         CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
                HGDIOBJ of = SelectObject(dis->hDC, fBtn);
                DrawTextW(dis->hDC, isAccept ? L"Accept" : L"Decline", -1,
                          const_cast<RECT*>(&dis->rcItem), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(dis->hDC, of);
                DeleteObject(fBtn);
                return TRUE;
            }
            if (msg == WM_TIMER && c) {
                KillTimer(w, 1);
                c->accepted = false;
                c->done = true;
                DestroyWindow(w);
                return 0;
            }
            if (msg == WM_COMMAND && c) {
                if (LOWORD(wp) == IDYES) { KillTimer(w, 1); c->accepted = true; c->done = true; DestroyWindow(w); return 0; }
                if (LOWORD(wp) == IDNO || LOWORD(wp) == IDCANCEL) { KillTimer(w, 1); c->accepted = false; c->done = true; DestroyWindow(w); return 0; }
            }
            if (msg == WM_CLOSE && c) { KillTimer(w, 1); c->done = true; DestroyWindow(w); return 0; }
            return DefWindowProcW(w, msg, wp, lp);
        };
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = s_bgBr;
        wc.lpszClassName = kCls;
        RegisterClassW(&wc);
        registered = true;
    }

    int dlgW = 390, dlgH = 212;
    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int screenH = GetSystemMetrics(SM_CYSCREEN);
    int x = (screenW - dlgW) / 2;
    int y = (screenH - dlgH) / 2;

    HWND dlg = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kCls, L"AnyMoon — Incoming Connection",
        WS_POPUP | WS_VISIBLE,
        x, y, dlgW, dlgH, nullptr, nullptr, GetModuleHandleW(nullptr), &ctx);
    if (!dlg) return false;
    {
        std::lock_guard lk(gIncomingDlgMu);
        gActiveIncomingDlgs.push_back(dlg);
    }
    BOOL dark = TRUE;
    DwmSetWindowAttribute(dlg, 20, &dark, sizeof dark);
    DWORD corner = 2;
    DwmSetWindowAttribute(dlg, 33, &corner, sizeof corner);

    int btnW = 158, btnH = 38, btnY = dlgH - 28 - btnH;
    CreateWindowExW(0, L"BUTTON", L"Accept", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                    30, btnY, btnW, btnH, dlg, reinterpret_cast<HMENU>(IDYES), GetModuleHandleW(nullptr), nullptr);
    CreateWindowExW(0, L"BUTTON", L"Decline", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                    dlgW - 30 - btnW, btnY, btnW, btnH, dlg, reinterpret_cast<HMENU>(IDNO), GetModuleHandleW(nullptr), nullptr);

    SetTimer(dlg, 1, 30000, nullptr); // Auto-decline after 30s so stale popups never pile up
    SetForegroundWindow(dlg);
    MessageBeep(MB_ICONINFORMATION);
    MSG msg{};
    while (!ctx.done && GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    {
        std::lock_guard lk(gIncomingDlgMu);
        gActiveIncomingDlgs.erase(std::remove(gActiveIncomingDlgs.begin(), gActiveIncomingDlgs.end(), dlg),
                                  gActiveIncomingDlgs.end());
    }
    return ctx.accepted;
}

std::string buildDisplaysJson(const std::vector<Display>& list) {
    auto doc = MutJsonDoc::array();
    for (const auto& d : list) {
        auto row = doc.root().pushObj();
        row.set("id", d.id)
           .set("name", i18n::toUtf8(d.name))
           .set("width", static_cast<int>(std::max<LONG>(0, d.bounds.right - d.bounds.left)))
           .set("height", static_cast<int>(std::max<LONG>(0, d.bounds.bottom - d.bounds.top)))
           .set("primary", d.primary);
    }
    return doc.dump();
}

} // namespace

std::string wanPortalBaseUrl(const std::string& rendezvousUrl) {
    std::string s = rendezvousUrl;
    if (s.rfind("wss://", 0) == 0) {
        s.replace(0, 6, "https://");
    } else if (s.rfind("ws://", 0) == 0) {
        s.replace(0, 5, "http://");
    } else {
        return defaults::defaultPortalBaseUrlUtf8();
    }
    size_t schemeEnd = s.find("://");
    size_t pathStart = (schemeEnd == std::string::npos) ? std::string::npos : s.find('/', schemeEnd + 3);
    if (pathStart != std::string::npos) {
        s.resize(pathStart);
    }
    return s;
}

WanConfig loadWanConfig() {
    WanConfig cfg;
    auto doc = settings::read();
    if (!doc.isObject()) return cfg;
    auto w = doc.root()["wan"];
    if (!w.isObject()) return cfg;

    cfg.enabled = w.boolean("enabled", true);
    if (auto u = w.str("rendezvousUrl"); !u.empty() && parseWsUrl(u).valid) cfg.rendezvousUrl = std::move(u);
    cfg.deviceId = w.str("deviceId");
    cfg.deviceSecretCommit = w.str("deviceSecretCommit");
    cfg.accessPin = w.str("accessPin");
    while (!cfg.accessPin.empty() && (cfg.accessPin.front() == ' ' || cfg.accessPin.front() == '\t' || cfg.accessPin.front() == '\r' || cfg.accessPin.front() == '\n')) cfg.accessPin.erase(cfg.accessPin.begin());
    while (!cfg.accessPin.empty() && (cfg.accessPin.back() == ' ' || cfg.accessPin.back() == '\t' || cfg.accessPin.back() == '\r' || cfg.accessPin.back() == '\n')) cfg.accessPin.pop_back();
    if (auto pm = w.str("pinMode"); pm == "keep" || pm == "custom" || pm == "rotate") cfg.pinMode = std::move(pm);
    if (auto st = w.str("stunServer"); !st.empty()) cfg.stunServer = std::move(st);
    return cfg;
}

bool saveWanConfig(const WanConfig& cfg, std::string* err) {
    return settings::update([&](MutJsonVal root) {
        auto w = root.addObj("wan");
        w.set("enabled", cfg.enabled)
         .set("rendezvousUrl", cfg.rendezvousUrl)
         .set("deviceId", cfg.deviceId)
         .set("deviceSecretCommit", cfg.deviceSecretCommit)
         .set("accessPin", cfg.accessPin)
         .set("pinMode", cfg.pinMode)
         .set("stunServer", cfg.stunServer);
    }, err);
}

WanClient::WanClient(WanConfig initial, WanCallbacks callbacks, bool testMode)
    : cb_(std::move(callbacks)), testMode_(testMode), cfg_(std::move(initial)) {
    if (cfg_.deviceSecretCommit.size() != 64 && !testMode_) {
        cfg_.deviceSecretCommit = generateSecretCommit();
    }
    if (cfg_.deviceId.empty() && !testMode_) {
        // Assign a persistent 9-digit Device ID locally so LAN ID discovery works with zero internet/server
        cfg_.deviceId = lan_id::generateLocalId();
        saveWanConfig(cfg_);
    }
    if (cfg_.accessPin.empty() && !testMode_) {
        // Generate a random 4-digit numeric Password shared across LAN & WAN
        cfg_.accessPin = generateDirectToken();
        saveWanConfig(cfg_);
    }
    if (!cfg_.deviceId.empty()) {
        char fmt[12]{};
        if (tail_rv_format_id(cfg_.deviceId.c_str(), fmt)) {
            formattedId_ = fmt;
        }
    }
}

WanClient::~WanClient() {
    stop();
}

void WanClient::start() {
    if (testMode_ || worker_.joinable()) return;
    stopping_.store(false, std::memory_order_release);
    worker_ = std::thread([this] { workerLoop(); });
}

void WanClient::stop() {
    stopping_.store(true, std::memory_order_release);
    reconnectNow_.store(true, std::memory_order_release);
    if (HINTERNET ws = static_cast<HINTERNET>(activeWs_.exchange(nullptr, std::memory_order_acq_rel))) {
        WinHttpWebSocketClose(ws, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
        WinHttpCloseHandle(ws);
    }
    if (worker_.joinable()) worker_.join();
}

WanConfig WanClient::config() const {
    std::lock_guard lock(mu_);
    return cfg_;
}

void WanClient::setState(const std::string& state, const std::string& error) {
    std::lock_guard lock(mu_);
    state_ = state;
    if (!error.empty()) lastError_ = error;
    else if (state != "error") lastError_.clear();
}

bool WanClient::applyConfig(const WanConfig& next, bool persist, bool regen, std::string* err) {
    ParsedWsUrl parsed = parseWsUrl(next.rendezvousUrl);
    if (!parsed.valid) {
        if (err) *err = "Invalid Rendezvous URL. Use wss://host:port/ws (or ws:// for LAN).";
        return false;
    }

    WanConfig updated = next;
    while (!updated.accessPin.empty() && (updated.accessPin.front() == ' ' || updated.accessPin.front() == '\t' || updated.accessPin.front() == '\r' || updated.accessPin.front() == '\n')) updated.accessPin.erase(updated.accessPin.begin());
    while (!updated.accessPin.empty() && (updated.accessPin.back() == ' ' || updated.accessPin.back() == '\t' || updated.accessPin.back() == '\r' || updated.accessPin.back() == '\n')) updated.accessPin.pop_back();
    if (updated.deviceSecretCommit.size() != 64) {
        updated.deviceSecretCommit = generateSecretCommit();
    }
    if (regen) {
        updated.deviceId.clear();
    }

    if (persist && !saveWanConfig(updated, err)) {
        return false;
    }

    bool needReconnect = regen;
    {
        std::lock_guard lock(mu_);
        if (cfg_.enabled != updated.enabled ||
            cfg_.rendezvousUrl != updated.rendezvousUrl ||
            cfg_.deviceId != updated.deviceId) {
            needReconnect = true;
        }
        cfg_ = updated;
        if (regen) {
            formattedId_.clear();
            pendingRegenerate_ = true;
        } else if (!cfg_.deviceId.empty()) {
            char fmt[12]{};
            if (tail_rv_format_id(cfg_.deviceId.c_str(), fmt)) formattedId_ = fmt;
        }
        if (needReconnect) {
            ++generation_;
            if (!cfg_.enabled) {
                state_ = "disconnected";
                lastError_.clear();
                srflx_.clear();
            }
        }
    }

    if (needReconnect) {
        reconnectNow_.store(true, std::memory_order_release);
        if (HINTERNET ws = static_cast<HINTERNET>(activeWs_.exchange(nullptr, std::memory_order_acq_rel))) {
            WinHttpWebSocketClose(ws, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
            WinHttpCloseHandle(ws);
        }
    }
    return true;
}

bool WanClient::regenerateId(std::string* err) {
    WanConfig cur = config();
    return applyConfig(cur, !testMode_, true, err);
}

void WanClient::disconnectAllSessions() {
    tunnelStopReq_.store(true, std::memory_order_release);
}

std::string WanClient::connectedCallerName() const {
    std::lock_guard lock(mu_);
    return lastCallerName_;
}

std::string WanClient::callerNameForSession(const std::string& hostKey) const {
    std::lock_guard lock(mu_);
    if (auto it = sessionCallers_.find(hostKey); it != sessionCallers_.end()) {
        return it->second;
    }
    return {};
}

void WanClient::writeStatus(MutJsonVal out, bool includePin) const {
    std::lock_guard lock(mu_);
    out.set("enabled", cfg_.enabled)
       .set("state", state_)
       .set("rendezvousUrl", cfg_.rendezvousUrl)
       .set("deviceId", cfg_.deviceId)
       .set("formattedId", formattedId_.empty() ? cfg_.deviceId : formattedId_)
       .set("srflx", srflx_)
       .set("error", lastError_)
       .set("portalUrl", wanPortalBaseUrl(cfg_.rendezvousUrl));
    if (includePin) {
        out.set("accessPin", cfg_.accessPin)
           .set("pinMode", cfg_.pinMode);
    } else {
        out.set("pinRequired", !cfg_.accessPin.empty());
    }
}

MutJsonDoc WanClient::statusDoc(bool includePin) const {
    auto doc = MutJsonDoc::object();
    writeStatus(doc.root(), includePin);
    return doc;
}

void WanClient::workerLoop() {
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    DWORD backoffMs = 1500;
    int consecutiveFails = 0;
    while (!stopping_.load(std::memory_order_acquire)) {
        WanConfig cur = config();
        if (!cur.enabled) {
            setState("disconnected");
            reconnectNow_.store(false, std::memory_order_release);
            for (int i = 0; i < 10 && !stopping_.load() && !reconnectNow_.load(); ++i) {
                Sleep(100);
            }
            backoffMs = 1500;
            consecutiveFails = 0;
            continue;
        }

        reconnectNow_.store(false, std::memory_order_release);
        if (consecutiveFails == 0) setState("connecting");
        bool hadCleanConn = runSingleConnection();
        if (stopping_.load(std::memory_order_acquire)) break;
        if (reconnectNow_.load(std::memory_order_acquire)) {
            backoffMs = 400;
            consecutiveFails = 0;
            continue;
        }
        if (hadCleanConn) {
            backoffMs = 2000;
            consecutiveFails = 0;
        } else {
            ++consecutiveFails;
            if (consecutiveFails < 3) {
                // Keep UI calm on transient reconnect blips instead of flashing errors
                setState("connecting");
            }
        }
        for (DWORD waited = 0; waited < backoffMs && !stopping_.load() && !reconnectNow_.load(); waited += 100) {
            Sleep(100);
        }
        backoffMs = std::min<DWORD>(backoffMs * 2, 15000);
    }
    if (SUCCEEDED(hrCom)) CoUninitialize();
}

bool WanClient::runSingleConnection() {
    WanConfig cfg;
    uint64_t myGen = 0;
    bool shouldRegen = false;
    {
        std::lock_guard lock(mu_);
        cfg = cfg_;
        myGen = generation_;
        shouldRegen = pendingRegenerate_;
        pendingRegenerate_ = false;
    }

    ParsedWsUrl parsed = parseWsUrl(cfg.rendezvousUrl);
    if (!parsed.valid) {
        setState("error", "Invalid Rendezvous URL");
        return false;
    }

    HINTERNET hSession = WinHttpOpen(L"AnyMoon-WAN/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        setState("error", "WinHttpOpen failed");
        return false;
    }
    WinHttpSetTimeouts(hSession, 5000, 5000, 5000, 30000);

    HINTERNET hConnect = WinHttpConnect(hSession, parsed.host.c_str(), parsed.port, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        setState("error", "Could not connect to Rendezvous server");
        return false;
    }

    DWORD reqFlags = parsed.secure ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", parsed.path.c_str(), nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, reqFlags);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        setState("error", "WinHttpOpenRequest failed");
        return false;
    }

    if (!WinHttpSetOption(hRequest, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0) ||
        !WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) ||
        !WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD errCode = GetLastError();
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        setState("error", "Rendezvous unreachable (error " + std::to_string(errCode) + ")");
        return false;
    }

    DWORD statusCode = 0, statusSize = sizeof(statusCode);
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        nullptr, &statusCode, &statusSize, nullptr);
    HINTERNET hWs = (statusCode == 101) ? WinHttpWebSocketCompleteUpgrade(hRequest, 0) : nullptr;
    WinHttpCloseHandle(hRequest);
    if (!hWs) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        setState("error", statusCode == 429 ? "Server busy, retrying…"
                        : statusCode >= 500 ? "Server temporarily unavailable"
                                            : "Reconnecting to service…");
        return false;
    }

    activeWs_.store(hWs, std::memory_order_release);
    // Use a finite 45s receive timeout (server sends heartbeat_ack every ~15s) so a
    // half-open/zombie NAT socket can never stay hung forever waiting on WinHttpWebSocketReceive.
    DWORD recvTimeoutMs = 45000;
    WinHttpSetOption(hWs, WINHTTP_OPTION_RECEIVE_TIMEOUT, &recvTimeoutMs, sizeof(recvTimeoutMs));

    struct ConnCtx {
        WanClient* self;
        HINTERNET ws;
        tail_rv_client_t rv{};
        bool connectedOk = false;
        bool regenOnce = false;
        std::mutex wsSendMu;
        std::unordered_map<std::string, std::string> pendingChallenges;
        std::unordered_map<std::string, std::string> pendingCallers;
        std::unordered_map<std::string, std::string> authedCallers;
        std::unordered_map<std::string, std::string> sessionKeys; // rvSessionId -> Host SessionMap key
        // Reverse WSS Tunnel fallback state (only active when firewall blocks UDP)
        std::mutex tunnelMu;
        std::atomic_bool tunnelRunning{false};
        std::string tunnelSessionId;
        std::string tunnelDisplayId = "display-0";
        int tunnelFps = 10;
        std::thread tunnelThread;
        struct PopupGuard {
            std::mutex mu;
            ConnCtx* ctx = nullptr;
        };
        std::shared_ptr<PopupGuard> popupGuard = std::make_shared<PopupGuard>();
    } ctx;
    ctx.popupGuard->ctx = &ctx;
    auto stopTunnel = [&ctx] {
        {
            std::lock_guard lk(ctx.popupGuard->mu);
            ctx.popupGuard->ctx = nullptr;
        }
        ctx.tunnelRunning.store(false, std::memory_order_release);
        ctx.self->tunnelActive_.store(false, std::memory_order_release);
        {
            std::lock_guard lock(ctx.self->mu_);
            ctx.self->lastCallerName_.clear();
        }
        if (ctx.tunnelThread.joinable()) ctx.tunnelThread.join();
    };
    ctx.self = this;
    ctx.ws = hWs;
    ctx.regenOnce = shouldRegen;

    tail_rv_config_t rvCfg{};
    std::snprintf(rvCfg.rendezvous_url, sizeof(rvCfg.rendezvous_url), "%s", cfg.rendezvousUrl.c_str());
    std::snprintf(rvCfg.device_id, sizeof(rvCfg.device_id), "%s", cfg.deviceId.c_str());
    std::snprintf(rvCfg.device_secret_commit, sizeof(rvCfg.device_secret_commit), "%s", cfg.deviceSecretCommit.c_str());
    std::snprintf(rvCfg.access_pin, sizeof(rvCfg.access_pin), "%s", cfg.accessPin.c_str());
    std::string hostName = cb_.hostName ? cb_.hostName() : "Windows-PC";
    std::string hostVer = cb_.hostVersion ? cb_.hostVersion() : "2.0.0";
    std::snprintf(rvCfg.host_name, sizeof(rvCfg.host_name), "%s", hostName.c_str());
    std::snprintf(rvCfg.platform, sizeof(rvCfg.platform), "windows");
    std::snprintf(rvCfg.version, sizeof(rvCfg.version), "%s", hostVer.c_str());

    tail_rv_callbacks_t rvCb{};
    rvCb.user_data = &ctx;
    rvCb.hmac_sha256_hex = &hmacSha256HexC;
    rvCb.ws_send_text = [](void* ud, const char* json, size_t len) -> int {
        auto* c = static_cast<ConnCtx*>(ud);
        std::lock_guard lock(c->wsSendMu);
        DWORD rc = WinHttpWebSocketSend(c->ws, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
                                        const_cast<char*>(json), static_cast<DWORD>(len));
        return rc == NO_ERROR ? 0 : -1;
    };
    rvCb.on_state_changed = [](void* ud, tail_rv_state_t st, const char* errMsg) {
        auto* c = static_cast<ConnCtx*>(ud);
        const char* s = (st == TAIL_RV_STATE_CONNECTED) ? "connected"
                      : (st == TAIL_RV_STATE_CONNECTING) ? "connecting"
                      : (st == TAIL_RV_STATE_ERROR) ? "error"
                      : "disconnected";
        c->self->setState(s, errMsg ? errMsg : "");
    };
    rvCb.on_registered = [](void* ud, const char* deviceId, const char* formattedId) {
        auto* c = static_cast<ConnCtx*>(ud);
        c->connectedOk = true;
        WanConfig toSave;
        {
            std::lock_guard lock(c->self->mu_);
            c->self->cfg_.deviceId = deviceId ? deviceId : "";
            c->self->formattedId_ = formattedId ? formattedId : "";
            c->self->state_ = "connected";
            c->self->lastError_.clear();
            toSave = c->self->cfg_;
        }
        if (!c->self->testMode_) saveWanConfig(toSave);
    };
    rvCb.on_incoming_connection = [](void* ud, const char* sessionId, const char* viewerMetaOrName) {
        auto* c = static_cast<ConnCtx*>(ud);
        if (!sessionId || !sessionId[0]) return;
        std::string caller = "Remote User";
        if (viewerMetaOrName && viewerMetaOrName[0]) {
            if (viewerMetaOrName[0] == '{') {
                if (auto doc = JsonDoc::parse(viewerMetaOrName); doc && doc.root().isObject()) {
                    auto nm = doc.root().str("name");
                    if (!nm.empty()) caller = std::move(nm);
                }
            } else {
                caller = viewerMetaOrName;
            }
        }
        c->pendingCallers[sessionId] = caller;
        std::string challenge = generateChallengeHex();
        c->pendingChallenges[sessionId] = challenge;
        std::string curPin;
        {
            std::lock_guard lock(c->self->mu_);
            curPin = c->self->cfg_.accessPin;
        }
        std::snprintf(c->rv.config.access_pin, sizeof(c->rv.config.access_pin), "%s", curPin.c_str());
        const bool pinReq = !curPin.empty();
        tail_rv_send_auth_challenge(&c->rv, sessionId, challenge.c_str(), pinReq);
    };
    rvCb.on_auth_response = [](void* ud, const char* sessionId, const char* hmacHex) {
        auto* c = static_cast<ConnCtx*>(ud);
        auto it = c->pendingChallenges.find(sessionId);
        if (it == c->pendingChallenges.end()) {
            tail_rv_send_auth_result(&c->rv, sessionId, false, "AUTH_FAILED", "No active challenge.", nullptr);
            return;
        }
        std::string challenge = it->second;
        c->pendingChallenges.erase(it);
        std::string callerName = "Remote User";
        if (auto cit = c->pendingCallers.find(sessionId); cit != c->pendingCallers.end()) {
            callerName = cit->second;
            c->pendingCallers.erase(cit);
        }
        {
            std::lock_guard lock(c->self->mu_);
            c->self->lastCallerName_ = callerName;
        }

        std::string curPin;
        {
            std::lock_guard lock(c->self->mu_);
            curPin = c->self->cfg_.accessPin;
        }
        std::snprintf(c->rv.config.access_pin, sizeof(c->rv.config.access_pin), "%s", curPin.c_str());
        const bool hasPin = !curPin.empty();
        const bool emptyHmac = (!hmacHex || hmacHex[0] == '\0');
        auto finishAuthAccept = [](ConnCtx* target, const std::string& sidStr) {
            WanConfig rotatedCfg;
            bool didRotate = false;
            {
                std::lock_guard lock(target->self->mu_);
                if (target->self->cfg_.pinMode == "rotate") {
                    std::string newPin = generateDirectToken();
                    if (!newPin.empty()) {
                        target->self->cfg_.accessPin = newPin;
                        std::snprintf(target->rv.config.access_pin, sizeof(target->rv.config.access_pin), "%s", newPin.c_str());
                        rotatedCfg = target->self->cfg_;
                        didRotate = true;
                    }
                }
            }
            if (didRotate && !target->self->testMode_) {
                saveWanConfig(rotatedCfg);
            }
            std::vector<Display> displays = target->self->cb_.availableDisplays
                ? target->self->cb_.availableDisplays()
                : std::vector<Display>{};
            std::string dispJson = buildDisplaysJson(displays);
            tail_rv_send_auth_result(&target->rv, sidStr.c_str(), true, nullptr, nullptr, dispJson.c_str());
        };

        c->authedCallers[sessionId] = callerName;
        if (!emptyHmac && hasPin && tail_rv_verify_pin_hmac(&c->rv, sessionId, challenge.c_str(), hmacHex)) {
            // Authenticated directly via password: dismiss any open Accept/Decline popup immediately!
            dismissAllIncomingPopups();
            finishAuthAccept(c, sessionId);
            return;
        }

        if (emptyHmac || !hasPin) {
            // CRITICAL: Run the interactive Accept/Decline dialog off the WebSocket receive thread!
            // Blocking WinHttpWebSocketReceive froze ALL incoming connections (even ones with the valid fixed PIN).
            DWORD sid = 0;
            const bool inService = ProcessIdToSessionId(GetCurrentProcessId(), &sid) && sid == 0;
            std::wstring callerW = i18n::toWide(callerName);
            std::string sidCopy(sessionId);
            auto guard = c->popupGuard;
            std::thread([guard, sidCopy, callerW, inService, finishAuthAccept]() {
                bool accepted = false;
                if (inService) {
                    std::wstring body = L"Incoming connection from: " + callerW +
                                        L"\n\nClick YES to Accept or NO to Decline.";
                    int ans = MessageBoxW(
                        nullptr, body.c_str(), L"AnyMoon — Incoming Connection",
                        MB_YESNO | MB_ICONQUESTION | MB_TOPMOST | MB_SETFOREGROUND | MB_DEFBUTTON2 | MB_SERVICE_NOTIFICATION);
                    accepted = (ans == IDYES);
                } else {
                    accepted = showIncomingConnectionDialog(callerW);
                }
                std::lock_guard lk(guard->mu);
                if (!guard->ctx) return; // WebSocket already closed
                if (accepted) {
                    finishAuthAccept(guard->ctx, sidCopy);
                } else {
                    tail_rv_send_auth_result(&guard->ctx->rv, sidCopy.c_str(), false,
                                             "AUTH_FAILED", "Connection declined by host.", nullptr);
                }
            }).detach();
            return;
        }

        tail_rv_send_auth_result(&c->rv, sessionId, false, "AUTH_FAILED", "Invalid Access PIN.", nullptr);
    };
    rvCb.on_sdp_offer = [](void* ud, const char* sessionId, const char* sdp,
                           const char* displayId, int fps, int maxBitrateMbps, int showCursor) {
        auto* c = static_cast<ConnCtx*>(ud);
        if (!c->self->cb_.createSession) {
            tail_rv_send_peer_disconnected(&c->rv, sessionId, "host_unavailable");
            return;
        }
        std::string stunHost;
        uint16_t stunPort = 0;
        if (c->rv.stun_server_count > 0) {
            stunHost = c->rv.stun_servers[0].host;
            stunPort = c->rv.stun_servers[0].port;
        } else {
            char h[128]{};
            uint16_t p = 0;
            if (tail_rv_parse_stun_url(c->self->config().stunServer.c_str(), h, sizeof(h), &p)) {
                stunHost = h;
                stunPort = p;
            }
        }
        // If the viewer is renegotiating on the same authenticated sessionId (e.g. switching monitors),
        // cleanly tear down the previous capture session first with zero re-prompt.
        if (auto oldIt = c->sessionKeys.find(sessionId); oldIt != c->sessionKeys.end()) {
            if (c->self->cb_.closeSession) c->self->cb_.closeSession(oldIt->second);
            c->sessionKeys.erase(oldIt);
        }
        std::string srflx, err, hostKey;
        std::string answer = c->self->cb_.createSession(
            displayId ? displayId : "",
            sdp ? sdp : "",
            std::clamp(fps, 30, 120),
            std::clamp(maxBitrateMbps, 1, 50),
            showCursor != 0,
            stunHost, stunPort,
            srflx, err, hostKey);
        if (answer.empty()) {
            tail_rv_send_peer_disconnected(&c->rv, sessionId, err.empty() ? "offer_rejected" : err.c_str());
            return;
        }
        c->sessionKeys[sessionId] = hostKey;
        if (auto acIt = c->authedCallers.find(sessionId); acIt != c->authedCallers.end()) {
            std::lock_guard lock(c->self->mu_);
            c->self->sessionCallers_[hostKey] = acIt->second;
        }
        if (!srflx.empty()) {
            std::lock_guard lock(c->self->mu_);
            c->self->srflx_ = srflx;
        }
        tail_rv_send_sdp_answer(&c->rv, sessionId, answer.c_str(), srflx.c_str());
    };
    rvCb.on_ice_candidate = [](void* ud, const char* sessionId, const char* candidate, const char*, int) {
        auto* c = static_cast<ConnCtx*>(ud);
        if (!candidate || !candidate[0]) return;
        auto it = c->sessionKeys.find(sessionId);
        if (it != c->sessionKeys.end() && c->self->cb_.addIceCandidate) {
            c->self->cb_.addIceCandidate(it->second, candidate);
        }
    };
    rvCb.on_peer_disconnected = [](void* ud, const char* sessionId, const char*) {
        auto* c = static_cast<ConnCtx*>(ud);
        c->authedCallers.erase(sessionId);
        auto it = c->sessionKeys.find(sessionId);
        if (it != c->sessionKeys.end()) {
            {
                std::lock_guard lock(c->self->mu_);
                c->self->sessionCallers_.erase(it->second);
            }
            if (c->self->cb_.closeSession) c->self->cb_.closeSession(it->second);
            c->sessionKeys.erase(it);
        }
        {
            std::lock_guard lk(c->tunnelMu);
            if (c->tunnelSessionId == sessionId) {
                c->tunnelRunning.store(false, std::memory_order_release);
            }
        }
        c->pendingChallenges.erase(sessionId);
    };
    rvCb.on_tunnel_start = [](void* ud, const char* sessionId, const char* displayId, int fps) {
        auto* c = static_cast<ConnCtx*>(ud);
        if (!sessionId || !sessionId[0]) return;
        // Close any failed P2P session on this sessionId first
        if (auto it = c->sessionKeys.find(sessionId); it != c->sessionKeys.end()) {
            if (c->self->cb_.closeSession) c->self->cb_.closeSession(it->second);
            c->sessionKeys.erase(it);
        }
        bool alreadyRunning = c->tunnelRunning.load(std::memory_order_acquire);
        {
            std::lock_guard lk(c->tunnelMu);
            c->tunnelSessionId = sessionId;
            c->tunnelDisplayId = (displayId && displayId[0]) ? displayId : "display-0";
            c->tunnelFps = std::clamp(fps, 3, 20);
            if (alreadyRunning) return; // Instant monitor switch inside existing tunnel thread!
        }
        if (c->tunnelThread.joinable()) c->tunnelThread.join();
        c->tunnelRunning.store(true, std::memory_order_release);
        c->self->tunnelStopReq_.store(false, std::memory_order_release);
        c->self->tunnelActive_.store(true, std::memory_order_release);
        c->tunnelThread = std::thread([c] {
            HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            std::string lastSentB64;
            int lastSentCnt = 0;
            DWORD lastClipSeq = GetClipboardSequenceNumber();
            while (c->tunnelRunning.load(std::memory_order_acquire) && !c->self->stopping_.load(std::memory_order_acquire)) {
                if (c->self->tunnelStopReq_.exchange(false, std::memory_order_acq_rel)) {
                    std::string sidStop;
                    {
                        std::lock_guard lk(c->tunnelMu);
                        sidStop = c->tunnelSessionId;
                    }
                    if (!sidStop.empty()) {
                        tail_rv_send_peer_disconnected(&c->rv, sidStop.c_str(), "host_disconnect");
                    }
                    c->tunnelRunning.store(false, std::memory_order_release);
                    break;
                }
                std::string sid, disp;
                int fps = 8;
                {
                    std::lock_guard lk(c->tunnelMu);
                    sid = c->tunnelSessionId;
                    disp = c->tunnelDisplayId;
                    fps = std::min(c->tunnelFps, 20);
                }
                // Sync host clipboard changes -> viewer over Reverse WSS Tunnel
                DWORD curClipSeq = GetClipboardSequenceNumber();
                if (curClipSeq != lastClipSeq) {
                    lastClipSeq = curClipSeq;
                    if (curClipSeq != gLastTunnelWriteClipSeq.load(std::memory_order_acquire)) {
                        std::string clipText = readTunnelClipboardUtf8();
                        if (!clipText.empty()) {
                            auto cdoc = MutJsonDoc::object();
                            cdoc.root().set("type", "tunnel_clipboard")
                                       .set("sessionId", sid)
                                       .set("text", clipText);
                            std::string cpayload = cdoc.dump();
                            std::lock_guard lock(c->wsSendMu);
                            WinHttpWebSocketSend(c->ws, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
                                                 const_cast<char*>(cpayload.data()), static_cast<DWORD>(cpayload.size()));
                        }
                    }
                }
                RECT monRect = resolveMonitorRectById(disp, &c->self->cb_);
                int w = 0, h = 0;
                std::string b64;
                if (captureMonitorJpegBase64(monRect, 1440, w, h, b64, !lastSentB64.empty()) && !b64.empty()) {
                    // Skip sending identical frames to save home modem upload bandwidth (force refresh every ~12 ticks).
                    if (b64 != lastSentB64 || lastSentCnt >= 12) {
                        lastSentB64 = b64;
                        lastSentCnt = 0;
                        std::string payload = "{\"type\":\"tunnel_frame\",\"sessionId\":\"" + sid +
                                              "\",\"w\":" + std::to_string(w) +
                                              ",\"h\":" + std::to_string(h) +
                                              ",\"data\":\"" + b64 + "\"}";
                        std::lock_guard lock(c->wsSendMu);
                        DWORD rc = WinHttpWebSocketSend(c->ws, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
                                                        const_cast<char*>(payload.data()), static_cast<DWORD>(payload.size()));
                        if (rc != NO_ERROR) {
                            c->tunnelRunning.store(false, std::memory_order_release);
                            break;
                        }
                    } else {
                        lastSentCnt++;
                    }
                }
                DWORD delayMs = static_cast<DWORD>(1000 / std::max(3, fps));
                for (DWORD waited = 0; waited < delayMs && c->tunnelRunning.load(std::memory_order_acquire); waited += 20) {
                    Sleep(20);
                }
            }
            c->self->tunnelActive_.store(false, std::memory_order_release);
            if (SUCCEEDED(coHr)) CoUninitialize();
        });
    };
    rvCb.on_tunnel_stop = [](void* ud, const char* sessionId) {
        auto* c = static_cast<ConnCtx*>(ud);
        std::lock_guard lk(c->tunnelMu);
        if (!sessionId || c->tunnelSessionId == sessionId) {
            c->tunnelRunning.store(false, std::memory_order_release);
            c->self->tunnelActive_.store(false, std::memory_order_release);
        }
    };
    rvCb.on_tunnel_input = [](void* ud, const char* sessionId, const char* rawJson, size_t) {
        auto* c = static_cast<ConnCtx*>(ud);
        if (!c->tunnelRunning.load(std::memory_order_acquire)) return;
        std::string disp;
        {
            std::lock_guard lk(c->tunnelMu);
            if (c->tunnelSessionId != sessionId) return;
            disp = c->tunnelDisplayId;
        }
        injectTunnelInput(resolveMonitorRectById(disp, &c->self->cb_), rawJson);
    };

    tail_rv_init(&ctx.rv, &rvCfg, &rvCb);

    std::atomic_bool hbStop{false};
    std::atomic<ULONGLONG> lastRxMs{GetTickCount64()};
    std::thread hbThread([&] {
        ULONGLONG lastHbSentMs = GetTickCount64();
        while (!hbStop.load(std::memory_order_acquire) && !stopping_.load(std::memory_order_acquire)) {
            Sleep(500);
            if (hbStop.load(std::memory_order_acquire) || stopping_.load(std::memory_order_acquire)) break;
            const ULONGLONG now = GetTickCount64();
            const DWORD interval = ctx.rv.heartbeat_interval_ms ? std::min<DWORD>(ctx.rv.heartbeat_interval_ms, 15000u) : 15000u;
            const ULONGLONG staleLimitMs = static_cast<ULONGLONG>(interval) * 2u + 10000u;
            // Detect silently dropped / half-open NAT sockets quickly (no heartbeat_ack or server traffic)
            if (ctx.rv.state == TAIL_RV_STATE_CONNECTED && (now - lastRxMs.load(std::memory_order_acquire)) > staleLimitMs) {
                if (activeWs_.exchange(nullptr, std::memory_order_acq_rel) == hWs) {
                    WinHttpCloseHandle(hWs);
                }
                break;
            }
            if (ctx.rv.state == TAIL_RV_STATE_CONNECTED && (now - lastHbSentMs) >= interval) {
                lastHbSentMs = now;
                std::string nat;
                {
                    std::lock_guard lock(mu_);
                    nat = srflx_.empty() ? "host" : "srflx";
                }
                if (tail_rv_send_heartbeat(&ctx.rv, nat.c_str(), static_cast<int>(ctx.sessionKeys.size())) != 0) {
                    if (activeWs_.exchange(nullptr, std::memory_order_acq_rel) == hWs) {
                        WinHttpCloseHandle(hWs);
                    }
                    break;
                }
            }
        }
    });

    std::string msgBuf;
    uint8_t chunk[8192];
    while (!stopping_.load(std::memory_order_acquire) && !reconnectNow_.load(std::memory_order_acquire)) {
        {
            std::lock_guard lock(mu_);
            if (generation_ != myGen) break;
        }
        DWORD bytesRead = 0;
        WINHTTP_WEB_SOCKET_BUFFER_TYPE bufType{};
        DWORD rc = WinHttpWebSocketReceive(hWs, chunk, sizeof(chunk), &bytesRead, &bufType);
        if (rc != NO_ERROR || bufType == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
            break;
        }
        lastRxMs.store(GetTickCount64(), std::memory_order_release);
        if (msgBuf.size() + bytesRead > 64 * 1024) {
            break;
        }
        msgBuf.append(reinterpret_cast<const char*>(chunk), bytesRead);
        if (bufType == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) {
            tail_rv_handle_text_frame(&ctx.rv, msgBuf.data(), msgBuf.size());
            msgBuf.clear();
        }
    }

    stopTunnel();
    hbStop.store(true, std::memory_order_release);
    if (hbThread.joinable()) hbThread.join();

    if (activeWs_.exchange(nullptr, std::memory_order_acq_rel) == hWs) {
        WinHttpWebSocketClose(hWs, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
        WinHttpCloseHandle(hWs);
    }
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    return ctx.connectedOk;
}

} // namespace tv
