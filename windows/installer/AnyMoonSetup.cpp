#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <atomic>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "comctl32.lib")

namespace {

constexpr int kPayloadResId = 201;
constexpr int kUninstallResId = 202;
constexpr wchar_t kVersion[] = L"2.0.1";
constexpr wchar_t kInstallDirFallback[] = L"C:\\Program Files\\AnyMoon";

constexpr UINT WM_SETUP_STEP = WM_APP + 10;
constexpr UINT WM_SETUP_DONE = WM_APP + 11;

constexpr int ID_PATH_EDIT = 101;
constexpr int ID_BROWSE_BTN = 102;
constexpr int ID_CHK_DESKTOP = 103;
constexpr int ID_CHK_LAUNCH = 104;
constexpr int ID_INSTALL_BTN = 105;
constexpr int ID_CANCEL_BTN = 106;
constexpr int ID_PROGRESS = 107;
constexpr int ID_UNINSTALL_BTN = 108;

enum class Stage { Ready, Installing, Done, Error };

struct SetupState {
    HWND hwnd = nullptr;
    HWND pathEdit = nullptr;
    HWND browseBtn = nullptr;
    HWND chkDesktop = nullptr;
    HWND chkLaunch = nullptr;
    HWND installBtn = nullptr;
    HWND uninstallBtn = nullptr;
    HWND cancelBtn = nullptr;
    HWND progress = nullptr;
    HFONT fTitle = nullptr;
    HFONT fSub = nullptr;
    HFONT fBody = nullptr;
    HFONT fBold = nullptr;
    HICON appIcon = nullptr;
    HBRUSH brBg = nullptr;
    HBRUSH brCard = nullptr;
    Stage stage = Stage::Ready;
    std::wstring statusText = L"Choose installation folder and options.";
    std::wstring targetDir;
    bool createDesktop = true;
    bool launchAfter = true;
    bool autoUpdateMode = false;
    bool openPanelAfter = false;
    int progressPct = 0;
    std::wstring errorMsg;
    std::atomic_bool busy{false};
};

SetupState g;

bool hasFlag(const wchar_t* cmdLine, const wchar_t* flag) {
    if (!cmdLine || !flag) return false;
    return wcsstr(cmdLine, flag) != nullptr;
}

std::wstring getDefaultInstallDir() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\AnyMoon", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        wchar_t buf[MAX_PATH]{};
        DWORD sz = sizeof(buf);
        if (RegQueryValueExW(hKey, L"InstallLocation", nullptr, nullptr, reinterpret_cast<LPBYTE>(buf), &sz) == ERROR_SUCCESS && buf[0]) {
            RegCloseKey(hKey);
            return buf;
        }
        RegCloseKey(hKey);
    }
    PWSTR pf = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &pf)) && pf) {
        std::wstring p = pf;
        CoTaskMemFree(pf);
        if (!p.empty() && p.back() != L'\\' && p.back() != L'/') p.push_back(L'\\');
        return p + L"AnyMoon";
    }
    return kInstallDirFallback;
}

std::wstring getTempDir() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetTempPathW(ARRAYSIZE(buf), buf);
    std::wstring dir = (n > 0 && n < ARRAYSIZE(buf)) ? std::wstring(buf, n) : L"C:\\Windows\\Temp\\";
    if (!dir.empty() && dir.back() != L'\\' && dir.back() != L'/') dir.push_back(L'\\');
    return dir + L"AnyMoonSetup-" + std::to_wstring(GetCurrentProcessId());
}

void createDirRecursive(const std::wstring& path) {
    if (path.empty()) return;
    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) return;
    size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos && slash > 2) {
        createDirRecursive(path.substr(0, slash));
    }
    CreateDirectoryW(path.c_str(), nullptr);
}

