#pragma once

#include "winzero/platform.h"

#include <filesystem>
#include <map>
#include <string>

namespace wz {

// Zero-dependency UTF-8 key=value settings store persisted atomically in %LOCALAPPDATA%\<AppName>\settings.ini
class SettingsStore {
public:
    explicit SettingsStore(const std::filesystem::path& filePath = {});

    static SettingsStore ForApp(const std::wstring& appName, const std::wstring& fileName = L"settings.ini");

    bool Load();
    bool Save() const;

    bool Has(const std::string& key) const;
    std::string GetString(const std::string& key, const std::string& fallback = "") const;
    int GetInt(const std::string& key, int fallback = 0) const;
    double GetDouble(const std::string& key, double fallback = 0.0) const;
    bool GetBool(const std::string& key, bool fallback = false) const;

    void SetString(const std::string& key, const std::string& value);
    void SetInt(const std::string& key, int value);
    void SetDouble(const std::string& key, double value);
    void SetBool(const std::string& key, bool value);
    void Remove(const std::string& key);

    const std::filesystem::path& Path() const { return path_; }

private:
    std::filesystem::path path_;
    std::map<std::string, std::string> kv_;
};

// Lightweight HKCU registry helpers (zero admin required)
bool RegGetString(const std::wstring& subKey, const std::wstring& valueName, std::wstring& out);
bool RegSetString(const std::wstring& subKey, const std::wstring& valueName, const std::wstring& value);
bool RegGetDword(const std::wstring& subKey, const std::wstring& valueName, DWORD& out);
bool RegSetDword(const std::wstring& subKey, const std::wstring& valueName, DWORD value);

// Per-user Windows autostart (HKCU\Software\Microsoft\Windows\CurrentVersion\Run)
bool GetAutostart(const std::wstring& appName);
bool SetAutostart(const std::wstring& appName, bool enabled, const std::wstring& extraArgs = L"--minimized");

// Current process telemetry (CPU %, Working Set RAM MB, uptime seconds)
struct ResourceStats {
    double cpu_pct = 0.0;
    double ram_mb = 0.0;
    int uptime_sec = 0;
};
ResourceStats GetResourceStats();

}  // namespace wz
