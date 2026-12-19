#include "winzero/animation.h"

#include <dwmapi.h>

#include <algorithm>
#include <cmath>

namespace wz {

float EvaluateEase(Ease ease, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    switch (ease) {
        case Ease::Linear:
            return t;
        case Ease::OutQuad: {
            float inv = 1.0f - t;
            return 1.0f - inv * inv;
        }
        case Ease::OutCubic: {
            float inv = 1.0f - t;
            return 1.0f - inv * inv * inv;
        }
        case Ease::OutQuint: {
            float inv = 1.0f - t;
            float inv2 = inv * inv;
            return 1.0f - inv2 * inv2 * inv;
        }
        case Ease::InOutCubic:
            return t < 0.5f ? (4.0f * t * t * t) : (1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) * 0.5f);
        case Ease::OutExpo:
            return t >= 1.0f ? 1.0f : (1.0f - std::pow(2.0f, -10.0f * t));
    }
    return t;
}

uint32_t LerpRgb(uint32_t fromRgb, uint32_t toRgb, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    auto ch = [t](uint32_t a, uint32_t b, int shift) -> uint32_t {
        float fa = static_cast<float>((a >> shift) & 0xffu);
        float fb = static_cast<float>((b >> shift) & 0xffu);
        int v = static_cast<int>(std::lround(fa + (fb - fa) * t));
        return static_cast<uint32_t>(std::clamp(v, 0, 255)) << shift;
    };
    return ch(fromRgb, toRgb, 16) | ch(fromRgb, toRgb, 8) | ch(fromRgb, toRgb, 0);
}

ColorRgba LerpColor(ColorRgba from, ColorRgba to, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return {
        LerpRgb(from.rgb, to.rgb, t),
        std::clamp(from.alpha + (to.alpha - from.alpha) * t, 0.0f, 1.0f),
    };
}

bool SystemAnimationsEnabled() {
    BOOL enabled = TRUE;
    if (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0)) {
        return true;
    }
    return enabled != FALSE;
}

UINT SystemWheelScrollLines() {
    UINT lines = 3;
    if (!SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0)) {
        return 3;
    }
    return lines;
}

UINT DefaultAnimationIntervalMs(HWND hwnd) {
    DWM_TIMING_INFO info{};
    info.cbSize = sizeof(info);
    if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &info)) && info.rateRefresh.uiDenominator > 0) {
        double hz = static_cast<double>(info.rateRefresh.uiNumerator) /
                    static_cast<double>(info.rateRefresh.uiDenominator);
        if (std::isfinite(hz) && hz >= 24.0 && hz <= 500.0) {
            return static_cast<UINT>(std::clamp(std::lround(1000.0 / hz), 10L, 16L));
        }
    }
    if (hwnd) {
        HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (mon && GetMonitorInfoW(mon, &mi)) {
            DEVMODEW dm{};
            dm.dmSize = sizeof(dm);
            if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency >= 24) {
                return static_cast<UINT>(std::clamp(std::lround(1000.0 / dm.dmDisplayFrequency), 10L, 16L));
            }
        }
    }
    return 10;
}

// ==============================================================================
// TabTransition
// ==============================================================================

void TabTransition::Initialize(int tab, float indicatorX, float indicatorW) {
    active_tab_ = tab;
    previous_tab_ = tab;
    direction_ = 1.0f;
    indicator_x_.Snap(indicatorX);
    indicator_w_.Snap(indicatorW);
    content_offset_.Snap(0.0f);
    content_alpha_.Snap(1.0f);
}

void TabTransition::Select(int tab, float indicatorX, float indicatorW,
                           double nowSec, bool reducedMotion, double durationSec) {
    if (tab == active_tab_ && !IsActive()) {
        indicator_x_.Snap(indicatorX);
        indicator_w_.Snap(indicatorW);
        return;
    }
    if (tab == active_tab_) {
        indicator_x_.SetTarget(indicatorX, durationSec, Ease::OutCubic, nowSec, reducedMotion);
        indicator_w_.SetTarget(indicatorW, durationSec, Ease::OutCubic, nowSec, reducedMotion);
        return;
    }
    direction_ = (tab > active_tab_) ? 1.0f : -1.0f;
    previous_tab_ = active_tab_;
    active_tab_ = tab;
    if (reducedMotion || durationSec <= 0.0) {
        indicator_x_.Snap(indicatorX);
        indicator_w_.Snap(indicatorW);
        content_offset_.Snap(0.0f);
        content_alpha_.Snap(1.0f);
        return;
    }
    indicator_x_.SetTarget(indicatorX, durationSec, Ease::OutCubic, nowSec, false);
    indicator_w_.SetTarget(indicatorW, durationSec, Ease::OutCubic, nowSec, false);
    content_offset_.Snap(direction_ * 18.0f);
    content_offset_.SetTarget(0.0f, durationSec, Ease::OutCubic, nowSec, false);
    content_alpha_.Snap(0.25f);
    content_alpha_.SetTarget(1.0f, durationSec * 0.85, Ease::OutQuad, nowSec, false);
}

