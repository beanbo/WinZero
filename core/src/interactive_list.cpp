#include "winzero/interactive_list.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace wz {

namespace {

BOOL CALLBACK EnumChildCountProc(HWND /*hwnd*/, LPARAM lp) {
    auto* count = reinterpret_cast<size_t*>(lp);
    ++(*count);
    return TRUE;
}

std::string MakeRowTabLabel(const InteractiveRow& row) {
    std::string out = row.title;
    if (!row.subtitle.empty()) {
        out.push_back('\t');
        out += row.subtitle;
    }
    if (!row.badge.empty()) {
        out.push_back('\t');
        out += row.badge;
    }
    return out;
}

}  // namespace

size_t CountChildHwnds(HWND parent) {
    if (!parent || !IsWindow(parent)) return 0;
    size_t count = 0;
    EnumChildWindows(parent, EnumChildCountProc, reinterpret_cast<LPARAM>(&count));
    return count;
}

Row InteractiveRowSource::Read(size_t index, std::stop_token cancel) {
    InteractiveRow item = ReadInteractive(index, cancel);
    return {item.id, item.height, MakeRowTabLabel(item)};
}

InteractiveRow RowSourceAdapter::ReadInteractive(size_t index, std::stop_token cancel) {
    Row r = inner_.Read(index, cancel);
    InteractiveRow item;
    item.id = r.id;
    item.version = 0;
    item.height = r.height;
    size_t tab = r.label.find('\t');
    if (tab == std::string::npos) {
        item.title = std::move(r.label);
    } else {
        item.title = r.label.substr(0, tab);
        item.subtitle = r.label.substr(tab + 1);
    }
    return item;
}

InteractiveList::InteractiveList(InteractiveListConfig config) : config_(std::move(config)) {
    if (!(config_.default_row_height > 0.0f) || !std::isfinite(config_.default_row_height)) {
        config_.default_row_height = 44.0f;
    }
    if (config_.max_cache < 16) config_.max_cache = 16;
    if (config_.id_prefix.empty()) config_.id_prefix = "vlist";
    heights_.Reset(0, config_.default_row_height);
    scroll_.SetWheelLines(SystemWheelScrollLines());
}

void InteractiveList::SetHeightMode(HeightMode mode, float defaultRowHeight) {
    if (defaultRowHeight > 0.0f && std::isfinite(defaultRowHeight)) {
        config_.default_row_height = defaultRowHeight;
    }
    config_.height_mode = mode;
    heights_.Reset(mode == HeightMode::Variable ? count_ : 0, config_.default_row_height);
    UpdateScrollLimits(viewport_h_);
}

double InteractiveList::TotalHeight() const {
    if (count_ == 0) return 0.0;
    if (config_.height_mode == HeightMode::Fixed) {
        return static_cast<double>(count_) * static_cast<double>(config_.default_row_height);
    }
    return heights_.Top(count_);
}

double InteractiveList::RowTop(size_t index) const {
    index = (std::min)(index, count_);
    if (config_.height_mode == HeightMode::Fixed) {
        return static_cast<double>(index) * static_cast<double>(config_.default_row_height);
    }
    return heights_.Top(index);
}

size_t InteractiveList::LocateOffset(double yDip) const {
    if (count_ == 0 || !(yDip > 0.0)) return 0;
    if (config_.height_mode == HeightMode::Fixed) {
        double h = static_cast<double>(config_.default_row_height);
        size_t idx = static_cast<size_t>(yDip / h);
        return (std::min)(idx, count_ - 1);
    }
    return heights_.Locate(yDip);
}

void InteractiveList::UpdateScrollLimits(float viewportHeightDip) {
    viewport_h_ = (std::max)(1.0f, viewportHeightDip);
    double total = TotalHeight();
    double maxOff = (std::max)(0.0, total - static_cast<double>(viewport_h_));
    scroll_.SetLimits(maxOff);
}

bool InteractiveList::MeasureRow(size_t index, float heightDip) {
    if (index >= count_ || !(heightDip > 0.0f) || !std::isfinite(heightDip)) return false;
    if (config_.height_mode != HeightMode::Variable) return false;
    double oldTop = RowTop(index);
    double oldHeight = RowTop(index + 1) - oldTop;
    heights_.Measure(index, heightDip);
    double delta = static_cast<double>(heightDip) - oldHeight;
    if (oldTop < scroll_.Position() && std::fabs(delta) > 1e-6) {
        // Keep viewport visually anchored when an above-the-fold row changes height.
        UpdateScrollLimits(viewport_h_);
        scroll_.ScrollTo(scroll_.Position() + delta, false, MonotonicSec(), true);
    } else {
        UpdateScrollLimits(viewport_h_);
    }
    return true;
}

