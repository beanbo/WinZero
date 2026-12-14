#pragma once
#include "winzero/platform.h"
#include <functional>
#include <memory>

namespace wz {
class LazyDll {
    std::shared_ptr<std::remove_pointer_t<HMODULE>> module_;
public:
    bool Open(const std::filesystem::path& absolute, unsigned version) {
        if (!absolute.is_absolute()) return false;
        auto raw = LoadLibraryExW(absolute.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!raw) return false;
        decltype(module_) next(raw,FreeLibrary);
        auto proc = GetProcAddress(raw,"WinZeroPluginVersion");
        using Query = unsigned(*)();
        Query query = nullptr;
        memcpy(&query,&proc,sizeof(query));
        if (!query || query()!=version) return false;
        module_.swap(next);
        return true;
    }
    void Close() { module_.reset(); }
    template<class Signature>
    std::function<Signature> Resolve(const char* name) const {
        if (!module_ || !name) return {};
        auto proc = GetProcAddress(module_.get(),name);
        if (!proc) return {};
        Signature* fn = nullptr;
        static_assert(sizeof(fn)==sizeof(proc));
        memcpy(&fn,&proc,sizeof(fn));
        // Taking a copy of the lease keeps both code and data mapped for every call.
        return [lease=module_,fn](auto&&... args) {
            return fn(std::forward<decltype(args)>(args)...);
        };
    }
};
}  // namespace wz
