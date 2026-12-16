#include "winzero/updater.h"
#include "json.h"
#include <winhttp.h>
#include <algorithm>
#include <array>
#include <expected>
#include <utility>

namespace wz {
namespace {
struct Internet {
    HINTERNET handle;
    ~Internet() { if (handle) WinHttpCloseHandle(handle); }
};

bool SafeName(const std::string& s) {
    return !s.empty() && s.size()<200 && s!="." && s!=".." &&
        s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._+") == s.npos;
}

bool Allowed(const std::string& url) {
    if (!url.starts_with("https://") || url.find_first_of("\\#\r\n\t ") != url.npos ||
        url.find('\0') != url.npos) return false;
    auto host = url.substr(8,url.find('/',8)-8);
    return host=="api.github.com" || host=="github.com" ||
           host=="release-assets.githubusercontent.com" || host=="objects.githubusercontent.com";
}

using Sink = std::function<bool(const uint8_t*,size_t)>;
bool Fetch(std::string url, DWORD& status, std::string& error, const std::string& agent,
           const std::string& extra, const std::string& proxy, DWORD timeout, size_t limit,
           const Transfer& transfer, const Sink& sink, bool github) {
    error.clear();
    status = 0;
    auto fail = [&](const char* reason) { error = reason; return false; };
    if (!timeout || timeout>INT_MAX || transfer.cancel.stop_requested()) return fail("Cancelled or invalid timeout");
    auto user = Utf8ToWide(agent), proxyW = Utf8ToWide(proxy);
    Internet session{WinHttpOpen(user.c_str(),proxyW.empty() ? WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY :
        WINHTTP_ACCESS_TYPE_NAMED_PROXY,proxyW.empty() ? nullptr : proxyW.c_str(),nullptr,0)};
    if (!session.handle || !WinHttpSetTimeouts(session.handle,timeout,timeout,timeout,timeout))
        return fail("WinHTTP session failed");
    auto deadline = GetTickCount64()+timeout;
    for (int hop=0; hop<=5; ++hop) {
        if (transfer.cancel.stop_requested() || GetTickCount64()>deadline) return fail("Cancelled or timed out");
        if ((github && !Allowed(url)) || url.find('\0') != url.npos) return fail("Unexpected download host");
        auto wide = Utf8ToWide(url);
        URL_COMPONENTS uc{};
        uc.dwStructSize = sizeof(uc);
        uc.dwHostNameLength = uc.dwUrlPathLength = uc.dwExtraInfoLength = DWORD(-1);
        if (!WinHttpCrackUrl(wide.c_str(),(DWORD)wide.size(),0,&uc) || uc.nScheme!=INTERNET_SCHEME_HTTPS)
            return fail("Invalid HTTPS URL");
        auto host = std::wstring(uc.lpszHostName,uc.dwHostNameLength);
        auto path = std::wstring(uc.lpszUrlPath,uc.dwUrlPathLength);
        if (uc.dwExtraInfoLength) path.append(uc.lpszExtraInfo,uc.dwExtraInfoLength);
        Internet connection{WinHttpConnect(session.handle,host.c_str(),uc.nPort,0)};
        if (!connection.handle) return fail("Connect failed");
        Internet req{WinHttpOpenRequest(connection.handle,L"GET",path.c_str(),nullptr,nullptr,nullptr,WINHTTP_FLAG_SECURE)};
        DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        DWORD size = sizeof(policy);
        if (!req.handle || !WinHttpSetOption(req.handle,WINHTTP_OPTION_REDIRECT_POLICY,&policy,size) ||
            !WinHttpQueryOption(req.handle,WINHTTP_OPTION_REDIRECT_POLICY,&policy,&size) ||
            policy!=WINHTTP_OPTION_REDIRECT_POLICY_NEVER) return fail("Redirect policy unavailable");
        auto headers = hop ? std::wstring{} : Utf8ToWide(extra);
        if (!WinHttpSendRequest(req.handle,headers.empty()?nullptr:headers.c_str(),(DWORD)headers.size(),
                                nullptr,0,0,0) || !WinHttpReceiveResponse(req.handle,nullptr))
            return fail("Request failed");
        auto numeric = [&](DWORD field, DWORD& value) {
            DWORD cb = sizeof(value);
            return WinHttpQueryHeaders(req.handle,field | WINHTTP_QUERY_FLAG_NUMBER,nullptr,&value,&cb,nullptr);
        };
        if (!numeric(WINHTTP_QUERY_STATUS_CODE,status)) return fail("Missing HTTP status");
        if (status==301 || status==302 || status==303 || status==307 || status==308) {
            wchar_t next[8192]{};
            DWORD cb = sizeof(next);
            if (!github || !WinHttpQueryHeaders(req.handle,WINHTTP_QUERY_LOCATION,nullptr,next,&cb,nullptr))
                return fail("Unexpected redirect");
            url = WideToUtf8(next);
            continue;
        }
        if (status!=200) return fail("HTTP status is not 200");
        DWORD length = 0;
        bool known = numeric(WINHTTP_QUERY_CONTENT_LENGTH,length)!=FALSE;
        if ((!known && GetLastError()!=ERROR_WINHTTP_HEADER_NOT_FOUND) || length>limit)
            return fail("Invalid content length");
        std::array<uint8_t,32768> chunk;
        size_t total = 0;
        for (;;) {
            if (transfer.cancel.stop_requested() || GetTickCount64()>deadline) return fail("Cancelled or timed out");
            DWORD n = 0;
            if (!WinHttpReadData(req.handle,chunk.data(),(DWORD)chunk.size(),&n)) return fail("Incomplete response");
            if (!n) break;
            if (n>limit-total || !sink(chunk.data(),n)) return fail("Body limit or write failure");
            total += n;
            if (transfer.progress) transfer.progress(total,length);
        }
        if (known && total!=length) return fail("Content length mismatch");
        return true;
    }
    return fail("Too many redirects");
}

bool ReadText(const std::string& url, const std::string& agent, std::string& text, std::string& error,
              const Transfer& transfer, size_t limit,DWORD* response=nullptr) {
    DWORD status{};
    const bool ok=Fetch(url,status,error,agent,"Accept: application/vnd.github+json\r\n","",9000,limit,transfer,
        [&](const uint8_t* p,size_t n) { text.append((const char*)p,n); return true; },true);
    if (response) *response=status;
    return ok;
}

void Consider(const detail::Json& json, const ReleasePolicy& policy, ReleaseInfo& result) {
    using Error = std::invalid_argument;
    if (json.kind!='{') throw Error("Expected release");
    auto flag = [&](const char* name) {
        auto field = json.Find(name);
        if (!field || (field->kind!='f' && field->kind!='t')) throw Error("Missing release flag");
        return field->kind=='t';
    };
    if (flag("draft")) return;
    auto tag = json.Require("tag_name",'"').value;
    auto version = tag.starts_with('v') ? tag.substr(1) : tag;
    auto newer = CompareSemver(version,policy.current);
    if (!newer) throw Error("Invalid SemVer");
    bool pre = version.substr(0,version.find('+')).find('-') != version.npos;
    if (flag("prerelease") != pre) throw Error("Inconsistent channel");
    if (pre && policy.channel==Channel::Stable) return;
    if (result.available && !IsNewerSemver(version,result.latest_version)) return;
    auto repo = "https://github.com/"+policy.repo+"/releases/";
    result.latest_version = version;
    result.release_url = repo+"tag/"+tag;
    result.available = *newer>0;
    if (!result.available) return;
    result.notes.clear();
    if (auto body = json.Find("body"); body && body->kind=='"') result.notes = TruncateUtf8(body->value,1200);
    result.asset_name = policy.product+"-"+version+"-"+policy.arch+"-Setup.exe";
    result.download_url.clear();
    result.sha256_url.clear();
    auto assets = json.Find("assets");
    if (!assets || assets->kind!='[') throw Error("Missing assets");
    for (auto& asset : assets->children) {
        auto name = asset.Require("name",'"').value;
        if (name!=result.asset_name && name!=result.asset_name+".sha256" && name!="SHA256SUMS") continue;
        auto& url = name==result.asset_name ? result.download_url : result.sha256_url;
        if (!url.empty()) throw Error("Ambiguous release assets");
        url = asset.Require("browser_download_url",'"').value;
        if (url!=repo+"download/"+tag+"/"+name || !Allowed(url)) throw Error("Unexpected asset URL");
    }
    // Releases without a matching installer can still be announced for manual review.
    if (result.sha256_url.empty()) result.download_url.clear();
}
}  // namespace

bool WinHttpGet(const std::string& url, std::vector<uint8_t>& body, DWORD& status, std::string& error,
                const std::string& agent, const std::string& headers, const std::string& proxy,
                DWORD timeout, size_t limit) {
    std::vector<uint8_t> bytes;
    if (!Fetch(url,status,error,agent,headers,proxy,timeout,limit,{},
        [&](const uint8_t* p,size_t n) { bytes.insert(bytes.end(),p,p+n); return true; },false)) return false;
    body.swap(bytes);
    return true;
}

ReleaseInfo SelectRelease(const std::string& json, const ReleasePolicy& policy) {
    ReleaseInfo result;
    result.checked = true;
    result.current_version = result.latest_version = policy.current;
    try {
        auto slash = policy.repo.find('/');
        if (slash==policy.repo.npos || !SafeName(policy.repo.substr(0,slash)) ||
            !SafeName(policy.repo.substr(slash+1)) || !SafeName(policy.product) ||
            (policy.arch!="x64" && policy.arch!="arm64") || !CompareSemver(policy.current,policy.current))
            throw std::invalid_argument("Invalid release policy");
        auto root = detail::Reader(json).Read();
        if (root.kind=='[') for (auto& item : root.children) Consider(item,policy,result);
        else Consider(root,policy,result);
    } catch (const std::invalid_argument& error) {
        result.available = false;
        result.download_url.clear();
        result.sha256_url.clear();
        result.error = error.what();
    }
    return result;
}

ReleaseInfo CheckReleases(const ReleasePolicy& policy, const Transfer& transfer, const std::string& agent) {
    auto best = SelectRelease("[]",policy);
    if (!best.error.empty()) return best;
    bool latest = policy.channel == Channel::Stable;
    for (int page=1; page<=20; ++page) {
        std::string json,error;
        auto url = "https://api.github.com/repos/"+policy.repo+"/releases"+
                    (latest ? "/latest" : "?per_page=50&page="+std::to_string(page));
        DWORD response{};
        if (!ReadText(url,agent,json,error,transfer,4u<<20,&response)) {
            // A repo before its first stable release also returns 404 for /latest.
            // Verify that its release list really exists before declaring no update.
            if (latest && response==404) {
                latest=false;
                page=0;
                continue;
            }
            best.error = error;
            break;
        }
        auto candidate = SelectRelease(json,policy);
        if (!candidate.error.empty()) return candidate;
        if (candidate.available && IsNewerSemver(candidate.latest_version,best.latest_version)) best = candidate;
        if (latest) return best;
        auto list=detail::Reader(json).Read();
        if (list.kind!='[') { best.error="Expected release list"; break; }
        if (list.children.size()<50) return best;
    }
    best.available = false;
    if (best.error.empty()) best.error = "Release pagination limit";
    return best;
}

ReleaseInfo CheckGitHubRelease(const std::string& repo, const std::string& version,
                               const std::string& keyword, const std::string& agent) {
    std::string product = keyword=="setup" ? repo.substr(repo.find('/')+1) : keyword;
    return CheckReleases({repo,product,version},{},agent);
}

bool MatchChecksum(const std::string& text, const std::string& name, const std::string& hash) {
    if (hash.size()!=64 || hash.find_first_not_of("0123456789abcdef")!=hash.npos || !SafeName(name)) return false;
    bool found = false;
    for (size_t pos=0; pos<text.size();) {
        auto end = text.find('\n',pos);
        auto line = text.substr(pos,end-pos);
        if (line.ends_with('\r')) line.pop_back();
        pos = end==text.npos ? text.size() : end+1;
        if (line.empty()) continue;
        if (line.size()<67 || line[64]!=' ' || (line[65]!=' ' && line[65]!='*')) return false;
        if (line.substr(66)!=name) continue;
        if (found || ToLowerAscii(line.substr(0,64))!=hash) return false;
        found = true;
    }
    return found;
}

namespace {
enum class Phase { Manifest, Directory, Create, Transfer, Write, Close, Verify, Cancel };
struct Failure { Phase phase; std::string reason; };
using Download = std::expected<void,Failure>;

// Own exactly one new directory and, only after CREATE_NEW succeeds, one new file.
// Never remove a pre-existing directory or recurse into a directory containing other files.
struct Staging {
    const std::filesystem::path& dir;
    const std::filesystem::path& file;
    bool& cleanupFailed;
    HANDLE handle=INVALID_HANDLE_VALUE;
    bool ownsFile=false,committed=false;

