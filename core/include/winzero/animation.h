#pragma once

#include "winzero/platform.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace wz {

enum class Ease {
    Linear = 0,
    OutCubic,
    InOutCubic,
    OutQuad,
    OutExpo,
    OutQuint,
};

enum class ReducedMotionMode {
    FollowSystem = 0,
    ForceEnabled,
    ForceDisabled,
};

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
    bool operator==(const Vec2&) const = default;
};

struct ColorRgba {
    uint32_t rgb = 0;
    float alpha = 1.0f;
    bool operator==(const ColorRgba&) const = default;
};

float EvaluateEase(Ease ease, float t);
uint32_t LerpRgb(uint32_t fromRgb, uint32_t toRgb, float t);
ColorRgba LerpColor(ColorRgba from, ColorRgba to, float t);
bool SystemAnimationsEnabled();
UINT SystemWheelScrollLines();
UINT DefaultAnimationIntervalMs(HWND hwnd = nullptr);

namespace anim_detail {

inline float LerpValue(float a, float b, float t) {
    return a + (b - a) * t;
}

inline double LerpValue(double a, double b, float t) {
    return a + (b - a) * static_cast<double>(t);
}

inline Vec2 LerpValue(Vec2 a, Vec2 b, float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
}

inline ColorRgba LerpValue(ColorRgba a, ColorRgba b, float t) {
    return LerpColor(a, b, t);
}

inline bool ValuesEqual(float a, float b) {
    return std::fabs(a - b) <= 1e-6f;
}

inline bool ValuesEqual(double a, double b) {
    return std::fabs(a - b) <= 1e-9;
}

inline bool ValuesEqual(Vec2 a, Vec2 b) {
    return ValuesEqual(a.x, b.x) && ValuesEqual(a.y, b.y);
}

inline bool ValuesEqual(ColorRgba a, ColorRgba b) {
    return (a.rgb & 0x00ffffffu) == (b.rgb & 0x00ffffffu) && ValuesEqual(a.alpha, b.alpha);
}

inline bool ShouldSnapTail(float cur, float target, float dpiScale) {
    float eps = 0.25f / (std::max)(0.5f, dpiScale);
    return std::fabs(cur - target) <= eps;
}

inline bool ShouldSnapTail(double cur, double target, float dpiScale) {
    double eps = 0.25 / (std::max)(0.5, static_cast<double>(dpiScale));
    return std::fabs(cur - target) <= eps;
}

inline bool ShouldSnapTail(Vec2 cur, Vec2 target, float dpiScale) {
    return ShouldSnapTail(cur.x, target.x, dpiScale) && ShouldSnapTail(cur.y, target.y, dpiScale);
}

inline bool ShouldSnapTail(ColorRgba cur, ColorRgba target, float /*dpiScale*/) {
    return (cur.rgb & 0x00ffffffu) == (target.rgb & 0x00ffffffu) && std::fabs(cur.alpha - target.alpha) <= 0.002f;
}

inline bool IsReversingToward(float cur, float target, float prevFrom) {
    return (target - cur) * (prevFrom - cur) > 0.0f;
}

inline bool IsReversingToward(double cur, double target, double prevFrom) {
    return (target - cur) * (prevFrom - cur) > 0.0;
}

inline bool IsReversingToward(Vec2 cur, Vec2 target, Vec2 prevFrom) {
    float dot = (target.x - cur.x) * (prevFrom.x - cur.x) + (target.y - cur.y) * (prevFrom.y - cur.y);
    return dot > 0.0f;
}

inline bool IsReversingToward(ColorRgba /*cur*/, ColorRgba /*target*/, ColorRgba /*prevFrom*/) {
    return false;
}

inline double ClampDuration(double d) {
    if (!std::isfinite(d) || d <= 0.0) return 0.0;
    return d;
}

inline float DistanceRatio(float cur, float target, float prevFrom, float prevTarget) {
    float total = std::fabs(prevTarget - prevFrom);
    if (total <= 1e-6f) return 1.0f;
    return std::clamp(std::fabs(target - cur) / total, 0.0f, 1.0f);
}

inline float DistanceRatio(double cur, double target, double prevFrom, double prevTarget) {
    double total = std::fabs(prevTarget - prevFrom);
    if (total <= 1e-9) return 1.0f;
    return static_cast<float>(std::clamp(std::fabs(target - cur) / total, 0.0, 1.0));
}

inline float DistanceRatio(Vec2 cur, Vec2 target, Vec2 prevFrom, Vec2 prevTarget) {
    float tx = prevTarget.x - prevFrom.x;
    float ty = prevTarget.y - prevFrom.y;
    float total = std::sqrt(tx * tx + ty * ty);
    if (total <= 1e-6f) return 1.0f;
    float dx = target.x - cur.x;
    float dy = target.y - cur.y;
    return std::clamp(std::sqrt(dx * dx + dy * dy) / total, 0.0f, 1.0f);
}

inline float DistanceRatio(ColorRgba /*cur*/, ColorRgba /*target*/, ColorRgba /*prevFrom*/, ColorRgba /*prevTarget*/) {
    return 1.0f;
}

}  // namespace anim_detail

