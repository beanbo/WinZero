#include "winzero/winzero.h"
#include "winzero/images.h"
#include "winzero/net_lan.h"
#include "winzero/settings.h"
#include "winzero/tray.h"
#include "winzero/updater.h"
#include "winzero_app_version.h"

#include <cstdio>
#include <thread>

class ShowcaseApp final : public wz::AppWindow {
protected:
    void OnAfterFirstFrame() override {
        boot_ms_ = (wz::MonotonicSec() - BootStartSec()) * 1000.0;

        // 1. Load persisted settings (off Frame 0 critical path!)
        settings_ = wz::SettingsStore::ForApp(L"WinZeroShowcase");
        settings_.Load();
        minimize_to_tray_ = settings_.GetBool("minimize_to_tray", true);
        note_text_ = settings_.GetString("note", "Ctrl+Shift / Alt+Shift works here (TSF enabled after Frame 0)");
        autostart_ = wz::GetAutostart(L"WinZeroShowcase");

        // 2. Native Win32 Edit control (with post-Frame-0 ITfThreadMgr language switching!)
        note_edit_ = Edits().CreateEdit(3001);
        Edits().SetUtf8(note_edit_, note_text_);
        Edits().SetVisible(note_edit_, false);

        // 3. System tray + global hotkey
        tray_.Add(Handle(), wz::WM_WZ_TRAY, IconSmall(), "WinZero Showcase");
        hotkey_ok_ = hotkey_.Register(Handle(), 1, "Ctrl+Shift+F9");

        // 4. Local HTTP/1.1 + WebSocket server on ephemeral port (zero port conflicts!)
        server_.Get("/", [](const wz::HttpRequest&) {
            const char* html =
                "<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
                "<title>WinZero Companion</title><style>body{font-family:system-ui;background:#0b0e14;color:#e8eef8;padding:24px}"
                "code{background:#192030;padding:3px 7px;border-radius:6px;color:#38bdf8}</style></head><body>"
                "<h1>WinZero LAN Companion</h1><p>Served from pure C++20 WinSock2.</p>"
                "<p>API: <a href='/api/health' style='color:#38bdf8'>/api/health</a></p>"
                "<pre id=ws>Connecting WebSocket...</pre><script>"
                "const ws=new WebSocket((location.protocol==='https:'?'wss://':'ws://')+location.host+'/ws');"
                "ws.onmessage=e=>document.getElementById('ws').textContent='WS: '+e.data;"
                "</script></body></html>";
            return wz::HttpResponse::Bytes(html, strlen(html), "text/html; charset=utf-8");
        });
        server_.Get("/api/health", [this](const wz::HttpRequest&) {
            auto r = wz::GetResourceStats();
            char buf[256];
            snprintf(buf, sizeof(buf),
                     "{\"ok\":true,\"app\":\"WinZeroShowcase\",\"version\":\"%s\",\"ram_mb\":%.1f,\"ws_clients\":%d}",
                     WZ_APP_VERSION_STR, r.ram_mb, server_.WsClientCount());
            return wz::HttpResponse::Json(buf);
        });
        server_.OnWsConnect([]() {
            return "{\"event\":\"hello\",\"engine\":\"WinZero\"}";
        });
        server_.OnWsCountChanged([this](int cnt) {
            PostToUi([this, cnt]() {
                ws_clients_ = cnt;
                Invalidate();
            });
        });

        if (server_.Start("0.0.0.0", 0)) {
            RefreshLanInfoAsync();
        }

        // 5. Generate synthetic test image & run WIC JPEG round-trip on worker thread
        std::thread([this]() {
            wz::RgbaImage src;
            src.w = 64;
            src.h = 64;
            src.bgra.resize(64 * 64 * 4);
            for (int y = 0; y < 64; y++) {
                for (int x = 0; x < 64; x++) {
                    uint8_t* p = src.bgra.data() + ((size_t)y * 64 + x) * 4;
                    p[0] = (uint8_t)(248 - x * 2);  // B
                    p[1] = (uint8_t)(120 + y * 2);  // G
                    p[2] = (uint8_t)(56 + x * 3);   // R
                    p[3] = 255;                     // A
                }
            }
            std::vector<uint8_t> jpg;
            wz::RgbaImage decoded;
            if (wz::EncodeJpegMemory(src, 90, jpg) && wz::DecodeImageMemory(jpg.data(), jpg.size(), decoded, true)) {
                auto thumb = wz::ResizeBgra(decoded, 48, 48);
                PostToUi([this, img = std::move(thumb)]() mutable {
                    preview_img_ = std::move(img);
                    Invalidate();
                });
            }
        }).detach();

        stats_ = wz::GetResourceStats();
        SetTimer(Handle(), kStatsTimerId, 1500, nullptr);
    }

