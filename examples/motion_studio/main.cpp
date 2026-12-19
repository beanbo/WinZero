#include "winzero/animation.h"
#include "winzero/inspector.h"
#include "winzero/interactive_list.h"
#include "winzero/winzero.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

constexpr float kHeaderH = 68.0f;
constexpr float kPagePad = 18.0f;
constexpr UINT_PTR kAnimTimerId = 0x7710;
constexpr UINT_PTR kLiveQueueTimerId = 0x7722;

constexpr int kEditFilter = 4101;
constexpr int kEditIp = 4102;
constexpr int kEditUser = 4103;
constexpr int kEditPass = 4104;

// Synthetic 1,000,000-row source supporting insert, delete, reverse sort,
// literal substring filter, dynamic height expand/collapse, and toggle/version mutations.
class MillionSource final : public wz::InteractiveRowSource {
public:
    static constexpr size_t kBaseCount = 1000000;

    void Reset() {
        base_count_ = kBaseCount;
        inserted_.clear();
        deleted_.clear();
        toggled_.clear();
        expanded_.clear();
        versions_.clear();
        reverse_ = false;
        filter_.clear();
        filtered_ids_.clear();
        variable_heights_ = false;
        ++revision_;
    }

    uint64_t Revision() const { return revision_; }
    bool IsReversed() const { return reverse_; }
    bool IsVariable() const { return variable_heights_; }
    const std::string& Filter() const { return filter_; }

    void SetVariable(bool v) {
        if (variable_heights_ != v) {
            variable_heights_ = v;
            ++revision_;
        }
    }

    void ToggleSort() {
        reverse_ = !reverse_;
        RebuildFilterIfNeeded();
        ++revision_;
    }

    void InsertAtFront() {
        uint64_t newId = next_insert_id_++;
        inserted_.insert(inserted_.begin(), newId);
        if (!filter_.empty()) RebuildFilterIfNeeded();
        ++revision_;
    }

    bool DeleteId(uint64_t id) {
        auto it = std::find(inserted_.begin(), inserted_.end(), id);
        if (it != inserted_.end()) {
            inserted_.erase(it);
        } else if (id < base_count_) {
            deleted_.insert(id);
        } else {
            return false;
        }
        if (!filter_.empty()) RebuildFilterIfNeeded();
        ++revision_;
        return true;
    }

    void ToggleRow(uint64_t id) {
        if (!toggled_.erase(id)) toggled_.insert(id);
        ++versions_[id];
        ++revision_;
    }

    void ToggleExpand(uint64_t id) {
        if (!expanded_.erase(id)) expanded_.insert(id);
        ++versions_[id];
        ++revision_;
    }

    void MutateLiveTick() {
        ++live_tick_;
        // Update a few stable records in place so rows visibly change during scrolling.
        for (uint64_t id : {uint64_t{2}, uint64_t{5}, uint64_t{9}, uint64_t{14}}) {
            ++versions_[id];
        }
        ++revision_;
    }

    void SetFilter(std::string q) {
        if (q == filter_) return;
        filter_ = std::move(q);
        RebuildFilterIfNeeded();
        ++revision_;
    }

    size_t Count() const override {
        if (!filter_.empty()) return filtered_ids_.size();
        return inserted_.size() + (base_count_ - deleted_.size());
    }

    std::optional<size_t> Find(uint64_t id) const override {
        if (!filter_.empty()) {
            auto it = std::find(filtered_ids_.begin(), filtered_ids_.end(), id);
            if (it == filtered_ids_.end()) return std::nullopt;
            size_t pos = static_cast<size_t>(it - filtered_ids_.begin());
            return reverse_ ? (filtered_ids_.size() - 1 - pos) : pos;
        }
        if (deleted_.contains(id)) return std::nullopt;
        size_t total = Count();
        size_t logical = total;
        auto it = std::find(inserted_.begin(), inserted_.end(), id);
        if (it != inserted_.end()) {
            logical = static_cast<size_t>(it - inserted_.begin());
        } else if (id < base_count_) {
            size_t removedBefore = 0;
            for (uint64_t d : deleted_) {
                if (d < id) ++removedBefore;
            }
            logical = inserted_.size() + static_cast<size_t>(id) - removedBefore;
        } else {
            return std::nullopt;
        }
        return reverse_ ? (total - 1 - logical) : logical;
    }

