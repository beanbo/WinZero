#include <windows.h>
#include "winzero/base.h"

#include <bcrypt.h>
#include <atomic>
#include <charconv>
#include <array>

#include <algorithm>
#include <cstdio>


namespace wz {

namespace {

struct Clock {
    LARGE_INTEGER start{}, frequency{};
    Clock() { QueryPerformanceFrequency(&frequency); QueryPerformanceCounter(&start); }
};

bool HashBcrypt(LPCWSTR algId, const uint8_t* data, size_t len, std::vector<uint8_t>& digest) {
    if ((!data && len) || len > ULONG_MAX) return false;
    struct Hash {
        BCRYPT_ALG_HANDLE alg = nullptr;
        BCRYPT_HASH_HANDLE handle = nullptr;
        ~Hash() {
            if (handle) BCryptDestroyHash(handle);
            if (alg) BCryptCloseAlgorithmProvider(alg,0);
        }
    } state;
    if (BCryptOpenAlgorithmProvider(&state.alg,algId,nullptr,0)!=0) return false;
    DWORD length=0,actual=0;
    if (BCryptGetProperty(state.alg,BCRYPT_HASH_LENGTH,(PUCHAR)&length,sizeof(length),&actual,0)!=0 ||
        actual!=sizeof(length) || !length) return false;
    digest.resize(length);
    // CNG owns the object buffer for the entire lifetime of the hash.
    return BCryptCreateHash(state.alg,&state.handle,nullptr,0,nullptr,0,0)==0 &&
           BCryptHashData(state.handle,(PUCHAR)data,(ULONG)len,0)==0 &&
           BCryptFinishHash(state.handle,digest.data(),length,0)==0;
}

}  // namespace

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty() || s.size() > INT_MAX) return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w;
    w.resize_and_overwrite(n,[&](wchar_t* out,size_t) noexcept {
        return MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),(int)s.size(),out,n)==n ? n : 0;
    });
    return w;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty() || w.size() > INT_MAX) return {};
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s;
    s.resize_and_overwrite(n,[&](char* out,size_t) noexcept {
        return WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,w.data(),(int)w.size(),out,n,nullptr,nullptr)==n ? n : 0;
    });
    return s;
}

std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    return s;
}

std::string Trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (unsigned char)s[a] <= ' ') a++;
    size_t b = s.size();
    while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
    return s.substr(a, b - a);
}

std::string TruncateUtf8(const std::string& s, size_t maxBytes) {
    if (Utf8ToWide(s).empty()) return {};
    if (s.size() <= maxBytes) return s;
    size_t cut = maxBytes;
    while (cut > 0 && ((unsigned char)s[cut] & 0xC0) == 0x80) cut--;
    return s.substr(0, cut);
}

std::string UrlDecode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int hi = hexVal(s[i + 1]), lo = hexVal(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back((char)((hi << 4) | lo));
                i += 2;
                continue;
            }
        } else if (s[i] == '+') {
            out.push_back(' ');
            continue;
        }
        out.push_back(s[i]);
    }
    return out;
}

std::string Base64Encode(const uint8_t* data, size_t len) {
    if ((!data && len) || len > SIZE_MAX / 2) return {};
    static const char* kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = (uint32_t)data[i] << 16;
        if (i + 1 < len) v |= (uint32_t)data[i + 1] << 8;
        if (i + 2 < len) v |= (uint32_t)data[i + 2];
        out.push_back(kB64[(v >> 18) & 63]);
        out.push_back(kB64[(v >> 12) & 63]);
        out.push_back(i + 1 < len ? kB64[(v >> 6) & 63] : '=');
        out.push_back(i + 2 < len ? kB64[v & 63] : '=');
    }
    return out;
}

double MonotonicSec() {
    static const Clock clock;
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return (double)(now.QuadPart - clock.start.QuadPart) / clock.frequency.QuadPart;
}

double PreciseUtcMs() {
    FILETIME ft{};
    GetSystemTimePreciseAsFileTime(&ft);
    uint64_t ticks = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    // Windows FILETIME epoch (1601-01-01) to Unix epoch (1970-01-01) in 100ns ticks
    constexpr uint64_t kEpochDiff = 116444736000000000ull;
    if (ticks < kEpochDiff) return 0.0;
    return (double)(ticks - kEpochDiff) / 10000.0;
}

