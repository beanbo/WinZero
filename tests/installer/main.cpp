#include "winzero/winzero.h"
#include "winzero_app_version.h"
#include "winzero/settings.h"
#include "winzero/lazy.h"

class Probe : public wz::AppWindow {
public:
    void OnPaint(wz::Canvas& c,wz::UiContext&) override {
        c.DrawTextUtf8("Probe " WZ_APP_VERSION_STR,8,8,200,40,16,0xffffff);
    }
    bool OnInstallVerify() override {
        if (GetEnvironmentVariableW(L"WZ_TEST_DESTINATION_FAIL",nullptr,0) &&
            wz::ExeDir().filename()!=L".wz-S") return false;
#ifdef WZ_REQUIRED_PLUGIN
        wz::LazyDll plugin;
        if (!plugin.Open(wz::ExeDir()/L"PreviousModule.dll",1) ||
            !plugin.Resolve<void*()>("CreateItem") || !plugin.Resolve<int(void*)>("ReleaseItem")) return false;
#endif
        return wz::SettingsStore::CanMigrateForApp(L"WinZeroVmProbe");
    }
    void OnAfterFirstFrame() override {
        auto folder=wz::UserDataDir(L"WinZeroVmProbe");
        auto data=wz::SettingsStore::ForApp(L"WinZeroVmProbe");
        if (std::filesystem::exists(data.Path())) {
            if (!data.Load() || data.GetString("note")!="  Тест 漢字  " ||
                data.Get("view","point")!="1.234567890123") { RequestQuit(); return; }
            if (std::filesystem::exists(folder/L"migrate") && !data.Save()) { RequestQuit(); return; }
        }
        wz::WriteFileString(folder/L"started",WZ_APP_VERSION_STR);
        if (!std::filesystem::exists(folder/L"refuse")) RequestQuit();
    }
    bool OnCloseRequested() override {
        auto folder=wz::UserDataDir(L"WinZeroVmProbe");
        if (!std::filesystem::exists(folder/L"refuse")) return true;
        wz::WriteFileString(folder/L"refused",WZ_APP_VERSION_STR);
        return false;
    }
};

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int) {
#ifdef WZ_FIXTURE_FAIL
    (void)instance;
    return 17;
#else
    Probe probe;
    wz::WindowOptions options;
    options.class_name = "WinZero.VmProbe";
    options.title = "WinZero isolated installation test";
    return probe.Run(instance,options);
#endif
}
