#include "document.h"
#include "lane.h"
#include "probe.h"
#include "winzero/dialogs.h"
#include "winzero/decoder.h"
#include "winzero/open_request.h"
#include "winzero/region.h"
#include "winzero/table.h"
#include <chrono>
#include <cmath>

namespace viewer {
constexpr int SearchEdit=401, List=402, Bar=403;
constexpr UINT StartNext=WM_APP+802;
constexpr float Header=80, Body=112;
constexpr int RowHeight=28;

class Viewer final : public wz::RegionWindow {
    using Image=std::shared_ptr<const wz::RgbaImage>;
    using Icons=std::unordered_map<uint64_t,Image>;
    wz::VirtualTable table_{{{L"LINE",120},{L"TIME",145},{L"LEVEL",104},{L"MESSAGE",630}}};
    wz::PreviewCache cache_;
    Lane pages_,indexer_,previews_;
    Page page_;
    std::shared_ptr<const Index> index_;
    std::filesystem::path pictures_;
    std::string file_,filter_,message_="Open a UTF-8 log or drop it here";
    std::string ticket_,painted_;
    std::deque<wz::OpenRequest> requests_;
    wz::OpenHistory history_;
    uint64_t generation_=0,view_=0,request_=0,images_=0;
    bool reverse_=false,indexed_=false,ready_=false;
    HWND search_{},bar_{};
    size_t wanted_=0,paintedTop_=0;
    float pan_=0;
    Icons icons_;
    std::filesystem::path report_;
    uint64_t stale_=0,accepted_=0,shown_=0,actions_=0;
    DWORD pause_=0;
    static constexpr size_t WindowRows=PageRows-48;