    wz::InteractiveRow ReadInteractive(size_t index, std::stop_token) override {
        size_t total = Count();
        if (index >= total) return {};
        size_t logical = reverse_ ? (total - 1 - index) : index;
        uint64_t id = IdAtLogical(logical);

        wz::InteractiveRow r;
        r.id = id;
        auto vit = versions_.find(id);
        r.version = (vit != versions_.end()) ? vit->second : 0;

        bool exp = expanded_.contains(id);
        if (variable_heights_) {
            if (exp) r.height = 88.0f;
            else if (id % 5 == 0) r.height = 68.0f;
            else if (id % 3 == 0) r.height = 54.0f;
            else r.height = 42.0f;
        } else {
            r.height = 44.0f;
        }

        const char* levels[] = {"INFO", "WARN", "SYNC", "READY"};
        const uint32_t colors[] = {0x38bdf8, 0xf59e0b, 0x10b981, 0xa855f7};
        const wchar_t glyphs[] = {0xE946, 0xE7BA, 0xE895, 0xE73E};
        size_t cat = static_cast<size_t>(id % 4);

        char buf[192]{};
        std::snprintf(buf, sizeof(buf), "Row #%llu  %s  [rev %llu]",
                      static_cast<unsigned long long>(id),
                      id >= kBaseCount ? "(inserted)" : "Telemetry record",
                      static_cast<unsigned long long>(r.version));
        r.title = buf;

        std::snprintf(buf, sizeof(buf), "Channel %llu · tick %llu · %s",
                      static_cast<unsigned long long>(id % 64),
                      static_cast<unsigned long long>(live_tick_),
                      exp ? "Expanded detail line with extra diagnostics" : "Click button or toggle");
        r.subtitle = buf;
        r.badge = levels[cat];
        r.badge_color = colors[cat];
        r.icon_glyph = glyphs[cat];
        r.icon_color = colors[cat];
        r.has_toggle = true;
        r.toggle_value = toggled_.contains(id);
        r.toggle_label = "Pin";
        r.has_action = true;
        r.action_enabled = true;
        r.action_label = variable_heights_ ? (exp ? "Collapse" : "Expand") : "Ping";
        r.expanded = exp;
        return r;
    }

private:
    uint64_t IdAtLogical(size_t logical) const {
        if (!filter_.empty()) return filtered_ids_[logical];
        if (logical < inserted_.size()) return inserted_[logical];
        size_t target = logical - inserted_.size();
        uint64_t id = static_cast<uint64_t>(target);
        if (!deleted_.empty()) {
            // Shift past any deleted IDs (small set in interactive usage).
            std::vector<uint64_t> sorted(deleted_.begin(), deleted_.end());
            std::sort(sorted.begin(), sorted.end());
            for (uint64_t d : sorted) {
                if (d <= id) ++id;
                else break;
            }
        }
        return id;
    }

    void RebuildFilterIfNeeded() {
        filtered_ids_.clear();
        if (filter_.empty()) return;
        // Scan a fast deterministic subset or match numeric prefix directly so UI stays instant.
        const size_t scanCap = 20000;
        for (uint64_t id : inserted_) {
            std::string key = "Row #" + std::to_string(id);
            if (key.find(filter_) != std::string::npos || std::to_string(id).find(filter_) != std::string::npos) {
                filtered_ids_.push_back(id);
            }
        }
        bool isDigits = !filter_.empty() && std::all_of(filter_.begin(), filter_.end(),
                                                        [](unsigned char ch) { return ch >= '0' && ch <= '9'; });
        if (isDigits) {
            try {
                uint64_t exact = std::stoull(filter_);
                if (exact < base_count_ && !deleted_.contains(exact)) filtered_ids_.push_back(exact);
            } catch (...) {}
            for (uint64_t i = 0; i < scanCap && filtered_ids_.size() < 2000; ++i) {
                if (deleted_.contains(i)) continue;
                std::string s = std::to_string(i);
                if (s != filter_ && s.find(filter_) != std::string::npos) filtered_ids_.push_back(i);
            }
        } else {
            for (uint64_t i = 0; i < scanCap && filtered_ids_.size() < 2000; ++i) {
                if (deleted_.contains(i)) continue;
                const char* levels[] = {"INFO", "WARN", "SYNC", "READY"};
                std::string hay = "Row #" + std::to_string(i) + " " + levels[i % 4];
                if (hay.find(filter_) != std::string::npos) filtered_ids_.push_back(i);
            }
        }
    }

    size_t base_count_ = kBaseCount;
    uint64_t next_insert_id_ = kBaseCount;
    uint64_t revision_ = 1;
    uint64_t live_tick_ = 0;
    bool reverse_ = false;
    bool variable_heights_ = false;
    std::string filter_;
    std::vector<uint64_t> inserted_;
    std::unordered_set<uint64_t> deleted_;
    std::unordered_set<uint64_t> toggled_;
    std::unordered_set<uint64_t> expanded_;
    std::unordered_map<uint64_t, uint64_t> versions_;
    std::vector<uint64_t> filtered_ids_;
};

// Test data source mirroring HPControl print queue.
class QueueSource final : public wz::InteractiveRowSource {
public:
    void SetCount(size_t n) {
        if (count_ != n) {
            count_ = n;
            ++revision_;
        }
    }
    size_t Count() const override { return count_; }
    uint64_t Revision() const { return revision_; }

    std::optional<size_t> Find(uint64_t id) const override {
        if (id >= 1 && id <= count_) return static_cast<size_t>(id - 1);
        return std::nullopt;
    }

    void AdvanceTick() {
        ++tick_;
        ++revision_;
    }

    void TogglePause(uint64_t id) {
        if (!paused_.erase(id)) paused_.insert(id);
        ++revision_;
    }

    wz::InteractiveRow ReadInteractive(size_t index, std::stop_token) override {
        uint64_t id = static_cast<uint64_t>(index + 1);
        bool isPaused = paused_.contains(id);
        uint32_t pct = static_cast<uint32_t>((id * 17 + tick_ * 9) % 101);
        wz::InteractiveRow r;
        r.id = id;
        r.version = isPaused ? 1 : tick_;
        r.height = 42.0f;
        char buf[160]{};
        std::snprintf(buf, sizeof(buf), "Print job #%llu  (A4 · 600 dpi)", static_cast<unsigned long long>(id));
        r.title = buf;
        std::snprintf(buf, sizeof(buf), "User_%llu · %s · %u%% · %u KB",
                      static_cast<unsigned long long>(id % 12),
                      isPaused ? "Paused" : "Printing",
                      pct, static_cast<unsigned>(4096 + (id % 9) * 1024));
        r.subtitle = buf;
        r.badge = isPaused ? "PAUSED" : "ACTIVE";
        r.badge_color = isPaused ? 0xf59e0b : 0x10b981;
        r.has_action = true;
        r.action_enabled = true;
        r.action_label = isPaused ? "Resume" : "Pause";
        return r;
    }

private:
    size_t count_ = 64;
    uint64_t revision_ = 1;
    uint64_t tick_ = 0;
    std::unordered_set<uint64_t> paused_;
};

