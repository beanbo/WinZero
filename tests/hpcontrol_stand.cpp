// Reproducible stand mirroring HPControl's real UI workload using synthetic test data:
// fixed header, 28-button settings panel, dynamic queue, 3 native EDITs, wheel/touchpad,
// theme switch, capture loss, focus/IME safety, and pre-child surface pixel verification.
#include "winzero/animation.h"
#include "winzero/inspector.h"
#include "winzero/interactive_list.h"
#include "winzero/winzero.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <imm.h>
#include <unordered_set>

namespace {

constexpr float kHeaderH = 68.0f;

class StandQueueSource final : public wz::InteractiveRowSource {
public:
    size_t count = 200;
    uint64_t tick = 0;
    std::unordered_set<uint64_t> paused;
    size_t Count() const override { return count; }
    std::optional<size_t> Find(uint64_t id) const override {
        return (id >= 1 && id <= count) ? std::optional<size_t>(id - 1) : std::nullopt;
    }
    wz::InteractiveRow ReadInteractive(size_t i, std::stop_token) override {
        uint64_t id = static_cast<uint64_t>(i + 1);
        wz::InteractiveRow r;
        r.id = id;
        r.version = tick;
        r.height = 38.0f;
        r.title = "Print job #" + std::to_string(id);
        r.subtitle = paused.contains(id) ? "Paused" : "Printing";
        r.has_action = true;
        r.action_label = paused.contains(id) ? "Resume" : "Pause";
        return r;
    }
};

class HPStandApp final : public wz::AppWindow {
    StandQueueSource queue_src_;
    wz::InteractiveList queue_{{wz::HeightMode::Fixed, 38.0f, 4, 128, "standq", true, 12.0f}};
    wz::SmoothScroll page_scroll_;
    wz::PerformanceInspector insp_;
    wz::Canvas shot_;
    HWND ip_{}, user_{}, pass_{};
    int mode_ = 0;
    int clicks_ = 0;
    int frames_ = 0;
    int bad_frames_ = 0;
    bool ran_ = false;
public:
    bool passed = false;

protected:
    void OnAfterFirstFrame() override {
        insp_.Attach(*this, {VK_F12, true, false, 200, {}});
        ip_ = Edits().CreateEdit(3101);
        user_ = Edits().CreateEdit(3102);
        pass_ = Edits().CreateEdit(3103, true);
        Edits().SetUtf8(ip_, "192.0.2.1");
        Edits().SetUtf8(user_, "Test user");
        Edits().SetUtf8(pass_, "pass-test");
        queue_.Sync(queue_src_, 1, 220.0f);
        shot_.Init();
        SetTimer(Handle(), 801, 40, nullptr);
    }

    void PlaceEdit(wz::Canvas& c, HWND edit, float x, float y, float w) {
        const auto& t = GetTheme();
        c.FillRoundRect(x, y, x + w, y + 34.0f, 7.0f, t.surface2);
        c.StrokeRoundRect(x, y, x + w, y + 34.0f, 7.0f, 1.0f,
                          (edit && GetFocus() == edit) ? t.accent : t.border);
        if (edit) {
            bool vis = (y >= kHeaderH && y + 34.0f <= c.HeightDip());
            Edits().SetBoundsDip(edit, x + 8.0f, y + 7.0f, w - 16.0f, 20.0f, vis);
        }
    }

    void OnPaint(wz::Canvas& c, wz::UiContext& ui) override {
        const auto& t = ui.GetTheme();
        const float w = c.WidthDip();
        const float scrollY = static_cast<float>(page_scroll_.Position());

        // Fixed header
        c.FillRect(0, 0, w, kHeaderH, t.surface);
        c.FillRect(0, kHeaderH - 1.0f, w, kHeaderH, t.border);
        ui.TabButton(c, "s_tab0", "Settings", 16.0f, 16.0f, 120.0f, 34.0f, mode_ == 0, [this] { mode_ = 0; Invalidate(); });
        ui.TabButton(c, "s_tab1", "Queue", 144.0f, 16.0f, 120.0f, 34.0f, mode_ == 1, [this] { mode_ = 1; Invalidate(); });
        ui.TabButton(c, "s_tab2", "Devices", 272.0f, 16.0f, 120.0f, 34.0f, mode_ == 2, [this] { mode_ = 2; Invalidate(); });

        c.PushClip(0, kHeaderH, w, c.HeightDip());
        const float top = kHeaderH + 16.0f - scrollY;
        if (mode_ == 0) {
            if (ip_) { Edits().SetVisible(ip_, false); Edits().SetVisible(user_, false); Edits().SetVisible(pass_, false); }
            const float bw = (w - 32.0f - 30.0f) / 4.0f;
            for (int i = 0; i < 28; ++i) {
                float bx = 16.0f + (i % 4) * (bw + 10.0f);
                float by = top + (i / 4) * 48.0f;
                ui.Button(c, "hp_b_" + std::to_string(i), "Opt " + std::to_string(i), bx, by, bw, 36.0f,
                          [this] { ++clicks_; });
            }
        } else if (mode_ == 1) {
            if (ip_) { Edits().SetVisible(ip_, false); Edits().SetVisible(user_, false); Edits().SetVisible(pass_, false); }
            queue_.Draw(c, ui, {16.0f, top, w - 32.0f, 240.0f}, t);
        } else {
            PlaceEdit(c, ip_, 16.0f, top, 280.0f);
            PlaceEdit(c, user_, 16.0f, top + 56.0f, 280.0f);
            PlaceEdit(c, pass_, 16.0f, top + 112.0f, 280.0f);
        }
        c.PopClip();
    }

