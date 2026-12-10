#include "winzero/settings.h"

#include <psapi.h>

#include <algorithm>
#include <cmath>
#include <sstream>

namespace wz {

namespace {
constexpr const wchar_t* kRunRegKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

std::string EscapeVal(const std::string& v) {
    std::string out;
    out.reserve(v.size());
    for (char c : v) {
        if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else out.push_back(c);
    }
    return out;
}

std::string UnescapeVal(const std::string& v) {
    std::string out;
    out.reserve(v.size());
    for (size_t i = 0; i < v.size(); i++) {
        if (v[i] == '\\' && i + 1 < v.size()) {
            char n = v[++i];
            if (n == 'n') out.push_back('\n');
            else if (n == 'r') out.push_back('\r');
            else out.push_back(n);
        } else {
            out.push_back(v[i]);
        }
    }
    return out;
}
}  // namespace

SettingsStore::SettingsStore(const std::filesystem::path& filePath) : path_(filePath) {}

SettingsStore SettingsStore::ForApp(const std::wstring& appName, const std::wstring& fileName) {
    return SettingsStore(UserDataDir(appName) / fileName);
}

bool SettingsStore::Load() {
    kv_.clear();
    if (path_.empty()) return false;
    std::string text;
    if (!ReadFileString(path_, text)) return false;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = (nl == std::string::npos) ? text.size() : nl + 1;
        line = Trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = Trim(line.substr(0, eq));
        std::string v = UnescapeVal(Trim(line.substr(eq + 1)));
        if (!k.empty()) kv_[k] = v;
    }
    return true;
}

bool SettingsStore::Save() const {
    if (path_.empty()) return false;
    std::ostringstream ss;
    ss << "# WinZero Settings\n";
    for (const auto& [k, v] : kv_) {
        ss << k << " = " << EscapeVal(v) << "\n";
    }
    return WriteFileString(path_, ss.str());
}

bool SettingsStore::Has(const std::string& key) const {
    return kv_.find(key) != kv_.end();
}

std::string SettingsStore::GetString(const std::string& key, const std::string& fallback) const {
    auto it = kv_.find(key);
    return it == kv_.end() ? fallback : it->second;
}

int SettingsStore::GetInt(const std::string& key, int fallback) const {
    auto it = kv_.find(key);
    if (it == kv_.end()) return fallback;
    try { return std::stoi(it->second); } catch (...) { return fallback; }
}

double SettingsStore::GetDouble(const std::string& key, double fallback) const {
    auto it = kv_.find(key);
    if (it == kv_.end()) return fallback;
    try { return std::stod(it->second); } catch (...) { return fallback; }
}

bool SettingsStore::GetBool(const std::string& key, bool fallback) const {
    auto it = kv_.find(key);
    if (it == kv_.end()) return fallback;
    std::string low = ToLowerAscii(Trim(it->second));
    if (low == "1" || low == "true" || low == "yes" || low == "on") return true;
    if (low == "0" || low == "false" || low == "no" || low == "off") return false;
    return fallback;
}

void SettingsStore::SetString(const std::string& key, const std::string& value) { kv_[key] = value; }
void SettingsStore::SetInt(const std::string& key, int value) { kv_[key] = std::to_string(value); }
void SettingsStore::SetDouble(const std::string& key, double value) {
    std::ostringstream ss;
    ss << value;
    kv_[key] = ss.str();
}
void SettingsStore::SetBool(const std::string& key, bool value) { kv_[key] = value ? "true" : "false"; }
void SettingsStore::Remove(const std::string& key) { kv_.erase(key); }

bool RegGetString(const std::wstring& subKey, const std::wstring& valueName, std::wstring& out) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey.c_str(), 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
    DWORD cb = 0, type = 0;
    bool ok = false;
    if (RegQueryValueExW(k, valueName.c_str(), nullptr, &type, nullptr, &cb) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && cb >= sizeof(wchar_t)) {
        std::wstring buf(cb / sizeof(wchar_t), L'\0');
        if (RegQueryValueExW(k, valueName.c_str(), nullptr, nullptr, (LPBYTE)buf.data(), &cb) == ERROR_SUCCESS) {
            while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
            out = std::move(buf);
            ok = true;
        }
    }
    RegCloseKey(k);
    return ok;
}

