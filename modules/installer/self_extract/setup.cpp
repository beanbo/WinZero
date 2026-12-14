// Per-user installation. Never extract over the active slot or remove unlisted files.
#include "winzero/base.h"
#include "wz_setup_payload.h"
#include <windows.h>
#include <ktmw32.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace {
using Path = std::filesystem::path;
using String = std::wstring;
enum Result { Success, Failed, Cancelled, Busy, Unowned, InvalidPackage, NotReady, RecoveryRequired, CleanupRequired };
constexpr auto id = WZ_SETUP_ID;
constexpr auto keyName = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\" WZ_SETUP_ID;
#if defined(WZ_TEST_PRIVATE_RUN)
constexpr auto runKey = L"Software\\WinZeroVmProbeRun";
#else
constexpr auto runKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
#endif
constexpr auto manifest = L".wz-files";
constexpr auto current = L".wz-current";
constexpr auto staged = L"S";
constexpr auto pending = L".wz-pending";
constexpr auto uninstall = L"Uninstall.exe";

#if defined(WZ_INSTALLER_FAULT_TEST)
void Checkpoint(const wchar_t* stage) {
    wchar_t requested[64]{};
    auto n = GetEnvironmentVariableW(L"WZ_TEST_INTERRUPT",requested,(DWORD)std::size(requested));
    if (n && n<std::size(requested) && !wcscmp(stage,requested)) ExitProcess(74);
}
#else
void Checkpoint(const wchar_t*) {}
#endif

struct Handle {
    HANDLE value{};
    ~Handle() { if (value && value!=INVALID_HANDLE_VALUE) CloseHandle(value); }
};
struct Key {
    HKEY value{};
    ~Key() { if (value) RegCloseKey(value); }
};
struct Slot {
    String name, version;
    Path dir, exe;
    std::vector<std::pair<Path,std::string>> files;
};

Path Folder(REFKNOWNFOLDERID key) {
    PWSTR p = nullptr;
    if (FAILED(SHGetKnownFolderPath(key,0,nullptr,&p)) || !p) return {};
    Path result(p);
    CoTaskMemFree(p);
    return result;
}

