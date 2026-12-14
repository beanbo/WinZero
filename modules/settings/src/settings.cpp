#include "winzero/settings.h"

#include <psapi.h>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <charconv>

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
            else {
                if (n != '\\') out.push_back('\\');
                out.push_back(n);
            }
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

namespace {
constexpr char kFormat[] = "# WinZero Settings v2\n";
bool ValidName(const std::string& name) {
    return !name.empty() && name == Trim(name) && name.find_first_of("[]=\r\n") == std::string::npos &&
           name[0] != ';' && name[0] != '#' && name.find('\0') == std::string::npos && !Utf8ToWide(name).empty();
}

template<class T>
T Number(const std::string& value, T fallback) {
    T number{};
    auto end = value.data()+value.size();
    auto result = std::from_chars(value.data(), end, number);
    return result.ec == std::errc{} && result.ptr == end && std::isfinite(number) ? number : fallback;
}
}  // namespace

bool SettingsStore::Load() {
    std::string text;
    return !path_.empty() && ReadFileString(path_,text) && Parse(std::move(text));
}

bool SettingsStore::CanMigrateForApp(const std::wstring& appName, const std::wstring& fileName) {
    wchar_t local[32768]{};
    auto n=GetEnvironmentVariableW(L"LOCALAPPDATA",local,(DWORD)std::size(local));
    if (!n || n>=std::size(local) || appName.empty() || fileName.empty()) return false;
    return SettingsStore(std::filesystem::path(local)/appName/fileName).CanMigrate();
}

