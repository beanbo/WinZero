#include "winzero/window.h"

#include <algorithm>
#include <cmath>

namespace wz {

// Use the standard BUTTON provider for name, role, keyboard focus, checked
// state and Invoke/Toggle. The pixels still come from the same clipped DIB.
// Native EDITs and application-created windows keep their own providers.
LRESULT CALLBACK AppWindow::ControlProc(HWND h,UINT message,WPARAM wp,LPARAM lp) {
    auto parent=GetParent(h);
    auto app=reinterpret_cast<AppWindow*>(GetWindowLongPtrW(parent,GWLP_USERDATA));
    auto previous=reinterpret_cast<WNDPROC>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if (app && app->hwnd_==parent) {
        switch (message) {
            case WM_SETFOCUS: {
                // A native radio button can also send BN_CLICKED as focus arrives.
                // Tab only moves focus. Let the following activation dispatch once.
                auto outer=app->focusing_control_;
                app->focusing_control_=h;
                auto result=CallWindowProcW(previous,h,message,wp,lp);
                app->focusing_control_=outer;
                return result;
            }
            case WM_NCHITTEST:
                // Preserve the canvas hit map, capture and press cancellation.
                return HTTRANSPARENT;
            case WM_ERASEBKGND:
                return 1;
            case WM_PRINTCLIENT:
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                HDC dc=message==WM_PAINT ? BeginPaint(h,&ps) : reinterpret_cast<HDC>(wp);
                RECT r{};
                GetWindowRect(h,&r);
                MapWindowPoints(nullptr,parent,reinterpret_cast<POINT*>(&r),2);
                if (dc && app->canvas_.MemoryDc())
                    BitBlt(dc,0,0,r.right-r.left,r.bottom-r.top,app->canvas_.MemoryDc(),r.left,r.top,SRCCOPY);
                if (message==WM_PAINT) EndPaint(h,&ps);
                return 0;
            }
            case WM_KEYDOWN:
                if (wp==VK_RETURN) { SendMessageW(h,BM_CLICK,0,0); return 0; }
                if (wp==VK_ESCAPE) { SetFocus(parent); return 0; }
                break;
        }
    }
    return CallWindowProcW(previous,h,message,wp,lp);
}

void AppWindow::SyncControls() {
    // IDs identify widgets. Do not retarget a cached accessibility element
    // when a tab switch or a modal overlay replaces the contents of a slot.
    auto discard=[](Peer& peer) {
        auto h=peer.hwnd;
        peer.hwnd=nullptr;
        if (h) DestroyWindow(h);
    };
    const auto& hits=ui_.hits_;
    for (size_t i=hits.size();i<peers_.size();++i) discard(peers_[i]);
    peers_.resize(hits.size());
    auto px=[this](float v) { return static_cast<LONG>(std::lround(v*dpi_scale_)); };
    for (size_t i=0;i<hits.size();++i) {
        auto& peer=peers_[i];
        const auto& hit=hits[i];
        if (peer.hwnd && (peer.id!=hit.id || peer.role!=hit.role)) discard(peer);
        const auto& name=hit.label.empty() ? hit.id : hit.label;
        RECT rect{px(hit.l),px(hit.t),px(hit.r),px(hit.b)};
        if (!peer.hwnd) {
            peer.id=hit.id;
            peer.role=hit.role;
            peer.label=name;
            peer.rect={};
            HWND h=CreateWindowExW(0,L"BUTTON",Utf8ToWide(name).c_str(),
                        WS_CHILD|WS_TABSTOP|BS_NOTIFY|hit.role,0,0,0,0,hwnd_,nullptr,hInst_,nullptr);
            if (!h) continue;
            auto prev=SetWindowLongPtrW(h,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(&ControlProc));
            if (!prev) { DestroyWindow(h); continue; }
            SetWindowLongPtrW(h,GWLP_USERDATA,prev);
            peer.hwnd=h;
        }
        auto h=peer.hwnd;
        if (peer.label!=name) {
            SetWindowTextW(h,Utf8ToWide(name).c_str());
            peer.label=name;
        }
        if (!!IsWindowEnabled(h)!=static_cast<bool>(hit.on_click))
            EnableWindow(h,static_cast<BOOL>(!!hit.on_click));
        if (hit.role!=BS_PUSHBUTTON) {
            auto state=hit.checked ? BST_CHECKED : BST_UNCHECKED;
            if (SendMessageW(h,BM_GETCHECK,0,0)!=state) SendMessageW(h,BM_SETCHECK,state,0);
        }
        if (!EqualRect(&rect,&peer.rect) && SetWindowPos(h,nullptr,rect.left,rect.top,
            rect.right-rect.left,rect.bottom-rect.top,SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW))
            peer.rect=rect;
        InvalidateRect(h,nullptr,FALSE);
    }
}

bool AppWindow::ControlCommand(HWND control,UINT notification) {
    for (const auto& peer:peers_) {
        if (peer.hwnd!=control) continue;
        if (notification==BN_KILLFOCUS) {
            if (ui_.focus_==peer.id) ui_.focus_.clear();
        } else if (notification==BN_SETFOCUS) {
            ui_.focus_=peer.id;
        } else if (notification==BN_CLICKED && control!=focusing_control_ && IsWindowEnabled(control)) {
            for (const auto& hit:ui_.hits_) {
                if (hit.id!=peer.id || hit.role!=peer.role || !hit.on_click) continue;
                auto invoke=hit.on_click;
                invoke();
                break;
            }
        }
        Invalidate();
        return true;
    }
    return false;
}
}  // namespace wz
