#include "winzero/inspector.h"
#include "winzero/region.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "inspector fail line %d: %s\n", __LINE__, #x); return 1; } } while (false)

namespace {

int RunUnitTests() {
    std::vector<double> vals = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    CHECK(wz::PerformanceInspector::Percentile(vals, 50.0) == 5.0);
    CHECK(wz::PerformanceInspector::Percentile(vals, 95.0) == 10.0);
    CHECK(wz::PerformanceInspector::Percentile(vals, 99.0) == 10.0);

    // Dirty fraction union (overlapping rects must not double-count)
    std::vector<RECT> dirty = {{0, 0, 50, 50}, {25, 25, 75, 75}};
    float frac = wz::PerformanceInspector::ComputeDirtyFraction(dirty, 100, 100);
    CHECK(std::fabs(frac - 0.4375f) < 0.005f);  // (2500 + 2500 - 625) / 10000

    std::vector<RECT> full = {{0, 0, 100, 100}};
    CHECK(std::fabs(wz::PerformanceInspector::ComputeDirtyFraction(full, 100, 100) - 1.0f) < 1e-4f);

    // Privacy check on empty/standalone export
    wz::PerformanceInspector insp;
    insp.RecordInputEvent("SUPER_SECRET_USER_TEXT_DO_NOT_LEAK/path");
    auto tmp = std::filesystem::temp_directory_path() / "wz_insp_unit_trace.json";
    std::filesystem::remove(tmp);
    CHECK(insp.ExportTrace(tmp));
    std::ifstream ifs(tmp);
    std::stringstream ss;
    ss << ifs.rdbuf();
    std::string json = ss.str();
    ifs.close();
    std::filesystem::remove(tmp);
    CHECK(json.find("metadata_only") != std::string::npos);
    CHECK(json.find("SUPER_SECRET") == std::string::npos);
    CHECK(json.find("winzero_perf_trace") != std::string::npos);

    std::puts("inspector unit tests passed");
    return 0;
}

class InspWindowTest final : public wz::AppWindow {
    wz::PerformanceInspector insp_;
    wz::Canvas shot_;
    int stale_ = 0;
    bool ran_ = false;
    std::string secret_title_ = "SECRET_DOC_XYZ_9876";

public:
    bool passed = false;

protected:
    void OnAfterFirstFrame() override {
        insp_.Attach(*this, {VK_F12, true, false, 120, {}});
        shot_.Init();
        SetTimer(Handle(), 701, 40, nullptr);
    }

    void OnPaint(wz::Canvas& c, wz::UiContext& ui) override {
        wz::ScopedLayoutTimer lt(&insp_);
        c.DrawTextUtf8(secret_title_, 20.0f, 20.0f, 260.0f, 24.0f, 14.0f, ui.GetTheme().text);
        ui.Button(c, "btn_test", "Sample Button", 20.0f, 60.0f, 140.0f, 34.0f, [] {});
        insp_.ReportListMetrics(12, 40, 4);
    }

