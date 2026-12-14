#pragma once

#include "winzero/canvas.h"
#include "winzero/platform.h"
#include "winzero/ui.h"

#include <functional>
#include <memory>
#include <mutex>
#include <deque>
#include <thread>
#include <string>
#include <vector>

struct ITfThreadMgr;

namespace wz {

inline constexpr UINT WM_WZ_AFTER_FIRST_FRAME = WM_APP + 100;
inline constexpr UINT WM_WZ_POST              = WM_APP + 101;
inline constexpr UINT WM_WZ_SHOW              = WM_APP + 102;
inline constexpr UINT WM_WZ_QUIT              = WM_APP + 103;
inline constexpr UINT WM_WZ_TRAY              = WM_APP + 104;

enum class Backdrop {
    None = 0,
    Mica = 2,      // DWMSBT_MAINWINDOW
    Acrylic = 3,   // DWMSBT_TRANSIENTWINDOW
    Tabbed = 4,    // DWMSBT_TABBEDWINDOW
};

struct WindowOptions {
    std::string title = "WinZero App";
    std::string class_name = "WinZero.Main";
    int width_dip = 960;
    int height_dip = 640;
    int min_width_dip = 480;
    int min_height_dip = 360;
    bool dark_mode = true;
    bool disable_dwm_transitions = true;
    Backdrop backdrop = Backdrop::Mica;
    bool enable_com_after_first_frame = true;
    // Re-enables TSF after frame 0 so Ctrl+Shift / Alt+Shift keyboard switching works in text inputs
    // while keeping ImmDisableIME(0) off the critical first-frame path (FastMD Law #4).
    bool enable_text_input = true;
    bool start_minimized = false;
    int icon_resource_id = 1;
    // Non-empty enables single-instance mutex; second launch raises the existing window and exits.
    std::string single_instance_mutex;
    bool accept_files = false;
    bool system_theme = false;
    bool start_hidden = false;
    RECT saved_bounds{};
    // Native accessibility and keyboard targets are created only after frame zero.
    bool accessible_controls = true;
    // Keep the native IME context on threads whose input languages can change at runtime.
    bool native_ime = false;
};

// Base class for instant native Windows 11 apps following FastMD startup-engineering laws.
// One mailbox per window generation. Producers may retain a weak Sender after close.
class UiMailbox {
public:
    using Task = std::function<void()>;
    using Sender = std::function<bool(Task, bool)>;
    explicit UiMailbox(HWND target) : target_(target) {}
    bool Post(Task fn, bool progress = false, uint64_t key = 0);
    uint64_t SlowCallbacks() const { return slow_; }
    void Drain();
    size_t Close();
private:
    HWND target_;
    std::mutex mutex_;
    std::deque<Task> commands_;
    std::vector<std::pair<uint64_t,Task>> progress_;
    uint64_t slow_ = 0;
    bool pending_ = false;
};

class AppWindow {
public:
    AppWindow();
    virtual ~AppWindow();
    AppWindow(const AppWindow&) = delete;
    AppWindow& operator=(const AppWindow&) = delete;

    // Entry point called from wWinMain. Handles ImmDisableIME(0), CLI flags (--bench, --minimized, --show,
    // --dark, --light), single-instance handoff, frame-0 immediate present, and the Win32 message loop.
    int Run(HINSTANCE hInst, const WindowOptions& opts);

    // Safe from UI thread
    void Invalidate();
    void ShowAndRaise();
    void HideWindow();
    void RequestQuit();
    void SetTitle(const std::string& utf8Title);
    void SetTheme(const Theme& theme);
    void ShowToast(const std::string& msg, double durationSec = 2.6);

    // Thread-safe: posts a callback onto the UI thread
    bool PostToUi(std::function<void()> fn, bool progress = false);
    UiMailbox::Sender GetUiSender() const;
    bool PostProgress(uint64_t key, UiMailbox::Task task);
    size_t CancelledCallbacks() const { return cancelled_; }
    // Called on the UI thread after phase two has begun. Tasks must not wait on UI callbacks.
    void StartWorker(std::function<void(std::stop_token)> task);
    void MarkReady();
    bool IsQuitRequested() const { return quitting_; }

    // Scroll state for single-pane scrolling (updated automatically by WM_MOUSEWHEEL)
    float ScrollY() const { return scroll_y_; }
    void SetScrollY(float y);
    void SetContentHeight(float h);

