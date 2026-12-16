// Build against either 1.1 or 1.2. Run outside a packaged host on the same fixtures.
#include "document.h"
#include <cstdio>
template<class R> bool Good(const R& r) {
    if constexpr (requires { r.empty(); }) return r.empty();
    else return r.has_value();
}
int main(int argc,char** argv) {
    if (argc!=2) return 1;
    auto file=std::make_shared<wz::BlockReader>(argv[1]);
    if (file->Error()) return 2;
    int go;
    while (std::scanf("%d",&go)==1 && go) {
        auto source=std::make_shared<viewer::Index>();
        source->file=file;
        auto t=wz::MonotonicSec();
        if (!Good(viewer::Build(*source,{}))) return 3;
        auto indexed=wz::MonotonicSec();
        viewer::Index hits;
        double first=-1;
        if (!Good(viewer::Filter(hits,source,"needle",{},first))) return 4;
        auto end=wz::MonotonicSec();
        uint64_t hash=0;
        for (auto id:hits.matches) hash=hash*31+id;
        printf("%.6f %.6f %.6f %zu %zu %llu %zu\n",(indexed-t)*1000,(first-indexed)*1000,
               (end-indexed)*1000,source->Count(),hits.Count(),hash,hits.Bytes());
        std::fflush(stdout);
    }
}
