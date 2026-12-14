#include "winzero/blocks.h"
#include "winzero/base.h"
#include <windows.h>
#include <winioctl.h>
#include <cstdio>

#define VERIFY(x) do { if (!(x)) { std::fprintf(stderr,"line %d %s\n",__LINE__,#x); return 1; } } while(false)

int main() {
    using namespace wz;
    auto name=std::filesystem::temp_directory_path() / (L"Block-test-"+std::to_wstring(GetCurrentProcessId()));
    VERIFY(!std::filesystem::exists(name) && BlockReader(name).Error());
    auto file=CreateFileW(name.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    VERIFY(file!=INVALID_HANDLE_VALUE);
    DWORD actual{};
    VERIFY(DeviceIoControl(file,FSCTL_SET_SPARSE,nullptr,0,nullptr,0,&actual,nullptr));
    LARGE_INTEGER at{};
    at.QuadPart=(8ll<<30)-65536;
    std::vector<uint8_t> tail(65536,0x71), result(65537,0);
    tail.back()=0x31;
    VERIFY(SetFilePointerEx(file,at,nullptr,FILE_BEGIN) && WriteFile(file,tail.data(),65536,&actual,nullptr));
    VERIFY(actual==65536 && CloseHandle(file));
    BlockReader reader(name);
    VERIFY(!reader.Error() && reader.Size()==(8ull<<30) && reader.Current());
    auto r=reader.Read(at.QuadPart,result);
    VERIFY(r.state==ReadState::End && r.bytes==65536 && !result.back() && std::equal(tail.begin(),tail.end(),result.begin()));
    VERIFY(reader.Read(UINT64_MAX,result).state==ReadState::End);
    std::stop_source source;
    auto buf=std::span(result).first(1024);
    VERIFY(reader.Walk(0,{},{}).state==ReadState::Error);
    auto cancel=reader.Walk(at.QuadPart,buf,[&](uint64_t,auto) {source.request_stop();return true;},source.get_token());
    VERIFY(cancel.state==ReadState::Cancelled && cancel.bytes==1024);
    VERIFY(reader.Read(0,buf,source.get_token()).state==ReadState::Cancelled);
    size_t chunks=0;
    auto full=reader.Walk(at.QuadPart,buf,[&](uint64_t pos,auto bytes) {
        ++chunks;
        return std::equal(bytes.begin(),bytes.end(),tail.data()+(pos-at.QuadPart));
    });
    VERIFY(full.state==ReadState::End && full.bytes==65536 && chunks==64);
    VERIFY(WriteFileString(name,"new") && !reader.Current());
    VERIFY(reader.Read(0,buf).state==ReadState::Changed);
    BlockReader replacement(name);
    VERIFY(replacement.Read(0,buf).bytes==3 && result[0]=='n');
    VERIFY(DeleteFileW(name.c_str()));
    std::puts("8 GiB, exact tail, EOF, cancelled walk, replacement: OK");
}
