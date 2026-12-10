#include "winzero/window.h"

#include <dwmapi.h>
#include <imm.h>
#include <msctf.h>
#include <objbase.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace wz {

namespace {

// Zero-dependency command-line tokenizer so shell32.dll is NOT loaded before Frame 0!
std::vector<std::string> ParseCliArgsUtf8(const wchar_t* cmdLine) {
    std::vector<std::string> out;
    if (!cmdLine) return out;
    const wchar_t* p = cmdLine;
    while (*p) {
        while (*p == L' ' || *p == L'\t') p++;
        if (!*p) break;
        std::wstring cur;
        bool inQuotes = false;
        while (*p) {
            if (*p == L'"') {
                inQuotes = !inQuotes;
                p++;
            } else if (!inQuotes && (*p == L' ' || *p == L'\t')) {
                break;
            } else {
                cur.push_back(*p++);
            }
        }
        if (!cur.empty()) out.push_back(WideToUtf8(cur));
    }
    return out;
}

}  // namespace

AppWindow::AppWindow() = default;

AppWindow::~AppWindow() {
    ReleaseTextServices();
    edits_.Destroy();
    if (com_initialized_) {
        CoUninitialize();
        com_initialized_ = false;
    }
    if (bg_brush_) { DeleteObject(bg_brush_); bg_brush_ = nullptr; }
    if (icon_big_) { DestroyIcon(icon_big_); icon_big_ = nullptr; }
    if (icon_small_) { DestroyIcon(icon_small_); icon_small_ = nullptr; }
    if (single_mutex_) { CloseHandle(single_mutex_); single_mutex_ = nullptr; }
}

int AppWindow::Run(HINSTANCE hInst, const WindowOptions& opts) {
    // Anchor boot timestamp immediately on entry
    boot_start_sec_ = MonotonicSec();

    // FastMD Law #4: skip TSF/IME activation on UI thread before Frame 0 (saves 12-35 ms!)
    ImmDisableIME(0);

    hInst_ = hInst;
    opts_ = opts;

    // Parse standard WinZero CLI flags without pulling in shell32.dll
    cli_args_ = ParseCliArgsUtf8(GetCommandLineW());
    bool argMin = false;
    bool argShow = false;
    for (size_t i = 1; i < cli_args_.size(); i++) {
        const std::string& a = cli_args_[i];
        if (a == "--bench") {
            bench_mode_ = true;
        } else if (a.rfind("--bench-out=", 0) == 0) {
            bench_mode_ = true;
            bench_out_path_ = a.substr(12);
        } else if (a == "--bench-out" && i + 1 < cli_args_.size()) {
            bench_mode_ = true;
            bench_out_path_ = cli_args_[++i];
        } else if (a == "--minimized") {
            argMin = true;
        } else if (a == "--show") {
            argShow = true;
        } else if (a == "--light") {
            opts_.dark_mode = false;
        } else if (a == "--dark") {
            opts_.dark_mode = true;
        }
    }

    // Optional env var bench protocol (compatible with FastMD bench harness style)
    if (!bench_mode_) {
        wchar_t envBuf[MAX_PATH * 2]{};
        if (GetEnvironmentVariableW(L"WINZERO_BENCH_OUT", envBuf, (DWORD)std::size(envBuf)) > 0) {
            bench_mode_ = true;
            bench_out_path_ = WideToUtf8(envBuf);
        }
    }

    ui_.SetTheme(opts_.dark_mode ? Theme::Dark() : Theme::Light());

    // Single-instance handoff (skipped in bench mode so parallel/sequential runs never collide)
    std::wstring classW = Utf8ToWide(opts_.class_name.empty() ? "WinZero.Main" : opts_.class_name);
    if (!bench_mode_ && !opts_.single_instance_mutex.empty()) {
        std::wstring mutW = Utf8ToWide(opts_.single_instance_mutex);
        single_mutex_ = CreateMutexW(nullptr, FALSE, mutW.c_str());
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            if (HWND existing = FindWindowW(classW.c_str(), nullptr)) {
                PostMessageW(existing, WM_WZ_SHOW, 0, 0);
            }
            if (single_mutex_) { CloseHandle(single_mutex_); single_mutex_ = nullptr; }
            return 0;
        }
    }

    if (opts_.icon_resource_id > 0) {
        icon_big_ = (HICON)LoadImageW(hInst_, MAKEINTRESOURCEW(opts_.icon_resource_id), IMAGE_ICON, 48, 48, 0);
        icon_small_ = (HICON)LoadImageW(hInst_, MAKEINTRESOURCEW(opts_.icon_resource_id), IMAGE_ICON, 16, 16, 0);
    }

    uint32_t bg = ui_.GetTheme().bg;
    bg_brush_ = CreateSolidBrush(RGB((bg >> 16) & 0xff, (bg >> 8) & 0xff, bg & 0xff));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProcStatic;
    wc.hInstance = hInst_;
    wc.hIcon = icon_big_ ? icon_big_ : LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm = icon_small_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = bg_brush_;
    wc.lpszClassName = classW.c_str();
    RegisterClassExW(&wc);

    // Center window on primary monitor work area, clamped cleanly for high-DPI laptops
    UINT sysDpi = GetDpiForSystem();
    RECT workRc{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workRc, 0);
    int workW = std::max(640, (int)(workRc.right - workRc.left));
    int workH = std::max(480, (int)(workRc.bottom - workRc.top));
    int winW = std::min(MulDiv(opts_.width_dip, (int)sysDpi, 96), workW - 24);
    int winH = std::min(MulDiv(opts_.height_dip, (int)sysDpi, 96), workH - 24);
    int posX = workRc.left + std::max(0, (workW - winW) / 2);
    int posY = workRc.top + std::max(0, (workH - winH) / 2);

    std::wstring titleW = Utf8ToWide(opts_.title);
    hwnd_ = CreateWindowExW(
        0, classW.c_str(), titleW.c_str(),
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        posX, posY, winW, winH,
        nullptr, nullptr, hInst_, this);
    if (!hwnd_) return 1;

    ApplyDwmChrome();

    canvas_.Init();
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    dpi_scale_ = (float)GetDpiForWindow(hwnd_) / 96.0f;
    canvas_.Resize(rc.right, rc.bottom, dpi_scale_);

    bool startMin = !bench_mode_ && !argShow && (argMin || opts_.start_minimized);
    if (!startMin) {
        ShowWindow(hwnd_, SW_SHOW);
        UpdateWindow(hwnd_);
    }

    if (bench_mode_) {
        ReportBenchAndExit();
        return 0;
    }

    // Schedule Phase 2 (COM, TSF language hotkey, tray, workers) strictly AFTER Frame 0 is on screen!
    PostMessageW(hwnd_, WM_WZ_AFTER_FIRST_FRAME, 0, 0);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}