size_t InteractiveList::EstimateCachedBytes(const CachedText& entry) const {
    return sizeof(CachedText) +
           entry.title_utf8.capacity() + entry.subtitle_utf8.capacity() +
           entry.badge_utf8.capacity() + entry.toggle_utf8.capacity() + entry.action_utf8.capacity() +
           (entry.title_w.capacity() + entry.subtitle_w.capacity() +
            entry.badge_w.capacity() + entry.toggle_w.capacity() + entry.action_w.capacity()) *
               sizeof(wchar_t);
}

void InteractiveList::EvictCacheIfNeeded() {
    while (cache_lru_.size() > config_.max_cache) {
        const auto& tail = cache_lru_.back();
        cache_bytes_ -= (std::min)(cache_bytes_, tail.bytes);
        cache_map_.erase(tail.id);
        cache_lru_.pop_back();
    }
    stats_.cache_entries = cache_lru_.size();
    stats_.cache_bytes = cache_bytes_;
}

const InteractiveList::CachedText& InteractiveList::PrepareRow(const InteractiveRow& row) {
    auto it = cache_map_.find(row.id);
    if (it != cache_map_.end()) {
        auto& entry = *it->second;
        if (entry.version == row.version &&
            entry.title_utf8 == row.title &&
            entry.subtitle_utf8 == row.subtitle &&
            entry.badge_utf8 == row.badge &&
            entry.toggle_utf8 == row.toggle_label &&
            entry.action_utf8 == row.action_label) {
            cache_lru_.splice(cache_lru_.begin(), cache_lru_, it->second);
            ++stats_.cache_hits;
            return entry;
        }
        cache_bytes_ -= (std::min)(cache_bytes_, entry.bytes);
        cache_lru_.erase(it->second);
        cache_map_.erase(it);
    }

    ++stats_.cache_misses;
    CachedText next;
    next.id = row.id;
    next.version = row.version;
    next.title_utf8 = row.title;
    next.subtitle_utf8 = row.subtitle;
    next.badge_utf8 = row.badge;
    next.toggle_utf8 = row.toggle_label;
    next.action_utf8 = row.action_label;
    next.title_w = Utf8ToWide(row.title);
    if (!row.subtitle.empty()) next.subtitle_w = Utf8ToWide(row.subtitle);
    if (!row.badge.empty()) next.badge_w = Utf8ToWide(row.badge);
    if (row.has_toggle && !row.toggle_label.empty()) next.toggle_w = Utf8ToWide(row.toggle_label);
    if (row.has_action && !row.action_label.empty()) next.action_w = Utf8ToWide(row.action_label);
    next.bytes = EstimateCachedBytes(next);
    cache_bytes_ += next.bytes;
    cache_lru_.push_front(std::move(next));
    cache_map_[row.id] = cache_lru_.begin();
    EvictCacheIfNeeded();
    return cache_lru_.front();
}

