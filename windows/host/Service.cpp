#include "Service.h"
#include "media/DesktopSync.h"
#include "Firewall.h"
#include "Tailnet.h"
#include "WinFs.h"
#include <objbase.h>
#include <sddl.h>
#include <shellapi.h>
#include <userenv.h>
#include <wtsapi32.h>
#include <cstdio>
#include <string>
#include <thread>
#include <chrono>
#include <vector>

namespace tv {
namespace {
constexpr wchar_t kServiceName[] = L"AnyMoon";
constexpr wchar_t kServiceDisplay[] = L"AnyMoon Remote Unlock Service";
constexpr wchar_t kServiceDesc[] = L"Allows AnyMoon to stream and unlock the Windows lock screen and UAC prompts.";
constexpr wchar_t kServiceDeps[] = L"Tcpip\0";
static_assert(sizeof(kServiceDeps) == 7 * sizeof(wchar_t));
constexpr wchar_t kStopEventName[] = L"Global\\AnyMoon.ServiceStop";
constexpr wchar_t kSasEventName[] = L"Global\\AnyMoon.SendSAS";
constexpr wchar_t kServiceDiagKey[] = L"SOFTWARE\\AnyMoon\\ServiceDiag";

struct ScHandle {
    SC_HANDLE h = nullptr;
    ~ScHandle() { if (h) CloseServiceHandle(h); }
    operator SC_HANDLE() const { return h; }
};

struct WinHandle {
    HANDLE h = nullptr;
    ~WinHandle() { if (h) CloseHandle(h); }
    operator HANDLE() const { return h; }
};

std::wstring selfExePath() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return fs::join(executableDirectory(), L"AnyMoon.exe");
        if (n < buf.size() - 1) {
            buf.resize(n);
            return buf;
        }
        buf.resize(buf.size() * 2);
    }
}

SERVICE_STATUS_HANDLE gStatusHandle = nullptr;
SERVICE_STATUS gStatus{};
HANDLE gServiceStop = nullptr;
HANDLE gSessionEvent = nullptr;

void reportStatus(DWORD state, DWORD exitCode = NO_ERROR, DWORD waitHint = 0) {
    gStatus.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    gStatus.dwCurrentState = state;
    gStatus.dwWin32ExitCode = exitCode;
    gStatus.dwWaitHint = waitHint;
    gStatus.dwControlsAccepted = state == SERVICE_RUNNING
        ? (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_SESSIONCHANGE)
        : 0;
    if (gStatusHandle) SetServiceStatus(gStatusHandle, &gStatus);
}

DWORD WINAPI serviceControlHandler(DWORD control, DWORD eventType, LPVOID, LPVOID) {
    switch (control) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
        reportStatus(SERVICE_STOP_PENDING, NO_ERROR, 5000);
        if (gServiceStop) SetEvent(gServiceStop);
        return NO_ERROR;
    case SERVICE_CONTROL_SESSIONCHANGE:
        if (eventType == WTS_CONSOLE_CONNECT || eventType == WTS_CONSOLE_DISCONNECT ||
            eventType == WTS_REMOTE_CONNECT || eventType == WTS_REMOTE_DISCONNECT ||
            eventType == WTS_SESSION_LOGON || eventType == WTS_SESSION_LOGOFF) {
            if (gSessionEvent) SetEvent(gSessionEvent);
        }
        return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
        return NO_ERROR;
    default:
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

void enablePrivilege(HANDLE token, const wchar_t* name) {
    LUID luid{};
    if (!LookupPrivilegeValueW(nullptr, name, &luid)) return;
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    AdjustTokenPrivileges(token, FALSE, &tp, sizeof(tp), nullptr, nullptr);
}

HANDLE launchHostInSession(DWORD sessionId) {
    WinHandle processToken;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ADJUST_PRIVILEGES, &processToken.h))
        return nullptr;
    enablePrivilege(processToken, SE_TCB_NAME);
    enablePrivilege(processToken, SE_ASSIGNPRIMARYTOKEN_NAME);
    enablePrivilege(processToken, SE_INCREASE_QUOTA_NAME);

    WinHandle dupToken;
    if (!DuplicateTokenEx(processToken, MAXIMUM_ALLOWED, nullptr, SecurityIdentification, TokenPrimary, &dupToken.h))
        return nullptr;
    if (!SetTokenInformation(dupToken, TokenSessionId, &sessionId, sizeof(sessionId)))
        return nullptr;

    std::wstring dir = executableDirectory();
    std::wstring exe = selfExePath();
    std::wstring cmd = L"\"" + exe + L"\" --host";
    wchar_t desktop[] = L"winsta0\\default";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.lpDesktop = desktop;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessAsUserW(dupToken, nullptr, cmd.data(), nullptr, nullptr, FALSE,
                              CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, nullptr, dir.c_str(), &si, &pi)) {
        return nullptr;
    }
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

