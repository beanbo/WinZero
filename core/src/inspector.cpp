#include "winzero/inspector.h"
#include "telemetry_hook.h"

#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace wz {

namespace {

enum HudAction {
    kActPause = 1,
    kActSlowest,
    kActDirty,
    kActHits,
    kActExport,
    kActClose,
    kActClear,
};

void CopyTag(char dst[24], const char* src) {
    if (!src || !*src) {
        std::strncpy(dst, "unknown", 23);
        dst[23] = '\0';
        return;
    }
    // Only keep safe ASCII identifier characters so user content can never leak into a tag.
    size_t out = 0;
    for (size_t i = 0; src[i] != '\0' && out < 23; ++i) {
        char ch = src[i];
        bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                  (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
        if (ok) dst[out++] = ch;
    }
    if (out == 0) {
        std::strncpy(dst, "unknown", 23);
        dst[23] = '\0';
    } else {
        dst[out] = '\0';
    }
}

BOOL CALLBACK CountHwndProc(HWND, LPARAM lp) {
    ++(*reinterpret_cast<size_t*>(lp));
    return TRUE;
}

size_t CountLiveChildHwnds(HWND parent) {
    if (!parent || !IsWindow(parent)) return 0;
    size_t n = 0;
    EnumChildWindows(parent, CountHwndProc, reinterpret_cast<LPARAM>(&n));
    return n;
}

}  // namespace

struct PerformanceInspector::HookImpl final : detail::InspectorHook {
    explicit HookImpl(PerformanceInspector& owner) : self(owner) {}
    PerformanceInspector& self;

    bool HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, LRESULT& out) override {
        if (msg == WM_KEYDOWN) {
            bool isToggle = (self.opts_.toggle_vk != 0 && wp == self.opts_.toggle_vk);
            bool isCtrlShiftI = self.opts_.allow_ctrl_shift_i && wp == 'I' &&
                                (GetKeyState(VK_CONTROL) < 0) && (GetKeyState(VK_SHIFT) < 0);
            if (isToggle || isCtrlShiftI) {
                self.Toggle();
                out = 0;
                return true;
            }
            self.RecordInputEvent("key");
            return false;
        }
        if (msg == WM_MOUSEWHEEL) {
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            self.RecordInputEvent((delta % WHEEL_DELTA) == 0 ? "wheel" : "touchpad");
            return false;
        }
        if (msg == WM_SIZE) {
            self.RecordInputEvent("resize");
            return false;
        }
        if (msg == WM_DPICHANGED) {
            self.RecordInputEvent("dpi");
            return false;
        }
        if (msg == WM_TIMER) {
            self.RecordInputEvent("timer");
            return false;
        }
        if (msg == WM_LBUTTONDOWN && self.hud_visible_) {
            float scale = static_cast<float>(GetDpiForWindow(hwnd)) / 96.0f;
            if (scale <= 0.0f) scale = 1.0f;
            float xDip = static_cast<float>(GET_X_LPARAM(lp)) / scale;
            float yDip = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
            if (self.HandlePanelClick(xDip, yDip)) {
                out = 0;
                return true;
            }
            self.RecordInputEvent("click");
            return false;
        }
        if (msg == WM_LBUTTONDOWN) {
            self.RecordInputEvent("click");
            return false;
        }
        return false;
    }

    void OnPaintBegin(HWND /*hwnd*/, bool partial) override {
        self.BeginFrame(partial);
    }

    void OnAfterPaint(HWND /*hwnd*/, Canvas& c, UiContext& ui,
                      const std::vector<RECT>& dirtyPx,
                      const std::vector<RECT>& hitRectsPx,
                      const std::vector<const char*>& hitRoles,
                      double paintMs) override {
        self.RenderOverlay(c, ui, dirtyPx, hitRectsPx, hitRoles, paintMs);
    }

    void OnAfterPresent(HWND /*hwnd*/, double presentMs, int clientW, int clientH) override {
        self.FinishPresent(presentMs, clientW, clientH);
    }

    void OnAfterSyncControls(HWND /*hwnd*/, double uiaSyncMs, size_t peerCount) override {
        self.FinishSync(uiaSyncMs, peerCount);
    }

    bool ForceFullFrame(HWND /*hwnd*/) const override {
        // Full frames are required when the HUD or hit/dirty overlays are visible
        // so retained pixel scrolling cannot smear the diagnostic overlay.
        return self.enabled_ || self.show_dirty_ || self.show_hits_;
    }

