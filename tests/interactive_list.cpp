#include "winzero/interactive_list.h"
#include "winzero/winzero.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "list fail line %d: %s\n", __LINE__, #x); return 1; } } while (false)

namespace {

class SyntheticSource final : public wz::InteractiveRowSource {
public:
    size_t base_count = 1000000;
    uint64_t next_id = 1000000;
    uint64_t reads = 0;
    bool reverse = false;
    bool variable = false;
    bool filter_even = false;
    std::vector<uint64_t> inserted;
    std::unordered_set<uint64_t> deleted;
    std::unordered_set<uint64_t> toggled;
    std::unordered_map<uint64_t, uint64_t> versions;

    size_t Count() const override {
        if (filter_even) return 500;
        return inserted.size() + (base_count - deleted.size());
    }

    std::optional<size_t> Find(uint64_t id) const override {
        if (filter_even) {
            if (id < 1000 && (id % 2) == 0 && !deleted.contains(id)) {
                size_t p = static_cast<size_t>(id / 2);
                return reverse ? (Count() - 1 - p) : p;
            }
            return std::nullopt;
        }
        if (deleted.contains(id)) return std::nullopt;
        size_t total = Count();
        auto it = std::find(inserted.begin(), inserted.end(), id);
        size_t logical = total;
        if (it != inserted.end()) {
            logical = static_cast<size_t>(it - inserted.begin());
        } else if (id < base_count) {
            size_t rem = 0;
            for (uint64_t d : deleted) if (d < id) ++rem;
            logical = inserted.size() + static_cast<size_t>(id) - rem;
        } else {
            return std::nullopt;
        }
        return reverse ? (total - 1 - logical) : logical;
    }

