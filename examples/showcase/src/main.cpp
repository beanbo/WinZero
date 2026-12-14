#include "winzero/winzero.h"
#include "winzero/images.h"
#include "winzero/net_lan.h"
#include "winzero/settings.h"
#include "winzero/tray.h"
#include "winzero/updater.h"
#include "winzero_app_version.h"

#include <atomic>
#include <cstdio>
#include <shellapi.h>
#include <thread>

class ShowcaseApp final : public wz::AppWindow {
protected:
    bool OnInstallVerify() override {
        return wz::SettingsStore::CanMigrateForApp(L"WinZeroShowcase");
    }

    void OnAfterFirstFrame() override {
        boot_ms_ = FirstSubmitMs();

        // Explorer registration can run alongside the edit, server and WIC.
        // Keep a separate icon alive across DPI changes. The worker exclusively
        // owns tray_ until the UI observes tray_finished_ or joins at shutdown.
        tray_finished_.store(false,std::memory_order_relaxed);
        pending_hide_=services_started_=tray_restart_=tray_ready_=false;
        preview_img_={};
        taskbar_ = RegisterWindowMessageW(L"TaskbarCreated");
        tray_icon_ = IconSmall() ? CopyIcon(IconSmall()) : nullptr;
        StartWorker([this,owner=Handle(),icon=tray_icon_](std::stop_token stop) {
            if (stop.stop_requested()) return;
            tray_.Add(owner,wz::WM_WZ_TRAY,icon,"WinZero Showcase");
            tray_finished_.store(true,std::memory_order_release);
            PostToUi([this]{ CompleteTray(); });
        });

        // 1. Load persisted settings (off Frame 0 critical path!)
        if (!IsBenchMode()) settings_ = wz::SettingsStore::ForApp(L"WinZeroShowcase");
        writable_ = !IsBenchMode() && (settings_.Load() ||
            (GetFileAttributesW(settings_.Path().c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError()==ERROR_FILE_NOT_FOUND));
        minimize_to_tray_ = settings_.GetBool("minimize_to_tray", true);
        note_text_ = settings_.GetString("note", "Ctrl+Shift / Alt+Shift works here (TSF enabled after Frame 0)");
        autostart_ = !IsBenchMode() && wz::GetAutostart(L"WinZeroShowcase");

        // 2. Native Win32 Edit control (with post-Frame-0 ITfThreadMgr language switching!)
        note_edit_ = Edits().CreateEdit(3001, false, !writable_ && !IsBenchMode());
        if (!writable_ && !IsBenchMode()) ShowToast("Cannot load settings. The note is read-only.");
        Edits().SetUtf8(note_edit_, note_text_);
        Edits().SetVisible(note_edit_, false);

        // 3. The global hotkey belongs to the window thread.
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
            PostProgress(1,[this, cnt]() {
                ws_clients_ = cnt;
                Invalidate();
            });
        });

        if (server_.Start()) {
            RefreshLanInfoAsync();
        }

