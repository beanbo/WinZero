#pragma once
#include "winzero/platform.h"
#include "winzero/version.h"
#include <functional>

namespace wz {
struct ReleaseInfo {
    bool checked = false;
    bool available = false;
    std::string current_version;
    std::string latest_version;
    std::string release_url;
    std::string download_url;
    std::string sha256_url;
    std::string asset_name;
    std::string notes;
    std::string error;
};

enum class Channel { Stable, Preview };
struct ReleasePolicy {
    std::string repo, product, current;
    Channel channel = Channel::Stable;
#if defined(_M_ARM64)
    std::string arch = "arm64";
#else
    std::string arch = "x64";
#endif
};
struct Transfer {
    std::stop_token cancel;
    std::function<void(size_t, size_t)> progress;
};
ReleaseInfo SelectRelease(const std::string& json, const ReleasePolicy& policy);
ReleaseInfo CheckReleases(const ReleasePolicy& policy, const Transfer& transfer = {},
                          const std::string& agent = "WinZero/" WINZERO_VERSION_STR);
bool MatchChecksum(const std::string& manifest, const std::string& name, const std::string& hash);
bool WinHttpGet(const std::string& urlUtf8, std::vector<uint8_t>& outBody, DWORD& outStatus,
                std::string& outErr, const std::string& userAgent = "WinZero/" WINZERO_VERSION_STR,
                const std::string& extraHeaders = "", const std::string& proxyUtf8 = "",
                DWORD timeoutMs = 15000, size_t maxBytes = 128u << 20);
ReleaseInfo CheckGitHubRelease(const std::string& githubRepo, const std::string& currentVersion,
                               const std::string& assetKeyword = "setup",
                               const std::string& userAgent = "WinZero/" WINZERO_VERSION_STR);

// The checksum is mandatory even for legacy calls passing false. Never launches.
bool DownloadAndVerifyInstaller(const ReleaseInfo& info, const std::wstring& tempSubdir,
                                bool requireSha256, std::filesystem::path& outInstallerPath,
                                std::string& outErr, const std::string& userAgent = "WinZero/" WINZERO_VERSION_STR,
                                const Transfer& transfer = {});
bool LaunchInstaller(const std::filesystem::path&, const std::wstring&, std::string& error);
}  // namespace wz
