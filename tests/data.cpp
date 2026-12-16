#include "winzero/settings.h"
#include <atomic>
#include <thread>
#include <cmath>
#include <cstdio>

#define VERIFY(x) do { if (!(x)) { fprintf(stderr, "%s:%d %s\n",__FILE__,__LINE__,#x); return 1; } } while(false)

int main() {
    using namespace wz;
    VERIFY(WideToUtf8({}).empty() && Utf8ToWide({}).empty());
    const std::string embedded("A\0B",3);
    VERIFY(WideToUtf8(Utf8ToWide(embedded))==embedded);
    const std::string combined="е\xcc\x81";
    VERIFY(WideToUtf8(Utf8ToWide(combined))==combined);
    const std::string mixed = "тест 漢字 😀";
    VERIFY(WideToUtf8(Utf8ToWide(mixed)) == mixed);
    VERIFY(Utf8ToWide("\xc0\x80").empty() && WideToUtf8(std::wstring(1,0xd800)).empty());
    VERIFY(TruncateUtf8("A😀",4) == "A" && TruncateUtf8("A😀",5) == "A😀");
    VERIFY(UrlDecode("a%2fb+c") == "a/b c");
    auto abc = (const uint8_t*)"abc";
    VERIFY(Base64Encode(abc,3) == "YWJj" && Base64Encode(abc,1) == "YQ==");
    VERIFY(Sha256Hex(abc,3) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    auto sha = Sha1Raw(abc,3);
    VERIFY(Base64Encode((const uint8_t*)sha.data(),sha.size()) == "qZk+NkcGgWq6PiVxeFDCbJzQ2J0=");
    VERIFY(IsNewerSemver("1.0.0","1.0.0-rc.1") && IsNewerSemver("1.0.0-rc.10","1.0.0-rc.2"));
    VERIFY(CompareSemver("1.0.0+x","1.0.0+y") == 0 && CompareSemver("1.0.0-a","1.0.0-a.1") == -1);
    for (auto v : {"v1.0.0","1.2","1.01.0","0.1.1-01","1.0.0+","1.0.0-","1.0.0..","2147483648.1.0"})
        VERIFY(!CompareSemver(v,"1.0.0"));
    auto path = std::filesystem::temp_directory_path() / (L"WinZero проверка "+std::to_wstring(GetCurrentProcessId())) / L"тест.ini";
    SettingsStore ini(path);
    VERIFY(ini.CanMigrate() && !std::filesystem::exists(path));
    ini.SetString("keep","x");
    VERIFY(!ini.Load() && ini.Has("keep"));
    VERIFY(WriteFileString(path,"\xef\xbb\xbf# WinZero Settings\nnote =   field  \n[view]\nzoom = 150\n"));
    std::string previous, after;
    VERIFY(ReadFileString(path,previous) && ini.CanMigrate() && ReadFileString(path,after) && previous==after);
    VERIFY(ini.Load() && ini.GetString("note") == "  field  " && ini.Get("view","zoom") == "150");
    ini.SetDouble("dbl",1.234567890123);
    ini.SetString("bad","42tail");
    ini.Set("user","value","  "+mixed+"\\path\n\r  ");
    VERIFY(ini.Save() && ini.Load() && ini.GetDouble("dbl") == 1.234567890123);
    VERIFY(ini.GetInt("bad",-1) == -1 && ini.GetDouble("bad",-1) == -1);
    VERIFY(ini.Get("user","value") == "  "+mixed+"\\path\n\r  ");
    std::string text;
    VERIFY(ReadFileString(path,text) && text.starts_with("\xef\xbb\xbf"));
    VERIFY(WriteFileString(path,"# WinZero Settings v99\nx=unknown") && !ini.CanMigrate());
    VERIFY(WriteFileString(path,"corrupt") && !ini.Load() && ini.Has("bad") && !ini.CanMigrate());
    HANDLE lock = CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    VERIFY(lock != INVALID_HANDLE_VALUE && !ini.Save());
    CloseHandle(lock);
    VERIFY(ReadFileString(path,text) && text == "corrupt");
    for (int n : {0,42,1048593}) {
        std::string bytes(n,'x');
        if (n) bytes[n/2] = 0;
        VERIFY(WriteFileBytes(path,bytes.data(),bytes.size(),WriteMode::Flush));
        VERIFY(ReadFileString(path,text) && bytes == text);
    }
    std::atomic<int> failed{};
    std::vector<std::jthread> writers;
    for (char c : {'A','B','C','D'}) writers.emplace_back([&,c] {
        for (int i=0; i<20; ++i) {
            std::string result;
            if (!WriteFileString(path,std::string(4096,c))) {
                fprintf(stderr,"replace %lu\n",GetLastError()); ++failed;
            } else if (!ReadFileString(path,result)) {
                fprintf(stderr,"read %lu\n",GetLastError()); ++failed;
            } else if (result.size()!=4096 || result != std::string(4096,result.front())) {
                fprintf(stderr,"corrupt %zu\n",result.size()); ++failed;
            }
        }
    });
    writers.clear();
    VERIFY(failed == 0);
    VERIFY(DeleteFileW(path.c_str()) && RemoveDirectoryW(path.parent_path().c_str()));
}