    void OnTimer(UINT_PTR id) override {
        if (id == kStatsTimerId) {
            stats_ = wz::GetResourceStats();
            Invalidate();
        }
    }

    void OnHotkey(int id) override {
        if (id == 1) {
            ShowAndRaise();
            ShowToast("Triggered global hotkey Ctrl+Shift+F9!");
        }
    }

    void OnTrayEvent(LPARAM lp) override {
        if (lp == WM_LBUTTONDBLCLK || lp == WM_LBUTTONUP) {
            ShowAndRaise();
        } else if (lp == WM_RBUTTONUP) {
            tray_.ShowContextMenu({
                {kCmdShow, "Show WinZero Showcase"},
                {kCmdToggleTheme, "Toggle Dark / Light Theme"},
                wz::TrayMenuItem::Sep(),
                {kCmdQuit, "Quit"},
            });
        }
    }

    void OnCommand(UINT cmdId) override {
        if (cmdId == kCmdShow) ShowAndRaise();
        else if (cmdId == kCmdToggleTheme) SetTheme(GetTheme().is_dark ? wz::Theme::Light() : wz::Theme::Dark());
        else if (cmdId == kCmdQuit) RequestQuit();
    }

    bool OnCloseRequested() override {
        if (minimize_to_tray_ && tray_.IsAdded()) {
            HideWindow();
            tray_.ShowBalloon("WinZero Showcase", "Still running in the system tray (Ctrl+Shift+F9 to open).");
            return false;
        }
        return true;
    }

    void OnDestroy() override {
        if (note_edit_) {
            settings_.SetString("note", Edits().GetUtf8(note_edit_));
            settings_.SetBool("minimize_to_tray", minimize_to_tray_);
            settings_.Save();
        }
        hotkey_.Unregister();
        tray_.Remove();
        server_.Stop();
    }

