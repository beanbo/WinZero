#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>
#include <optional>
#include <stop_token>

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

enum class WriteMode { Fast, Flush };
bool WriteFileBytes(const std::filesystem::path&, const void*, size_t, WriteMode);
bool ReadFileRange(const std::filesystem::path&, uint64_t offset, size_t count,
                   std::vector<uint8_t>& out, std::stop_token cancel = {});
std::optional<int> CompareSemver(const std::string& left, const std::string& right);

// Hashing via Windows CNG (bcrypt.dll, delay-loaded — zero OpenSSL)
std::string Sha256Hex(const uint8_t* data, size_t len);
std::string Sha1Raw(const uint8_t* data, size_t len);

// SemVer helpers (zero scanf CRT bloat)
void ParseSemver(const std::string& s, int out[3]);
bool IsNewerSemver(const std::string& candidate, const std::string& current);

}  // namespace wz