bool SettingsStore::CanMigrate() const {
    if (path_.empty()) return false;
    const DWORD attr = GetFileAttributesW(path_.c_str());
    if (attr==INVALID_FILE_ATTRIBUTES) {
        const auto error=GetLastError();
        return error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND;
    }
    if (attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    SettingsStore source(path_), check;
    std::string encoded;
    return source.Load() && source.Serialize(encoded) && check.Parse(std::move(encoded)) &&
           source.kv_==check.kv_ && source.sections_==check.sections_ && source.bom_==check.bom_;
}

bool SettingsStore::Parse(std::string text) {
    if (text.find('\0') != std::string::npos || (!text.empty() && Utf8ToWide(text).empty())) return false;
    SettingsStore next(path_);
    next.bom_ = text.starts_with("\xef\xbb\xbf");
    if (next.bom_) text.erase(0, 3);
    const bool versioned = text.starts_with(kFormat) || text.starts_with("# WinZero Settings v2\r\n");
    if (!versioned && text.starts_with("# WinZero Settings v")) return false;
    const bool old = text.starts_with("# WinZero Settings\n") || text.starts_with("# WinZero Settings\r\n");
    std::string section;
    for (size_t pos = 0; pos < text.size();) {
        auto nl = text.find('\n', pos);
        auto line = text.substr(pos, nl-pos);
        pos = nl == std::string::npos ? text.size() : nl+1;
        if (line.ends_with('\r')) line.pop_back();
        auto trimmed = Trim(line);
        if (trimmed.empty() || trimmed[0]=='#' || trimmed[0]==';') continue;
        if (trimmed[0]=='[' && trimmed.back()==']') {
            section = trimmed.substr(1,trimmed.size()-2);
            if (!ValidName(section)) return false;
            continue;
        }
        auto eq = line.find('=');
        if (eq == std::string::npos) return false;
        auto key = Trim(line.substr(0,eq));
        if (!ValidName(key)) return false;
        auto value = line.substr(eq+1);
        if (old && value.starts_with(' ')) value.erase(0,1);
        else if (!versioned && !old) value = Trim(value);
        auto& store = section.empty() ? next.kv_ : next.sections_[section];
        if (!store.emplace(key, UnescapeVal(value)).second) return false;
    }
    *this = std::move(next);
    return true;
}

bool SettingsStore::Save() const {
    std::string text;
    return !path_.empty() && Serialize(text) && WriteFileString(path_,text);
}

bool SettingsStore::Serialize(std::string& text) const {
    text = bom_ ? "\xef\xbb\xbf" : "";
    text += kFormat;
    auto append = [&](const auto& map) {
        for (const auto& [key, value] : map) {
            if (!ValidName(key) || value.find('\0') != std::string::npos ||
                (!value.empty() && Utf8ToWide(value).empty())) return false;
            text += key + "=" + EscapeVal(value) + "\n";
        }
        return true;
    };
    if (!append(kv_)) return false;
    for (const auto& [section, map] : sections_) {
        if (!ValidName(section)) return false;
        text += "[" + section + "]\n";
        if (!append(map)) return false;
    }
    return true;
}

std::string SettingsStore::Get(const std::string& section, const std::string& key, const std::string& fallback) const {
    if (section.empty()) return GetString(key, fallback);
    auto pos = sections_.find(section);
    if (pos == sections_.end()) return fallback;
    auto value = pos->second.find(key);
    return value == pos->second.end() ? fallback : value->second;
}

void SettingsStore::Set(const std::string& section, const std::string& key, const std::string& value) {
    if (section.empty()) SetString(key, value);
    else sections_[section][key] = value;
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
    return Number(it->second, fallback);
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
void SettingsStore::SetBool(const std::string& key, bool value) { kv_[key] = value ? "true" : "false"; }
void SettingsStore::Remove(const std::string& key) { kv_.erase(key); }

bool RegGetString(const std::wstring& subKey, const std::wstring& valueName, std::wstring& out) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey.c_str(), 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
    DWORD cb = 0, type = 0;
    bool ok = false;
    if (RegQueryValueExW(k, valueName.c_str(), nullptr, &type, nullptr, &cb) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && cb >= sizeof(wchar_t) && !(cb % sizeof(wchar_t))) {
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

AutostartResult ChangeAutostart(const std::wstring& appName, bool enabled, const std::wstring& extraArgs) {
    if (appName.empty() || appName.find(L'\0') != std::wstring::npos || extraArgs.find(L'\0') != std::wstring::npos)
        return {false, false, ERROR_INVALID_PARAMETER};
    HKEY k{};
    auto err = RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegKey, 0, KEY_SET_VALUE | KEY_QUERY_VALUE, &k);
    if (err == ERROR_FILE_NOT_FOUND && enabled)
        err = RegCreateKeyExW(HKEY_CURRENT_USER, kRunRegKey, 0, nullptr, 0,
                              KEY_SET_VALUE | KEY_QUERY_VALUE, nullptr, &k, nullptr);
    if (!enabled && err == ERROR_FILE_NOT_FOUND) return {true, false, ERROR_SUCCESS};
    if (err != ERROR_SUCCESS) return {false, GetAutostart(appName), err};
    wchar_t exe[32768]{};
    DWORD n = GetModuleFileNameW(nullptr, exe, (DWORD)std::size(exe));
    std::wstring command = std::wstring(L"\"") + exe + L"\"";
    std::wstring old;
    LSTATUS prior = RegQueryValueExW(k,appName.c_str(),nullptr,nullptr,nullptr,nullptr);
    if (!n || n >= std::size(exe)) err = ERROR_BAD_PATHNAME;
    else if (prior != ERROR_FILE_NOT_FOUND &&
             (!RegGetString(kRunRegKey, appName, old) || (old != command && !old.starts_with(command+L" "))))
        err = ERROR_ALREADY_EXISTS;
    else if (enabled) {
        if (!extraArgs.empty()) command += L" " + extraArgs;
        err = RegSetValueExW(k,appName.c_str(),0,REG_SZ,(const BYTE*)command.c_str(),
                             (DWORD)((command.size()+1)*sizeof(wchar_t)));
    } else {
        err = RegDeleteValueW(k, appName.c_str());
        if (err == ERROR_FILE_NOT_FOUND) err = ERROR_SUCCESS;
    }
    auto query = RegQueryValueExW(k,appName.c_str(),nullptr,nullptr,nullptr,nullptr);
    RegCloseKey(k);
    std::wstring current;
    bool actual = RegGetString(kRunRegKey, appName, current) && !current.empty();
    if (!err && (enabled ? current != command : query != ERROR_FILE_NOT_FOUND)) err = ERROR_INVALID_DATA;
    return {!err, actual, err};
}

bool SetAutostart(const std::wstring& appName, bool enabled, const std::wstring& extraArgs) {
    return ChangeAutostart(appName, enabled, extraArgs).enabled;
}

ResourceStats GetResourceStats() {
    static std::mutex mutex;
    std::lock_guard lock(mutex);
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
