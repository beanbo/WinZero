#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "winzero/base.h"

namespace wz {

// Desktop helpers
bool CopyTextToClipboard(HWND hwnd, const std::string& utf8);
void OpenUrl(const std::string& urlUtf8);

// RAII COM initializer for worker threads (never call before frame 0 on UI thread!)
class ScopedCom {
public:
    explicit ScopedCom(DWORD coinit = 0 /*COINIT_MULTITHREADED*/);
    ~ScopedCom();
    ScopedCom(const ScopedCom&) = delete;
    ScopedCom& operator=(const ScopedCom&) = delete;
    bool Ok() const { return SUCCEEDED(result_); }
    HRESULT Result() const { return result_; }
    DWORD Owner() const { return owner_; }

private:
    HRESULT result_ = E_FAIL;
    DWORD owner_ = 0;
};

}  // namespace wz
