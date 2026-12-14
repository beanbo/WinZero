extern "C" __declspec(dllexport) unsigned WinZeroPluginVersion() { return 1; }
extern "C" __declspec(dllexport) void* CreateItem() { return new int(42); }
extern "C" __declspec(dllexport) int ReleaseItem(void* handle) {
    auto item = static_cast<int*>(handle);
    int value = *item;
    delete item;
    return value;
}