class StudioApp final : public wz::AppWindow {
protected:
    void OnAfterFirstFrame() override {
        anim_.Bind(Handle(), kAnimTimerId);
        inspector_.Attach(*this, {VK_F12, true, start_inspector_, 240, {}});

        filter_edit_ = Edits().CreateEdit(kEditFilter, false, false, false, L"Filter ID or INFO/WARN...");
        ip_edit_ = Edits().CreateEdit(kEditIp, false, false, false, L"Printer IP");
        user_edit_ = Edits().CreateEdit(kEditUser, false, false, false, L"EWS User");
        pass_edit_ = Edits().CreateEdit(kEditPass, true, false, false, L"Password");
        Edits().SetUtf8(ip_edit_, "192.0.2.1");
        Edits().SetUtf8(user_edit_, "TestUser");
        Edits().SetUtf8(pass_edit_, "demo-secret");
        Edits().SetVisible(filter_edit_, false);
        Edits().SetVisible(ip_edit_, false);
        Edits().SetVisible(user_edit_, false);
        Edits().SetVisible(pass_edit_, false);

        tabs_.Initialize(active_tab_, TabX(active_tab_), TabW());
        anim_number_.Snap(25.0f);
        anim_pos_.Snap({24.0f, 16.0f});
        anim_color_.Snap({0x38bdf8, 1.0f});
        anim_opacity_.Snap(1.0f);

        million_list_.SetActionCallback([this](const wz::ListActionEvent& ev) {
            last_action_ = "id=" + std::to_string(ev.id) + " kind=" + std::to_string((int)ev.kind);
            if (ev.kind == wz::ListActionKind::Toggle) {
                million_src_.ToggleRow(ev.id);
                SyncMillion();
                Invalidate();
            } else if (ev.kind == wz::ListActionKind::Button) {
                if (million_src_.IsVariable()) million_src_.ToggleExpand(ev.id);
                else million_src_.ToggleRow(ev.id);
                SyncMillion();
                Invalidate();
            }
        });

        queue_list_.SetActionCallback([this](const wz::ListActionEvent& ev) {
            if (ev.kind == wz::ListActionKind::Button) {
                queue_src_.TogglePause(ev.id);
                queue_list_.Sync(queue_src_, queue_src_.Revision(), 220.0f);
                Invalidate();
            }
        });

        SyncMillion();
        queue_list_.Sync(queue_src_, queue_src_.Revision(), 220.0f);
        if (!trace_out_.empty()) {
            SetTimer(Handle(), 0x7733, 250, nullptr);
        }
        MarkReady();
        Invalidate();
    }

    void OnPaint(wz::Canvas& c, wz::UiContext& ui) override {
        wz::ScopedLayoutTimer layoutTimer(&inspector_);
        const auto& t = ui.GetTheme();
        const float w = c.WidthDip();
        const float h = c.HeightDip();

        // Hide native edits first; the active tab places only visible ones.
        bool showFilter = false, showHpEdits = false;

        // Top fixed header
        c.FillRect(0, 0, w, kHeaderH, t.surface);
        c.FillRect(0, kHeaderH - 1.0f, w, kHeaderH, t.border);
        c.DrawTextUtf8("WinZero Studio", 18.0f, 12.0f, 180.0f, 24.0f, 16.0f, t.text, true);
        c.DrawTextUtf8("v1.3 Demo", 18.0f, 36.0f, 180.0f, 18.0f, 11.0f, t.muted);

        const char* tabLabels[] = {"Анимации", "1 000 000 строк", "Стенд HPControl"};
        for (int i = 0; i < 3; ++i) {
            float tx = TabX(i);
            ui.TabButton(c, "main_tab_" + std::to_string(i), tabLabels[i],
                         tx, 16.0f, TabW(), 34.0f, active_tab_ == i, [this, i] { SwitchTab(i); });
        }
        // Smooth tab underline indicator
        const float indX = tabs_.IndicatorX();
        const float indW = tabs_.IndicatorW();
        if (indW > 1.0f) {
            c.FillRoundRect(indX + 8.0f, 52.0f, indX + indW - 8.0f, 55.0f, 1.5f, t.accent);
        }

        ui.Button(c, "hdr_theme", t.is_dark ? "Светлая" : "Тёмная",
                  w - 208.0f, 17.0f, 88.0f, 32.0f,
                  [this] { SetTheme(GetTheme().is_dark ? wz::Theme::Light() : wz::Theme::Dark()); });
        ui.Button(c, "hdr_insp", inspector_.IsEnabled() ? "F12: ВКЛ" : "F12: ИНСП",
                  w - 110.0f, 17.0f, 94.0f, 32.0f,
                  [this] { inspector_.Toggle(); },
                  inspector_.IsEnabled() ? wz::ButtonStyle::Primary : wz::ButtonStyle::Secondary);

        // Tab content clipped below fixed header
        c.PushClip(0.0f, kHeaderH, w, h);
        const float shiftX = tabs_.ContentOffsetX();
        if (active_tab_ == 0) {
            PaintAnimationsTab(c, ui, kPagePad + shiftX, kHeaderH + kPagePad, w - kPagePad * 2.0f, h - kHeaderH - kPagePad * 2.0f);
        } else if (active_tab_ == 1) {
            showFilter = true;
            PaintMillionTab(c, ui, kPagePad + shiftX, kHeaderH + kPagePad, w - kPagePad * 2.0f, h - kHeaderH - kPagePad * 2.0f);
        } else {
            showHpEdits = true;
            PaintHpStandTab(c, ui, kPagePad + shiftX, kHeaderH + kPagePad, w - kPagePad * 2.0f, h - kHeaderH - kPagePad * 2.0f);
        }
        c.PopClip();

        if (filter_edit_ && !showFilter) Edits().SetVisible(filter_edit_, false);
        if (ip_edit_ && !showHpEdits) {
            Edits().SetVisible(ip_edit_, false);
            Edits().SetVisible(user_edit_, false);
            Edits().SetVisible(pass_edit_, false);
        }
        if (active_tab_ == 1) {
            const auto& st = million_list_.Stats();
            inspector_.ReportListMetrics(st.visible_rows, st.cache_hits, st.cache_misses);
        } else if (active_tab_ == 2) {
            const auto& st = queue_list_.Stats();
            inspector_.ReportListMetrics(st.visible_rows, st.cache_hits, st.cache_misses);
        }
        // Keep header on top if scrolled
        anim_.Sync(AnyAnimating());
    }