void logChildExit(DWORD pid, DWORD sessionId, bool hasExitCode, DWORD exitCode, DWORD queryErr) {
    wchar_t buf[256]{};
    if (hasExitCode) {
        swprintf_s(buf, L"AnyMoon host child (pid=%lu, session=%lu) exited unexpectedly with code 0x%08lX (%lu)",
                   pid, sessionId, exitCode, exitCode);
    } else {
        swprintf_s(buf, L"AnyMoon host child (pid=%lu, session=%lu) exited unexpectedly (GetExitCodeProcess failed: %lu)",
                   pid, sessionId, queryErr);
    }
    std::wstring dbg = std::wstring(buf) + L"\n";
    OutputDebugStringW(dbg.c_str());
    if (HANDLE eventLog = RegisterEventSourceW(nullptr, kServiceName)) {
        const WORD eventType = (hasExitCode && exitCode == 0) ? EVENTLOG_WARNING_TYPE : EVENTLOG_ERROR_TYPE;
        LPCWSTR strings[1] = { buf };
        ReportEventW(eventLog, eventType, 0, 1001, nullptr, 1, 0, strings, nullptr);
        DeregisterEventSource(eventLog);
    }
    SYSTEMTIME st{};
    GetSystemTime(&st);
    wchar_t iso[32]{};
    swprintf_s(iso, L"%04u-%02u-%02uT%02u:%02u:%02uZ",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    const DWORD isoBytes = static_cast<DWORD>((wcslen(iso) + 1) * sizeof(wchar_t));
    RegSetKeyValueW(HKEY_LOCAL_MACHINE, kServiceDiagKey, L"LastChildExitAt", REG_SZ, iso, isoBytes);
    if (hasExitCode) {
        RegSetKeyValueW(HKEY_LOCAL_MACHINE, kServiceDiagKey, L"LastChildExitCode", REG_DWORD, &exitCode, sizeof(exitCode));
    } else {
        RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, kServiceDiagKey, L"LastChildExitCode");
    }
}

void stopChild(HANDLE& child, HANDLE stopEvent) {
    if (!child) return;
    if (stopEvent) SetEvent(stopEvent);
    if (WaitForSingleObject(child, 3000) == WAIT_TIMEOUT) {
        TerminateProcess(child, 0);
        WaitForSingleObject(child, 1000);
    }
    CloseHandle(child);
    child = nullptr;
    if (stopEvent) ResetEvent(stopEvent);
}

bool ensureSoftwareSasPolicy() {
    constexpr wchar_t kPolicyKey[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System";
    constexpr wchar_t kValueName[] = L"SoftwareSASGeneration";
    DWORD current = 0;
    DWORD size = sizeof(current);
    const LSTATUS st = RegGetValueW(
        HKEY_LOCAL_MACHINE, kPolicyKey, kValueName,
        RRF_RT_REG_DWORD, nullptr, &current, &size);
    if (st == ERROR_SUCCESS && size == sizeof(current)) {
        return (current & 1u) != 0;
    }
    if (st != ERROR_FILE_NOT_FOUND) {
        return false;
    }
    const DWORD desired = 1;
    return RegSetKeyValueW(
        HKEY_LOCAL_MACHINE, kPolicyKey, kValueName,
        REG_DWORD, &desired, sizeof(desired)) == ERROR_SUCCESS;
}

HANDLE createSystemOnlyEvent(const wchar_t* name) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;;GA;;;SY)", SDDL_REVISION_1, &sd, nullptr)) {
        return nullptr;
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    HANDLE h = CreateEventW(&sa, FALSE, FALSE, name);
    const DWORD err = GetLastError();
    LocalFree(sd);
    if (h && err == ERROR_ALREADY_EXISTS) {
        CloseHandle(h);
        return nullptr;
    }
    return h;
}

