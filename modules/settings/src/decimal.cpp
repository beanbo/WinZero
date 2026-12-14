#include "winzero/settings.h"
#include <charconv>
#include <cmath>

namespace wz {

// Keep the CRT decimal conversion tables out of applications that never store doubles.
double SettingsStore::GetDouble(const std::string& key, double fallback) const {
    auto it = kv_.find(key);
    if (it == kv_.end()) return fallback;
    const auto& text = it->second;
    double value{};
    auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end && std::isfinite(value) ? value : fallback;
}

void SettingsStore::SetDouble(const std::string& key, double value) {
    if (!std::isfinite(value)) return;
    char buf[64];
    auto result = std::to_chars(buf, buf+sizeof(buf), value);
    if (result.ec == std::errc{}) kv_[key].assign(buf, result.ptr);
}
}  // namespace wz