bool TabTransition::Step(double nowSec, float dpiScale) {
    bool changed = false;
    changed |= indicator_x_.Step(nowSec, dpiScale);
    changed |= indicator_w_.Step(nowSec, dpiScale);
    changed |= content_offset_.Step(nowSec, dpiScale);
    changed |= content_alpha_.Step(nowSec, dpiScale);
    return changed;
}

void TabTransition::OnResize(float indicatorX, float indicatorW) {
    indicator_x_.Snap(indicatorX);
    indicator_w_.Snap(indicatorW);
}

void TabTransition::SnapToEnd() {
    indicator_x_.Snap(indicator_x_.Target());
    indicator_w_.Snap(indicator_w_.Target());
    content_offset_.Snap(0.0f);
    content_alpha_.Snap(1.0f);
}

void TabTransition::Cancel(double nowSec) {
    indicator_x_.Cancel(nowSec);
    indicator_w_.Cancel(nowSec);
    content_offset_.Cancel(nowSec);
    content_alpha_.Cancel(nowSec);
}

// ==============================================================================
// SmoothScroll
// ==============================================================================

void SmoothScroll::SetLimits(double maxOffsetDip) {
    max_offset_ = std::isfinite(maxOffsetDip) ? (std::max)(0.0, maxOffsetDip) : 0.0;
    pos_ = std::clamp(pos_, 0.0, max_offset_);
    target_ = std::clamp(target_, 0.0, max_offset_);
    from_ = std::clamp(from_, 0.0, max_offset_);
    if (max_offset_ <= 0.0 || std::fabs(target_ - pos_) <= 1e-6) {
        pos_ = target_;
        from_ = target_;
        active_ = false;
    }
}

void SmoothScroll::SetDuration(double seconds) {
    if (std::isfinite(seconds) && seconds > 0.0) {
        duration_sec_ = std::clamp(seconds, 0.03, 0.6);
    }
}

bool SmoothScroll::OnWheel(int wheelDelta, float viewportDip, double nowSec, bool reducedMotion) {
    if (!wheelDelta || !wheel_lines_ || max_offset_ <= 0.0) return false;
    const double page = (std::max)(1.0, static_cast<double>(viewportDip) - 32.0);
    const double step = (wheel_lines_ == WHEEL_PAGESCROLL)
                            ? page
                            : (std::min)(page, static_cast<double>(wheel_lines_) * 24.0);
    const double distance = -static_cast<double>(wheelDelta) * step / static_cast<double>(WHEEL_DELTA);
    const bool discrete = (wheelDelta % WHEEL_DELTA) == 0;
    last_precise_ = !discrete;

    // Touchpad/high-resolution deltas are already paced by hardware.
    // Never double-smooth them; discard pending inertia immediately.
    if (!discrete || reducedMotion) {
        const double before = pos_;
        pos_ = std::clamp(pos_ + distance, 0.0, max_offset_);
        from_ = pos_;
        target_ = pos_;
        active_ = false;
        return std::fabs(pos_ - before) > 1e-6;
    }

    const bool continuing = active_ && ((target_ - pos_) * distance > 0.0);
    from_ = pos_;
    target_ = std::clamp((continuing ? target_ : from_) + distance, 0.0, max_offset_);
    if (std::fabs(target_ - from_) <= 1e-6) {
        active_ = false;
        pos_ = target_;
        return false;
    }
    active_ = true;
    start_sec_ = nowSec - 0.008;
    return Step(nowSec, 1.0f);
}

bool SmoothScroll::ScrollTo(double offsetDip, bool animate, double nowSec, bool reducedMotion) {
    if (!std::isfinite(offsetDip)) return false;
    const double clamped = std::clamp(offsetDip, 0.0, max_offset_);
    const double before = pos_;
    if (!animate || reducedMotion || std::fabs(clamped - pos_) <= 1e-6) {
        pos_ = clamped;
        from_ = clamped;
        target_ = clamped;
        active_ = false;
        return std::fabs(pos_ - before) > 1e-6;
    }
    from_ = pos_;
    target_ = clamped;
    start_sec_ = nowSec;
    active_ = true;
    return Step(nowSec, 1.0f);
}

