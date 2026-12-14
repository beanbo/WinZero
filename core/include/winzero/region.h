#pragma once
#include "winzero/window.h"

namespace wz {
// Optional retained scrolling. Coordinates in dirty/fixed rectangles are physical pixels.
// PaintArea is clipped by the host. Build the visible click map separately from drawing.
class RegionWindow : public AppWindow {
public:
    void InvalidateRegion(RECT pixels);
    void ScrollRegion(double deltaDip);
    void ForceFullFrames(bool force) { force_=force; Invalidate(); }
    uint64_t PartialFrames() const { return partial_; }
    uint64_t FullFrames() const { return full_; }
    void ShowToast(const std::string& msg,double seconds=2.6);
protected:
    virtual FrameKey RegionKey() const = 0;
    virtual RECT FixedOverlayPx() const { return {}; }
    // Include whole rows for subpixel text intersecting a damaged band.
    virtual RECT ExpandDamage(RECT dirty) const { return dirty; }
    virtual void PaintArea(Canvas&,const RECT& dirty) = 0;
    virtual void VisibleHits(UiContext&) {}
    virtual bool RegionMessage(UINT,WPARAM,LPARAM,LRESULT&) { return false; }
private:
    void OnPaint(Canvas&,UiContext&) final;
    bool OnCustomMessage(UINT,WPARAM,LPARAM,LRESULT&) final;
    bool Reuse() const;
    ScrollFrame frame_;
    FrameKey key_{};
    uint64_t full_=0,partial_=0;
    bool pending_=false,force_=false,painting_=false;
    double delta_=0,toast_until_=0;
};
}  // namespace wz