void invokeSendSas() {
    HMODULE mod = LoadLibraryExW(L"sas.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!mod) return;
    using SendSasFn = VOID (WINAPI*)(BOOL);
    if (auto fn = reinterpret_cast<SendSasFn>(GetProcAddress(mod, "SendSAS"))) {
        fn(FALSE);
    }
    FreeLibrary(mod);
}

DWORD pickTargetSessionId() {
    const DWORD consoleSid = WTSGetActiveConsoleSessionId();
    PWTS_SESSION_INFOW sessions = nullptr;
    DWORD count = 0;
    if (WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &sessions, &count) && sessions) {
        DWORD activeRdpSid = 0xFFFFFFFF;
        for (DWORD i = 0; i < count; ++i) {
            if (sessions[i].SessionId != 0 &&
                sessions[i].SessionId != consoleSid &&
                sessions[i].State == WTSActive) {
                activeRdpSid = sessions[i].SessionId;
                break;
            }
        }
        WTSFreeMemory(sessions);
        // When an RDP user is actively connected, host in that live RDP session;
        // the instant RDP closes (WTS_REMOTE_DISCONNECT), automatically switch back to Console!
        if (activeRdpSid != 0xFFFFFFFF) return activeRdpSid;
    }
    return consoleSid;
}

VOID WINAPI serviceMain(DWORD, LPWSTR*) {
    gStatusHandle = RegisterServiceCtrlHandlerExW(kServiceName, serviceControlHandler, nullptr);
    if (!gStatusHandle) return;
    reportStatus(SERVICE_START_PENDING, NO_ERROR, 3000);

    WinHandle stopEvt{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    WinHandle sessEvt{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    WinHandle childStopEvt{CreateEventW(nullptr, TRUE, FALSE, kStopEventName)};
    gServiceStop = stopEvt;
    gSessionEvent = sessEvt;
    if (!stopEvt || !sessEvt || !childStopEvt) {
        reportStatus(SERVICE_STOPPED, GetLastError());
        return;
    }

    reportStatus(SERVICE_RUNNING);
    ensureFirewallRules(selfExePath());
    WinHandle sasEvt{ensureSoftwareSasPolicy() ? createSystemOnlyEvent(kSasEventName) : nullptr};

    HANDLE child = nullptr;
    DWORD childSession = 0xFFFFFFFF;
    ULONGLONG lastSasMs = 0;
    while (WaitForSingleObject(stopEvt, 0) != WAIT_OBJECT_0) {
        DWORD active = pickTargetSessionId();
        if (active != 0xFFFFFFFF && (!child || active != childSession)) {
            stopChild(child, childStopEvt);
            ResetEvent(childStopEvt);
            child = launchHostInSession(active);
            childSession = child ? active : 0xFFFFFFFF;
        }
        HANDLE waits[4]{};
        DWORD count = 0;
        const DWORD stopIdx = count++;
        waits[stopIdx] = stopEvt;
        const DWORD sessIdx = count++;
        waits[sessIdx] = sessEvt;
        DWORD sasIdx = 0xFFFFFFFF;
        if (sasEvt) {
            sasIdx = count++;
            waits[sasIdx] = sasEvt;
        }
        DWORD childIdx = 0xFFFFFFFF;
        if (child) {
            childIdx = count++;
            waits[childIdx] = child;
        }
        DWORD result = WaitForMultipleObjects(count, waits, FALSE, child ? 5000 : 1000);
        if (result == WAIT_OBJECT_0 + stopIdx) break;
        if (sasIdx != 0xFFFFFFFF && result == WAIT_OBJECT_0 + sasIdx) {
            const ULONGLONG now = GetTickCount64();
            if (lastSasMs == 0 || now < lastSasMs || (now - lastSasMs) >= 500ULL) {
                lastSasMs = now == 0 ? 1ULL : now;
                invokeSendSas();
            }
            continue;
        }
        if (child && result == WAIT_OBJECT_0 + childIdx) {
            DWORD exitCode = 0;
            const bool hasExitCode = GetExitCodeProcess(child, &exitCode) != FALSE;
            const DWORD queryErr = hasExitCode ? ERROR_SUCCESS : GetLastError();
            const DWORD pid = GetProcessId(child);
            logChildExit(pid, childSession, hasExitCode, exitCode, queryErr);
            CloseHandle(child);
            child = nullptr;
            childSession = 0xFFFFFFFF;
            if (WaitForSingleObject(stopEvt, 1000) == WAIT_OBJECT_0) break;
        }
    }

    stopChild(child, childStopEvt);
    gServiceStop = nullptr;
    gSessionEvent = nullptr;
    reportStatus(SERVICE_STOPPED);
}

void stopUserHost() {
    if (HWND existing = FindWindowW(L"AnyMoonHost", nullptr)) {
        PostMessageW(existing, WM_CLOSE, 0, 0);
        for (int i = 0; i < 30 && IsWindow(existing); ++i) Sleep(100);
    }
}

bool queryServiceStatus(SC_HANDLE svc, SERVICE_STATUS_PROCESS& ssp) {
    DWORD needed = 0;
    return QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO,
                                reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &needed) != FALSE;
}

bool isServiceDisabled(SC_HANDLE svc) {
    DWORD cfgBytes = 0;
    QueryServiceConfigW(svc, nullptr, 0, &cfgBytes);
    if (cfgBytes == 0) return false;
    std::vector<BYTE> buf(cfgBytes);
    auto* cfg = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buf.data());
    if (!QueryServiceConfigW(svc, cfg, cfgBytes, &cfgBytes)) return false;
    return cfg->dwStartType == SERVICE_DISABLED;
}