    bool Close() noexcept {
        if (handle==INVALID_HANDLE_VALUE) return true;
        return CloseHandle(std::exchange(handle,INVALID_HANDLE_VALUE))!=FALSE;
    }
    ~Staging() {
        if (committed) return;
        if (!Close()) cleanupFailed=true;
        if (ownsFile && !DeleteFileW(file.c_str()) && GetLastError()!=ERROR_FILE_NOT_FOUND)
            cleanupFailed=true;
        if (!RemoveDirectoryW(dir.c_str()) && GetLastError()!=ERROR_PATH_NOT_FOUND)
            cleanupFailed=true;
    }
};

Download Receive(const ReleaseInfo& info,const std::wstring& subdir,const std::string& agent,
                 const Transfer& transfer,std::filesystem::path& output,bool& cleanupFailed) {
    auto fail=[](Phase stage,std::string reason) -> Download {
        return std::unexpected(Failure{stage,std::move(reason)});
    };
    std::string manifest,error;
    if (!ReadText(info.sha256_url,agent,manifest,error,transfer,65536))
        return fail(Phase::Manifest,std::move(error));
    if (transfer.cancel.stop_requested()) return fail(Phase::Cancel,"Cancelled");
    wchar_t tmp[32768]{};
    auto n=GetTempPathW((DWORD)std::size(tmp),tmp);
    if (!n || n>=std::size(tmp)) return fail(Phase::Directory,"Missing temporary folder");
    auto dir=std::filesystem::path(tmp)/(subdir+L"-"+std::to_wstring(GetCurrentProcessId())+
                                       L"-"+std::to_wstring(GetTickCount64()));
    auto file=dir/Utf8ToWide(info.asset_name);
    if (!CreateDirectoryW(dir.c_str(),nullptr)) return fail(Phase::Directory,"Cannot create download directory");
    Staging stage{dir,file,cleanupFailed};
    stage.handle=CreateFileW(file.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (stage.handle==INVALID_HANDLE_VALUE) return fail(Phase::Create,"Cannot create installer");
    stage.ownsFile=true;
    DWORD status{};
    bool written=true;
    bool received=Fetch(info.download_url,status,error,agent,"","",120000,160u<<20,transfer,
        [&](const uint8_t* p,size_t count) {
            DWORD done{};
            written=WriteFile(stage.handle,p,(DWORD)count,&done,nullptr) && done==count;
            return written;
        },true);
    if (!stage.Close()) return fail(Phase::Close,"Cannot close installer");
    if (transfer.cancel.stop_requested()) return fail(Phase::Cancel,"Cancelled");
    if (!written) return fail(Phase::Write,"Incomplete installer write");
    if (!received) return fail(Phase::Transfer,std::move(error));
    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(file,bytes) || bytes.size()<4096 ||
        !MatchChecksum(manifest,info.asset_name,Sha256Hex(bytes.data(),bytes.size())))
        return fail(Phase::Verify,"Installer checksum verification failed");
    if (transfer.cancel.stop_requested()) return fail(Phase::Cancel,"Cancelled");
    output.swap(file);
    stage.committed=true;
    return {};
}
}  // namespace

bool DownloadAndVerifyInstaller(const ReleaseInfo& info, const std::wstring& subdir, bool,
        std::filesystem::path& output, std::string& error, const std::string& agent, const Transfer& transfer) {
    output.clear();
    error.clear();
    if (!info.available || !info.error.empty() || !IsNewerSemver(info.latest_version,info.current_version) ||
        !SafeName(info.asset_name) || !SafeName(WideToUtf8(subdir)) || !Allowed(info.download_url) ||
        !Allowed(info.sha256_url) || !info.download_url.ends_with("/"+info.asset_name)) {
        error="Missing verified release pair";
        return false;
    }
    bool cleanupFailed=false;
    try {
        auto result=Receive(info,subdir,agent,transfer,output,cleanupFailed);
        if (result) return true;
        error=std::move(result.error().reason);
    } catch (...) {
        error="Download interrupted by an exception";
    }
    if (cleanupFailed) error+=". Cannot remove incomplete download";
    return false;
}

bool LaunchInstaller(const std::filesystem::path&, const std::wstring&, std::string& error) {
    error = "Automatic launch disabled. Review the release and install it manually.";
    return false;
}
}  // namespace wz