bool InteractiveList::Sync(InteractiveRowSource& source, uint64_t revision, float viewportHeightDip,
                           std::stop_token cancel) {
    const double t0 = MonotonicSec();
    if (cancel.stop_requested()) return false;
    viewport_h_ = (std::max)(1.0f, viewportHeightDip);
    const size_t newCount = source.Count();
    const bool revisionChanged = (revision != revision_) || (newCount != count_) || (active_source_ != &source);

    // Remember anchor position before updating revision/count so insert/delete/sort preserves view.
    std::optional<size_t> restoredAnchor;
    if (revisionChanged && anchor_id_.has_value() && newCount > 0) {
        restoredAnchor = source.Find(*anchor_id_);
    }

    if (newCount != count_ || revisionChanged) {
        if (config_.height_mode == HeightMode::Variable && (newCount != count_ || revision != revision_)) {
            heights_.Reset(newCount, config_.default_row_height);
        } else if (config_.height_mode == HeightMode::Fixed && newCount == 0) {
            heights_.Reset(0, config_.default_row_height);
        }
    }

    const size_t oldCount = count_;
    const double oldOffset = scroll_.Position();
    double targetOffset = oldOffset;
    if (newCount == 0) {
        targetOffset = 0.0;
    } else if (revisionChanged && restoredAnchor.has_value()) {
        double baseTop = (config_.height_mode == HeightMode::Fixed)
                             ? static_cast<double>(*restoredAnchor) * config_.default_row_height
                             : heights_.Top(*restoredAnchor);
        targetOffset = baseTop + anchor_within_;
    }

    // Estimate visible window using current height map.
    const auto locateIn = [&](double y, size_t n) -> size_t {
        if (n == 0 || !(y > 0.0)) return 0;
        if (config_.height_mode == HeightMode::Fixed) {
            return (std::min)(static_cast<size_t>(y / config_.default_row_height), n - 1);
        }
        return heights_.Locate(y);
    };
    const auto topIn = [&](size_t idx, size_t n) -> double {
        idx = (std::min)(idx, n);
        if (config_.height_mode == HeightMode::Fixed) {
            return static_cast<double>(idx) * config_.default_row_height;
        }
        return heights_.Top(idx);
    };

    const double estTotal = (config_.height_mode == HeightMode::Fixed)
                                ? static_cast<double>(newCount) * config_.default_row_height
                                : heights_.Top(newCount);
    const double estMax = (std::max)(0.0, estTotal - static_cast<double>(viewport_h_));
    targetOffset = std::clamp(targetOffset, 0.0, estMax);

    size_t first = locateIn(targetOffset, newCount);
    size_t visibleEnd = first;
    double covered = topIn(first, newCount) - targetOffset;
    while (visibleEnd < newCount && covered < viewport_h_ + 1.0) {
        double h = topIn(visibleEnd + 1, newCount) - topIn(visibleEnd, newCount);
        if (!(h > 0.0)) h = config_.default_row_height;
        covered += h;
        ++visibleEnd;
    }
    if (newCount > 0 && visibleEnd == first) visibleEnd = first + 1;

    const size_t readStart = first - (std::min)(config_.overscan, first);
    const size_t readEnd = (std::min)(newCount, visibleEnd + config_.overscan);

    std::vector<InteractiveRow> next;
    next.reserve(readEnd > readStart ? (readEnd - readStart) : 0);
    std::unordered_set<uint64_t> seenIds;
    seenIds.reserve(next.capacity());
    uint64_t readsThisWindow = 0;

    for (size_t i = readStart; i < readEnd; ++i) {
        if (cancel.stop_requested()) return false;
        InteractiveRow item = source.ReadInteractive(i, cancel);
        ++readsThisWindow;
        if (!(item.height > 0.0f) || !std::isfinite(item.height)) {
            if (config_.height_mode == HeightMode::Variable && revisionChanged) {
                heights_.Reset(oldCount, config_.default_row_height);
            }
            return false;
        }
        if (config_.height_mode == HeightMode::Fixed) {
            item.height = config_.default_row_height;
        }
        if (!seenIds.insert(item.id).second) {
            if (config_.height_mode == HeightMode::Variable && revisionChanged) {
                heights_.Reset(oldCount, config_.default_row_height);
            }
            return false;
        }
        next.push_back(std::move(item));
    }

    if (cancel.stop_requested() || source.Count() != newCount) {
        if (config_.height_mode == HeightMode::Variable && revisionChanged) {
            heights_.Reset(oldCount, config_.default_row_height);
        }
        return false;
    }

    active_source_ = &source;
    count_ = newCount;
    revision_ = revision;
    window_start_ = readStart;
    materialized_.swap(next);

    if (config_.height_mode == HeightMode::Variable) {
        for (size_t i = 0; i < materialized_.size(); ++i) {
            heights_.Measure(window_start_ + i, materialized_[i].height);
        }
    }

    // Recompute visible range with actual measured heights.
    UpdateScrollLimits(viewport_h_);
    if (revisionChanged && newCount > 0) {
        scroll_.ScrollTo(targetOffset, false, MonotonicSec(), true);
    }

    first_visible_ = LocateOffset(scroll_.Position());
    double y = RowTop(first_visible_) - scroll_.Position();
    size_t visCount = 0;
    while (first_visible_ + visCount < count_ && y < viewport_h_) {
        size_t idx = first_visible_ + visCount;
        float h = config_.default_row_height;
        if (idx >= window_start_ && idx < window_start_ + materialized_.size()) {
            h = materialized_[idx - window_start_].height;
        }
        y += h;
        ++visCount;
    }
    visible_count_ = visCount;

    if (count_ > 0 && first_visible_ >= window_start_ &&
        first_visible_ < window_start_ + materialized_.size()) {
        anchor_id_ = materialized_[first_visible_ - window_start_].id;
        anchor_within_ = (std::max)(0.0, scroll_.Position() - RowTop(first_visible_));
    } else if (count_ == 0) {
        anchor_id_.reset();
        anchor_within_ = 0.0;
    }

    stats_.source_reads += readsThisWindow;
    stats_.last_window_reads = readsThisWindow;
    stats_.visible_rows = visible_count_;
    stats_.materialized_rows = materialized_.size();
    stats_.total_rows = count_;
    stats_.cache_entries = cache_lru_.size();
    stats_.cache_bytes = cache_bytes_;
    stats_.sync_ms = (MonotonicSec() - t0) * 1000.0;
    return true;
}

std::optional<size_t> InteractiveList::FindMaterializedIndex(uint64_t id) const {
    for (size_t i = 0; i < materialized_.size(); ++i) {
        if (materialized_[i].id == id) return window_start_ + i;
    }
    return std::nullopt;
}