void deleteDirRecursive(const std::wstring& path) {
    std::wstring pattern = path + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring full = path + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                deleteDirRecursive(full);
            } else {
                SetFileAttributesW(full.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(full.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(path.c_str());
}

bool runHiddenWait(const std::wstring& exe, const std::wstring& cmdLine, DWORD timeoutMs = 60000, DWORD* outCode = nullptr) {
    std::wstring cmd = cmdLine;
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.empty() ? nullptr : exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    DWORD wait = WaitForSingleObject(pi.hProcess, timeoutMs);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    if (outCode) *outCode = code;
    return wait == WAIT_OBJECT_0;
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
        SC_HANDLE svc = OpenServiceW(scm, L"AnyMoon", SERVICE_STOP | SERVICE_QUERY_STATUS);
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

bool extractResourceToFile(int resId, const std::wstring& outPath) {
    HRSRC hr = FindResourceW(nullptr, MAKEINTRESOURCEW(resId), MAKEINTRESOURCEW(10));
    if (!hr) return false;
    HGLOBAL hg = LoadResource(nullptr, hr);
    if (!hg) return false;
    DWORD sz = SizeofResource(nullptr, hr);
    const void* ptr = LockResource(hg);
    if (!ptr || sz == 0) return false;

    HANDLE f = CreateFileW(outPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    const BYTE* p = static_cast<const BYTE*>(ptr);
    DWORD left = sz;
    while (left > 0) {
        DWORD chunk = (left > 1024 * 1024) ? (1024 * 1024) : left;
        DWORD written = 0;
        if (!WriteFile(f, p, chunk, &written, nullptr) || written == 0) {
            CloseHandle(f);
            return false;
        }
        p += written;
        left -= written;
    }
    CloseHandle(f);
    return true;
}

bool extractZip(const std::wstring& zipPath, const std::wstring& destDir) {
    createDirRecursive(destDir);
    wchar_t sysDir[MAX_PATH]{};
    GetSystemDirectoryW(sysDir, ARRAYSIZE(sysDir));
    std::wstring tarExe = std::wstring(sysDir) + L"\\tar.exe";
    std::wstring cmd = L"\"" + tarExe + L"\" -xf \"" + zipPath + L"\" -C \"" + destDir + L"\"";
    for (int attempt = 0; attempt < 3; ++attempt) {
        DWORD code = 1;
        if (runHiddenWait(tarExe, cmd, 60000, &code) && code == 0) {
            return true;
        }
        Sleep(400);
    }
    DWORD code = 1;
    std::wstring psExe = std::wstring(sysDir) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
    std::wstring psCmd = L"\"" + psExe + L"\" -NoProfile -Command \"Expand-Archive -LiteralPath '" +
                         zipPath + L"' -DestinationPath '" + destDir + L"' -Force\"";
    return runHiddenWait(psExe, psCmd, 90000, &code) && code == 0;
}

bool createShortcut(const std::wstring& lnkPath, const std::wstring& targetExe, const std::wstring& workDir) {
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                reinterpret_cast<void**>(&link))) || !link) {
        return false;
    }
    link->SetPath(targetExe.c_str());
    link->SetWorkingDirectory(workDir.c_str());
    link->SetIconLocation(targetExe.c_str(), 0);
    link->SetDescription(L"AnyMoon Remote Desktop");
    bool saved = false;
    IPersistFile* pf = nullptr;
    if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&pf))) && pf) {
        saved = SUCCEEDED(pf->Save(lnkPath.c_str(), TRUE));
        pf->Release();
    }
    link->Release();
    return saved;
}

void createAppShortcuts(const std::wstring& exePath, const std::wstring& installDir, bool desktopShortcut) {
    // Worker thread MUST initialize COM itself or CoCreateInstance(CLSID_ShellLink) fails with CO_E_NOTINITIALIZED!
    HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    PWSTR smUser = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &smUser)) && smUser) {
        createShortcut(std::wstring(smUser) + L"\\AnyMoon.lnk", exePath, installDir);
        CoTaskMemFree(smUser);
    }
    PWSTR smDir = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_CommonPrograms, 0, nullptr, &smDir)) && smDir) {
        createShortcut(std::wstring(smDir) + L"\\AnyMoon.lnk", exePath, installDir);
        CoTaskMemFree(smDir);
    }
    if (desktopShortcut) {
        bool placed = false;
        PWSTR userDesk = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &userDesk)) && userDesk) {
            placed = createShortcut(std::wstring(userDesk) + L"\\AnyMoon.lnk", exePath, installDir);
            CoTaskMemFree(userDesk);
        }
        if (!placed) {
            PWSTR pubDesk = nullptr;
            if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_PublicDesktop, 0, nullptr, &pubDesk)) && pubDesk) {
                createShortcut(std::wstring(pubDesk) + L"\\AnyMoon.lnk", exePath, installDir);
                CoTaskMemFree(pubDesk);
            }
        }
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }
    if (SUCCEEDED(coHr)) CoUninitialize();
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