    bool IsSamplingActive() const override {
        return self.enabled_ || self.show_dirty_ || self.show_hits_ || self.background_record_;
    }

    void OnLayoutLookup(bool hit) override {
        if (hit) ++self.pending_layout_hits_;
        else ++self.pending_layout_misses_;
    }

    void OnDestroy(HWND /*hwnd*/) override {
        self.Unhook();
        self.hwnd_ = nullptr;
        self.window_ = nullptr;
    }
};

PerformanceInspector::PerformanceInspector() : hook_(new HookImpl(*this)) {}

PerformanceInspector::~PerformanceInspector() {
    Detach();
    delete hook_;
    hook_ = nullptr;
}

void PerformanceInspector::Attach(AppWindow& window, const InspectorOptions& opts) {
    Detach();
    window_ = &window;
    hwnd_ = window.Handle();
    opts_ = opts;
    if (opts_.history_capacity < 16) opts_.history_capacity = 16;
    if (opts_.history_capacity > 1024) opts_.history_capacity = 1024;
    samples_.clear();
    samples_.reserve(opts_.history_capacity);
    selected_index_ = static_cast<size_t>(-1);
    enabled_ = opts_.start_enabled;
    paused_ = false;
    recording_ = true;
    background_record_ = false;
    dwm_baseline_ok_ = false;
    last_present_sec_ = 0.0;
    EnsureHooked();
    if (enabled_ && hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void PerformanceInspector::Detach() {
    Unhook();
    window_ = nullptr;
    hwnd_ = nullptr;
    hud_visible_ = false;
    hud_buttons_.clear();
}

void PerformanceInspector::EnsureHooked() {
    if (hwnd_ && hook_) {
        detail::RegisterInspectorHook(hwnd_, hook_);
    }
}

void PerformanceInspector::Unhook() {
    if (hwnd_ && hook_) {
        detail::UnregisterInspectorHook(hwnd_, hook_);
    }
}

void PerformanceInspector::SetEnabled(bool enabled) {
    if (enabled_ == enabled) return;
    enabled_ = enabled;
    hud_visible_ = enabled;
    if (hwnd_ && IsWindow(hwnd_)) InvalidateRect(hwnd_, nullptr, FALSE);
}

void PerformanceInspector::Toggle() {
    SetEnabled(!enabled_);
}

void PerformanceInspector::SetPaused(bool paused) {
    paused_ = paused;
    if (hwnd_ && IsWindow(hwnd_)) InvalidateRect(hwnd_, nullptr, FALSE);
}

void PerformanceInspector::SetShowDirtyOverlay(bool show) {
    show_dirty_ = show;
    if (hwnd_ && IsWindow(hwnd_)) InvalidateRect(hwnd_, nullptr, FALSE);
}

void PerformanceInspector::SetShowHitBounds(bool show) {
    show_hits_ = show;
    if (hwnd_ && IsWindow(hwnd_)) InvalidateRect(hwnd_, nullptr, FALSE);
}

void PerformanceInspector::SetRecording(bool record) {
    recording_ = record;
    background_record_ = record;
}

void PerformanceInspector::RecordLayoutPhase(double ms) {
    if (!recording_ || paused_ || !std::isfinite(ms) || ms < 0.0) return;
    pending_layout_ms_ += ms;
}

void PerformanceInspector::RecordInputEvent(const char* fixedTag, double timestampSec) {
    last_input_sec_ = timestampSec;
    CopyTag(last_trigger_, fixedTag);
}

void PerformanceInspector::ReportListMetrics(size_t visibleRows, uint64_t cacheHits, uint64_t cacheMisses) {
    ext_visible_rows_ = visibleRows;
    ext_cache_hits_ = cacheHits;
    ext_cache_misses_ = cacheMisses;
    ext_metrics_set_ = true;
}

void PerformanceInspector::ClearSamples() {
    samples_.clear();
    selected_index_ = static_cast<size_t>(-1);
    last_export_ok_ = -1;
}

bool PerformanceInspector::SelectSlowestFrame() {
    if (samples_.empty()) return false;
    size_t best = 0;
    double bestMs = samples_[0].cpu_total_ms;
    for (size_t i = 1; i < samples_.size(); ++i) {
        if (samples_[i].cpu_total_ms > bestMs) {
            bestMs = samples_[i].cpu_total_ms;
            best = i;
        }
    }
    selected_index_ = best;
    if (hwnd_ && IsWindow(hwnd_)) InvalidateRect(hwnd_, nullptr, FALSE);
    return true;
}

bool PerformanceInspector::SelectFrame(size_t index) {
    if (index >= samples_.size()) return false;
    selected_index_ = index;
    return true;
}

const FrameSample* PerformanceInspector::SelectedSample() const {
    if (selected_index_ < samples_.size()) return &samples_[selected_index_];
    return samples_.empty() ? nullptr : &samples_.back();
}

const FrameSample* PerformanceInspector::LatestSample() const {
    return samples_.empty() ? nullptr : &samples_.back();
}

double PerformanceInspector::Percentile(std::vector<double> values, double pct) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    pct = std::clamp(pct, 0.0, 100.0);
    size_t rank = static_cast<size_t>(std::ceil((pct / 100.0) * static_cast<double>(values.size())));
    if (rank == 0) rank = 1;
    return values[(std::min)(rank - 1, values.size() - 1)];
}

float PerformanceInspector::ComputeDirtyFraction(const std::vector<RECT>& dirtyPx, int widthPx, int heightPx) {
    if (widthPx <= 0 || heightPx <= 0) return 1.0f;
    if (dirtyPx.empty()) return 1.0f;
    const double total = static_cast<double>(widthPx) * static_cast<double>(heightPx);
    RECT bounds{0, 0, widthPx, heightPx};
    // Approximate union without double-counting nested pairs by merging identical/overlapping bounding boxes
    // or computing scanline union when there are multiple rectangles.
    if (dirtyPx.size() == 1) {
        RECT r{};
        if (!IntersectRect(&r, &dirtyPx[0], &bounds)) return 0.0f;
        double area = static_cast<double>(r.right - r.left) * static_cast<double>(r.bottom - r.top);
        return static_cast<float>(std::clamp(area / total, 0.0, 1.0));
    }
    // Simple exact union via clamped sweep on X coordinates.
    std::vector<LONG> xs;
    xs.reserve(dirtyPx.size() * 2);
    std::vector<RECT> clipped;
    clipped.reserve(dirtyPx.size());
    for (const auto& src : dirtyPx) {
        RECT r{};
        if (IntersectRect(&r, &src, &bounds)) {
            clipped.push_back(r);
            xs.push_back(r.left);
            xs.push_back(r.right);
        }
    }
    if (clipped.empty()) return 0.0f;
    std::sort(xs.begin(), xs.end());
    xs.erase(std::unique(xs.begin(), xs.end()), xs.end());
    double covered = 0.0;
    std::vector<std::pair<LONG, LONG>> spans;
    for (size_t i = 0; i + 1 < xs.size(); ++i) {
        LONG x0 = xs[i], x1 = xs[i + 1];
        spans.clear();
        for (const auto& r : clipped) {
            if (r.left <= x0 && r.right >= x1) spans.emplace_back(r.top, r.bottom);
        }
        if (spans.empty()) continue;
        std::sort(spans.begin(), spans.end());
        LONG curL = spans[0].first, curR = spans[0].second;
        double yLen = 0.0;
        for (size_t j = 1; j < spans.size(); ++j) {
            if (spans[j].first <= curR) curR = (std::max)(curR, spans[j].second);
            else {
                yLen += static_cast<double>(curR - curL);
                curL = spans[j].first;
                curR = spans[j].second;
            }
        }
        yLen += static_cast<double>(curR - curL);
        covered += yLen * static_cast<double>(x1 - x0);
    }
    return static_cast<float>(std::clamp(covered / total, 0.0, 1.0));
}

InspectorSummary PerformanceInspector::Summary() const {
    InspectorSummary out;
    out.sample_count = samples_.size();
    if (samples_.empty()) return out;
    std::vector<double> cpu, ev, disp, lay, pnt, pres, uia;
    cpu.reserve(samples_.size());
    ev.reserve(samples_.size());
    disp.reserve(samples_.size());
    lay.reserve(samples_.size());
    pnt.reserve(samples_.size());
    pres.reserve(samples_.size());
    uia.reserve(samples_.size());
    double dirtySum = 0.0;
    for (const auto& s : samples_) {
        cpu.push_back(s.cpu_total_ms);
        if (s.event_to_present_ms > 0.0) ev.push_back(s.event_to_present_ms);
        if (s.display_interval_ms > 0.0) disp.push_back(s.display_interval_ms);
        lay.push_back(s.layout_ms);
        pnt.push_back(s.paint_ms);
        pres.push_back(s.present_ms);
        uia.push_back(s.uia_sync_ms);
        dirtySum += static_cast<double>(s.dirty_area_fraction);
    }
    out.p50_cpu_ms = Percentile(cpu, 50.0);
    out.p95_cpu_ms = Percentile(cpu, 95.0);
    out.p99_cpu_ms = Percentile(cpu, 99.0);
    out.p50_event_ms = Percentile(ev, 50.0);
    out.p95_event_ms = Percentile(ev, 95.0);
    out.p50_display_ms = Percentile(disp, 50.0);
    out.p50_layout_ms = Percentile(lay, 50.0);
    out.p50_paint_ms = Percentile(pnt, 50.0);
    out.p50_present_ms = Percentile(pres, 50.0);
    out.p50_uia_ms = Percentile(uia, 50.0);
    out.avg_dirty_fraction = static_cast<float>(dirtySum / static_cast<double>(samples_.size()));
    return out;
}

void PerformanceInspector::SampleDwmTiming(FrameSample& s) {
    DWM_TIMING_INFO info{};
    info.cbSize = sizeof(info);
    if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &info))) {
        if (info.rateRefresh.uiDenominator > 0) {
            double hz = static_cast<double>(info.rateRefresh.uiNumerator) /
                        static_cast<double>(info.rateRefresh.uiDenominator);
            if (std::isfinite(hz) && hz >= 10.0 && hz <= 1000.0) {
                s.dwm_refresh_hz = hz;
                s.vblank_period_ms = 1000.0 / hz;
            }
        }
        uint64_t dropped = static_cast<uint64_t>(info.cFramesDropped);
        if (dwm_baseline_ok_ && dropped >= last_dwm_dropped_) {
            s.dwm_dropped_delta = dropped - last_dwm_dropped_;
        }
        last_dwm_dropped_ = dropped;
        dwm_baseline_ok_ = true;
    }
}

