#pragma once
#include "winzero/ui.h"
#include <algorithm>
#include <commctrl.h>
#include <optional>

namespace wz {
struct Rect {
    float x{}, y{}, w{}, h{};
    Rect Cell(size_t column, size_t row, size_t columns, size_t rows, float gap = 0) const {
        if (column>=columns || row>=rows) return {};
        float cw = (std::max)(0.f,(w-gap*(columns-1))/columns);
        float ch = (std::max)(0.f,(h-gap*(rows-1))/rows);
        return {x+column*(cw+gap), y+row*(ch+gap), cw,ch};
    }
};
class Stack {
    Rect bounds_;
    bool vertical_;
    float gap_;
public:
    Stack(Rect bounds, bool vertical, float gap) : bounds_(bounds),vertical_(vertical),gap_(gap) {}
    Rect Take(float requested) {
        auto slot = bounds_;
        float& size = vertical_ ? bounds_.h : bounds_.w;
        float used = std::clamp(requested,0.f,(std::max)(0.f,size));
        (vertical_ ? slot.h : slot.w) = used;
        (vertical_ ? bounds_.y : bounds_.x) += used+gap_;
        size = (std::max)(0.f,size-used-gap_);
        return slot;
    }
    Rect Remaining() const { return bounds_; }
};
inline Stack VStack(Rect bounds,float gap = 0) { return {bounds,true,gap}; }
inline Stack HStack(Rect bounds,float gap = 0) { return {bounds,false,gap}; }
inline Rect Grid(Rect bounds,size_t x,size_t y,size_t columns,size_t rows,float gap = 0) {
    return bounds.Cell(x,y,columns,rows,gap);
}

// Native controls use the system's keyboard and accessibility providers. HWND lifetime belongs to the parent.
enum class Control { Checkbox, Radio, Slider, Dropdown, Separator, SectionHeader, Scrollbar, TextInput };
inline HWND AddControl(HWND parent,int id,Control kind,const std::wstring& name,Rect rect,bool multiline=false) {
    const wchar_t* type = L"BUTTON";
    DWORD style = WS_CHILD|WS_VISIBLE|WS_TABSTOP;
    switch (kind) {
        case Control::Checkbox: style |= BS_AUTOCHECKBOX; break;
        case Control::Radio: style |= BS_AUTORADIOBUTTON; break;
        case Control::Slider: {
            INITCOMMONCONTROLSEX init{sizeof(init),ICC_BAR_CLASSES};
            if (!InitCommonControlsEx(&init)) return nullptr;
            type=TRACKBAR_CLASSW; style |= TBS_AUTOTICKS; break;
        }
        case Control::Dropdown: type=L"COMBOBOX"; style |= CBS_DROPDOWNLIST|WS_VSCROLL; break;
        case Control::Separator: type=L"STATIC"; style = WS_CHILD|WS_VISIBLE|SS_ETCHEDHORZ; break;
        case Control::SectionHeader: type=L"STATIC"; style = WS_CHILD|WS_VISIBLE|SS_LEFT; break;
        case Control::Scrollbar: type=L"SCROLLBAR"; style |= SBS_VERT; break;
        case Control::TextInput:
            type=L"EDIT";
            style |= WS_BORDER | (multiline ? ES_MULTILINE|ES_AUTOVSCROLL|WS_VSCROLL|ES_WANTRETURN : ES_AUTOHSCROLL);
            break;
    }
    auto px = [dpi=GetDpiForWindow(parent)](float n) { return (int)(n*dpi/96.f+0.5f); };
    HWND control = CreateWindowExW(0,type,kind==Control::TextInput ? L"" : name.c_str(),style,
        px(rect.x),px(rect.y),px(rect.w),px(rect.h),parent,(HMENU)(INT_PTR)id,GetModuleHandleW(nullptr),nullptr);
    if (control && kind==Control::TextInput) SendMessageW(control,EM_SETCUEBANNER,TRUE,(LPARAM)name.c_str());
    return control;
}
inline int ConfirmDialog(HWND parent,const std::wstring& title,const std::wstring& message) {
    return MessageBoxW(parent,message.c_str(),title.c_str(),MB_YESNOCANCEL|MB_ICONQUESTION);
}
inline UINT ContextMenu(HWND parent,HMENU menu,POINT pt) {
    return TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,parent,nullptr);
}

struct Row {
    uint64_t id;
    float height;
    std::string label;
};
struct RowSource {
    virtual ~RowSource() = default;
    virtual size_t Count() const = 0;
    virtual std::optional<size_t> Find(uint64_t stableId) const = 0;
    virtual Row Read(size_t index, std::stop_token cancel) = 0;
};
class VirtualList {
    std::vector<Row> rows_;
    std::optional<uint64_t> selected_, anchor_;
public:
    void Select(uint64_t id) { selected_ = id; }
    auto Selected() const { return selected_; }
    const auto& Rows() const { return rows_; }
    bool Show(RowSource& source, size_t first, size_t visible, std::stop_token stop = {}) {
        if (stop.stop_requested()) return false;
        size_t n = source.Count();
        first = (std::min)(first,n);
        size_t from = first - std::min<size_t>(16,first);
        size_t end = first + (std::min)(visible,n-first);
        end += std::min<size_t>(16,n-end);
        std::vector<Row> next;
        next.reserve(end-from);
        for (size_t i=from; i<end; ++i) {
            if (stop.stop_requested()) return false;
            next.push_back(source.Read(i,stop));
            if (!(next.back().height>0)) return false;
        }
        if (stop.stop_requested()) return false;
        rows_.swap(next);
        if (first < end) anchor_ = rows_[first-from].id;
        else anchor_.reset();
        return true;
    }
    bool Refresh(RowSource& source,size_t visible,std::stop_token stop = {}) {
        auto position = anchor_ ? source.Find(*anchor_) : std::nullopt;
        return Show(source,position.value_or(0),visible,stop);
    }
};
}  // namespace wz
