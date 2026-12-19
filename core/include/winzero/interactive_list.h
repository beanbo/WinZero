#pragma once

#include "winzero/animation.h"
#include "winzero/table.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <optional>
#include <stop_token>
#include <string>
#include <unordered_map>
#include <vector>

namespace wz {

enum class HeightMode {
    Fixed = 0,
    Variable,
};

enum class ListFocusPart {
    Row = 0,
    Toggle = 1,
    Action = 2,
};

enum class ListActionKind {
    Select = 0,
    Toggle,
    Button,
    Activate,
};

struct InteractiveRow {
    uint64_t id = 0;
    uint64_t version = 0;
    float height = 40.0f;
    std::string title;
    std::string subtitle;
    std::string badge;
    uint32_t badge_color = 0;
    wchar_t icon_glyph = 0;
    uint32_t icon_color = 0;
    bool has_toggle = false;
    bool toggle_value = false;
    std::string toggle_label;
    bool has_action = false;
    bool action_enabled = true;
    std::string action_label;
    bool expanded = false;
};

// Extends RowSource so any InteractiveRowSource works directly with VirtualTable too.
struct InteractiveRowSource : RowSource {
    virtual InteractiveRow ReadInteractive(size_t index, std::stop_token cancel) = 0;
    Row Read(size_t index, std::stop_token cancel) override;
};

// Adapts an existing RowSource for use in InteractiveList.
class RowSourceAdapter final : public InteractiveRowSource {
public:
    explicit RowSourceAdapter(RowSource& inner) : inner_(inner) {}
    size_t Count() const override { return inner_.Count(); }
    std::optional<size_t> Find(uint64_t stableId) const override { return inner_.Find(stableId); }
    InteractiveRow ReadInteractive(size_t index, std::stop_token cancel) override;
    Row Read(size_t index, std::stop_token cancel) override { return inner_.Read(index, cancel); }

private:
    RowSource& inner_;
};

struct ListActionEvent {
    uint64_t id = 0;
    uint64_t revision = 0;
    size_t index = 0;
    ListActionKind kind = ListActionKind::Select;
    bool toggle_next = false;
};

struct ListStats {
    uint64_t source_reads = 0;
    uint64_t last_window_reads = 0;
    uint64_t cache_hits = 0;
    uint64_t cache_misses = 0;
    size_t cache_entries = 0;
    size_t cache_bytes = 0;
    size_t visible_rows = 0;
    size_t materialized_rows = 0;
    size_t total_rows = 0;
    uint64_t stale_actions_blocked = 0;
    double sync_ms = 0.0;
    double draw_ms = 0.0;
};

struct InteractiveListConfig {
    HeightMode height_mode = HeightMode::Fixed;
    float default_row_height = 44.0f;
    size_t overscan = 4;
    size_t max_cache = 256;
    std::string id_prefix = "vlist";
    bool interactive_peers = true;
    float scrollbar_width = 12.0f;
};

// Counts live child HWNDs owned by parent (useful for verifying O(visible) virtualization).
size_t CountChildHwnds(HWND parent);

// Virtualized interactive list supporting 1M+ rows, fixed or variable heights,
// bounded reads and LRU cache, stable-ID selection/focus across mutations,
// stale-action protection, smooth wheel / direct touchpad scrolling, and keyboard nav.
class InteractiveList {
public:
    using ActionCallback = std::function<void(const ListActionEvent&)>;
    using ThumbnailCallback = std::function<const RgbaImage*(uint64_t)>;

    explicit InteractiveList(InteractiveListConfig config = {});

    void SetActionCallback(ActionCallback cb) { on_action_ = std::move(cb); }
    void SetHeightMode(HeightMode mode, float defaultRowHeight = 44.0f);
    HeightMode GetHeightMode() const { return config_.height_mode; }
    float DefaultRowHeight() const { return config_.default_row_height; }

    // Synchronize the visible window plus bounded overscan from source.
    // On revision change, preserves anchor, selection, and focus by stable ID.
    bool Sync(InteractiveRowSource& source, uint64_t revision, float viewportHeightDip,
              std::stop_token cancel = {});

    // Updates a single row's measured height in Variable mode.
    bool MeasureRow(size_t index, float heightDip);

    // Draws visible rows inside bounds and registers interactive hit/UIA regions.
    void Draw(Canvas& c, UiContext& ui, Rect bounds, const Theme& theme,
              const ThumbnailCallback& thumb = {});

