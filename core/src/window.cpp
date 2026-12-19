#include "winzero/window.h"
#include "telemetry_hook.h"

#include <dwmapi.h>
#include <imm.h>
#include <msctf.h>
#include <objbase.h>
#include <windowsx.h>
#include <psapi.h>
#include <shellapi.h>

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
        while (*p && (inQuotes || (*p != L' ' && *p != L'\t'))) {
            size_t slash = 0;
            while (*p == L'\\') { ++p; ++slash; }
            if (*p == L'"') {
                cur.append(slash / 2, L'\\');
                if (slash % 2) cur.push_back(L'"');
                else if (inQuotes && p[1] == L'"') { cur.push_back(L'"'); ++p; }
                else inQuotes = !inQuotes;
                ++p;
            } else {
                cur.append(slash, L'\\');
                if (*p && (inQuotes || (*p != L' ' && *p != L'\t'))) cur.push_back(*p++);
            }
        }
        out.push_back(WideToUtf8(cur));
    }
    return out;
}

int64_t Tick() {
    LARGE_INTEGER tick{};
    QueryPerformanceCounter(&tick);
    return tick.QuadPart;
}

constexpr DWORD kOpenRequest = 0x575A0101;

struct InspectorSlot {
    HWND hwnd = nullptr;
    detail::InspectorHook* hook = nullptr;
};
constexpr size_t kMaxInspectorHooks = 8;
std::mutex g_inspector_mutex;
InspectorSlot g_inspector_slots[kMaxInspectorHooks]{};

}  // namespace

namespace detail {

std::atomic<uint32_t> g_inspector_active{0};

void RegisterInspectorHook(HWND hwnd, InspectorHook* hook) {
    if (!hwnd || !hook) return;
    std::lock_guard lock(g_inspector_mutex);
    for (auto& slot : g_inspector_slots) {
        if (slot.hwnd == hwnd) {
            slot.hook = hook;
            return;
        }
    }
    for (auto& slot : g_inspector_slots) {
        if (!slot.hwnd) {
            slot.hwnd = hwnd;
            slot.hook = hook;
            g_inspector_active.fetch_add(1, std::memory_order_release);
            return;
        }
    }
}

void UnregisterInspectorHook(HWND hwnd, InspectorHook* hook) {
    std::lock_guard lock(g_inspector_mutex);
    for (auto& slot : g_inspector_slots) {
        if (slot.hwnd == hwnd && (!hook || slot.hook == hook)) {
            slot.hwnd = nullptr;
            slot.hook = nullptr;
            g_inspector_active.fetch_sub(1, std::memory_order_release);
            return;
        }
    }
}

InspectorHook* FindInspectorHook(HWND hwnd) {
    if (!hwnd || g_inspector_active.load(std::memory_order_relaxed) == 0) return nullptr;
    std::lock_guard lock(g_inspector_mutex);
    for (const auto& slot : g_inspector_slots) {
        if (slot.hwnd == hwnd) return slot.hook;
    }
    return nullptr;
}

void RecordLayoutLookup(bool hit) {
    if (g_inspector_active.load(std::memory_order_relaxed) == 0) return;
    std::lock_guard lock(g_inspector_mutex);
    for (const auto& slot : g_inspector_slots) {
        if (slot.hook && slot.hook->IsSamplingActive()) slot.hook->OnLayoutLookup(hit);
    }
}

}  // namespace detail

AppWindow::AppWindow() = default;

AppWindow::~AppWindow() { Cleanup(); }

