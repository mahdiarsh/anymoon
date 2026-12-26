#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <string>

namespace {

bool hasFlag(const wchar_t* cmdLine, const wchar_t* flag) {
    return cmdLine && flag && wcsstr(cmdLine, flag) != nullptr;
}

std::wstring selfDir() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, buf, ARRAYSIZE(buf));
    if (n == 0 || n >= ARRAYSIZE(buf)) return L"C:\\Program Files\\AnyMoon";
    std::wstring s(buf, n);
    size_t sl = s.find_last_of(L"\\/");
    return (sl == std::wstring::npos) ? s : s.substr(0, sl);
}

void stopServiceAndProcesses() {
    if (HWND hostWnd = FindWindowW(L"AnyMoonHost", nullptr)) {
        PostMessageW(hostWnd, WM_CLOSE, 0, 0);
    }
    if (HWND panelWnd = FindWindowW(L"AnyMoon.NativePanel", nullptr)) {
        PostMessageW(panelWnd, WM_CLOSE, 0, 0);
    }
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (scm) {
        SC_HANDLE svc = OpenServiceW(scm, L"AnyMoon", SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
        if (svc) {
            SERVICE_STATUS st{};
            ControlService(svc, SERVICE_CONTROL_STOP, &st);
            for (int i = 0; i < 30; ++i) {
                SERVICE_STATUS_PROCESS ssp{};
                DWORD needed = 0;
                if (!QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &needed) ||
                    ssp.dwCurrentState == SERVICE_STOPPED) {
                    break;
                }
                Sleep(150);
            }
            DeleteService(svc);
            CloseServiceHandle(svc);
        }
        CloseServiceHandle(scm);
    }
    DWORD selfPid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                if (pe.th32ProcessID == selfPid) continue;
                if (_wcsicmp(pe.szExeFile, L"AnyMoon.exe") == 0 ||
                    _wcsicmp(pe.szExeFile, L"AnyMoon.exe") == 0 ||
                    _wcsicmp(pe.szExeFile, L"AnyMoon.Panel.exe") == 0) {
                    if (HANDLE p = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID)) {
                        TerminateProcess(p, 0);
                        WaitForSingleObject(p, 3000);
                        CloseHandle(p);
                    }
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }
    Sleep(250);
}

void removeAppShortcuts() {
    auto delIn = [](const KNOWNFOLDERID& id) {
        PWSTR dir = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &dir)) && dir) {
            DeleteFileW((std::wstring(dir) + L"\\AnyMoon.lnk").c_str());
            CoTaskMemFree(dir);
        }
    };
    delIn(FOLDERID_Desktop);
    delIn(FOLDERID_PublicDesktop);
    delIn(FOLDERID_Programs);
    delIn(FOLDERID_CommonPrograms);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

void removeFirewallRule() {
    wchar_t sysDir[MAX_PATH]{};
    GetSystemDirectoryW(sysDir, ARRAYSIZE(sysDir));
    std::wstring netsh = std::wstring(sysDir) + L"\\netsh.exe";
    std::wstring cmd = L"\"" + netsh + L"\" advfirewall firewall delete rule name=\"AnyMoon\"";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(netsh.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        WaitForSingleObject(pi.hProcess, 10000);
        CloseHandle(pi.hProcess);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR cmdLine, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool silent = hasFlag(cmdLine, L"/VERYSILENT") || hasFlag(cmdLine, L"/SILENT") || hasFlag(cmdLine, L"--silent");
    if (!silent) {
        int ans = MessageBoxW(nullptr,
                              L"Are you sure you want to uninstall AnyMoon from this PC?",
                              L"AnyMoon Uninstall",
                              MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
        if (ans != IDYES) {
            CoUninitialize();
            return 0;
        }
    }

    std::wstring installDir = selfDir();
    stopServiceAndProcesses();
    removeAppShortcuts();
    removeFirewallRule();

    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AnyMoon", KEY_WOW64_64KEY, 0);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, L"Software\\AnyMoon");
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, L"Software\\AnyMoon");

    // Schedule removal of installDir (including this Uninstall.exe) right after process exit
    if (installDir.size() > 3 && GetFileAttributesW(installDir.c_str()) != INVALID_FILE_ATTRIBUTES) {
        wchar_t sysDir[MAX_PATH]{};
        GetSystemDirectoryW(sysDir, ARRAYSIZE(sysDir));
        std::wstring cmdExe = std::wstring(sysDir) + L"\\cmd.exe";
        std::wstring delCmd = L"\"" + cmdExe + L"\" /c ping -n 2 127.0.0.1 >nul & rmdir /s /q \"" + installDir + L"\"";
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(cmdExe.c_str(), delCmd.data(), nullptr, nullptr, FALSE,
                           CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr, sysDir, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }

    if (!silent) {
        MessageBoxW(nullptr, L"AnyMoon has been completely uninstalled.", L"AnyMoon Uninstall", MB_OK | MB_ICONINFORMATION);
    }
    CoUninitialize();
    return 0;
}