    // Accessors
    HWND Handle() const { return hwnd_; }
    HINSTANCE Instance() const { return hInst_; }
    float DpiScale() const { return dpi_scale_; }
    const Theme& GetTheme() const { return ui_.GetTheme(); }
    Canvas& GetCanvas() { return canvas_; }
    UiContext& GetUi() { return ui_; }
    NativeEditHost& Edits() { return edits_; }
    bool IsBenchMode() const { return bench_mode_; }
    bool IsAfterFirstFrame() const { return after_first_frame_done_; }
    double FirstSubmitMs() const { return first_submit_ms_; }
    double BootStartSec() const { return boot_start_sec_; }
    HICON IconBig() const { return icon_big_; }
    HICON IconSmall() const { return icon_small_; }
    const std::vector<std::string>& CliArgs() const { return cli_args_; }

protected:
    // Called on every WM_PAINT (including Frame 0!). Keep Frame 0 free of disk/network/COM/GPU work.
    virtual void OnPaint(Canvas& c, UiContext& ui) = 0;

    // Called once right after Frame 0 is presented (skipped in --bench mode).
    // Safe place for COM, WIC image loading, tray icons, timers, sockets, background threads.
    virtual void OnAfterFirstFrame() {}
    // Called only during the hidden installation probe. Check dependencies and data
    // without mutating state. Return false to keep the previous version active.
    virtual bool OnInstallVerify() { return true; }
    virtual bool OnBenchAction() { return false; }
    virtual bool OnSecondInstance(const std::vector<std::string>& args) {
        if (!args.empty() && args != std::vector<std::string>{"--show"}) return false;
        ShowAndRaise();
        return true;
    }
    virtual void OnCharacter(wchar_t) {}
    virtual void OnPointer(UINT, float, float) {}
    virtual void OnFiles(const std::vector<std::wstring>&) {}
    virtual void OnFirstShow() {}

    virtual void OnResize(float widthDip, float heightDip) { (void)widthDip; (void)heightDip; }
    virtual void OnTimer(UINT_PTR timerId) { (void)timerId; }
    virtual void OnHotkey(int hotkeyId) { (void)hotkeyId; }
    virtual void OnTrayEvent(LPARAM lparam) { (void)lparam; }
    virtual void OnCommand(UINT cmdId) { (void)cmdId; }
    virtual void OnKeyDown(UINT vk) { (void)vk; }
    // Return false to intercept WM_CLOSE (for example, to hide to system tray instead of exiting).
    virtual bool OnCloseRequested() { return true; }
    virtual void OnDestroy() {}
    virtual bool OnCustomMessage(UINT msg, WPARAM wp, LPARAM lp, LRESULT& out) {
        (void)msg; (void)wp; (void)lp; (void)out;
        return false;
    }

private:
    static constexpr UINT_PTR kToastTimerId = 0x7701;

    WindowOptions opts_;
    HINSTANCE hInst_ = nullptr;
    HWND hwnd_ = nullptr;
    HICON icon_big_ = nullptr;
    HICON icon_small_ = nullptr;
    HBRUSH bg_brush_ = nullptr;
    HANDLE single_mutex_ = nullptr;

    Canvas canvas_;
    UiContext ui_;
    Theme preferred_theme_;
    bool high_contrast_{};
    NativeEditHost edits_;
    float dpi_scale_ = 1.0f;
    float scroll_y_ = 0.0f;
    float content_height_ = 0.0f;

    bool bench_mode_ = false;
    std::string bench_out_path_;
    bool bench_reported_ = false;
    bool after_first_frame_done_ = false;
    bool com_initialized_ = false;
    bool tracking_mouse_ = false;
    bool quitting_ = false;
    double boot_start_sec_ = 0.0;

    ITfThreadMgr* tsf_mgr_ = nullptr;
    DWORD tsf_client_id_ = 0;

    std::string toast_msg_;
    double toast_until_sec_ = 0.0;
    std::vector<std::string> cli_args_;

    std::shared_ptr<UiMailbox> mailbox_;
    std::vector<std::jthread> workers_;
    size_t cancelled_ = 0;
    std::string bench_id_, loaded_;
    bool phase_bench_ = false;
    bool presented_ = false;
    bool in_get_message_ = false;
    double first_submit_ms_ = 0;
    bool failed_ = false;
    bool first_show_ = false;
    int64_t start_qpc_ = 0, frame_qpc_ = 0, ready_qpc_ = 0;
    double present_utc_ = 0;
    size_t content_pixels_ = 0;
    struct Peer {
        std::string id, label;
        HWND hwnd{};
        DWORD role{};
        RECT rect{};
    };
    std::vector<Peer> peers_;
    HWND focusing_control_{};
    void SyncControls();
    bool ControlCommand(HWND control, UINT notification);
    static LRESULT CALLBACK ControlProc(HWND, UINT, WPARAM, LPARAM);
    void Cleanup();
    void RefreshIcons();

    void ApplyDwmChrome();
    void PaintNow();

    void RunAfterFirstFrame();
    void ActivateTextServices();
    void ReleaseTextServices();
    bool ReportBench();

    static LRESULT CALLBACK WndProcStatic(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT WndProc(UINT msg, WPARAM wp, LPARAM lp);
};

}  // namespace wz