void addFirewallRules(const std::wstring& exePath) {
    wchar_t sysDir[MAX_PATH]{};
    GetSystemDirectoryW(sysDir, ARRAYSIZE(sysDir));
    std::wstring netsh = std::wstring(sysDir) + L"\\netsh.exe";
    runHiddenWait(netsh, L"\"" + netsh + L"\" advfirewall firewall delete rule name=\"AnyMoon\"", 15000);
    runHiddenWait(netsh, L"\"" + netsh + L"\" advfirewall firewall add rule name=\"AnyMoon\" dir=in action=allow program=\"" +
                  exePath + L"\" enable=yes profile=any", 15000);
}

void setRegSz(HKEY root, const wchar_t* sub, const wchar_t* name, const std::wstring& val) {
    RegSetKeyValueW(root, sub, name, REG_SZ, val.c_str(), static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
}

void setRegDw(HKEY root, const wchar_t* sub, const wchar_t* name, DWORD val) {
    RegSetKeyValueW(root, sub, name, REG_DWORD, &val, sizeof(val));
}

void registerInstalledApp(const std::wstring& installDir, const std::wstring& exePath) {
    setRegSz(HKEY_LOCAL_MACHINE, L"Software\\AnyMoon", L"InstallLocation", installDir);
    setRegSz(HKEY_LOCAL_MACHINE, L"Software\\AnyMoon", L"Version", kVersion);
    setRegSz(HKEY_LOCAL_MACHINE, L"Software\\AnyMoon", L"InstallLocation", installDir);
    setRegSz(HKEY_LOCAL_MACHINE, L"Software\\AnyMoon", L"Version", kVersion);

    std::wstring uninstExe = installDir + L"\\Uninstall.exe";
    HKEY hUninst = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE,
                        L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AnyMoon",
                        0, nullptr, REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &hUninst, nullptr) == ERROR_SUCCESS) {
        auto writeSz = [&](const wchar_t* name, const std::wstring& val) {
            RegSetValueExW(hUninst, name, 0, REG_SZ,
                           reinterpret_cast<const BYTE*>(val.c_str()),
                           static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
        };
        auto writeDw = [&](const wchar_t* name, DWORD val) {
            RegSetValueExW(hUninst, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
        };
        writeSz(L"DisplayName", L"AnyMoon");
        writeSz(L"DisplayVersion", kVersion);
        writeSz(L"Publisher", L"AnyMoon");
        writeSz(L"DisplayIcon", exePath + L",0");
        writeSz(L"InstallLocation", installDir);
        writeSz(L"UninstallString", L"\"" + uninstExe + L"\"");
        writeSz(L"QuietUninstallString", L"\"" + uninstExe + L"\" /VERYSILENT");
        writeDw(L"EstimatedSize", 2560);
        writeDw(L"NoModify", 1);
        writeDw(L"NoRepair", 1);
        RegCloseKey(hUninst);
    }
}

int performUninstall(bool silent) {
    if (!silent) {
        int ans = MessageBoxW(nullptr, L"Are you sure you want to uninstall AnyMoon from this PC?",
                              L"AnyMoon Uninstall", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
        if (ans != IDYES) return 0;
    }
    std::wstring installDir = getDefaultInstallDir();
    stopServiceAndProcesses();
    removeAppShortcuts();

    // Remove firewall rule
    wchar_t sysDir[MAX_PATH]{};
    GetSystemDirectoryW(sysDir, ARRAYSIZE(sysDir));
    std::wstring netsh = std::wstring(sysDir) + L"\\netsh.exe";
    runHiddenWait(netsh, L"\"" + netsh + L"\" advfirewall firewall delete rule name=\"AnyMoon\"", 15000);

    // Clean up registry keys
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AnyMoon", KEY_WOW64_64KEY, 0);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, L"Software\\AnyMoon");
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, L"Software\\AnyMoon");

    // Schedule folder cleanup after Uninstall.exe exits
    if (installDir.size() > 3 && GetFileAttributesW(installDir.c_str()) != INVALID_FILE_ATTRIBUTES) {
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
        MessageBoxW(nullptr, L"AnyMoon has been uninstalled.", L"AnyMoon Uninstall", MB_OK | MB_ICONINFORMATION);
    }
    return 0;
}

void reportStep(HWND notifyHwnd, int pct, const wchar_t* msg) {
    if (!notifyHwnd) return;
    auto* txt = new std::wstring(msg);
    PostMessageW(notifyHwnd, WM_SETUP_STEP, WPARAM(pct), reinterpret_cast<LPARAM>(txt));
}

bool copyTreeWithRename(const std::wstring& srcDir, const std::wstring& dstDir, std::wstring& errOut) {
    createDirRecursive(dstDir);
    std::wstring pattern = srcDir + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        errOut = L"Could not read extracted files (error " + std::to_wstring(GetLastError()) + L").";
        return false;
    }
    bool ok = true;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        std::wstring src = srcDir + L"\\" + fd.cFileName;
        std::wstring dst = dstDir + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!copyTreeWithRename(src, dst, errOut)) {
                ok = false;
                break;
            }
        } else {
            bool copied = false;
            DWORD lastErr = 0;
            for (int attempt = 0; attempt < 5; ++attempt) {
                SetFileAttributesW(dst.c_str(), FILE_ATTRIBUTE_NORMAL);
                if (CopyFileW(src.c_str(), dst.c_str(), FALSE)) {
                    copied = true;
                    break;
                }
                lastErr = GetLastError();
                // If target exe/dll is locked, rename it aside (Windows always allows renaming a running image!)
                std::wstring bak = dst + L".old";
                DeleteFileW(bak.c_str());
                if (MoveFileExW(dst.c_str(), bak.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                    MoveFileExW(bak.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
                    if (CopyFileW(src.c_str(), dst.c_str(), FALSE)) {
                        copied = true;
                        break;
                    }
                    lastErr = GetLastError();
                }
                Sleep(250);
            }
            if (!copied) {
                errOut = L"Could not write " + std::wstring(fd.cFileName) +
                         L" (Win32 error " + std::to_wstring(lastErr) + L").";
                ok = false;
                break;
            }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

bool performInstall(const std::wstring& installDir, bool desktopShortcut, HWND notifyHwnd, std::wstring& errOut) {
    const std::wstring exePath = installDir + L"\\AnyMoon.exe";
    const std::wstring tempDir = getTempDir();
    const std::wstring zipPath = tempDir + L"\\payload.zip";

    reportStep(notifyHwnd, 15, L"Preparing installer payload…");
    createDirRecursive(tempDir);
    if (!extractResourceToFile(kPayloadResId, zipPath)) {
        deleteDirRecursive(tempDir);
        errOut = L"Failed to read embedded installer payload.";
        return false;
    }

    reportStep(notifyHwnd, 35, L"Stopping existing AnyMoon instance…");
    stopServiceAndProcesses();
    createDirRecursive(installDir);

    reportStep(notifyHwnd, 50, L"Extracting AnyMoon files…");
    const std::wstring stageDir = tempDir + L"\\stage";
    if (!extractZip(zipPath, stageDir)) {
        deleteDirRecursive(tempDir);
        errOut = L"Failed to unpack payload archive to temporary folder.";
        return false;
    }

    reportStep(notifyHwnd, 68, L"Installing AnyMoon files…");
    if (!copyTreeWithRename(stageDir, installDir, errOut)) {
        deleteDirRecursive(tempDir);
        return false;
    }

    reportStep(notifyHwnd, 82, L"Configuring Windows Firewall & shortcuts…");
    deleteDirRecursive(tempDir);
    // Extract dedicated standalone Uninstall.exe directly into the install folder
    extractResourceToFile(kUninstallResId, installDir + L"\\Uninstall.exe");
    addFirewallRules(exePath);
    createAppShortcuts(exePath, installDir, desktopShortcut);

    reportStep(notifyHwnd, 95, L"Registering AnyMoon…");
    registerInstalledApp(installDir, exePath);
    Sleep(180);

    reportStep(notifyHwnd, 100, L"AnyMoon installed successfully!");
    return true;
}

std::wstring pickFolder(HWND owner, const std::wstring& initial) {
    std::wstring chosen;
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_IFileOpenDialog, reinterpret_cast<void**>(&dlg))) && dlg) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        dlg->SetTitle(L"Select AnyMoon Installation Folder");
        if (!initial.empty()) {
            IShellItem* initItem = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(initial.c_str(), nullptr, IID_IShellItem,
                                                      reinterpret_cast<void**>(&initItem))) && initItem) {
                dlg->SetFolder(initItem);
                initItem->Release();
            }
        }
        if (SUCCEEDED(dlg->Show(owner))) {
            IShellItem* res = nullptr;
            if (SUCCEEDED(dlg->GetResult(&res)) && res) {
                PWSTR path = nullptr;
                if (SUCCEEDED(res->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                    chosen = path;
                    CoTaskMemFree(path);
                }
                res->Release();
            }
        }
        dlg->Release();
    }
    if (!chosen.empty()) {
        size_t sl = chosen.find_last_of(L"\\/");
        std::wstring leaf = (sl == std::wstring::npos) ? chosen : chosen.substr(sl + 1);
        if (_wcsicmp(leaf.c_str(), L"AnyMoon") != 0) {
            if (!chosen.empty() && chosen.back() != L'\\' && chosen.back() != L'/') chosen.push_back(L'\\');
            chosen += L"AnyMoon";
        }
    }
    return chosen;
}