    void CheckSurface() {
        auto& c = GetCanvas();
        if (shot_.WidthPx() != c.WidthPx() || shot_.HeightPx() != c.HeightPx()) {
            shot_.Resize(c.WidthPx(), c.HeightPx(), DpiScale());
        }
        HDC dc = GetDCEx(Handle(), nullptr, DCX_CACHE);
        if (!dc || !BitBlt(shot_.MemoryDc(), 0, 0, c.WidthPx(), c.HeightPx(), dc, 0, 0, SRCCOPY)) {
            if (dc) ReleaseDC(Handle(), dc);
            ++stale_;
            return;
        }
        ReleaseDC(Handle(), dc);
        GdiFlush();
        for (int y = 0; y < c.HeightPx(); y += 8) {
            const auto* a = c.Scanline(y);
            const auto* b = shot_.Scanline(y);
            for (int x = 0; x < c.WidthPx(); x += 8) {
                if ((a[x] ^ b[x]) & 0xffffffu) ++stale_;
            }
        }
        RedrawWindow(Handle(), nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
    }

    void OnTimer(UINT_PTR id) override {
        if (id != 701 || ran_) return;
        ran_ = true;
        KillTimer(Handle(), 701);

        // Measure disabled baseline frames: with start_enabled=false and no SetRecording(true),
        // inspector MUST record 0 samples and skip QPC/DWM/overlay work completely.
        double tOff = wz::MonotonicSec();
        for (int i = 0; i < 12; ++i) {
            Invalidate();
            UpdateWindow(Handle());
        }
        double offMs = (wz::MonotonicSec() - tOff) * 1000.0 / 12.0;
        const size_t disabledSamples = insp_.SampleCount();
        if (disabledSamples != 0) {
            std::fprintf(stderr, "disabled inspector recorded %zu samples!\n", disabledSamples);
            RequestQuit();
            return;
        }

        // Toggle via F12
        SendMessageW(Handle(), WM_KEYDOWN, VK_F12, 0);
        if (!insp_.IsEnabled()) { RequestQuit(); return; }
        insp_.SetShowDirtyOverlay(true);
        insp_.SetShowHitBounds(true);

        double tOn = wz::MonotonicSec();
        for (int i = 0; i < 12; ++i) {
            Invalidate();
            UpdateWindow(Handle());
            CheckSurface();
        }
        double onMs = (wz::MonotonicSec() - tOn) * 1000.0 / 12.0;

        // Pause & slowest selection
        size_t beforePause = insp_.SampleCount();
        insp_.SetPaused(true);
        Invalidate();
        UpdateWindow(Handle());
        size_t afterPause = insp_.SampleCount();
        bool slowestOk = insp_.SelectSlowestFrame();

        // Export & verify privacy (no secret document text in JSON)
        auto out = std::filesystem::temp_directory_path() / "wz_insp_gui_trace.json";
        std::filesystem::remove(out);
        bool exported = insp_.ExportTrace(out);
        std::ifstream ifs(out);
        std::stringstream ss;
        ss << ifs.rdbuf();
        std::string json = ss.str();
        ifs.close();
        std::filesystem::remove(out);

        bool noLeak = (json.find(secret_title_) == std::string::npos);
        auto sum = insp_.Summary();
        passed = !stale_ && disabledSamples == 0 && beforePause > 0 && afterPause == beforePause && slowestOk &&
                 exported && noLeak && sum.sample_count > 0;
        std::printf("inspector gui: disabled_samples=%zu off=%.3fms on=%.3fms samples=%zu p50=%.3f p95=%.3f disp=%.2f stale=%d privacy=%d\n",
                    disabledSamples, offMs, onMs, sum.sample_count, sum.p50_cpu_ms, sum.p95_cpu_ms, sum.p50_display_ms, stale_, noLeak);
        insp_.Detach();
        RequestQuit();
    }
};

class PartialRegionTest final : public wz::RegionWindow {
    wz::PerformanceInspector insp_;
    uint64_t rev_ = 1;
    bool ran_ = false;
public:
    bool passed = false;
protected:
    wz::FrameKey RegionKey() const override { return {rev_, 1, 0, 0}; }
    void PaintArea(wz::Canvas& c, const RECT& dirty) override {
        float s = c.Scale();
        c.FillRect(dirty.left / s, dirty.top / s, dirty.right / s, dirty.bottom / s,
                   (rev_ % 2) ? 0x1e293b : 0x334155);
    }
    void OnAfterFirstFrame() override {
        insp_.Attach(*this, {VK_F12, true, false, 64, {}});
        insp_.SetRecording(true);
        SetTimer(Handle(), 702, 40, nullptr);
    }
    void OnTimer(UINT_PTR id) override {
        if (id != 702 || ran_) return;
        ran_ = true;
        KillTimer(Handle(), 702);
        // Prime full frame first
        Invalidate();
        UpdateWindow(Handle());
        // Partial region update covering < 20% of the window
        int w = GetCanvas().WidthPx();
        int h = GetCanvas().HeightPx();
        InvalidateRegion({0, 0, w / 4, h / 4});
        UpdateWindow(Handle());
        const auto* last = insp_.LatestSample();
        passed = last && last->partial_frame && last->dirty_area_fraction > 0.0f && last->dirty_area_fraction < 0.5f;
        std::printf("inspector region: partial=%d dirty=%.3f\n",
                    last ? last->partial_frame : -1, last ? last->dirty_area_fraction : -1.0f);
        insp_.Detach();
        RequestQuit();
    }
};

int RunWindowTests() {
    InspWindowTest app;
    wz::WindowOptions opts;
    opts.title = "SECRET_WINDOW_TITLE_4321";
    opts.class_name = "WinZero.InspectorTest";
    opts.width_dip = 620;
    opts.height_dip = 420;
    if (app.Run(GetModuleHandleW(nullptr), opts) || !app.passed) return 1;

    PartialRegionTest reg;
    wz::WindowOptions ropts;
    ropts.title = "WinZero Region Inspector Test";
    ropts.class_name = "WinZero.RegionInspectorTest";
    ropts.width_dip = 640;
    ropts.height_dip = 400;
    return (reg.Run(GetModuleHandleW(nullptr), ropts) || !reg.passed) ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--window") == 0) {
        return RunWindowTests();
    }
    return RunUnitTests();
}