    void OnTimer(UINT_PTR id) override {
        if (id == kAnimTimerId) {
            const double now = wz::MonotonicSec();
            const float dpi = DpiScale();
            bool changed = false;
            changed |= anim_number_.Step(now, dpi);
            changed |= anim_pos_.Step(now, dpi);
            changed |= anim_color_.Step(now, dpi);
            changed |= anim_opacity_.Step(now, dpi);
            changed |= tabs_.Step(now, dpi);
            changed |= anim_scroll_.Step(now, dpi);
            changed |= hp_scroll_.Step(now, dpi);
            changed |= million_list_.StepAnimation(now, dpi);
            changed |= queue_list_.StepAnimation(now, dpi);
            if (active_tab_ == 1 && million_list_.IsAnimating()) SyncMillion();
            if (active_tab_ == 2 && queue_list_.IsAnimating()) queue_list_.Sync(queue_src_, queue_src_.Revision(), 220.0f);
            anim_.Sync(AnyAnimating());
            if (changed) Invalidate();
            return;
        }
        if (id == kLiveQueueTimerId) {
            if (live_updates_) {
                if (active_tab_ == 1) {
                    million_src_.MutateLiveTick();
                    SyncMillion();
                } else if (active_tab_ == 2) {
                    queue_src_.AdvanceTick();
                    queue_list_.Sync(queue_src_, queue_src_.Revision(), 220.0f);
                }
                Invalidate();
            }
            return;
        }
        if (id == 0x7733) {
            KillTimer(Handle(), 0x7733);
            inspector_.ExportTrace(trace_out_);
        }
    }

    void OnCommand(UINT cmdId) override {
        if (cmdId == kEditFilter && filter_edit_) {
            std::string q = Edits().GetUtf8(filter_edit_);
            if (q != million_src_.Filter()) {
                million_src_.SetFilter(q);
                SyncMillion();
                Invalidate();
            }
        }
    }

    void OnKeyDown(UINT vk) override {
        const double now = wz::MonotonicSec();
        const bool reduced = !anim_.AnimationsEnabled();
        if (active_tab_ == 1 && million_list_.HandleKey(vk, GetKeyState(VK_SHIFT) < 0, now, reduced)) {
            SyncMillion();
            Invalidate();
            return;
        }
        if (active_tab_ == 2 && queue_list_.HandleKey(vk, GetKeyState(VK_SHIFT) < 0, now, reduced)) {
            queue_list_.Sync(queue_src_, queue_src_.Revision(), 220.0f);
            Invalidate();
            return;
        }
    }

    void OnResize(float, float) override {
        tabs_.OnResize(TabX(active_tab_), TabW());
        SyncMillion();
    }

    bool OnCustomMessage(UINT msg, WPARAM wp, LPARAM lp, LRESULT& out) override {
        bool needSnap = false;
        anim_.HandleMessage(msg, wp, lp, needSnap);
        if (needSnap) {
            SnapAll();
        }
        if (msg == WM_MOUSEWHEEL) {
            int delta = static_cast<short>(HIWORD(wp));
            const double now = wz::MonotonicSec();
            const bool reduced = !anim_.AnimationsEnabled();
            if (active_tab_ == 0) {
                anim_scroll_.SetLimits(400.0);
                if (anim_scroll_.OnWheel(delta, GetCanvas().HeightDip() - kHeaderH, now, reduced)) {
                    anim_.Sync(AnyAnimating());
                    Invalidate();
                }
            } else if (active_tab_ == 1) {
                if (million_list_.HandleWheel(delta, now, reduced)) {
                    SyncMillion();
                    anim_.Sync(AnyAnimating());
                    Invalidate();
                }
            } else {
                // If pointer is inside queue list, scroll queue; otherwise scroll outer HPControl page.
                POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
                ScreenToClient(Handle(), &pt);
                float yDip = static_cast<float>(pt.y) / DpiScale();
                if (hp_view_ == 1 && yDip >= kHeaderH + 96.0f && yDip <= kHeaderH + 340.0f) {
                    if (queue_list_.HandleWheel(delta, now, reduced)) {
                        queue_list_.Sync(queue_src_, queue_src_.Revision(), 220.0f);
                        anim_.Sync(AnyAnimating());
                        Invalidate();
                    }
                } else {
                    hp_scroll_.SetLimits(560.0);
                    if (hp_scroll_.OnWheel(delta, GetCanvas().HeightDip() - kHeaderH, now, reduced)) {
                        anim_.Sync(AnyAnimating());
                        Invalidate();
                    }
                }
            }
            out = 0;
            return true;
        }
        if (msg == WM_CAPTURECHANGED || msg == WM_CANCELMODE ||
            msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_MOUSEMOVE) {
            float x = static_cast<short>(LOWORD(lp)) / DpiScale();
            float y = static_cast<short>(HIWORD(lp)) / DpiScale();
            if (active_tab_ == 1 && million_list_.HandlePointer(Handle(), msg, x, y)) {
                SyncMillion();
                Invalidate();
                out = 0;
                return true;
            }
            if (active_tab_ == 2 && hp_view_ == 1 && queue_list_.HandlePointer(Handle(), msg, x, y)) {
                queue_list_.Sync(queue_src_, queue_src_.Revision(), 220.0f);
                Invalidate();
                out = 0;
                return true;
            }
        }
        if (msg == WM_COMMAND && HIWORD(wp) == EN_CHANGE && LOWORD(wp) == kEditFilter) {
            OnCommand(kEditFilter);
            out = 0;
            return true;
        }
        return false;
    }