const InteractiveRow* InteractiveList::FindMaterialized(uint64_t id) const {
    for (const auto& row : materialized_) {
        if (row.id == id) return &row;
    }
    return nullptr;
}

bool InteractiveList::RowMatchesExpected(uint64_t id, uint64_t expectedRevision, uint64_t expectedVersion,
                                         size_t& outIndex, InteractiveRow& outRow) const {
    if (!active_source_ || revision_ != expectedRevision) return false;
    auto matIdx = FindMaterializedIndex(id);
    if (!matIdx) return false;
    const auto& row = materialized_[*matIdx - window_start_];
    if (row.version != expectedVersion) return false;
    auto srcIdx = active_source_->Find(id);
    if (!srcIdx || *srcIdx != *matIdx) return false;
    outIndex = *matIdx;
    outRow = row;
    return true;
}

bool InteractiveList::DispatchAction(uint64_t id, uint64_t expectedRevision, uint64_t expectedRowVersion,
                                     ListActionKind kind) {
    size_t idx = 0;
    InteractiveRow row;
    if (!RowMatchesExpected(id, expectedRevision, expectedRowVersion, idx, row)) {
        ++stats_.stale_actions_blocked;
        return false;
    }
    if (kind == ListActionKind::Button && (!row.has_action || !row.action_enabled)) {
        ++stats_.stale_actions_blocked;
        return false;
    }
    if (kind == ListActionKind::Toggle && !row.has_toggle) {
        ++stats_.stale_actions_blocked;
        return false;
    }
    selected_id_ = row.id;
    focused_id_ = row.id;
    if (kind == ListActionKind::Toggle) focus_part_ = ListFocusPart::Toggle;
    else if (kind == ListActionKind::Button) focus_part_ = ListFocusPart::Action;
    else focus_part_ = ListFocusPart::Row;

    if (on_action_) {
        ListActionEvent ev;
        ev.id = row.id;
        ev.revision = revision_;
        ev.index = idx;
        ev.kind = kind;
        ev.toggle_next = (kind == ListActionKind::Toggle) ? !row.toggle_value : row.toggle_value;
        on_action_(ev);
    }
    return true;
}

InteractiveList::ScrollbarMetrics InteractiveList::ComputeScrollbar() const {
    ScrollbarMetrics m;
    const float sbw = config_.scrollbar_width;
    m.track_x = last_bounds_.x + last_bounds_.w - sbw;
    m.track_y = last_bounds_.y + 2.0f;
    m.track_w = sbw;
    m.track_h = (std::max)(0.0f, last_bounds_.h - 4.0f);
    double maxOff = scroll_.MaxOffset();
    if (maxOff <= 0.5 || m.track_h < 24.0f) {
        m.active = false;
        return m;
    }
    m.active = true;
    double total = TotalHeight();
    m.thumb_h = static_cast<float>(std::clamp(m.track_h * (viewport_h_ / (std::max)(1.0, total)),
                                              28.0, static_cast<double>(m.track_h)));
    double frac = std::clamp(scroll_.Position() / maxOff, 0.0, 1.0);
    m.thumb_y = m.track_y + static_cast<float>((m.track_h - m.thumb_h) * frac);
    return m;
}

