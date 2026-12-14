#include "document.h"
#include "lane.h"
#include "winzero/runtime.h"
#include <atomic>
#include <cstdio>
#include <thread>
#define VERIFY(x) do { if (!(x)) { std::fprintf(stderr,"line %d %s\n",__LINE__,#x); return 1; } } while(false)

int main() {
    using namespace viewer;
    auto path=std::filesystem::temp_directory_path() / (L"WinZero-Журнал-"+std::to_wstring(GetCurrentProcessId()));
    VERIFY(!std::filesystem::exists(path));
    std::string text=std::string(65535,'a')+"😀\r\n"+std::string(65528,'b')+"\r\n";
    for (int i=0;i<5000;++i) text+=i%17==0 ? "needle\r\n" : "source "+std::to_string(i)+"\n";
    text+="последняя";
    VERIFY(wz::WriteFileString(path,text));
    auto index=std::make_shared<Index>();
    index->file=std::make_shared<wz::BlockReader>(path);
    VERIFY(Build(*index,{},PageRows).empty() && index->Count()==256);
    VERIFY(Build(*index,{}).empty() && index->Count()==5003);
    VERIFY(index->offsets[1]==65541 && index->offsets[2]==131071);
    Page page;
    VERIFY(LoadPage(page,index,0,true,{}).empty());
    VERIFY(page.Read(0,{}).label=="последняя" && page.Read(1,{}).label=="source 4999");
    VERIFY(LoadPage(page,index,2,false,{}).empty() && page.Read(2,{}).label=="needle");
    auto filtered=std::make_shared<Index>();
    filtered->file=index->file;
    VERIFY(Build(*filtered,{},SIZE_MAX,"needle").empty() && filtered->Count()==295);
    VERIFY(filtered->source && !filtered->source->filtered &&
           filtered->source->Count()==5003 && filtered->source->offsets==index->offsets);
    auto reuse=std::make_shared<Index>();
    double firstMatch=0;
    VERIFY(Filter(*reuse,index,"needle",{},firstMatch).empty() && firstMatch>0);
    VERIFY(reuse->matches==filtered->matches && &reuse->Lines()==&index->offsets);
    VERIFY(LoadPage(page,reuse,0,true,{}).empty() && page.Read(0,{}).id==5001);
    VERIFY(LoadPage(page,filtered,0,true,{}).empty());
    VERIFY(page.Read(0,{}).id==5001 && page.Read(0,{}).label=="needle" && page.Find(5001)==0);
    std::stop_source stop;
    stop.request_stop();
    VERIFY(LoadPage(page,index,0,false,stop.get_token())=="Cancelled" && page.Read(0,{}).id==5001);
    for (unsigned workers:{1u,2u,8u}) {
        wz::WindowsExecutor executor(workers);
        std::atomic<int> hits=0;
        VERIFY(executor.Run(5000,[&](size_t begin,size_t end,std::stop_token) {
            for (;begin<end;++begin) if (filtered->Find(begin+3,false)) ++hits;
        }));
        VERIFY(hits==295);
    }
    VERIFY(wz::WriteFileString(path,"bad\xff"));
    VERIFY(!LoadPage(page,index,0,false,{}).empty());
    index=std::make_shared<Index>();
    index->file=std::make_shared<wz::BlockReader>(path);
    VERIFY(Build(*index,{}).starts_with("Invalid UTF-8"));
    VERIFY(wz::WriteFileString(path,""));
    index->file=std::make_shared<wz::BlockReader>(path);
    VERIFY(Build(*index,{}).empty() && index->Count()==0);
    VERIFY(DeleteFileW(path.c_str()));
    index->file=std::make_shared<wz::BlockReader>(path);
    VERIFY(Build(*index,{}).starts_with("Cannot open"));
    Lane visible,background;
    std::jthread a([&](std::stop_token s){visible.Run(s);});
    std::jthread b([&](std::stop_token s){background.Run(s);});
    std::atomic<int> started=0,stopped=0,ready=0;
    background.Submit([&](std::stop_token s){
        ++started;
        while (!s.stop_requested()) Sleep(1);
        ++stopped;
    });
    for(int i=0;!started && i<1000;++i) Sleep(1);
    VERIFY(started==1);
    visible.Submit([&](std::stop_token){++ready;});
    for(int i=0;!ready && i<1000;++i) Sleep(1);
    VERIFY(ready==1 && !stopped);
    background.Cancel();
    for(int i=0;!stopped && i<1000;++i) Sleep(1);
    VERIFY(stopped==1);
    std::puts("UTF-8, range boundaries, ordering, stable IDs, search, stale page, lane cancellation OK");
}