bool isCancelled(const std::atomic_bool* cancel) {
    return cancel && cancel->load(std::memory_order_relaxed);
}

bool waitWhileServiceState(SC_HANDLE svc, DWORD pendingState, DWORD timeoutMs,
                           const std::atomic_bool* cancel, DWORD& stateOut) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    for (;;) {
        SERVICE_STATUS_PROCESS ssp{};
        if (!queryServiceStatus(svc, ssp)) return false;
        stateOut = ssp.dwCurrentState;
        if (stateOut != pendingState) return true;
        if (isCancelled(cancel) || GetTickCount64() >= deadline) return false;
        Sleep(100);
    }
}

bool waitForServiceRunning(SC_HANDLE svc, DWORD timeoutMs,
                           const std::atomic_bool* cancel, DWORD* lastStateOut = nullptr) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    for (;;) {
        SERVICE_STATUS_PROCESS ssp{};
        if (!queryServiceStatus(svc, ssp)) return false;
        if (lastStateOut) *lastStateOut = ssp.dwCurrentState;
        if (ssp.dwCurrentState == SERVICE_RUNNING) return true;
        if (ssp.dwCurrentState == SERVICE_STOPPED) return false;
        if (isCancelled(cancel) || GetTickCount64() >= deadline) return false;
        Sleep(100);
    }
}

struct ScopedStaCom {
    bool initialized = false;
    ScopedStaCom() {
        initialized = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
    }
    ~ScopedStaCom() {
        if (initialized) CoUninitialize();
    }
};