void PerformanceInspector::BeginFrame(bool partial) {
    if (has_pending_sample_) {
        CommitPendingSample();
    }
    pending_sample_ = {};
    pending_sample_.frame_index = ++frame_counter_;
    pending_sample_.timestamp_sec = MonotonicSec();
    pending_sample_.partial_frame = partial;
    CopyTag(pending_sample_.trigger, last_trigger_);
    pending_layout_hits_ = 0;
    pending_layout_misses_ = 0;
    pending_layout_ms_ = 0.0;
    ext_metrics_set_ = false;
    has_pending_sample_ = true;
}

void PerformanceInspector::RenderOverlay(Canvas& c, UiContext& ui,
                                         const std::vector<RECT>& dirtyPx,
                                         const std::vector<RECT>& hitRectsPx,
                                         const std::vector<const char*>& hitRoles,
                                         double paintMs) {
    if (!has_pending_sample_) BeginFrame(false);
    pending_sample_.paint_ms = paintMs;
    pending_sample_.layout_ms = pending_layout_ms_;
    pending_sample_.hit_regions = hitRectsPx.size();
    pending_sample_.dirty_area_fraction = ComputeDirtyFraction(dirtyPx, c.WidthPx(), c.HeightPx());
    if (ext_metrics_set_) {
        pending_sample_.visible_rows = ext_visible_rows_;
        pending_sample_.cache_hits = ext_cache_hits_;
        pending_sample_.cache_misses = ext_cache_misses_;
    } else {
        pending_sample_.cache_hits = pending_layout_hits_;
        pending_sample_.cache_misses = pending_layout_misses_;
    }
    last_dirty_px_ = dirtyPx;

    const float scale = (std::max)(0.5f, c.Scale());

    // Optional dirty-rectangle overlay (drawn before HUD, inside the same single BitBlt).
    if (show_dirty_ && !dirtyPx.empty()) {
        for (const auto& r : dirtyPx) {
            float l = static_cast<float>(r.left) / scale;
            float t = static_cast<float>(r.top) / scale;
            float rr = static_cast<float>(r.right) / scale;
            float b = static_cast<float>(r.bottom) / scale;
            c.FillRect(l, t, rr, b, 0xf59e0b, 0.14f);
            c.StrokeRoundRect(l, t, rr, b, 1.0f, 1.5f, 0xf59e0b, 0.85f);
        }
    }

    // Optional hit-region bounds overlay.
    if (show_hits_ && !hitRectsPx.empty()) {
        for (size_t i = 0; i < hitRectsPx.size(); ++i) {
            const auto& r = hitRectsPx[i];
            float l = static_cast<float>(r.left) / scale;
            float t = static_cast<float>(r.top) / scale;
            float rr = static_cast<float>(r.right) / scale;
            float b = static_cast<float>(r.bottom) / scale;
            const char* role = (i < hitRoles.size() && hitRoles[i]) ? hitRoles[i] : "btn";
            uint32_t col = 0x38bdf8;
            if (std::strcmp(role, "check") == 0) col = 0x10b981;
            else if (std::strcmp(role, "radio") == 0) col = 0xa855f7;
            c.StrokeRoundRect(l, t, rr, b, 2.0f, 1.0f, col, 0.85f);
        }
    }

    hud_buttons_.clear();
    hud_visible_ = enabled_;
    if (!enabled_) return;

    const auto& theme = ui.GetTheme();
    const float wDip = c.WidthDip();
    const float hDip = c.HeightDip();
    hud_w_ = (std::min)(430.0f, (std::max)(280.0f, wDip - 24.0f));
    hud_h_ = (std::min)(276.0f, (std::max)(220.0f, hDip - 24.0f));
    hud_x_ = (std::max)(12.0f, wDip - hud_w_ - 12.0f);
    hud_y_ = (std::max)(12.0f, hDip - hud_h_ - 12.0f);

    const uint32_t panelBg = theme.is_dark ? 0x0f1520 : 0xf8fafc;
    const uint32_t barBg = theme.is_dark ? 0x1b2434 : 0xe2e8f0;
    const uint32_t borderCol = theme.accent;
    const uint32_t fg = theme.text;
    const uint32_t fg2 = theme.text2;

    c.FillRoundRect(hud_x_, hud_y_, hud_x_ + hud_w_, hud_y_ + hud_h_, 10.0f, panelBg, 0.94f);
    c.StrokeRoundRect(hud_x_, hud_y_, hud_x_ + hud_w_, hud_y_ + hud_h_, 10.0f, 1.2f, borderCol, 0.85f);

    const float pad = 10.0f;
    float y = hud_y_ + 8.0f;
    c.DrawTextW(paused_ ? L"Inspector  [PAUSED]" : L"Inspector  [F12]",
                hud_x_ + pad, y, 180.0f, 20.0f, 12.0f, borderCol, true);

    auto drawBtn = [&](const wchar_t* label, float bx, float bw, bool active, int action) {
        uint32_t bg = active ? theme.accent : barBg;
        uint32_t textCol = active ? theme.accent_text : fg;
        c.FillRoundRect(bx, y - 1.0f, bx + bw, y + 19.0f, 4.0f, bg);
        c.DrawTextW(label, bx + 2.0f, y + 1.0f, bw - 4.0f, 16.0f, 10.0f,
                    textCol, active, Canvas::Align::Center);
        hud_buttons_.push_back({bx, y - 1.0f, bw, 20.0f, action});
    };

    float right = hud_x_ + hud_w_ - pad;
    right -= 24.0f;
    drawBtn(L"X", right, 24.0f, false, kActClose);
    right -= 54.0f;
    drawBtn(L"Export", right, 50.0f, last_export_ok_ == 1, kActExport);
    right -= 42.0f;
    drawBtn(L"Hits", right, 38.0f, show_hits_, kActHits);
    right -= 46.0f;
    drawBtn(L"Dirty", right, 42.0f, show_dirty_, kActDirty);
    right -= 56.0f;
    drawBtn(L"Slowest", right, 52.0f, false, kActSlowest);
    right -= 48.0f;
    drawBtn(paused_ ? L"Play" : L"Pause", right, 44.0f, paused_, kActPause);

    y += 26.0f;
    const InspectorSummary sum = Summary();
    const FrameSample* sel = SelectedSample();
    const FrameSample* cur = sel ? sel : &pending_sample_;

    // Frame duration graph
    graph_x_ = hud_x_ + pad;
    graph_y_ = y;
    graph_w_ = hud_w_ - pad * 2.0f;
    graph_h_ = 64.0f;
    c.FillRoundRect(graph_x_, graph_y_, graph_x_ + graph_w_, graph_y_ + graph_h_, 5.0f, barBg);

    const double maxScaleMs = (std::max)(16.0, sum.p99_cpu_ms * 1.25);
    auto budgetY = [&](double ms) {
        return graph_y_ + graph_h_ - static_cast<float>(std::clamp(ms / maxScaleMs, 0.0, 1.0) * (graph_h_ - 4.0f)) - 2.0f;
    };
    const float y4 = budgetY(4.0);
    c.Line(graph_x_ + 2.0f, y4, graph_x_ + graph_w_ - 2.0f, y4, 1.0f, theme.success, 0.45f);
    if (cur->vblank_period_ms > 0.5 && cur->vblank_period_ms < maxScaleMs) {
        const float yv = budgetY(cur->vblank_period_ms);
        c.Line(graph_x_ + 2.0f, yv, graph_x_ + graph_w_ - 2.0f, yv, 1.0f, theme.warning, 0.55f);
    }

    if (!samples_.empty()) {
        const size_t n = samples_.size();
        const float step = graph_w_ / static_cast<float>((std::max)(size_t{1}, n));
        const float bw = (std::max)(1.0f, step - 0.5f);
        for (size_t i = 0; i < n; ++i) {
            const auto& s = samples_[i];
            float bh = static_cast<float>(std::clamp(s.cpu_total_ms / maxScaleMs, 0.04, 1.0) * (graph_h_ - 4.0f));
            float bx = graph_x_ + static_cast<float>(i) * step;
            float by = graph_y_ + graph_h_ - 2.0f - bh;
            uint32_t col = s.cpu_total_ms <= 4.0 ? theme.success
                           : (s.cpu_total_ms <= 16.0 ? theme.warning : theme.danger);
            if (i == selected_index_) col = 0xffffff;
            c.FillRect(bx, by, bx + bw, graph_y_ + graph_h_ - 2.0f, col);
        }
    }

    y += graph_h_ + 8.0f;
    wchar_t line[256]{};
    std::swprintf(line, std::size(line),
                  L"CPU p50/p95/p99: %.2f / %.2f / %.2f ms  (%zu frames)",
                  sum.p50_cpu_ms, sum.p95_cpu_ms, sum.p99_cpu_ms, sum.sample_count);
    c.DrawTextW(line, hud_x_ + pad, y, hud_w_ - pad * 2.0f, 16.0f, 10.5f, fg, false, Canvas::Align::Left, false, true);
    y += 16.0f;

    std::swprintf(line, std::size(line),
                  L"Display: %.1f Hz (vblank %.2f ms) | DWM interval: %.2f ms",
                  cur->dwm_refresh_hz, cur->vblank_period_ms, sum.p50_display_ms);
    c.DrawTextW(line, hud_x_ + pad, y, hud_w_ - pad * 2.0f, 16.0f, 10.5f, fg2, false, Canvas::Align::Left, false, true);
    y += 18.0f;

    // Stacked phase breakdown bar for selected frame
    const double totalPhase = (std::max)(0.01, cur->layout_ms + cur->paint_ms + cur->present_ms + cur->uia_sync_ms);
    const float barX = hud_x_ + pad;
    const float barW = hud_w_ - pad * 2.0f;
    const float barH = 10.0f;
    c.FillRoundRect(barX, y, barX + barW, y + barH, 3.0f, barBg);
    float px = barX;
    auto seg = [&](double ms, uint32_t col) {
        if (ms <= 0.0) return;
        float sw = static_cast<float>((ms / totalPhase) * barW);
        c.FillRect(px, y, (std::min)(barX + barW, px + sw), y + barH, col);
        px += sw;
    };
    seg(cur->layout_ms, 0x38bdf8);
    seg(cur->paint_ms, 0x10b981);
    seg(cur->present_ms, 0xf59e0b);
    seg(cur->uia_sync_ms, 0xa855f7);
    y += 14.0f;

    wchar_t trigW[24]{};
    for (size_t i = 0; cur->trigger[i] != '\0' && i < 23; ++i) {
        trigW[i] = static_cast<wchar_t>(static_cast<unsigned char>(cur->trigger[i]));
    }
    std::swprintf(line, std::size(line),
                  L"Frame #%llu [%ls]  ev->out: %.2f ms",
                  static_cast<unsigned long long>(cur->frame_index), trigW, cur->event_to_present_ms);
    c.DrawTextW(line, hud_x_ + pad, y, hud_w_ - pad * 2.0f, 16.0f, 10.5f, fg, false, Canvas::Align::Left, false, true);
    y += 16.0f;

    std::swprintf(line, std::size(line),
                  L"Lay: %.2f | Pnt: %.2f | BitBlt: %.2f | UIA: %.2f ms",
                  cur->layout_ms, cur->paint_ms, cur->present_ms, cur->uia_sync_ms);
    c.DrawTextW(line, hud_x_ + pad, y, hud_w_ - pad * 2.0f, 16.0f, 10.5f, fg2, false, Canvas::Align::Left, false, true);
    y += 16.0f;

    const double totalCache = static_cast<double>(cur->cache_hits + cur->cache_misses);
    const double hitPct = totalCache > 0.0 ? (100.0 * static_cast<double>(cur->cache_hits) / totalCache) : 0.0;
    std::swprintf(line, std::size(line),
                  L"Dirty: %.1f%% (%ls) | Rows: %zu | Hits: %zu",
                  cur->dirty_area_fraction * 100.0f,
                  cur->partial_frame ? L"partial" : L"full",
                  cur->visible_rows, cur->hit_regions);
    c.DrawTextW(line, hud_x_ + pad, y, hud_w_ - pad * 2.0f, 16.0f, 10.5f, fg2, false, Canvas::Align::Left, false, true);
    y += 16.0f;

    std::swprintf(line, std::size(line),
                  L"Cache: %.0f%% (%llu/%llu) | Live HWNDs: %zu | Drop: %llu",
                  hitPct,
                  static_cast<unsigned long long>(cur->cache_hits),
                  static_cast<unsigned long long>(cur->cache_misses),
                  cur->live_hwnds,
                  static_cast<unsigned long long>(cur->dwm_dropped_delta));
    c.DrawTextW(line, hud_x_ + pad, y, hud_w_ - pad * 2.0f, 16.0f, 10.5f, fg2, false, Canvas::Align::Left, false, true);
    y += 18.0f;

    if (last_export_ok_ == 1) {
        c.DrawTextW(L"Trace exported (metadata only, no user text)", hud_x_ + pad, y,
                    hud_w_ - pad * 2.0f, 16.0f, 10.0f, theme.success);
    } else if (last_export_ok_ == 0) {
        c.DrawTextW(L"Trace export failed", hud_x_ + pad, y,
                    hud_w_ - pad * 2.0f, 16.0f, 10.0f, theme.danger);
    } else {
        c.DrawTextW(L"Click graph bar to inspect frame | Ctrl+Shift+I / F12",
                    hud_x_ + pad, y, hud_w_ - pad * 2.0f, 16.0f, 10.0f, theme.muted);
    }
}