void updateUiVisibility() {
    bool isReady = (g.stage == Stage::Ready);
    bool isInst = (g.stage == Stage::Installing);
    bool isDone = (g.stage == Stage::Done || g.stage == Stage::Error);

    ShowWindow(g.pathEdit, isReady ? SW_SHOW : SW_HIDE);
    ShowWindow(g.browseBtn, isReady ? SW_SHOW : SW_HIDE);
    ShowWindow(g.chkDesktop, isReady ? SW_SHOW : SW_HIDE);
    ShowWindow(g.chkLaunch, isReady ? SW_SHOW : SW_HIDE);
    ShowWindow(g.progress, isInst ? SW_SHOW : SW_HIDE);

    if (isReady) {
        SetWindowTextW(g.installBtn, L"Install");
        EnableWindow(g.installBtn, TRUE);
        ShowWindow(g.installBtn, SW_SHOW);
        EnableWindow(g.cancelBtn, TRUE);
        ShowWindow(g.cancelBtn, SW_SHOW);
        if (g.uninstallBtn) {
            std::wstring existingExe = getDefaultInstallDir() + L"\\AnyMoon.exe";
            ShowWindow(g.uninstallBtn, GetFileAttributesW(existingExe.c_str()) != INVALID_FILE_ATTRIBUTES ? SW_SHOW : SW_HIDE);
        }
    } else if (isInst) {
        ShowWindow(g.installBtn, SW_HIDE);
        if (g.uninstallBtn) ShowWindow(g.uninstallBtn, SW_HIDE);
        EnableWindow(g.cancelBtn, FALSE);
        ShowWindow(g.cancelBtn, SW_SHOW);
    } else if (isDone) {
        SetWindowTextW(g.installBtn, g.stage == Stage::Done ? L"Finish" : L"Close");
        EnableWindow(g.installBtn, TRUE);
        ShowWindow(g.installBtn, SW_SHOW);
        if (g.uninstallBtn) ShowWindow(g.uninstallBtn, SW_HIDE);
        ShowWindow(g.cancelBtn, SW_HIDE);
    }
    InvalidateRect(g.hwnd, nullptr, TRUE);
}

