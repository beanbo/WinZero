#include "winzero/animation.h"
#include "winzero/winzero.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "anim fail line %d: %s\n", __LINE__, #x); return 1; } } while (false)

namespace {

int RunUnitTests() {
    // 1. Easing boundaries & monotonicity
    for (wz::Ease e : {wz::Ease::Linear, wz::Ease::OutCubic, wz::Ease::InOutCubic,
                       wz::Ease::OutQuad, wz::Ease::OutExpo, wz::Ease::OutQuint}) {
        CHECK(wz::EvaluateEase(e, -1.0f) == 0.0f);
        CHECK(wz::EvaluateEase(e, 0.0f) == 0.0f);
        CHECK(wz::EvaluateEase(e, 1.0f) == 1.0f);
        CHECK(wz::EvaluateEase(e, 2.0f) == 1.0f);
        float prev = 0.0f;
        for (int i = 1; i <= 20; ++i) {
            float v = wz::EvaluateEase(e, i / 20.0f);
            CHECK(v + 1e-6f >= prev);
            prev = v;
        }
    }

    // 2. Retarget without jump, reverse, cancel, stall fast-forward, exact landing
    wz::AnimatedFloat f(0.0f);
    double t = 100.0;
    f.SetTarget(100.0f, 0.40, wz::Ease::Linear, t, false);
    CHECK(f.IsActive());
    CHECK(f.Step(t + 0.20, 1.0f));
    float mid = f.Value();
    CHECK(std::fabs(mid - 50.0f) < 0.5f);

    // Retarget mid-flight: must start from current value (no jump)
    f.SetTarget(200.0f, 0.40, wz::Ease::OutCubic, t + 0.20, false);
    CHECK(std::fabs(f.Value() - mid) < 0.01f);
    CHECK(f.Step(t + 0.30, 1.0f));
    CHECK(f.Value() > mid && f.Value() < 200.0f);

    // Reverse mid-flight: heads back toward previous From() without jump
    float beforeRev = f.Value();
    f.Reverse(t + 0.30, -1.0, false);
    CHECK(std::fabs(f.Value() - beforeRev) < 0.01f);
    CHECK(f.Target() == f.Value() || f.Target() < beforeRev);
    f.Step(t + 0.35, 1.0f);
    CHECK(f.Value() < beforeRev);

    // Cancel freezes exactly at current value
    float frozen = f.Value();
    f.Cancel(t + 0.35);
    CHECK(!f.IsActive());
    CHECK(f.Value() == frozen);
    CHECK(!f.Step(t + 1.0, 1.0f));

    // Stall fast-forward (+5s) lands exactly on target
    f.SetTarget(42.0f, 0.25, wz::Ease::OutCubic, t + 1.0, false);
    CHECK(f.Step(t + 6.0, 1.0f));
    CHECK(!f.IsActive());
    CHECK(f.Value() == 42.0f);

    // Reduced motion snaps immediately
    f.SetTarget(99.0f, 0.5, wz::Ease::OutCubic, t + 7.0, true);
    CHECK(!f.IsActive());
    CHECK(f.Value() == 99.0f);

    // Position, Color & Opacity
    wz::AnimatedPos pos({10.0f, 20.0f});
    pos.SetTarget({110.0f, 220.0f}, 0.2, wz::Ease::Linear, t, false);
    pos.Step(t + 0.1, 1.5f);
    CHECK(std::fabs(pos.Value().x - 60.0f) < 1.0f && std::fabs(pos.Value().y - 120.0f) < 1.0f);
    pos.Step(t + 0.3, 1.5f);
    CHECK(!pos.IsActive() && pos.Value().x == 110.0f && pos.Value().y == 220.0f);

    wz::AnimatedColor col({0x000000, 1.0f});
    col.SetTarget({0xffffff, 0.2f}, 0.2, wz::Ease::Linear, t, false);
    col.Step(t + 0.1, 1.0f);
    CHECK(col.Value().rgb != 0x000000 && col.Value().rgb != 0xffffff);
    CHECK(std::fabs(col.Value().alpha - 0.6f) < 0.05f);
    col.Step(t + 0.5, 1.0f);
    CHECK(!col.IsActive() && col.Value().rgb == 0xffffff && std::fabs(col.Value().alpha - 0.2f) < 1e-4f);

    // 3. Rapid repeated tab clicks + resize
    wz::TabTransition tab;
    tab.Initialize(0, 100.0f, 120.0f);
    for (int i = 0; i < 20; ++i) {
        int next = (i % 4);
        tab.Select(next, 100.0f + next * 130.0f, 120.0f, t + i * 0.015, false, 0.22);
        tab.Step(t + i * 0.015 + 0.008, 1.25f);
    }
    int finalTab = 19 % 4;
    CHECK(tab.ActiveTab() == finalTab);
    tab.Step(t + 2.0, 1.25f);
    CHECK(!tab.IsActive());
    CHECK(tab.IndicatorX() == 100.0f + finalTab * 130.0f);
    CHECK(tab.ContentOffsetX() == 0.0f && tab.ContentAlpha() == 1.0f);
    tab.OnResize(50.0f, 140.0f);
    CHECK(tab.IndicatorX() == 50.0f && tab.IndicatorW() == 140.0f);

    // 4. DPI tail snapping (100%, 125%, 150%, 200%)
    for (float dpi : {1.0f, 1.25f, 1.5f, 2.0f}) {
        wz::AnimatedFloat s(0.0f);
        s.SetTarget(100.0f, 0.2, wz::Ease::OutCubic, 0.0, false);
        s.Step(0.199, dpi);
        CHECK(!s.IsActive() && s.Value() == 100.0f);
    }

    // 5. SmoothScroll: discrete wheel animates; fractional touchpad bypasses double-smoothing
    wz::SmoothScroll sc;
    sc.SetLimits(1000.0);
    sc.SetWheelLines(3);
    CHECK(sc.OnWheel(-WHEEL_DELTA, 400.0f, 10.0, false));
    CHECK(sc.IsActive());
    CHECK(!sc.LastInputWasPrecise());
    CHECK(sc.Position() > 0.0 && sc.Position() < sc.Target());

    // Reverse discrete wheel cancels prior remaining travel
    double posBeforeRev = sc.Position();
    CHECK(sc.OnWheel(WHEEL_DELTA, 400.0f, 10.02, false));
    CHECK(sc.Target() < posBeforeRev);

    // Fractional touchpad delta applies immediately with NO timer/animation
    double posBeforePad = sc.Position();
    CHECK(sc.OnWheel(-30, 400.0f, 10.03, false));
    CHECK(!sc.IsActive());
    CHECK(sc.LastInputWasPrecise());
    CHECK(sc.Position() > posBeforePad);
    CHECK(sc.Position() == sc.Target());

    // Reduced motion wheel snaps immediately
    CHECK(sc.OnWheel(-WHEEL_DELTA, 400.0f, 10.04, true));
    CHECK(!sc.IsActive() && sc.Position() == sc.Target());

    // Monotonic guard: backward clock delta does not overshoot or go negative
    wz::AnimatedFloat mono(10.0f);
    mono.SetTarget(50.0f, 0.2, wz::Ease::Linear, 50.0, false);
    mono.Step(49.5, 1.0f);
    CHECK(mono.Value() == 10.0f && mono.IsActive());
    mono.Step(50.25, 1.0f);
    CHECK(mono.Value() == 50.0f && !mono.IsActive());

    std::puts("animation unit tests passed");
    return 0;
}

class AnimWindowTest final : public wz::AppWindow {
    wz::AnimationDriver driver_;
    wz::AnimatedFloat box_x_{20.0f};
    wz::AnimatedColor box_col_{{0x38bdf8, 1.0f}};
    int clicks_ = 0;
    int paint_count_ = 0;
    int timer_ticks_ = 0;
    int stale_pixels_ = 0;
    bool hit_mismatch_ = false;
    bool phase_done_ = false;
    bool checked_hide_ = false;
    bool checked_idle_ = false;
    double idle_start_ = 0.0;
    int idle_paints_ = 0;
    wz::Canvas shot_;