    void OnPaint(wz::Canvas& c, wz::UiContext& ui) override {
        const auto& t = ui.GetTheme();
        const float w = c.WidthDip();
        const float h = c.HeightDip();
        const float headerH = 56.0f;
        const float sideW = 188.0f;

        // Header bar
        c.FillRect(0.0f, 0.0f, w, headerH, t.surface);
        c.FillRect(0.0f, headerH - 1.0f, w, headerH, t.border);
        if (!preview_img_.Empty()) {
            c.DrawImage(preview_img_, 16.0f, 12.0f, 48.0f, 44.0f);
        } else {
            c.FillRoundRect(16.0f, 12.0f, 48.0f, 44.0f, 8.0f, t.accent);
        }
        c.DrawTextUtf8("WinZero Showcase", 60.0f, 15.0f, 240.0f, 26.0f, 17.0f, t.text, true);
        ui.Pill(c, std::string("v") + WZ_APP_VERSION_STR, 224.0f, 17.0f, t.accent_bg, t.accent, t.accent);

        ui.Button(c, "hdr_theme", t.is_dark ? "Light Mode" : "Dark Mode",
                  w - 126.0f, 12.0f, 110.0f, 32.0f,
                  [this]() { SetTheme(GetTheme().is_dark ? wz::Theme::Light() : wz::Theme::Dark()); });

        // Sidebar
        c.FillRect(0.0f, headerH, sideW, h, t.surface);
        c.FillRect(sideW - 1.0f, headerH, sideW, h, t.border);
        ui.TabButton(c, "tab_overview", "Overview & Core", 12.0f, headerH + 14.0f, sideW - 24.0f, 36.0f, tab_ == 0,
                     [this]() { tab_ = 0; Invalidate(); });
        ui.TabButton(c, "tab_lan", "LAN & QR Server", 12.0f, headerH + 56.0f, sideW - 24.0f, 36.0f, tab_ == 1,
                     [this]() { tab_ = 1; Invalidate(); });
        ui.TabButton(c, "tab_sys", "System & Updates", 12.0f, headerH + 98.0f, sideW - 24.0f, 36.0f, tab_ == 2,
                     [this]() { tab_ = 2; Invalidate(); });

        // Live telemetry footer in sidebar
        char tel[96];
        snprintf(tel, sizeof(tel), "CPU: %.1f%%\nRAM: %.1f MB\nUptime: %ds", stats_.cpu_pct, stats_.ram_mb, stats_.uptime_sec);
        c.DrawTextUtf8(tel, 16.0f, h - 72.0f, sideW - 32.0f, 60.0f, 11.5f, t.muted, false, wz::Canvas::Align::Left, true, true);

        // Main pane
        float mx = sideW + 24.0f;
        float my = headerH + 20.0f;
        float mw = w - mx - 24.0f;

        if (note_edit_) Edits().SetVisible(note_edit_, tab_ == 0);

        if (tab_ == 0) PaintOverview(c, ui, mx, my, mw);
        else if (tab_ == 1) PaintLan(c, ui, mx, my, mw);
        else PaintSystem(c, ui, mx, my, mw);
    }

private:
    static constexpr UINT_PTR kStatsTimerId = 1001;
    static constexpr UINT kCmdShow = 2001;
    static constexpr UINT kCmdToggleTheme = 2002;
    static constexpr UINT kCmdQuit = 2003;

    int tab_ = 0;
    double boot_ms_ = 0.0;
    bool minimize_to_tray_ = true;
    bool autostart_ = false;
    bool hotkey_ok_ = false;
    int ws_clients_ = 0;
    bool update_busy_ = false;
    std::string note_text_;

    wz::SettingsStore settings_;
    wz::TrayIcon tray_;
    wz::GlobalHotkey hotkey_;
    wz::HttpServer server_;
    wz::ResourceStats stats_;
    wz::RgbaImage preview_img_;
    std::vector<wz::LanAddress> lan_addrs_;
    wz::FirewallPortStatus fw_status_;
    wz::QrMatrix qr_;
    wz::ReleaseInfo release_;
    HWND note_edit_ = nullptr;

    void RefreshLanInfoAsync() {
        int port = server_.BoundPort();
        std::thread([this, port]() {
            auto addrs = wz::DetectLanAddresses(port);
            auto fw = wz::GetFirewallPortStatus("WinZeroShowcase", port);
            std::string qrUrl = addrs.empty() ? ("http://127.0.0.1:" + std::to_string(port)) : addrs[0].url;
            auto qr = wz::GenerateQrMatrix(qrUrl);
            PostToUi([this, a = std::move(addrs), f = std::move(fw), q = std::move(qr)]() mutable {
                lan_addrs_ = std::move(a);
                fw_status_ = std::move(f);
                qr_ = std::move(q);
                Invalidate();
            });
        }).detach();
    }

