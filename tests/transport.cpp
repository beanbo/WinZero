// Compile the production transport against deterministic WinHTTP operations.
// URL parsing still uses the Windows implementation. No network handles are opened.
#include "winzero/updater.h"
#include <winhttp.h>
#include <cstdio>

namespace mock {
enum class Fault { None, Timeout, SetPolicy, VerifyPolicy, Send, Receive, Status, Denied,
                   Length, ShortRead, NoLength, Broken, EmptyFeed, Insecure, Foreign, Allowed, RedirectLoop };
Fault fault{};
int handles=0, reads=0, connects=0;
enum class Disk { Normal, Short, Close, Broken, Locked };
Disk disk{};
std::wstring sandbox;
std::string manifest,body;
DWORD Temp(DWORD n,wchar_t* dest) {
    return wcscpy_s(dest,n,sandbox.c_str())==0 ? (DWORD)sandbox.size() : 0;
}
BOOL Write(HANDLE h,LPCVOID data,DWORD n,DWORD* out,LPOVERLAPPED ov) {
    return WriteFile(h,data,disk==Disk::Short ? n-1:n,out,ov);
}
BOOL CloseFile(HANDLE h) {
    return CloseHandle(h) && disk!=Disk::Close;
}
BOOL RemoveFile(const wchar_t* name) {
    if (disk!=Disk::Locked) return DeleteFileW(name);
    SetLastError(ERROR_SHARING_VIOLATION);
    return FALSE;
}
HINTERNET open() { ++handles; return (HINTERNET)1; }
void reset(Fault f) { fault=f; reads=0; connects=0; }
HINTERNET Session(LPCWSTR,DWORD,LPCWSTR,LPCWSTR,DWORD) { return open(); }
HINTERNET Connect(HINTERNET,LPCWSTR,INTERNET_PORT,DWORD) { ++connects; return open(); }
HINTERNET Request(HINTERNET,LPCWSTR,LPCWSTR,LPCWSTR,LPCWSTR,LPCWSTR*,DWORD) { return open(); }
BOOL Close(HINTERNET) { --handles; return TRUE; }
BOOL Timeouts(HINTERNET,int,int,int,int) { return fault!=Fault::Timeout; }
BOOL Set(HINTERNET,DWORD,LPVOID bytes,DWORD) {
    return fault!=Fault::SetPolicy && *(DWORD*)bytes==WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
}
BOOL Query(HINTERNET,DWORD,LPVOID bytes,LPDWORD) {
    *(DWORD*)bytes=fault==Fault::VerifyPolicy ? 1 : WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    return TRUE;
}
BOOL Send(HINTERNET,LPCWSTR,DWORD,LPVOID,DWORD,DWORD,DWORD_PTR) { return fault!=Fault::Send; }
BOOL Response(HINTERNET,LPVOID) { return fault!=Fault::Receive; }
BOOL Header(HINTERNET,DWORD query,LPCWSTR,LPVOID out,LPDWORD length,LPDWORD) {
    if (query==WINHTTP_QUERY_LOCATION) {
        const wchar_t* url = fault==Fault::Insecure ? L"http://github.com/x" :
            fault==Fault::Foreign ? L"https://example.invalid/x" : L"https://release-assets.githubusercontent.com/file";
        return wcscpy_s((wchar_t*)out,*length/2,url)==0;
    }
    if (query==(WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER)) {
        bool redirect=(fault>=Fault::Insecure && connects==1) || fault==Fault::RedirectLoop;
        *(DWORD*)out=redirect ? 302u : (fault==Fault::Denied || (fault==Fault::EmptyFeed && connects==1)) ? 404u : 200u;
        return fault!=Fault::Status;
    }
    if (fault==Fault::Length || fault==Fault::NoLength) {
        SetLastError(fault==Fault::NoLength ? ERROR_WINHTTP_HEADER_NOT_FOUND : ERROR_INVALID_DATA);
        return FALSE;
    }
    if (!manifest.empty()) {
        *(DWORD*)out=(DWORD)(connects==1 ? manifest.size():body.size());
        return TRUE;
    }
    *(DWORD*)out=fault==Fault::ShortRead ? 4 : 3;
    return TRUE;
}
BOOL Read(HINTERNET,LPVOID data,DWORD capacity,LPDWORD n) {
    if (!manifest.empty()) {
        if (reads++%2) {
            *n=0;
            return connects!=2 || disk!=Disk::Broken;
        }
        auto& payload=connects==1 ? manifest:body;
        if (payload.size()>capacity) return FALSE;
        *n=(DWORD)payload.size();
        memcpy(data,payload.data(),*n);
        return TRUE;
    }
    if (!reads++ && capacity>=3) { memcpy(data,fault==Fault::EmptyFeed ? "[] " : "abc",3); *n=3; return TRUE; }
    *n=0;
    return fault!=Fault::Broken;
}
}
#define WinHttpOpen mock::Session
#define WinHttpConnect mock::Connect
#define WinHttpOpenRequest mock::Request
#define WinHttpCloseHandle mock::Close
#define WinHttpSetTimeouts mock::Timeouts
#define WinHttpSetOption mock::Set
#define WinHttpQueryOption mock::Query
#define WinHttpSendRequest mock::Send
#define WinHttpReceiveResponse mock::Response
#define WinHttpQueryHeaders mock::Header
#define WinHttpReadData mock::Read
#define GetTempPathW mock::Temp
#define WriteFile mock::Write
#define CloseHandle mock::CloseFile
#define DeleteFileW mock::RemoveFile
#include "../modules/updater/src/updater.cpp"
#undef DeleteFileW
#undef CloseHandle
#undef WriteFile
#undef GetTempPathW