std::filesystem::path ExeDir() {
    static std::filesystem::path cached = []() {
        wchar_t buf[32768]{};
        DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)std::size(buf));
        return std::filesystem::path(std::wstring(buf, n)).parent_path();
    }();
    return cached;
}

std::filesystem::path UserDataDir(const std::wstring& appName) {
    wchar_t buf[32768]{};
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", buf, (DWORD)std::size(buf)) > 0) {
        auto p = std::filesystem::path(buf) / appName;
        std::error_code ec;
        std::filesystem::create_directories(p, ec);
        return p;
    }
    auto fallback = ExeDir() / appName;
    std::error_code ec;
    std::filesystem::create_directories(fallback, ec);
    return fallback;
}

namespace {
// Readers hold a shared stripe through CloseHandle. A writer only owns the final rename.
// Readers of an unrelated path never wait for the data write itself.
struct PathGuard {
    SRWLOCK* lock;
    bool writer;
    PathGuard(const std::filesystem::path& path, bool exclusive) : writer(exclusive) {
        static SRWLOCK locks[128]{};
        size_t hash = 0;
        for (auto c : path.native()) hash = hash*131 + (c | 0x20);
        lock = &locks[hash % std::size(locks)];
        if (writer) AcquireSRWLockExclusive(lock);
        else AcquireSRWLockShared(lock);
    }
    ~PathGuard() {
        if (writer) ReleaseSRWLockExclusive(lock);
        else ReleaseSRWLockShared(lock);
    }
};

struct File {
    HANDLE value;
    ~File() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    bool Close() {
        bool ok = CloseHandle(value) != FALSE;
        value = INVALID_HANDLE_VALUE;
        return ok;
    }
};

bool ReadRange(const std::filesystem::path& path, uint64_t offset, size_t count, bool all,
               std::vector<uint8_t>& out, std::stop_token cancel) {
    if (cancel.stop_requested()) return false;
    PathGuard readGuard(path,false);
    File file{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                          OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    LARGE_INTEGER size{}, start{};
    if (file.value == INVALID_HANDLE_VALUE || !GetFileSizeEx(file.value, &size) ||
        size.QuadPart < 0 || offset > (uint64_t)size.QuadPart) return false;
    if (all) count = (size_t)size.QuadPart;
    start.QuadPart = (LONGLONG)offset;
    if (count > (uint64_t)size.QuadPart - offset || count > out.max_size() ||
        !SetFilePointerEx(file.value, start, nullptr, FILE_BEGIN)) return false;
    std::vector<uint8_t> bytes;
    try { bytes.resize(count); } catch (const std::bad_alloc&) { return false; }
    for (size_t at = 0; at < count;) {
        DWORD n = 0;
        if (cancel.stop_requested() || !ReadFile(file.value, bytes.data()+at,
                (DWORD)std::min<size_t>(count-at, 1u<<20), &n, nullptr) || !n) return false;
        at += n;
    }
    if (!file.Close() || cancel.stop_requested()) return false;
    out.swap(bytes);
    return true;
}
}  // namespace

bool ReadFileRange(const std::filesystem::path& path, uint64_t offset, size_t count,
                   std::vector<uint8_t>& out, std::stop_token cancel) {
    return ReadRange(path, offset, count, false, out, cancel);
}

bool ReadFileBytes(const std::filesystem::path& path, std::vector<uint8_t>& out) {
    return ReadRange(path, 0, 0, true, out, {});
}

bool ReadFileString(const std::filesystem::path& path, std::string& out) {
    std::vector<uint8_t> b;
    if (!ReadFileBytes(path, b)) return false;
    if (b.empty()) out.clear();
    else out.assign((const char*)b.data(), b.size());
    return true;
}

bool WriteFileBytes(const std::filesystem::path& path, const void* data, size_t size, WriteMode mode) {
    if (path.empty() || (!data && size)) return false;
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) return false;
    static std::atomic<uint64_t> serial{0};
    for (int attempt = 0; attempt < 64; ++attempt) {
        auto tmp = path;
        tmp += L"." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(++serial) + L".tmp";
        File file{CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
        if (file.value == INVALID_HANDLE_VALUE) {
            if (GetLastError() == ERROR_FILE_EXISTS) continue;
            return false;
        }
        size_t at = 0;
        while (at < size) {
            DWORD written = 0;
            if (!WriteFile(file.value, static_cast<const uint8_t*>(data)+at,
                           (DWORD)std::min<size_t>(size-at, 1u<<20), &written, nullptr) || !written) break;
            at += written;
        }
        bool complete = at == size && (mode == WriteMode::Fast || FlushFileBuffers(file.value));
        if (file.Close() && complete) {
            PathGuard replaceGuard(path,true);
            // NTFS can momentarily reject a second replace while an old reader is being closed.
            for (int retry = 0;; ++retry) {
                if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING |
                        (mode == WriteMode::Flush ? MOVEFILE_WRITE_THROUGH : 0))) return true;
                DWORD failure = GetLastError();
                if (retry >= 8 || (failure != ERROR_ACCESS_DENIED && failure != ERROR_SHARING_VIOLATION)) break;
                Sleep(1);
            }
        }
        DWORD error = GetLastError();
        DeleteFileW(tmp.c_str());
        SetLastError(error);
        return false;
    }
    return false;
}