    void OnDestroy() override {
        if (Handle()) KillTimer(Handle(), kLiveQueueTimerId);
        inspector_.Detach();
        anim_.Unbind();
    }

public:
    void ConfigureCli(int tab, bool insp, std::wstring traceOut) {
        active_tab_ = std::clamp(tab, 0, 2);
        start_inspector_ = insp;
        trace_out_ = std::move(traceOut);
    }

private:
    float TabW() const { return 148.0f; }
    float TabX(int idx) const { return 176.0f + static_cast<float>(idx) * 156.0f; }

    bool AnyAnimating() const {
        return anim_number_.IsActive() || anim_pos_.IsActive() ||
               anim_color_.IsActive() || anim_opacity_.IsActive() ||
               tabs_.IsActive() || anim_scroll_.IsActive() || hp_scroll_.IsActive() ||
               million_list_.IsAnimating() || queue_list_.IsAnimating();
    }

    void SnapAll() {
        anim_number_.Snap(anim_number_.Target());
        anim_pos_.Snap(anim_pos_.Target());
        anim_color_.Snap(anim_color_.Target());
        anim_opacity_.Snap(anim_opacity_.Target());
        tabs_.SnapToEnd();
        anim_scroll_.SnapToTarget();
        hp_scroll_.SnapToTarget();
        million_list_.StepAnimation(wz::MonotonicSec() + 10.0, DpiScale());
        queue_list_.StepAnimation(wz::MonotonicSec() + 10.0, DpiScale());
    }

    void SwitchTab(int tab) {
        const double now = wz::MonotonicSec();
        active_tab_ = tab;
        tabs_.Select(tab, TabX(tab), TabW(), now, !anim_.AnimationsEnabled(), 0.22);
        anim_.Sync(AnyAnimating());
        Invalidate();
    }

    void SyncMillion() {
        float vpH = (std::max)(120.0f, GetCanvas().HeightDip() - kHeaderH - 134.0f);
        million_list_.Sync(million_src_, million_src_.Revision(), vpH);
    }

