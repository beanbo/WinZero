#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace wz {

// UTF-8 / UTF-16 conversion and string utilities
std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& w);
std::string ToLowerAscii(std::string s);
std::string Trim(const std::string& s);
std::string TruncateUtf8(const std::string& s, size_t maxBytes);
std::string UrlDecode(const std::string& s);
std::string Base64Encode(const uint8_t* data, size_t len);

// High-resolution monotonic timer (seconds since first call) and precise UTC epoch ms
double MonotonicSec();
double PreciseUtcMs();

// Directories and atomic file I/O
std::filesystem::path ExeDir();
std::filesystem::path UserDataDir(const std::wstring& appName);
bool ReadFileBytes(const std::filesystem::path& path, std::vector<uint8_t>& out);
bool ReadFileString(const std::filesystem::path& path, std::string& out);
bool WriteFileBytes(const std::filesystem::path& path, const void* data, size_t size);
bool WriteFileString(const std::filesystem::path& path, const std::string& text);

// Hashing via Windows CNG (bcrypt.dll, delay-loaded — zero OpenSSL)
std::string Sha256Hex(const uint8_t* data, size_t len);
std::string Sha1Raw(const uint8_t* data, size_t len);

// SemVer helpers (zero scanf CRT bloat)
void ParseSemver(const std::string& s, int out[3]);
bool IsNewerSemver(const std::string& candidate, const std::string& current);

// Desktop helpers
bool CopyTextToClipboard(HWND hwnd, const std::string& utf8);
void OpenUrl(const std::string& urlUtf8);

// RAII COM initializer for worker threads (never call before frame 0 on UI thread!)
class ScopedCom {
public:
    explicit ScopedCom(DWORD coinit = 0 /*COINIT_MULTITHREADED*/);
    ~ScopedCom();
    ScopedCom(const ScopedCom&) = delete;
    ScopedCom& operator=(const ScopedCom&) = delete;
    bool Ok() const { return ok_; }

private:
    bool ok_ = false;
};

}  // namespace wz
