#include "winzero/winzero.h"
#include "winzero_app_version.h"

#include <algorithm>
#include <cstdio>

class StarterApp final : public wz::AppWindow {
protected:
    void OnAfterFirstFrame() override {
        if (IsBenchMode() && std::find(CliArgs().begin(), CliArgs().end(), "--delay-service") != CliArgs().end()) {
            StartWorker([this](std::stop_token stop) {
                Sleep(500);
                if (!stop.stop_requested()) PostToUi([this] { MarkReady(); });
            });
            return;
        }
        MarkReady();
        boot_ms_ = FirstSubmitMs();
    }

    bool OnBenchAction() override {
        const auto point = MAKELPARAM((int)(70 * DpiScale()), (int)(220 * DpiScale()));
        SendMessageW(Handle(), WM_LBUTTONDOWN, MK_LBUTTON, point);
        SendMessageW(Handle(), WM_LBUTTONUP, 0, point);
        return clicks_ == 1;
    }

    void OnPaint(wz::Canvas& c, wz::UiContext& ui) override {
        const auto& t = ui.GetTheme();
        const float w = c.WidthDip();
        const float pad = 28.0f;
        const float cardW = w - pad * 2.0f;

        // Top bar
        float labelWidth = std::min(c.MeasureTextWidthUtf8(WZ_APP_NAME, 22.0f, true)+2, w-pad*2-264);
        c.DrawTextUtf8(WZ_APP_NAME, pad, 22.0f, labelWidth, 30.0f, 22.0f, t.text, true);
        ui.Pill(c, std::string("v") + WZ_APP_VERSION_STR, pad + labelWidth + 12.0f, 26.0f, t.accent_bg, t.accent, t.accent);

        ui.Button(c, "theme_btn", t.is_dark ? "Light Theme" : "Dark Theme",
                  w - pad - 120.0f, 20.0f, 120.0f, 34.0f,
                  [this]() {
                      SetTheme(GetTheme().is_dark ? wz::Theme::Light() : wz::Theme::Dark());
                      ShowToast(GetTheme().is_dark ? "Switched to Dark theme" : "Switched to Light theme");
                  });

        // Hero card
        float y = 76.0f;
        ui.Card(c, pad, y, cardW, 180.0f);
        c.DrawTextUtf8("Instant Native Windows 11 App", pad + 20.0f, y + 20.0f, cardW - 40.0f, 28.0f, 17.0f, t.text, true);
        c.DrawTextUtf8("Built on WinZero (C++20, raw Win32, DirectWrite -> GDI 32-bpp DIB, zero GPU device, static CRT /MT).",
                       pad + 20.0f, y + 50.0f, cardW - 40.0f, 44.0f, 13.0f, t.text2, false, wz::Canvas::Align::Left, true);

        char stats[128];
        if (boot_ms_ > 0.0) {
            snprintf(stats, sizeof(stats), "Frame 0 submitted in %.1f ms  |  Clicks: %d", boot_ms_, clicks_);
        } else {
            snprintf(stats, sizeof(stats), "Frame 0 rendered  |  Clicks: %d", clicks_);
        }
        c.DrawTextUtf8(stats, pad + 20.0f, y + 96.0f, cardW - 40.0f, 24.0f, 13.0f, t.accent, true, wz::Canvas::Align::Left, false, true);

        ui.Button(c, "click_btn", "Test Action", pad + 20.0f, y + 130.0f, 140.0f, 34.0f,
                  [this]() {
                      clicks_++;
                      ShowToast("Action clicked (" + std::to_string(clicks_) + ")");
                  },
                  wz::ButtonStyle::Primary, "Verify immediate-mode hit testing and toast notification");

        ui.Button(c, "copy_btn", "Copy Version", pad + 172.0f, y + 130.0f, 136.0f, 34.0f,
                  [this]() {
                      wz::CopyTextToClipboard(Handle(), std::string(WZ_APP_NAME) + " v" + WZ_APP_VERSION_STR);
                      ShowToast("Copied to clipboard");
                  });
    }

private:
    double boot_ms_ = 0.0;
    int clicks_ = 0;
};

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    wz::WindowOptions opts;
    opts.title = std::string(WZ_APP_NAME) + " v" + WZ_APP_VERSION_STR;
    opts.class_name = "WinZero.Starter";
    opts.min_width_dip = 560;
    opts.width_dip = 760;
    opts.height_dip = 420;
    opts.single_instance_mutex = "Local\\WinZero_Starter_SingleInstance";

    StarterApp app;
    return app.Run(hInst, opts);
}