struct ScopedMutexLock {
    HANDLE h = nullptr;
    bool locked = false;
    ~ScopedMutexLock() {
        if (locked && h) ReleaseMutex(h);
    }
    bool acquire(HANDLE mutex, DWORD timeoutMs, const std::atomic_bool* cancel) {
        h = mutex;
        const ULONGLONG deadline = GetTickCount64() + timeoutMs;
        for (;;) {
            const DWORD wait = WaitForSingleObject(h, 100);
            if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED) {
                locked = true;
                return true;
            }
            if (wait != WAIT_TIMEOUT) return false;
            if (isCancelled(cancel) || GetTickCount64() >= deadline) return false;
        }
    }
};
} // namespace

void wakeDisplay() {
    syncInputDesktop();
    SetThreadExecutionState(ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
    SendNotifyMessageW(HWND_BROADCAST, WM_SYSCOMMAND, SC_MONITORPOWER, -1);
    INPUT nudge{};
    nudge.type = INPUT_MOUSE;
    nudge.mi.dwFlags = MOUSEEVENTF_MOVE;
    SendInput(1, &nudge, sizeof(nudge));
}

bool syncInputDesktop() {
    return syncThreadInputDesktop();
}

bool triggerRemoteSas() {
    WinHandle evt{OpenEventW(EVENT_MODIFY_STATE, FALSE, kSasEventName)};
    if (!evt) return false;
    return SetEvent(evt) != FALSE;
}

bool serviceInstalled() {
    ScHandle scm{OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)};
    if (!scm) return false;
    ScHandle svc{OpenServiceW(scm, kServiceName, SERVICE_QUERY_STATUS)};
    if (!svc) return false;
    SERVICE_STATUS_PROCESS ssp{};
    DWORD needed = 0;
    return QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &needed) != FALSE;
}

ServiceChildExit lastServiceChildExit() {
    ServiceChildExit out;
    DWORD code = 0;
    DWORD codeSize = sizeof(code);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, kServiceDiagKey, L"LastChildExitCode",
                     RRF_RT_REG_DWORD, nullptr, &code, &codeSize) == ERROR_SUCCESS &&
        codeSize == sizeof(code)) {
        out.hasExitCode = true;
        out.exitCode = code;
    }
    wchar_t atBuf[64]{};
    DWORD atBytes = sizeof(atBuf);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, kServiceDiagKey, L"LastChildExitAt",
                     RRF_RT_REG_SZ, nullptr, atBuf, &atBytes) == ERROR_SUCCESS &&
        atBuf[0]) {
        for (const wchar_t* p = atBuf; *p; ++p) {
            if (*p >= 0x20 && *p < 0x7F) out.at.push_back(static_cast<char>(*p));
        }
    }
    return out;
}

bool serviceManaged() {
    ScHandle scm{OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)};
    if (!scm) return false;
    ScHandle svc{OpenServiceW(scm, kServiceName, SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG)};
    if (!svc) {
        svc.h = OpenServiceW(scm, kServiceName, SERVICE_QUERY_STATUS);
        if (!svc) return false;
        SERVICE_STATUS_PROCESS ssp{};
        DWORD needed = 0;
        return QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &needed) != FALSE;
    }
    SERVICE_STATUS_PROCESS ssp{};
    DWORD needed = 0;
    if (!QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &needed))
        return false;
    if (ssp.dwCurrentState == SERVICE_RUNNING || ssp.dwCurrentState == SERVICE_START_PENDING ||
        ssp.dwCurrentState == SERVICE_CONTINUE_PENDING) {
        return true;
    }
    DWORD cfgBytes = 0;
    QueryServiceConfigW(svc, nullptr, 0, &cfgBytes);
    if (cfgBytes == 0) return false;
    std::vector<BYTE> buf(cfgBytes);
    auto* cfg = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buf.data());
    if (!QueryServiceConfigW(svc, cfg, cfgBytes, &cfgBytes)) return false;
    return cfg->dwStartType != SERVICE_DISABLED;
}