    size_t Capacity() {
        return std::clamp<size_t>((size_t)std::ceil(std::max(1.f,GetCanvas().HeightDip()-Body)/RowHeight),1,WindowRows);
    }
    void Layout() {
        if (!search_) return;
        auto& c=GetCanvas();
        Edits().SetBoundsDip(search_,c.WidthDip()-481,28,187,19,true);
        const auto top=(int)std::lround(Body*DpiScale());
        const auto size=GetSystemMetricsForDpi(SM_CXVSCROLL,GetDpiForWindow(Handle()));
        table_.ReserveRight(size);
        SetWindowPos(bar_,HWND_TOP,c.WidthPx()-size,top,size,std::max(0,c.HeightPx()-top),SWP_NOACTIVATE);
    }
    void Scrollbar() {
        if (!bar_) return;
        SCROLLINFO info{};
        info.cbSize=sizeof(info);
        info.fMask=SIF_RANGE|SIF_PAGE|SIF_POS|SIF_DISABLENOSCROLL;
        info.nMax=(int)std::min<size_t>(table_.Count()?table_.Count()-1:0,INT_MAX);
        info.nPage=(UINT)Capacity();
        info.nPos=(int)std::min<size_t>(table_.First(),INT_MAX);
        SetScrollInfo(bar_,SB_CTL,&info,TRUE);
    }
    void Notice(std::string text) {
        message_=std::move(text);
        InvalidateRegion({0,0,GetCanvas().WidthPx(),(LONG)std::lround(Header*DpiScale())});
    }
    void Resolve(wz::OpenStatus state) {
        if (ticket_.empty()) return;
        history_.Resolve(ticket_,state);
        if (state==wz::OpenStatus::Shown) ++shown_;
        ticket_.clear();
        if (!requests_.empty()) PostMessageW(Handle(),StartNext,0,0);
    }
    void Next() {
        if (requests_.empty() || !ticket_.empty()) return;
        auto cmd=std::move(requests_.front());
        requests_.pop_front();
        Open(cmd.path,cmd.id);
    }
    bool Enqueue(wz::OpenRequest command) {
        auto check=history_.Accept(command);
        if (check.accepted) {
            ++accepted_;
            requests_.push_back(std::move(command));
            PostMessageW(Handle(),StartNext,0,0);
        }
        return check.status!=wz::OpenStatus::Conflict && check.status!=wz::OpenStatus::Busy;
    }
    void Fail(const std::string& reason) {
        Controls();
        Resolve(wz::OpenStatus::Failed);
        Notice(reason);
        if (probe.enabled) RequestQuit();
    }
    void Open(const std::string& path,std::string id={}) {
        if (path.empty()) { Fail("Empty file name"); return; }
        Resolve(wz::OpenStatus::Cancelled);
        ticket_=std::move(id);
        const auto gen=++generation_;
        ++request_;
        ++view_;
        ++images_;
        pages_.Cancel();
        indexer_.Cancel();
        previews_.Cancel();
        icons_.clear();
        filter_.clear();
        if (search_) Edits().SetUtf8(search_,"");
        file_=path;
        indexed_=reverse_=false;
        page_={};
        index_.reset();
        table_.Select({});
        table_.Show(page_,0,0,view_);
        wanted_=0;
        Scrollbar();
        message_="Reading first page…";
        SetTitle("Log viewer  •  "+path);
        Invalidate();
        auto send=GetUiSender();
        pages_.Submit([this,send,gen,path](std::stop_token stop) {
            auto preview=std::make_shared<Index>();
            preview->file=std::make_shared<wz::BlockReader>(wz::Utf8ToWide(path));
            Page data;
            auto result=Build(*preview,stop,PageRows);
            if (result) result=LoadPage(data,preview,0,false,stop);
            if (stop.stop_requested()) return;
            send([this,gen,data=std::move(data),preview,result]() mutable {
                if (gen!=generation_) { ++stale_;return; }
                if (!result) { Fail(result.error().Message()); return; }
                page_=std::move(data);
                index_=preview;
                if (!Present(0,true)) {Fail("Page could not be shown");return;}
                message_=index_->Count() ? "Indexing…  /  scroll is available" : "Empty file";
                Invalidate();
                UpdateWindow(Handle());
                if (index_->Count() && paintedTop_!=0) { Fail("Unexpected first row");return; }
                if (probe.enabled) {
                    if (!probe.Painted(paintedTop_,painted_)) { Fail("No visible line");return; }
                    SendMessageW(Handle(),WM_MOUSEWHEEL,MAKEWPARAM(0,(WORD)-WHEEL_DELTA),0);
                    UpdateWindow(Handle());
                    if (!probe.Painted(paintedTop_,painted_)) { Fail("Scroll action was ignored");return; }
                }
                IndexFile({});
                Controls();
                Resolve(wz::OpenStatus::Shown);
                if (!ready_) { ready_=true;MarkReady(); }
            },false);
        });
    }

