#include "winzero/tray.h"

#include <shellapi.h>

#include <algorithm>
#include <cctype>

namespace wz {

TrayIcon::~TrayIcon() {
    Remove();
}

bool TrayIcon::Add(HWND hwnd, UINT callbackMsg, HICON icon, const std::string& tooltipUtf8, UINT uid) {
    Remove();
    if (!hwnd) return false;
    hwnd_ = hwnd;
    uid_ = uid;
    icon_ = icon;
    message_ = callbackMsg;
    tip_ = tooltipUtf8;

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = uid_;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = callbackMsg;
    nid.hIcon = icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
    auto tip = Utf8ToWide(tooltipUtf8);
    wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);

    added_ = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
    nid.uVersion = NOTIFYICON_VERSION_4;
    if (added_ && !Shell_NotifyIconW(NIM_SETVERSION,&nid)) Remove();
    return added_;
}

bool TrayIcon::SetIcon(HICON icon) {
    if (!added_ || !icon) return false;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = uid_;
    nid.uFlags = NIF_ICON;
    nid.hIcon = icon;
    if (!Shell_NotifyIconW(NIM_MODIFY,&nid)) return false;
    icon_ = icon;
    return true;
}

bool TrayIcon::Restore() {
    added_ = false;
    return Add(hwnd_,message_,icon_,tip_,uid_);
}

void TrayIcon::SetTooltip(const std::string& tooltipUtf8) {
    if (!added_ || !hwnd_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = uid_;
    tip_ = tooltipUtf8;
    nid.uFlags = NIF_TIP | NIF_SHOWTIP;
    auto tip = Utf8ToWide(tooltipUtf8);
    wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayIcon::ShowBalloon(const std::string& titleUtf8, const std::string& bodyUtf8) {
    if (!added_ || !hwnd_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = uid_;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO;
    auto t = Utf8ToWide(titleUtf8);
    auto b = Utf8ToWide(bodyUtf8);
    wcsncpy_s(nid.szInfoTitle, t.c_str(), _TRUNCATE);
    wcsncpy_s(nid.szInfo, b.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayIcon::Remove() {
    if (!added_ || !hwnd_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = uid_;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    added_ = false;
}

void TrayIcon::ShowContextMenu(const std::vector<TrayMenuItem>& items) const {
    if (!hwnd_ || items.empty()) return;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    auto append = [](auto&& self, HMENU parent, const std::vector<TrayMenuItem>& entries) -> void {
    for (const auto& item : entries) {
        if (item.separator) {
            AppendMenuW(parent, MF_SEPARATOR, 0, nullptr);
        } else {
            UINT flags = MF_STRING;
            if (item.checked) flags |= MF_CHECKED;
            if (item.disabled) flags |= MF_GRAYED;
            if (item.children.empty()) AppendMenuW(parent, flags, item.id, Utf8ToWide(item.label).c_str());
            else if (HMENU child = CreatePopupMenu()) {
                self(self,child,item.children);
                if (!AppendMenuW(parent,flags|MF_POPUP,(UINT_PTR)child,Utf8ToWide(item.label).c_str())) DestroyMenu(child);
            }
        }
    }
    };
    append(append,menu,items);
    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

bool ParseHotkey(const std::string& spec, UINT& outMods, UINT& outVk) {
    outMods = 0;
    outVk = 0;
    std::string s = Trim(spec);
    if (s.empty()) return false;
    size_t pos = 0;
    while (pos <= s.size()) {
        size_t plus = s.find('+', pos);
        std::string tok = ToLowerAscii(Trim(s.substr(pos, plus == std::string::npos ? std::string::npos : plus - pos)));
        pos = (plus == std::string::npos) ? (s.size() + 1) : (plus + 1);
        if (tok.empty() || outVk) return false;
        UINT previous = outMods;
        if (tok == "ctrl" || tok == "control") outMods |= MOD_CONTROL;
        else if (tok == "alt") outMods |= MOD_ALT;
        else if (tok == "shift") outMods |= MOD_SHIFT;
        else if (tok == "win") outMods |= MOD_WIN;
        else if (tok.size() >= 2 && tok.size()<=3 && tok[0] == 'f') {
            int fn = 0;
            bool digits = true;
            for (size_t i = 1; i < tok.size(); i++) {
                if (tok[i] < '0' || tok[i] > '9') { digits = false; break; }
                fn = fn * 10 + (tok[i] - '0');
            }
            if (digits && fn >= 1 && fn <= 24) outVk = (UINT)(VK_F1 + fn - 1);
        } else if (tok.size() == 1 && ((tok[0] >= 'a' && tok[0] <= 'z') || (tok[0] >= '0' && tok[0] <= '9'))) {
            outVk = (UINT)std::toupper((unsigned char)tok[0]);
        } else if (tok == "insert") outVk = VK_INSERT;
        else if (tok == "delete" || tok == "del") outVk = VK_DELETE;
        else if (tok == "home") outVk = VK_HOME;
        else if (tok == "end") outVk = VK_END;
        else if (tok == "pause") outVk = VK_PAUSE;
        else if (tok == "space") outVk = VK_SPACE;
        else if (tok == "left") outVk = VK_LEFT;
        else if (tok == "right") outVk = VK_RIGHT;
        else if (tok == "up") outVk = VK_UP;
        else if (tok == "down") outVk = VK_DOWN;
        else if (tok == "esc" || tok == "escape") outVk = VK_ESCAPE;
        else if (tok == "tab") outVk = VK_TAB;
        else if (tok == "pgup") outVk = VK_PRIOR;
        else if (tok == "pgdn") outVk = VK_NEXT;
        else if (tok == "printscreen") outVk = VK_SNAPSHOT;
        else return false;
        if (!outVk && outMods==previous) return false;
    }
    return outVk != 0;
}

GlobalHotkey::~GlobalHotkey() {
    Unregister();
}

bool GlobalHotkey::Register(HWND hwnd, int id, const std::string& spec) {
    Unregister();
    if (!hwnd) return false;
    UINT mods = 0, vk = 0;
    if (!ParseHotkey(spec, mods, vk)) return false;
    if (RegisterHotKey(hwnd, id, mods | MOD_NOREPEAT, vk)) {
        hwnd_ = hwnd;
        id_ = id;
        spec_ = spec;
        registered_ = true;
        return true;
    }
    return false;
}

void GlobalHotkey::Unregister() {
    if (registered_ && hwnd_) {
        UnregisterHotKey(hwnd_, id_);
    }
    registered_ = false;
    hwnd_ = nullptr;
    id_ = 0;
}

}  // namespace wz
