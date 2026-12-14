// Optional, explicitly invoked read-only test. No credentials or downloads.
#include "winzero/updater.h"
#include <cstdio>

int main(int argc,char** argv) {
    if (argc!=2 || std::string_view(argv[1])!="--live") return 2;
    for (auto channel:{wz::Channel::Stable,wz::Channel::Preview}) {
        auto result=wz::CheckReleases({"beanbo/WinZero","WinZeroShowcase",WINZERO_VERSION_STR,channel});
        printf("channel=%s version=%s checked=%d available=%d error=%s\n",
               channel==wz::Channel::Stable ? "stable":"preview",result.latest_version.c_str(),
               result.checked,result.available,result.error.c_str());
        if (!result.checked || !result.error.empty()) return 1;
        if (result.available && (!result.release_url.starts_with("https://github.com/beanbo/WinZero/releases/tag/") ||
            !wz::IsNewerSemver(result.latest_version,WINZERO_VERSION_STR))) return 1;
    }
}