int installService() {
    stopUserHost();
    std::wstring exe = selfExePath();
    ensureFirewallRules(exe);
    ScHandle scm{OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE)};
    if (!scm) return 1;
    std::wstring binPath = L"\"" + exe + L"\" --service";
    ScHandle svc{OpenServiceW(scm, kServiceName, SERVICE_ALL_ACCESS)};
    if (!svc) {
        svc.h = CreateServiceW(
            scm, kServiceName, kServiceDisplay, SERVICE_ALL_ACCESS,
            SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
            binPath.c_str(), nullptr, nullptr, kServiceDeps, nullptr, nullptr);
        if (!svc) return 2;
    } else {
        ChangeServiceConfigW(svc, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                             binPath.c_str(), nullptr, nullptr, kServiceDeps, nullptr, nullptr, kServiceDisplay);
    }
    SERVICE_DESCRIPTIONW desc{const_cast<LPWSTR>(kServiceDesc)};
    ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &desc);

    SERVICE_STATUS_PROCESS ssp{};
    DWORD needed = 0;
    if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &needed) &&
        ssp.dwCurrentState == SERVICE_RUNNING) {
        return 0;
    }
    if (!StartServiceW(svc, 0, nullptr) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
        return 3;
    for (int i = 0; i < 50; ++i) {
        Sleep(100);
        if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &needed) &&
            ssp.dwCurrentState == SERVICE_RUNNING) {
            return 0;
        }
    }
    return 4;
}

int uninstallService() {
    ScHandle scm{OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)};
    if (!scm) return 1;
    ScHandle svc{OpenServiceW(scm, kServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE)};
    if (!svc) return GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST ? 0 : 2;
    SERVICE_STATUS status{};
    ControlService(svc, SERVICE_CONTROL_STOP, &status);
    for (int i = 0; i < 50; ++i) {
        SERVICE_STATUS_PROCESS ssp{};
        DWORD needed = 0;
        if (!QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &needed) ||
            ssp.dwCurrentState == SERVICE_STOPPED) {
            break;
        }
        Sleep(100);
    }
    if (!DeleteService(svc) && GetLastError() != ERROR_SERVICE_MARKED_FOR_DELETE)
        return 3;
    return 0;
}

int startService() {
    ScHandle scm{OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)};
    if (!scm) return 1;
    ScHandle svc{OpenServiceW(scm, kServiceName, SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG | SERVICE_START)};
    if (!svc) return 2;
    if (isServiceDisabled(svc)) return 5;

    SERVICE_STATUS_PROCESS ssp{};
    if (!queryServiceStatus(svc, ssp)) return 2;
    if (ssp.dwCurrentState == SERVICE_RUNNING) return 0;

    DWORD state = ssp.dwCurrentState;
    if (state == SERVICE_STOP_PENDING) {
        if (!waitWhileServiceState(svc, SERVICE_STOP_PENDING, 5000, nullptr, state)) return 6;
        if (state == SERVICE_RUNNING) return 0;
    }

    if (state != SERVICE_START_PENDING && state != SERVICE_CONTINUE_PENDING) {
        if (!StartServiceW(svc, 0, nullptr) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING) {
            return 3;
        }
    }
    return waitForServiceRunning(svc, 10000, nullptr) ? 0 : 4;
}

bool stopServiceIfRunning() {
    ScHandle scm{OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)};
    if (!scm) return false;
    ScHandle svc{OpenServiceW(scm, kServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS)};
    if (!svc) return false;
    SERVICE_STATUS_PROCESS ssp{};
    if (!queryServiceStatus(svc, ssp)) return false;
    if (ssp.dwCurrentState == SERVICE_STOPPED) return true;
    SERVICE_STATUS st{};
    if (!ControlService(svc, SERVICE_CONTROL_STOP, &st)) {
        DWORD err = GetLastError();
        if (err == ERROR_SERVICE_NOT_ACTIVE) return true;
        return false;
    }
    return true;
}

int requestStartService() {
    auto exe = selfExePath();
    if (!fs::exists(exe)) return 1;
    ScopedStaCom com;
    SHELLEXECUTEINFOW sei{sizeof(sei)};
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = exe.c_str();
    sei.lpParameters = L"--start-service";
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei)) {
        return GetLastError() == ERROR_CANCELLED ? 2 : 1;
    }
    if (sei.hProcess) {
        WinHandle proc{sei.hProcess};
        if (WaitForSingleObject(proc, 15000) != WAIT_OBJECT_0) return 3;
        DWORD exitCode = 1;
        if (!GetExitCodeProcess(proc, &exitCode) || exitCode != 0) return 1;
    }
    return 0;
}

