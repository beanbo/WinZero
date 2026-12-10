// WinZero zero-admin per-user self-extracting installer (FastMD pattern).
// Installs to %LOCALAPPDATA%\Programs\<AppName>, creates Start Menu shortcut + HKCU Uninstall entry.
// No MSI, no MSIX (avoids 1.3-2.4x AppData virtualization overhead), no administrator privileges required.
//
// Usage:
//   <App>-Setup.exe                interactive install
//   <App>-Setup.exe /S             silent install (used by winzero::updater)
//   <App>-Setup.exe /uninstall     interactive uninstall
//   <App>-Setup.exe /uninstall /S  silent uninstall

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <string>

#include "wz_setup_payload.h"

namespace {

bool g_silent = false;
bool g_moved = false;

std::wstring KnownDir(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) out = p;
    if (p) CoTaskMemFree(p);
    return out;
}

std::wstring InstallDir() {
    std::wstring local = KnownDir(FOLDERID_LocalAppData);
    return local.empty() ? L"" : local + L"\\Programs\\" WZ_SETUP_APP_NAME;
}

std::wstring ShortcutPath() {
    std::wstring menu = KnownDir(FOLDERID_Programs);
    return menu.empty() ? L"" : menu + L"\\" WZ_SETUP_APP_NAME L".lnk";
}

std::wstring UninstallKey() {
    return L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\" WZ_SETUP_APP_NAME;
}

void Say(const wchar_t* title, const wchar_t* text, bool error = false) {
    if (g_silent) return;
    MessageBoxW(nullptr, text, title, MB_OK | (error ? MB_ICONERROR : MB_ICONINFORMATION));
}

bool AskInstall(const std::wstring& dir) {
    if (g_silent) return true;
    TASKDIALOGCONFIG c{sizeof(c)};
    std::wstring content = L"Install location:\n" + dir +
                           L"\n\nNo administrator rights required (per-user installation).";
    std::wstring title = WZ_SETUP_APP_NAME L" Setup";
    std::wstring header = L"Install " WZ_SETUP_APP_NAME L" " WZ_SETUP_VERSION_W L"?";
    c.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    c.pszWindowTitle = title.c_str();
    c.pszMainIcon = TD_INFORMATION_ICON;
    c.pszMainInstruction = header.c_str();
    c.pszContent = content.c_str();
    c.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW;
    TASKDIALOG_BUTTON buttons[] = {{IDOK, L"Install"}};
    c.pButtons = buttons;
    c.cButtons = 1;
    int pressed = 0;
    if (FAILED(TaskDialogIndirect(&c, &pressed, nullptr, nullptr))) {
        return MessageBoxW(nullptr, content.c_str(), title.c_str(), MB_OKCANCEL | MB_ICONQUESTION) == IDOK;
    }
    return pressed == IDOK;
}

bool WriteResourceFile(int id, const std::wstring& path) {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!res) return false;
    HGLOBAL h = LoadResource(nullptr, res);
    const void* data = h ? LockResource(h) : nullptr;
    DWORD size = SizeofResource(nullptr, res);
    if (!data || !size) return false;

    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        std::wstring old = path + L".old";
        DeleteFileW(old.c_str());
        if (!DeleteFileW(path.c_str())) {
            MoveFileExW(path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    bool ok = WriteFile(f, data, size, &wrote, nullptr) && wrote == size;
    CloseHandle(f);
    return ok;
}

bool MakeShortcut(const std::wstring& target, const std::wstring& link) {
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl)))) return false;
    sl->SetPath(target.c_str());
    sl->SetDescription(WZ_SETUP_DESCRIPTION_W);
    sl->SetIconLocation(target.c_str(), 0);
    std::wstring dir = target.substr(0, target.find_last_of(L'\\'));
    sl->SetWorkingDirectory(dir.c_str());
    IPersistFile* pf = nullptr;
    bool ok = false;
    if (SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&pf)))) {
        ok = SUCCEEDED(pf->Save(link.c_str(), TRUE));
        pf->Release();
    }
    sl->Release();
    return ok;
}

void SetRegStr(HKEY k, const wchar_t* name, const std::wstring& v) {
    RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
}

uint64_t DirSizeKb(const std::wstring& dir) {
    uint64_t total = 0;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            total += ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return total / 1024;
}