void InteractiveList::Draw(Canvas& c, UiContext& ui, Rect bounds, const Theme& theme,
                           const ThumbnailCallback& thumb) {
    const double t0 = MonotonicSec();
    last_bounds_ = bounds;
    if (std::fabs(bounds.h - viewport_h_) > 0.5f) {
        UpdateScrollLimits(bounds.h);
    }
    if (bounds.w <= 1.0f || bounds.h <= 1.0f) {
        stats_.draw_ms = (MonotonicSec() - t0) * 1000.0;
        return;
    }

    const ScrollbarMetrics sb = ComputeScrollbar();
    const float contentW = sb.active ? (std::max)(1.0f, bounds.w - sb.track_w - 2.0f) : bounds.w;
    const float listRight = bounds.x + contentW;

    c.PushClip(bounds.x, bounds.y, bounds.x + bounds.w, bounds.y + bounds.h);
    c.FillRect(bounds.x, bounds.y, bounds.x + bounds.w, bounds.y + bounds.h, theme.bg);

    if (count_ == 0 || materialized_.empty()) {
        c.DrawTextW(L"No rows", bounds.x + 16.0f, bounds.y + 16.0f, contentW - 32.0f, 24.0f,
                    13.0f, theme.muted);
        c.PopClip();
        stats_.visible_rows = 0;
        stats_.draw_ms = (MonotonicSec() - t0) * 1000.0;
        return;
    }

    const uint64_t drawRev = revision_;
    const double scrollPos = scroll_.Position();
    size_t drawn = 0;

    for (size_t i = 0; i < materialized_.size(); ++i) {
        const size_t rowIndex = window_start_ + i;
        const InteractiveRow& row = materialized_[i];
        const double rowTopAbs = RowTop(rowIndex);
        const float y = bounds.y + static_cast<float>(rowTopAbs - scrollPos);
        const float h = row.height;
        const float bottom = y + h;
        if (bottom <= bounds.y) continue;
        if (y >= bounds.y + bounds.h) break;
        ++drawn;

        const CachedText& cached = PrepareRow(row);
        const bool isSelected = selected_id_.has_value() && *selected_id_ == row.id;
        const bool isFocused = focused_id_.has_value() && *focused_id_ == row.id;
        const bool rowVisibleForHit = (bottom > bounds.y + 2.0f && y < bounds.y + bounds.h - 2.0f);

        const uint32_t bg = isSelected
                                ? theme.accent_bg
                                : ((rowIndex % 2) ? theme.surface : theme.bg);
        c.FillRect(bounds.x, y, listRight, bottom, bg);
        if (isSelected) {
            c.FillRect(bounds.x, y, bounds.x + 3.0f, bottom, theme.accent);
        }
        c.FillRect(bounds.x, bottom - 1.0f, listRight, bottom, theme.border);

        const float padX = 12.0f;
        float rightEdge = listRight - padX;

        // Action button on the far right
        float btnW = 0.0f;
        Rect btnRect{};
        if (row.has_action && contentW > 220.0f) {
            btnW = 76.0f;
            float btnH = (std::min)(26.0f, (std::max)(20.0f, h - 12.0f));
            btnRect = {rightEdge - btnW, y + (h - btnH) * 0.5f, btnW, btnH};
            rightEdge = btnRect.x - 10.0f;
        }

        // Toggle switch next to action button
        float togW = 0.0f;
        Rect togRect{};
        if (row.has_toggle && contentW > 180.0f) {
            togW = 42.0f;
            float togH = 28.0f;
            togRect = {rightEdge - togW, y + (h - togH) * 0.5f, togW, togH};
            rightEdge = togRect.x - 10.0f;
        }

        // Register row hit region BEFORE controls so controls take click priority in UiContext reverse search.
        const uint64_t stableId = row.id;
        const uint64_t rowVer = row.version;
        if (rowVisibleForHit && config_.interactive_peers) {
            float hitTop = (std::max)(y, bounds.y);
            float hitBot = (std::min)(bottom, bounds.y + bounds.h);
            if (hitBot > hitTop + 4.0f) {
                std::string rowId = config_.id_prefix + "_r_" + std::to_string(stableId);
                ui.AddHit(bounds.x, hitTop, rightEdge, hitBot, rowId,
                          [this, stableId, drawRev, rowVer] {
                              DispatchAction(stableId, drawRev, rowVer, ListActionKind::Select);
                          });
            }
        }

        // Icon or thumbnail
        float textX = bounds.x + padX - pan_x_;
        const float iconSize = (std::min)(24.0f, (std::max)(16.0f, h - 16.0f));
        const RgbaImage* img = thumb ? thumb(row.id) : nullptr;
        if (img && !img->Empty()) {
            c.DrawImage(*img, textX, y + (h - iconSize) * 0.5f,
                        textX + iconSize, y + (h + iconSize) * 0.5f);
            textX += iconSize + 10.0f;
        } else if (row.icon_glyph != 0) {
            uint32_t ic = row.icon_color ? row.icon_color : theme.accent;
            c.FillRoundRect(textX, y + (h - iconSize) * 0.5f,
                            textX + iconSize, y + (h + iconSize) * 0.5f, 6.0f,
                            theme.surface2);
            c.DrawIcon(row.icon_glyph, L"*", textX + iconSize * 0.5f, y + h * 0.5f, 13.0f, ic);
            textX += iconSize + 10.0f;
        }

        // Badge pill
        float badgeW = 0.0f;
        if (!cached.badge_w.empty() && rightEdge - textX > 140.0f) {
            badgeW = std::clamp(static_cast<float>(cached.badge_w.size()) * 6.8f + 16.0f, 44.0f, 110.0f);
            float bx = rightEdge - badgeW;
            float by = y + (h - 20.0f) * 0.5f;
            uint32_t bcol = row.badge_color ? row.badge_color : theme.accent;
            c.FillRoundRect(bx, by, bx + badgeW, by + 20.0f, 10.0f, theme.surface2);
            c.StrokeRoundRect(bx, by, bx + badgeW, by + 20.0f, 10.0f, 1.0f, bcol, 0.7f);
            c.DrawTextW(cached.badge_w, bx + 6.0f, by + 2.5f, badgeW - 12.0f, 16.0f, 11.0f,
                        bcol, true, Canvas::Align::Center);
            rightEdge = bx - 10.0f;
        }

        // Title and optional subtitle
        const float textW = (std::max)(1.0f, rightEdge - textX);
        if (!cached.subtitle_w.empty() && h >= 44.0f) {
            c.DrawTextW(cached.title_w, textX, y + 6.0f, textW, 20.0f, 13.0f,
                        isSelected ? theme.accent : theme.text, isSelected);
            c.DrawTextW(cached.subtitle_w, textX, y + 25.0f, textW, (std::max)(16.0f, h - 29.0f),
                        11.5f, theme.text2, false, Canvas::Align::Left, h >= 72.0f);
        } else {
            c.DrawTextW(cached.title_w, textX, y + (h - 18.0f) * 0.5f, textW, 20.0f, 13.0f,
                        isSelected ? theme.accent : theme.text, isSelected);
        }

        // Interactive Toggle (native UIA CheckBox peer via UiContext when inside viewport)
        if (row.has_toggle && togW > 0.0f) {
            std::string togId = config_.id_prefix + "_t_" + std::to_string(stableId);
            if (config_.interactive_peers && togRect.y >= bounds.y && togRect.y + togRect.h <= bounds.y + bounds.h) {
                ui.Toggle(c, togId, "", togRect.x, togRect.y, togRect.w, row.toggle_value,
                          [this, stableId, drawRev, rowVer] {
                              DispatchAction(stableId, drawRev, rowVer, ListActionKind::Toggle);
                          });
            } else {
                const float sw = 40.0f, sh = 22.0f;
                const float sx = togRect.x + togRect.w - sw;
                const float sy = togRect.y + (togRect.h - sh) * 0.5f;
                c.FillRoundRect(sx, sy, sx + sw, sy + sh, sh * 0.5f,
                                row.toggle_value ? theme.success : theme.border);
                float knobX = row.toggle_value ? (sx + sw - 11.0f) : (sx + 11.0f);
                c.FillCircle(knobX, sy + sh * 0.5f, 8.0f, 0xffffff);
            }
            if (isFocused && focus_part_ == ListFocusPart::Toggle) {
                c.StrokeRoundRect(togRect.x - 2.0f, togRect.y + 1.0f,
                                  togRect.x + togRect.w + 2.0f, togRect.y + togRect.h - 1.0f,
                                  12.0f, 1.5f, theme.accent);
            }
        }

        // Interactive Button
        if (row.has_action && btnW > 0.0f) {
            std::string actId = config_.id_prefix + "_a_" + std::to_string(stableId);
            if (config_.interactive_peers && btnRect.y >= bounds.y && btnRect.y + btnRect.h <= bounds.y + bounds.h) {
                std::function<void()> cb;
                if (row.action_enabled) {
                    cb = [this, stableId, drawRev, rowVer] {
                        DispatchAction(stableId, drawRev, rowVer, ListActionKind::Button);
                    };
                }
                ui.Button(c, actId, row.action_label.empty() ? "Action" : row.action_label,
                          btnRect.x, btnRect.y, btnRect.w, btnRect.h, std::move(cb),
                          row.action_enabled ? ButtonStyle::Secondary : ButtonStyle::Ghost);
            } else {
                c.FillRoundRect(btnRect.x, btnRect.y, btnRect.x + btnRect.w, btnRect.y + btnRect.h,
                                6.0f, theme.surface2);
                c.StrokeRoundRect(btnRect.x, btnRect.y, btnRect.x + btnRect.w, btnRect.y + btnRect.h,
                                  6.0f, 1.0f, theme.border);
                c.DrawTextW(cached.action_w.empty() ? L"Action" : cached.action_w,
                            btnRect.x + 6.0f, btnRect.y + (btnRect.h - 15.0f) * 0.5f,
                            btnRect.w - 12.0f, 18.0f, 11.5f,
                            row.action_enabled ? theme.text : theme.muted, false, Canvas::Align::Center);
            }
            if (isFocused && focus_part_ == ListFocusPart::Action) {
                c.StrokeRoundRect(btnRect.x - 2.0f, btnRect.y - 2.0f,
                                  btnRect.x + btnRect.w + 2.0f, btnRect.y + btnRect.h + 2.0f,
                                  8.0f, 1.5f, theme.accent);
            }
        }

        if (isFocused && focus_part_ == ListFocusPart::Row) {
            c.StrokeRoundRect(bounds.x + 2.0f, y + 2.0f, listRight - 2.0f, bottom - 2.0f,
                              4.0f, 1.5f, theme.accent, 0.85f);
        }
    }

    // Draw custom scrollbar on the right edge
    if (sb.active) {
        c.FillRect(sb.track_x, bounds.y, bounds.x + bounds.w, bounds.y + bounds.h, theme.surface);
        c.FillRoundRect(sb.track_x + 2.0f, sb.thumb_y, sb.track_x + sb.track_w - 2.0f,
                        sb.thumb_y + sb.thumb_h, 4.0f,
                        dragging_thumb_ ? theme.accent : theme.muted,
                        dragging_thumb_ ? 0.95f : 0.65f);
    }

    c.PopClip();
    stats_.visible_rows = drawn;
    stats_.draw_ms = (MonotonicSec() - t0) * 1000.0;
}

