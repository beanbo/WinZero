#pragma once
#include "winzero/winzero.h"
#include <cstdio>
#include <bcrypt.h>

namespace viewer {
inline std::string Digest(const std::string& line) {
    // Keep the content witness independent of the SDK being compared.
    uint8_t digest[32]{};
    if (line.size()>ULONG_MAX || BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,
            (PUCHAR)line.data(),static_cast<ULONG>(line.size()),digest,sizeof(digest))) return {};
    std::string value;
    value.reserve(64);
    constexpr char digits[]="0123456789abcdef";
    for (auto v:digest) { value+=digits[v>>4];value+=digits[v&15]; }
    return value;
}

// An opted-in test run records displayed rows only after the paint has returned.
class Probe {
    wz::AppWindow& app_;
    std::string token_,first_,scrolled_,last_;
    std::filesystem::path result_;
    double shell_{},line_{},scroll_{},index_{},controls_{};
    size_t count_{},hits_{},memory_{};
    uint64_t match_{},bytes_{},reads_{};
    double firstHit_{},complete_{},indexWork_{},searchWork_{},publish_{};
    double Now() const { return (wz::MonotonicSec()-app_.BootStartSec())*1000; }
public:
    explicit Probe(wz::AppWindow& app):app_(app) {}
    bool enabled=false, passed=false;
    DWORD delay=0;
    bool Configure() {
        const auto& args=app_.CliArgs();
        if (args.size()!=6 || args[1]!="--exercise") return false;
        token_=args[4];
        if (token_.size()!=32 || token_.find_first_not_of("0123456789abcdef")!=std::string::npos) return false;
        result_=wz::Utf8ToWide(args[3]);
        delay=std::min<DWORD>(10000,std::strtoul(args[5].c_str(),nullptr,10));
        shell_=app_.FirstSubmitMs();
        enabled=true;
        return true;
    }
    void Indexed(size_t count,const std::string& last,double work) {
        indexWork_=work;
        count_=count;
        index_=Now();
        last_=Digest(last);
    }
    bool ScrollDone() const { return scroll_>0; }
    bool Painted(size_t top,const std::string& value) {
        if (value.empty() || !app_.GetCanvas().ContentPixels()) return false;
        if (top==0 && !line_) { line_=Now(); first_=Digest(value); }
        else if (top==2 && line_ && !scroll_) { scroll_=Now(); scrolled_=Digest(value); }
        else return false;
        return true;
    }
    void Controls() { controls_=Now(); }
    void Matched(uint64_t id,double firstMatch,size_t count,uint64_t bytes,uint64_t reads,size_t memory,double work,double finished) {
        searchWork_=work;
        publish_=(wz::MonotonicSec()-finished)*1000;
        complete_=Now();
        match_=id;
        hits_=count;
        firstHit_=(firstMatch-app_.BootStartSec())*1000;
        bytes_=bytes;
        reads_=reads;
        memory_=memory;
    }
    void Finish(uint64_t visible,const std::string& value) {
        const double paint=Now();
        if (!match_ || visible!=match_ || !value.contains("needle") || !app_.GetCanvas().ContentPixels()) {
            app_.RequestQuit();
            return;
        }
        char buf[1024]{};
        int n=std::snprintf(buf,sizeof(buf),
            "{\"ok\":true,\"id\":\"%s\",\"first\":\"%s\",\"scrolled\":\"%s\",\"last\":\"%s\","
            "\"rows\":%zu,\"match\":%llu,\"shell_ms\":%.5f,\"line_ms\":%.5f,"
            "\"scroll_ms\":%.5f,\"index_ms\":%.5f,\"search_ms\":%.5f,"
            "\"all_matches_ms\":%.5f,\"matches\":%zu,\"controls_ms\":%.5f,"
            "\"match_paint_ms\":%.5f,\"visible_match\":%llu,\"match_digest\":\"%s\","
            "\"index_work_ms\":%.5f,\"search_work_ms\":%.5f,\"publish_ms\":%.5f,"
            "\"scan_bytes\":%llu,\"scan_reads\":%llu,\"index_bytes\":%zu}\n",
            token_.c_str(),first_.c_str(),scrolled_.c_str(),last_.c_str(),count_,match_,
            shell_,line_,scroll_,index_,firstHit_,complete_,hits_,controls_,
            paint,visible,Digest(value).c_str(),indexWork_,searchWork_,publish_,bytes_,reads_,memory_);
        if (n>0 && (size_t)n<sizeof(buf) && !std::filesystem::exists(result_))
            passed=wz::WriteFileBytes(result_,buf,(size_t)n);
        app_.RequestQuit();
    }
};
inline wz::WindowOptions Options() {
    wz::WindowOptions opts;
    opts.title="WinZero • Log viewer";
    opts.class_name="WinZero.LogViewer";
    opts.width_dip=1120;
    opts.height_dip=672;
    opts.min_width_dip=760;
    opts.min_height_dip=430;
    opts.native_ime=true;
    return opts;
}
inline void Shell(wz::Canvas& c) {
    c.Clear(0x10161f);
    c.FillRect(24,22,28,47,0x55d7b1);
    c.DrawTextUtf8("Log viewer",42,20,280,32,21,0xf2f6ff,true);
}
} // namespace viewer
