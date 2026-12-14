#include "winzero/controls.h"
#include "winzero/lazy.h"
#include "winzero/tray.h"
#include <cstdio>

#define VERIFY(x) do { if (!(x)) { fprintf(stderr,"Line %d: %s\n",__LINE__,#x); return 1; } } while(false)

struct Source : wz::RowSource {
    size_t queries = 0;
    bool reverse = false;
    size_t Count() const override { return 1000000; }
    std::optional<size_t> Find(uint64_t id) const override { return reverse ? Count()-id-1 : id; }
    wz::Row Read(size_t i,std::stop_token) override {
        ++queries;
        return {*Find(i),i%2 ? 18.f : 24.f,std::to_string(i)};
    }
};
int wmain(int argc, wchar_t** argv) {
    if (argc==2) {
        const std::filesystem::path candidate=argv[1];
        wz::LazyDll wrong;
        VERIFY(candidate.is_absolute() && std::filesystem::is_regular_file(candidate));
        VERIFY(!wrong.Open(candidate,1));
        auto error=GetLastError();
        VERIFY(error==ERROR_BAD_EXE_FORMAT || error==ERROR_EXE_MACHINE_TYPE_MISMATCH);
        VERIFY(!wrong.Resolve<void*()>("CreateItem"));
        printf("incompatible image rejected with Windows error %lu\n",error);
        return 0;
    }
    VERIFY(argc==1);
    wz::LazyDll plugin;
    auto file = wz::ExeDir()/L"sample.dll";
    VERIFY(!plugin.Open(L"missing.dll",1) && !plugin.Open(file,2) && plugin.Open(file,1));
    VERIFY(!plugin.Resolve<void()>("Unknown"));
    auto create = plugin.Resolve<void*()>("CreateItem");
    auto release = plugin.Resolve<int(void*)>("ReleaseItem");
    VERIFY(create && release);
    auto item = create();
    plugin.Close();
    VERIFY(!plugin.Resolve<void*()>("CreateItem") && release(item)==42);
    create = {}; release = {};
    VERIFY(!GetModuleHandleW(L"sample.dll"));
    UINT mods{},vk{};
    VERIFY(wz::ParseHotkey("Ctrl+PgDn",mods,vk) && vk==VK_NEXT);
    for (auto spec : {"Unknown+Z","Z+X","F55555555555555","Ctrl++Esc","Ctrl+"})
        VERIFY(!wz::ParseHotkey(spec,mods,vk));
    for (auto spec : {"Left","Ctrl+Tab","Alt+Esc","Shift+PrintScreen","PgUp","F24"})
        VERIFY(wz::ParseHotkey(spec,mods,vk));
    auto stack = wz::VStack({0,0,500,40},5);
    VERIFY(stack.Take(20).h==20 && stack.Take(40).h==15);
    Source source;
    wz::VirtualList list;
    VERIFY(list.Show(source,70000,80) && source.queries==112 && list.Rows()[16].id==70000);
    list.Select(70002);
    source.reverse=true;
    VERIFY(list.Refresh(source,80) && list.Rows()[16].id==70000 && list.Selected()==70002);
    source.queries=0;
    VERIFY(list.Show(source,999999,80) && source.queries==17);
    std::stop_source stop;
    stop.request_stop();
    VERIFY(!list.Show(source,0,80,stop.get_token()) && list.Rows().back().id==0);
}
