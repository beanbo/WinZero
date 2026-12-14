// The same writer with deterministic failures. Only paths under a new temporary directory are used.
#include "winzero/base.h"
#include <windows.h>
#include <cstdio>

namespace mock {
enum class Failure { None, Create, Partial, FullDisk, Close, Flush, Replace };
Failure fault{};
HANDLE Create(LPCWSTR path,DWORD flags,DWORD share,LPSECURITY_ATTRIBUTES attrs,DWORD creation,DWORD mode,HANDLE model) {
    if (creation==CREATE_NEW && fault==Failure::Create) { SetLastError(ERROR_ACCESS_DENIED); return INVALID_HANDLE_VALUE; }
    return CreateFileW(path,flags,share,attrs,creation,mode,model);
}
BOOL Write(HANDLE f,LPCVOID data,DWORD count,LPDWORD bytes,LPOVERLAPPED overlap) {
    if (fault==Failure::FullDisk) { SetLastError(ERROR_DISK_FULL); return FALSE; }
    if (fault==Failure::Partial && count>1) count/=2;
    return WriteFile(f,data,count,bytes,overlap);
}
BOOL Close(HANDLE h) { return CloseHandle(h) && fault!=Failure::Close; }
BOOL Flush(HANDLE h) { return fault!=Failure::Flush && FlushFileBuffers(h); }
BOOL Replace(LPCWSTR source,LPCWSTR dest,DWORD flags) {
    if (fault==Failure::Replace) { SetLastError(ERROR_WRITE_FAULT); return FALSE; }
    return MoveFileExW(source,dest,flags);
}
}
#define CreateFileW mock::Create
#define WriteFile mock::Write
#define CloseHandle mock::Close
#define FlushFileBuffers mock::Flush
#define MoveFileExW mock::Replace
#include "../core/src/base.cpp"

#define VERIFY(x) do { if (!(x)) { fprintf(stderr,"Line %d: %s\n",__LINE__,#x); return 1; } } while(false)
int main() {
    using mock::Failure;
    auto folder=std::filesystem::temp_directory_path()/(L"WinZero.IO."+std::to_wstring(GetCurrentProcessId()));
    VERIFY(CreateDirectoryW(folder.c_str(),nullptr));
    auto dest=folder/L"user.ini";
    auto other=folder/L"user.ini.tmp";
    VERIFY(wz::WriteFileString(dest,"old") && wz::WriteFileString(other,"unrelated"));
    for (auto fault : {Failure::Create,Failure::FullDisk,Failure::Close,Failure::Flush,Failure::Replace,Failure::Partial}) {
        mock::fault=fault;
        bool ok=wz::WriteFileBytes(dest,"complete",8,wz::WriteMode::Flush);
        mock::fault=Failure::None;
        std::string value;
        VERIFY(ok==(fault==Failure::Partial));
        VERIFY(wz::ReadFileString(dest,value) && value==(ok ? "complete" : "old"));
        VERIFY(wz::ReadFileString(other,value) && value=="unrelated");
    }
    VERIFY(DeleteFileW(other.c_str()) && DeleteFileW(dest.c_str()) && RemoveDirectoryW(folder.c_str()));
}