bool Missing(const Path& file) {
    if (GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
    auto code = GetLastError();
    return code==ERROR_FILE_NOT_FOUND || code==ERROR_PATH_NOT_FOUND;
}

bool Directory(const Path& p) {
    DWORD attr = GetFileAttributesW(p.c_str());
    return attr!=INVALID_FILE_ATTRIBUTES && (attr&FILE_ATTRIBUTE_DIRECTORY) && !(attr&FILE_ATTRIBUTE_REPARSE_POINT);
}

bool Plain(const Path& p) {
    DWORD attr = GetFileAttributesW(p.c_str());
    return attr!=INVALID_FILE_ATTRIBUTES && !(attr & (FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT));
}

bool Leaf(const String& name) {
    return !name.empty() && name.find_first_of(L"/\\:\r\n\"") == name.npos &&
           name.find(L'\0')==name.npos && !name.ends_with(L' ') && !name.ends_with(L'.') &&
           !name.starts_with(L".wz-");
}

std::string Digest(const Path& file) {
    std::vector<uint8_t> bytes;
    if (!Plain(file) || !wz::ReadFileBytes(file,bytes)) return {};
    return wz::Sha256Hex(bytes.data(),bytes.size());
}

bool Save(const Path& file, const std::string& data) {
    return wz::WriteFileBytes(file,data.data(),data.size(),wz::WriteMode::Flush);
}

bool ReadSlot(const Path& root, const String& name, Slot& slot, bool partial = false) {
    if (name!=L"A" && name!=L"B" && name!=staged) return false;
    slot = {};
    slot.name = name;
    slot.dir = root / (L".wz-"+name);
    std::string text;
    if (!Directory(slot.dir) || !Plain(slot.dir/manifest) || !wz::ReadFileString(slot.dir/manifest,text)) return false;
    auto take = [&]() {
        auto n = text.find('\n');
        std::string line = text.substr(0,n);
        text.erase(0,n==text.npos ? n : n+1);
        return line;
    };
    if (take() != wz::WideToUtf8(id)) return false;
    auto version = take();
    if (!wz::CompareSemver(version,version)) return false;
    slot.version = wz::Utf8ToWide(version);
    while (!text.empty()) {
        auto line = take();
        if (line.size()<66 || line[64]!=' ') return false;
        auto leaf = wz::Utf8ToWide(line.substr(65));
        if (!Leaf(leaf)) return false;
        Path file = slot.dir / leaf;
        auto digest = line.substr(0,64);
        if (!(partial && Missing(file)) && Digest(file)!=digest) return false;
        slot.files.emplace_back(file,digest);
    }
    if (slot.files.size()<2 || slot.files.back().first.filename()!=uninstall) return false;
    slot.exe = slot.files.front().first;
    return slot.exe.extension()==L".exe";
}

bool RemoveFile(const Path& path) {
    return Missing(path) || (Plain(path) && DeleteFileW(path.c_str()));
}

// Fail before removing a working EXE when a different file in the set is locked.
// The final removal still revalidates the hash and reports a late sharing failure.
bool CanDeleteFile(const Path& path) {
    if (Missing(path)) return true;
    if (!Plain(path) || (GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_READONLY)) return false;
    Handle access{CreateFileW(path.c_str(),DELETE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                              nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr)};
    return access.value!=INVALID_HANDLE_VALUE;
}

bool CanRemove(const Slot& slot,const Path& self) {
    if (!CanDeleteFile(slot.dir/manifest)) return false;
    for (const auto& file : slot.files)
        if (file.first!=self && !CanDeleteFile(file.first)) return false;
    return true;
}

bool CleanSlot(const Slot& slot, const Path& self) {
    if (!CanRemove(slot,self)) return false;
    for (auto& [file,digest] : slot.files) {
        if (Missing(file)) continue;
        if (Digest(file)!=digest || file==self || !RemoveFile(file)) return false;
    }
    if (!RemoveFile(slot.dir/manifest)) return false;
    // Leave unknown files untouched even if that means retaining the containing directory.
    return RemoveDirectoryW(slot.dir.c_str()) || GetLastError()==ERROR_DIR_NOT_EMPTY;
}

bool ReadRegistry(HKEY key,const wchar_t* name,String& result) {
    std::vector<wchar_t> text(32768);
    DWORD size=(DWORD)(text.size()*sizeof(wchar_t));
    if (RegGetValueW(key,nullptr,name,RRF_RT_REG_SZ,nullptr,text.data(),&size)!=ERROR_SUCCESS) return false;
    result = text.data();
    return true;
}

bool OwnRegistration(const Path& root, bool& exists) {
    Key key;
    auto rc=RegOpenKeyExW(HKEY_CURRENT_USER,keyName,0,KEY_QUERY_VALUE,&key.value);
    exists = rc!=ERROR_FILE_NOT_FOUND;
    if (!exists) return true;
    String owner, location;
    return rc==ERROR_SUCCESS && ReadRegistry(key.value,L"WinZeroOwner",owner) && owner==id &&
        ReadRegistry(key.value,L"InstallLocation",location) && location==root.native();
}

bool Shortcut(const Path& link, const Path& exe, bool save) {
    IShellLinkW* shell=nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&shell)))) return false;
    IPersistFile* persist=nullptr;
    bool ok=false;
    if (SUCCEEDED(shell->QueryInterface(IID_PPV_ARGS(&persist)))) {
        if (save) {
            ok = SUCCEEDED(shell->SetPath(exe.c_str())) && SUCCEEDED(shell->SetWorkingDirectory(exe.parent_path().c_str())) &&
                SUCCEEDED(shell->SetDescription(WZ_SETUP_DESCRIPTION_W)) && SUCCEEDED(shell->SetIconLocation(exe.c_str(),0)) &&
                SUCCEEDED(persist->Save(link.c_str(),TRUE));
        } else {
            std::vector<wchar_t> target(32768),args(32768);
            ok = Plain(link) && SUCCEEDED(persist->Load(link.c_str(),STGM_READ)) &&
                SUCCEEDED(shell->GetPath(target.data(),(int)target.size(),nullptr,SLGP_RAWPATH)) &&
                !_wcsicmp(target.data(),exe.c_str()) &&
                SUCCEEDED(shell->GetArguments(args.data(),(int)args.size())) && !args.front();
        }
        persist->Release();
    }
    shell->Release();
    return ok;
}

// An opt-in shortcut stays in the same known folder across updates. A
// pre-existing link with the same leaf is not evidence that we own it.
bool DesktopLink(bool registered,bool requested,Path& path) {
    String saved;
    if (registered) {
        Key key;
        if (RegOpenKeyExW(HKEY_CURRENT_USER,keyName,0,KEY_QUERY_VALUE,&key.value)!=ERROR_SUCCESS) return false;
        auto rc=RegQueryValueExW(key.value,L"WinZeroDesktop",nullptr,nullptr,nullptr,nullptr);
        if (rc!=ERROR_FILE_NOT_FOUND && (rc!=ERROR_SUCCESS ||
            !ReadRegistry(key.value,L"WinZeroDesktop",saved) || saved.empty())) return false;
    }
    if (!requested && saved.empty()) return true;
    auto folder=Folder(FOLDERID_Desktop);
    if (folder.empty() || !Directory(folder)) return false;
    path=folder/(String(id)+L".lnk");
    return saved.empty() ? Missing(path) : path.native()==saved;
}