    void PaintAnimationsTab(wz::Canvas& c, wz::UiContext& ui, float x, float y, float w, float /*h*/) {
        const auto& t = ui.GetTheme();
        const float scrollY = static_cast<float>(anim_scroll_.Position());
        y -= scrollY;

        ui.Card(c, x, y, w, 170.0f);
        c.DrawTextUtf8("Интерактивная сцена: число, позиция, цвет и прозрачность", x + 16.0f, y + 12.0f, w - 32.0f, 22.0f, 14.0f, t.text, true);

        const float trackX = x + 16.0f;
        const float trackY = y + 44.0f;
        const float trackW = w - 32.0f;
        c.FillRoundRect(trackX, trackY, trackX + trackW, trackY + 72.0f, 8.0f, t.surface2);

        const wz::Vec2 p = anim_pos_.Value();
        const float cardX = trackX + std::clamp(p.x, 0.0f, (std::max)(10.0f, trackW - 150.0f));
        const float cardY = trackY + 12.0f;
        const wz::ColorRgba col = anim_color_.Value();
        c.FillRoundRect(cardX, cardY, cardX + 136.0f, cardY + 48.0f, 8.0f, col.rgb, col.alpha);
        char numBuf[32]{};
        std::snprintf(numBuf, sizeof(numBuf), "%.1f%%", anim_number_.Value());
        c.DrawTextUtf8(numBuf, cardX, cardY + 14.0f, 136.0f, 22.0f, 15.0f, 0x0b0e14, true, wz::Canvas::Align::Center);

        ui.ProgressBar(c, trackX, y + 130.0f, trackW, 10.0f, anim_number_.Value() / 100.0f, col.rgb);

        char status[160]{};
        std::snprintf(status, sizeof(status),
                      "Таймер: %s | Reduced Motion: %s | Scroll: %.1f DIP (%s)",
                      anim_.IsTimerActive() ? "АКТИВЕН" : "ПОКОЙ (0 таймеров)",
                      anim_.AnimationsEnabled() ? "нет" : "ДА",
                      anim_scroll_.Position(),
                      anim_scroll_.LastInputWasPrecise() ? "тачпад напрямую" : "колесо сглажено");
        c.DrawTextUtf8(status, trackX, y + 146.0f, trackW, 18.0f, 11.5f, t.text2);

        y += 184.0f;
        ui.Card(c, x, y, w, 128.0f);
        c.DrawTextUtf8("Управление (смена цели без скачка, разворот, отмена, серия кликов)", x + 16.0f, y + 12.0f, w - 32.0f, 22.0f, 13.5f, t.text, true);

        float bx = x + 16.0f;
        float by = y + 44.0f;
        ui.Button(c, "anim_retarget", "Сменить цель", bx, by, 126.0f, 32.0f, [this] {
            anim_phase_ = (anim_phase_ + 1) % 3;
            const double now = wz::MonotonicSec();
            const bool rm = !anim_.AnimationsEnabled();
            const float targets[] = {25.0f, 92.0f, 58.0f};
            const float maxX = (std::max)(120.0f, GetCanvas().WidthDip() - 220.0f);
            const wz::Vec2 posTargets[] = {{24.0f, 16.0f}, {maxX, 16.0f}, {maxX * 0.45f, 16.0f}};
            const wz::ColorRgba colTargets[] = {{0x38bdf8, 1.0f}, {0x10b981, 0.85f}, {0xf59e0b, 0.55f}};
            anim_number_.SetTarget(targets[anim_phase_], 0.45, wz::Ease::OutCubic, now, rm);
            anim_pos_.SetTarget(posTargets[anim_phase_], 0.45, wz::Ease::OutCubic, now, rm);
            anim_color_.SetTarget(colTargets[anim_phase_], 0.45, wz::Ease::InOutCubic, now, rm);
            anim_opacity_.SetTarget(colTargets[anim_phase_].alpha, 0.45, wz::Ease::OutQuad, now, rm);
            anim_.Sync(AnyAnimating());
            Invalidate();
        }, wz::ButtonStyle::Primary);
        bx += 136.0f;

        ui.Button(c, "anim_reverse", "Развернуть", bx, by, 112.0f, 32.0f, [this] {
            const double now = wz::MonotonicSec();
            const bool rm = !anim_.AnimationsEnabled();
            anim_number_.Reverse(now, -1.0, rm);
            anim_pos_.Reverse(now, -1.0, rm);
            anim_color_.Reverse(now, -1.0, rm);
            anim_.Sync(AnyAnimating());
            Invalidate();
        });
        bx += 122.0f;

        ui.Button(c, "anim_cancel", "Отменить", bx, by, 102.0f, 32.0f, [this] {
            const double now = wz::MonotonicSec();
            anim_number_.Cancel(now);
            anim_pos_.Cancel(now);
            anim_color_.Cancel(now);
            anim_.Sync(AnyAnimating());
            Invalidate();
        });
        bx += 112.0f;

        ui.Button(c, "anim_burst", "Серия 5 кликов", bx, by, 128.0f, 32.0f, [this] {
            const double now = wz::MonotonicSec();
            const bool rm = !anim_.AnimationsEnabled();
            for (int k = 0; k < 5; ++k) {
                float target = (k % 2 == 0) ? 95.0f : 12.0f;
                anim_number_.SetTarget(target, 0.35, wz::Ease::OutCubic, now + k * 0.02, rm);
                float maxX = (std::max)(120.0f, GetCanvas().WidthDip() - 220.0f);
                anim_pos_.SetTarget({(k % 2 == 0) ? maxX : 16.0f, 16.0f}, 0.35, wz::Ease::OutCubic, now + k * 0.02, rm);
            }
            anim_.Sync(AnyAnimating());
            Invalidate();
        });
        bx += 138.0f;

        ui.Toggle(c, "anim_rm", "Откл. анимации", bx, by + 2.0f, 168.0f,
                  anim_.MotionMode() == wz::ReducedMotionMode::ForceDisabled, [this] {
                      if (anim_.MotionMode() == wz::ReducedMotionMode::ForceDisabled) {
                          anim_.SetReducedMotionMode(wz::ReducedMotionMode::FollowSystem);
                      } else {
                          anim_.SetReducedMotionMode(wz::ReducedMotionMode::ForceDisabled);
                          SnapAll();
                      }
                      Invalidate();
                  });

        c.DrawTextUtf8("Покрутите колесо мыши (плавно) или тачпад (прямая дельта без повторного сглаживания).",
                       x + 16.0f, y + 92.0f, w - 32.0f, 20.0f, 12.0f, t.muted);

        // Extra vertical cards to demonstrate wheel/touchpad scroll.
        y += 142.0f;
        for (int i = 0; i < 4; ++i) {
            ui.Card(c, x, y, w, 72.0f);
            std::string title = "Карточка прокрутки #" + std::to_string(i + 1);
            c.DrawTextUtf8(title, x + 16.0f, y + 14.0f, w - 32.0f, 20.0f, 13.0f, t.text, true);
            ui.Button(c, "scroll_card_" + std::to_string(i), "Нажать", x + w - 110.0f, y + 20.0f, 92.0f, 32.0f,
                      [this, i] { ShowToast("Карточка #" + std::to_string(i + 1) + " нажата"); });
            y += 84.0f;
        }
    }

