#pragma once

#include "winzero/platform.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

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

// Zero-OpenSSL WinHTTP helper (winhttp.dll is delay-loaded; call off the Frame 0 critical path!)
bool WinHttpGet(const std::string& urlUtf8, std::vector<uint8_t>& outBody, DWORD& outStatus,
                std::string& outErr, const std::string& userAgent = "WinZero/0.1",
                const std::string& extraHeaders = "", const std::string& proxyUtf8 = "",
                DWORD timeoutMs = 15000, size_t maxBytes = 128u << 20);

// Queries GitHub Releases API (/repos/<owner>/<repo>/releases/latest) with zero JSON-library bloat.
// Picks the first .exe asset whose lowercase name contains assetKeyword (default "setup"),
// plus a matching .sha256 sidecar asset if published alongside it.
ReleaseInfo CheckGitHubRelease(const std::string& githubRepo, const std::string& currentVersion,
                               const std::string& assetKeyword = "setup",
                               const std::string& userAgent = "WinZero/0.1");

// Downloads the release installer to %TEMP%\<tempSubdir>\<asset>, verifies SHA-256 via bcrypt when
// sha256_url is present (or fails if requireSha256 is true and no hash was published).
bool DownloadAndVerifyInstaller(const ReleaseInfo& info, const std::wstring& tempSubdir,
                                bool requireSha256, std::filesystem::path& outInstallerPath,
                                std::string& outErr, const std::string& userAgent = "WinZero/0.1");

// Launches a downloaded installer (e.g. "/S" for WinZero self-extracting setup or Inno Setup "/SILENT ...").
bool LaunchInstaller(const std::filesystem::path& installerPath, const std::wstring& args, std::string& outErr);

}  // namespace wz