void AppWindow::ApplyDwmChrome() {
    if (!hwnd_) return;
    BOOL dark = ui_.GetTheme().is_dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd_, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
    if (opts_.disable_dwm_transitions) {
        BOOL noAnim = TRUE;
        DwmSetWindowAttribute(hwnd_, 3 /*DWMWA_TRANSITIONS_FORCEDISABLED*/, &noAnim, sizeof(noAnim));
    }
    if (opts_.backdrop != Backdrop::None) {
        int backdrop = (int)opts_.backdrop;
        DwmSetWindowAttribute(hwnd_, 38 /*DWMWA_SYSTEMBACKDROP_TYPE*/, &backdrop, sizeof(backdrop));
    }
}

void AppWindow::ReportBenchAndExit() {
    if (bench_reported_) return;
    bench_reported_ = true;
    DwmFlush();
    double tContentMs = (MonotonicSec() - boot_start_sec_) * 1000.0;
    double utcMs = PreciseUtcMs();

    char buf[256];
    snprintf(buf, sizeof(buf),
             "{\"t_content_ms\": %.2f, \"present_utc_ms\": %.3f, \"dpi_scale\": %.2f}\n",
             tContentMs, utcMs, dpi_scale_);

    if (!bench_out_path_.empty()) {
        WriteFileString(std::filesystem::path(Utf8ToWide(bench_out_path_)), buf);
    } else {
        wchar_t tmp[MAX_PATH]{};
        if (GetTempPathW(MAX_PATH, tmp) > 0) {
            WriteFileString(std::filesystem::path(tmp) / L"winzero_bench.json", buf);
        }
    }
    DestroyWindow(hwnd_);
}

void AppWindow::RunAfterFirstFrame() {
    if (after_first_frame_done_ || quitting_) return;
    after_first_frame_done_ = true;

    if (opts_.enable_com_after_first_frame) {
        com_initialized_ = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    }
    if (opts_.enable_text_input && com_initialized_) {
        ActivateTextServices();
    }
    edits_.Init(hwnd_, hInst_, dpi_scale_, ui_.GetTheme());
    OnAfterFirstFrame();
    Invalidate();
}