bool OwnLink(const Path& link,const Slot& slot) {
    return link.empty() || Missing(link) || (!slot.exe.empty() && Shortcut(link,slot.exe,false));
}

bool Register(const Slot& slot,const Path& link,const Path& desktop) {
    auto root = slot.dir.parent_path();
    bool exists=false;
    if (!OwnRegistration(root,exists)) return false;
    // Keep ownership, install location and uninstall values inseparable even on first install.
    Handle transaction{CreateTransaction(nullptr,nullptr,0,0,0,0,nullptr)};
    if (transaction.value==INVALID_HANDLE_VALUE) return false;
    Key key;
    DWORD disposition{};
    if (RegCreateKeyTransactedW(HKEY_CURRENT_USER,keyName,0,nullptr,0,KEY_SET_VALUE|KEY_QUERY_VALUE,
                                nullptr,&key.value,&disposition,transaction.value,nullptr)!=ERROR_SUCCESS) return false;
    if (exists!=(disposition==REG_OPENED_EXISTING_KEY)) return false;
    if (exists) {
        String owner, location;
        if (!ReadRegistry(key.value,L"WinZeroOwner",owner) || owner!=id ||
            !ReadRegistry(key.value,L"InstallLocation",location) || location!=root.native()) return false;
    }
    Checkpoint(L"registry-open");
    auto set = [&](const wchar_t* field,const String& value) {
        return RegSetValueExW(key.value,field,0,REG_SZ,(const BYTE*)value.c_str(),
                               (DWORD)((value.size()+1)*sizeof(wchar_t)))==ERROR_SUCCESS;
    };
    String cmd = L"\""+(slot.dir/uninstall).wstring()+L"\" /uninstall";
    if (!set(L"WinZeroOwner",id)) return false;
    Checkpoint(L"registry-owner");
    if (!set(L"InstallLocation",root.native()) || !set(L"DisplayName",WZ_SETUP_APP_NAME) ||
        !set(L"DisplayVersion",slot.version) || !set(L"DisplayIcon",slot.exe.native()) ||
        !set(L"Publisher",WZ_SETUP_PUBLISHER_W) || !set(L"URLInfoAbout",WZ_SETUP_HOMEPAGE_W) ||
        !set(L"UninstallString",cmd) || !set(L"QuietUninstallString",cmd+L" /S")) return false;
    if (!desktop.empty() && !set(L"WinZeroDesktop",desktop.native())) return false;
    Checkpoint(L"registry-values");
    auto closed=RegCloseKey(key.value);
    key.value=nullptr;
    if (closed!=ERROR_SUCCESS) return false;
    if (!CommitTransaction(transaction.value)) return false;
    Checkpoint(L"registry-commit");
    return Shortcut(link,slot.exe,true) && Shortcut(link,slot.exe,false) &&
        (desktop.empty() || (Shortcut(desktop,slot.exe,true) && Shortcut(desktop,slot.exe,false)));
}

bool Unregister(const Path& root,const Path& link,const Path& desktop,const Slot& slot) {
    bool exists=false;
    if (!OwnRegistration(root,exists)) return false;
    if (!OwnLink(link,slot) || !OwnLink(desktop,slot) || !RemoveFile(link) ||
        (!desktop.empty() && !RemoveFile(desktop))) return false;
    if (!exists) return true;
    Key key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,keyName,0,KEY_SET_VALUE|KEY_QUERY_VALUE,&key.value)!=ERROR_SUCCESS) return false;
    for (auto field : {L"DisplayName",L"DisplayVersion",L"DisplayIcon",L"Publisher",L"URLInfoAbout",
                       L"QuietUninstallString",L"UninstallString",L"InstallLocation",L"WinZeroDesktop",L"WinZeroOwner"}) {
        auto rc = RegDeleteValueW(key.value,field);
        if (rc!=ERROR_SUCCESS && rc!=ERROR_FILE_NOT_FOUND) return false;
    }
    DWORD children{}, values{};
    if (RegQueryInfoKeyW(key.value,nullptr,nullptr,nullptr,&children,nullptr,nullptr,&values,nullptr,
                         nullptr,nullptr,nullptr)!=ERROR_SUCCESS) return false;
    return children || values || RegDeleteKeyW(HKEY_CURRENT_USER,keyName)==ERROR_SUCCESS;
}

