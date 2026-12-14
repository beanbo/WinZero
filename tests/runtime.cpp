#include "simulation.h"
#include <windows.h>
#include <winioctl.h>
#include <cstdio>
#define VERIFY(x) do { if (!(x)) { fprintf(stderr,"Line %d: %s\n",__LINE__,#x); return 1; } } while(false)

int main() {
    using namespace std::chrono_literals;
    wz::FixedStep timer(50ms);
    VERIFY(timer.Advance(60s,1000)==1000 && timer.Debt()==200 && timer.Advance(0s,200)==200);
    std::array<uint64_t,10000> hashes{};
    wz::Scratch memory(128);
    wz::Snapshots<uint64_t,2> frames;
    auto one = frames.Publish(10);
    auto lease = frames.Acquire(one);
    auto two = frames.Publish(20);
    auto second = frames.Acquire(two);
    VERIFY(lease && second && !frames.Publish(30));
    second.reset();
    VERIFY(frames.Publish(40) && !frames.Acquire(two) && *lease==10);
    std::stop_source stop;
    stop.request_stop();
    for (auto workers : {1u,2u,8u}) {
        wz::WindowsExecutor executor(workers);
        demo::Simulation scene;
        VERIFY(!executor.Run(1,[](size_t,size_t,std::stop_token){},stop.get_token()));
        for (size_t i=0;i<hashes.size();++i) {
            memory.Reset();
            VERIFY(memory.Take(128).size()==128 && memory.Take(1).empty());
            const auto h = scene.Step(executor,demo::replay);
            if (workers==1) hashes[i]=h;
            VERIFY(h && hashes[i]==h);
        }
        printf("%u workers: %016llx\n",workers,hashes.back());
    }
    demo::Simulation altered;
    wz::WindowsExecutor serial;
    const demo::Command other[] = {{5,14}};
    for (size_t i=0;i<=5;++i) VERIFY((altered.Step(serial,other)!=hashes[i]) == (i==5));
    std::array<wz::TraceEvent,2> events{};
    wz::TraceBuffer trace(events);
    trace.Record({}); trace.Record({}); trace.Record({});
    VERIFY(trace.Events().size()==2 && trace.Dropped()==1);
    auto tmp = std::filesystem::temp_directory_path() / (L"wz-sparse-"+std::to_wstring(GetCurrentProcessId()));
    HANDLE file = CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    VERIFY(file!=INVALID_HANDLE_VALUE);
    DWORD actual{};
    VERIFY(DeviceIoControl(file,FSCTL_SET_SPARSE,nullptr,0,nullptr,0,&actual,nullptr));
    LARGE_INTEGER offset{};
    offset.QuadPart = (8ll<<30)-65536;
    std::vector<uint8_t> last(65536,77), read;
    VERIFY(SetFilePointerEx(file,offset,nullptr,FILE_BEGIN) && WriteFile(file,last.data(),65536,&actual,nullptr));
    CloseHandle(file);
    VERIFY(wz::ReadFileRange(tmp,offset.QuadPart,65536,read) && read==last);
    VERIFY(!wz::ReadFileRange(tmp,offset.QuadPart,65537,read) && read==last);
    VERIFY(!wz::ReadFileRange(tmp,0,10,read,stop.get_token()));
    VERIFY(DeleteFileW(tmp.c_str()));
}
