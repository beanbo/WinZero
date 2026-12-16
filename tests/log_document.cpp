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
    VERIFY(Build(*index,{},PageRows) && index->Count()==256);
    VERIFY(Build(*index,{}) && index->Count()==5003);
    VERIFY(index->offsets[1]==65541 && index->offsets[2]==131071);
    Page page;
    VERIFY(LoadPage(page,index,0,true,{}));
    VERIFY(page.Read(0,{}).label=="последняя" && page.Read(1,{}).label=="source 4999");
    VERIFY(LoadPage(page,index,2,false,{}) && page.Read(2,{}).label=="needle");
    auto filtered=std::make_shared<Index>();
    filtered->file=index->file;
    VERIFY(Build(*filtered,{},SIZE_MAX,"needle") && filtered->Count()==295);
    VERIFY(filtered->source && !filtered->source->filtered &&
           filtered->source->Count()==5003 && filtered->source->offsets==index->offsets);
    auto reuse=std::make_shared<Index>();
    double firstMatch=-1;
    VERIFY(Filter(*reuse,index,"needle",{},firstMatch) && firstMatch>=0);
    VERIFY(reuse->matches.size()==295);
    for (size_t i=0;i<295;++i) VERIFY(reuse->matches[i]==3+i*17);
    VERIFY(reuse->matches==filtered->matches && &reuse->Lines()==&index->offsets);
    VERIFY(LoadPage(page,reuse,0,true,{}) && page.Read(0,{}).id==5001);
    VERIFY(LoadPage(page,filtered,0,true,{}));
    VERIFY(page.Read(0,{}).id==5001 && page.Read(0,{}).label=="needle" && page.Find(5001)==0);
    std::stop_source stop;
    stop.request_stop();
    VERIFY(LoadPage(page,index,0,false,stop.get_token())==Failed(Problem::Cancelled) && page.Read(0,{}).id==5001);
    for (unsigned workers:{1u,2u,8u}) {
        wz::WindowsExecutor executor(workers);
        std::atomic<int> hits=0;
        VERIFY(executor.Run(5000,[&](size_t begin,size_t end,std::stop_token) {
            for (;begin<end;++begin) if (filtered->Find(begin+3,false)) ++hits;
        }));
        VERIFY(hits==295);
    }
    VERIFY(wz::WriteFileString(path,"bad\xff"));
    VERIFY(!LoadPage(page,index,0,false,{}));
    index=std::make_shared<Index>();
    index->file=std::make_shared<wz::BlockReader>(path);
    VERIFY(Build(*index,{})==Failed(Problem::Encoding));
    std::string boundary(MaxLine-1,'a');
    boundary+="\nneedle needle\r\nneedle";
    VERIFY(wz::WriteFileString(path,boundary));
    index->file=std::make_shared<wz::BlockReader>(path);
    VERIFY(Build(*index,{}) && index->Count()==3 && index->offsets[1]==MaxLine);
    VERIFY(Filter(*reuse,index,"needle",{},firstMatch) && reuse->matches==std::vector<uint64_t>({2,3}));
    VERIFY(Filter(*reuse,index,"missing",{},firstMatch) && !reuse->Count());
    VERIFY(Filter(*reuse,index,"\n",{},firstMatch)==Failed(Problem::Query));
    VERIFY(Filter(*reuse,index,"a",stop.get_token(),firstMatch)==Failed(Problem::Cancelled));
    VERIFY(wz::WriteFileString(path,std::string(MaxLine+1,'a')));
    index->file=std::make_shared<wz::BlockReader>(path);
    VERIFY(Build(*index,{})==Failed(Problem::LineLimit));
    std::string split((2u<<20)-2,'z');
    split+="😀\r\n";
    split.append((2u<<20)-5,'b');
    split+="\r\nneedle";
    VERIFY(wz::WriteFileString(path,split));
    index->file=std::make_shared<wz::BlockReader>(path);
    VERIFY(Build(*index,{}) && index->Count()==3 && index->offsets[2]==(4u<<20)+1);
    VERIFY(Filter(*reuse,index,"😀",{},firstMatch) && reuse->matches==std::vector<uint64_t>({1}));
    VERIFY(wz::WriteFileString(path,""));
    index->file=std::make_shared<wz::BlockReader>(path);
    VERIFY(Build(*index,{}) && index->Count()==0);
    VERIFY(DeleteFileW(path.c_str()));
    index->file=std::make_shared<wz::BlockReader>(path);
    VERIFY(Build(*index,{})==Failed(Problem::Open,0,index->file->Error()));
    for (size_t n=0;n<100;++n) {
        std::string sample(n,'x');
        for (size_t i=3;i<n;i+=11) sample[i]='y';
        for (std::string_view word:{"x","y","xx","xyx","xyy","xxxxxx","xxxxxxxxxxxx",""}) {
            for (size_t i=0;i<=n+1;++i) VERIFY(FindLiteral(sample,word,i)==sample.find(word,i));
        }
    }
    Lane visible,background;
    struct Capture {
        Lane* owner;
        int* releases;
        ~Capture() { ++*releases;owner->Cancel(); }
    };
    int retired=0;
    visible.Submit([lease=std::unique_ptr<Capture>(new Capture{&visible,&retired})](std::stop_token){});
    visible.Cancel();
    visible.Cancel();
    VERIFY(retired==1);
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
    visible.Submit([&,x=std::make_unique<int>(1)](std::stop_token){ ready+=*x; });
    for(int i=0;!ready && i<1000;++i) Sleep(1);
    VERIFY(ready==1 && !stopped);
    background.Cancel();
    for(int i=0;!stopped && i<1000;++i) Sleep(1);
    VERIFY(stopped==1);
    std::puts("UTF-8, range boundaries, ordering, stable IDs, search, stale page, lane cancellation OK");
}
