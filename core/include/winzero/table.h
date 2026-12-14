#pragma once
#include "winzero/controls.h"
#include <array>
#include <unordered_map>

namespace wz {
// Block prefix sums in DIPs. Untouched blocks occupy a single tree entry each.
class RowHeights {
public:
    void Reset(size_t count,float estimate);
    void Measure(size_t index,float height);
    double Top(size_t index) const;
    size_t Locate(double y) const;
private:
    static constexpr size_t block=256;
    size_t count_{};
    float estimate_=28;
    std::vector<double> sums_;
    std::unordered_map<size_t,std::array<float,block>> changes_;
};

struct TableColumn { std::wstring name; float width; };
struct TableStats {
    uint64_t reads=0, conversions=0;
    double provider_ms=0,paint_ms=0;
};

// Row.label contains tab-delimited UTF-8 cells. The first, pinned column displays Row.id.
// The source must have its visible range in memory. All calls are on the window thread.
class VirtualTable {
public:
    using Thumbnail = std::function<const RgbaImage*(uint64_t)>;
    explicit VirtualTable(std::vector<TableColumn> columns,float estimate=28);
    ~VirtualTable();
    VirtualTable(const VirtualTable&)=delete;
    VirtualTable& operator=(const VirtualTable&)=delete;
    bool Show(RowSource&,size_t first,size_t visible,uint64_t revision,std::stop_token = {});
    bool Refresh(RowSource&,size_t visible,uint64_t revision,std::stop_token = {});
    size_t First() const { return first_; }
    size_t Count() const { return count_; }
    double Offset() const { return heights_.Top(first_)+within_; }
    size_t AtOffset(double y) const { return heights_.Locate(y); }
    bool ScrollTo(RowSource&,double y,size_t visible,uint64_t revision,std::stop_token = {});
    std::optional<uint64_t> Selected() const { return selected_; }
    void Select(std::optional<uint64_t> id);
    std::optional<uint64_t> Hit(float yDip) const;
    const Row* Visible(size_t index) const;
    size_t VisibleCount() const { return visible_; }
    void Pan(float dip);
    void Draw(Canvas&,const RECT& dirty,float headerTop,const Theme&,const Thumbnail& image = {});
    // A native list box mirrors only visible strings for focus, selection and UI Automation.
    bool Attach(HWND parent,int id);
    void ReserveRight(int pixels) { gutter_=pixels>0 ? pixels:0;sync_=true; }
    HWND Peer() const { return peer_; }
    bool PeerSelection();
    const TableStats& Stats() const { return stats_; }
private:
    struct Prepared {
        std::string source;
        std::wstring accessible;
        std::vector<std::wstring> cells;
    };
    std::vector<TableColumn> columns_;
    RowHeights heights_;
    float estimate_,pan_=0,body_=0;
    size_t first_=0,count_=0,visible_=0;
    double within_=0;
    uint64_t revision_=0;
    std::optional<uint64_t> selected_,anchor_;
    std::vector<Row> rows_;
    std::unordered_map<uint64_t,Prepared> prepared_;
    TableStats stats_;
    HWND peer_{};
    int gutter_=0;
    Canvas* surface_{};
    bool sync_=true;
    void SyncList();
    static LRESULT CALLBACK ListProc(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);
};
}  // namespace wz