// Smooth single-value transition with monotonic timing, retargeting without jumps,
// reversal, cancellation, stall fast-forward, and exact final landing.
template <class T>
class Animated {
public:
    Animated() = default;
    explicit Animated(T initial) : current_(initial), from_(initial), target_(initial) {}

    const T& Value() const { return current_; }
    const T& Target() const { return target_; }
    const T& From() const { return from_; }
    bool IsActive() const { return active_; }
    double Duration() const { return duration_sec_; }
    Ease Easing() const { return ease_; }

    float Progress(double nowSec) const {
        if (!active_) return 1.0f;
        if (duration_sec_ <= 0.0) return 1.0f;
        double elapsed = (std::max)(0.0, nowSec - start_sec_);
        return static_cast<float>(std::clamp(elapsed / duration_sec_, 0.0, 1.0));
    }

    void Snap(T value) {
        current_ = value;
        from_ = value;
        target_ = value;
        start_sec_ = 0.0;
        duration_sec_ = 0.0;
        active_ = false;
    }

    void SetTarget(T target, double durationSec, Ease ease = Ease::OutCubic,
                   double nowSec = MonotonicSec(), bool reducedMotion = false) {
        if (active_) {
            // Advance to current monotonic time so retargeting never jumps backwards or resets.
            Step(nowSec, last_dpi_);
        }
        if (active_ && anim_detail::ValuesEqual(target_, target)) {
            return;
        }
        if (reducedMotion || anim_detail::ValuesEqual(current_, target)) {
            Snap(target);
            return;
        }
        const double clamped = anim_detail::ClampDuration(durationSec);
        if (clamped <= 0.0) {
            Snap(target);
            return;
        }
        double effective = clamped;
        if (active_ && anim_detail::IsReversingToward(current_, target, from_)) {
            // Scale duration gently by remaining travel when reversing mid-flight.
            float ratio = anim_detail::DistanceRatio(current_, target, from_, target_);
            effective = std::clamp(clamped * static_cast<double>(ratio), 0.03, clamped);
        }
        from_ = current_;
        target_ = target;
        ease_ = ease;
        start_sec_ = nowSec;
        duration_sec_ = effective;
        active_ = true;
    }

    void Reverse(double nowSec = MonotonicSec(), double durationSec = -1.0, bool reducedMotion = false) {
        T destination = from_;
        if (active_) {
            Step(nowSec, last_dpi_);
        }
        if (anim_detail::ValuesEqual(current_, destination)) {
            Snap(destination);
            return;
        }
        double dur = durationSec > 0.0 ? durationSec : (duration_sec_ > 0.0 ? duration_sec_ : 0.22);
        if (reducedMotion) {
            Snap(destination);
            return;
        }
        from_ = current_;
        target_ = destination;
        start_sec_ = nowSec;
        duration_sec_ = (std::max)(0.03, dur);
        active_ = true;
    }

    void Cancel(double nowSec = MonotonicSec()) {
        if (active_) {
            Step(nowSec, last_dpi_);
        }
        from_ = current_;
        target_ = current_;
        start_sec_ = 0.0;
        duration_sec_ = 0.0;
        active_ = false;
    }

    bool Step(double nowSec = MonotonicSec(), float dpiScale = 1.0f) {
        last_dpi_ = (std::max)(0.5f, dpiScale);
        if (!active_) return false;
        const T before = current_;
        const double elapsed = (std::max)(0.0, nowSec - start_sec_);
        if (duration_sec_ <= 0.0 || elapsed >= duration_sec_) {
            current_ = target_;
            active_ = false;
            return !anim_detail::ValuesEqual(before, current_);
        }
        const float u = static_cast<float>(std::clamp(elapsed / duration_sec_, 0.0, 1.0));
        const float eased = EvaluateEase(ease_, u);
        current_ = anim_detail::LerpValue(from_, target_, eased);
        if (u >= 0.85f && anim_detail::ShouldSnapTail(current_, target_, last_dpi_)) {
            current_ = target_;
            active_ = false;
        }
        return !anim_detail::ValuesEqual(before, current_);
    }

private:
    T current_{};
    T from_{};
    T target_{};
    double start_sec_ = 0.0;
    double duration_sec_ = 0.0;
    Ease ease_ = Ease::OutCubic;
    float last_dpi_ = 1.0f;
    bool active_ = false;
};

