#pragma once

#include "winzero/platform.h"

#include <string>
#include <vector>

namespace wz {

struct TrayMenuItem {
    UINT id = 0;
    std::string label;
    bool checked = false;
    bool disabled = false;
    bool separator = false;
    std::vector<TrayMenuItem> children{};

    static TrayMenuItem Sep() {
        TrayMenuItem m;
        m.separator = true;
        return m;
    }
};

// System tray icon + popup menu (call after Frame 0 — shell32.dll is delay-loaded!)
class TrayIcon {
public:
    TrayIcon() = default;
    ~TrayIcon();
    TrayIcon(const TrayIcon&) = delete;
    TrayIcon& operator=(const TrayIcon&) = delete;

    bool Add(HWND hwnd, UINT callbackMsg, HICON icon, const std::string& tooltipUtf8, UINT uid = 1);
    bool SetIcon(HICON icon);
    bool Restore();
    void SetTooltip(const std::string& tooltipUtf8);
    void ShowBalloon(const std::string& titleUtf8, const std::string& bodyUtf8);
    void Remove();
    bool IsAdded() const { return added_; }

    // Shows a popup menu at the current cursor position and sends WM_COMMAND to hwnd.
    void ShowContextMenu(const std::vector<TrayMenuItem>& items) const;

private:
    HWND hwnd_ = nullptr;
    UINT uid_ = 1;
    bool added_ = false;
    UINT message_ = 0;
    HICON icon_ = nullptr;
    std::string tip_;
};

// Parse hotkey strings like "F8", "Ctrl+Shift+S", "Alt+F12" into Win32 modifiers + virtual key.
bool ParseHotkey(const std::string& spec, UINT& outMods, UINT& outVk);

// RAII global hotkey registration bound to an HWND
class GlobalHotkey {
public:
    GlobalHotkey() = default;
    ~GlobalHotkey();
    GlobalHotkey(const GlobalHotkey&) = delete;
    GlobalHotkey& operator=(const GlobalHotkey&) = delete;

    bool Register(HWND hwnd, int id, const std::string& spec);
    void Unregister();
    bool Active() const { return registered_; }
    const std::string& Spec() const { return spec_; }

private:
    HWND hwnd_ = nullptr;
    int id_ = 0;
    bool registered_ = false;
    std::string spec_;
};

}  // namespace wz
