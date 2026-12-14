#include "winzero/dialogs.h"
#include <shobjidl.h>

namespace wz {
DialogResult ChoosePath(HWND parent, DialogKind kind, const std::wstring& title) {
    ScopedCom apartment(COINIT_APARTMENTTHREADED);
    if (!apartment.Ok()) return {apartment.Result(),{}};
    IFileDialog* dialog=nullptr;
    auto cls=kind==DialogKind::Save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog;
    HRESULT hr=CoCreateInstance(cls,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog));
    if (FAILED(hr)) return {hr,{}};
    FILEOPENDIALOGOPTIONS flags{};
    hr=dialog->GetOptions(&flags);
    flags |= FOS_FORCEFILESYSTEM|FOS_NOCHANGEDIR;
    if (kind==DialogKind::Folder) flags |= FOS_PICKFOLDERS;
    if (SUCCEEDED(hr)) hr=dialog->SetOptions(flags);
    if (SUCCEEDED(hr) && !title.empty()) hr=dialog->SetTitle(title.c_str());
    if (SUCCEEDED(hr)) hr=dialog->Show(parent);
    IShellItem* item=nullptr;
    if (SUCCEEDED(hr)) hr=dialog->GetResult(&item);
    PWSTR path=nullptr;
    if (SUCCEEDED(hr)) hr=item->GetDisplayName(SIGDN_FILESYSPATH,&path);
    DialogResult result{hr,path ? path : L""};
    CoTaskMemFree(path);
    if (item) item->Release();
    dialog->Release();
    return result;
}
}  // namespace wz