bool Launch(const Path& exe,bool verify) {
#if defined(WZ_INSTALLER_FAULT_TEST)
    wchar_t fail[2]{};
    if (!verify && GetEnvironmentVariableW(L"WZ_TEST_REFUSE_RELAUNCH",fail,2)==1 && fail[0]==L'1')
        return false;
#endif
    String cmd=L"\""+exe.wstring()+L"\""+(verify ? L" --wz-install-verify" : L" --show");
    STARTUPINFOW si{};
    si.cb=sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,
                        exe.parent_path().c_str(),&si,&pi)) return false;
    Handle process{pi.hProcess},thread{pi.hThread};
    if (!verify) return true;
    DWORD code=0;
    return WaitForSingleObject(process.value,15000)==WAIT_OBJECT_0 && GetExitCodeProcess(process.value,&code) && code==71;
}

bool RequestClosure(const Path& exe) {
    struct Request { const Path* path; bool ok=true; } request{&exe};
    EnumWindows([](HWND window,LPARAM data)->BOOL {
        auto& state=*reinterpret_cast<Request*>(data);
        DWORD pid=0;
        GetWindowThreadProcessId(window,&pid);
        Handle process{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pid)};
        if (!process.value) return TRUE;
        std::vector<wchar_t> path(32768);
        DWORD length=(DWORD)path.size();
        if (QueryFullProcessImageNameW(process.value,0,path.data(),&length) &&
            !_wcsicmp(path.data(),state.path->c_str()) && !GetWindow(window,GW_OWNER)) {
            DWORD_PTR result{};
            state.ok = SendMessageTimeoutW(window,WM_CLOSE,0,0,SMTO_ABORTIFHUNG,3000,&result) &&
                       WaitForSingleObject(process.value,5000)==WAIT_OBJECT_0;
            return state.ok ? TRUE : FALSE;
        }
        return TRUE;
    },(LPARAM)&request);
    return request.ok;
}

bool Stage(const Path& root, const String& name, const Path& self,Slot& slot) {
    auto folder=root/(L".wz-"+name);
    if (!Missing(folder)) {
        Slot obsolete;
        if (!ReadSlot(root,name,obsolete,true) || !CleanSlot(obsolete,self)) return false;
    }
    if (!CreateDirectoryW(folder.c_str(),nullptr)) return false;
    std::string files=wz::WideToUtf8(id)+"\n"+wz::WideToUtf8(WZ_SETUP_VERSION_W)+"\n";
    for (const auto& p : kWzPayload) {
        if (!Leaf(p.name)) return false;
        files+=std::string(p.sha256)+" "+wz::WideToUtf8(p.name)+"\n";
    }
    std::vector<uint8_t> installer;
    if (!Plain(self) || !wz::ReadFileBytes(self,installer)) return false;
    auto digest=wz::Sha256Hex(installer.data(),installer.size());
    if (digest.empty()) return false;
    files+=digest+" Uninstall.exe\n";
    if (!Save(folder/manifest,files)) return false;
    Checkpoint(L"manifest");
    for (const auto& p : kWzPayload) {
        HRSRC res=FindResourceW(nullptr,MAKEINTRESOURCEW(p.id),RT_RCDATA);
        if (!res) return false;
        auto size=SizeofResource(nullptr,res);
        auto data=(const uint8_t*)LockResource(LoadResource(nullptr,res));
        if ((!data && size) || wz::Sha256Hex(data,size)!=p.sha256 ||
            !wz::WriteFileBytes(folder/p.name,data,size,wz::WriteMode::Flush)) return false;
        Checkpoint(L"payload");
    }
    return wz::WriteFileBytes(folder/uninstall,installer.data(),installer.size(),wz::WriteMode::Flush) &&
           ReadSlot(root,name,slot);
}