bool RegSetString(const std::wstring& subKey, const std::wstring& valueName, const std::wstring& value) {
    HKEY k = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, subKey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    bool ok = RegSetValueExW(k, valueName.c_str(), 0, REG_SZ, (const BYTE*)value.c_str(),
                             (DWORD)((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
    RegCloseKey(k);
    return ok;
}

bool RegGetDword(const std::wstring& subKey, const std::wstring& valueName, DWORD& out) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey.c_str(), 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
    DWORD cb = sizeof(DWORD), type = 0, val = 0;
    bool ok = RegQueryValueExW(k, valueName.c_str(), nullptr, &type, (LPBYTE)&val, &cb) == ERROR_SUCCESS &&
              type == REG_DWORD;
    if (ok) out = val;
    RegCloseKey(k);
    return ok;
}

bool RegSetDword(const std::wstring& subKey, const std::wstring& valueName, DWORD value) {
    HKEY k = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, subKey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    bool ok = RegSetValueExW(k, valueName.c_str(), 0, REG_DWORD, (const BYTE*)&value, sizeof(value)) == ERROR_SUCCESS;
    RegCloseKey(k);
    return ok;
}

bool GetAutostart(const std::wstring& appName) {
    std::wstring val;
    return RegGetString(kRunRegKey, appName, val) && !val.empty();
}

bool SetAutostart(const std::wstring& appName, bool enabled, const std::wstring& extraArgs) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegKey, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return false;
    if (enabled) {
        wchar_t exe[MAX_PATH * 4]{};
        GetModuleFileNameW(nullptr, exe, (DWORD)std::size(exe));
        std::wstring val = std::wstring(L"\"") + exe + L"\"";
        if (!extraArgs.empty()) {
            val += L" ";
            val += extraArgs;
        }
        RegSetValueExW(k, appName.c_str(), 0, REG_SZ, (const BYTE*)val.c_str(),
                       (DWORD)((val.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(k, appName.c_str());
    }
    RegCloseKey(k);
    return GetAutostart(appName);
}

ResourceStats GetResourceStats() {
    static uint64_t prevWall = 0;
    static uint64_t prevProc = 0;
    static double lastCpu = 0.0;
    static const DWORD kNumCpus = []() {
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        return std::max<DWORD>(1, si.dwNumberOfProcessors);
    }();
    static const double kBootSec = MonotonicSec();

    auto ft64 = [](const FILETIME& ft) -> uint64_t {
        return ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    };

    FILETIME ftCreate{}, ftExit{}, ftKern{}, ftUser{}, ftNow{};
    GetSystemTimeAsFileTime(&ftNow);
    if (GetProcessTimes(GetCurrentProcess(), &ftCreate, &ftExit, &ftKern, &ftUser)) {
        uint64_t nowWall = ft64(ftNow);
        uint64_t nowProc = ft64(ftKern) + ft64(ftUser);
        if (prevWall > 0 && nowWall > prevWall + 2000000) {
            double dtWall = (double)(nowWall - prevWall);
            double dtProc = (double)(nowProc - prevProc);
            lastCpu = std::clamp((dtProc / dtWall) * 100.0 / (double)kNumCpus, 0.0, 100.0);
            prevWall = nowWall;
            prevProc = nowProc;
        } else if (prevWall == 0) {
            prevWall = nowWall;
            prevProc = nowProc;
        }
    }

    PROCESS_MEMORY_COUNTERS_EX pmc{};
    double ramMb = 0.0;
    if (GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc))) {
        ramMb = (double)pmc.WorkingSetSize / (1024.0 * 1024.0);
    }
    return {std::round(lastCpu * 10.0) / 10.0, std::round(ramMb * 10.0) / 10.0, (int)(MonotonicSec() - kBootSec)};
}

}  // namespace wz
