#pragma once
#include "winzero/platform.h"

namespace wz {
enum class DialogKind { Open, Save, Folder };
struct DialogResult {
    HRESULT status;
    std::filesystem::path path;
    bool Cancelled() const { return status==HRESULT_FROM_WIN32(ERROR_CANCELLED); }
};

// Call from an initialized STA during phase two.
DialogResult ChoosePath(HWND parent, DialogKind, const std::wstring& title = {});
}  // namespace wz