    void PaintMillionTab(wz::Canvas& c, wz::UiContext& ui, float x, float y, float w, float h) {
        const auto& t = ui.GetTheme();
        ui.Card(c, x, y, w, 86.0f);
        if (filter_edit_) {
            Edits().SetBoundsDip(filter_edit_, x + 14.0f, y + 14.0f, 210.0f, 24.0f, true);
        }
        float bx = x + 236.0f;
        ui.Button(c, "ml_var", million_src_.IsVariable() ? "Высоты: РАЗНЫЕ" : "Высоты: ФИКС",
                  bx, y + 10.0f, 128.0f, 30.0f, [this] {
                      bool next = !million_src_.IsVariable();
                      million_src_.SetVariable(next);
                      million_list_.SetHeightMode(next ? wz::HeightMode::Variable : wz::HeightMode::Fixed, 44.0f);
                      SyncMillion();
                      Invalidate();
                  });
        bx += 136.0f;
        ui.Button(c, "ml_sort", million_src_.IsReversed() ? "Сорт: Я-А" : "Сорт: А-Я",
                  bx, y + 10.0f, 96.0f, 30.0f, [this] {
                      million_src_.ToggleSort();
                      SyncMillion();
                      Invalidate();
                  });
        bx += 104.0f;
        ui.Button(c, "ml_ins", "+ Вставка", bx, y + 10.0f, 88.0f, 30.0f, [this] {
            million_src_.InsertAtFront();
            SyncMillion();
            Invalidate();
        });
        bx += 96.0f;
        ui.Button(c, "ml_del", "Удалить выбр.", bx, y + 10.0f, 108.0f, 30.0f, [this] {
            if (auto sel = million_list_.SelectedId()) {
                million_src_.DeleteId(*sel);
                SyncMillion();
                Invalidate();
            }
        });
        bx += 116.0f;
        ui.Button(c, "ml_live", live_updates_ ? "Обновл: ВКЛ" : "Обновл: ВЫКЛ",
                  bx, y + 10.0f, 108.0f, 30.0f, [this] {
                      live_updates_ = !live_updates_;
                      if (live_updates_) SetTimer(Handle(), kLiveQueueTimerId, 200, nullptr);
                      else KillTimer(Handle(), kLiveQueueTimerId);
                      Invalidate();
                  }, live_updates_ ? wz::ButtonStyle::Success : wz::ButtonStyle::Secondary);

        const auto& st = million_list_.Stats();
        const double totalCache = static_cast<double>(st.cache_hits + st.cache_misses);
        const double hitPct = totalCache > 0.0 ? (100.0 * static_cast<double>(st.cache_hits) / totalCache) : 0.0;
        char statsBuf[256]{};
        std::snprintf(statsBuf, sizeof(statsBuf),
                      "Total: %zu | Visible: %zu | Reads(win/sum): %llu/%llu | Cache: %zu (%.1f KB, %.0f%% hit) | HWNDs: %zu | Stale blocked: %llu",
                      st.total_rows, st.visible_rows,
                      static_cast<unsigned long long>(st.last_window_reads),
                      static_cast<unsigned long long>(st.source_reads),
                      st.cache_entries, static_cast<double>(st.cache_bytes) / 1024.0, hitPct,
                      wz::CountChildHwnds(Handle()),
                      static_cast<unsigned long long>(st.stale_actions_blocked));
        c.DrawTextUtf8(statsBuf, x + 14.0f, y + 54.0f, w - 28.0f, 20.0f, 11.0f, t.text2, false, wz::Canvas::Align::Left, false, true);

        const float listY = y + 98.0f;
        const float listH = (std::max)(120.0f, h - 98.0f);
        million_list_.Draw(c, ui, {x, listY, w, listH}, t);
    }