    // Input handlers
    bool HandleWheel(int wheelDelta, double nowSec = MonotonicSec(), bool reducedMotion = false);
    bool HandlePointer(HWND hwnd, UINT msg, float xDip, float yDip);
    bool HandleKey(UINT vk, bool shift = false, double nowSec = MonotonicSec(), bool reducedMotion = false);
    bool StepAnimation(double nowSec = MonotonicSec(), float dpiScale = 1.0f);
    void CancelInteraction();

    // Navigation & selection by stable ID
    void Select(std::optional<uint64_t> id);
    void Focus(std::optional<uint64_t> id, ListFocusPart part = ListFocusPart::Row);
    bool ScrollToOffset(double yDip, bool animate = false,
                        double nowSec = MonotonicSec(), bool reducedMotion = false);
    bool ScrollToIndex(size_t index, bool animate = false,
                       double nowSec = MonotonicSec(), bool reducedMotion = false);
    bool EnsureVisible(uint64_t id, bool animate = false,
                       double nowSec = MonotonicSec(), bool reducedMotion = false);

    // Dispatch helper that blocks stale actions when revision, row version, or ID changed.
    bool DispatchAction(uint64_t id, uint64_t expectedRevision, uint64_t expectedRowVersion,
                        ListActionKind kind);

    // Queries
    double Offset() const { return scroll_.Position(); }
    double MaxOffset() const { return scroll_.MaxOffset(); }
    double TotalHeight() const;
    double RowTop(size_t index) const;
    size_t LocateOffset(double yDip) const;
    size_t FirstVisible() const { return first_visible_; }
    size_t TotalCount() const { return count_; }
    uint64_t Revision() const { return revision_; }
    std::optional<uint64_t> SelectedId() const { return selected_id_; }
    std::optional<uint64_t> FocusedId() const { return focused_id_; }
    ListFocusPart FocusPart() const { return focus_part_; }
    bool IsAnimating() const { return scroll_.IsActive(); }
    bool IsDraggingScrollbar() const { return dragging_thumb_; }
    const std::vector<InteractiveRow>& MaterializedRows() const { return materialized_; }
    const InteractiveRow* FindMaterialized(uint64_t id) const;
    const ListStats& Stats() const { return stats_; }
    void ResetCounters();

    // Returns the row hit at (xDip, yDip) in parent window coordinates, or nullopt.
    std::optional<uint64_t> HitTestRow(float xDip, float yDip) const;

private:
    struct CachedText {
        uint64_t id = 0;
        uint64_t version = 0;
        std::string title_utf8;
        std::string subtitle_utf8;
        std::string badge_utf8;
        std::string toggle_utf8;
        std::string action_utf8;
        std::wstring title_w;
        std::wstring subtitle_w;
        std::wstring badge_w;
        std::wstring toggle_w;
        std::wstring action_w;
        size_t bytes = 0;
    };

    struct ScrollbarMetrics {
        float track_x = 0.0f;
        float track_y = 0.0f;
        float track_w = 0.0f;
        float track_h = 0.0f;
        float thumb_y = 0.0f;
        float thumb_h = 0.0f;
        bool active = false;
    };

    ScrollbarMetrics ComputeScrollbar() const;
    void UpdateScrollLimits(float viewportHeightDip);
    void EvictCacheIfNeeded();
    const CachedText& PrepareRow(const InteractiveRow& row);
    size_t EstimateCachedBytes(const CachedText& entry) const;
    std::optional<size_t> FindMaterializedIndex(uint64_t id) const;
    bool RowMatchesExpected(uint64_t id, uint64_t expectedRevision, uint64_t expectedVersion,
                            size_t& outIndex, InteractiveRow& outRow) const;

    InteractiveListConfig config_;
    ActionCallback on_action_;
    RowHeights heights_;
    SmoothScroll scroll_;
    InteractiveRowSource* active_source_ = nullptr;

    size_t count_ = 0;
    size_t window_start_ = 0;
    size_t first_visible_ = 0;
    size_t visible_count_ = 0;
    uint64_t revision_ = 0;
    float viewport_h_ = 400.0f;
    Rect last_bounds_{};
    float pan_x_ = 0.0f;

    std::optional<uint64_t> selected_id_;
    std::optional<uint64_t> focused_id_;
    std::optional<uint64_t> anchor_id_;
    double anchor_within_ = 0.0;
    ListFocusPart focus_part_ = ListFocusPart::Row;

    bool dragging_thumb_ = false;
    float drag_grab_offset_ = 0.0f;

    std::vector<InteractiveRow> materialized_;
    std::list<CachedText> cache_lru_;
    std::unordered_map<uint64_t, std::list<CachedText>::iterator> cache_map_;
    size_t cache_bytes_ = 0;
    ListStats stats_;
};

}  // namespace wz