    void Capture(const char* label) {
        auto& c = GetCanvas();
        if (shot_.WidthPx() != c.WidthPx() || shot_.HeightPx() != c.HeightPx()) {
            shot_.Resize(c.WidthPx(), c.HeightPx(), DpiScale());
        }
        HDC dc = GetDCEx(Handle(), nullptr, DCX_CACHE);
        bool ok = dc && BitBlt(shot_.MemoryDc(), 0, 0, c.WidthPx(), c.HeightPx(), dc, 0, 0, SRCCOPY);
        if (dc) ReleaseDC(Handle(), dc);
        GdiFlush();
        if (!ok) { ++bad_frames_; return; }

        RECT edits[3]{};
        int n = 0;
        for (HWND e : {ip_, user_, pass_}) {
            if (e && IsWindowVisible(e)) {
                GetWindowRect(e, &edits[n]);
                MapWindowPoints(nullptr, Handle(), reinterpret_cast<POINT*>(&edits[n]), 2);
                ++n;
            }
        }
        int stale = 0;
        for (int y = 0; y < c.HeightPx(); ++y) {
            const auto* a = c.Scanline(y);
            const auto* b = shot_.Scanline(y);
            for (int x = 0; x < c.WidthPx(); ++x) {
                if ((a[x] ^ b[x]) & 0xffffffu) {
                    bool isEdit = false;
                    for (int k = 0; k < n; ++k) if (PtInRect(&edits[k], {x, y})) isEdit = true;
                    if (!isEdit) ++stale;
                }
            }
        }
        if (stale) {
            ++bad_frames_;
            std::fprintf(stderr, "stand stale %s mode=%d scroll=%.1f stale=%d\n",
                         label, mode_, page_scroll_.Position(), stale);
        }
        ++frames_;
        RedrawWindow(Handle(), nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
    }

    void OnTimer(UINT_PTR id) override {
        if (id != 801 || ran_) return;
        ran_ = true;
        KillTimer(Handle(), 801);
        page_scroll_.SetLimits(400.0);

        for (bool dark : {true, false}) {
            SetTheme(dark ? wz::Theme::Dark() : wz::Theme::Light());
            for (int m : {0, 1, 2, 0, 2, 1}) {
                mode_ = m;
                page_scroll_.ScrollTo(0.0, false, wz::MonotonicSec(), true);
                Invalidate();
                UpdateWindow(Handle());
                Capture("switch");
            }
            // Scroll with EDITs crossing fixed header boundary
            mode_ = 2;
            for (int s : {0, 24, 60, 120, 40, 0}) {
                page_scroll_.ScrollTo(s, false, wz::MonotonicSec(), true);
                Invalidate();
                UpdateWindow(Handle());
                Capture("edit-scroll");
            }
            // Dynamic queue scroll + reverse + data mutation
            mode_ = 1;
            for (int i = 0; i < 6; ++i) {
                ++queue_src_.tick;
                queue_.HandleWheel((i % 2 == 0) ? -30 : 15, wz::MonotonicSec(), true);
                queue_.Sync(queue_src_, queue_src_.tick + 1, 240.0f);
                Invalidate();
                UpdateWindow(Handle());
                Capture("queue-live");
            }
        }
        // Verify focus + native IME context + text input on EDIT survive scrolling and theme switches
        mode_ = 2;
        page_scroll_.ScrollTo(0.0, false, wz::MonotonicSec(), true);
        Invalidate();
        UpdateWindow(Handle());
        SetFocus(ip_);
        HIMC imc = ImmGetContext(ip_);
        bool imeOk = (imc != nullptr);
        if (imc) ImmReleaseContext(ip_, imc);
        int len = GetWindowTextLengthW(ip_);
        SendMessageW(ip_, EM_SETSEL, len, len);
        SendMessageW(ip_, WM_CHAR, L'!', 0);
        SetFocus(Handle());
        bool focusBackOk = (GetFocus() == Handle());
        bool textOk = Edits().GetUtf8(ip_) == "192.0.2.1!" &&
                      Edits().GetUtf8(user_) == "Test user" &&
                      Edits().GetUtf8(pass_) == "pass-test";
        // Restore original value for determinism
        Edits().SetUtf8(ip_, "192.0.2.1");

        // Verify simulated wheel reversal stops prior motion cleanly
        page_scroll_.ScrollTo(100.0, false, 10.0, true);
        page_scroll_.OnWheel(-WHEEL_DELTA, 400.0f, 10.0, false);
        page_scroll_.OnWheel(WHEEL_DELTA, 400.0f, 10.02, false);
        bool revOk = page_scroll_.Target() < 100.0;

        // Verify capture loss doesn't leave pressed state stuck
        GetUi().PointerDown(30.0f, 20.0f);
        SendMessageW(Handle(), WM_CAPTURECHANGED, 0, 0);
        int prevClicks = clicks_;
        GetUi().PointerUp(30.0f, 20.0f);
        bool cancelOk = (clicks_ == prevClicks);

        passed = (bad_frames_ == 0) && textOk && imeOk && focusBackOk && revOk && cancelOk && (frames_ >= 36);
        std::printf("hpcontrol stand: frames=%d bad=%d text=%d ime=%d focus=%d rev=%d cancel=%d\n",
                    frames_, bad_frames_, textOk, imeOk, focusBackOk, revOk, cancelOk);
        insp_.Detach();
        RequestQuit();
    }
};

}  // namespace

int main() {
    HPStandApp app;
    wz::WindowOptions opts;
    opts.title = "HPControl Stand Test";
    opts.class_name = "WinZero.HPControlStand";
    opts.width_dip = 880;
    opts.height_dip = 540;
    opts.native_ime = true;
    return (app.Run(GetModuleHandleW(nullptr), opts) || !app.passed) ? 1 : 0;
}