    void PaintHpStandTab(wz::Canvas& c, wz::UiContext& ui, float x, float y, float w, float /*h*/) {
        const auto& t = ui.GetTheme();
        const float scrollY = static_cast<float>(hp_scroll_.Position());
        const float top = y - scrollY;

        // Sub-view switcher mimicking HPControl settings vs long queue vs device EDITs
        ui.Button(c, "hp_v0", "Настройки (28 кнопок)", x, top, 178.0f, 32.0f, [this] {
            hp_view_ = 0; hp_scroll_.ScrollTo(0, false); Invalidate();
        }, hp_view_ == 0 ? wz::ButtonStyle::Primary : wz::ButtonStyle::Secondary);
        ui.Button(c, "hp_v1", "Очередь + обновления", x + 188.0f, top, 178.0f, 32.0f, [this] {
            hp_view_ = 1; hp_scroll_.ScrollTo(0, false); Invalidate();
        }, hp_view_ == 1 ? wz::ButtonStyle::Primary : wz::ButtonStyle::Secondary);
        ui.Button(c, "hp_v2", "Устройства (3 EDIT)", x + 376.0f, top, 168.0f, 32.0f, [this] {
            hp_view_ = 2; hp_scroll_.ScrollTo(0, false); Invalidate();
        }, hp_view_ == 2 ? wz::ButtonStyle::Primary : wz::ButtonStyle::Secondary);

        float cy = top + 46.0f;
        if (hp_view_ == 0) {
            ui.Card(c, x, cy, w, 460.0f);
            c.DrawTextUtf8("Стенд HPControl — быстрые профили и 28 элементов управления", x + 16.0f, cy + 12.0f, w - 32.0f, 22.0f, 14.0f, t.text, true);
            const char* names[] = {
                "Ч/Б", "Экономия", "Цвет HQ", "Фото", "A4", "A5", "Letter",
                "Legal", "B5", "Книжная", "Альбом", "1-стор.", "Длин.кр.", "Кор.кр.",
                "Черновик", "Обычное", "Высокое", "1 копия", "2 копии", "5 копий", "10 копий",
                "Экон.тонер", "Без пустых", "Чётче", "Чёрн.текст", "Очистка", "Калибр.", "Отчёт"
            };
            const float bw = (w - 32.0f - 30.0f) / 4.0f;
            for (int i = 0; i < 28; ++i) {
                int col = i % 4;
                int row = i / 4;
                float bx = x + 16.0f + col * (bw + 10.0f);
                float by = cy + 46.0f + row * 48.0f;
                bool active = (hp_selected_btn_ == i);
                ui.Button(c, "hp_btn_" + std::to_string(i), names[i], bx, by, bw, 36.0f,
                          [this, i] { hp_selected_btn_ = i; Invalidate(); },
                          active ? wz::ButtonStyle::Primary : wz::ButtonStyle::Secondary);
            }
            Edits().SetVisible(ip_edit_, false);
            Edits().SetVisible(user_edit_, false);
            Edits().SetVisible(pass_edit_, false);
        } else if (hp_view_ == 1) {
            ui.Card(c, x, cy, w, 310.0f);
            ui.Button(c, "hp_q64", "64 задания", x + 16.0f, cy + 12.0f, 108.0f, 28.0f, [this] {
                queue_src_.SetCount(64);
                queue_list_.Sync(queue_src_, queue_src_.Revision(), 220.0f);
                Invalidate();
            });
            ui.Button(c, "hp_q5k", "5 000 заданий", x + 132.0f, cy + 12.0f, 118.0f, 28.0f, [this] {
                queue_src_.SetCount(5000);
                queue_list_.Sync(queue_src_, queue_src_.Revision(), 220.0f);
                Invalidate();
            });
            ui.Button(c, "hp_qlive", live_updates_ ? "Живое: ВКЛ" : "Живое: ВЫКЛ", x + 258.0f, cy + 12.0f, 116.0f, 28.0f, [this] {
                live_updates_ = !live_updates_;
                if (live_updates_) SetTimer(Handle(), kLiveQueueTimerId, 250, nullptr);
                else KillTimer(Handle(), kLiveQueueTimerId);
                Invalidate();
            }, live_updates_ ? wz::ButtonStyle::Success : wz::ButtonStyle::Secondary);

            queue_list_.Draw(c, ui, {x + 16.0f, cy + 52.0f, w - 32.0f, 240.0f}, t);
            Edits().SetVisible(ip_edit_, false);
            Edits().SetVisible(user_edit_, false);
            Edits().SetVisible(pass_edit_, false);
        } else {
            ui.Card(c, x, cy, w, 340.0f);
            c.DrawTextUtf8("Нативные поля EDIT внутри прокручиваемой страницы (скрываются под шапкой)",
                           x + 16.0f, cy + 14.0f, w - 32.0f, 22.0f, 13.5f, t.text, true);
            auto place = [&](const char* lbl, HWND edit, float ey) {
                c.DrawTextUtf8(lbl, x + 16.0f, ey + 6.0f, 130.0f, 20.0f, 12.5f, t.text2);
                c.FillRoundRect(x + 150.0f, ey, x + 430.0f, ey + 34.0f, 7.0f, t.surface2);
                c.StrokeRoundRect(x + 150.0f, ey, x + 430.0f, ey + 34.0f, 7.0f, 1.0f,
                                  (edit && GetFocus() == edit) ? t.accent : t.border);
                if (edit) {
                    bool vis = (ey >= kHeaderH && ey + 34.0f <= c.HeightDip());
                    Edits().SetBoundsDip(edit, x + 160.0f, ey + 7.0f, 260.0f, 20.0f, vis);
                }
            };
            place("IP адрес:", ip_edit_, cy + 58.0f);
            place("EWS пользователь:", user_edit_, cy + 112.0f);
            place("Пароль:", pass_edit_, cy + 166.0f);
            c.DrawTextUtf8("Прокрутите страницу вверх/вниз — поля EDIT корректно скрываются при заходе под фиксированную шапку.",
                           x + 16.0f, cy + 230.0f, w - 32.0f, 36.0f, 12.0f, t.muted, false, wz::Canvas::Align::Left, true);
        }
    }

    wz::AnimationDriver anim_;
    wz::PerformanceInspector inspector_;
    wz::TabTransition tabs_;
    wz::AnimatedFloat anim_number_{25.0f};
    wz::AnimatedPos anim_pos_{{24.0f, 16.0f}};
    wz::AnimatedColor anim_color_{{0x38bdf8, 1.0f}};
    wz::AnimatedOpacity anim_opacity_{1.0f};
    wz::SmoothScroll anim_scroll_;
    wz::SmoothScroll hp_scroll_;

    MillionSource million_src_;
    wz::InteractiveList million_list_{{wz::HeightMode::Fixed, 44.0f, 4, 256, "ml", true, 12.0f}};

    QueueSource queue_src_;
    wz::InteractiveList queue_list_{{wz::HeightMode::Fixed, 42.0f, 4, 128, "hq", true, 12.0f}};

    HWND filter_edit_ = nullptr;
    HWND ip_edit_ = nullptr;
    HWND user_edit_ = nullptr;
    HWND pass_edit_ = nullptr;

    int active_tab_ = 0;
    int anim_phase_ = 0;
    int hp_view_ = 0;
    int hp_selected_btn_ = 0;
    bool live_updates_ = false;
    bool start_inspector_ = false;
    std::wstring trace_out_;
    std::string last_action_;
};

}  // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    StudioApp app;
    wz::WindowOptions opts;
    opts.title = "WinZero Studio — Animations, Virtual List & Inspector";
    opts.class_name = "WinZero.Studio";
    opts.width_dip = 1040;
    opts.height_dip = 700;
    opts.min_width_dip = 780;
    opts.min_height_dip = 520;
    opts.native_ime = true;

    int tab = 0;
    bool insp = false;
    std::wstring traceOut;
    const wchar_t* p = GetCommandLineW();
    while (p && *p) {
        while (*p == L' ' || *p == L'\t') ++p;
        if (!*p) break;
        std::wstring tok;
        bool inQuotes = false;
        while (*p && (inQuotes || (*p != L' ' && *p != L'\t'))) {
            if (*p == L'"') { inQuotes = !inQuotes; ++p; }
            else tok.push_back(*p++);
        }
        if (tok.starts_with(L"--tab=")) tab = _wtoi(tok.substr(6).c_str());
        else if (tok == L"--inspector") insp = true;
        else if (tok.starts_with(L"--trace-out=")) traceOut = tok.substr(12);
    }
    app.ConfigureCli(tab, insp, traceOut);
    return app.Run(hInst, opts);
}