using AnimatedFloat = Animated<float>;
using AnimatedDouble = Animated<double>;
using AnimatedPos = Animated<Vec2>;
using AnimatedColor = Animated<ColorRgba>;
using AnimatedOpacity = Animated<float>;

// Coordinated tab indicator and content slide/fade transition.
class TabTransition {
public:
    TabTransition() = default;

    void Initialize(int tab, float indicatorX, float indicatorW);
    void Select(int tab, float indicatorX, float indicatorW,
                double nowSec = MonotonicSec(), bool reducedMotion = false,
                double durationSec = 0.22);
    bool Step(double nowSec = MonotonicSec(), float dpiScale = 1.0f);
    void OnResize(float indicatorX, float indicatorW);
    void SnapToEnd();
    void Cancel(double nowSec = MonotonicSec());

    bool IsActive() const {
        return indicator_x_.IsActive() || indicator_w_.IsActive() ||
               content_offset_.IsActive() || content_alpha_.IsActive();
    }
    int ActiveTab() const { return active_tab_; }
    int PreviousTab() const { return previous_tab_; }
    float Direction() const { return direction_; }
    float IndicatorX() const { return indicator_x_.Value(); }
    float IndicatorW() const { return indicator_w_.Value(); }
    float ContentOffsetX() const { return content_offset_.Value(); }
    float ContentAlpha() const { return content_alpha_.Value(); }

private:
    int active_tab_ = 0;
    int previous_tab_ = 0;
    float direction_ = 1.0f;
    AnimatedFloat indicator_x_{0.0f};
    AnimatedFloat indicator_w_{0.0f};
    AnimatedFloat content_offset_{0.0f};
    AnimatedFloat content_alpha_{1.0f};
};

// Wheel / touchpad scroll controller. Discrete mouse-wheel notches animate smoothly;
// fractional touchpad deltas apply directly with zero double-smoothing.
class SmoothScroll {
public:
    SmoothScroll() = default;

    void SetLimits(double maxOffsetDip);
    void SetWheelLines(UINT lines) { wheel_lines_ = lines; }
    UINT WheelLines() const { return wheel_lines_; }
    void SetDuration(double seconds);

    // Returns true if position or animation state changed.
    bool OnWheel(int wheelDelta, float viewportDip,
                 double nowSec = MonotonicSec(), bool reducedMotion = false);
    bool ScrollTo(double offsetDip, bool animate,
                  double nowSec = MonotonicSec(), bool reducedMotion = false);
    bool Step(double nowSec = MonotonicSec(), float dpiScale = 1.0f);
    void SnapToTarget();
    void Cancel();

    double Position() const { return pos_; }
    double Target() const { return target_; }
    double MaxOffset() const { return max_offset_; }
    bool IsActive() const { return active_; }
    bool LastInputWasPrecise() const { return last_precise_; }

private:
    double pos_ = 0.0;
    double from_ = 0.0;
    double target_ = 0.0;
    double max_offset_ = 0.0;
    double start_sec_ = 0.0;
    double duration_sec_ = 0.12;
    UINT wheel_lines_ = 3;
    bool active_ = false;
    bool last_precise_ = false;
};

// Manages a Win32 timer that runs only while at least one animation is active,
// respects SPI_GETCLIENTAREAANIMATION, DPI changes, window hide/minimize, and close.
class AnimationDriver {
public:
    AnimationDriver() = default;
    ~AnimationDriver();
    AnimationDriver(const AnimationDriver&) = delete;
    AnimationDriver& operator=(const AnimationDriver&) = delete;

    void Bind(HWND hwnd, UINT_PTR timerId = 0x7710);
    void Unbind();

    void Sync(bool anyActive);
    bool HandleMessage(UINT msg, WPARAM wp, LPARAM lp, bool& needSnap);

    void SetReducedMotionMode(ReducedMotionMode mode);
    ReducedMotionMode MotionMode() const { return motion_mode_; }
    void RefreshPreferences();

    bool AnimationsEnabled() const;
    bool IsTimerActive() const { return timer_running_; }
    UINT_PTR TimerId() const { return timer_id_; }
    float DpiScale() const { return dpi_scale_; }
    void SetDpiScale(float scale) { dpi_scale_ = (std::max)(0.5f, scale); }
    bool IsVisible() const { return visible_; }
    bool IsClosed() const { return closed_; }

private:
    void KillTimerNow();

    HWND hwnd_ = nullptr;
    UINT_PTR timer_id_ = 0x7710;
    bool timer_running_ = false;
    bool visible_ = true;
    bool closed_ = false;
    bool system_enabled_ = true;
    ReducedMotionMode motion_mode_ = ReducedMotionMode::FollowSystem;
    float dpi_scale_ = 1.0f;
};

}  // namespace wz