bool SmoothScroll::Step(double nowSec, float dpiScale) {
    if (!active_) return false;
    const double scale = (std::max)(0.5, static_cast<double>(dpiScale));
    const double before = pos_;
    const double elapsed = (std::max)(0.0, nowSec - start_sec_);
    const double remaining = std::clamp(1.0 - elapsed / duration_sec_, 0.0, 1.0);
    double next = target_ + (from_ - target_) * remaining * remaining * remaining;
    if (elapsed >= duration_sec_ || std::fabs(next - target_) * scale < 0.5) {
        next = target_;
        active_ = false;
    } else {
        next = std::round(next * scale) / scale;
    }
    pos_ = std::clamp(next, 0.0, max_offset_);
    if (pos_ == target_) active_ = false;
    return std::fabs(pos_ - before) > 1e-6 || !active_;
}

void SmoothScroll::SnapToTarget() {
    pos_ = target_;
    from_ = target_;
    active_ = false;
}

void SmoothScroll::Cancel() {
    target_ = pos_;
    from_ = pos_;
    active_ = false;
}

// ==============================================================================
// AnimationDriver
// ==============================================================================

AnimationDriver::~AnimationDriver() {
    Unbind();
}

void AnimationDriver::Bind(HWND hwnd, UINT_PTR timerId) {
    if (hwnd_ != hwnd) {
        KillTimerNow();
    }
    hwnd_ = hwnd;
    timer_id_ = timerId;
    closed_ = false;
    visible_ = hwnd ? (IsWindowVisible(hwnd) != FALSE && !IsIconic(hwnd)) : true;
    dpi_scale_ = hwnd ? (static_cast<float>(GetDpiForWindow(hwnd)) / 96.0f) : 1.0f;
    RefreshPreferences();
}

void AnimationDriver::Unbind() {
    KillTimerNow();
    hwnd_ = nullptr;
    closed_ = true;
}

void AnimationDriver::KillTimerNow() {
    if (timer_running_ && hwnd_ && IsWindow(hwnd_)) {
        KillTimer(hwnd_, timer_id_);
    }
    timer_running_ = false;
}

void AnimationDriver::RefreshPreferences() {
    system_enabled_ = SystemAnimationsEnabled();
    if (!AnimationsEnabled()) {
        KillTimerNow();
    }
}

void AnimationDriver::SetReducedMotionMode(ReducedMotionMode mode) {
    motion_mode_ = mode;
    if (!AnimationsEnabled()) {
        KillTimerNow();
    }
}

bool AnimationDriver::AnimationsEnabled() const {
    switch (motion_mode_) {
        case ReducedMotionMode::ForceEnabled:
            return true;
        case ReducedMotionMode::ForceDisabled:
            return false;
        case ReducedMotionMode::FollowSystem:
        default:
            return system_enabled_;
    }
}

void AnimationDriver::Sync(bool anyActive) {
    if (!anyActive || closed_ || !visible_ || !hwnd_ || !IsWindow(hwnd_) || !AnimationsEnabled()) {
        KillTimerNow();
        return;
    }
    if (!timer_running_) {
        UINT interval = DefaultAnimationIntervalMs(hwnd_);
        if (SetTimer(hwnd_, timer_id_, interval, nullptr)) {
            timer_running_ = true;
        }
    }
}

bool AnimationDriver::HandleMessage(UINT msg, WPARAM wp, LPARAM /*lp*/, bool& needSnap) {
    needSnap = false;
    switch (msg) {
        case WM_SHOWWINDOW:
            visible_ = (wp != FALSE);
            if (!visible_) {
                KillTimerNow();
                needSnap = true;
            }
            return false;
        case WM_SIZE:
            if (wp == SIZE_MINIMIZED) {
                visible_ = false;
                KillTimerNow();
                needSnap = true;
            } else if (!closed_) {
                visible_ = hwnd_ ? (IsWindowVisible(hwnd_) != FALSE) : true;
            }
            return false;
        case WM_DPICHANGED:
            dpi_scale_ = static_cast<float>(HIWORD(wp)) / 96.0f;
            return false;
        case WM_SETTINGCHANGE: {
            bool prev = AnimationsEnabled();
            RefreshPreferences();
            if (prev && !AnimationsEnabled()) {
                needSnap = true;
            }
            return false;
        }
        case WM_CLOSE:
        case WM_DESTROY:
            closed_ = true;
            KillTimerNow();
            needSnap = true;
            return false;
    }
    return false;
}

}  // namespace wz