    void PaintOverview(wz::Canvas& c, wz::UiContext& ui, float x, float y, float w) {
        const auto& t = ui.GetTheme();
        ui.Card(c, x, y, w, 136.0f);
        c.DrawTextUtf8("FastMD-Proven Instant Architecture", x + 18.0f, y + 16.0f, w - 36.0f, 24.0f, 16.0f, t.text, true);
        c.DrawTextUtf8("DirectWrite -> GDI 32-bpp DIB (zero GPU device, zero WebView2, zero Electron). "
                       "All heavy modules compile at /O1 and delay-load strictly after Frame 0.",
                       x + 18.0f, y + 46.0f, w - 36.0f, 44.0f, 12.5f, t.text2, false, wz::Canvas::Align::Left, true);

        char metric[128];
        snprintf(metric, sizeof(metric), "Boot-to-Phase2: %.1f ms   |   RAM: %.1f MB   |   Hotkey (Ctrl+Shift+F9): %s",
                 boot_ms_, stats_.ram_mb, hotkey_ok_ ? "Active" : "Unavailable");
        c.DrawTextUtf8(metric, x + 18.0f, y + 98.0f, w - 36.0f, 22.0f, 12.0f, t.accent, true, wz::Canvas::Align::Left, false, true);

        float y2 = y + 152.0f;
        ui.Card(c, x, y2, w, 140.0f);
        c.DrawTextUtf8("Native Win32 Edit + Post-Frame-0 TSF Language Switching", x + 18.0f, y2 + 16.0f, w - 36.0f, 22.0f, 14.5f, t.text, true);
        c.DrawTextUtf8("ImmDisableIME(0) saves 12-35 ms on startup; ITfThreadMgr::Activate restores Ctrl+Shift / Alt+Shift right after Frame 0.",
                       x + 18.0f, y2 + 42.0f, w - 36.0f, 22.0f, 12.0f, t.text2);

        c.FillRoundRect(x + 18.0f, y2 + 72.0f, x + w - 138.0f, y2 + 106.0f, 6.0f, t.surface2);
        c.StrokeRoundRect(x + 18.0f, y2 + 72.0f, x + w - 138.0f, y2 + 106.0f, 6.0f, 1.0f, t.border);
        if (note_edit_) {
            Edits().SetBoundsDip(note_edit_, x + 26.0f, y2 + 79.0f, w - 172.0f, 20.0f, true);
        }

        ui.Button(c, "save_note", "Save Note", x + w - 126.0f, y2 + 72.0f, 108.0f, 34.0f,
                  [this]() {
                      if (note_edit_) {
                          note_text_ = Edits().GetUtf8(note_edit_);
                          settings_.SetString("note", note_text_);
                          settings_.Save();
                          ShowToast("Saved to %LOCALAPPDATA%\\WinZeroShowcase\\settings.ini");
                      }
                  },
                  wz::ButtonStyle::Primary);
    }

    void PaintLan(wz::Canvas& c, wz::UiContext& ui, float x, float y, float w) {
        const auto& t = ui.GetTheme();
        ui.Card(c, x, y, w, 240.0f);
        float qrSize = 176.0f;
        c.DrawQr(qr_, x + 20.0f, y + 32.0f, qrSize);

        float tx = x + qrSize + 40.0f;
        float tw = w - qrSize - 60.0f;
        c.DrawTextUtf8("Embedded WinSock2 HTTP/1.1 + WebSocket Server", tx, y + 20.0f, tw, 24.0f, 15.0f, t.text, true);

        std::string url = lan_addrs_.empty() ? ("http://127.0.0.1:" + std::to_string(server_.BoundPort())) : lan_addrs_[0].url;
        c.DrawTextUtf8(url, tx, y + 52.0f, tw, 22.0f, 13.5f, t.accent, true, wz::Canvas::Align::Left, false, true);

        char wsInfo[96];
        snprintf(wsInfo, sizeof(wsInfo), "Bound TCP port: %d  |  Active WebSocket clients: %d", server_.BoundPort(), ws_clients_);
        c.DrawTextUtf8(wsInfo, tx, y + 80.0f, tw, 22.0f, 12.0f, t.text2);

        uint32_t fwBg = fw_status_.open ? t.success_bg : t.warning_bg;
        uint32_t fwFg = fw_status_.open ? t.success : t.warning;
        ui.Pill(c, fw_status_.status_text.empty() ? "Checking firewall..." : fw_status_.status_text, tx, y + 110.0f, fwBg, fwFg, fwFg);

        ui.Button(c, "open_browser", "Open in Browser", tx, y + 150.0f, 146.0f, 34.0f,
                  [url]() { wz::OpenUrl(url); }, wz::ButtonStyle::Primary);

        ui.Button(c, "ws_ping", "Broadcast WS Ping", tx + 156.0f, y + 150.0f, 156.0f, 34.0f,
                  [this]() {
                      server_.BroadcastWs("{\"event\":\"ping\",\"ts\":" + std::to_string((int)wz::MonotonicSec()) + "}");
                      ShowToast("Broadcasted WebSocket event to " + std::to_string(ws_clients_) + " clients");
                  });

        if (!fw_status_.open && server_.BoundPort() > 0) {
            ui.Button(c, "open_fw", "Open Firewall Port (UAC)", tx, y + 194.0f, 200.0f, 32.0f,
                      [this]() {
                          int p = server_.BoundPort();
                          std::thread([this, p]() {
                              auto st = wz::OpenFirewallPortUac("WinZeroShowcase", p);
                              PostToUi([this, st = std::move(st)]() {
                                  fw_status_ = st;
                                  ShowToast(st.error.empty() ? st.status_text : st.error);
                                  Invalidate();
                              });
                          }).detach();
                      },
                      wz::ButtonStyle::Success);
        }
    }

