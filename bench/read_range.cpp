// Warm fixed-range experiment. Both paths open, copy to owned storage, and close on every request.
#include "winzero/base.h"
#include <windows.h>
#include <winioctl.h>
#include <algorithm>
#include <array>
#include <cstdio>

namespace {
constexpr DWORD block=65536;
constexpr uint64_t offset=(8ull<<30)-block;

bool Mapped(const std::filesystem::path& path, std::vector<uint8_t>& out) {
    HANDLE file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,
                            nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (file==INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool ok=GetFileSizeEx(file,&size) && (uint64_t)size.QuadPart==offset+block;
    HANDLE mapping=ok ? CreateFileMappingW(file,nullptr,PAGE_READONLY,0,0,nullptr) : nullptr;
    auto view=mapping ? MapViewOfFile(mapping,FILE_MAP_READ,(DWORD)(offset>>32),(DWORD)(offset&0xffffffffull),block) : nullptr;
    if (view) {
        auto bytes=static_cast<const uint8_t*>(view);
        std::vector<uint8_t>(bytes,bytes+block).swap(out);
        ok=UnmapViewOfFile(view)!=FALSE;
    } else ok=false;
    if (mapping && !CloseHandle(mapping)) ok=false;
    return CloseHandle(file) && ok;
}

bool Compare(const std::filesystem::path& path, const std::vector<uint8_t>& expected) {
    std::array<double,100> measurements[2]{};
    std::vector<uint8_t> data;
    for (int pair=0;pair<110;++pair) {
        for (int lane=0;lane<2;++lane) {
            int method=(pair+lane)%2;
            auto begin=wz::MonotonicSec();
            bool ok=method ? Mapped(path,data) : wz::ReadFileRange(path,offset,block,data);
            double us=1e6*(wz::MonotonicSec()-begin);
            if (!ok || data!=expected) return false;
            if (pair>=10) measurements[method][pair-10]=us;
            // A successful no-op must not inherit the previous sample's bytes.
            data.clear();
        }
    }
    for (int method=0;method<2;++method) {
        auto& m=measurements[method];
        std::sort(m.begin(),m.end());
        std::printf("%s pairs=100 bytes=%lu offset=%llu p50_us=%.3f p95_us=%.3f\n",
                    method ? "mapped" : "range",block,offset,(m[49]+m[50])*.5,m[94]);
    }
    return true;
}
}

int main() {
    auto path=std::filesystem::temp_directory_path() /
        (L"WinZero-range-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
    std::vector<uint8_t> expected(block);
    for (DWORD i=0;i<block;++i) expected[i]=(uint8_t)(i*149u+(i>>8));
    HANDLE file=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (file==INVALID_HANDLE_VALUE) return 1;
    DWORD transferred{};
    LARGE_INTEGER position{};
    position.QuadPart=(LONGLONG)offset;
    bool ok=DeviceIoControl(file,FSCTL_SET_SPARSE,nullptr,0,nullptr,0,&transferred,nullptr) &&
            SetFilePointerEx(file,position,nullptr,FILE_BEGIN) &&
            WriteFile(file,expected.data(),block,&transferred,nullptr) && transferred==block;
    ok=CloseHandle(file) && ok && Compare(path,expected);
    if (!DeleteFileW(path.c_str())) return 3;
    return ok ? 0 : 2;
}
