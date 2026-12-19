#pragma once

#include "winzero/window.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace wz {

enum class FramePhase {
    Layout = 0,
    Paint,
    Present,
    UiaSync,
};

// Privacy-safe frame metrics: contains only timings, geometry ratios, counters,
// and a fixed trigger tag — never document text, window titles, or user paths.
struct FrameSample {
    uint64_t frame_index = 0;
    double timestamp_sec = 0.0;
    double event_to_present_ms = 0.0;
    double layout_ms = 0.0;
    double paint_ms = 0.0;
    double present_ms = 0.0;
    double uia_sync_ms = 0.0;
    double cpu_total_ms = 0.0;
    double display_interval_ms = 0.0;
    double dwm_refresh_hz = 0.0;
    double vblank_period_ms = 0.0;
    uint64_t dwm_dropped_delta = 0;
    float dirty_area_fraction = 1.0f;
    bool partial_frame = false;
    size_t visible_rows = 0;
    uint64_t cache_hits = 0;
    uint64_t cache_misses = 0;
    size_t live_hwnds = 0;
    size_t hit_regions = 0;
    char trigger[24]{};
};

struct InspectorSummary {
    double p50_cpu_ms = 0.0;
    double p95_cpu_ms = 0.0;
    double p99_cpu_ms = 0.0;
    double p50_event_ms = 0.0;
    double p95_event_ms = 0.0;
    double p50_display_ms = 0.0;
    double p50_layout_ms = 0.0;
    double p50_paint_ms = 0.0;
    double p50_present_ms = 0.0;
    double p50_uia_ms = 0.0;
    float avg_dirty_fraction = 0.0f;
    size_t sample_count = 0;
};

struct InspectorOptions {
    UINT toggle_vk = VK_F12;
    bool allow_ctrl_shift_i = true;
    bool start_enabled = false;
    size_t history_capacity = 240;
    std::wstring export_dir;
};

// Toggleable visual performance inspector overlay for AppWindow / RegionWindow.
// When disabled, adds only a single relaxed atomic load on paint/message paths.
class PerformanceInspector {
public:
    PerformanceInspector();
    ~PerformanceInspector();
    PerformanceInspector(const PerformanceInspector&) = delete;
    PerformanceInspector& operator=(const PerformanceInspector&) = delete;

    void Attach(AppWindow& window, const InspectorOptions& opts = {});
    void Detach();
    bool IsAttached() const { return hwnd_ != nullptr; }

    void SetEnabled(bool enabled);
    bool IsEnabled() const { return enabled_; }
    void Toggle();

    void SetPaused(bool paused);
    bool IsPaused() const { return paused_; }

    void SetShowDirtyOverlay(bool show);
    bool ShowDirtyOverlay() const { return show_dirty_; }

    void SetShowHitBounds(bool show);
    bool ShowHitBounds() const { return show_hits_; }

    void SetRecording(bool record);
    bool IsRecording() const { return recording_; }

    // Manual phase timing and external list/cache telemetry for the active frame.
    void RecordLayoutPhase(double ms);
    void RecordInputEvent(const char* fixedTag, double timestampSec = MonotonicSec());
    void ReportListMetrics(size_t visibleRows, uint64_t cacheHits, uint64_t cacheMisses);

    // Frame inspection and export
    void ClearSamples();
    bool SelectSlowestFrame();
    bool SelectFrame(size_t index);
    const FrameSample* SelectedSample() const;
    const FrameSample* LatestSample() const;
    size_t SampleCount() const { return samples_.size(); }
    const std::vector<FrameSample>& Samples() const { return samples_; }
    InspectorSummary Summary() const;
    bool ExportTrace(const std::filesystem::path& path) const;
    std::wstring LastExportPath() const { return last_export_path_; }

    // Utility: compute percentile (nearest-rank) for any non-empty vector.
    static double Percentile(std::vector<double> values, double pct);

    // Utility: compute dirty rectangle area ratio clamped to [0, 1].
    static float ComputeDirtyFraction(const std::vector<RECT>& dirtyPx, int widthPx, int heightPx);

private:
    struct HookImpl;
    friend struct HookImpl;

    void EnsureHooked();
    void Unhook();
    void BeginFrame(bool partial);
    void RenderOverlay(Canvas& c, UiContext& ui,
                       const std::vector<RECT>& dirtyPx,
                       const std::vector<RECT>& hitRectsPx,
                       const std::vector<const char*>& hitRoles,
                       double paintMs);
    void FinishPresent(double presentMs, int clientW, int clientH);
    void FinishSync(double uiaSyncMs, size_t peerCount);
    void CommitPendingSample();
    bool HandlePanelClick(float xDip, float yDip);
    void SampleDwmTiming(FrameSample& s);

    AppWindow* window_ = nullptr;
    HWND hwnd_ = nullptr;
    InspectorOptions opts_;
    HookImpl* hook_ = nullptr;

    bool enabled_ = false;
    bool paused_ = false;
    bool recording_ = true;
    bool background_record_ = false;
    bool show_dirty_ = false;
    bool show_hits_ = false;

    uint64_t frame_counter_ = 0;
    uint64_t pending_layout_hits_ = 0;
    uint64_t pending_layout_misses_ = 0;
    double pending_layout_ms_ = 0.0;
    double last_input_sec_ = 0.0;
    char last_trigger_[24] = "init";

    size_t ext_visible_rows_ = 0;
    uint64_t ext_cache_hits_ = 0;
    uint64_t ext_cache_misses_ = 0;
    bool ext_metrics_set_ = false;

    bool has_pending_sample_ = false;
    FrameSample pending_sample_{};
    std::vector<RECT> last_dirty_px_;
    double last_present_sec_ = 0.0;
    uint64_t last_dwm_dropped_ = 0;
    bool dwm_baseline_ok_ = false;

    std::vector<FrameSample> samples_;
    size_t selected_index_ = static_cast<size_t>(-1);
    std::wstring last_export_path_;

    // Last rendered HUD geometry (in DIPs) for direct click handling without polluting UiContext hits.
    struct HudButton {
        float x = 0, y = 0, w = 0, h = 0;
        int action = 0;
    };
    std::vector<HudButton> hud_buttons_;
    float hud_x_ = 0, hud_y_ = 0, hud_w_ = 0, hud_h_ = 0;
    float graph_x_ = 0, graph_y_ = 0, graph_w_ = 0, graph_h_ = 0;
    bool hud_visible_ = false;
    int last_export_ok_ = -1;
};

class ScopedLayoutTimer {
public:
    explicit ScopedLayoutTimer(PerformanceInspector* inspector)
        : inspector_(inspector), start_((inspector && inspector->IsRecording()) ? MonotonicSec() : 0.0) {}
    ~ScopedLayoutTimer() {
        if (inspector_ && start_ > 0.0) {
            inspector_->RecordLayoutPhase((MonotonicSec() - start_) * 1000.0);
        }
    }
    ScopedLayoutTimer(const ScopedLayoutTimer&) = delete;
    ScopedLayoutTimer& operator=(const ScopedLayoutTimer&) = delete;

private:
    PerformanceInspector* inspector_;
    double start_;
};

}  // namespace wz
