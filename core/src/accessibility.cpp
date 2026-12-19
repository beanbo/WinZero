#include "winzero/window.h"
#include "telemetry_hook.h"

#include <algorithm>
#include <cmath>

namespace wz {

// Use the standard BUTTON provider for name, role, keyboard focus, checked
// state and Invoke/Toggle. An empty window region keeps these native peers
// out of WS_CLIPCHILDREN so one parent blit owns all the canvas pixels.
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
            case WM_PAINT:
                return DefWindowProcW(h,message,wp,lp);
            case WM_PRINTCLIENT: {
                HDC dc=reinterpret_cast<HDC>(wp);
                RECT r{};
                GetWindowRect(h,&r);
                MapWindowPoints(nullptr,parent,reinterpret_cast<POINT*>(&r),2);
                if (dc && app->canvas_.MemoryDc())
                    BitBlt(dc,0,0,r.right-r.left,r.bottom-r.top,app->canvas_.MemoryDc(),r.left,r.top,SRCCOPY);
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
    detail::InspectorHook* foundHook = detail::g_inspector_active.load(std::memory_order_relaxed)
                                           ? detail::FindInspectorHook(hwnd_)
                                           : nullptr;
    detail::InspectorHook* hook = (foundHook && foundHook->IsSamplingActive()) ? foundHook : nullptr;
    const double syncStart = hook ? MonotonicSec() : 0.0;
    // IDs identify widgets. Do not retarget a cached accessibility element
    // when a tab switch or a modal overlay replaces the contents of a slot.
    auto discard=[](Peer& peer) {
        auto h=peer.hwnd;
        peer.hwnd=nullptr;
        if (h) DestroyWindow(h);
    };
    const auto& hits=ui_.hits_;
    // A row entering or leaving the viewport shifts all subsequent indices.
    // Move surviving HWNDs to their new slots and preserve their UIA identity.
    bool reorder=false;
    if (hits.size()>peers_.size()) peers_.resize(hits.size());
    for (size_t i=0;i<peers_.size();++i) {
        auto& peer=peers_[i];
        auto match=[&](size_t k) {
            return k<hits.size() && peer.role==hits[k].role && peer.id==hits[k].id;
        };
        while (peer.hwnd && !match(i)) {
            size_t j=0;
            while (j<hits.size() && !match(j)) ++j;
            // Duplicate IDs are invalid. Never swap two identical entries forever.
            if (j==hits.size() || (peers_[j].hwnd && peers_[j].id==peer.id && peers_[j].role==peer.role))
                discard(peer);
            else std::swap(peer,peers_[j]);
            reorder=true;
        }
    }
    peers_.resize(hits.size());
    auto px=[this](float v) { return static_cast<LONG>(std::lround(v*dpi_scale_)); };
    HDWP batch=nullptr;
    bool failed=false;
    constexpr UINT flags=SWP_NOACTIVATE|SWP_SHOWWINDOW|SWP_NOCOPYBITS|SWP_NOREDRAW;
    for (size_t i=0;i<hits.size();++i) {
        auto& peer=peers_[i];
        const auto& hit=hits[i];
        const auto& name=hit.label.empty() ? hit.id : hit.label;
        RECT rect{px(hit.l),px(hit.t),px(hit.r),px(hit.b)};
        if (!peer.hwnd) {
            peer.id=hit.id;
            peer.role=hit.role;
            peer.label=name;
            peer.rect={};
            HWND h=CreateWindowExW(WS_EX_NOPARENTNOTIFY,L"BUTTON",Utf8ToWide(name).c_str(),
                        WS_CHILD|WS_TABSTOP|BS_NOTIFY|hit.role,0,0,0,0,hwnd_,nullptr,hInst_,nullptr);
            if (!h) continue;
            auto empty=CreateRectRgn(0,0,0,0);
            if (!empty || !SetWindowRgn(h,empty,FALSE)) {
                if (empty) DeleteObject(empty);
                DestroyWindow(h);
                continue;
            }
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
            if (SendMessageW(h,BM_GETCHECK,0,0)!=state) {
                // BUTTON can draw its check mark synchronously in BM_SETCHECK,
                // bypassing WM_PAINT even with an empty window region.
                bool visible=(GetWindowLongW(h,GWL_STYLE)&WS_VISIBLE)!=0;
                if (visible) SendMessageW(h,WM_SETREDRAW,FALSE,0);
                SendMessageW(h,BM_SETCHECK,state,0);
                if (visible) SendMessageW(h,WM_SETREDRAW,TRUE,0);
            }
        }
        if (!reorder && EqualRect(&rect,&peer.rect)) continue;
        peer.rect=rect;
        if (failed) continue;
        if (!batch) batch=BeginDeferWindowPos(static_cast<int>(hits.size()-i));
        if (batch) batch=DeferWindowPos(batch,h,HWND_BOTTOM,rect.left,rect.top,
            rect.right-rect.left,rect.bottom-rect.top,flags|(reorder ? 0 : SWP_NOZORDER));
        failed=!batch;
    }
    if (failed || (batch && !EndDeferWindowPos(batch))) {
        for (auto& peer:peers_) {
            auto& r=peer.rect;
            if (peer.hwnd && !SetWindowPos(peer.hwnd,HWND_BOTTOM,r.left,r.top,
                r.right-r.left,r.bottom-r.top,flags)) r={};
        }
    }
    if (hook) {
        hook->OnAfterSyncControls(hwnd_, (MonotonicSec() - syncStart) * 1000.0, peers_.size());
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
