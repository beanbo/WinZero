#include "winzero/platform.h"
#include <objbase.h>
#include <shellapi.h>

namespace wz {

bool CopyTextToClipboard(HWND hwnd, const std::string& utf8) {
    auto w = Utf8ToWide(utf8);
    if (!OpenClipboard(hwnd)) return false;
    EmptyClipboard();
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t));
    bool ok = false;
    if (hg) {
        void* p = GlobalLock(hg);
        if (p) {
            memcpy(p, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(hg);
            ok = SetClipboardData(CF_UNICODETEXT, hg) != nullptr;
        }
        if (!ok) GlobalFree(hg);
    }
    CloseClipboard();
    return ok;
}

void OpenUrl(const std::string& urlUtf8) {
    ShellExecuteW(nullptr, L"open", Utf8ToWide(urlUtf8).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

ScopedCom::ScopedCom(DWORD coinit) {
    owner_ = GetCurrentThreadId();
    result_ = CoInitializeEx(nullptr, coinit);
}

ScopedCom::~ScopedCom() {
    if (Ok() && GetCurrentThreadId() == owner_) CoUninitialize();
}

}  // namespace wz