Result Promote(const Path& root, const String& name, const Path& self, Slot& fresh) {
    if (fresh.name!=staged || (name!=L"A" && name!=L"B")) return InvalidPackage;
    Path dest=root/(L".wz-"+name);
    // A just-exited probe can leave a handle open on the directory. Test the
    // ability to rename before consuming any previous rollback copy.
    const auto deadline=GetTickCount64()+2000;
    auto retry=[deadline](DWORD code) {
        if (code!=ERROR_SHARING_VIOLATION && code!=ERROR_LOCK_VIOLATION && code!=ERROR_ACCESS_DENIED)
            return false;
        if (GetTickCount64()>=deadline) return false;
        Sleep(40);
        return true;
    };
    for (;;) {
        if (!Directory(fresh.dir)) return InvalidPackage;
        Handle access{CreateFileW(fresh.dir.c_str(),DELETE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                      nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr)};
        if (access.value!=INVALID_HANDLE_VALUE) break;
        if (!retry(GetLastError())) return Busy;
    }
    Slot checked;
    if (!ReadSlot(root,staged,checked) || fresh.version!=checked.version || fresh.files!=checked.files)
        return InvalidPackage;
    if (!Missing(dest)) {
        Slot previous;
        if (!ReadSlot(root,name,previous,true)) return InvalidPackage;
        // An unknown neighbour is never part of the replaceable payload.
        for (auto& entry : std::filesystem::directory_iterator(dest)) {
            if (entry.path().filename()==manifest) continue;
            if (std::none_of(previous.files.begin(),previous.files.end(),[&](const auto& file) {
                return file.first==entry.path();
            })) return InvalidPackage;
        }
        if (!CleanSlot(previous,self)) return InvalidPackage;
    }
    while (!MoveFileExW(fresh.dir.c_str(),dest.c_str(),MOVEFILE_WRITE_THROUGH)) {
        const auto error=GetLastError();
        if (!Missing(dest) || !Directory(fresh.dir) || !retry(error)) return Busy;
    }
    if (!ReadSlot(root,name,fresh) || fresh.version!=checked.version || fresh.files.size()!=checked.files.size())
        return InvalidPackage;
    for (size_t i=0;i<fresh.files.size();++i) {
        if (fresh.files[i].first.filename()!=checked.files[i].first.filename() ||
            fresh.files[i].second!=checked.files[i].second) return InvalidPackage;
    }
    return Success;
}

bool UpdateRun(const Path& from,const Path& to) {
    Key key;
    auto rc = RegOpenKeyExW(HKEY_CURRENT_USER,runKey,0,KEY_QUERY_VALUE|KEY_SET_VALUE,&key.value);
    if (rc==ERROR_FILE_NOT_FOUND) return true;
    if (rc!=ERROR_SUCCESS) return false;
    String value, prefix=L"\""+from.native()+L"\"";
    if (!ReadRegistry(key.value,id,value) || !(value==prefix || value.starts_with(prefix+L" "))) return true;
    if (to.empty()) return RegDeleteValueW(key.value,id)==ERROR_SUCCESS;
    value=L"\""+to.native()+L"\""+value.substr(prefix.size());
    return RegSetValueExW(key.value,id,0,REG_SZ,(const BYTE*)value.c_str(),
                          (DWORD)((value.size()+1)*sizeof(wchar_t)))==ERROR_SUCCESS;
}

