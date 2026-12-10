#include "winzero/updater.h"

#include <shellapi.h>
#include <winhttp.h>

#include <algorithm>

namespace wz {

namespace {

// Tiny zero-dependency JSON string field extractor (avoids pulling ~200 KB JSON parser into minimal apps)
std::string JsonExtractString(const std::string& json, const std::string& key, size_t from = 0, size_t* endPos = nullptr) {
    std::string needle = "\"" + key + "\"";
    size_t k = json.find(needle, from);
    if (k == std::string::npos) return {};
    size_t colon = json.find(':', k + needle.size());
    if (colon == std::string::npos) return {};
    size_t q1 = json.find('"', colon + 1);
    if (q1 == std::string::npos) return {};
    std::string out;
    size_t i = q1 + 1;
    while (i < json.size()) {
        char c = json[i++];
        if (c == '\\' && i < json.size()) {
            char e = json[i++];
            if (e == 'n') out.push_back('\n');
            else if (e == 'r') out.push_back('\r');
            else if (e == 't') out.push_back('\t');
            else out.push_back(e);
        } else if (c == '"') {
            if (endPos) *endPos = i;
            return out;
        } else {
            out.push_back(c);
        }
    }
    return {};
}

}  // namespace

bool WinHttpGet(const std::string& urlUtf8, std::vector<uint8_t>& outBody, DWORD& outStatus,
                std::string& outErr, const std::string& userAgent, const std::string& extraHeaders,
                const std::string& proxyUtf8, DWORD timeoutMs, size_t maxBytes) {
    outStatus = 0;
    outBody.clear();
    outErr.clear();

    std::wstring url = Utf8ToWide(urlUtf8);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{}, path[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = (DWORD)std::size(host) - 1;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = (DWORD)std::size(path) - 1;
    if (!WinHttpCrackUrl(url.c_str(), (DWORD)url.size(), 0, &uc)) {
        outErr = "Invalid URL";
        return false;
    }

    bool https = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    DWORD accessType = WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
    std::wstring proxyW;
    if (!Trim(proxyUtf8).empty()) {
        std::string p = Trim(proxyUtf8);
        auto pos = p.find("://");
        if (pos != std::string::npos) p = p.substr(pos + 3);
        proxyW = Utf8ToWide(p);
        accessType = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
    }

    std::wstring uaW = Utf8ToWide(userAgent.empty() ? "WinZero/0.1" : userAgent);
    HINTERNET hSess = WinHttpOpen(uaW.c_str(), accessType,
                                  proxyW.empty() ? WINHTTP_NO_PROXY_NAME : proxyW.c_str(),
                                  WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSess) {
        outErr = "WinHttpOpen failed";
        return false;
    }
    WinHttpSetTimeouts(hSess, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

    bool ok = false;
    HINTERNET hConn = WinHttpConnect(hSess, host, uc.nPort, 0);
    if (hConn) {
        DWORD flags = https ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (hReq) {
            DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
            WinHttpSetOption(hReq, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));
            std::wstring hdrW = Utf8ToWide(extraHeaders);
            LPCWSTR hdrPtr = hdrW.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : hdrW.c_str();
            DWORD hdrLen = hdrW.empty() ? 0 : (DWORD)hdrW.size();

            if (WinHttpSendRequest(hReq, hdrPtr, hdrLen, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(hReq, nullptr)) {
                DWORD sz = sizeof(outStatus);
                WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &outStatus, &sz, WINHTTP_NO_HEADER_INDEX);
                for (;;) {
                    DWORD avail = 0;
                    if (!WinHttpQueryDataAvailable(hReq, &avail) || avail == 0) {
                        ok = true;
                        break;
                    }
                    if (outBody.size() + avail > maxBytes) {
                        outErr = "Response exceeded size limit";
                        break;
                    }
                    size_t at = outBody.size();
                    outBody.resize(at + avail);
                    DWORD got = 0;
                    if (!WinHttpReadData(hReq, outBody.data() + at, avail, &got)) {
                        outErr = "Failed to read HTTP response";
                        break;
                    }
                    outBody.resize(at + got);
                }
            } else {
                outErr = "WinHTTP error (" + std::to_string(GetLastError()) + ")";
            }
            WinHttpCloseHandle(hReq);
        }
        WinHttpCloseHandle(hConn);
    }
    WinHttpCloseHandle(hSess);
    return ok;
}

ReleaseInfo CheckGitHubRelease(const std::string& githubRepo, const std::string& currentVersion,
                               const std::string& assetKeyword, const std::string& userAgent) {
    ReleaseInfo info;
    info.checked = true;
    info.current_version = currentVersion;
    info.latest_version = currentVersion;
    info.release_url = "https://github.com/" + githubRepo + "/releases";

    std::string apiUrl = "https://api.github.com/repos/" + githubRepo + "/releases/latest";
    DWORD status = 0;
    std::vector<uint8_t> body;
    std::string err;
    if (!WinHttpGet(apiUrl, body, status, err, userAgent, "Accept: application/vnd.github+json\r\n", "", 9000, 2u << 20)) {
        info.error = "Update check failed: " + err;
        return info;
    }
    if (status == 404) {
        info.error = "No releases published yet.";
        return info;
    }
    if (status != 200) {
        info.error = "GitHub returned HTTP " + std::to_string(status);
        return info;
    }

    std::string json((const char*)body.data(), body.size());
    std::string tag = Trim(JsonExtractString(json, "tag_name"));
    if (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) tag.erase(0, 1);
    if (!tag.empty()) info.latest_version = tag;
    info.available = IsNewerSemver(info.latest_version, currentVersion);

    std::string htmlUrl = JsonExtractString(json, "html_url");
    if (!htmlUrl.empty()) info.release_url = htmlUrl;
    info.notes = TruncateUtf8(Trim(JsonExtractString(json, "body")), 1200);

    std::string kw = ToLowerAscii(assetKeyword);
    for (size_t pos = 0;;) {
        size_t end = 0;
        std::string dl = JsonExtractString(json, "browser_download_url", pos, &end);
        if (dl.empty()) break;
        pos = end;
        std::string low = ToLowerAscii(dl);
        bool matches = kw.empty() || low.find(kw) != std::string::npos;
        if (matches && low.size() > 4 && low.compare(low.size() - 4, 4, ".exe") == 0 && info.download_url.empty()) {
            info.download_url = dl;
            auto slash = dl.find_last_of('/');
            info.asset_name = (slash != std::string::npos) ? dl.substr(slash + 1) : "Setup.exe";
        } else if (matches && low.size() > 7 && low.compare(low.size() - 7, 7, ".sha256") == 0 && info.sha256_url.empty()) {
            info.sha256_url = dl;
        }
    }
    return info;
}

bool DownloadAndVerifyInstaller(const ReleaseInfo& info, const std::wstring& tempSubdir,
                                bool requireSha256, std::filesystem::path& outInstallerPath,
                                std::string& outErr, const std::string& userAgent) {
    if (info.download_url.rfind("https://github.com/", 0) != 0) {
        outErr = "Untrusted installer URL (expected https://github.com/...)";
        return false;
    }
    if (requireSha256 && info.sha256_url.empty()) {
        outErr = "Release has no .sha256 checksum asset";
        return false;
    }

    DWORD status = 0;
    std::vector<uint8_t> exeData;
    if (!WinHttpGet(info.download_url, exeData, status, outErr, userAgent, "", "", 180000, 160u << 20) ||
        status != 200 || exeData.size() < 4096) {
        if (outErr.empty()) outErr = "Installer download failed (HTTP " + std::to_string(status) + ")";
        return false;
    }

    if (!info.sha256_url.empty()) {
        DWORD shaStatus = 0;
        std::vector<uint8_t> shaBytes;
        std::string shaErr;
        if (!WinHttpGet(info.sha256_url, shaBytes, shaStatus, shaErr, userAgent, "", "", 15000, 8192) ||
            shaStatus != 200) {
            outErr = "Failed to download .sha256 checksum";
            return false;
        }
        std::string text = ToLowerAscii(Trim(std::string((const char*)shaBytes.data(), shaBytes.size())));
        std::string expected = text.size() >= 64 ? text.substr(0, 64) : "";
        std::string actual = Sha256Hex(exeData.data(), exeData.size());
        if (expected.empty() || actual != expected) {
            outErr = "SHA-256 verification failed";
            return false;
        }
    }

    wchar_t tmpDir[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmpDir);
    std::filesystem::path dir = std::filesystem::path(tmpDir) / tempSubdir;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);

    std::string safe = info.asset_name.empty() ? "Setup.exe" : info.asset_name;
    for (char& c : safe) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '.' || c == '_' || c == '-';
        if (!ok) c = '_';
    }
    auto target = dir / Utf8ToWide(safe);
    std::filesystem::remove(target, ec);
    if (!WriteFileBytes(target, exeData.data(), exeData.size())) {
        outErr = "Failed to save installer to temp directory";
        return false;
    }
    outInstallerPath = target;
    return true;
}

bool LaunchInstaller(const std::filesystem::path& installerPath, const std::wstring& args, std::string& outErr) {
    std::wstring file = installerPath.wstring();
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOASYNC;
    sei.lpVerb = L"open";
    sei.lpFile = file.c_str();
    sei.lpParameters = args.empty() ? nullptr : args.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei)) {
        DWORD code = GetLastError();
        outErr = (code == ERROR_CANCELLED)
                     ? "Installer launch cancelled by user"
                     : ("Failed to launch installer (code " + std::to_string(code) + ")");
        return false;
    }
    return true;
}

}  // namespace wz