#define VERIFY(x) do { if (!(x)) { fprintf(stderr,"Line %d: %s\n",__LINE__,#x); return 1; } } while(false)

int wmain(int argc,wchar_t** argv) {
    using mock::Fault;
    const std::string url="https://github.com/owner/tool/releases/download/v1.0.0/file";
    for (auto fault : {Fault::None,Fault::NoLength,Fault::Timeout,Fault::SetPolicy,Fault::VerifyPolicy,
                       Fault::Send,Fault::Receive,Fault::Status,Fault::Denied,Fault::Length,Fault::ShortRead,
                       Fault::Broken,Fault::Insecure,Fault::Foreign,Fault::Allowed,Fault::RedirectLoop}) {
        mock::reset(fault);
        std::string error,text;
        bool ok=wz::ReadText(url,"test",text,error,{},3);
        bool expected = fault==Fault::None || fault==Fault::NoLength || fault==Fault::Allowed;
        VERIFY(!mock::handles && ok==expected && error.empty()==expected);
        if (ok) VERIFY(text=="abc");
        if (fault==Fault::Insecure || fault==Fault::Foreign) VERIFY(mock::connects==1);
        if (fault==Fault::Allowed) VERIFY(mock::connects==2);
    }
    const wz::ReleasePolicy policy{"sample/tool","tool","0.1.0"};
    mock::reset(Fault::EmptyFeed);
    auto empty=wz::CheckReleases(policy);
    VERIFY(mock::connects==2 && !mock::handles && empty.checked && !empty.available && empty.error.empty());
    mock::reset(Fault::Denied);
    auto denied=wz::CheckReleases(policy);
    VERIFY(mock::connects==2 && !mock::handles && !denied.available && !denied.error.empty());
    mock::reset(Fault::Broken);
    std::string error;
    DWORD status{};
    std::vector<uint8_t> body{1};
    VERIFY(!wz::WinHttpGet(url,body,status,error) && body==std::vector<uint8_t>{1});
    mock::reset(Fault::None);
    std::stop_source stop;
    wz::Transfer transfer{stop.get_token(),[&](size_t,size_t){stop.request_stop();}};
    std::string tmp;
    VERIFY(!wz::ReadText(url,"test",tmp,error,transfer,1024) && !error.empty());
    mock::reset(Fault::None);
    VERIFY(!wz::Fetch(url,status,error,"test","","",1000,100,{},
                     [](const uint8_t*,size_t){return false;},true));
    VERIFY(!mock::handles);

    namespace fs=std::filesystem;
    using mock::Disk;
    wz::ReleaseInfo info;
    info.available=true;
    info.current_version="1.1.0";
    info.latest_version="1.2.0";
    info.asset_name="fixture.exe";
    info.download_url="https://github.com/example/releases/fixture.exe";
    info.sha256_url="https://github.com/example/releases/SHA256SUMS";
    if (argc==3) {
        const std::wstring mode=argv[1];
        VERIFY(mode==L"--interrupt" || mode==L"--retry");
        fs::path testRoot(argv[2]);
        VERIFY(testRoot.is_absolute() && fs::is_regular_file(testRoot/L"fixture.marker"));
        mock::sandbox=testRoot.native();
        mock::reset(Fault::None);
        mock::body=std::string(4096,'w');
        mock::manifest=wz::Sha256Hex(reinterpret_cast<const uint8_t*>(mock::body.data()),mock::body.size())+
                       "  fixture.exe\n";
        fs::path verified;
        wz::Transfer attempt{{},[&](size_t,size_t) {
            if (mock::connects==2 && mode==L"--interrupt") ExitProcess(74);
        }};
        VERIFY(wz::DownloadAndVerifyInstaller(info,L"test",true,verified,error,"fixture",attempt));
        VERIFY(mode==L"--retry" && verified.parent_path().parent_path()==testRoot);
        VERIFY(wz::WriteFileString(testRoot/L"completed.txt",wz::WideToUtf8(verified.native())));
        return 0;
    }
    auto folder=fs::temp_directory_path()/(L"WinZero-transfer-"+std::to_wstring(GetCurrentProcessId())+
                                           L"-"+std::to_wstring(GetTickCount64()));
    VERIFY(fs::create_directory(folder));
    mock::sandbox=folder.native();
    mock::body=std::string(4096,'w');
    const auto sum=wz::Sha256Hex(reinterpret_cast<const uint8_t*>(mock::body.data()),mock::body.size());
    const auto neighbor=folder/L"neighbor.txt";
    VERIFY(wz::WriteFileString(neighbor,"untouched"));
    fs::path result;
    for (auto scenario:{"short","close","truncated","bad-hash","exception","before","after","locked","ok"}) {
        const std::string test=scenario;
        mock::reset(Fault::None);
        mock::disk=test=="short" ? Disk::Short : test=="close" ? Disk::Close :
                   test=="truncated" ? Disk::Broken : test=="locked" ? Disk::Locked : Disk::Normal;
        mock::manifest=((test=="bad-hash" || test=="locked") ? std::string(64,'0'):sum)+"  fixture.exe\n";
        std::stop_source interrupt;
        if (test=="before") interrupt.request_stop();
        wz::Transfer request{interrupt.get_token(),[&](size_t,size_t) {
            if (mock::connects!=2) return;
            if (test=="exception") throw std::runtime_error("interrupted");
            if (test=="after") interrupt.request_stop();
        }};
        result=neighbor;
        bool ok=wz::DownloadAndVerifyInstaller(info,L"test",true,result,error,"fixture",request);
        VERIFY(!mock::handles && ok==(test=="ok"));
        if (ok) {
            std::vector<uint8_t> bytes;
            VERIFY(error.empty() && result.parent_path().parent_path()==folder);
            VERIFY(wz::ReadFileBytes(result,bytes) && wz::Sha256Hex(bytes.data(),bytes.size())==sum);
            VERIFY(fs::remove(result) && fs::remove(result.parent_path()));
        } else {
            VERIFY(result.empty() && !error.empty());
            if (test=="locked") {
                VERIFY(error.contains("Cannot remove"));
                for (auto& f:fs::directory_iterator(folder)) if (f.is_directory()) {
                    VERIFY(fs::remove(f.path()/L"fixture.exe") && fs::remove(f.path()));
                    break;
                }
            }
        }
        VERIFY(std::distance(fs::directory_iterator(folder),fs::directory_iterator())==1);
        std::vector<uint8_t> bytes;
        VERIFY(wz::ReadFileBytes(neighbor,bytes) && std::string(bytes.begin(),bytes.end())=="untouched");
    }
    VERIFY(fs::remove(neighbor) && fs::remove(folder));
}