    static constexpr UINT_PTR kAnimTimer = 0x7710;
    static constexpr UINT_PTR kProbeTimer = 0x7790;

public:
    bool passed = false;

protected:
    void OnAfterFirstFrame() override {
        driver_.Bind(Handle(), kAnimTimer);
        driver_.SetReducedMotionMode(wz::ReducedMotionMode::ForceEnabled);
        shot_.Init();
        SetTimer(Handle(), kProbeTimer, 30, nullptr);
    }

    void OnPaint(wz::Canvas& c, wz::UiContext& ui) override {
        ++paint_count_;
        if (checked_idle_) ++idle_paints_;
        const auto& t = ui.GetTheme();
        c.Clear(t.bg);
        float x = box_x_.Value();
        float y = 80.0f;
        c.FillRoundRect(x, y, x + 120.0f, y + 44.0f, 6.0f, box_col_.Value().rgb, box_col_.Value().alpha);
        ui.AddHit(x, y, x + 120.0f, y + 44.0f, "moving_btn", [this] { ++clicks_; });
        driver_.Sync(box_x_.IsActive() || box_col_.IsActive());
    }

    void VerifySurface() {
        auto& c = GetCanvas();
        if (shot_.WidthPx() != c.WidthPx() || shot_.HeightPx() != c.HeightPx()) {
            shot_.Resize(c.WidthPx(), c.HeightPx(), DpiScale());
        }
        HDC dc = GetDCEx(Handle(), nullptr, DCX_CACHE);
        if (!dc || !BitBlt(shot_.MemoryDc(), 0, 0, c.WidthPx(), c.HeightPx(), dc, 0, 0, SRCCOPY)) {
            if (dc) ReleaseDC(Handle(), dc);
            ++stale_pixels_;
            return;
        }
        ReleaseDC(Handle(), dc);
        GdiFlush();
        int step = (std::max)(1, c.WidthPx() / 64);
        for (int y = 0; y < c.HeightPx(); y += step) {
            const auto* a = c.Scanline(y);
            const auto* b = shot_.Scanline(y);
            for (int x = 0; x < c.WidthPx(); x += step) {
                if ((a[x] ^ b[x]) & 0xffffffu) ++stale_pixels_;
            }
        }
    }