    wz::InteractiveRow ReadInteractive(size_t index, std::stop_token) override {
        ++reads;
        size_t total = Count();
        size_t logical = reverse ? (total - 1 - index) : index;
        uint64_t id = 0;
        if (filter_even) {
            id = static_cast<uint64_t>(logical * 2);
        } else if (logical < inserted.size()) {
            id = inserted[logical];
        } else {
            id = static_cast<uint64_t>(logical - inserted.size());
            std::vector<uint64_t> sorted(deleted.begin(), deleted.end());
            std::sort(sorted.begin(), sorted.end());
            for (uint64_t d : sorted) if (d <= id) ++id;
        }
        wz::InteractiveRow r;
        r.id = id;
        auto vit = versions.find(id);
        r.version = vit != versions.end() ? vit->second : 0;
        r.height = variable ? ((id % 3 == 0) ? 72.0f : ((id % 2 == 0) ? 52.0f : 36.0f)) : 40.0f;
        r.title = "Item " + std::to_string(id);
        r.subtitle = "Sub " + std::to_string(id % 10);
        r.badge = (id % 2 == 0) ? "EVEN" : "ODD";
        r.has_toggle = true;
        r.toggle_value = toggled.contains(id);
        r.has_action = true;
        r.action_label = "Go";
        return r;
    }
};

int RunUnitTests() {
    SyntheticSource src;
    wz::InteractiveListConfig cfg;
    cfg.height_mode = wz::HeightMode::Fixed;
    cfg.default_row_height = 40.0f;
    cfg.overscan = 4;
    cfg.max_cache = 64;
    wz::InteractiveList list(cfg);

    // 1. 1M rows, bounded reads
    CHECK(list.Sync(src, 1, 400.0f));
    CHECK(list.TotalCount() == 1000000);
    CHECK(src.reads <= 20);
    CHECK(list.MaterializedRows().size() <= 20);

    // 2. Scroll to middle & End & Home
    CHECK(list.ScrollToIndex(500000, false));
    src.reads = 0;
    CHECK(list.Sync(src, 1, 400.0f));
    CHECK(src.reads <= 20);
    CHECK(list.FirstVisible() == 500000);

    // Select & focus stable ID 500003
    list.Select(500003);
    list.Focus(500003, wz::ListFocusPart::Action);

    // Insert at front -> anchor/selection/focus keep ID 500003
    src.inserted.insert(src.inserted.begin(), src.next_id++);
    CHECK(list.Sync(src, 2, 400.0f));
    CHECK(list.SelectedId() == 500003 && list.FocusedId() == 500003);
    CHECK(list.FirstVisible() == 500001);

    // Delete another row before anchor -> ID 500003 preserved
    src.deleted.insert(10);
    CHECK(list.Sync(src, 3, 400.0f));
    CHECK(list.SelectedId() == 500003);

    // Sort reverse -> anchor & selection still preserved by ID
    src.reverse = true;
    CHECK(list.Sync(src, 4, 400.0f));
    CHECK(list.SelectedId() == 500003);

    // Filter hides 500003 -> selection ID retained, action blocked while filtered out;
    // clearing filter retains ID and EnsureVisible brings it back into the materialized window.
    src.reverse = false;
    src.filter_even = true;
    CHECK(list.Sync(src, 5, 400.0f));
    CHECK(list.SelectedId() == 500003);
    CHECK(!list.DispatchAction(500003, 5, 0, wz::ListActionKind::Button));
    src.filter_even = false;
    CHECK(list.Sync(src, 6, 400.0f));
    CHECK(list.SelectedId() == 500003);
    CHECK(list.EnsureVisible(500003, false));
    CHECK(list.Sync(src, 6, 400.0f));

    // 3. Variable heights + dynamic MeasureRow
    src.variable = true;
    list.SetHeightMode(wz::HeightMode::Variable, 40.0f);
    CHECK(list.Sync(src, 7, 400.0f));
    CHECK(list.MeasureRow(500000, 96.0f));
    double rowTop = list.RowTop(500000);
    CHECK(list.LocateOffset(rowTop + 50.0) == 500000);

    // 4. Stale action protection
    int fired = 0;
    uint64_t firedId = 0;
    list.SetActionCallback([&](const wz::ListActionEvent& ev) {
        ++fired;
        firedId = ev.id;
    });
    const uint64_t staleRev = list.Revision();
    CHECK(list.DispatchAction(500003, staleRev, 0, wz::ListActionKind::Button));
    CHECK(fired == 1 && firedId == 500003);

    // Mutate row version & sync -> stale callback with old rev or old version MUST be blocked
    src.versions[500003] = 5;
    CHECK(list.Sync(src, 8, 400.0f));
    CHECK(!list.DispatchAction(500003, staleRev, 0, wz::ListActionKind::Button));
    CHECK(!list.DispatchAction(500003, 8, 0, wz::ListActionKind::Button));
    CHECK(fired == 1 && list.Stats().stale_actions_blocked == 3);

    // Current rev & version works
    CHECK(list.DispatchAction(500003, 8, 5, wz::ListActionKind::Button));
    CHECK(fired == 2);

    // 5. Keyboard navigation: Home, End, PageDown, PageUp, Up, Down
    CHECK(list.HandleKey(VK_HOME, false, 1.0, true));
    CHECK(list.Sync(src, 8, 400.0f));
    CHECK(list.FirstVisible() == 0);
    CHECK(list.HandleKey(VK_END, false, 1.0, true));
    CHECK(list.Sync(src, 8, 400.0f));
    size_t atEnd = list.FirstVisible();
    CHECK(atEnd > 999900);
    CHECK(list.HandleKey(VK_PRIOR, false, 1.0, true));
    CHECK(list.Sync(src, 8, 400.0f));
    size_t afterPgUp = list.FirstVisible();
    CHECK(afterPgUp < atEnd);
    CHECK(list.HandleKey(VK_PRIOR, false, 1.0, true));
    CHECK(list.Sync(src, 8, 400.0f));
    CHECK(list.FirstVisible() < afterPgUp);
    afterPgUp = list.FirstVisible();
    CHECK(list.HandleKey(VK_NEXT, false, 1.0, true));
    CHECK(list.Sync(src, 8, 400.0f));
    CHECK(list.FirstVisible() >= afterPgUp);
    CHECK(list.HandleKey(VK_HOME, false, 1.0, true));
    CHECK(list.Sync(src, 8, 400.0f));
    CHECK(list.HandleKey(VK_DOWN, false, 1.0, true));
    CHECK(list.HandleKey(VK_UP, false, 1.0, true));

    // 6. Scroll wheel vs precise touchpad
    CHECK(list.HandleWheel(-WHEEL_DELTA, 2.0, false));
    CHECK(list.IsAnimating());
    CHECK(list.HandleWheel(-24, 2.01, false));
    CHECK(!list.IsAnimating());

    // 7. RowSourceAdapter interoperability
    struct SimpleSrc final : wz::RowSource {
        size_t Count() const override { return 5; }
        std::optional<size_t> Find(uint64_t id) const override { return id < 5 ? std::optional((size_t)id) : std::nullopt; }
        wz::Row Read(size_t i, std::stop_token) override { return {i, 30.0f, "T" + std::to_string(i) + "\tS" + std::to_string(i)}; }
    } simple;
    wz::RowSourceAdapter adapter(simple);
    wz::InteractiveList adapted;
    CHECK(adapted.Sync(adapter, 1, 200.0f) && adapted.TotalCount() == 5);

    // 8. Offscreen render & hit-test at 100%, 125%, 150%, 200% DPI for Light & Dark themes
    wz::Canvas offscreen;
    CHECK(offscreen.Init());
    for (float dpi : {1.0f, 1.25f, 1.5f, 2.0f}) {
        int pw = static_cast<int>(std::lround(640.0f * dpi));
        int ph = static_cast<int>(std::lround(320.0f * dpi));
        CHECK(offscreen.Resize(pw, ph, dpi));
        for (bool dark : {true, false}) {
            wz::Theme theme = dark ? wz::Theme::Dark() : wz::Theme::Light();
            wz::UiContext ui(theme);
            offscreen.Begin();
            ui.BeginFrame(offscreen.WidthDip(), offscreen.HeightDip());
            offscreen.Clear(theme.bg);
            adapted.Draw(offscreen, ui, {16.0f, 16.0f, 608.0f, 288.0f}, theme);
            offscreen.End();
            CHECK(offscreen.ContentPixels() > 0);
            auto hit = adapted.HitTestRow(80.0f, 30.0f);
            CHECK(hit.has_value() && *hit == 0);
            auto hitSecond = adapted.HitTestRow(80.0f, 68.0f);
            CHECK(hitSecond.has_value() && *hitSecond == 1);
            CHECK(ui.HandleClick(80.0f, 68.0f));
            CHECK(adapted.SelectedId() == 1);
        }
    }

    std::printf("interactive list unit ok: reads=%llu blocked=%llu dpi=100/125/150/200\n",
                static_cast<unsigned long long>(list.Stats().source_reads),
                static_cast<unsigned long long>(list.Stats().stale_actions_blocked));
    return 0;
}

class ListWindowTest final : public wz::AppWindow {
    SyntheticSource src_;
    wz::InteractiveList list_{{wz::HeightMode::Fixed, 44.0f, 4, 64, "tl", true, 12.0f}};
    wz::Canvas shot_;
    int stale_ = 0;
    size_t max_hwnds_ = 0;
    bool ran_ = false;
public:
    bool passed = false;

protected:
    void OnAfterFirstFrame() override {
        shot_.Init();
        list_.Sync(src_, 1, 360.0f);
        SetTimer(Handle(), 601, 40, nullptr);
    }

