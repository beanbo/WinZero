#include "winzero/platform.h"

#include <bcrypt.h>
#include <objbase.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <fstream>

namespace wz {

namespace {

double g_qpcFreq = 0.0;
int64_t g_qpcStart = 0;

bool HashBcrypt(LPCWSTR algId, const uint8_t* data, size_t len, std::vector<uint8_t>& digest) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = false;
    if (BCryptOpenAlgorithmProvider(&alg, algId, nullptr, 0) == 0) {
        DWORD objLen = 0, cb = 0, hashLen = 0;
        if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, (PUCHAR)&objLen, sizeof(objLen), &cb, 0) == 0 &&
            BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, (PUCHAR)&hashLen, sizeof(hashLen), &cb, 0) == 0) {
            std::vector<uint8_t> obj(objLen);
            digest.resize(hashLen);
            if (BCryptCreateHash(alg, &hash, obj.data(), objLen, nullptr, 0, 0) == 0 &&
                BCryptHashData(hash, (PUCHAR)data, (ULONG)len, 0) == 0 &&
                BCryptFinishHash(hash, digest.data(), hashLen, 0) == 0) {
                ok = true;
            }
        }
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

}  // namespace

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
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
    if (g_qpcFreq == 0.0) {
        LARGE_INTEGER f{}, t{};
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&t);
        g_qpcFreq = (double)f.QuadPart;
        g_qpcStart = t.QuadPart;
    }
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return (double)(now.QuadPart - g_qpcStart) / g_qpcFreq;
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
        wchar_t buf[MAX_PATH * 4]{};
        DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)std::size(buf));
        return std::filesystem::path(std::wstring(buf, n)).parent_path();
    }();
    return cached;
}

std::filesystem::path UserDataDir(const std::wstring& appName) {
    wchar_t buf[MAX_PATH * 2]{};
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

bool ReadFileBytes(const std::filesystem::path& path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    auto sz = f.tellg();
    if (sz < 0) return false;
    out.resize((size_t)sz);
    f.seekg(0, std::ios::beg);
    if (sz > 0 && !f.read((char*)out.data(), sz)) return false;
    return true;
}

bool ReadFileString(const std::filesystem::path& path, std::string& out) {
    std::vector<uint8_t> b;
    if (!ReadFileBytes(path, b)) return false;
    out.assign((const char*)b.data(), b.size());
    return true;
}

bool WriteFileBytes(const std::filesystem::path& path, const void* data, size_t size) {
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    auto tmp = path;
    tmp += L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        if (size > 0 && !f.write((const char*)data, (std::streamsize)size)) return false;
    }
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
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

void ParseSemver(const std::string& s, int out[3]) {
    out[0] = out[1] = out[2] = 0;
    int idx = 0;
    size_t i = 0;
    while (i < s.size() && idx < 3) {
        while (i < s.size() && (s[i] < '0' || s[i] > '9')) i++;
        if (i >= s.size()) break;
        int num = 0;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
            num = num * 10 + (s[i] - '0');
            i++;
        }
        out[idx++] = num;
    }
}

bool IsNewerSemver(const std::string& candidate, const std::string& current) {
    int a[3], b[3];
    ParseSemver(candidate, a);
    ParseSemver(current, b);
    for (int i = 0; i < 3; i++) {
        if (a[i] != b[i]) return a[i] > b[i];
    }
    return false;
}

bool CopyTextToClipboard(HWND hwnd, const std::string& utf8) {
    auto w = Utf8ToWide(utf8);
    if (!OpenClipboard(hwnd)) return false;
    EmptyClipboard();
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t));
    bool ok = false;
    if (hg) {
        void* p = GlobalLock(hg);
        if (p) {
            memcpy(p, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(hg);
            ok = SetClipboardData(CF_UNICODETEXT, hg) != nullptr;
        }
        if (!ok) GlobalFree(hg);
    }
    CloseClipboard();
    return ok;
}

void OpenUrl(const std::string& urlUtf8) {
    ShellExecuteW(nullptr, L"open", Utf8ToWide(urlUtf8).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

ScopedCom::ScopedCom(DWORD coinit) {
    HRESULT hr = CoInitializeEx(nullptr, coinit);
    ok_ = SUCCEEDED(hr);
}

ScopedCom::~ScopedCom() {
    if (ok_) CoUninitialize();
}

}  // namespace wz