ServiceStartResult ensureServiceRunning(bool allowElevation, const std::atomic_bool* cancel) {
    if (isCancelled(cancel)) return {ServiceStartStatus::Cancelled, ""};
    ScHandle scm{OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)};
    if (!scm) return {ServiceStartStatus::Failed, "Could not connect to the Windows Service Control Manager."};

    bool canStart = true;
    bool canQueryConfig = true;
    ScHandle svc{OpenServiceW(scm, kServiceName, SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG | SERVICE_START)};
    if (!svc) {
        canStart = false;
        svc.h = OpenServiceW(scm, kServiceName, SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG);
    }
    if (!svc) {
        canQueryConfig = false;
        svc.h = OpenServiceW(scm, kServiceName, SERVICE_QUERY_STATUS);
    }
    if (!svc) {
        if (GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST) {
            return {ServiceStartStatus::NotManaged, ""};
        }
        return {ServiceStartStatus::Failed, "Could not query the AnyMoon Service."};
    }

    SERVICE_STATUS_PROCESS ssp{};
    if (!queryServiceStatus(svc, ssp)) {
        return {ServiceStartStatus::Failed, "Could not query the AnyMoon Service status."};
    }
    if (ssp.dwCurrentState == SERVICE_RUNNING) {
        return {ServiceStartStatus::AlreadyRunning, ""};
    }
    if (canQueryConfig && isServiceDisabled(svc)) {
        return {ServiceStartStatus::NotManaged, ""};
    }

    WinHandle startGuard{CreateMutexW(nullptr, FALSE, L"Local\\AnyMoon.ServiceStart")};
    ScopedMutexLock startLock;
    if (startGuard && !startLock.acquire(startGuard, 25000, cancel)) {
        if (isCancelled(cancel)) return {ServiceStartStatus::Cancelled, ""};
        return {ServiceStartStatus::InProgress, ""};
    }

    if (!queryServiceStatus(svc, ssp)) {
        return {ServiceStartStatus::Failed, "Could not query the AnyMoon Service status."};
    }
    if (ssp.dwCurrentState == SERVICE_RUNNING) {
        return {ServiceStartStatus::AlreadyRunning, ""};
    }
    if (ssp.dwCurrentState == SERVICE_START_PENDING || ssp.dwCurrentState == SERVICE_CONTINUE_PENDING) {
        DWORD lastState = ssp.dwCurrentState;
        if (waitForServiceRunning(svc, 10000, cancel, &lastState)) {
            return {ServiceStartStatus::AlreadyRunning, ""};
        }
        if (isCancelled(cancel)) return {ServiceStartStatus::Cancelled, ""};
        if (lastState != SERVICE_STOPPED) {
            return {ServiceStartStatus::Failed, "Timed out waiting for the AnyMoon Service to start."};
        }
        ssp.dwCurrentState = SERVICE_STOPPED;
    }
    if (canQueryConfig && isServiceDisabled(svc)) {
        return {ServiceStartStatus::NotManaged, ""};
    }
    if (ssp.dwCurrentState == SERVICE_STOP_PENDING) {
        DWORD state = ssp.dwCurrentState;
        if (!waitWhileServiceState(svc, SERVICE_STOP_PENDING, 5000, cancel, state)) {
            if (isCancelled(cancel)) return {ServiceStartStatus::Cancelled, ""};
            return {ServiceStartStatus::Failed, "Timed out waiting for the AnyMoon Service to stop."};
        }
        if (state == SERVICE_RUNNING) {
            return {ServiceStartStatus::AlreadyRunning, ""};
        }
    }

    bool needElevation = !canStart;
    if (canStart) {
        if (!StartServiceW(svc, 0, nullptr)) {
            const DWORD err = GetLastError();
            if (err == ERROR_ACCESS_DENIED) {
                needElevation = true;
            } else if (err != ERROR_SERVICE_ALREADY_RUNNING) {
                return {ServiceStartStatus::Failed, "Could not start the AnyMoon Service."};
            }
        }
    }

    if (needElevation) {
        if (!allowElevation) {
            return {ServiceStartStatus::Failed, "Administrator privileges are required to start the AnyMoon Service."};
        }
        auto dir = executableDirectory();
        auto exe = selfExePath();
        if (!fs::exists(exe)) {
            return {ServiceStartStatus::Failed, "Could not locate AnyMoon.exe."};
        }
        std::wstring cmd = L"\"" + exe + L"\" --request-start-service";
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                            CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi)) {
            return {ServiceStartStatus::Failed, "Could not start the AnyMoon Service (administrator privileges required)."};
        }
        CloseHandle(pi.hThread);
        WinHandle proc{pi.hProcess};
        for (;;) {
            const DWORD wait = WaitForSingleObject(proc, 100);
            if (wait == WAIT_OBJECT_0) break;
            if (wait != WAIT_TIMEOUT) {
                return {ServiceStartStatus::Failed, "Could not start the AnyMoon Service."};
            }
            if (isCancelled(cancel)) return {ServiceStartStatus::Cancelled, ""};
        }
        DWORD exitCode = 1;
        if (!GetExitCodeProcess(proc, &exitCode)) {
            return {ServiceStartStatus::Failed, "Could not start the AnyMoon Service."};
        }
        if (exitCode == 2) {
            return {ServiceStartStatus::Cancelled, "Administrator approval was cancelled while starting the AnyMoon Service."};
        }
        if (exitCode == 3) {
            return {ServiceStartStatus::Failed, "Timed out waiting for the AnyMoon Service to start."};
        }
        if (exitCode != 0) {
            return {ServiceStartStatus::Failed, "Could not start the AnyMoon Service (administrator privileges required)."};
        }
    }

    if (!waitForServiceRunning(svc, 10000, cancel)) {
        if (isCancelled(cancel)) return {ServiceStartStatus::Cancelled, ""};
        return {ServiceStartStatus::Failed, "Timed out waiting for the AnyMoon Service to start."};
    }
    return {ServiceStartStatus::Started, ""};
}