    void PaintSystem(wz::Canvas& c, wz::UiContext& ui, float x, float y, float w) {
        const auto& t = ui.GetTheme();
        ui.Card(c, x, y, w, 130.0f);
        c.DrawTextUtf8("Desktop Integration", x + 18.0f, y + 16.0f, w - 36.0f, 22.0f, 15.0f, t.text, true);

        ui.Toggle(c, "tog_tray", "Minimize to system tray on close", x + 18.0f, y + 48.0f, w - 36.0f, minimize_to_tray_,
                  [this]() {
                      minimize_to_tray_ = !minimize_to_tray_;
                      settings_.SetBool("minimize_to_tray", minimize_to_tray_);
                      settings_.Save();
                  });

        ui.Toggle(c, "tog_auto", "Launch automatically with Windows (HKCU Run)", x + 18.0f, y + 84.0f, w - 36.0f, autostart_,
                  [this]() {
                      autostart_ = wz::SetAutostart(L"WinZeroShowcase", !autostart_);
                      ShowToast(autostart_ ? "Autostart enabled" : "Autostart disabled");
                  });

        float y2 = y + 146.0f;
        ui.Card(c, x, y2, w, 150.0f);
        c.DrawTextUtf8("GitHub Releases Updater (WinHTTP + bcrypt SHA-256)", x + 18.0f, y2 + 16.0f, w - 36.0f, 22.0f, 15.0f, t.text, true);

        std::string status = "Click below to query github.com/beanbo/WinZero releases/latest";
        if (update_busy_) status = "Checking GitHub Releases...";
        else if (release_.checked) {
            if (!release_.error.empty()) status = release_.error;
            else if (release_.available) status = "Update available: v" + release_.latest_version;
            else status = "Up to date (v" + release_.current_version + ")";
        }
        c.DrawTextUtf8(status, x + 18.0f, y2 + 48.0f, w - 36.0f, 36.0f, 12.5f, t.text2, false, wz::Canvas::Align::Left, true);

        ui.Button(c, "check_upd", update_busy_ ? "Checking..." : "Check for Updates", x + 18.0f, y2 + 96.0f, 168.0f, 34.0f,
                  [this]() {
                      if (update_busy_) return;
                      update_busy_ = true;
                      Invalidate();
                      std::thread([this]() {
                          auto info = wz::CheckGitHubRelease("beanbo/WinZero", WZ_APP_VERSION_STR);
                          PostToUi([this, info = std::move(info)]() {
                              release_ = info;
                              update_busy_ = false;
                              ShowToast(info.error.empty() ? ("Latest: v" + info.latest_version) : info.error);
                              Invalidate();
                          });
                      }).detach();
                  },
                  wz::ButtonStyle::Primary);
    }
};

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    wz::WindowOptions opts;
    opts.title = "WinZero Showcase v" WZ_APP_VERSION_STR;
    opts.class_name = "WinZero.Showcase";
    opts.width_dip = 940;
    opts.height_dip = 600;
    opts.single_instance_mutex = "Local\\WinZero_Showcase_SingleInstance";

    ShowcaseApp app;
    return app.Run(hInst, opts);
}