    void OnPaint(wz::Canvas& c, wz::UiContext& ui) override {
        list_.Draw(c, ui, {12.0f, 12.0f, c.WidthDip() - 24.0f, c.HeightDip() - 24.0f}, ui.GetTheme());
    }

    void SampleSurface() {
        auto& c = GetCanvas();
        if (shot_.WidthPx() != c.WidthPx() || shot_.HeightPx() != c.HeightPx()) {
            shot_.Resize(c.WidthPx(), c.HeightPx(), DpiScale());
        }
        HDC dc = GetDCEx(Handle(), nullptr, DCX_CACHE);
        if (!dc || !BitBlt(shot_.MemoryDc(), 0, 0, c.WidthPx(), c.HeightPx(), dc, 0, 0, SRCCOPY)) {
            if (dc) ReleaseDC(Handle(), dc);
            ++stale_;
            return;
        }
        ReleaseDC(Handle(), dc);
        GdiFlush();
        for (int y = 0; y < c.HeightPx(); y += 8) {
            const auto* a = c.Scanline(y);
            const auto* b = shot_.Scanline(y);
            for (int x = 0; x < c.WidthPx(); x += 8) {
                if ((a[x] ^ b[x]) & 0xffffffu) ++stale_;
            }
        }
        max_hwnds_ = (std::max)(max_hwnds_, wz::CountChildHwnds(Handle()));
        RedrawWindow(Handle(), nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
    }

    void OnTimer(UINT_PTR id) override {
        if (id != 601 || ran_) return;
        ran_ = true;
        KillTimer(Handle(), 601);

        // Light + dark theme & scroll + live update + reverse scroll + capture loss
        for (bool dark : {true, false}) {
            SetTheme(dark ? wz::Theme::Dark() : wz::Theme::Light());
            for (int step = 0; step < 8; ++step) {
                list_.ScrollToIndex(static_cast<size_t>(step * 50000), false);
                src_.versions[static_cast<uint64_t>(step * 50000)]++;
                list_.Sync(src_, static_cast<uint64_t>(step + 2), GetCanvas().HeightDip() - 24.0f);
                Invalidate();
                UpdateWindow(Handle());
                SampleSurface();
            }
        }
        // Simulate scrollbar drag + capture loss
        list_.HandlePointer(Handle(), WM_CAPTURECHANGED, 0, 0);
        // Bounded cache & HWND count check
        const auto& st = list_.Stats();
        passed = (stale_ == 0) && (max_hwnds_ < 80) && (st.cache_entries <= 64) && (st.materialized_rows <= 32);
        std::printf("list gui: max_hwnds=%zu cache=%zu/%zuB hits=%llu misses=%llu stale_px=%d\n",
                    max_hwnds_, st.cache_entries, st.cache_bytes,
                    static_cast<unsigned long long>(st.cache_hits),
                    static_cast<unsigned long long>(st.cache_misses), stale_);
        RequestQuit();
    }
};

int RunWindowTests() {
    ListWindowTest app;
    wz::WindowOptions opts;
    opts.title = "WinZero List GUI Test";
    opts.class_name = "WinZero.ListTest";
    opts.width_dip = 680;
    opts.height_dip = 400;
    return (app.Run(GetModuleHandleW(nullptr), opts) || !app.passed) ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--window") == 0) {
        return RunWindowTests();
    }
    return RunUnitTests();
}
