#include "winzero/settings.h"
#include <cstdio>
#define VERIFY(x) do { if (!(x)) { fprintf(stderr,"Line %d: %s\n",__LINE__,#x); return 1; } } while(false)

struct Profile {
    HKEY key{};
    std::wstring name=L"Software\\WinZeroTest."+std::to_wstring(GetCurrentProcessId());
    bool owned=false;
    bool Init() {
        DWORD mode{};
        if (RegCreateKeyExW(HKEY_CURRENT_USER,name.c_str(),0,nullptr,REG_OPTION_NON_VOLATILE,KEY_ALL_ACCESS,
                            nullptr,&key,&mode)!=ERROR_SUCCESS || mode!=REG_CREATED_NEW_KEY) return false;
        owned = true;
        return RegOverridePredefKey(HKEY_CURRENT_USER,key)==ERROR_SUCCESS;
    }
    ~Profile() {
        RegOverridePredefKey(HKEY_CURRENT_USER,nullptr);
        if (key) RegCloseKey(key);
        if (owned) RegDeleteTreeW(HKEY_CURRENT_USER,name.c_str());
    }
};
int main() {
    Profile test;
    VERIFY(test.Init());
    const std::wstring name=L"WinZeroProbe";
    auto before=wz::ChangeAutostart(name,false);
    VERIFY(before.success && !before.enabled);
    auto enabled=wz::ChangeAutostart(name,true);
    VERIFY(enabled.success && enabled.enabled && wz::GetAutostart(name));
    auto off=wz::ChangeAutostart(name,false);
    VERIFY(off.success && !off.enabled && !wz::GetAutostart(name));
    VERIFY(wz::ChangeAutostart(name,false).success);
    const auto path=L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    VERIFY(wz::RegSetString(path,name,L"foreign"));
    VERIFY(!wz::ChangeAutostart(name,false).success);
    std::wstring value;
    VERIFY(wz::RegGetString(path,name,value) && value==L"foreign");
}