bool InteractiveList::HandleWheel(int wheelDelta, double nowSec, bool reducedMotion) {
    return scroll_.OnWheel(wheelDelta, viewport_h_, nowSec, reducedMotion);
}

bool InteractiveList::HandlePointer(HWND hwnd, UINT msg, float xDip, float yDip) {
    if (msg == WM_CAPTURECHANGED || msg == WM_CANCELMODE) {
        if (dragging_thumb_) {
            dragging_thumb_ = false;
            return true;
        }
        return false;
    }
    const ScrollbarMetrics sb = ComputeScrollbar();
    if (msg == WM_LBUTTONDOWN && sb.active &&
        xDip >= sb.track_x && xDip <= sb.track_x + sb.track_w &&
        yDip >= last_bounds_.y && yDip <= last_bounds_.y + last_bounds_.h) {
        scroll_.Cancel();
        if (yDip >= sb.thumb_y && yDip <= sb.thumb_y + sb.thumb_h) {
            dragging_thumb_ = true;
            drag_grab_offset_ = yDip - sb.thumb_y;
            if (hwnd) SetCapture(hwnd);
        } else {
            // Page jump on track click
            double dir = (yDip < sb.thumb_y) ? -1.0 : 1.0;
            scroll_.ScrollTo(scroll_.Position() + dir * (std::max)(24.0, viewport_h_ - 32.0),
                             false, MonotonicSec(), true);
        }
        return true;
    }
    if (!dragging_thumb_) return false;
    if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONUP) {
        const float travel = (std::max)(1.0f, sb.track_h - sb.thumb_h);
        const double frac = std::clamp(static_cast<double>(yDip - sb.track_y - drag_grab_offset_) /
                                           static_cast<double>(travel),
                                       0.0, 1.0);
        scroll_.ScrollTo(frac * scroll_.MaxOffset(), false, MonotonicSec(), true);
        if (msg == WM_LBUTTONUP) {
            dragging_thumb_ = false;
            if (hwnd && GetCapture() == hwnd) ReleaseCapture();
        }
        return true;
    }
    return false;
}