void startInstallFlow() {
    if (g.busy.load()) return;
    wchar_t buf[MAX_PATH]{};
    GetWindowTextW(g.pathEdit, buf, ARRAYSIZE(buf));
    std::wstring dir = buf;
    while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/' || dir.back() == L' ')) dir.pop_back();
    if (dir.size() < 3) {
        MessageBoxW(g.hwnd, L"Please choose a valid installation folder.", L"AnyMoon Setup", MB_ICONWARNING);
        return;
    }
    g.targetDir = dir;
    g.createDesktop = (SendMessageW(g.chkDesktop, BM_GETCHECK, 0, 0) == BST_CHECKED);
    g.launchAfter = (SendMessageW(g.chkLaunch, BM_GETCHECK, 0, 0) == BST_CHECKED);

    g.stage = Stage::Installing;
    g.progressPct = 5;
    g.statusText = L"Starting installation…";
    SendMessageW(g.progress, PBM_SETPOS, 5, 0);
    g.busy.store(true);
    updateUiVisibility();

    HWND hwnd = g.hwnd;
    std::wstring target = g.targetDir;
    bool desk = g.createDesktop;
    std::thread([hwnd, target, desk] {
        std::wstring err;
        bool ok = performInstall(target, desk, hwnd, err);
        auto* errPtr = new std::wstring(err);
        PostMessageW(hwnd, WM_SETUP_DONE, ok ? 1 : 0, reinterpret_cast<LPARAM>(errPtr));
    }).detach();
}

