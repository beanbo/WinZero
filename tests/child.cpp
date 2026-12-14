#include <windows.h>
#include <cstdio>
#include <string>

int wmain(int argc, wchar_t** argv) {
    std::wstring path, id, mode;
    for (int i = 1; i < argc; ++i) {
        std::wstring v = argv[i];
        if (v.starts_with(L"--bench-out=")) path = v.substr(12);
        if (v.starts_with(L"--bench-id=")) id = v.substr(11);
        if (v.starts_with(L"--case=")) mode = v.substr(7);
    }
    if (mode == L"timeout") Sleep(10000);
    if (mode == L"missing") return 0;
    if (mode == L"foreign") id = L"unrelated";
    LARGE_INTEGER start{}, end{}, freq{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    Sleep(2);
    QueryPerformanceCounter(&end);
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"wb")) return 9;
    if (mode == L"incomplete") fputs("{}", file);
    else {
        fprintf(file, "{\"schema\":2,\"run_id\":\"%ls\",\"status\":\"ok\","
                "\"start_qpc\":%lld,\"present_qpc\":%lld,\"frequency\":%lld,"
                "\"present_utc_ms\":1,\"working_set_bytes\":123,\"dpi_scale\":%s,"
                "\"content_pixels\":%d,\"t_content_ms\":%.5f}", id.c_str(),
                start.QuadPart, end.QuadPart, freq.QuadPart, mode == L"nan" ? "NaN" : "1",
                mode == L"empty" ? 0 : 1, (end.QuadPart-start.QuadPart)*1000.0/freq.QuadPart);
    }
    if (fclose(file)) return 8;
    return mode == L"exit7" ? 7 : 0;
}
