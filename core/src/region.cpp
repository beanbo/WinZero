#include "winzero/region.h"
#include "telemetry_hook.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace wz {
bool RegionWindow::Reuse() const {
    if (detail::g_inspector_active.load(std::memory_order_relaxed)) {
        if (auto* hook = detail::FindInspectorHook(Handle())) {
            if (hook->ForceFullFrame(Handle())) return false;
        }
    }
    return Handle() && IsAfterFirstFrame() && !force_ && !painting_ && full_ && !IsQuitRequested() &&
        MonotonicSec()>toast_until_ && RegionKey()==key_;
}

void RegionWindow::ShowToast(const std::string& msg,double seconds) {
    toast_until_=MonotonicSec()+std::max(seconds,0.25)+0.15;
    AppWindow::ShowToast(msg,seconds);
}

void RegionWindow::InvalidateRegion(RECT pixels) {
    if (!Reuse() || delta_ || (!pending_ && GetUpdateRect(Handle(),nullptr,FALSE))) {
        pending_=false;
        Invalidate();
        return;
    }
    RECT bounds{},dirty{};
    GetClientRect(Handle(),&bounds);
    if (!IntersectRect(&dirty,&pixels,&bounds)) return;
    pending_=true;
    InvalidateRect(Handle(),&dirty,FALSE);
}

void RegionWindow::ScrollRegion(double deltaDip) {
    if (!std::isfinite(deltaDip) || !Reuse() || GetUpdateRect(Handle(),nullptr,FALSE)) {
        pending_=false;
        Invalidate();
        return;
    }
    // A scroll moves the backing bitmap and changes every presented row. Only the
    // exposed strip and both positions of the fixed overlay need rasterization.
    pending_=true;
    delta_=deltaDip;
    InvalidateRect(Handle(),nullptr,FALSE);
    UpdateWindow(Handle());
}

void RegionWindow::OnPaint(Canvas& c,UiContext& ui) {
    pending_=false;
    delta_=0;
    key_=RegionKey();
    frame_.Damage(c,key_,0,FixedOverlayPx(),true);
    ++full_;
    painting_=true;
    PaintArea(c,{0,0,c.WidthPx(),c.HeightPx()});
    VisibleHits(ui);
    painting_=false;
}

bool RegionWindow::OnCustomMessage(UINT msg,WPARAM wp,LPARAM lp,LRESULT& out) {
    if (msg==WM_SIZE || msg==WM_DPICHANGED || msg==WM_THEMECHANGED || msg==WM_SETTINGCHANGE ||
        msg==WM_SYSCOLORCHANGE || msg==WM_KILLFOCUS || msg==WM_CANCELMODE || msg==WM_MOUSELEAVE ||
        msg==WM_CAPTURECHANGED || msg==WM_LBUTTONDOWN || msg==WM_LBUTTONUP || msg==WM_MOUSEMOVE ||
        msg==WM_KEYDOWN || msg==WM_WZ_QUIT || msg==WM_CLOSE) {
        pending_=false;
        delta_=0;
    }
    if (msg!=WM_PAINT || !pending_) return RegionMessage(msg,wp,lp,out);
    pending_=false;
    const auto delta=std::exchange(delta_,0.);
    auto& ui=GetUi();
    auto& c=GetCanvas();
    RECT bounds{},update{};
    if (!Reuse() || !GetClientRect(Handle(),&bounds) || !GetUpdateRect(Handle(),&update,FALSE) ||
        c.WidthPx()!=bounds.right || c.HeightPx()!=bounds.bottom || !ui.HoveredTooltip().empty() ||
        !ui.Focused().empty() || (!delta && EqualRect(&update,&bounds))) return false;

    painting_=true;
    detail::InspectorHook* foundHook = detail::g_inspector_active.load(std::memory_order_relaxed)
                                           ? detail::FindInspectorHook(Handle())
                                           : nullptr;
    detail::InspectorHook* hook = (foundHook && foundHook->IsSamplingActive()) ? foundHook : nullptr;
    if (hook) hook->OnPaintBegin(Handle(), true);
    const double paintStart = hook ? MonotonicSec() : 0.0;
    std::vector<RECT> dirtyList;
    PAINTSTRUCT ps{};
    HDC dc=BeginPaint(Handle(),&ps);
    if (!dc) {
        painting_=false;
        Invalidate();
        return true;
    }
    c.Begin();
    const float scale=c.Scale();
    auto draw=[&](RECT r) {
        RECT expanded=ExpandDamage(r);
        UnionRect(&r,&r,&expanded);
        if (!IntersectRect(&r,&r,&bounds)) return;
        if (hook) dirtyList.push_back(r);
        // Epsilon prevents roundoff in floor/ceil when converting an integer edge to DIPs.
        c.PushClip((r.left+.01f)/scale,(r.top+.01f)/scale,(r.right-.01f)/scale,(r.bottom-.01f)/scale);
        c.Clear(ui.GetTheme().bg);
        PaintArea(c,r);
        c.PopClip();
    };
    if (delta) {
        const auto& changed=frame_.Damage(c,key_,delta,FixedOverlayPx());
        for (auto r:changed) draw(r);
    } else {
        // BeginPaint may clip a child window out of rcPaint. Retained controls
        // still need the original dirty pixels in the shared canvas.
        draw(update);
    }
    // Rebuild visible handles even if only half of a row was damaged.
    ui.BeginFrame(c.WidthDip(),c.HeightDip());
    VisibleHits(ui);
    if (hook) {
        const double paintMs = (MonotonicSec() - paintStart) * 1000.0;
        std::vector<RECT> noHits;
        std::vector<const char*> noRoles;
        hook->OnAfterPaint(Handle(), c, ui, dirtyList, noHits, noRoles, paintMs);
    }
    c.End();
    const auto& r=ps.rcPaint;
    const double presentStart = hook ? MonotonicSec() : 0.0;
    bool ok=IsRectEmpty(&r) ||
        BitBlt(dc,r.left,r.top,r.right-r.left,r.bottom-r.top,c.MemoryDc(),r.left,r.top,SRCCOPY)!=FALSE;
    if (hook) {
        hook->OnAfterPresent(Handle(), (MonotonicSec() - presentStart) * 1000.0, bounds.right, bounds.bottom);
    }
    EndPaint(Handle(),&ps);
    painting_=false;
    if (ok) ++partial_;
    else Invalidate();
    out=0;
    return true;
}
}  // namespace wz