bool InteractiveList::HandleKey(UINT vk, bool /*shift*/, double nowSec, bool reducedMotion) {
    if (count_ == 0) return false;
    auto currentIndex = [&]() -> size_t {
        if (focused_id_.has_value()) {
            if (auto idx = FindMaterializedIndex(*focused_id_)) return *idx;
            if (active_source_) {
                if (auto idx = active_source_->Find(*focused_id_)) return *idx;
            }
        }
        if (selected_id_.has_value()) {
            if (auto idx = FindMaterializedIndex(*selected_id_)) return *idx;
            if (active_source_) {
                if (auto idx = active_source_->Find(*selected_id_)) return *idx;
            }
        }
        return first_visible_;
    };

    const size_t pageRows = (std::max)(size_t{1}, visible_count_ > 1 ? visible_count_ - 1 : 1);
    switch (vk) {
        case VK_HOME:
            scroll_.ScrollTo(0.0, false, nowSec, reducedMotion);
            if (active_source_) {
                auto r = active_source_->ReadInteractive(0, {});
                selected_id_ = r.id;
                focused_id_ = r.id;
                focus_part_ = ListFocusPart::Row;
            }
            return true;
        case VK_END:
            scroll_.ScrollTo(scroll_.MaxOffset(), false, nowSec, reducedMotion);
            if (active_source_) {
                auto r = active_source_->ReadInteractive(count_ - 1, {});
                selected_id_ = r.id;
                focused_id_ = r.id;
                focus_part_ = ListFocusPart::Row;
            }
            return true;
        case VK_PRIOR: {
            size_t cur = currentIndex();
            size_t base = (cur > first_visible_) ? first_visible_ : cur;
            size_t next = (base > pageRows) ? (base - pageRows) : 0;
            scroll_.ScrollTo(RowTop(next), false, nowSec, reducedMotion);
            if (active_source_) {
                auto r = active_source_->ReadInteractive(next, {});
                selected_id_ = r.id;
                focused_id_ = r.id;
                focus_part_ = ListFocusPart::Row;
            }
            return true;
        }
        case VK_NEXT: {
            size_t cur = currentIndex();
            size_t next = (std::min)(count_ - 1, cur + pageRows);
            scroll_.ScrollTo(RowTop(next), false, nowSec, reducedMotion);
            if (active_source_) {
                auto r = active_source_->ReadInteractive(next, {});
                selected_id_ = r.id;
                focused_id_ = r.id;
                focus_part_ = ListFocusPart::Row;
            }
            return true;
        }
        case VK_UP: {
            size_t cur = currentIndex();
            size_t next = cur > 0 ? cur - 1 : 0;
            if (active_source_) {
                auto r = active_source_->ReadInteractive(next, {});
                selected_id_ = r.id;
                focused_id_ = r.id;
                focus_part_ = ListFocusPart::Row;
                double top = RowTop(next);
                if (top < scroll_.Position()) {
                    scroll_.ScrollTo(top, false, nowSec, reducedMotion);
                }
            }
            return true;
        }
        case VK_DOWN: {
            size_t cur = currentIndex();
            size_t next = (std::min)(count_ - 1, cur + 1);
            if (active_source_) {
                auto r = active_source_->ReadInteractive(next, {});
                selected_id_ = r.id;
                focused_id_ = r.id;
                focus_part_ = ListFocusPart::Row;
                double bot = RowTop(next) + r.height;
                if (bot > scroll_.Position() + viewport_h_) {
                    scroll_.ScrollTo(bot - viewport_h_, false, nowSec, reducedMotion);
                }
            }
            return true;
        }
        case VK_LEFT:
            pan_x_ = (std::max)(0.0f, pan_x_ - 32.0f);
            return true;
        case VK_RIGHT:
            pan_x_ = (std::min)(1024.0f, pan_x_ + 32.0f);
            return true;
        case VK_SPACE:
        case VK_RETURN: {
            if (!focused_id_.has_value()) return false;
            const auto* row = FindMaterialized(*focused_id_);
            if (!row) return false;
            ListActionKind kind = ListActionKind::Activate;
            if (vk == VK_SPACE && row->has_toggle && focus_part_ == ListFocusPart::Toggle) {
                kind = ListActionKind::Toggle;
            } else if (focus_part_ == ListFocusPart::Action && row->has_action) {
                kind = ListActionKind::Button;
            }
            return DispatchAction(row->id, revision_, row->version, kind);
        }
        default:
            return false;
    }
}

