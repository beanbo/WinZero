#include "winzero/images.h"
#include <algorithm>
#include <condition_variable>
#include <list>
#include <mutex>

namespace wz {
struct PreviewCache::Impl {
    struct Entry {
        PreviewKey key;
        std::shared_ptr<const RgbaImage> image;
        bool loading = true;
        std::condition_variable_any ready;
        explicit Entry(PreviewKey input) : key(std::move(input)) {}
    };
    std::list<std::shared_ptr<Entry>> entries;
    std::mutex lock;
    PreviewStats stats;
    const size_t budget;
    size_t pending = 0, working = 0;
    explicit Impl(size_t bytes) : budget(bytes) {}
};

PreviewCache::PreviewCache(size_t bytes) : impl_(std::make_unique<Impl>(bytes)) {}
PreviewCache::~PreviewCache() = default;

PreviewStats PreviewCache::Stats() const {
    std::lock_guard lock(impl_->lock);
    return impl_->stats;
}

std::shared_ptr<const RgbaImage> PreviewCache::Prepare(const PreviewKey& key,const Loader& load,
                                                       std::stop_token cancel) {
    auto& p = *impl_;
    if (!load || cancel.stop_requested() || key.source.empty() || key.width<=0 || key.height<=0 ||
        key.dpi<=0 || key.width>16384 || key.height>16384 ||
        (uint64_t)key.width*key.height*4 > p.budget) return {};
    std::unique_lock lock(p.lock);
    ++p.stats.requests;
    for (auto it=p.entries.begin();it!=p.entries.end();++it) {
        auto entry=*it;
        if (entry->key!=key) continue;
        p.entries.splice(p.entries.begin(),p.entries,it);
        if (entry->loading) {
            ++p.stats.merged;
            if (!entry->ready.wait(lock,cancel,[&] { return !entry->loading; })) return {};
        }
        if (cancel.stop_requested()) return {};
        if (entry->image) ++p.stats.hits;
        return entry->image;
    }
    if (p.pending>=8) return {};
    auto entry = std::make_shared<Impl::Entry>(key);
    p.entries.push_front(entry);
    ++p.pending;
    lock.unlock();

    std::shared_ptr<RgbaImage> result;
    size_t temporary = 0;
    std::exception_ptr failure;
    try {
        auto src = load(cancel);
        if (!src.Empty() && !cancel.stop_requested() && src.premultiplied==key.premultiply) {
            temporary = src.bgra.size() + (size_t)key.width*key.height*4;
            {
                std::lock_guard update(p.lock);
                p.working += temporary;
                p.stats.peak_work = std::max(p.stats.peak_work,p.working);
            }
            result = std::make_shared<RgbaImage>(ResizeBgra(src,key.width,key.height,key.filter));
            if (result->Empty()) result.reset();
        }
    } catch (...) { failure=std::current_exception(); }

    lock.lock();
    --p.pending;
    p.working-=temporary;
    if (cancel.stop_requested()) result.reset();
    entry->loading = false;
    entry->image=result;
    if (result) {
        p.stats.resident+=result->bgra.size();
        while (p.stats.resident>p.budget || p.entries.size()>512) {
            auto last=std::find_if(p.entries.rbegin(),p.entries.rend(),[](const auto& e) { return !e->loading; });
            if (last==p.entries.rend()) break;
            p.stats.resident-=(*last)->image->bgra.size();
            p.entries.erase(std::prev(last.base()));
            ++p.stats.evicted;
        }
    } else p.entries.remove(entry);
    lock.unlock();
    entry->ready.notify_all();
    if (failure) std::rethrow_exception(failure);
    return result;
}
}  // namespace wz