void AppWindow::Cleanup() {
    ReleaseTextServices();
    edits_.Destroy();
    peers_.clear();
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
    if (hwnd_) return 1;
    start_qpc_ = Tick();
    struct Guard {
        AppWindow& app;
        ~Guard() {
            if (app.hwnd_) DestroyWindow(app.hwnd_);
            app.Cleanup();
        }
    } guard{*this};
    phase_bench_ = bench_reported_ = bench_mode_ = after_first_frame_done_ = false;
    quitting_ = tracking_mouse_ = presented_ = failed_ = first_show_ = false;
    ready_qpc_ = frame_qpc_ = 0;
    first_submit_ms_=0;
    bench_id_.clear();
    bench_out_path_.clear();
    toast_msg_.clear();
    boot_start_sec_ = MonotonicSec();

    // ImmDisableIME cannot be undone by activating TSF later. Leave composition
    // intact whenever an East Asian input language is available on this desktop.
    HKL layouts[32]{};
    int layoutCount=GetKeyboardLayoutList((int)std::size(layouts),layouts);
    bool native=opts.native_ime || layoutCount<=0 || layoutCount==(int)std::size(layouts);
    for (int i=0;i<layoutCount;++i) {
        auto lang=PRIMARYLANGID(LOWORD(reinterpret_cast<UINT_PTR>(layouts[i])));
        native|=lang==LANG_CHINESE || lang==LANG_JAPANESE || lang==LANG_KOREAN;
    }
    if (!native) ImmDisableIME(0);

    hInst_ = hInst;
    opts_ = opts;

    // Parse standard WinZero CLI flags without pulling in shell32.dll
    cli_args_ = ParseCliArgsUtf8(GetCommandLineW());
    bool verifyInstall = false, hiddenBench = false, trace = false;
    loaded_.clear();
    bool argMin = false;
    bool argShow = false;
    for (size_t i = 1; i < cli_args_.size(); i++) {
        const std::string& a = cli_args_[i];
        if (a == "--wz-install-verify") {
            verifyInstall = bench_mode_ = true;
        } else if (a.starts_with("--bench-id=")) {
            bench_id_ = a.substr(11);
            if (bench_id_.size() != 32 || bench_id_.find_first_not_of("0123456789abcdef") != std::string::npos) return 2;
        } else if (a == "--bench-trace") {
            trace = true;
        } else if (a == "--bench-hidden") {
            hiddenBench = phase_bench_ = bench_mode_ = true;
        } else if (a == "--bench-phase2") {
            phase_bench_ = bench_mode_ = true;
        } else if (a == "--bench") {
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
        auto count = GetEnvironmentVariableW(L"WINZERO_BENCH_OUT", envBuf, (DWORD)std::size(envBuf));
        if (count>=std::size(envBuf)) return 2;
        if (count) {
            bench_mode_ = true;
            bench_out_path_ = WideToUtf8(envBuf);
        }
    }

    high_contrast_=false;
    preferred_theme_=opts_.dark_mode ? Theme::Dark() : Theme::Light();
    ui_.SetTheme(preferred_theme_);

    // Single-instance handoff (skipped in bench mode so parallel/sequential runs never collide)
    std::wstring classW = Utf8ToWide(opts_.class_name.empty() ? "WinZero.Main" : opts_.class_name);
    if (!bench_mode_ && !opts_.single_instance_mutex.empty()) {
        std::wstring mutW = Utf8ToWide(opts_.single_instance_mutex);
        single_mutex_ = CreateMutexW(nullptr, FALSE, mutW.c_str());
        if (!single_mutex_) return 2;
        const bool another = GetLastError() == ERROR_ALREADY_EXISTS;
        classW += L"." + mutW;
        if (another) {
            const wchar_t* line = GetCommandLineW();
            COPYDATASTRUCT data{kOpenRequest, (DWORD)((wcslen(line) + 1) * sizeof(wchar_t)), (void*)line};
            for (int retry = 0; retry < 100; ++retry) {
                if (HWND other = FindWindowW(classW.c_str(), nullptr)) {
                    DWORD_PTR result = 0;
                    if (!SendMessageTimeoutW(other, WM_COPYDATA, 0, (LPARAM)&data,
                                             SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, &result)) return 3;
                    return result == 2 ? 0 : result == 1 ? 4 : 5;
                }
                Sleep(20);
            }
            return 3;
        }
    }

    uint32_t bg = ui_.GetTheme().bg;
    bg_brush_ = CreateSolidBrush(RGB((bg >> 16) & 0xff, (bg >> 8) & 0xff, bg & 0xff));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = WndProcStatic;
    wc.hInstance = hInst_;
    wc.hIcon = icon_big_ ? icon_big_ : LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm = icon_small_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = bg_brush_;
    wc.lpszClassName = classW.c_str();
    if (!RegisterClassExW(&wc)) return 1;
    struct Registration {
        HINSTANCE instance;
        const wchar_t* name;
        ~Registration() { UnregisterClassW(name, instance); }
    } registration{hInst_, classW.c_str()};

    POINT cursor{};
    GetCursorPos(&cursor);
    RECT bounds = opts_.saved_bounds;
    HMONITOR mon = IsRectEmpty(&bounds) ? nullptr : MonitorFromRect(&bounds, MONITOR_DEFAULTTONULL);
    const bool restore = mon != nullptr;
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(restore ? mon : MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &mi)) return 1;
    RECT workRc = mi.rcWork;
    const DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    // Create hidden on the target monitor, then size the client at its actual DPI.
    if (!canvas_.Init()) return 1;
    std::wstring titleW = Utf8ToWide(opts_.title);
    hwnd_ = CreateWindowExW(0, classW.c_str(), titleW.c_str(), style,
        workRc.left, workRc.top, 1, 1, nullptr, nullptr, hInst_, this);
    if (!hwnd_) return 1;
    cancelled_ = 0;
    mailbox_ = std::make_shared<UiMailbox>(hwnd_);
    const UINT dpi = GetDpiForWindow(hwnd_);
    dpi_scale_ = dpi / 96.0f;
    RECT size{0, 0, MulDiv(opts_.width_dip, dpi, 96), MulDiv(opts_.height_dip, dpi, 96)};
    if (!AdjustWindowRectExForDpi(&size, style, FALSE, 0, dpi)) { DestroyWindow(hwnd_); return 1; }
    LONG width = workRc.right - workRc.left, height = workRc.bottom - workRc.top;
    LONG w = std::min(width, restore ? bounds.right - bounds.left : size.right - size.left);
    LONG h = std::min(height, restore ? bounds.bottom - bounds.top : size.bottom - size.top);
    LONG x = restore ? std::clamp(bounds.left, workRc.left, workRc.right-w) : workRc.left+(width-w)/2;
    LONG y = restore ? std::clamp(bounds.top, workRc.top, workRc.bottom-h) : workRc.top+(height-h)/2;
    RefreshIcons();
    ApplyDwmChrome();
    if (!SetWindowPos(hwnd_, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE) || failed_) {
        DestroyWindow(hwnd_);
        return 1;
    }

    bool hidden = hiddenBench || (!bench_mode_ && !argShow && (argMin || opts_.start_minimized || opts_.start_hidden));
    auto record = [&] {
        if (!presented_ || !IsWindowVisible(hwnd_) || FAILED(DwmFlush())) return false;
        frame_qpc_ = Tick();
        present_utc_ = PreciseUtcMs();
        if (trace) {
            // Fixed list of system modules. No user paths or third-party names in reports.
            for (auto dll : {"dwrite.dll","ole32.dll","shell32.dll","comctl32.dll","imm32.dll",
                             "winhttp.dll","windowscodecs.dll","ws2_32.dll","bcrypt.dll","d3d11.dll",
                             "d3d12.dll","dxgi.dll","vulkan-1.dll","SDL3.dll"}) {
                if (!GetModuleHandleA(dll)) continue;
                if (!loaded_.empty()) loaded_+=',';
                loaded_+='"'; loaded_+=dll; loaded_+='"';
            }
        }
        content_pixels_ = canvas_.ContentPixels();
        return content_pixels_ != 0;
    };
    if (verifyInstall) {
        // A hidden launch probe must not run normal phase-two services or persist data.
        bool valid = !failed_ && canvas_.MemoryDc() && OnInstallVerify();
        DestroyWindow(hwnd_);
        return valid ? 71 : 1;
    }
    if (!hidden) {
        ShowWindow(hwnd_, SW_SHOW);
        if (!IsWindowVisible(hwnd_) || !UpdateWindow(hwnd_) || !presented_) failed_ = true;
        first_show_ = true;
    }
    if (!failed_ && bench_mode_ && !hiddenBench) {
        failed_ = !record();
        if (!phase_bench_ && !failed_) failed_ = !ReportBench();
    }
    if (!failed_ && (!bench_mode_ || phase_bench_) && hwnd_) {
        if (!PostMessageW(hwnd_, WM_WZ_AFTER_FIRST_FRAME, 0, 0)) failed_ = true;
        MSG msg{};
        while (!failed_ && hwnd_ && !bench_reported_) {
            in_get_message_ = true;
            int state = GetMessageW(&msg, nullptr, 0, 0);
            in_get_message_ = false;
            if (state < 0) { failed_ = true; break; }
            if (!state) break;
            if (msg.message==WM_KEYDOWN && msg.wParam==VK_TAB && opts_.accessible_controls &&
                (msg.hwnd==hwnd_ || IsChild(hwnd_,msg.hwnd))) {
                HWND start=msg.hwnd==hwnd_ ? nullptr : msg.hwnd;
                HWND next=GetNextDlgTabItem(hwnd_, start, GetKeyState(VK_SHIFT)<0);
                if (next && next!=hwnd_) {
                    SetFocus(next);
                    continue;
                }
            }
            if (msg.message==WM_KEYDOWN && msg.hwnd!=hwnd_ && IsChild(hwnd_,msg.hwnd)) {
                if (msg.wParam=='A' && GetKeyState(VK_CONTROL)<0) {
                    SendMessageW(msg.hwnd,EM_SETSEL,0,-1);
                    continue;
                }
                if (msg.wParam==VK_TAB) { SetFocus(hwnd_); msg.hwnd=hwnd_; }
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (phase_bench_ && ready_qpc_ && hwnd_) {
                if (hiddenBench) {
                    if (IsWindowVisible(hwnd_)) { failed_=true; break; }
                    ShowAndRaise();
                    if (!UpdateWindow(hwnd_) || !record()) { failed_=true; break; }
                }
                failed_ = !ReportBench();
            }
        }
    }
    if (hwnd_) DestroyWindow(hwnd_);
    return (failed_ || (bench_mode_ && !bench_reported_)) ? 1 : 0;
}

void AppWindow::RefreshIcons() {
    if (opts_.icon_resource_id <= 0) return;
    auto load = [&](int metric, WPARAM slot, HICON& icon) {
        int n = GetSystemMetricsForDpi(metric, GetDpiForWindow(hwnd_));
        auto next = (HICON)LoadImageW(hInst_, MAKEINTRESOURCEW(opts_.icon_resource_id), IMAGE_ICON, n, n, 0);
        if (!next) return;
        SendMessageW(hwnd_, WM_SETICON, slot, (LPARAM)next);
        if (icon) DestroyIcon(icon);
        icon = next;
    };
    load(SM_CXICON, ICON_BIG, icon_big_);
    load(SM_CXSMICON, ICON_SMALL, icon_small_);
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

void AppWindow::MarkReady() {
    if (after_first_frame_done_ && !ready_qpc_) ready_qpc_ = Tick();
}

bool AppWindow::ReportBench() {
    bool action = phase_bench_ && OnBenchAction();
    if (phase_bench_ && !action) return false;
    const int64_t actionTime = action ? Tick() : 0;
    LARGE_INTEGER freq{};
    PROCESS_MEMORY_COUNTERS stats{};
    if (!QueryPerformanceFrequency(&freq) ||
        !GetProcessMemoryInfo(GetCurrentProcess(), &stats, sizeof(stats))) return false;
    char buf[1024];
    int n = snprintf(buf, sizeof(buf),
        "{\"schema\":2,\"run_id\":\"%s\",\"status\":\"ok\",\"start_qpc\":%lld,"
        "\"present_qpc\":%lld,\"frequency\":%lld,\"ready_qpc\":%lld,\"action_qpc\":%lld,"
        "\"action\":\"%s\",\"content_pixels\":%zu,\"working_set_bytes\":%zu,"
        "\"modules\":[%s],\"t_content_ms\":%.5f,\"present_utc_ms\":%.3f,\"dpi_scale\":%.3f}\n",
        bench_id_.c_str(), start_qpc_, frame_qpc_, freq.QuadPart, ready_qpc_, actionTime,
        action ? "accepted" : "none", content_pixels_, stats.WorkingSetSize, loaded_.c_str(),
        (frame_qpc_-start_qpc_)*1000.0/freq.QuadPart, present_utc_, dpi_scale_);
    if (n <= 0 || n >= (int)sizeof(buf)) return false;
    auto path = std::filesystem::path(Utf8ToWide(bench_out_path_));
    if (path.empty()) path = std::filesystem::temp_directory_path() / L"winzero_bench.json";
    bench_reported_ = WriteFileString(path, buf);
    return bench_reported_;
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
    SendMessageW(hwnd_,WM_THEMECHANGED,0,0);
    if (opts_.accept_files) DragAcceptFiles(hwnd_, TRUE);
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
    if (!SetForegroundWindow(hwnd_)) FlashWindow(hwnd_, TRUE);
    if (!first_show_) { first_show_ = true; OnFirstShow(); }
    Invalidate();
}

void AppWindow::HideWindow() {
    if (hwnd_) ShowWindow(hwnd_, SW_HIDE);
}

void AppWindow::RequestQuit() {
    if (hwnd_) PostMessageW(hwnd_, WM_WZ_QUIT, 0, 0);
}

void AppWindow::SetTitle(const std::string& utf8Title) {
    opts_.title = utf8Title;
    if (hwnd_) SetWindowTextW(hwnd_, Utf8ToWide(utf8Title).c_str());
}

void AppWindow::SetTheme(const Theme& requested) {
    preferred_theme_=requested;
    const auto theme=high_contrast_ ? Theme::HighContrast() : preferred_theme_;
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

bool UiMailbox::Post(Task fn, bool progress, uint64_t key) {
    if (!fn) return false;
    std::lock_guard lock(mutex_);
    if (!target_ || (!progress && commands_.size() >= 1024)) return false;
    if (progress) {
        for (auto& entry : progress_) if (entry.first==key) {
            entry.second.swap(fn);
            return true;
        }
        if (progress_.size()>=64) return false;
    }
    if (!pending_ && !PostMessageW(target_, WM_WZ_POST, 0, 0)) return false;
    pending_ = true;
    if (progress) progress_.emplace_back(key,std::move(fn));
    else commands_.push_back(std::move(fn));
    return true;
}

size_t UiMailbox::Close() {
    std::deque<Task> cancelled;
    decltype(progress_) progress;
    std::lock_guard lock(mutex_);
    target_ = nullptr;
    progress.swap(progress_);
    cancelled.swap(commands_);
    return cancelled.size() + progress.size();
}

void UiMailbox::Drain() {
    const double end = MonotonicSec() + .001;
    for (;;) {
        Task fn;
        {
            std::lock_guard lock(mutex_);
            if (!target_ || (commands_.empty() && progress_.empty())) { pending_ = false; return; }
            if (MonotonicSec() >= end && PostMessageW(target_, WM_WZ_POST, 0, 0)) return;
            if (commands_.empty()) {
                fn.swap(progress_.back().second);
                progress_.pop_back();
            }
            else { fn = std::move(commands_.front()); commands_.pop_front(); }
        }
        double start = MonotonicSec();
        fn();
        if (MonotonicSec()-start>.001) ++slow_;
    }
}

UiMailbox::Sender AppWindow::GetUiSender() const {
    return [weak = std::weak_ptr<UiMailbox>(mailbox_)](UiMailbox::Task task, bool progress) {
        auto slot = weak.lock();
        return slot && slot->Post(std::move(task), progress);
    };
}

bool AppWindow::PostToUi(std::function<void()> fn, bool progress) {
    return mailbox_ && mailbox_->Post(std::move(fn), progress);
}

bool AppWindow::PostProgress(uint64_t key, UiMailbox::Task task) {
    return mailbox_ && mailbox_->Post(std::move(task),true,key);
}

void AppWindow::StartWorker(std::function<void(std::stop_token)> task) {
    if (!after_first_frame_done_ || quitting_ || !task) return;
    // A completed jthread keeps its Windows handle until joined. Only reap signalled
    // threads here. Active workers are stopped and joined together at WM_DESTROY.
    std::erase_if(workers_,[](std::jthread& worker) {
        return worker.joinable() && WaitForSingleObject(worker.native_handle(),0)==WAIT_OBJECT_0;
    });
    workers_.emplace_back(std::move(task));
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
    detail::InspectorHook* foundHook = detail::g_inspector_active.load(std::memory_order_relaxed)
                                           ? detail::FindInspectorHook(hwnd_)
                                           : nullptr;
    detail::InspectorHook* hook = (foundHook && foundHook->IsSamplingActive()) ? foundHook : nullptr;
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd_, &ps);
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    if (rc.right > 0 && rc.bottom > 0) {
        if (canvas_.WidthPx() != rc.right || canvas_.HeightPx() != rc.bottom) {
            if (!canvas_.Resize(rc.right, rc.bottom, dpi_scale_)) {
                failed_ = true;
                EndPaint(hwnd_, &ps);
                return;
            }
        }
        if (hook) hook->OnPaintBegin(hwnd_, false);
        const double paintStart = hook ? MonotonicSec() : 0.0;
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
        ui_.DrawFocus(canvas_);
        ui_.DrawTooltip(canvas_);

        if (hook) {
            const double paintMs = (MonotonicSec() - paintStart) * 1000.0;
            std::vector<RECT> dirtyPx;
            dirtyPx.push_back(rc);
            std::vector<RECT> hitRects;
            std::vector<const char*> hitRoles;
            hitRects.reserve(ui_.hits_.size());
            hitRoles.reserve(ui_.hits_.size());
            for (const auto& h : ui_.hits_) {
                RECT hr{
                    static_cast<LONG>(std::lround(h.l * dpi_scale_)),
                    static_cast<LONG>(std::lround(h.t * dpi_scale_)),
                    static_cast<LONG>(std::lround(h.r * dpi_scale_)),
                    static_cast<LONG>(std::lround(h.b * dpi_scale_)),
                };
                hitRects.push_back(hr);
                const char* role = (h.role == BS_CHECKBOX) ? "check"
                                   : (h.role == BS_RADIOBUTTON) ? "radio"
                                                                : "btn";
                hitRoles.push_back(role);
            }
            hook->OnAfterPaint(hwnd_, canvas_, ui_, dirtyPx, hitRects, hitRoles, paintMs);
        }

        canvas_.End();
        const double presentStart = hook ? MonotonicSec() : 0.0;
        presented_ = canvas_.Present(hdc, rc.right, rc.bottom);
        if (hook) hook->OnAfterPresent(hwnd_, (MonotonicSec() - presentStart) * 1000.0, rc.right, rc.bottom);
        if (!presented_) failed_ = true;
        else if (!first_submit_ms_) first_submit_ms_=(MonotonicSec()-boot_start_sec_)*1000;
    }
    EndPaint(hwnd_, &ps);
    if (after_first_frame_done_ && opts_.accessible_controls && !quitting_ && !failed_) {
        SyncControls();
    } else if (hook) {
        hook->OnAfterSyncControls(hwnd_, 0.0, peers_.size());
    }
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
    if (self && msg == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        self->hwnd_ = nullptr;
    } else if (self) return self->WndProc(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT AppWindow::WndProc(UINT msg, WPARAM wp, LPARAM lp) {
    if (detail::g_inspector_active.load(std::memory_order_relaxed)) {
        if (auto* hook = detail::FindInspectorHook(hwnd_)) {
            LRESULT hookOut = 0;
            if (msg == WM_DESTROY) {
                hook->OnDestroy(hwnd_);
            } else if (hook->HandleMessage(hwnd_, msg, wp, lp, hookOut)) {
                return hookOut;
            }
        }
    }
    LRESULT customRes = 0;
    if (msg != WM_DESTROY && OnCustomMessage(msg, wp, lp, customRes)) {
        if (msg==WM_PAINT && hwnd_ && after_first_frame_done_ && opts_.accessible_controls && !quitting_)
            SyncControls();
        else if (msg==WM_PAINT && detail::g_inspector_active.load(std::memory_order_relaxed)) {
            if (auto* hook = detail::FindInspectorHook(hwnd_); hook && hook->IsSamplingActive())
                hook->OnAfterSyncControls(hwnd_, 0.0, peers_.size());
        }
        return customRes;
    }

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
            PaintNow();
            return 0;

        case WM_SIZE: {
            int w = LOWORD(lp), h = HIWORD(lp);
            if (w > 0 && h > 0 && mailbox_) {
                if (!canvas_.Resize(w, h, dpi_scale_)) { failed_ = true; return 0; }
                SetScrollY(scroll_y_);
                OnResize(canvas_.WidthDip(), canvas_.HeightDip());
                Invalidate();
            }
            return 0;
        }

        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
            if (after_first_frame_done_) {
                HIGHCONTRASTW hc{};
                hc.cbSize=sizeof(hc);
                bool wasHigh=high_contrast_;
                if (SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0))
                    high_contrast_=(hc.dwFlags & HCF_HIGHCONTRASTON)!=0;
                if (opts_.system_theme && !high_contrast_) {
                    DWORD light=1,bytes=sizeof(light);
                    if (RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                                     L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&light,&bytes)==ERROR_SUCCESS)
                        preferred_theme_=light ? Theme::Light() : Theme::Dark();
                }
                if (wasHigh || high_contrast_ || opts_.system_theme) SetTheme(preferred_theme_);
            }
            break;
        case WM_DPICHANGED: {
            dpi_scale_ = (float)HIWORD(wp) / 96.0f;
            auto* r = (RECT*)lp;
            SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            RECT cr{};
            GetClientRect(hwnd_, &cr);
            RefreshIcons();
            if (!canvas_.Resize(cr.right, cr.bottom, dpi_scale_)) { failed_ = true; return 0; }
            edits_.UpdateDpiAndTheme(dpi_scale_, ui_.GetTheme());
            OnResize(canvas_.WidthDip(), canvas_.HeightDip());
            Invalidate();
            return 0;
        }

        case WM_GETMINMAXINFO: {
            auto* mmi = (MINMAXINFO*)lp;
            UINT dpi=GetDpiForWindow(hwnd_);
            if (!dpi) dpi=96;
            RECT client{0,0,MulDiv(opts_.min_width_dip,dpi,96),MulDiv(opts_.min_height_dip,dpi,96)};
            AdjustWindowRectExForDpi(&client,WS_OVERLAPPEDWINDOW,FALSE,0,dpi);
            mmi->ptMinTrackSize.x=client.right-client.left;
            mmi->ptMinTrackSize.y=client.bottom-client.top;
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
            ui_.CancelPress();
            tracking_mouse_ = false;
            if (ui_.HandleMouseLeave()) Invalidate();
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, ui_.HasHover() ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN:
            SetFocus(hwnd_);
            if (ui_.PointerDown(GET_X_LPARAM(lp)/dpi_scale_, GET_Y_LPARAM(lp)/dpi_scale_)) SetCapture(hwnd_);
            Invalidate();
            return 0;
        case WM_KILLFOCUS:
        case WM_CANCELMODE:
        case WM_CAPTURECHANGED:
            ui_.CancelPress();
            if (GetCapture()==hwnd_) ReleaseCapture();
            Invalidate();
            return 0;

        case WM_LBUTTONUP: {
            float xDip = (float)GET_X_LPARAM(lp) / dpi_scale_;
            float yDip = (float)GET_Y_LPARAM(lp) / dpi_scale_;
            bool clicked=ui_.PointerUp(xDip,yDip);
            if (GetCapture()==hwnd_) ReleaseCapture();
            if (clicked && hwnd_ && GetFocus()==hwnd_) {
                for (const auto& peer:peers_) if (peer.id==ui_.Focused()) {
                    SetFocus(peer.hwnd);
                    break;
                }
            }
            Invalidate();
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

        case WM_CHAR: OnCharacter((wchar_t)wp); return 0;
        case WM_RBUTTONUP:
        case WM_LBUTTONDBLCLK:
            OnPointer(msg, GET_X_LPARAM(lp) / dpi_scale_, GET_Y_LPARAM(lp) / dpi_scale_);
            return 0;
        case WM_DROPFILES: {
            auto files = (HDROP)wp;
            std::vector<std::wstring> paths;
            if (opts_.accept_files) {
                UINT n = DragQueryFileW(files, 0xffffffff, nullptr, 0);
                for (UINT i = 0; i < n; ++i) {
                    std::wstring path(DragQueryFileW(files, i, nullptr, 0)+1, 0);
                    path.resize(DragQueryFileW(files, i, path.data(), (UINT)path.size()));
                    if (!path.empty()) paths.push_back(std::move(path));
                }
            }
            DragFinish(files);
            if (!paths.empty()) OnFiles(paths);
            return 0;
        }
        case WM_COPYDATA: {
            auto data = (const COPYDATASTRUCT*)lp;
            if (opts_.single_instance_mutex.empty() || !data || data->dwData != kOpenRequest ||
                !data->lpData || !data->cbData || data->cbData > 65536 || data->cbData % 2 || quitting_) return 0;
            std::wstring line((const wchar_t*)data->lpData, data->cbData / 2);
            if (line.find(L'\0') != line.size()-1) return 0;
            auto args = ParseCliArgsUtf8(line.c_str());
            if (args.empty()) return 0;
            args.erase(args.begin());
            return OnSecondInstance(args) ? 2 : 1;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLOREDIT:
            return edits_.HandleCtlColorEdit((HDC)wp);

        case WM_KEYDOWN:
            if (ui_.HandleKey((UINT)wp,GetKeyState(VK_SHIFT)<0)) Invalidate();
            else OnKeyDown((UINT)wp);
            return 0;

        case WM_COMMAND:
            if (lp && ControlCommand(reinterpret_cast<HWND>(lp),HIWORD(wp))) return 0;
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
            if (mailbox_) mailbox_->Drain();
            return 0;

        case WM_WZ_SHOW:
            ShowAndRaise();
            return 0;

        case WM_WZ_TRAY:
            OnTrayEvent(lp);
            return 0;

        case WM_WZ_QUIT:
            quitting_ = true;
            [[fallthrough]];
        case WM_CLOSE:
            if (!OnCloseRequested()) {
                quitting_ = false;
                return 0;
            }
            DestroyWindow(hwnd_);
            return 0;

        case WM_DESTROY:
            quitting_ = true;
            // A synchronous WM_CLOSE may be dispatched inside GetMessage itself.
            // Wake that wait without leaving WM_QUIT for the next window generation.
            if (in_get_message_) PostThreadMessageW(GetCurrentThreadId(),WM_NULL,0,0);
            if (mailbox_) cancelled_ = mailbox_->Close();
            for (auto& worker : workers_) worker.request_stop();
            workers_.clear();
            OnDestroy();
            ReleaseTextServices();
            edits_.Destroy();

            return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

}  // namespace wz