// The installed uninstaller is still mapped while running. The cleanup process validates
// the parent and both hashes, acknowledges readiness, then waits for that exact process.
// It has a fixed script, one Windows shell and no path or command supplied by the caller.
bool FinishInstalledRemoval(const Slot& slot, const Path& self, const Path& link,const Path& desktop,const String& receipt) {
    if (slot.files.back().first!=self || Digest(self)!=slot.files.back().second) return false;
    auto hash = Digest(slot.dir/manifest);
    if (hash.empty()) return false;
    constexpr wchar_t script[] = LR"PS(
$ErrorActionPreference='Stop'
$completed=$false
if ($receipt) {
    $ok=[Threading.EventWaitHandle]::OpenExisting('Local\WinZero.Removed.'+$receipt)
    $failed=[Threading.EventWaitHandle]::OpenExisting('Local\WinZero.Incomplete.'+$receipt)
}
try {
$root=Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) ('Programs\'+$product)
$dir=Join-Path $root ('.wz-'+$slot)
$exe=Join-Path $dir 'Uninstall.exe'
$manifest=Join-Path $dir '.wz-files'
$current=Join-Path $root '.wz-current'
$key='Software\Microsoft\Windows\CurrentVersion\Uninstall\'+$product
$owner=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($key)
if(!$owner -or $owner.GetValue('WinZeroOwner') -ne $product -or $owner.GetValue('InstallLocation') -ne $root){exit 11}
$owner.Close()
function Confirm-Ownership {
    foreach($path in @($root,$dir,$exe,$manifest,$current)){
        if(([IO.File]::GetAttributes($path) -band [IO.FileAttributes]::ReparsePoint) -ne 0){exit 12}
    }
    if([IO.File]::ReadAllText($current) -ne $slot -or
       (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash -ne $exeHash -or
       (Get-FileHash -LiteralPath $manifest -Algorithm SHA256).Hash -ne $manifestHash){exit 13}
}
# Keep the install mutex alive across the handoff so no concurrent installer
# can race the removal of the final registry key.
$guard=[Threading.Mutex]::OpenExisting('Local\WinZero.Install.'+$product)
$process=[Diagnostics.Process]::GetProcessById($parentId)
$null=$process.Handle
if($process.MainModule.FileName -ne $exe){exit 14}
Confirm-Ownership
$ready=[Threading.EventWaitHandle]::OpenExisting($eventName)
[void]$ready.Set()
if(!$process.WaitForExit(30000) -or $process.ExitCode -ne 0){exit 15}
$process.Dispose()
Confirm-Ownership
for($attempt=0;$attempt -lt 50;$attempt++){
    try { Remove-Item -LiteralPath $exe -ErrorAction Stop; break }
    catch [System.IO.IOException] { Start-Sleep -Milliseconds 100 }
    catch [UnauthorizedAccessException] { Start-Sleep -Milliseconds 100 }
}
if([IO.File]::Exists($exe)){exit 17}
Remove-Item -LiteralPath $manifest
Remove-Item -LiteralPath $current
if([IO.Directory]::GetFileSystemEntries($dir).Length -eq 0){[IO.Directory]::Delete($dir)}
if([IO.Directory]::GetFileSystemEntries($root).Length -eq 0){[IO.Directory]::Delete($root)}
$owner=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($key)
if(!$owner -or $owner.GetValue('WinZeroOwner') -ne $product -or $owner.GetValue('InstallLocation') -ne $root){exit 16}
$owner.Close()
$owner=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($key,$true)
foreach($value in @('DisplayName','DisplayVersion','DisplayIcon','Publisher','URLInfoAbout','QuietUninstallString',
                    'UninstallString','InstallLocation','WinZeroDesktop','WinZeroOwner')){ $owner.DeleteValue($value,$false) }
$empty=($owner.SubKeyCount -eq 0 -and $owner.ValueCount -eq 0)
$owner.Close()
if($empty){[Microsoft.Win32.Registry]::CurrentUser.DeleteSubKey($key)}
$guard.Dispose()
$completed=$true
} finally {
    if ($receipt) {
        if ($completed) { [void]$ok.Set() } else { [void]$failed.Set() }
        $ok.Dispose()
        $failed.Dispose()
    }
}
)PS";
    wchar_t system[MAX_PATH]{};
    DWORD len=GetSystemDirectoryW(system,MAX_PATH);
    if (!len || len>=MAX_PATH) return false;
    const auto host = Path(system)/L"WindowsPowerShell"/L"v1.0"/L"powershell.exe";
    String pid = std::to_wstring(GetCurrentProcessId());
    String event = L"Local\\WinZero.Ready."+pid+L"."+std::to_wstring(GetTickCount64());
    Handle ready{CreateEventW(nullptr,TRUE,FALSE,event.c_str())};
    if (!ready.value || GetLastError()==ERROR_ALREADY_EXISTS) return false;
    String command = L"\""+host.wstring()+L"\" -NoLogo -NoProfile -NonInteractive -WindowStyle Hidden -Command \""
        L"$receipt='"+receipt+L"';$product='" WZ_SETUP_ID L"';$slot='"+slot.name+L"';$parentId="+pid+L";$eventName='"+event+
        L"';$exeHash='"+wz::Utf8ToWide(slot.files.back().second)+L"';$manifestHash='"+wz::Utf8ToWide(hash)+
        L"';"+script+L"\"";
    STARTUPINFOW si{};
    si.cb=sizeof(si);
    si.dwFlags=STARTF_USESHOWWINDOW;
    si.wShowWindow=SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(host.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,
                        system,&si,&pi)) return false;
    Handle process{pi.hProcess},thread{pi.hThread};
    HANDLE wait[]={ready.value,process.value};
    if (WaitForMultipleObjects(2,wait,FALSE,15000)!=WAIT_OBJECT_0) return false;
    // Do not touch the live files before the helper has opened all its handles.
    if (!CanRemove(slot,self) || !CanDeleteFile(link) || (!desktop.empty() && !CanDeleteFile(desktop)) ||
        !OwnLink(link,slot) || !OwnLink(desktop,slot)) return false;
    if (!UpdateRun(slot.exe,{})) return false;
    for (const auto& [file,digest] : slot.files) {
        if (file!=self && !Missing(file) && (Digest(file)!=digest || !RemoveFile(file))) return false;
    }
    return RemoveFile(link) && (desktop.empty() || RemoveFile(desktop));
}

// The opt-in v0.1 bridge holds a wider lock across file backup, Setup and
// possible recovery. Only its designated child may run during that interval.
bool MigrationAllowsSetup() {
    Handle migration{OpenMutexW(SYNCHRONIZE,FALSE,L"Local\\WinZero.Legacy." WZ_SETUP_ID)};
    if (!migration.value) return GetLastError()==ERROR_FILE_NOT_FOUND;
    wchar_t token[33]{};
    if (GetEnvironmentVariableW(L"WINZERO_MIGRATION",token,33)!=32 ||
        wcsspn(token,L"0123456789abcdef")!=32) return false;
    String name=L"Local\\WinZero.Migration." WZ_SETUP_ID L".";
    Handle request{OpenEventW(SYNCHRONIZE,FALSE,(name+token).c_str())};
    return request.value && WaitForSingleObject(request.value,0)==WAIT_OBJECT_0;
}