bool InteractiveList::StepAnimation(double nowSec, float dpiScale) {
    return scroll_.Step(nowSec, dpiScale);
}

void InteractiveList::CancelInteraction() {
    dragging_thumb_ = false;
    scroll_.Cancel();
}

void InteractiveList::Select(std::optional<uint64_t> id) {
    selected_id_ = id;
}

void InteractiveList::Focus(std::optional<uint64_t> id, ListFocusPart part) {
    focused_id_ = id;
    focus_part_ = part;
}

bool InteractiveList::ScrollToOffset(double yDip, bool animate, double nowSec, bool reducedMotion) {
    return scroll_.ScrollTo(yDip, animate, nowSec, reducedMotion);
}

bool InteractiveList::ScrollToIndex(size_t index, bool animate, double nowSec, bool reducedMotion) {
    if (count_ == 0) return false;
    index = (std::min)(index, count_ - 1);
    return scroll_.ScrollTo(RowTop(index), animate, nowSec, reducedMotion);
}

bool InteractiveList::EnsureVisible(uint64_t id, bool animate, double nowSec, bool reducedMotion) {
    if (!active_source_) return false;
    auto idx = FindMaterializedIndex(id);
    if (!idx) idx = active_source_->Find(id);
    if (!idx || *idx >= count_) return false;
    double top = RowTop(*idx);
    double h = config_.default_row_height;
    if (*idx >= window_start_ && *idx < window_start_ + materialized_.size()) {
        h = materialized_[*idx - window_start_].height;
    }
    if (top < scroll_.Position()) {
        return scroll_.ScrollTo(top, animate, nowSec, reducedMotion);
    }
    if (top + h > scroll_.Position() + viewport_h_) {
        return scroll_.ScrollTo(top + h - viewport_h_, animate, nowSec, reducedMotion);
    }
    return false;
}

std::optional<uint64_t> InteractiveList::HitTestRow(float xDip, float yDip) const {
    if (xDip < last_bounds_.x || xDip >= last_bounds_.x + last_bounds_.w ||
        yDip < last_bounds_.y || yDip >= last_bounds_.y + last_bounds_.h) {
        return std::nullopt;
    }
    const double absY = scroll_.Position() + static_cast<double>(yDip - last_bounds_.y);
    const size_t idx = LocateOffset(absY);
    if (idx >= window_start_ && idx < window_start_ + materialized_.size()) {
        return materialized_[idx - window_start_].id;
    }
    return std::nullopt;
}

void InteractiveList::ResetCounters() {
    stats_.source_reads = 0;
    stats_.last_window_reads = 0;
    stats_.cache_hits = 0;
    stats_.cache_misses = 0;
    stats_.stale_actions_blocked = 0;
}

}  // namespace wz