void AppWindow::ActivateTextServices() {
    if (tsf_mgr_) return;
    ITfThreadMgr* tm = nullptr;
    if (FAILED(CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER,
                                IID_ITfThreadMgr, (void**)&tm)) || !tm) {
        return;
    }
    TfClientId id = 0;
    if (SUCCEEDED(tm->Activate(&id))) {
        tsf_mgr_ = tm;
        tsf_client_id_ = (DWORD)id;
    } else {
        tm->Release();
    }
}

void AppWindow::ReleaseTextServices() {
    if (tsf_mgr_) {
        tsf_mgr_->Deactivate();
        tsf_mgr_->Release();
        tsf_mgr_ = nullptr;
    }
}

void AppWindow::Invalidate() {
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void AppWindow::ShowAndRaise() {
    if (!hwnd_) return;
    ShowWindow(hwnd_, IsIconic(hwnd_) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(hwnd_);
    Invalidate();
}

void AppWindow::HideWindow() {
    if (hwnd_) ShowWindow(hwnd_, SW_HIDE);
}

void AppWindow::RequestQuit() {
    quitting_ = true;
    if (hwnd_) PostMessageW(hwnd_, WM_WZ_QUIT, 0, 0);
}

void AppWindow::SetTitle(const std::string& utf8Title) {
    opts_.title = utf8Title;
    if (hwnd_) SetWindowTextW(hwnd_, Utf8ToWide(utf8Title).c_str());
}

void AppWindow::SetTheme(const Theme& theme) {
    ui_.SetTheme(theme);
    opts_.dark_mode = theme.is_dark;
    if (bg_brush_) DeleteObject(bg_brush_);
    bg_brush_ = CreateSolidBrush(RGB((theme.bg >> 16) & 0xff, (theme.bg >> 8) & 0xff, theme.bg & 0xff));
    if (hwnd_) {
        SetClassLongPtrW(hwnd_, GCLP_HBRBACKGROUND, (LONG_PTR)bg_brush_);
        ApplyDwmChrome();
        edits_.UpdateDpiAndTheme(dpi_scale_, theme);
        Invalidate();
    }
}

void AppWindow::ShowToast(const std::string& msg, double durationSec) {
    toast_msg_ = msg;
    toast_until_sec_ = MonotonicSec() + durationSec;
    if (hwnd_) {
        SetTimer(hwnd_, kToastTimerId, (UINT)std::max(250.0, durationSec * 1000.0 + 100.0), nullptr);
        Invalidate();
    }
}

void AppWindow::PostToUi(std::function<void()> fn) {
    if (!fn) return;
    {
        std::lock_guard<std::mutex> lk(post_mu_);
        post_queue_.push_back(std::move(fn));
    }
    if (hwnd_) PostMessageW(hwnd_, WM_WZ_POST, 0, 0);
}

void AppWindow::DrainPostQueue() {
    std::vector<std::function<void()>> q;
    {
        std::lock_guard<std::mutex> lk(post_mu_);
        q.swap(post_queue_);
    }
    for (auto& fn : q) {
        if (fn) fn();
    }
}

void AppWindow::SetScrollY(float y) {
    float maxScroll = std::max(0.0f, content_height_ - canvas_.HeightDip());
    scroll_y_ = std::clamp(y, 0.0f, maxScroll);
}

void AppWindow::SetContentHeight(float h) {
    content_height_ = std::max(0.0f, h);
    SetScrollY(scroll_y_);
}

void AppWindow::PaintNow() {
    if (!hwnd_) return;
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd_, &ps);
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    if (rc.right > 0 && rc.bottom > 0) {
        if (canvas_.WidthPx() != rc.right || canvas_.HeightPx() != rc.bottom) {
            canvas_.Resize(rc.right, rc.bottom, dpi_scale_);
        }
        canvas_.Begin();
        ui_.BeginFrame(canvas_.WidthDip(), canvas_.HeightDip());
        canvas_.Clear(ui_.GetTheme().bg);

        OnPaint(canvas_, ui_);

        if (!toast_msg_.empty()) {
            if (MonotonicSec() <= toast_until_sec_) {
                ui_.DrawToast(canvas_, toast_msg_);
            } else {
                toast_msg_.clear();
            }
        }
        ui_.DrawTooltip(canvas_);

        canvas_.End();
        canvas_.Present(hdc, rc.right, rc.bottom);
    }
    EndPaint(hwnd_, &ps);
}

LRESULT CALLBACK AppWindow::WndProcStatic(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    AppWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = (CREATESTRUCTW*)lp;
        self = (AppWindow*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        self->hwnd_ = hwnd;
    } else {
        self = (AppWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    }
    if (self) return self->WndProc(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT AppWindow::WndProc(UINT msg, WPARAM wp, LPARAM lp) {
    LRESULT customRes = 0;
    if (OnCustomMessage(msg, wp, lp, customRes)) return customRes;

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
            PaintNow();
            return 0;

        case WM_SIZE: {
            int w = LOWORD(lp), h = HIWORD(lp);
            if (w > 0 && h > 0) {
                canvas_.Resize(w, h, dpi_scale_);
                SetScrollY(scroll_y_);
                OnResize(canvas_.WidthDip(), canvas_.HeightDip());
                Invalidate();
            }
            return 0;
        }

        case WM_DPICHANGED: {
            dpi_scale_ = (float)HIWORD(wp) / 96.0f;
            auto* r = (RECT*)lp;
            SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            RECT cr{};
            GetClientRect(hwnd_, &cr);
            canvas_.Resize(cr.right, cr.bottom, dpi_scale_);
            edits_.UpdateDpiAndTheme(dpi_scale_, ui_.GetTheme());
            OnResize(canvas_.WidthDip(), canvas_.HeightDip());
            Invalidate();
            return 0;
        }

        case WM_GETMINMAXINFO: {
            auto* mmi = (MINMAXINFO*)lp;
            mmi->ptMinTrackSize.x = (LONG)std::lround(opts_.min_width_dip * dpi_scale_);
            mmi->ptMinTrackSize.y = (LONG)std::lround(opts_.min_height_dip * dpi_scale_);
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (!tracking_mouse_) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
                TrackMouseEvent(&tme);
                tracking_mouse_ = true;
            }
            float xDip = (float)GET_X_LPARAM(lp) / dpi_scale_;
            float yDip = (float)GET_Y_LPARAM(lp) / dpi_scale_;
            bool hadTip = !ui_.HoveredTooltip().empty();
            if (ui_.HandleMouseMove(xDip, yDip) || hadTip || !ui_.HoveredTooltip().empty()) {
                Invalidate();
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            tracking_mouse_ = false;
            if (ui_.HandleMouseLeave()) Invalidate();
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, ui_.HasHover() ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_LBUTTONUP: {
            float xDip = (float)GET_X_LPARAM(lp) / dpi_scale_;
            float yDip = (float)GET_Y_LPARAM(lp) / dpi_scale_;
            if (ui_.HandleClick(xDip, yDip)) {
                Invalidate();
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            if (content_height_ > canvas_.HeightDip()) {
                float prev = scroll_y_;
                SetScrollY(scroll_y_ - (delta / 120.0f) * 48.0f);
                if (std::fabs(scroll_y_ - prev) > 0.1f) Invalidate();
            }
            return 0;
        }

        case WM_CTLCOLOREDIT:
            return edits_.HandleCtlColorEdit((HDC)wp);

        case WM_KEYDOWN:
            OnKeyDown((UINT)wp);
            return 0;

        case WM_COMMAND:
            OnCommand(LOWORD(wp));
            return 0;

        case WM_TIMER:
            if (wp == kToastTimerId) {
                KillTimer(hwnd_, kToastTimerId);
                if (MonotonicSec() >= toast_until_sec_) {
                    toast_msg_.clear();
                    Invalidate();
                }
                return 0;
            }
            OnTimer(wp);
            return 0;

        case WM_HOTKEY:
            OnHotkey((int)wp);
            return 0;

        case WM_WZ_AFTER_FIRST_FRAME:
            RunAfterFirstFrame();
            return 0;

        case WM_WZ_POST:
            DrainPostQueue();
            return 0;

        case WM_WZ_SHOW:
            ShowAndRaise();
            return 0;

        case WM_WZ_TRAY:
            OnTrayEvent(lp);
            return 0;

        case WM_WZ_QUIT:
            quitting_ = true;
            DestroyWindow(hwnd_);
            return 0;

        case WM_CLOSE:
            if (!quitting_ && !OnCloseRequested()) {
                return 0;
            }
            DestroyWindow(hwnd_);
            return 0;

        case WM_DESTROY:
            OnDestroy();
            ReleaseTextServices();
            edits_.Destroy();
            hwnd_ = nullptr;
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

}  // namespace wz