bool WriteFileBytes(const std::filesystem::path& path, const void* data, size_t size) {
    return WriteFileBytes(path, data, size, WriteMode::Fast);
}

bool WriteFileString(const std::filesystem::path& path, const std::string& text) {
    return WriteFileBytes(path, text.data(), text.size());
}

std::string Sha256Hex(const uint8_t* data, size_t len) {
    std::vector<uint8_t> d;
    if (!HashBcrypt(BCRYPT_SHA256_ALGORITHM, data, len, d)) return {};
    static const char* kHex = "0123456789abcdef";
    std::string out;
    out.reserve(d.size() * 2);
    for (uint8_t b : d) {
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 0xf]);
    }
    return out;
}

std::string Sha1Raw(const uint8_t* data, size_t len) {
    std::vector<uint8_t> d;
    if (!HashBcrypt(BCRYPT_SHA1_ALGORITHM, data, len, d)) return {};
    return std::string((const char*)d.data(), d.size());
}

namespace {
using View = std::string_view;
struct Version {
    std::array<int,3> core{};
    View pre;
};

View Part(View& text, char delimiter) {
    auto pos = text.find(delimiter);
    View result = text.substr(0, pos);
    text = pos == View::npos ? View{} : text.substr(pos+1);
    return result;
}

bool Numeric(View field) {
    return !field.empty() && field.find_first_not_of("0123456789") == View::npos;
}

bool Identifiers(View text, bool prerelease) {
    if (text.empty() || text.back() == '.') return false;
    while (!text.empty()) {
        auto id = Part(text, '.');
        if (id.empty() || id.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-")
                != View::npos || (prerelease && id.size()>1 && id[0]=='0' && Numeric(id))) return false;
    }
    return true;
}

bool Parse(View text, Version& v) {
    if (text.find('+') != View::npos) {
        auto rest = Part(text, '+');
        if (!Identifiers(text, false)) return false;
        text = rest;
    }
    if (text.find('-') != View::npos) {
        auto core = Part(text, '-');
        if (!Identifiers(text, true)) return false;
        v.pre = text;
        text = core;
    }
    if (text.empty() || text.back()=='.') return false;
    for (int& n : v.core) {
        auto field = Part(text, '.');
        if (!Numeric(field) || (field.size()>1 && field.front()=='0') ||
            std::from_chars(field.data(),field.data()+field.size(),n).ec != std::errc{}) return false;
    }
    return text.empty();
}
}  // namespace

void ParseSemver(const std::string& s, int out[3]) {
    Version version;
    if (!Parse(s, version)) version = {};
    std::copy(version.core.begin(), version.core.end(), out);
}

std::optional<int> CompareSemver(const std::string& left, const std::string& right) {
    Version a, b;
    if (!Parse(left,a) || !Parse(right,b)) return {};
    if (a.core != b.core) return a.core < b.core ? -1 : 1;
    if (a.pre.empty() != b.pre.empty()) return a.pre.empty() ? 1 : -1;
    while (!a.pre.empty() && !b.pre.empty()) {
        auto x = Part(a.pre,'.'), y = Part(b.pre,'.');
        if (x == y) continue;
        if (Numeric(x) != Numeric(y)) return Numeric(x) ? -1 : 1;
        if (Numeric(x) && x.size() != y.size()) return x.size() < y.size() ? -1 : 1;
        return x < y ? -1 : 1;
    }
    return (int)b.pre.empty() - (int)a.pre.empty();
}

bool IsNewerSemver(const std::string& candidate, const std::string& current) {
    return CompareSemver(candidate, current).value_or(0) > 0;
}

}  // namespace wz
