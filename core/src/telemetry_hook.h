#pragma once

#include "winzero/ui.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace wz::detail {

// Single relaxed atomic check keeps disabled diagnostics to one load and branch.
extern std::atomic<uint32_t> g_inspector_active;

struct InspectorHook {
    virtual ~InspectorHook() = default;
    virtual bool HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, LRESULT& out) = 0;
    virtual void OnPaintBegin(HWND hwnd, bool partial) = 0;
    virtual void OnAfterPaint(HWND hwnd, Canvas& c, UiContext& ui,
                              const std::vector<RECT>& dirtyPx,
                              const std::vector<RECT>& hitRectsPx,
                              const std::vector<const char*>& hitRoles,
                              double paintMs) = 0;
    virtual void OnAfterPresent(HWND hwnd, double presentMs, int clientW, int clientH) = 0;
    virtual void OnAfterSyncControls(HWND hwnd, double uiaSyncMs, size_t peerCount) = 0;
    virtual bool ForceFullFrame(HWND hwnd) const = 0;
    virtual bool IsSamplingActive() const = 0;
    virtual void OnLayoutLookup(bool hit) = 0;
    virtual void OnDestroy(HWND hwnd) = 0;
};

void RegisterInspectorHook(HWND hwnd, InspectorHook* hook);
void UnregisterInspectorHook(HWND hwnd, InspectorHook* hook);
InspectorHook* FindInspectorHook(HWND hwnd);
void RecordLayoutLookup(bool hit);

}  // namespace wz::detail