    void IndexFile(std::string filter) {
        if (!index_) return;
        filter_=std::move(filter);
        indexed_=false;
        const auto source=index_->file;
        auto complete=index_->source ? index_->source : index_;
        if (complete->filtered || complete->offsets.back()!=source->Size()) complete.reset();
        const auto serial=++indexSerial_;
        const auto gen=generation_;
        auto send=GetUiSender();
        auto delay=filter_.empty()?(probe.enabled?probe.delay:pause_):0;
        indexer_.Submit([this,send,source,complete,gen,serial,query=filter_,delay](std::stop_token stop) {
            if (delay) {
                std::mutex m;
                std::unique_lock lock(m);
                std::condition_variable_any wait;
                wait.wait_for(lock,stop,std::chrono::milliseconds(delay),[]{return false;});
            }
            if (stop.stop_requested()) return;
            const double startedAt=wz::MonotonicSec();
            auto next=std::make_shared<Index>();
            next->file=source;
            double firstMatchTime=0;
            Result result;
            if (complete && !query.empty()) result=Filter(*next,complete,query,stop,firstMatchTime);
            else if (!complete) result=Build(*next,stop,SIZE_MAX,query,&firstMatchTime);
            else if (!source->Current()) result=Failed(Problem::Changed);
            std::shared_ptr<const Index> output=(complete && query.empty()) ? complete : next;
            std::string last;
            if (result && output->Count() && probe.enabled && !output->filtered) {
                Page end;
                result=LoadPage(end,output,output->Count()-1,false,stop,1);
                if (result) last=end.content.front();
            }
            if (stop.stop_requested()) return;
            const double finishedAt=wz::MonotonicSec();
            send([this,next=output,gen,serial,result,last,firstMatchTime,startedAt,finishedAt] {
                if (gen!=generation_ || serial!=indexSerial_) { ++stale_;return; }
                if (!result) { Fail(result.error().Message());return; }
                if (probe.enabled && !next->filtered) {
                    probe.Indexed(next->Count(),last,(finishedAt-startedAt)*1000);
                    // The next query must see the completed index, just like an interactive search.
                    index_=next;
                    IndexFile("needle");
                    return;
                }
                if (probe.enabled) {
                    if (next->matches.empty() || !next->source) { Fail("No search results");return; }
                    probe.Matched(next->matches.front(),firstMatchTime,next->matches.size(),
                        next->io.bytes+next->source->io.bytes,next->io.reads+next->source->io.reads,next->Bytes(),
                        (finishedAt-startedAt)*1000,finishedAt);
                }
                auto anchor=table_.Visible(0);
                auto first=anchor ? next->Find(anchor->id,reverse_) : std::nullopt;
                if (table_.Selected()) {
                    auto pos=next->Find(*table_.Selected(),reverse_);
                    if (pos && (!first || *pos<*first || *pos>=*first+Capacity())) first=pos;
                }
                pages_.Cancel();
                ++request_;
                index_=next;
                indexed_=true;
                ++view_;
                message_=std::to_string(next->Count())+(filter_.empty()?" lines":" matches");
                if (table_.Selected() && !next->Find(*table_.Selected(),reverse_))
                    message_+="  /  selection hidden by filter";
                Jump(first.value_or(0),true);
            },false);
        });
    }
    uint64_t indexSerial_=0;
    bool Present(size_t first,bool full) {
        auto prior=table_.First();
        if (!table_.Show(page_,first,Capacity(),view_)) return false;
        wanted_=first;
        Scrollbar();
        if (full || prior==first || !table_.Count()) Invalidate();
        else ScrollRegion((double(prior)-double(first))*RowHeight);
        if (!probe.enabled) IconsForView();
        return true;
    }
    void Jump(size_t first,bool reset=false) {
        if (!index_) return;
        auto count=index_->Count();
        first=std::min(first,count>Capacity()?count-Capacity():0);
        wanted_=first;
        const auto req=++request_;
        auto start=first-std::min<size_t>(16,first);
        if (page_.index==index_ && page_.reverse==reverse_ && page_.Covers(start,Capacity()+32)) {
            pages_.Cancel();
            if (!Present(first,reset)) Fail("Invalid visible range");
            return;
        }
        auto send=GetUiSender();
        const auto begin=first-std::min<size_t>(32,first);
        pages_.Submit([this,send,req,first,begin,rev=reverse_,source=index_](std::stop_token stop) {
            Page data;
            auto result=LoadPage(data,source,begin,rev,stop);
            if (stop.stop_requested()) return;
            send([this,data=std::move(data),result,req,first]() mutable {
                if (req!=request_) { ++stale_;return; }
                if (!result) { Fail(result.error().Message());return; }
                page_=std::move(data);
                if (!Present(first,true)) { Fail("Invalid page");return; }
                if (probe.enabled && index_->filtered) {
                    painted_.clear();
                    UpdateWindow(Handle());
                    const auto* row=table_.Visible(0);
                    probe.Finish(row ? row->id : 0,painted_);
                }
            },false);
        });
    }
    void Sort() {
        if (!index_) return;
        reverse_=!reverse_;
        ++view_;
        auto pos=table_.Selected()?index_->Find(*table_.Selected(),reverse_):std::nullopt;
        if (!pos && table_.Visible(0)) pos=index_->Find(table_.Visible(0)->id,reverse_);
        Jump(pos.value_or(0),true);
    }
    void Search() {
        if (!index_) return;
        Notice("Searching…");
        IndexFile(Edits().GetUtf8(search_));
    }
    void Choose() {
        auto file=wz::ChoosePath(Handle(),wz::DialogKind::Open,L"Open UTF-8 log");
        if (SUCCEEDED(file.status)) Open(wz::WideToUtf8(file.path.wstring()));
        else if (!file.Cancelled()) Notice("File dialog failed");
    }
    void IconsForView() {
        auto seq=++images_;
        std::vector<uint64_t> ids;
        for (size_t i=0;i<table_.VisibleCount();++i) ids.push_back(table_.Visible(i)->id);
        int target=std::max(1,(int)std::lround(16*DpiScale()));
        int dpi=(int)std::lround(96*DpiScale());
        auto send=GetUiSender();
        previews_.Submit([this,send,ids=std::move(ids),seq,target,dpi,dir=pictures_](std::stop_token stop) {
            Icons ready;
            std::optional<wz::ImageDecoder> decoder;
            if (!dir.empty()) decoder.emplace();
            for (auto id:ids) {
                if (stop.stop_requested()) return;
                unsigned n=(unsigned)(id%200);
                wz::PreviewKey key{"log-icon",n,target,target,dpi};
                auto image=cache_.Prepare(key,[dir,n,&decoder](std::stop_token cancel) {
                    wz::RgbaImage raw;
                    if (cancel.stop_requested()) return raw;
                    if (decoder && decoder->Decode(dir/(std::to_wstring(n)+L".png"),raw)) return raw;
                    // Compact deterministic category tiles when no thumbnail directory is provided.
                    raw={32,32,std::vector<uint8_t>(32*32*4),true,false};
                    for (int y=0;y<32;++y) for (int x=0;x<32;++x) {
                        auto b=&raw.bgra[(y*32+x)*4];
                        if ((x-15)*(x-15)+(y-15)*(y-15)>180) continue;
                        b[0]=(uint8_t)(150+n%90);
                        b[1]=(uint8_t)(110+(n*13)%135);
                        b[2]=(uint8_t)(60+(n*29)%170);
                        b[3]=255;
                    }
                    return raw;
                },stop);
                if (image) ready.emplace(id,std::move(image));
            }
            if (!stop.stop_requested()) send([this,seq,ready=std::move(ready)]() mutable {
                if (seq!=images_) {++stale_;return;}
                icons_=std::move(ready);
                InvalidateRegion({0,(LONG)std::lround(Body*DpiScale()),(LONG)std::lround(116*DpiScale()),
                                  GetCanvas().HeightPx()});
            },false);
        });
    }
    void Move(int64_t delta) {
        if (index_) Jump((size_t)std::max<int64_t>(0,(int64_t)wanted_+delta));
    }
    static LRESULT CALLBACK SearchKeys(HWND hwnd,UINT m,WPARAM key,LPARAM lp,UINT_PTR,DWORD_PTR data) {
        auto& self=*reinterpret_cast<Viewer*>(data);
        if (m==WM_SETFOCUS || m==WM_KILLFOCUS) self.Invalidate();
        if (m==WM_KEYDOWN && key==VK_RETURN) { self.Search();return 0; }
        if (m==WM_KEYDOWN && key==VK_ESCAPE) { SetFocus(self.Handle());return 0; }
        if (m==WM_CHAR && (key==VK_RETURN || key==VK_ESCAPE)) return 0;
        if (m==WM_NCDESTROY) RemoveWindowSubclass(hwnd,SearchKeys,1);
        return DefSubclassProc(hwnd,m,key,lp);
    }

public:
    bool started=false;
    Probe probe{*this};
    void Controls() {
        if (search_) return;
        search_=Edits().CreateEdit(SearchEdit,false,false,false,L"Search log  •  Ctrl+F");
        bar_=wz::AddControl(Handle(),Bar,wz::Control::Scrollbar,L"Scroll entries",{0,0,16,16});
        if (!search_ || !bar_ || !table_.Attach(Handle(),List) ||
            !SetWindowSubclass(search_,SearchKeys,1,reinterpret_cast<DWORD_PTR>(this))) {
            controlsFailed_=true;
            RequestQuit();
            return;
        }
        Layout();
        Scrollbar();
        Invalidate();
        probe.Controls();
    }
    bool controlsFailed_=false;
    void OnAfterFirstFrame() override {
        started=true;
        StartWorker([this](std::stop_token token){pages_.Run(token);});
        StartWorker([this](std::stop_token token){indexer_.Run(token);});
        StartWorker([this](std::stop_token token){previews_.Run(token);});
        auto& args=CliArgs();
        if (probe.Configure()) { Open(args[2]);return; }
        if (args.size()>1 && (args[1]=="--exercise" ||
            (args[1]=="--open" && !wz::OpenRequest::Parse({args.begin()+1,args.end()})))) {
            RequestQuit();
            return;
        }
        if (auto request=wz::OpenRequest::Parse({args.begin()+1,args.end()})) {
            Enqueue(*request);
            return;
        }
        std::string path;
        for (size_t i=1;i<args.size();++i) {
            auto& arg=args[i];
            if (arg=="--images" && i+1<args.size()) pictures_=wz::Utf8ToWide(args[++i]);
            else if (arg=="--stats" && i+1<args.size()) report_=wz::Utf8ToWide(args[++i]);
            else if (arg=="--delay-index" && i+1<args.size()) pause_=std::min<DWORD>(10000,std::strtoul(args[++i].c_str(),nullptr,10));
            else if (arg=="--full") ForceFullFrames(true);
            else if (!arg.starts_with("--")) path=arg;
            else if (arg=="--bench-out" && i+1<args.size()) ++i;
        }
        if (path.empty()) {Controls();ready_=true;MarkReady();Next();}
        else Open(path);
    }
    void OnDestroy() override {
        if (!report_.empty() && !std::filesystem::exists(report_)) {
            auto& stats=table_.Stats();
            char buf[1024]{};
            std::snprintf(buf,sizeof(buf),"{\"opened\":%llu,\"shown\":%llu,\"stale\":%llu,\"actions\":%llu,"
                "\"partial\":%llu,\"full\":%llu,\"reads\":%llu,\"paint_ms\":%.3f,\"provider_ms\":%.3f,"
                "\"generation\":%llu,\"cache_bytes\":%zu,\"index_bytes\":%zu,\"selected\":%llu}",
                accepted_,shown_,stale_,actions_,PartialFrames(),FullFrames(),stats.reads,stats.paint_ms,
                stats.provider_ms,generation_,cache_.Stats().resident,
                index_?index_->Bytes():0,
                table_.Selected().value_or(0));
            wz::WriteFileString(report_,buf);
        }
    }
    void OnFiles(const std::vector<std::wstring>& files) override {
        if (!files.empty()) Open(wz::WideToUtf8(files.front()));
    }
    bool OnSecondInstance(const std::vector<std::string>& args) override {
        if (auto request=wz::OpenRequest::Parse(args)) return Enqueue(*request);
        if (!started) return false;
        if (args.empty() || (args.size()==1 && args[0]=="--show")) { ShowAndRaise();return true; }
        if (args.size()!=1 || args[0].starts_with("--") || args[0].empty()) return false;
        Open(args[0]);
        ShowAndRaise();
        return true;
    }
    void OnResize(float,float) override {
        if (!started) return;
        Layout();
        if (index_) Jump(wanted_,true);
    }
    bool RegionMessage(UINT msg,WPARAM wp,LPARAM lp,LRESULT& out) override {
        out=0;
        if (msg==WM_COPYDATA && history_.Query(reinterpret_cast<const COPYDATASTRUCT*>(lp),out)) return true;
        if (msg==StartNext) { if (started) Next(); return true; }
        if (msg==WM_COMMAND && LOWORD(wp)==List && HIWORD(wp)==LBN_SELCHANGE && table_.PeerSelection()) {
            ++actions_;
            Invalidate();
            return true;
        }
        if (msg==WM_MOUSEWHEEL) {
            wheel_+=GET_WHEEL_DELTA_WPARAM(wp);
            int steps=wheel_/WHEEL_DELTA;
            wheel_%=WHEEL_DELTA;
            if (steps) Move(-2*steps);
            return true;
        }
        if (msg==WM_VSCROLL && bar_ && (HWND)lp==bar_) {
            switch(LOWORD(wp)) {
                case SB_LINEUP: Move(-1);break;
                case SB_LINEDOWN: Move(1);break;
                case SB_PAGEUP: Move(-(int64_t)Capacity());break;
                case SB_PAGEDOWN: Move((int64_t)Capacity());break;
                case SB_TOP:Jump(0);break;
                case SB_BOTTOM:Jump(SIZE_MAX);break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION: {
                    SCROLLINFO info{};
                    info.cbSize=sizeof(info);
                    info.fMask=SIF_TRACKPOS;
                    if (GetScrollInfo(bar_,SB_CTL,&info)) Jump((size_t)info.nTrackPos);
                    break;
                }
            }
            return true;
        }
        return false;
    }
    int wheel_=0;
    bool OnBenchAction() override {
        SendMessageW(Handle(),WM_KEYDOWN,VK_RIGHT,0);
        return pan_>0;
    }
    void OnKeyDown(UINT key) override {
        if (key=='O' && GetKeyState(VK_CONTROL)<0) {Choose();return;}
        if (key=='F' && GetKeyState(VK_CONTROL)<0) {SetFocus(search_);return;}
        if (key==VK_F3) {Search();return;}
        if (key==VK_F4) {Sort();return;}
        if (key==VK_LEFT || key==VK_RIGHT) {
            pan_=std::clamp(pan_+(key==VK_LEFT ? -48.f : 48.f),0.f,480.f);
            table_.Pan(pan_);
            ++view_;
            Invalidate();
            return;
        }
        if (key==VK_ESCAPE) {
            Edits().SetUtf8(search_,"");
            if (!filter_.empty()) Search();
            SetFocus(Handle());
            return;
        }
        if (!index_ || !index_->Count()) return;
        auto at=table_.Selected()?index_->Find(*table_.Selected(),reverse_).value_or(wanted_):wanted_;
        switch(key) {
            case VK_HOME:at=0;break;
            case VK_END:at=index_->Count()-1;break;
            case VK_UP:if(at)--at;break;
            case VK_DOWN:at=std::min(at+1,index_->Count()-1);break;
            case VK_PRIOR:at=at>Capacity()?at-Capacity():0;break;
            case VK_NEXT:at=std::min(at+Capacity(),index_->Count()-1);break;
            case VK_RETURN:SetFocus(table_.Peer());return;
            default:return;
        }
        ++actions_;
        table_.Select(index_->Id(at,reverse_));
        if (at<table_.First() || at>=table_.First()+Capacity()) Jump(at,true);
        else Invalidate();
    }
    wz::FrameKey RegionKey() const override {
        return {view_,0,table_.Selected().value_or(0),0};
    }
    RECT FixedOverlayPx() const override { return {0,0,32768,(LONG)std::lround(Body*DpiScale())}; }
    RECT ExpandDamage(RECT rect) const override {
        const auto top=FixedOverlayPx().bottom;
        const auto row=std::max(1L,std::lround(RowHeight*DpiScale()));
        if (rect.top>=top) rect.top=top+(rect.top-top)/row*row;
        if (rect.bottom>top) rect.bottom=top+((rect.bottom-top+row-1)/row)*row;
        return rect;
    }
    void VisibleHits(wz::UiContext& ui) override {
        if (!search_) return;
        auto w=ui.WidthDip();
        ui.AddHit(w-264,20,w-194,54,"Find",[this]{ Search(); });
        ui.AddHit(w-183,20,w-113,54,"Sort by line",[this]{ Sort(); });
        ui.AddHit(w-102,20,w-20,54,"Open file",[this]{ Choose(); });
        ui.AddHit(0,Header,120,Body,"Reverse line order",[this]{Sort();});
    }
    void PaintArea(wz::Canvas& c,const RECT& dirty) override {
        float w=c.WidthDip();
        auto& t=GetTheme();
        if (dirty.top<Header*c.Scale()) {
            Shell(c);
            c.FillRoundRect(w-494,20,w-280,54,6,t.surface2);
            c.StrokeRoundRect(w-494,20,w-280,54,6,1,GetFocus()==search_?t.accent:t.border);
            c.DrawTextUtf8(message_,42,49,w-550,21,13,indexed_?t.success:t.text2);
            auto button=[&](std::string name,std::string label,float left,float right,bool accent) {
                c.FillRoundRect(left,20,right,54,6,GetUi().IsHovered(name)?t.surface_hover:accent?0x55d7b1:t.surface2);
                c.DrawTextUtf8(label,left,28,right-left,22,14,
                    accent && !GetUi().IsHovered(name)?0x0b1919:t.text,true,wz::Canvas::Align::Center);
            };
            button("Find","Find",w-264,w-194,false);
            button("Sort by line",reverse_?"↓  Sort":"↑  Sort",w-183,w-113,false);
            button("Open file","Open",w-102,w-20,true);
        }
        if (probe.enabled && table_.Visible(0)) {
            paintedTop_=table_.First();
            painted_=table_.Visible(0)->label;
        }
        table_.Draw(c,dirty,Header,t,[&](uint64_t id)->const wz::RgbaImage* {
            auto it=icons_.find(id);
            return it==icons_.end()?nullptr:it->second.get();
        });
        if (!table_.Count()) {
            float y=std::max(140.f,c.HeightDip()*.46f);
            c.DrawTextUtf8(file_.empty()?"Drop a log file here":message_,20,y,w-40,36,22,t.text,true,wz::Canvas::Align::Center);
            c.DrawTextUtf8("Ctrl+O   Open     /     Ctrl+F   Search     /     F4   Reverse order",
                           20,y+48,w-40,28,14,t.text2,false,wz::Canvas::Align::Center);
        }
    }
};
}  // namespace viewer

int WINAPI wWinMain(HINSTANCE h,HINSTANCE,LPWSTR command,int) {
    auto options=viewer::Options();
    bool sample=std::wstring_view(command).starts_with(L"--exercise ");
    if (!sample) options.single_instance_mutex="Local\\WinZero_LogViewer_v1";
    options.accept_files=true;
    viewer::Viewer app;
    auto rc=app.Run(h,options);
    if (app.controlsFailed_) return 1;
    if (sample) return rc || !app.probe.passed;
    const auto& args=app.CliArgs();
    if (args.empty()) return rc;
    auto ticket=wz::OpenRequest::Parse({args.begin()+1,args.end()});
    if (!rc && !app.started && ticket) {
        auto name=wz::Utf8ToWide(options.class_name+"."+options.single_instance_mutex);
        auto state=wz::OpenHistory::Wait(FindWindowW(name.c_str(),nullptr),ticket->id);
        if (state!=wz::OpenStatus::Shown) return 10+static_cast<int>(state);
    }
    return rc;
}