int runService() {
    SERVICE_TABLE_ENTRYW table[] = {
        {const_cast<LPWSTR>(kServiceName), serviceMain},
        {nullptr, nullptr}
    };
    return StartServiceCtrlDispatcherW(table) ? 0 : 1;
}

int relaunchPanelInActiveSession() {
    std::wstring exe = selfExePath();
    std::wstring dir = executableDirectory();
    if (exe.empty() || !fs::exists(exe)) return 1;

    // When invoked from an installer running under LocalSystem (e.g. silent auto-update
    // launched by the AnyMoon Service/Host), launch the Panel as the real logged-in user
    // in their interactive session so HKCU theme, recents, and Chrome work natively.
    DWORD sid = pickTargetSessionId();
    HANDLE userToken = nullptr;
    if (sid != 0xFFFFFFFF && WTSQueryUserToken(sid, &userToken) && userToken) {
        WinHandle tok{userToken};
        LPVOID env = nullptr;
        CreateEnvironmentBlock(&env, tok, FALSE);
        std::wstring cmd = L"\"" + exe + L"\" --panel";
        wchar_t desktop[] = L"winsta0\\default";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.lpDesktop = desktop;
        PROCESS_INFORMATION pi{};
        BOOL ok = CreateProcessAsUserW(
            tok, nullptr, cmd.data(), nullptr, nullptr, FALSE,
            CREATE_UNICODE_ENVIRONMENT, env, dir.c_str(), &si, &pi);
        if (env) DestroyEnvironmentBlock(env);
        if (ok) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return 0;
        }
    }
    // Normal / elevated interactive user context: launch directly
    ShellExecuteW(nullptr, L"open", exe.c_str(), L"--panel", dir.c_str(), SW_SHOWNORMAL);
    return 0;
}
} // namespace tv