void PerformanceInspector::FinishPresent(double presentMs, int /*clientW*/, int /*clientH*/) {
    if (!has_pending_sample_) return;
    pending_sample_.present_ms = presentMs;
    const double now = MonotonicSec();
    if (last_present_sec_ > 0.0 && now >= last_present_sec_) {
        pending_sample_.display_interval_ms = (now - last_present_sec_) * 1000.0;
    }
    last_present_sec_ = now;
    if (last_input_sec_ > 0.0 && now >= last_input_sec_) {
        double evMs = (now - last_input_sec_) * 1000.0;
        if (evMs <= 2000.0) pending_sample_.event_to_present_ms = evMs;
    }
    SampleDwmTiming(pending_sample_);
    pending_sample_.live_hwnds = CountLiveChildHwnds(hwnd_);
    // Commit on present if the window doesn't invoke SyncControls afterwards.
    pending_sample_.cpu_total_ms = pending_sample_.layout_ms + pending_sample_.paint_ms +
                                   pending_sample_.present_ms + pending_sample_.uia_sync_ms;
}

void PerformanceInspector::FinishSync(double uiaSyncMs, size_t peerCount) {
    if (!has_pending_sample_) return;
    pending_sample_.uia_sync_ms = uiaSyncMs;
    pending_sample_.live_hwnds = (std::max)(pending_sample_.live_hwnds, peerCount);
    pending_sample_.cpu_total_ms = pending_sample_.layout_ms + pending_sample_.paint_ms +
                                   pending_sample_.present_ms + pending_sample_.uia_sync_ms;
    CommitPendingSample();
}

