#include "winzero/table.h"
#include <cmath>
#include <stdexcept>
#ifdef WINZERO_BOOST_IDS
#include <boost/unordered/unordered_flat_set.hpp>
#endif

namespace wz {
void RowHeights::Reset(size_t count,float estimate) {
    if (!(estimate>0) || !std::isfinite(estimate)) throw std::invalid_argument("row estimate");
    sums_.assign(count/block+(count%block!=0)+1,0.);
    changes_.clear();
    estimate_=estimate;
    count_=count;
}
void RowHeights::Measure(size_t i,float height) {
    if (i>=count_ || !(height>0) || !std::isfinite(height)) throw std::invalid_argument("row height");
    size_t b=i/block;
    if (height==estimate_ && !changes_.contains(b)) return;
    auto& previous=changes_[b][i%block];
    auto delta=height-estimate_-previous;
    previous=height-estimate_;
    for (size_t j=b+1;j<sums_.size();j+=j&(~j+1)) sums_[j]+=delta;
}
double RowHeights::Top(size_t i) const {
    i=std::min(i,count_);
    size_t b=i/block;
    double sum=double(i)*estimate_;
    for (size_t j=b;j;j&=j-1) sum+=sums_[j];
    if (auto h=changes_.find(b);h!=changes_.end())
        for (size_t j=0;j<i%block;++j) sum+=h->second[j];
    return sum;
}
size_t RowHeights::Locate(double y) const {
    if (!count_ || !(y>0)) return 0;
    size_t lo=0,hi=count_;
    while (lo<hi) {
        size_t mid=lo+(hi-lo)/2;
        if (Top(mid+1)<=y) lo=mid+1;
        else hi=mid;
    }
    return std::min(lo,count_-1);
}

VirtualTable::VirtualTable(std::vector<TableColumn> columns,float estimate)
    :columns_(std::move(columns)),estimate_(estimate) {
    if (columns_.size()<2 || !(estimate>0) || !std::isfinite(estimate))
        throw std::invalid_argument("need a key and a data column");
    for (auto& col:columns_) if (!(col.width>0) || !std::isfinite(col.width))
        throw std::invalid_argument("invalid column width");
}
VirtualTable::~VirtualTable() {
    if (peer_) DestroyWindow(peer_);
}
bool VirtualTable::Show(RowSource& src,size_t first,size_t visible,uint64_t revision,std::stop_token stop) {
    if (stop.stop_requested() || visible>65536) return false;
    const auto count=src.Count();
    first=std::min(first,count);
    const auto start=first-std::min<size_t>(16,first);
    visible=std::min(visible,count-first);
    auto end=first+visible;
    end+=std::min<size_t>(16,count-end);
    std::vector<Row> range;
    range.reserve(end-start);
#ifdef WINZERO_BOOST_IDS
    boost::unordered_flat_set<uint64_t> ids;
#else
    std::vector<uint64_t> ids;
#endif
    ids.reserve(end-start);
    const auto begin=MonotonicSec();
    for (size_t i=start;i<end;++i) {
        if (stop.stop_requested()) return false;
        range.push_back(src.Read(i,stop));
        ++stats_.reads;
        auto& row=range.back();
        if (!(row.height>0) || !std::isfinite(row.height)) return false;
#ifdef WINZERO_BOOST_IDS
        if (!ids.insert(row.id).second) return false;
#else
        ids.push_back(row.id);
#endif
    }
#ifndef WINZERO_BOOST_IDS
    if (!std::is_sorted(ids.begin(),ids.end())) std::sort(ids.begin(),ids.end());
    if (std::adjacent_find(ids.begin(),ids.end())!=ids.end()) return false;
#endif
    stats_.provider_ms+=(MonotonicSec()-begin)*1000;
    if (stop.stop_requested() || src.Count()!=count) return false;
    if (count_!=count || revision_!=revision || !count) {
        heights_.Reset(count,estimate_);
        prepared_.clear();
        revision_=revision;
    }
    count_=count;
    first_=first;
    within_=0;
    visible_=visible;
    rows_.clear();
    for (size_t i=0;i<range.size();++i) {
        auto& row=range[i];
        heights_.Measure(start+i,row.height);
        if (start+i<first || start+i>=first+visible) continue;
        auto& prep=prepared_[row.id];
        if (prep.cells.empty() || prep.source!=row.label) {
            prep.source=row.label;
            prep.cells={std::to_wstring(row.id)};
            std::wstring value=Utf8ToWide(row.label);
            ++stats_.conversions;
            prep.accessible=L"Row "+prep.cells[0]+L", "+std::to_wstring(start+i+1)+
                L" of "+std::to_wstring(count)+L", "+value;
            std::replace(prep.accessible.begin(),prep.accessible.end(),L'\t',L' ');
            if (value.find(L'\t')==value.npos)
                prep.cells.resize(columns_.size()-1);
            size_t pos=0;
            while (prep.cells.size()<columns_.size()) {
                auto split=prep.cells.size()+1==columns_.size()?value.npos:value.find(L'\t',pos);
                prep.cells.push_back(value.substr(pos,split-pos));
                if (split==value.npos) break;
                pos=split+1;
            }
        }
        rows_.push_back(std::move(row));
    }
    std::erase_if(prepared_,[&](const auto& pair) {
#ifdef WINZERO_BOOST_IDS
        return !ids.contains(pair.first);
#else
        return !std::binary_search(ids.begin(),ids.end(),pair.first);
#endif
    });
    anchor_=rows_.empty() ? std::nullopt : std::optional(rows_.front().id);
    sync_=true;
    return true;
}
bool VirtualTable::Refresh(RowSource& source,size_t visible,uint64_t revision,std::stop_token stop) {
    auto first=anchor_ ? source.Find(*anchor_) : std::nullopt;
    auto offset=within_;
    if (!Show(source,first.value_or(0),visible,revision,stop)) return false;
    if (first && !rows_.empty()) within_=std::min(offset,std::max(0.,rows_.front().height-1.));
    return true;
}
bool VirtualTable::ScrollTo(RowSource& source,double y,size_t visible,uint64_t rev,std::stop_token stop) {
    if (!std::isfinite(y)) return false;
    size_t pos=heights_.Locate(y);
    auto offset=std::max(0.,y-heights_.Top(pos));
    if (!Show(source,pos,visible,rev,stop)) return false;
    if (!rows_.empty()) within_=std::min(offset,std::max(0.,rows_.front().height-1.));
    return true;
}
const Row* VirtualTable::Visible(size_t index) const {
    return index<rows_.size() ? &rows_[index] : nullptr;
}
std::optional<uint64_t> VirtualTable::Hit(float y) const {
    if (y<body_) return {};
    auto pos=heights_.Locate(Offset()+y-body_);
    if (pos<first_ || pos>=first_+visible_ || Offset()+y-body_>=heights_.Top(count_)) return {};
    return rows_[pos-first_].id;
}
void VirtualTable::Pan(float x) { if (std::isfinite(x)) pan_=std::max(0.f,x); }
void VirtualTable::Select(std::optional<uint64_t> id) {
    selected_=id;
    if (peer_ && !sync_) {
        auto it=std::find_if(rows_.begin(),rows_.end(),[&](auto& r){return selected_==r.id;});
        SendMessageW(peer_,LB_SETCURSEL,it==rows_.end()?WPARAM(-1):WPARAM(it-rows_.begin()),0);
        SendMessageW(peer_,LB_SETTOPINDEX,0,0);
        if (it!=rows_.end()) NotifyWinEvent(EVENT_OBJECT_SELECTION,peer_,OBJID_CLIENT,(LONG)(it-rows_.begin())+1);
    }
}
void VirtualTable::Draw(Canvas& c,const RECT& dirty,float top,const Theme& t,const Thumbnail& image) {
    const auto begin=MonotonicSec();
    constexpr float header=32.f;
    float width=c.WidthDip();
    if (surface_!=&c || body_!=top+header) sync_=true;
    surface_=&c;
    body_=top+header;
    const float lo=dirty.top/c.Scale(),hi=dirty.bottom/c.Scale();
    const float frozen=columns_[0].width;
    auto cells=[&](float y,const Row* row,float h) {
        float x=0;
        for (size_t i=0;i<columns_.size();++i) {
            const auto& col=columns_[i];
            float right=i+1==columns_.size()?std::max(width,x+col.width):x+col.width;
            if (right>(i?frozen:0) && x<width) {
                c.PushClip(std::max(i?frozen:0.f,x),y,std::min(right,width),y+h);
                float start=x+14;
                if (row && !i && image) {
                    if (auto* icon=image(row->id)) c.DrawImage(*icon,start,y+(h-16)/2,start+16,y+(h+16)/2);
                    start+=24;
                }
                if (!row) c.DrawTextW(col.name,start,y+8,col.width,21,12,t.text2,true);
                else {
                    auto& values=prepared_.at(row->id).cells;
                    if (i<values.size()) c.DrawTextW(values[i],start,y+(h-19)/2,std::max(1.f,right-start-10),
                        21,14,!i?t.accent:t.text,false,Canvas::Align::Left,false,true);
                }
                c.PopClip();
            }
            x+=col.width;
            if (!i) x-=pan_;
        }
    };
    if (lo<body_ && hi>top) {
        c.FillRect(0,top,width,body_,t.surface2);
        cells(top,nullptr,header);
        c.FillRect(0,body_-1,width,body_,t.border);
    }
    if (hi>body_) {
        c.PushClip(0,body_,width,c.HeightDip());
        float y=body_-(float)within_;
        for (size_t i=0;i<rows_.size() && y<hi;++i) {
            auto& row=rows_[i];
            const float bottom=y+row.height;
            if (bottom>lo) {
                auto bg=selected_==row.id?t.accent_bg:(first_+i)%2?t.surface:t.bg;
                c.FillRect(0,y,width,bottom,bg);
                if (selected_==row.id) c.FillRect(0,y,3,bottom,t.accent);
                cells(y,&row,row.height);
            }
            y=bottom;
        }
        c.FillRect(frozen-1,body_,frozen,c.HeightDip(),t.border);
        c.PopClip();
    }
    if (peer_) SyncList();
    stats_.paint_ms+=(MonotonicSec()-begin)*1000;
}

bool VirtualTable::Attach(HWND parent,int id) {
    if (peer_ || !IsWindow(parent)) return false;
    auto h=CreateWindowExW(0,L"LISTBOX",L"Log entries",
        WS_CHILD|WS_TABSTOP|LBS_NOTIFY|LBS_HASSTRINGS|LBS_OWNERDRAWVARIABLE|LBS_NOINTEGRALHEIGHT,
        0,0,1,1,parent,(HMENU)(INT_PTR)id,GetModuleHandleW(nullptr),nullptr);
    if (!h) return false;
    if (!SetWindowSubclass(h,ListProc,1,reinterpret_cast<DWORD_PTR>(this))) {
        DestroyWindow(h);
        return false;
    }
    peer_=h;
    sync_=true;
    return true;
}
void VirtualTable::SyncList() {
    auto h=peer_;
    const auto scale=surface_->Scale();
    int top=(int)std::lround(body_*scale);
    int height=surface_->HeightPx()-top;
    if (height<=0 || rows_.empty()) { ShowWindow(h,SW_HIDE); return; }
    RECT old{};
    GetWindowRect(h,&old);
    MapWindowPoints(nullptr,GetParent(h),reinterpret_cast<POINT*>(&old),2);
    if (old.top!=top || old.right!=surface_->WidthPx()-gutter_ || old.bottom!=top+height) {
        SetWindowPos(h,HWND_BOTTOM,0,top,std::max(1,surface_->WidthPx()-gutter_),height,SWP_NOACTIVATE);
        sync_=true;
    }
    if (sync_) {
        SendMessageW(h,WM_SETREDRAW,FALSE,0);
        SendMessageW(h,LB_RESETCONTENT,0,0);
        double y=-within_;
        for (auto& row:rows_) {
            if (y*scale>=height) break;
            auto& label=prepared_.at(row.id).accessible;
            auto i=SendMessageW(h,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));
            if (i<0) break;
            auto from=std::max(0L,std::lround(y*scale));
            y+=row.height;
            SendMessageW(h,LB_SETITEMHEIGHT,i,std::clamp(std::lround(y*scale)-from,1L,255L));
        }
        sync_=false;
        Select(selected_);
        SendMessageW(h,WM_SETREDRAW,TRUE,0);
        ShowWindow(h,SW_SHOWNA);
    }
    InvalidateRect(h,nullptr,FALSE);
}
bool VirtualTable::PeerSelection() {
    if (!peer_ || sync_) return false;
    auto index=SendMessageW(peer_,LB_GETCURSEL,0,0);
    if (index<0 || (size_t)index>=rows_.size()) return false;
    selected_=rows_[(size_t)index].id;
    return true;
}
LRESULT CALLBACK VirtualTable::ListProc(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
    auto& t=*reinterpret_cast<VirtualTable*>(data);
    switch (msg) {
        case LB_SETCURSEL: {
            auto result=DefSubclassProc(h,msg,wp,lp);
            // The UIA list provider can select with LB_SETCURSEL, which normally
            // sends no LBN_SELCHANGE. Do not echo our own synchronization.
            if (result!=LB_ERR && !t.sync_ && wp<t.rows_.size() && t.selected_!=t.rows_[wp].id) {
                t.selected_=t.rows_[wp].id;
                PostMessageW(GetParent(h),WM_COMMAND,MAKEWPARAM(GetDlgCtrlID(h),LBN_SELCHANGE),(LPARAM)h);
            }
            return result;
        }
        case WM_NCDESTROY:
            t.peer_=nullptr;
            RemoveWindowSubclass(h,ListProc,1);
            break;
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:
        case WM_PRINTCLIENT: {
            PAINTSTRUCT ps{};
            auto dc=msg==WM_PAINT ? BeginPaint(h,&ps) : reinterpret_cast<HDC>(wp);
            RECT r{};
            GetClientRect(h,&r);
            if (dc && t.surface_) {
                int top=(int)std::lround(t.body_*t.surface_->Scale());
                BitBlt(dc,0,0,r.right,r.bottom,t.surface_->MemoryDc(),0,top,SRCCOPY);
                if (GetFocus()==h) DrawFocusRect(dc,&r);
            }
            if (msg==WM_PAINT) EndPaint(h,&ps);
            return 0;
        }
        case WM_KEYDOWN:
            if (wp==VK_UP || wp==VK_DOWN || wp==VK_PRIOR || wp==VK_NEXT || wp==VK_HOME ||
                wp==VK_END || wp==VK_LEFT || wp==VK_RIGHT || wp==VK_ESCAPE || wp==VK_RETURN)
                return SendMessageW(GetParent(h),msg,wp,lp);
            break;
        case WM_MOUSEWHEEL:
            return SendMessageW(GetParent(h),msg,wp,lp);
        case WM_KILLFOCUS:
        case WM_SETFOCUS:
            InvalidateRect(h,nullptr,FALSE);
            break;
    }
    return DefSubclassProc(h,msg,wp,lp);
}
}  // namespace wz