        // 5. Generate synthetic test image & run WIC JPEG round-trip on worker thread
        StartWorker([this](std::stop_token stop) {
            if (stop.stop_requested()) return;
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
                    CheckReady();
                    Invalidate();
                });
            }
        });

        stats_ = wz::GetResourceStats();
        SetTimer(Handle(), kStatsTimerId, 1500, nullptr);
        services_started_=true;
        CheckReady();
    }

    bool OnBenchAction() override {
        bool old = GetTheme().is_dark;
        return GetUi().HandleClick(GetCanvas().WidthDip()-65, 24) && old != GetTheme().is_dark;
    }

    void OnTimer(UINT_PTR id) override {
        if (id == kStatsTimerId) {
            CompleteTray();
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

    bool OnCustomMessage(UINT msg, WPARAM, LPARAM, LRESULT& result) override {
        if (taskbar_ && msg==taskbar_) {
            if (!tray_ready_) tray_restart_=true;
            else if (!tray_.Restore()) ShowAndRaise();
            result = 0;
            return true;
        }
        return false;
    }

    void OnTrayEvent(LPARAM lp) override {
        CompleteTray();
        if (!tray_ready_) return;
        lp = LOWORD(lp);
        if (lp == WM_LBUTTONDBLCLK || lp == WM_LBUTTONUP || lp == NIN_KEYSELECT || lp == NIN_SELECT) {
            ShowAndRaise();
        } else if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) {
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
        if (!IsAfterFirstFrame()) return true;
        if (!IsQuitRequested() && minimize_to_tray_ && !tray_ready_) {
            pending_hide_=true;
            return false;
        }
        if (!IsQuitRequested() && minimize_to_tray_ && tray_.IsAdded()) {
            HideWindow();
            tray_.ShowBalloon("WinZero Showcase", "Still running in the system tray (Ctrl+Shift+F9 to open).");
            return false;
        }
        if (!IsBenchMode() && writable_ && note_edit_ && !Persist()) {
            ShowAndRaise();
            return MessageBoxW(Handle(), L"Saving failed. Discard unsaved changes and close?",
                               L"WinZero Showcase", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
        }
        return true;
    }

    void OnDestroy() override {
        hotkey_.Unregister();
        tray_.Remove();
        if (tray_icon_) { DestroyIcon(tray_icon_); tray_icon_=nullptr; }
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
    bool writable_ = false;
    UINT taskbar_ = 0;
    bool lan_ = false;
    bool autostart_ = false;
    bool hotkey_ok_ = false;
    int ws_clients_ = 0;
    bool update_busy_ = false;
    bool pending_hide_{},services_started_{},tray_restart_{},tray_ready_{};
    std::atomic<bool> tray_finished_{};
    HICON tray_icon_{};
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

    void CheckReady() {
        if (services_started_ && server_.IsRunning() && note_edit_ &&
            !preview_img_.Empty() && tray_ready_ && tray_.IsAdded()) MarkReady();
    }

    void CompleteTray() {
        if (tray_ready_ || !tray_finished_.load(std::memory_order_acquire)) return;
        tray_ready_=true;
        if (tray_restart_) {
            tray_.Remove();
            tray_.Restore();
        }
        if (!tray_.IsAdded()) ShowAndRaise();
        else if (pending_hide_) HideWindow();
        CheckReady();
    }

    bool Persist() {
        if (!writable_ || !note_edit_) return false;
        settings_.SetString("note", Edits().GetUtf8(note_edit_));
        settings_.SetBool("minimize_to_tray", minimize_to_tray_);
        return settings_.Save();
    }

    void RefreshLanInfoAsync() {
        int port = server_.BoundPort();
        StartWorker([this, port, lan = lan_](std::stop_token stop) {
            if (stop.stop_requested()) return;
            auto addrs = lan ? wz::DetectLanAddresses(port) : std::vector<wz::LanAddress>{};
            auto fw = lan ? wz::GetFirewallPortStatus("WinZeroShowcase", port) : wz::FirewallPortStatus{};
            if (!lan) fw.status_text = "Local computer only";
            std::string qrUrl = addrs.empty() ? ("http://127.0.0.1:" + std::to_string(port)) : addrs[0].url;
            auto qr = wz::GenerateQrMatrix(qrUrl);
            PostToUi([this, port, a = std::move(addrs), f = std::move(fw), q = std::move(qr)]() mutable {
                if (port != server_.BoundPort()) return;
                lan_addrs_ = std::move(a);
                fw_status_ = std::move(f);
                qr_ = std::move(q);
                Invalidate();
            });
        });
    }

    void PaintOverview(wz::Canvas& c, wz::UiContext& ui, float x, float y, float w) {
        const auto& t = ui.GetTheme();
        ui.Card(c, x, y, w, 136.0f);
        c.DrawTextUtf8("Desktop startup", x + 18.0f, y + 16.0f, w - 36.0f, 24.0f, 16.0f, t.text, true);
        c.DrawTextUtf8("DirectWrite draws the first frame into a CPU bitmap. "
                       "The tray, local server and image decoder start after the first frame.",
                       x + 18.0f, y + 46.0f, w - 36.0f, 44.0f, 12.5f, t.text2, false, wz::Canvas::Align::Left, true);

        char metric[128];
        snprintf(metric, sizeof(metric), "Frame submitted in %.1f ms   |   RAM: %.1f MB   |   Hotkey (Ctrl+Shift+F9): %s",
                 boot_ms_, stats_.ram_mb, hotkey_ok_ ? "Active" : "Unavailable");
        c.DrawTextUtf8(metric, x + 18.0f, y + 98.0f, w - 36.0f, 22.0f, 12.0f, t.accent, true, wz::Canvas::Align::Left, false, true);

        float y2 = y + 152.0f;
        ui.Card(c, x, y2, w, 140.0f);
        c.DrawTextUtf8("Local note", x + 18.0f, y2 + 16.0f, w - 36.0f, 22.0f, 14.5f, t.text, true);
        c.DrawTextUtf8("Switch keyboard layouts with your Windows shortcut. The note is saved when you exit.",
                       x + 18.0f, y2 + 42.0f, w - 36.0f, 22.0f, 12.0f, t.text2);

        c.FillRoundRect(x + 18.0f, y2 + 72.0f, x + w - 138.0f, y2 + 106.0f, 6.0f, t.surface2);
        c.StrokeRoundRect(x + 18.0f, y2 + 72.0f, x + w - 138.0f, y2 + 106.0f, 6.0f, 1.0f, t.border);
        if (note_edit_ && !IsBenchMode()) {
            Edits().SetBoundsDip(note_edit_, x + 26.0f, y2 + 79.0f, w - 172.0f, 20.0f, true);
        }

        ui.Button(c, "save_note", "Save Note", x + w - 126.0f, y2 + 72.0f, 108.0f, 34.0f,
                  [this]() {
                      if (note_edit_ && !IsBenchMode()) {
                          if (!Persist()) ShowToast("Settings could not be saved");
                          else ShowToast("Saved to %LOCALAPPDATA%\\WinZeroShowcase\\settings.ini");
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

        ui.Button(c, "scope", lan_ ? "Stop LAN sharing" : "Share on LAN", tx, y + 194.0f, 148.0f, 32.0f,
                  [this] {
                      server_.Stop();
                      lan_ = !lan_;
                      lan_addrs_.clear();
                      qr_ = {};
                      fw_status_ = {};
                      if (!server_.Start(lan_ ? "0.0.0.0" : "127.0.0.1", 0)) {
                          lan_ = false;
                          ShowToast("Server unavailable");
                      } else RefreshLanInfoAsync();
                      Invalidate();
                  });
        if (lan_) c.DrawTextUtf8("All IPv4 interfaces",tx+158,y+200,185,24,12,t.text);
    }

    void PaintSystem(wz::Canvas& c, wz::UiContext& ui, float x, float y, float w) {
        const auto& t = ui.GetTheme();
        ui.Card(c, x, y, w, 130.0f);
        c.DrawTextUtf8("Desktop Integration", x + 18.0f, y + 16.0f, w - 36.0f, 22.0f, 15.0f, t.text, true);

        ui.Toggle(c, "tog_tray", "Minimize to system tray on close", x + 18.0f, y + 48.0f, w - 36.0f, minimize_to_tray_,
                  [this]() {
                      minimize_to_tray_ = !minimize_to_tray_;
                      if (!Persist()) {
                          minimize_to_tray_=!minimize_to_tray_;
                          ShowToast("Settings could not be saved");
                      }
                  });

        ui.Toggle(c, "tog_auto", "Launch automatically with Windows (HKCU Run)", x + 18.0f, y + 84.0f, w - 36.0f, autostart_,
                  [this]() {
                      auto result = wz::ChangeAutostart(L"WinZeroShowcase", !autostart_);
                      autostart_ = result.enabled;
                      if (!result.success) { ShowToast("Autostart error " + std::to_string(result.error)); return; }
                      ShowToast(autostart_ ? "Autostart enabled" : "Autostart disabled");
                  });

        float y2 = y + 146.0f;
        ui.Card(c, x, y2, w, 150.0f);
        c.DrawTextUtf8("GitHub Releases", x + 18.0f, y2 + 16.0f, w - 36.0f, 22.0f, 15.0f, t.text, true);

        std::string status = "Check for a stable version. Review and install updates manually.";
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
                      StartWorker([this](std::stop_token stop) {
            if (stop.stop_requested()) return;
                          auto info = wz::CheckReleases({"beanbo/WinZero","WinZeroShowcase",WZ_APP_VERSION_STR}, {stop,{}});
                          PostToUi([this, info = std::move(info)]() {
                              release_ = info;
                              update_busy_ = false;
                              ShowToast(info.error.empty() ? ("Latest: v" + info.latest_version) : info.error);
                              Invalidate();
                          });
                      });
                  },
                  wz::ButtonStyle::Primary);
        if (release_.available && release_.error.empty())
            ui.Button(c, "manual", "Review release", x+204, y2+96, 148,34,
                      [this] { wz::OpenUrl(release_.release_url); });
    }
};

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    wz::WindowOptions opts;
    opts.title = "WinZero Showcase v" WZ_APP_VERSION_STR;
    opts.class_name = "WinZero.Showcase";
    opts.min_width_dip = 820;
    opts.min_height_dip = 460;
    opts.width_dip = 940;
    opts.height_dip = 600;
    opts.single_instance_mutex = "Local\\WinZero_Showcase_SingleInstance";

    ShowcaseApp app;
    return app.Run(hInst, opts);
}
