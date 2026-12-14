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
    *(DWORD*)out=fault==Fault::ShortRead ? 4 : 3;
    return TRUE;
}
BOOL Read(HINTERNET,LPVOID data,DWORD capacity,LPDWORD n) {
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
#include "../modules/updater/src/updater.cpp"

#define VERIFY(x) do { if (!(x)) { fprintf(stderr,"Line %d: %s\n",__LINE__,#x); return 1; } } while(false)

int main() {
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
}