    void OnTimer(UINT_PTR id) override {
        if (id == kAnimTimer) {
            ++timer_ticks_;
            double now = wz::MonotonicSec();
            box_x_.Step(now, DpiScale());
            box_col_.Step(now, DpiScale());
            Invalidate();
            UpdateWindow(Handle());
            VerifySurface();
            // Verify hit area matches rendered box position on every frame!
            int before = clicks_;
            float cx = box_x_.Value() + 60.0f;
            GetUi().HandleClick(cx, 102.0f);
            if (clicks_ != before + 1) hit_mismatch_ = true;
            // Outside box must NOT click
            float outsideX = (box_x_.Value() > 160.0f) ? 40.0f : 380.0f;
            GetUi().HandleClick(outsideX, 102.0f);
            if (clicks_ != before + 1) hit_mismatch_ = true;
            driver_.Sync(box_x_.IsActive() || box_col_.IsActive());
            return;
        }
        if (id == kProbeTimer) {
            if (!phase_done_) {
                phase_done_ = true;
                double now = wz::MonotonicSec();
                box_x_.SetTarget(320.0f, 0.14, wz::Ease::OutCubic, now, false);
                box_col_.SetTarget({0x10b981, 0.8f}, 0.14, wz::Ease::OutCubic, now, false);
                driver_.Sync(true);
                if (!driver_.IsTimerActive()) { RequestQuit(); return; }
                SetTimer(Handle(), kProbeTimer, 220, nullptr);
                return;
            }
            if (!checked_idle_) {
                // Animation must have finished and stopped timer by now.
                double now = wz::MonotonicSec();
                box_x_.Step(now, DpiScale());
                box_col_.Step(now, DpiScale());
                driver_.Sync(box_x_.IsActive() || box_col_.IsActive());
                if (driver_.IsTimerActive() || box_x_.Value() != 320.0f) {
                    RequestQuit();
                    return;
                }
                checked_idle_ = true;
                idle_paints_ = 0;
                idle_start_ = now;
                SetTimer(Handle(), kProbeTimer, 300, nullptr);
                return;
            }
            if (!checked_hide_) {
                // At idle for 300 ms: zero repaints and zero active animation timers!
                checked_hide_ = true;
                if (idle_paints_ != 0 || driver_.IsTimerActive()) {
                    RequestQuit();
                    return;
                }
                // Test hide kills active timer and snaps cleanly.
                box_x_.SetTarget(40.0f, 0.5, wz::Ease::Linear, wz::MonotonicSec(), false);
                driver_.Sync(true);
                bool wasActive = driver_.IsTimerActive();
                bool needSnap = false;
                driver_.HandleMessage(WM_SHOWWINDOW, FALSE, 0, needSnap);
                if (!wasActive || !needSnap || driver_.IsTimerActive()) {
                    RequestQuit();
                    return;
                }
                KillTimer(Handle(), kProbeTimer);
                passed = !stale_pixels_ && !hit_mismatch_ && timer_ticks_ > 0;
                std::printf("anim window ticks=%d paints=%d clicks=%d stale=%d hit_mismatch=%d idle_paints=%d\n",
                            timer_ticks_, paint_count_, clicks_, stale_pixels_, hit_mismatch_, idle_paints_);
                RequestQuit();
            }
        }
    }

    bool OnCustomMessage(UINT msg, WPARAM wp, LPARAM lp, LRESULT&) override {
        bool needSnap = false;
        driver_.HandleMessage(msg, wp, lp, needSnap);
        if (needSnap) {
            box_x_.Snap(box_x_.Target());
            box_col_.Snap(box_col_.Target());
        }
        return false;
    }

    void OnDestroy() override {
        driver_.Unbind();
    }
};

int RunWindowTests() {
    AnimWindowTest app;
    wz::WindowOptions opts;
    opts.title = "WinZero Animation Test";
    opts.class_name = "WinZero.AnimTest";
    opts.width_dip = 520;
    opts.height_dip = 220;
    return (app.Run(GetModuleHandleW(nullptr), opts) || !app.passed) ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--window") == 0) {
        return RunWindowTests();
    }
    return RunUnitTests();
}