Result Apply(bool remove,bool relaunch,bool rollback,bool wantDesktop,const String& receipt) {
    auto local=Folder(FOLDERID_LocalAppData), menu=Folder(FOLDERID_Programs);
    if (local.empty() || menu.empty()) return Failed;
    auto parent=local/L"Programs", root=parent/id, link=menu/(String(id)+L".lnk");
    Handle guard{CreateMutexW(nullptr,TRUE,L"Local\\WinZero.Install." WZ_SETUP_ID)};
    if (!guard.value || GetLastError()==ERROR_ALREADY_EXISTS || !MigrationAllowsSetup()) return Busy;
    std::vector<wchar_t> buf(32768);
    auto n=GetModuleFileNameW(nullptr,buf.data(),(DWORD)buf.size());
    if (!n || n>=buf.size()) return Failed;
    Path self=buf.data();
    bool registered=false;
    Path desktop;
    if (!OwnRegistration(root,registered) || !DesktopLink(registered,wantDesktop,desktop)) return Unowned;
    if (Missing(root)) {
        if (registered || !Missing(link)) return Unowned;
        if (remove) return Success;
        if (rollback) return Failed;
        if (Missing(parent) && !CreateDirectoryW(parent.c_str(),nullptr)) return Failed;
        if (!Directory(parent) || !CreateDirectoryW(root.c_str(),nullptr)) return Failed;
    }
    if (!Directory(parent) || !Directory(root)) return Unowned;
    std::string active;
    if (!Missing(root/current) && (!Plain(root/current) || !wz::ReadFileString(root/current,active))) return Unowned;
    if (!active.empty() && active!="A" && active!="B") return Unowned;
    Slot old;
    if (!active.empty() && !ReadSlot(root,wz::Utf8ToWide(active),old,remove)) return Unowned;
    const String next=active=="A" ? L"B" : L"A";
    if (!Missing(root/pending)) {
        std::string journal;
        if (!Plain(root/pending) || !wz::ReadFileString(root/pending,journal) || (journal!="A" && journal!="B"))
            return RecoveryRequired;
        Slot candidate;
        if (active!=journal) {
            if (!ReadSlot(root,wz::Utf8ToWide(journal),candidate,true)) return RecoveryRequired;
            if ((!OwnLink(link,candidate) && !OwnLink(link,old)) ||
                (!OwnLink(desktop,candidate) && !OwnLink(desktop,old))) return Unowned;
            if (active.empty()) {
                if (!Unregister(root,link,desktop,candidate)) return RecoveryRequired;
                if (!wantDesktop) desktop.clear();
            } else if (!Register(old,link,desktop) || !UpdateRun(candidate.exe,old.exe)) return RecoveryRequired;
        }
        if (!RemoveFile(root/pending)) return RecoveryRequired;
    }
    if (active.empty()) {
        if (!Missing(link) || !OwnRegistration(root,registered) || registered) return Unowned;
        if (rollback || remove) return Failed;
    } else {
        if (!OwnLink(link,old) || !OwnLink(desktop,old)) return Unowned;
    }
    if (remove) {
        if (!receipt.empty() && self!=old.dir/uninstall) return Failed;
        if (!RequestClosure(old.exe)) return Cancelled;
        if (!CanDeleteFile(root/current) || !CanDeleteFile(link) || !CanRemove(old,self) ||
            (!desktop.empty() && !CanDeleteFile(desktop))) return CleanupRequired;
        Slot other;
        if (!Missing(root/L".wz-S") && (!ReadSlot(root,staged,other,true) || !CleanSlot(other,self)))
            return CleanupRequired;
        auto previous = root/(L".wz-"+next);
        if (!Missing(previous) && (!ReadSlot(root,next,other,true) || !CleanSlot(other,self))) return CleanupRequired;
        if (self==old.dir/uninstall) return FinishInstalledRemoval(old,self,link,desktop,receipt) ? Success : CleanupRequired;
        if (!UpdateRun(old.exe,{})) return CleanupRequired;
        if (!CleanSlot(old,self) || !Unregister(root,link,desktop,old) ||
            !RemoveFile(root/current)) return CleanupRequired;
        if (!RemoveDirectoryW(root.c_str()) && GetLastError()!=ERROR_DIR_NOT_EMPTY) return CleanupRequired;
        return Success;
    }
    Slot fresh;
    if (rollback) {
        if (!ReadSlot(root,next,fresh)) return InvalidPackage;
    } else {
        if (!active.empty() && wz::IsNewerSemver(wz::WideToUtf8(old.version),wz::WideToUtf8(WZ_SETUP_VERSION_W)))
            return InvalidPackage;
        ULARGE_INTEGER available{};
        if (!GetDiskFreeSpaceExW(root.c_str(),&available,nullptr,nullptr) ||
            available.QuadPart < std::filesystem::file_size(self)*2+65536) return Failed;
        if (!Stage(root,staged,self,fresh)) return InvalidPackage;
    }
    Checkpoint(L"staged");
    if (!active.empty() && !RequestClosure(old.exe)) return Cancelled;
    // Keep both the active installation and its last known-good rollback slot until
    // the staged process validates dependencies and the profile without changing it.
    if (!Launch(fresh.exe,true)) return NotReady;
    Checkpoint(L"verified");
    if (!rollback) {
        auto result=Promote(root,next,self,fresh);
        if (result!=Success) return result;
    }
    Checkpoint(L"promoted");
    // A package can pass its staging probe but fail at its final path.
    if (!rollback && !Launch(fresh.exe,true)) {
        return CleanSlot(fresh,self) ? NotReady : CleanupRequired;
    }
    auto name = wz::WideToUtf8(next);
    if (!Save(root/pending,name)) return Failed;
    Checkpoint(L"journal");
    bool changed = Register(fresh,link,desktop);
    Checkpoint(L"registration");
    if (changed && !active.empty()) changed = UpdateRun(old.exe,fresh.exe);
    Checkpoint(L"autostart");
    const bool switched = changed && Save(root/current,name);
    if (switched) Checkpoint(L"switched");
    if (!switched || (relaunch && !Launch(fresh.exe,false))) {
        // If process creation failed after publication, mark the previous version active
        // before restoring its registration. An interruption leaves the recovery journal.
        if (switched && !(active.empty() ? RemoveFile(root/current) : Save(root/current,active)))
            return RecoveryRequired;
        bool recovered = active.empty() ? Unregister(root,link,desktop,fresh) :
                         Register(old,link,desktop) && UpdateRun(fresh.exe,old.exe);
        if (!recovered || !RemoveFile(root/pending)) return RecoveryRequired;
        if (active.empty() && !CleanSlot(fresh,self)) return CleanupRequired;
        return switched ? NotReady : Failed;
    }
    return RemoveFile(root/pending) ? Success : CleanupRequired;
}
}  // namespace

