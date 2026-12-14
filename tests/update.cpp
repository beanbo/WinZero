#include "winzero/updater.h"
#include <cstdio>

#define VERIFY(x) do { if (!(x)) { fprintf(stderr,"Line %d: %s\n",__LINE__,#x); return 1; } } while(false)

int main() {
    using namespace wz;
    ReleasePolicy policy{"sample/tool","tool","1.0.0-rc.2",Channel::Stable,"x64"};
    std::string file = "tool-1.0.0-x64-Setup.exe";
    auto asset = [](const std::string& name) {
        return "{\"name\":\""+name+"\",\"uploader\":{\"name\":\"x\"},\"browser_download_url\":\"https://github.com/sample/tool/releases/download/v1.0.0/"+name+"\"}";
    };
    auto feed = [](const std::string& assets) {
        return R"({"author":{"tag_name":"wrong"},"body":"\u0410\ud83d\ude00","tag_name":"v1.0.0","draft":false,"prerelease":false,"assets":[)"+assets+"]}";
    };
    for (auto list : {asset(file)+","+asset("SHA256SUMS"),asset(file+".sha256")+","+asset(file)}) {
        auto release = SelectRelease(feed(list),policy);
        VERIFY(release.available && release.error.empty() && release.notes == "А😀");
        VERIFY(release.download_url.ends_with(file) && !release.sha256_url.empty());
    }
    VERIFY(!SelectRelease(feed(asset(file)+","+asset(file)),policy).error.empty());
    VERIFY(SelectRelease(feed(asset("other.exe")),policy).download_url.empty());
    VERIFY(!SelectRelease("{\"draft\":false,\"draft\":true}",policy).error.empty());
    VERIFY(!SelectRelease("{",policy).error.empty());
    auto preview = R"([{"tag_name":"v1.1.0-rc.3","draft":false,"prerelease":true,"assets":[]}])";
    VERIFY(!SelectRelease(preview,policy).available);
    policy.channel = Channel::Preview;
    VERIFY(SelectRelease(preview,policy).latest_version=="1.1.0-rc.3");
    auto digest = std::string(64,'a');
    auto sums = digest+"  other\n"+digest+" *"+file+"\r\n";
    VERIFY(MatchChecksum(sums,file,digest) && !MatchChecksum(sums+sums,file,digest));
    VERIFY(!MatchChecksum(sums,file,std::string(64,'b')));
    std::string error;
    VERIFY(!LaunchInstaller(L"missing.exe",L"/S",error) && !error.empty());
    std::stop_source source;
    source.request_stop();
    VERIFY(!CheckReleases(policy,{source.get_token(),{}}).error.empty());
}