void RunProcess(const std::wstring& exe, const std::wstring& args, bool wait) {
    std::wstring cmd = L"\"" + exe + L"\"";
    if (!args.empty()) cmd += L" " + args;
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return;
    if (wait) WaitForSingleObject(pi.hProcess, 20000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

int Install() {
    std::wstring dir = InstallDir();
    if (dir.empty()) {
        Say(WZ_SETUP_APP_NAME, L"Could not resolve user LocalAppData directory.", true);
        return 1;
    }
    if (!AskInstall(dir)) return 2;

    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    for (const auto& p : kWzPayload) {
        if (!WriteResourceFile(p.id, dir + L"\\" + p.name)) {
            Say(WZ_SETUP_APP_NAME, (L"Failed to write file: " + std::wstring(p.name)).c_str(), true);
            return 1;
        }
    }

    std::wstring exe = dir + L"\\" WZ_SETUP_EXE_NAME;
    std::wstring setup = dir + L"\\" WZ_SETUP_APP_NAME L"-Setup.exe";
    wchar_t self[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, self, MAX_PATH)) CopyFileW(self, setup.c_str(), FALSE);

    MakeShortcut(exe, ShortcutPath());

    HKEY k = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, UninstallKey().c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) ==
        ERROR_SUCCESS) {
        SetRegStr(k, L"DisplayName", WZ_SETUP_APP_NAME);
        SetRegStr(k, L"DisplayVersion", WZ_SETUP_VERSION_W);
        SetRegStr(k, L"Publisher", WZ_SETUP_PUBLISHER_W);
        SetRegStr(k, L"InstallLocation", dir);
        SetRegStr(k, L"DisplayIcon", exe);
        SetRegStr(k, L"UninstallString", L"\"" + setup + L"\" /uninstall");
        SetRegStr(k, L"QuietUninstallString", L"\"" + setup + L"\" /uninstall /S");
        if (wcslen(WZ_SETUP_HOMEPAGE_W) > 0) SetRegStr(k, L"URLInfoAbout", WZ_SETUP_HOMEPAGE_W);
        DWORD one = 1, size = (DWORD)DirSizeKb(dir);
        RegSetValueExW(k, L"NoModify", 0, REG_DWORD, (const BYTE*)&one, sizeof(one));
        RegSetValueExW(k, L"NoRepair", 0, REG_DWORD, (const BYTE*)&one, sizeof(one));
        RegSetValueExW(k, L"EstimatedSize", 0, REG_DWORD, (const BYTE*)&size, sizeof(size));
        RegCloseKey(k);
    }

    if (!g_silent) {
        Say(WZ_SETUP_APP_NAME,
            (WZ_SETUP_APP_NAME L" " WZ_SETUP_VERSION_W L" has been installed.\n\n" + dir +
             L"\n\nA Start Menu shortcut was added. You can uninstall anytime from Settings -> Apps.")
                .c_str());
        RunProcess(exe, L"--show", false);
    }
    return 0;
}

int Uninstall() {
    std::wstring dir = InstallDir();
    if (dir.empty()) return 1;

    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (!g_moved && StrStrIW(self, dir.c_str()) == self) {
        wchar_t tmp[MAX_PATH]{};
        if (GetTempPathW(MAX_PATH, tmp)) {
            std::wstring copy = std::wstring(tmp) + WZ_SETUP_APP_NAME L"-Uninstall.exe";
            if (CopyFileW(self, copy.c_str(), FALSE)) {
                RunProcess(copy, g_silent ? L"/uninstall /S /moved" : L"/uninstall /moved", false);
                return 0;
            }
        }
    }

    if (!g_silent &&
        MessageBoxW(nullptr, L"Uninstall " WZ_SETUP_APP_NAME L"?\n\nUser settings in LocalAppData will be preserved.",
                    WZ_SETUP_APP_NAME, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) {
        return 2;
    }

    DeleteFileW(ShortcutPath().c_str());
    RegDeleteKeyW(HKEY_CURRENT_USER, UninstallKey().c_str());

    for (const auto& item : kWzPayload) {
        const std::wstring path = dir + L"\\" + item.name;
        DeleteFileW(path.c_str());
        DeleteFileW((path + L".old").c_str());
    }
    DeleteFileW((dir + L"\\" WZ_SETUP_APP_NAME L"-Setup.exe").c_str());
    RemoveDirectoryW(dir.c_str());
    MoveFileExW(self, nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    Say(WZ_SETUP_APP_NAME, WZ_SETUP_APP_NAME L" has been uninstalled.");
    return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    bool uninstall = false;
    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 1; i < argc; i++) {
            std::wstring a = argv[i];
            if (_wcsicmp(a.c_str(), L"/S") == 0 || _wcsicmp(a.c_str(), L"/silent") == 0) g_silent = true;
            else if (_wcsicmp(a.c_str(), L"/uninstall") == 0 || _wcsicmp(a.c_str(), L"/u") == 0) uninstall = true;
            else if (_wcsicmp(a.c_str(), L"/moved") == 0) g_moved = true;
        }
        LocalFree(argv);
    }
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int rc = uninstall ? Uninstall() : Install();
    if (SUCCEEDED(hr)) CoUninitialize();
    return rc;
}