int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int) {
    bool silent=false, remove=false, relaunch=false, rollback=false, desktop=false;
    String receipt;
    int count=0;
    auto args=CommandLineToArgvW(GetCommandLineW(),&count);
    if (!args) return Failed;
    bool valid=true;
    for (int i=1;i<count;++i) {
        auto a=args[i];
        if (!_wcsicmp(a,L"/S") || !_wcsicmp(a,L"/silent")) silent=true;
        else if (!_wcsicmp(a,L"/uninstall") || !_wcsicmp(a,L"/u")) remove=true;
        else if (!_wcsicmp(a,L"/rollback")) rollback=true;
        else if (!_wcsicmp(a,L"/relaunch")) relaunch=true;
        else if (!_wcsicmp(a,L"/desktop")) desktop=true;
        else if (!_wcsnicmp(a,L"/receipt=",9) && receipt.empty()) {
            receipt=a+9;
            valid=valid && receipt.size()==32 && receipt.find_first_not_of(L"0123456789abcdef")==String::npos;
        } else valid=false;
    }
    LocalFree(args);
    if (!valid || (remove && (rollback || relaunch || desktop)) || (!receipt.empty() && !(silent && remove))) return Failed;
    bool ru=PRIMARYLANGID(GetUserDefaultUILanguage())==LANG_RUSSIAN;
    if (!silent) {
        const wchar_t* prompt=remove ? (ru ? L"Удалить приложение и сохранить данные?" : L"Uninstall and keep your data?") :
            rollback ? (ru ? L"Вернуть предыдущую версию?" : L"Restore the previous version?") :
            (ru ? L"Установить для текущего пользователя?" : L"Install for the current user?");
        if (MessageBoxW(nullptr,prompt,WZ_SETUP_APP_NAME,MB_OKCANCEL|MB_ICONQUESTION)!=IDOK) return Cancelled;
    }
    HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if (FAILED(hr)) return Failed;
    Result result=Failed;
    try { result=Apply(remove,relaunch || !silent,rollback,desktop,receipt); } catch (...) { result=Failed; }
    CoUninitialize();
    if (!silent && result!=Success) {
        auto text=String(ru ? L"Операция не завершена. Код " : L"Operation incomplete. Code ")+std::to_wstring(result);
        MessageBoxW(nullptr,text.c_str(),WZ_SETUP_APP_NAME,MB_ICONERROR);
    }
    return result;
}