void paintSetup(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc{};
    GetClientRect(hwnd, &rc);

    FillRect(hdc, &rc, g.brBg);

    // Subtle top Indigo accent strip
    RECT bar{0, 0, rc.right, 4};
    HBRUSH brAccent = CreateSolidBrush(RGB(79, 70, 229));
    FillRect(hdc, &bar, brAccent);
    DeleteObject(brAccent);

    // Card background
    RECT card{22, 86, rc.right - 22, 246};
    HPEN penLine = CreatePen(PS_SOLID, 1, RGB(226, 232, 240));
    HGDIOBJ oldPen = SelectObject(hdc, penLine);
    HGDIOBJ oldBr = SelectObject(hdc, g.brCard);
    RoundRect(hdc, card.left, card.top, card.right, card.bottom, 14, 14);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(penLine);

    SetBkMode(hdc, TRANSPARENT);

    // Header icon + Title
    if (g.appIcon) DrawIconEx(hdc, 24, 24, g.appIcon, 44, 44, 0, nullptr, DI_NORMAL);
    SelectObject(hdc, g.fTitle);
    SetTextColor(hdc, RGB(15, 23, 42));
    RECT tRc{80, 24, rc.right - 24, 52};
    DrawTextW(hdc, L"AnyMoon Setup", -1, &tRc, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

    SelectObject(hdc, g.fSub);
    SetTextColor(hdc, RGB(100, 116, 139));
    RECT sRc{80, 50, rc.right - 24, 70};
    DrawTextW(hdc, L"Version 2.0.1  •  Direct P2P Remote Desktop", -1, &sRc, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

    if (g.stage == Stage::Ready) {
        SelectObject(hdc, g.fBold);
        SetTextColor(hdc, RGB(30, 41, 59));
        RECT lRc{40, 102, rc.right - 40, 122};
        DrawTextW(hdc, L"Install Location", -1, &lRc, DT_SINGLELINE | DT_LEFT | DT_VCENTER);
    } else if (g.stage == Stage::Installing) {
        SelectObject(hdc, g.fBold);
        SetTextColor(hdc, RGB(30, 41, 59));
        RECT mRc{40, 116, rc.right - 40, 142};
        DrawTextW(hdc, g.autoUpdateMode ? L"Updating AnyMoon to v2.0.1…" : L"Installing AnyMoon…", -1, &mRc, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

        SelectObject(hdc, g.fBody);
        SetTextColor(hdc, RGB(100, 116, 139));
        RECT stRc{40, 144, rc.right - 100, 166};
        DrawTextW(hdc, g.statusText.c_str(), -1, &stRc, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

        wchar_t pctBuf[16]{};
        swprintf_s(pctBuf, L"%d%%", g.progressPct);
        SelectObject(hdc, g.fBold);
        SetTextColor(hdc, RGB(79, 70, 229));
        RECT pRc{rc.right - 100, 144, rc.right - 40, 166};
        DrawTextW(hdc, pctBuf, -1, &pRc, DT_SINGLELINE | DT_RIGHT | DT_VCENTER);
    } else if (g.stage == Stage::Done) {
        SelectObject(hdc, g.fBold);
        SetTextColor(hdc, RGB(16, 185, 129));
        RECT dRc{40, 120, rc.right - 40, 148};
        DrawTextW(hdc, L"✓  AnyMoon is installed successfully!", -1, &dRc, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

        SelectObject(hdc, g.fBody);
        SetTextColor(hdc, RGB(71, 85, 105));
        std::wstring info = L"Installed to:\n" + g.targetDir + L"\n\nClick Finish to start using AnyMoon.";
        RECT iRc{40, 156, rc.right - 40, 232};
        DrawTextW(hdc, info.c_str(), -1, &iRc, DT_LEFT | DT_WORDBREAK);
    } else if (g.stage == Stage::Error) {
        SelectObject(hdc, g.fBold);
        SetTextColor(hdc, RGB(239, 68, 68));
        RECT dRc{40, 120, rc.right - 40, 148};
        DrawTextW(hdc, L"Installation Failed", -1, &dRc, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

        SelectObject(hdc, g.fBody);
        SetTextColor(hdc, RGB(71, 85, 105));
        RECT iRc{40, 156, rc.right - 40, 232};
        DrawTextW(hdc, g.errorMsg.c_str(), -1, &iRc, DT_LEFT | DT_WORDBREAK);
    }

    EndPaint(hwnd, &ps);
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g.hwnd = hwnd;
        g.brBg = CreateSolidBrush(RGB(244, 246, 251));
        g.brCard = CreateSolidBrush(RGB(255, 255, 255));
        g.appIcon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, 44, 44, LR_DEFAULTCOLOR));
        g.fTitle = CreateFontW(-20, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        g.fSub = CreateFontW(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        g.fBody = CreateFontW(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        g.fBold = CreateFontW(-13, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");

        std::wstring defDir = getDefaultInstallDir();
        g.pathEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", defDir.c_str(),
                                     WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                     40, 128, 306, 28, hwnd, reinterpret_cast<HMENU>(ID_PATH_EDIT), nullptr, nullptr);
        SendMessageW(g.pathEdit, WM_SETFONT, reinterpret_cast<WPARAM>(g.fBody), TRUE);

        g.browseBtn = CreateWindowExW(0, L"BUTTON", L"Browse…",
                                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                      354, 127, 84, 30, hwnd, reinterpret_cast<HMENU>(ID_BROWSE_BTN), nullptr, nullptr);
        SendMessageW(g.browseBtn, WM_SETFONT, reinterpret_cast<WPARAM>(g.fBody), TRUE);

        g.chkDesktop = CreateWindowExW(0, L"BUTTON", L"Create Desktop shortcut",
                                       WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                       40, 174, 300, 24, hwnd, reinterpret_cast<HMENU>(ID_CHK_DESKTOP), nullptr, nullptr);
        SendMessageW(g.chkDesktop, WM_SETFONT, reinterpret_cast<WPARAM>(g.fBody), TRUE);
        SendMessageW(g.chkDesktop, BM_SETCHECK, BST_CHECKED, 0);

        g.chkLaunch = CreateWindowExW(0, L"BUTTON", L"Launch AnyMoon after installation",
                                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                      40, 202, 300, 24, hwnd, reinterpret_cast<HMENU>(ID_CHK_LAUNCH), nullptr, nullptr);
        SendMessageW(g.chkLaunch, WM_SETFONT, reinterpret_cast<WPARAM>(g.fBody), TRUE);
        SendMessageW(g.chkLaunch, BM_SETCHECK, BST_CHECKED, 0);

        g.progress = CreateWindowExW(0, PROGRESS_CLASSW, nullptr,
                                     WS_CHILD | PBS_SMOOTH,
                                     40, 178, 398, 16, hwnd, reinterpret_cast<HMENU>(ID_PROGRESS), nullptr, nullptr);
        SendMessageW(g.progress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
        SendMessageW(g.progress, PBM_SETBARCOLOR, 0, RGB(79, 70, 229));

        g.uninstallBtn = CreateWindowExW(0, L"BUTTON", L"Uninstall",
                                         WS_CHILD | BS_PUSHBUTTON,
                                         22, 266, 92, 34, hwnd, reinterpret_cast<HMENU>(ID_UNINSTALL_BTN), nullptr, nullptr);
        SendMessageW(g.uninstallBtn, WM_SETFONT, reinterpret_cast<WPARAM>(g.fBody), TRUE);
        {
            std::wstring existingExe = defDir + L"\\AnyMoon.exe";
            if (GetFileAttributesW(existingExe.c_str()) != INVALID_FILE_ATTRIBUTES) {
                ShowWindow(g.uninstallBtn, SW_SHOW);
            }
        }

        g.cancelBtn = CreateWindowExW(0, L"BUTTON", L"Cancel",
                                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                      262, 266, 86, 34, hwnd, reinterpret_cast<HMENU>(ID_CANCEL_BTN), nullptr, nullptr);
        SendMessageW(g.cancelBtn, WM_SETFONT, reinterpret_cast<WPARAM>(g.fBody), TRUE);

        g.installBtn = CreateWindowExW(0, L"BUTTON", L"Install",
                                       WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                                       358, 266, 100, 34, hwnd, reinterpret_cast<HMENU>(ID_INSTALL_BTN), nullptr, nullptr);
        SendMessageW(g.installBtn, WM_SETFONT, reinterpret_cast<WPARAM>(g.fBold), TRUE);

        if (g.autoUpdateMode) {
            g.stage = Stage::Installing;
            g.targetDir = defDir;
            g.createDesktop = true;
            g.launchAfter = true;
            g.progressPct = 5;
            g.statusText = L"Closing running AnyMoon…";
            SendMessageW(g.progress, PBM_SETPOS, 5, 0);
            g.busy.store(true);
            updateUiVisibility();
            std::thread([hwnd, defDir] {
                std::wstring err;
                bool ok = performInstall(defDir, true, hwnd, err);
                auto* errPtr = new std::wstring(err);
                PostMessageW(hwnd, WM_SETUP_DONE, ok ? 1 : 0, reinterpret_cast<LPARAM>(errPtr));
            }).detach();
        }
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetBkColor(hdc, RGB(255, 255, 255));
        SetTextColor(hdc, RGB(30, 41, 59));
        return reinterpret_cast<LRESULT>(g.brCard);
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == ID_BROWSE_BTN) {
            wchar_t cur[MAX_PATH]{};
            GetWindowTextW(g.pathEdit, cur, ARRAYSIZE(cur));
            std::wstring picked = pickFolder(hwnd, cur);
            if (!picked.empty()) SetWindowTextW(g.pathEdit, picked.c_str());
        } else if (id == ID_INSTALL_BTN) {
            if (g.stage == Stage::Ready) {
                startInstallFlow();
            } else {
                if (g.stage == Stage::Done && g.launchAfter) {
                    std::wstring exe = g.targetDir + L"\\AnyMoon.exe";
                    if (GetFileAttributesW(exe.c_str()) != INVALID_FILE_ATTRIBUTES) {
                        ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, g.targetDir.c_str(), SW_SHOWNORMAL);
                    }
                }
                DestroyWindow(hwnd);
            }
        } else if (id == ID_UNINSTALL_BTN) {
            if (!g.busy.load()) {
                if (performUninstall(false) == 0) {
                    DestroyWindow(hwnd);
                }
            }
        } else if (id == ID_CANCEL_BTN) {
            if (!g.busy.load()) DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_SETUP_STEP: {
        std::wstring* txt = reinterpret_cast<std::wstring*>(lp);
        g.progressPct = int(wp);
        if (txt) {
            g.statusText = *txt;
            delete txt;
        }
        SendMessageW(g.progress, PBM_SETPOS, g.progressPct, 0);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_SETUP_DONE: {
        g.busy.store(false);
        std::wstring* err = reinterpret_cast<std::wstring*>(lp);
        bool ok = (wp != 0);
        if (ok) {
            if (g.autoUpdateMode) {
                std::wstring exe = g.targetDir + L"\\AnyMoon.exe";
                if (GetFileAttributesW(exe.c_str()) != INVALID_FILE_ATTRIBUTES) {
                    ShellExecuteW(nullptr, L"open", exe.c_str(),
                                  g.openPanelAfter ? nullptr : L"--tray",
                                  g.targetDir.c_str(), SW_SHOWNORMAL);
                }
                delete err;
                DestroyWindow(hwnd);
                return 0;
            }
            g.stage = Stage::Done;
        } else {
            g.stage = Stage::Error;
            g.errorMsg = err ? *err : L"Unknown installation error.";
        }
        delete err;
        updateUiVisibility();
        return 0;
    }
    case WM_PAINT:
        paintSetup(hwnd);
        return 0;
    case WM_CLOSE:
        if (g.busy.load()) return 0;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (g.fTitle) DeleteObject(g.fTitle);
        if (g.fSub) DeleteObject(g.fSub);
        if (g.fBody) DeleteObject(g.fBody);
        if (g.fBold) DeleteObject(g.fBold);
        if (g.brBg) DeleteObject(g.brBg);
        if (g.brCard) DeleteObject(g.brCard);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR cmdLine, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool silent = hasFlag(cmdLine, L"/VERYSILENT") || hasFlag(cmdLine, L"/SILENT") || hasFlag(cmdLine, L"--silent");
    const bool openPanel = hasFlag(cmdLine, L"--open-panel");
    if (hasFlag(cmdLine, L"--uninstall")) {
        int rc = performUninstall(silent);
        CoUninitialize();
        return rc;
    }
    if (silent) {
        g.autoUpdateMode = true;
        g.openPanelAfter = openPanel;
    }

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = wndProc;
    wc.hInstance = hInst;
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"AnyMoon.SetupWizard";
    RegisterClassExW(&wc);

    const int winW = 496, winH = 352;
    const int sx = (GetSystemMetrics(SM_CXSCREEN) - winW) / 2;
    const int sy = (GetSystemMetrics(SM_CYSCREEN) - winH) / 2;
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"AnyMoon Setup",
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                sx, sy, winW, winH, nullptr, nullptr, hInst, nullptr);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    CoUninitialize();
    return 0;
}