void PerformanceInspector::CommitPendingSample() {
    if (!has_pending_sample_) return;
    has_pending_sample_ = false;
    if (!recording_ || paused_) return;
    if (samples_.size() >= opts_.history_capacity) {
        samples_.erase(samples_.begin());
        if (selected_index_ != static_cast<size_t>(-1)) {
            selected_index_ = selected_index_ > 0 ? (selected_index_ - 1) : 0;
        }
    }
    samples_.push_back(pending_sample_);
}

bool PerformanceInspector::HandlePanelClick(float xDip, float yDip) {
    if (!hud_visible_) return false;
    if (xDip < hud_x_ || xDip > hud_x_ + hud_w_ || yDip < hud_y_ || yDip > hud_y_ + hud_h_) {
        return false;
    }
    for (const auto& btn : hud_buttons_) {
        if (xDip >= btn.x && xDip <= btn.x + btn.w && yDip >= btn.y && yDip <= btn.y + btn.h) {
            switch (btn.action) {
                case kActPause: SetPaused(!paused_); break;
                case kActSlowest: SelectSlowestFrame(); break;
                case kActDirty: SetShowDirtyOverlay(!show_dirty_); break;
                case kActHits: SetShowHitBounds(!show_hits_); break;
                case kActClose: SetEnabled(false); break;
                case kActClear: ClearSamples(); break;
                case kActExport: {
                    std::filesystem::path dir = opts_.export_dir.empty()
                                                    ? std::filesystem::temp_directory_path()
                                                    : std::filesystem::path(opts_.export_dir);
                    wchar_t fname[64]{};
                    std::swprintf(fname, std::size(fname), L"winzero-trace-%llu.json",
                                  static_cast<unsigned long long>(frame_counter_));
                    auto outPath = dir / fname;
                    last_export_ok_ = ExportTrace(outPath) ? 1 : 0;
                    if (last_export_ok_ == 1) last_export_path_ = outPath.wstring();
                    if (hwnd_ && IsWindow(hwnd_)) InvalidateRect(hwnd_, nullptr, FALSE);
                    break;
                }
                default: break;
            }
            return true;
        }
    }
    if (!samples_.empty() && xDip >= graph_x_ && xDip <= graph_x_ + graph_w_ &&
        yDip >= graph_y_ && yDip <= graph_y_ + graph_h_) {
        float frac = std::clamp((xDip - graph_x_) / (std::max)(1.0f, graph_w_), 0.0f, 0.9999f);
        size_t idx = static_cast<size_t>(frac * static_cast<float>(samples_.size()));
        selected_index_ = (std::min)(idx, samples_.size() - 1);
        if (hwnd_ && IsWindow(hwnd_)) InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    // Consume clicks inside the HUD box so underlying buttons don't fire accidentally.
    return true;
}

bool PerformanceInspector::ExportTrace(const std::filesystem::path& path) const {
    if (path.empty()) return false;
    // Commit any pending frame snapshot copy without mutating state.
    const InspectorSummary sum = Summary();
    std::string json;
    json.reserve(samples_.size() * 240 + 512);
    char header[512]{};
    std::snprintf(header, sizeof(header),
                  "{\"schema\":1,\"kind\":\"winzero_perf_trace\",\"privacy\":\"metadata_only\","
                  "\"sample_count\":%zu,\"p50_cpu_ms\":%.4f,\"p95_cpu_ms\":%.4f,\"p99_cpu_ms\":%.4f,"
                  "\"p50_event_ms\":%.4f,\"p95_event_ms\":%.4f,\"p50_display_ms\":%.4f,"
                  "\"avg_dirty_fraction\":%.4f,\"frames\":[",
                  sum.sample_count, sum.p50_cpu_ms, sum.p95_cpu_ms, sum.p99_cpu_ms,
                  sum.p50_event_ms, sum.p95_event_ms, sum.p50_display_ms,
                  sum.avg_dirty_fraction);
    json += header;
    for (size_t i = 0; i < samples_.size(); ++i) {
        const auto& s = samples_[i];
        char row[512]{};
        std::snprintf(row, sizeof(row),
                      "%s{\"frame\":%llu,\"trigger\":\"%s\",\"event_ms\":%.4f,"
                      "\"layout_ms\":%.4f,\"paint_ms\":%.4f,\"present_ms\":%.4f,"
                      "\"uia_sync_ms\":%.4f,\"cpu_ms\":%.4f,\"display_interval_ms\":%.4f,"
                      "\"dwm_hz\":%.2f,\"vblank_ms\":%.4f,\"dwm_dropped\":%llu,"
                      "\"dirty\":%.4f,\"partial\":%s,\"visible_rows\":%zu,"
                      "\"cache_hits\":%llu,\"cache_misses\":%llu,\"live_hwnds\":%zu,\"hits\":%zu}",
                      i ? "," : "",
                      static_cast<unsigned long long>(s.frame_index),
                      s.trigger,
                      s.event_to_present_ms,
                      s.layout_ms, s.paint_ms, s.present_ms, s.uia_sync_ms, s.cpu_total_ms,
                      s.display_interval_ms, s.dwm_refresh_hz, s.vblank_period_ms,
                      static_cast<unsigned long long>(s.dwm_dropped_delta),
                      s.dirty_area_fraction, s.partial_frame ? "true" : "false",
                      s.visible_rows,
                      static_cast<unsigned long long>(s.cache_hits),
                      static_cast<unsigned long long>(s.cache_misses),
                      s.live_hwnds, s.hit_regions);
        json += row;
    }
    json += "]}\n";
    return WriteFileString(path, json);
}

}  // namespace wz
